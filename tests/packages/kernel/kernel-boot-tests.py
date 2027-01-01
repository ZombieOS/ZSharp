"""Build real Z# source and boot its freestanding ISO under BIOS and UEFI.

Requires explicitly installed local host tools; never downloads dependencies
or attaches host disks. OVMF variables are copied to owned disposable storage.
The normal example halts; the test copy uses QEMU's debug-exit device so a
successful test has a deterministic exit status rather than a timeout.
Pass --abi to link a native object and archive, exercise a callback and read
the retained kernel file. This additionally requires a target-compatible archiver
and reduces BIOS guest RAM to 24 MiB. UEFI retains 128 MiB for OVMF.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import signal
import shutil
import subprocess
import tempfile


SOURCE = Path(__file__).resolve().parents[3]

# The object calls into a static archive, invokes a typed Z# callback and
# then uses a separate exported function by name. None uses a hosted library.
ABI_OBJECT = r'''
#include <stdbool.h>
#include <stdint.h>

extern uintptr_t fill_packet(uint8_t *);
extern bool packet_changed(void *);
bool transfer_packet(void *packet, uintptr_t *size, bool (*inspect)(void *, uintptr_t)) {
    if (!packet || !size || *size || !inspect) return false;
    *size = fill_packet(packet);
    return !packet_changed(packet) && inspect(packet, *size) && packet_changed(packet);
}
'''

ABI_LIBRARY = r'''
#include <stdint.h>

uintptr_t fill_packet(uint8_t *bytes) {
    bytes[0] = 0x41;
    bytes[1] = 0;
    bytes[2] = 0x80;
    bytes[3] = 0xff;
    return 4;
}
'''

ABI_MODULE = r'''zsharp = type.script
noticed room Channel[] (
 silent status Transfer[buffer Data, out[usize] Size, callback[Channel:Inspect] Fn] import[transfer_packet]:

 noticed status Verify[] (
  u32 Packet = 0:
  usize Count = 0:
  status Ok = Function.call(Abi:Channel:Transfer [Kernel.memory.addressOf(Packet), Kernel.memory.addressOf(Count), Function.address(Channel:Inspect)]):
  feed(Ok and Count == 4):
 )

 silent status Inspect[buffer Data, usize Count] (
  if[Count != 4] (feed(dead):) else()
  if[Kernel.memory.read8(Data) != 0x41 or Kernel.memory.read8(Data + 1) != 0] (feed(dead):) else()
  if[Kernel.memory.read8(Data + 2) != 0x80 or Kernel.memory.read8(Data + 3) != 0xff] (feed(dead):) else()
  Kernel.memory.write8(Data + 1, 0x5a):
  feed(alive):
 )

 silent status Changed[buffer Data] export[packet_changed] (
  feed(Kernel.memory.read8(Data + 1) == 0x5a):
 )
)
'''

ABI_CHECK = r'''usize FileBytes = Kernel.asset.fileSize():
  usize Header = Kernel.asset.fileSlice(0, 4):
  if[FileBytes < 4 or Header == 0 or Kernel.asset.fileSlice(FileBytes, 1) != 0] (
   Kernel.serial.write("ZSHARP_KERNEL_ASSET_RANGE_FAILED\n"):
   Kernel.test.exit(11):
  ) else()
  if[Kernel.asset.read8(0) != 0x7f or Kernel.ram.read32(Header) != 0x464c457f] (
   Kernel.serial.write("ZSHARP_KERNEL_ASSET_ELF_FAILED\n"):
   Kernel.test.exit(12):
  ) else()
  Kernel.serial.write("ZSHARP_KERNEL_ASSET_OK bytes="):
  Kernel.serial.number(u64(FileBytes)):
  Kernel.serial.write(" last="):
  Kernel.serial.number(u64(Kernel.asset.read8(FileBytes - 1))):
  Kernel.serial.write("\n"):
  if[Function.call(Abi:Channel:Verify [])] (
   Kernel.serial.write("ZSHARP_KERNEL_ABI_OK\n"):
  ) else(
   Kernel.serial.write("ZSHARP_KERNEL_ABI_FAILED\n"):
   Kernel.test.exit(10):
  )
  '''


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_owned(arguments, environment, timeout):
    process = subprocess.Popen(arguments, env=environment, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, start_new_session=True)
    try:
        stdout, stderr = process.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        stdout, stderr = process.communicate()
        raise subprocess.TimeoutExpired(arguments, timeout, output=stdout, stderr=stderr)
    return subprocess.CompletedProcess(arguments, process.returncode, stdout, stderr)


def native_inputs(options, directory, environment):
    cc = [options.cc] if Path(options.cc).is_file() else shlex.split(options.cc)
    flags = ["-std=c17", "-O2", "-ffreestanding", "-fno-builtin", "-fno-pie",
             "-fno-stack-protector", "-mno-red-zone", "-mgeneral-regs-only", "-mcmodel=kernel"]
    for stem, code in (("native transfer", ABI_OBJECT), ("fill", ABI_LIBRARY)):
        source = directory / f"{stem}.c"
        source.write_text(code, encoding="utf-8")
        result = run_owned(cc + flags + ["-c", source, "-o", source.with_suffix(".o")], environment, 90)
        assert result.returncode == 0, (stem, result.stderr.decode(errors="replace"))
    archive = directory / "native payload.a"
    result = run_owned([options.ar, "rcs", archive, directory / "fill.o"], environment, 30)
    assert result.returncode == 0, result.stderr.decode(errors="replace")
    return [directory / "native transfer.o", archive]


def exercise(options, directory):
    project = directory / "project"
    shutil.copytree(SOURCE / "examples/kernel-test", project)
    main = project / "Main.zsharp"
    text = main.read_text(encoding="utf-8")
    assert text.count("Kernel.cpu.halt():") == 1, "example must have one final halt"
    entry_script = project / "Boot/Entry.zsharp"
    entry_script.parent.mkdir()
    finish = "Kernel.test.exit(16):"
    if options.abi:
        (project / "Abi.zsharp").write_text(ABI_MODULE, encoding="utf-8")
        finish = ABI_CHECK + finish
    entry_script.write_text(text.replace("Kernel.cpu.halt():", finish), encoding="utf-8")
    (project / "Kernel.zkern").write_text(
        'zsharp = type.kernel\n\nStart: "Boot/Entry.zsharp":\n', encoding="utf-8")
    # A silent hardcoded Main fallback must fail, even though Main exists and
    # defines the usual Kernel:Start brain. Only the descriptor selects entry.
    main.write_text('''zsharp = type.script
noticed room Kernel[] (
 noticed brain Start[] (
  Kernel.serial.write("WRONG_ENTRY_SCRIPT\\n"):
  Kernel.test.exit(9):
 )
)
''', encoding="utf-8")
    environment = os.environ.copy()
    environment.update(ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
                       PYTHONDONTWRITEBYTECODE="1")
    iso = directory / "zsharp-kernel-selftest.iso"
    command = [str(options.binary), "package", "iso", str(project), str(iso),
               "--cc", options.cc, "--xorriso", str(options.xorriso)]
    inputs = native_inputs(options, directory, environment) if options.abi else []
    for path in inputs:
        command.extend(["--link-object", str(path)])
    try:
        built = run_owned(command, environment, 300)
    except subprocess.TimeoutExpired as error:
        (directory / "build.log").write_bytes((error.stdout or b"") + (error.stderr or b""))
        raise AssertionError("kernel build timed out; inspect build.log") from error
    (directory / "build.log").write_bytes(built.stdout + built.stderr)
    assert built.returncode == 0, (built.stdout + built.stderr).decode(errors="replace")
    metadata = json.loads(Path(str(iso) + ".build/metadata.json").read_text())
    assert metadata["entry"] == "Boot.Entry:Kernel:Start", metadata
    assert metadata["descriptor"]["start"] == "Boot/Entry.zsharp", metadata
    if options.abi:
        assert [item["sha256"] for item in metadata["link_objects"]] == [sha256(path) for path in inputs]
        # Compare the original file including bytes outside loaded segments.
        with Path(str(iso) + ".build/kernel.elf").open("rb") as elf:
            size = elf.seek(0, os.SEEK_END)
            elf.seek(-1, os.SEEK_END)
            asset_marker = f"ZSHARP_KERNEL_ASSET_OK bytes={size} last={elf.read(1)[0]}"
    results = {"iso": str(iso), "sha256": sha256(iso), "selected_script": "Boot/Entry.zsharp", "boots": {}}
    for firmware in ("bios", "uefi"):
        memory_mib = 24 if options.abi and firmware == "bios" else 128
        arguments = [str(options.qemu), "-accel", "tcg", "-m", f"{memory_mib}M", "-smp", "1",
                     "-display", "none", "-vga", "std", "-nic", "none", "-monitor", "none",
                     "-serial", "stdio", "-no-reboot", "-device",
                     "isa-debug-exit,iobase=0xf4,iosize=0x04", "-cdrom", str(iso)]
        if firmware == "uefi":
            variables = directory / "ovmf-vars.fd"
            shutil.copyfile(options.ovmf_vars, variables)
            code_path = str(options.ovmf_code).replace(",", ",,")
            vars_path = str(variables).replace(",", ",,")
            arguments.extend(["-drive", f"if=pflash,format=raw,readonly=on,file={code_path}",
                              "-drive", f"if=pflash,format=raw,file={vars_path}"])
        try:
            result = run_owned(arguments, environment, 45)
        except subprocess.TimeoutExpired as error:
            (directory / f"{firmware}.log").write_bytes((error.stdout or b"") + (error.stderr or b""))
            raise AssertionError(f"{firmware} kernel did not finish; inspect its serial log") from error
        (directory / f"{firmware}.log").write_bytes(result.stdout + result.stderr)
        output = result.stdout.decode("utf-8", errors="replace")
        assert result.returncode == 33, (firmware, result.returncode, output, result.stderr.decode(errors="replace"))
        assert "ZSHARP_KERNEL_SELFTEST_OK" in output, (firmware, output)
        if options.abi:
            assert "ZSHARP_KERNEL_ABI_OK" in output, (firmware, output)
            assert "ZSHARP_KERNEL_ABI_FAILED" not in output, (firmware, output)
            assert asset_marker in output.splitlines(), (firmware, asset_marker, output)
        assert "WRONG_ENTRY_SCRIPT" not in output, (firmware, output)
        assert "Z# KERNEL TRAP" not in output, (firmware, output)
        framebuffer = re.search(r"Framebuffer: ([0-9]+) x ([0-9]+) / pitch ([0-9]+)", output)
        memory_map = re.search(r"Memory-map entries: ([0-9]+)", output)
        assert framebuffer and all(int(value) > 0 for value in framebuffer.groups()), (firmware, output)
        assert memory_map and int(memory_map[1]) > 0, (firmware, output)
        results["boots"][firmware] = {"exit_code": result.returncode, "success_marker": True,
                                       "guest_ram_mib": memory_mib,
                                       "framebuffer": list(map(int, framebuffer.groups())),
                                       "memory_map_entries": int(memory_map[1]),
                                       "serial_log": str(directory / f"{firmware}.log")}
        print(f"PASS: Z# source → freestanding ISO → {firmware.upper()} kernel self-test ({memory_mib} MiB)")
        if options.abi:
            results["boots"][firmware]["abi_round_trip"] = True
            results["boots"][firmware]["retained_elf"] = True
            print(f"PASS: {firmware.upper()} native object, archive, Z# callback, named export and retained ELF")
    results["build_metadata"] = metadata
    (directory / "boot-results.json").write_text(json.dumps(results, indent=2) + "\n")
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--qemu", required=True, type=Path)
    parser.add_argument("--xorriso", required=True, type=Path)
    parser.add_argument("--cc", default=shutil.which("cc") or "cc")
    parser.add_argument("--abi", action="store_true", help="link and execute the native ABI test")
    parser.add_argument("--ar", default=shutil.which("ar") or "ar", help="target archiver for --abi")
    parser.add_argument("--ovmf-code", required=True, type=Path)
    parser.add_argument("--ovmf-vars", required=True, type=Path)
    parser.add_argument("--output-directory", type=Path,
                        help="retain artifacts in this new directory (must not exist)")
    options = parser.parse_args()
    if os.name != "posix":
        parser.error("the automated boot proof currently requires POSIX process-group control")
    for name in ("binary", "qemu", "xorriso", "ovmf_code", "ovmf_vars"):
        setattr(options, name, getattr(options, name).resolve(strict=True))
    if options.output_directory:
        directory = options.output_directory.resolve()
        directory.mkdir(parents=True, exist_ok=False)
        exercise(options, directory)
        print(f"Boot proof: {directory / 'boot-results.json'}")
    else:
        directory = Path(tempfile.mkdtemp(prefix="zsharp-kernel-boot-"))
        try:
            exercise(options, directory)
        except BaseException:
            print(f"Preserved failed boot proof: {directory}")
            raise
        else:
            shutil.rmtree(directory)


if __name__ == "__main__":
    main()
