"""Check the optional UEFI target and boot on OVMF with --boot (Linux/WSL).

The boot tests use a disposable FAT volume and an El Torito ISO, with no
network, existing virtual machine or host disks attached.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import selectors
import shutil
import struct
import subprocess
import tempfile
import time


SOURCE = Path(__file__).resolve().parents[3]
# Verify the example's offsets and function type against Zig's UEFI declarations.
LAYOUT = r'''
const uefi = @import("std").os.uefi;
comptime {
    const System = uefi.tables.SystemTable;
    const Output = uefi.protocol.SimpleTextOutput;
    const Method = *const fn (*Output, [*:0]const u16) callconv(.{ .x86_64_win = .{} }) uefi.Status;
    if (@sizeOf(usize) != 8 or @sizeOf(uefi.Status) != 8 or
        System.signature != 0x5453595320494249 or
        @offsetOf(System, "hdr") + @offsetOf(uefi.tables.TableHeader, "header_size") != 12 or
        @offsetOf(System, "con_out") != 64 or @offsetOf(Output, "_output_string") != 8 or
        @FieldType(Output, "_output_string") != Method)
        @compileError("Unexpected x86_64 UEFI protocol layout or calling convention");
}
'''


def invalid_inputs(original):
    yield 'missing export', original.replace('export[efi_main]', ''), 'missing EFI application entry'
    yield 'wrong return', original.replace('usize Entry', 'status Entry'), 'EFI needs'
    yield 'wrong parameter', original.replace('usize Image', 'buffer Image'), 'EFI needs'
    yield 'wrong arity', original.replace('usize Image, ', ''), 'EFI needs'
    yield 'null invoke', original.replace('Write [Console', '0 [Console'), 'null address'
    yield 'wrong method', original.replace('Firmware:OutputString', 'Firmware:Entry'), 'imported signature'
    yield 'wrong method arity', original.replace('Console, Message]', 'Console]'), 'requires 2 arguments'
    yield 'invalid literal', original.replace(r'"Hello from Z# UEFI!\r\n"', '1'), 'text literal'
    yield 'unresolved symbol', original.replace('Function.invoke(Firmware:OutputString, Write',
                                               'Function.call(Main:Firmware:OutputString'), 'efi_output_string'


def check_invalid_pe(root, image):
    inspect = runpy.run_path(str(SOURCE / 'native/kernel/build_efi.py'))['inspect_pe']
    optional = struct.unpack_from('<I', image, 60)[0] + 24
    bad = root / 'malformed.efi'
    for label, offset, value in (
        ('machine', optional - 20, 0x14c),
        ('entry point', optional + 16, 0),
        ('subsystem', optional + 68, 3),
        ('import directory', optional + 120, 1),
        ('relocation size', optional + 156, 0),
    ):
        data = bytearray(image)
        struct.pack_into('<I', data, offset, value)
        bad.write_bytes(data)
        try:
            inspect(bad)
        except ValueError:
            continue
        raise AssertionError(f'accepted invalid PE {label}')


def package(options, root):
    (root / 'layout.zig').write_text(LAYOUT, encoding='utf-8')
    subprocess.run([options.zig, 'build-obj', 'layout.zig', '-target', 'x86_64-uefi', '-fno-emit-bin'],
                   cwd=root, timeout=90, check=True)
    project = shutil.copytree(SOURCE / 'examples/kernel-efi', root / 'EFI project')
    app = root / 'BOOTX64.EFI'
    cmd = [options.binary, 'package', 'efi', project, app, '--zig', options.zig]
    env = dict(os.environ, ZSHARP_SKIP_DESKTOP_INTEGRATION='1', ZSHARP_SKIP_ASSOCIATION_INSTALL='1',
               ZSHARP_SKIP_UPDATE_CHECK='1', PYTHONDONTWRITEBYTECODE='1')

    def build():
        return subprocess.run(cmd, cwd=root, env=env, capture_output=True, timeout=300,
                              encoding='utf-8', errors='replace')

    result = build()
    assert result.returncode == 0, result.stdout + result.stderr
    image = app.read_bytes()
    metadata = root / 'BOOTX64.EFI.build/metadata.json'
    report = json.loads(metadata.read_text(encoding='utf-8'))
    assert report['status'] == 'ready' and report['profile'] == 'zsharp-efi-x86_64'
    assert report['efi_sha256'] == hashlib.sha256(image).hexdigest()
    assert report['image']['entry'] == 'efi_main' and report['image']['relocation_bytes'] >= 12
    assert 'Hello from Z# UEFI!\r\n\0'.encode('utf-16-le') in image
    check_invalid_pe(root, image)
    print('PASS: Z# UEFI entry, PE32+ image, UTF-16 and x86_64 firmware table layout')

    main = project / 'Main.zsharp'
    original = main.read_text(encoding='utf-8')
    for label, code, message in invalid_inputs(original):
        assert original != code, label
        main.write_text(code, encoding='utf-8')
        result = build()
        assert result.returncode == 1 and message in result.stderr, (label, result.stderr)
        assert app.read_bytes() == image, f'{label} replaced the previous application'
        assert json.loads(metadata.read_text(encoding='utf-8'))['status'] == 'failed', label
    print('PASS: invalid entries, indirect calls, literals and link failures preserved the previous EFI app')
    return app


def make_media(application, root):
    media = root / 'cd'
    media.mkdir()
    disk = media / 'esp.img'
    with disk.open('wb') as stream:
        stream.truncate(8 * 1024 * 1024)
    for command in (['mformat', '-i', disk, '::'],
                    ['mmd', '-i', disk, '::/EFI', '::/EFI/BOOT'],
                    ['mcopy', '-i', disk, application, '::/EFI/BOOT/BOOTX64.EFI']):
        subprocess.run(command, check=True, timeout=10)
    iso = root / 'UEFI.iso'
    subprocess.run(['xorriso', '-as', 'mkisofs', '-quiet', '-R', '-e', 'esp.img',
                    '-no-emul-boot', '-o', iso, media], check=True, timeout=20)
    return disk, iso


def boot(options, root, medium):
    variables = root / 'vars.fd'
    shutil.copyfile(options.ovmf_vars, variables)
    code_path = str(options.ovmf_code).replace(',', ',,')
    cmd = [options.qemu, '-accel', 'tcg', '-m', '128M', '-smp', '1', '-display', 'none',
           '-nic', 'none', '-monitor', 'none', '-serial', 'stdio', '-no-reboot',
           '-drive', f'if=pflash,format=raw,readonly=on,file={code_path}',
           '-drive', 'if=pflash,format=raw,file=vars.fd']
    if medium.suffix == '.iso':
        cmd += ['-cdrom', medium]
    else:
        cmd += ['-drive', 'format=raw,if=virtio,readonly=on,file=cd/esp.img']
    # A successful application returns to firmware. Stop only this QEMU
    # process once its console reports the original Z# message.
    output = bytearray()
    marker = b'Hello from Z# UEFI!'
    with subprocess.Popen(cmd, cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(proc.stdout, selectors.EVENT_READ)
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline and len(output) < 1_048_576:
                    if not selector.select(timeout=0.5):
                        continue
                    chunk = os.read(proc.stdout.fileno(), 4096)
                    if not chunk:
                        break
                    output.extend(chunk)
                    if marker in output:
                        break
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    assert marker in output, (medium.name, output[-2048:])
    print(f'PASS: OVMF booted {medium.name} and printed {marker.decode()} via ConOut')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--zig', default=os.environ.get('ZSHARP_KERNEL_ZIG') or shutil.which('zig'))
    parser.add_argument('--boot', action='store_true', help='boot both FAT and ISO with QEMU and OVMF')
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--ovmf-code', type=Path, default=Path('/usr/share/OVMF/OVMF_CODE_4M.fd'))
    parser.add_argument('--ovmf-vars', type=Path, default=Path('/usr/share/OVMF/OVMF_VARS_4M.fd'))
    options = parser.parse_args()
    if not options.zig:
        print('EFI target tests need a local Zig compiler (tested with 0.15.2).')
        return 77
    options.binary = options.binary.resolve(strict=True)
    options.zig = Path(shutil.which(options.zig) or options.zig).resolve(strict=True)
    if options.boot:
        for tool in (options.qemu, 'mformat', 'mmd', 'mcopy', 'xorriso'):
            if not shutil.which(tool):
                parser.error(f'--boot requires {tool}')
        options.qemu = Path(shutil.which(options.qemu)).resolve()
        options.ovmf_code = options.ovmf_code.resolve(strict=True)
        options.ovmf_vars = options.ovmf_vars.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix='Z# EFI test ') as folder:
        root = Path(folder)
        app = package(options, root)
        if options.boot:
            for medium in make_media(app, root):
                boot(options, root, medium)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
