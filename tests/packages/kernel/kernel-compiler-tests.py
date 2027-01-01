"""Typed freestanding frontend/C semantics; QEMU boot is tested separately.

Executable modules retain type.script; Kernel.zkern entry-file configuration
is covered by ISO packaging tests. Generated C is linked to an owned hosted
stub solely to check semantics without privileged I/O, not kernel boot.
"""
import argparse
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile


RUNTIME_STUB = r'''
#include "zsharp_kernel_runtime.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
extern void zsharp_kernel_main(void);
void zk_serial_write(const char *s) { fputs(s, stdout); }
void zk_serial_number(uint64_t v) { printf("%" PRIu64, v); }
void zk_console_write(const char *s) { zk_serial_write(s); }
void zk_console_number(uint64_t v) { zk_serial_number(v); }
void zk_graphics_clear(uint32_t rgb) { printf("CLEAR:%" PRIu32 "\n", rgb); }
void zk_graphics_rectangle(uintptr_t x, uintptr_t y, uintptr_t w, uintptr_t h, uint32_t rgb) {
    printf("RECT:%" PRIuPTR ",%" PRIuPTR ",%" PRIuPTR ",%" PRIuPTR ",%" PRIu32 "\n", x, y, w, h, rgb);
}
void zk_graphics_circle(uintptr_t x, uintptr_t y, uintptr_t radius, uint32_t rgb) {
    printf("CIRCLE:%" PRIuPTR ",%" PRIuPTR ",%" PRIuPTR ",%" PRIu32 "\n", x, y, radius, rgb);
}
void zk_graphics_text(uintptr_t x, uintptr_t y, const char *text, uint32_t rgb, uintptr_t scale) {
    printf("TEXT:%" PRIuPTR ",%" PRIuPTR ",%s,%" PRIu32 ",%" PRIuPTR "\n", x, y, text, rgb, scale);
}
void zk_graphics_number(uintptr_t x, uintptr_t y, uint64_t value, uint32_t rgb, uintptr_t scale) {
    printf("NUMBER:%" PRIuPTR ",%" PRIuPTR ",%" PRIu64 ",%" PRIu32 ",%" PRIuPTR "\n", x, y, value, rgb, scale);
}
bool zk_input_key_down(uint16_t code) { return code == 30 || code == 75; }
void zk_time_sleep_ms(uint32_t milliseconds) { printf("SLEEP:%" PRIu32 "\n", milliseconds); }
uint8_t zk_io_read8(uint16_t p) { return (uint8_t)p; }
uint16_t zk_io_read16(uint16_t p) { return p; }
uint32_t zk_io_read32(uint16_t p) { return p; }
void zk_io_write8(uint16_t p, uint8_t v) { (void)p; (void)v; }
void zk_io_write16(uint16_t p, uint16_t v) { (void)p; (void)v; }
void zk_io_write32(uint16_t p, uint32_t v) { (void)p; (void)v; }
uint8_t zk_memory_read8(uintptr_t p) { return *(volatile uint8_t *)p; }
uint16_t zk_memory_read16(uintptr_t p) { return *(volatile uint16_t *)p; }
uint32_t zk_memory_read32(uintptr_t p) { return *(volatile uint32_t *)p; }
uint64_t zk_memory_read64(uintptr_t p) { return *(volatile uint64_t *)p; }
void zk_memory_write8(uintptr_t p, uint8_t v) { *(volatile uint8_t *)p = v; }
void zk_memory_write16(uintptr_t p, uint16_t v) { *(volatile uint16_t *)p = v; }
void zk_memory_write32(uintptr_t p, uint32_t v) { *(volatile uint32_t *)p = v; }
void zk_memory_write64(uintptr_t p, uint64_t v) { *(volatile uint64_t *)p = v; }
uintptr_t zk_boot_direct_map_offset(void) { return 0; }
uintptr_t zk_boot_memory_map_count(void) { return 1; }
uint64_t zk_boot_memory_map_base(uintptr_t i) { (void)i; return 4096; }
uint64_t zk_boot_memory_map_length(uintptr_t i) { (void)i; return 4096; }
uint64_t zk_boot_memory_map_type(uintptr_t i) { (void)i; return 0; }
uintptr_t zk_boot_framebuffer_address(void) { return 0; }
uintptr_t zk_boot_framebuffer_width(void) { return 0; }
uintptr_t zk_boot_framebuffer_height(void) { return 0; }
uintptr_t zk_boot_framebuffer_pitch(void) { return 0; }
_Noreturn void zk_cpu_halt(void) { exit(90); }
void zk_cpu_pause(void) {}
_Noreturn void zk_test_exit(uint32_t code) { exit((int)code); }
_Noreturn void zk_trap(const char *why) { fprintf(stderr, "KERNEL_TRAP:%s\n", why); exit(77); }
int main(void) { zsharp_kernel_main(); return 0; }
'''


def kernel(body, *, functions='', globals=''):
    return ('zsharp = type.script\nnoticed room Kernel[] (\n' + globals + '\n' +
            functions + '\n noticed brain Start[] (\n' + body + '\n )\n)\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--cc', default=shutil.which('cc') or shutil.which('gcc'))
    parser.add_argument('--sanitize', action='store_true')
    options = parser.parse_args()
    if not options.cc:
        print('Kernel compiler tests require a host C compiler.')
        return 77
    binary = options.binary.resolve(strict=True)
    source_root = Path(__file__).resolve().parents[3]
    checks = 0
    can_execute = platform.machine().lower() in ('x86_64', 'amd64')
    with tempfile.TemporaryDirectory(prefix='zsharp-kernel-compiler-') as temporary:
        scratch = Path(temporary)
        environment = os.environ.copy()
        for name in tuple(environment):
            if name.startswith('ZSHARP_'):
                environment.pop(name)
        for name in ('config', 'data', 'cache', 'state', 'runtime', 'tmp'):
            (scratch / name).mkdir(mode=0o700)
        for key, name in [('XDG_CONFIG_HOME', 'config'), ('XDG_DATA_HOME', 'data'),
                          ('XDG_CACHE_HOME', 'cache'), ('XDG_STATE_HOME', 'state'),
                          ('XDG_RUNTIME_DIR', 'runtime'), ('TMPDIR', 'tmp')]:
            environment[key] = str(scratch / name)
        environment.update(ZSHARP_SKIP_UPDATE_CHECK='1', ZSHARP_SKIP_DESKTOP_INTEGRATION='1',
                           PYTHONDONTWRITEBYTECODE='1')
        stub = scratch / 'runtime-stub.c'
        stub.write_text(RUNTIME_STUB)

        def emit(label, modules, *, failure=None, entry='Main:Kernel:Start', preserve_output=False,
                 package_dependencies=None):
            nonlocal checks
            directory = scratch / label
            directory.mkdir()
            output = directory / 'kernel.c'
            if preserve_output:
                output.write_text('previous verified output\n')
            arguments = [str(binary), 'kernel-emit', str(output), '-' if entry is None else entry]
            for package, dependencies in (package_dependencies or {}).items():
                value = dependencies if isinstance(dependencies, str) else ','.join(dependencies)
                arguments += ['--kernel-package', package + '=' + value]
            items = modules.items() if hasattr(modules, 'items') else modules
            for index, (module, source) in enumerate(items):
                path = directory / 'sources' / str(index) / (module + '.zsharp')
                path.parent.mkdir(parents=True, exist_ok=True)
                if isinstance(source, bytes):
                    path.write_bytes(source)
                else:
                    path.write_text(source)
                arguments.append(module + '=' + str(path))
            result = subprocess.run(arguments, cwd=directory, env=environment,
                                    capture_output=True, text=True, timeout=15)
            logs = result.stdout + result.stderr
            assert result.returncode >= 0, (label, 'compiler crashed', logs)
            if failure is not None:
                assert result.returncode != 0, (label, logs)
                if preserve_output:
                    assert output.read_text() == 'previous verified output\n', (label, logs)
                else:
                    assert not output.exists(), (label, logs)
                assert re.search(failure, logs, re.I), (label, failure, logs)
            else:
                assert result.returncode == 0 and output.exists(), (label, logs)
                generated = output.read_text()
                assert '#include "zsharp_kernel_runtime.h"' in generated
                assert ('void zsharp_kernel_main(void)' in generated) == (entry is not None)
                assert 'ZSharpProgram' not in generated and 'zsharp_vm_' not in generated
            checks += 1
            return directory, output, logs

        def execute(label, modules, *, expected='', exit_code=0,
                    package_dependencies=None, entry='Main:Kernel:Start'):
            nonlocal checks
            directory, generated, _ = emit(label, modules, entry=entry,
                                           package_dependencies=package_dependencies)
            if not can_execute:
                return
            executable = directory / 'semantics'
            command = [options.cc, '-std=c17', '-O2', '-fwrapv', '-fno-strict-aliasing',
                       '-Wall', '-Wextra', '-Werror', '-I', str(source_root / 'native/kernel'),
                       str(generated), str(stub), '-o', str(executable)]
            if options.sanitize:
                command += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
            compiled = subprocess.run(command, env=environment, capture_output=True, text=True, timeout=45)
            assert compiled.returncode == 0, (label, compiled.stdout, compiled.stderr, generated.read_text())
            result = subprocess.run([str(executable)], env=environment, capture_output=True, text=True, timeout=10)
            assert result.returncode == exit_code, (label, result.returncode, result.stdout, result.stderr)
            assert result.stdout == expected, (label, result.stdout, result.stderr)
            if exit_code == 77:
                assert 'KERNEL_TRAP:' in result.stderr, (label, result.stderr)
            assert 'runtime error:' not in result.stderr and 'AddressSanitizer' not in result.stderr, result.stderr
            checks += 1

        functions = '''
 noticed u64 Next[] (
  State = State + 1:
  feed(State):
 )
 noticed brain Guard[] (
  if[dead] (Kernel.serial.write("BAD_GUARD_BODY"):)
  Kernel.serial.write("BAD_GUARD_FALLTHROUGH"):
 )
 noticed status Touch[] (
  State = State + 1:
  feed(alive):
 )
'''
        body = r'''
 u64 Binary = State + Function.call(Main:Kernel:Next []):
 Kernel.serial.write("ORDER="):
 Kernel.serial.number(Binary):
 Kernel.serial.write("\n"):
 State = 1:
 u64 Arguments = Function.call(Util:Math:Add [State, Function.call(Main:Kernel:Next [])]):
 Kernel.serial.write("ARGS="):
 Kernel.serial.number(Arguments):
 Kernel.serial.write("\n"):
 State = 1:
 status Eager = dead and Function.call(Main:Kernel:Touch []):
 Kernel.serial.write("EAGER="):
 Kernel.serial.number(State):
 Kernel.serial.write("\n"):
 if[Eager == dead] () else(Kernel.test.exit(13):)
 u8 Small = 255:
 Small = Small + 1:
 u64 Wide = 18446744073709551615:
 Wide = Wide + 1:
 Kernel.serial.write("WRAP="):
 Kernel.serial.number(u64(Small)):
 Kernel.serial.number(Wide):
 Kernel.serial.write("\n"):
 i8 Signed = 127:
 Signed = Signed + i8(1):
 i64 Minimum = -9223372036854775808:
 i64 Quotient = Minimum / i64(2):
 if[Signed == i8(-128) and Quotient == -4611686018427387904] (
  Kernel.serial.write("SIGNED_OK\n"):
 ) else (Kernel.test.exit(11):)
 status Alive = alive:
 status Same = Alive == alive:
 if[Same] (Kernel.console.write("STATUS_OK\n"):) else (Kernel.test.exit(12):)
 u16 Bits = u16(0xABCD):
 u16 Masked = Kernel.bits.and(Bits, u16(255)):
 Kernel.serial.write("BITS="):
 Kernel.serial.number(u64(Masked)):
 Kernel.serial.write("\n"):
 u64 Cell = 0:
 usize Address = Kernel.memory.addressOf(Cell):
 Kernel.memory.write64(Address, 55):
 Kernel.serial.write("MEMORY="):
 Kernel.serial.number(Kernel.memory.read64(Address)):
 Kernel.serial.write("\n"):
 Kernel.memory.write64(Kernel.memory.addressOf(State), 88):
 Kernel.serial.write("GLOBAL="):
 Kernel.serial.number(State):
 Kernel.serial.write("\n"):
 u8 Index = 0:
 u64 Sum = 0:
 loop (
  Index = Index + 1:
  if[Index == 2] (continue:) else()
  Sum = Sum + u64(Index):
  if[Index >= 4] (loop.end:) else()
 )
 Kernel.serial.write("LOOP="):
 Kernel.serial.number(Sum):
 Kernel.serial.write("\n"):
 Function.call(Main:Kernel:Guard []):
 Kernel.serial.write("GUARD_OK\n"):
 Kernel.cpu.pause():
 Kernel.test.exit(0):
'''
        helper = '''zsharp = type.script
noticed room Math[] (
 noticed u64 Add[u64 A, u64 B] (feed(A + B):)
)
'''
        execute('semantics', {'Main': kernel(body, functions=functions, globals=' u64 State = 1:'), 'Util': helper},
                expected='ORDER=3\nARGS=3\nEAGER=2\nWRAP=00\nSIGNED_OK\nSTATUS_OK\nBITS=205\nMEMORY=55\nGLOBAL=88\nLOOP=8\nGUARD_OK\n')
        execute('casts-bounds', {'Main': kernel(r'''
 u8 Low = u8(256):
 u64 All = u64(-1):
 i8 Negative = -128:
 u8 Back = u8(Negative):
 Kernel.serial.number(u64(Low)):
 Kernel.serial.write(","):
 Kernel.serial.number(All):
 Kernel.serial.write(","):
 Kernel.serial.number(u64(Back)):
 Kernel.test.exit(0):
''')}, expected='0,18446744073709551615,128')
        execute('bits-shifts', {'Main': kernel(r'''
 u8 Value = 129:
 usize Count = 1:
 Kernel.serial.number(u64(Kernel.bits.shiftLeft(Value, Count))):
 Kernel.serial.write(","):
 Kernel.serial.number(u64(Kernel.bits.shiftRight(Value, Count))):
 Kernel.serial.write(","):
 Kernel.serial.number(u64(Kernel.bits.not(Value))):
 Kernel.test.exit(0):
''')}, expected='2,64,126')
        execute('literal-escape', {'Main': kernel(r'''
 Kernel.serial.write("quote=\" slash=\\ newline=\n UTF8=Ω */"):
 Kernel.test.exit(0):
''')}, expected='quote=" slash=\\ newline=\n UTF8=Ω */')
        execute('graphics-input-time', {'Main': kernel(r'''
 Kernel.graphics.clear(0x123456):
 Kernel.graphics.rectangle(1, 2, 3, 4, 0xABCDEF):
 Kernel.graphics.circle(5, 6, 7, 0xFF8800):
 Kernel.graphics.text(8, 9, "ZOS \"level\" Ω", 0xFFFFFF, 2):
 Kernel.graphics.number(10, 11, 18446744073709551615, 0x00FF00, 3):
 status Left = Kernel.input.keyDown(0x4B):
 status Space = Kernel.input.keyDown(0x39):
 if[Left and not Space] (Kernel.serial.write("KEYS_OK\n"):) else(Kernel.test.exit(19):)
 Kernel.time.sleepMs(16):
 Kernel.test.exit(0):
''')}, expected='CLEAR:1193046\nRECT:1,2,3,4,11259375\nCIRCLE:5,6,7,16746496\n'
                'TEXT:8,9,ZOS "level" Ω,16777215,2\nNUMBER:10,11,18446744073709551615,65280,3\n'
                'KEYS_OK\nSLEEP:16\n')
        execute('five-argument-order', {'Main': kernel(r'''
 Kernel.graphics.rectangle(
  Function.call(Main:Kernel:Step []),
  Function.call(Main:Kernel:Step []),
  Function.call(Main:Kernel:Step []),
  Function.call(Main:Kernel:Step []),
  u32(Function.call(Main:Kernel:Step []))
 ):
 Kernel.serial.number(Sequence):
 Kernel.test.exit(0):
''', globals='usize Sequence = 0:', functions='''
 noticed usize Step[] (
  Sequence = Sequence + 1:
  feed(Sequence):
 )
''')}, expected='RECT:1,2,3,4,5\n5')
        for label, body in [
            ('runtime-div-zero', 'u64 A = 3:\nu64 B = 0:\nu64 X = A / B:'),
            ('runtime-rem-zero', 'u64 A = 3:\nu64 B = 0:\nu64 X = A % B:'),
            ('runtime-signed-overflow', 'i64 A = -9223372036854775808:\ni64 B = -1:\ni64 X = A / B:'),
            ('runtime-small-overflow', 'i8 A = -128:\ni8 B = -1:\ni8 X = A / B:'),
            ('runtime-shift-range', 'u8 A = 1:\nusize B = 8:\nu8 X = Kernel.bits.shiftLeft(A, B):'),
        ]:
            execute(label, {'Main': kernel(body)}, exit_code=77)

        accesses = ['u64 Cell = 0:', 'usize P = Kernel.memory.addressOf(Cell):']
        calls = []
        for group in ('ram', 'mmio'):
            for width in (8, 16, 32, 64):
                accesses += [f'Kernel.{group}.write{width}(P, 1):',
                             f'u{width} Value{group}{width} = Kernel.{group}.read{width}(P):']
                calls += [f'zk_{group}_write{width}', f'zk_{group}_read{width}']
        accesses += ['Kernel.dma.writeBarrier():', 'Kernel.dma.readBarrier():', 'Kernel.dma.barrier():']
        calls += ['zk_dma_write_barrier', 'zk_dma_read_barrier', 'zk_dma_barrier']
        _, generated, _ = emit('memory-access', {'Main': kernel('\n'.join(accesses))})
        source = generated.read_text()
        for call in calls:
            assert call + '(' in source, call

        negatives = [
            ('literal-range', kernel('u8 Value = 256:'), 'fit|range'),
            ('signed-range', kernel('i8 Value = 128:'), 'fit|range'),
            ('negative-unsigned', kernel('u8 Value = -1:'), 'negative|fit'),
            ('literal-overflow', kernel('u64 Value = 18446744073709551616:'), 'literal|u64|range'),
            ('implicit-narrow', kernel('u64 A = 1:\nu8 B = A:'), 'convert|narrow|cast'),
            ('sign-conversion', kernel('i8 A = -1:\nu64 B = A:'), 'convert|cast'),
            ('constant-div-zero', kernel('u64 Value = 1 / 0:'), 'zero'),
            ('constant-shift-range', kernel('u8 X = Kernel.bits.shiftLeft(u8(1), 8):'), 'shift'),
            ('signed-bits', kernel('i8 A = -1:\ni8 B = Kernel.bits.not(A):'), 'unsigned'),
            ('wrong-argument', kernel('Function.call(Util:Math:Add [1]):'), 'argument'),
            ('graphics-arity', kernel('Kernel.graphics.rectangle(1, 2, 3, 4):'), '5 arguments'),
            ('graphics-text-arity', kernel('Kernel.graphics.text(0, 0, "ZOS", 1):'), '5 arguments'),
            ('graphics-color-range', kernel('Kernel.graphics.clear(4294967296):'), 'fit|range'),
            ('graphics-color-narrow', kernel('u64 Color = 1:\nKernel.graphics.clear(Color):'), 'convert|cast'),
            ('graphics-coordinate-sign', kernel('i32 X = -1:\nKernel.graphics.rectangle(X, 0, 1, 1, 1):'), 'convert|cast'),
            ('graphics-text-literal', kernel('u64 Label = 1:\nKernel.graphics.text(0, 0, Label, 1, 1):'), 'literal'),
            ('input-scan-range', kernel('status Down = Kernel.input.keyDown(65536):'), 'fit|range'),
            ('input-status-result', kernel('u8 Down = Kernel.input.keyDown(30):'), 'convert|status'),
            ('sleep-range', kernel('Kernel.time.sleepMs(4294967296):'), 'fit|range'),
            ('sleep-type', kernel('Kernel.time.sleepMs(alive):'), 'convert|status'),
            ('unknown-local', kernel('Kernel.serial.number(Missing):'), 'unknown'),
            ('address-needs-lvalue', kernel('usize P = Kernel.memory.addressOf(1 + 2):'), 'addressOf|name'),
            ('ram-bad-width', kernel('u16 V = 0:\nKernel.ram.write8(0, V):'), 'convert|narrow|cast'),
            ('mmio-no-address', kernel('u32 V = Kernel.mmio.read32():'), 'requires 1 argument'),
            ('dma-bad-arity', kernel('Kernel.dma.barrier(1):'), 'requires 0 arguments'),
            ('duplicate-local', kernel('u8 A = 1:\nu8 A = 2:'), 'duplicate'),
            ('not-status', kernel('if[1] () else()'), 'convert|status'),
            ('break-outside', kernel('loop.end:'), 'loop'),
            ('continue-outside', kernel('continue:'), 'loop'),
            ('valued-guard', kernel('Function.call(Main:Kernel:Value []):',
                                   functions='noticed u64 Value[] (if[alive] () feed(1):)'), 'guard|else'),
            ('missing-return', kernel('', functions='noticed u64 Value[] (u8 A = 1:)'), 'feed|return'),
            ('text-local', kernel('text Name = "host text":'), 'unsupported|kernel|fixed|type|text'),
            ('number-local', kernel('number Value = 1:'), 'unsupported|kernel|fixed|type|number'),
            ('dynamic-array', kernel('u8 Bytes() = (1, 2):'), 'array|kernel|unsupported|expected'),
            ('host-import', 'zsharp = type.script\nnoticed room Kernel[] (\nimport ZSharp.File():\nnoticed brain Start[] ()\n)', 'import|unsupported|kernel'),
            ('library-import', 'zsharp = type.script\nnoticed room Kernel[] (\nimport Other:Math():\nnoticed brain Start[] ()\n)', 'import|unsupported|kernel'),
            ('nul-literal', kernel(r'Kernel.serial.write("x\0y"):'), 'NUL|escape|unsupported'),
            ('host-file', kernel('File.write("must-not-exist", "x"):'), 'unsupported|unknown|kernel'),
            ('foreign-call', kernel('Function.call(py:Main:Room:Run []):'), 'unsupported|kernel|target|expected'),
            ('kernel-config-as-code', 'zsharp = type.kernel\nnoticed room Kernel[] (noticed brain Start[] ())', 'type.script|Kernel.zkern'),
            ('settings-as-code', 'zsharp = type.settings\nnoticed room Kernel[] (noticed brain Start[] ())', 'type.script|Kernel.zkern'),
            ('bytecode', b'ZSBC\x00\x01\x00not source', 'kernel|source|invalid|expected'),
        ]
        for label, source, diagnostic in negatives:
            emit(label, {'Main': source, 'Util': helper}, failure=diagnostic)
        emit('preserve-output', {'Main': kernel('u8 X = 999:')},
             failure='fit|range', preserve_output=True)
        emit('source-cap', {f'M{index}': kernel('') for index in range(129)},
             failure='128|source', preserve_output=True)
        emit('source-cap-maximum', {'Main': kernel(''),
             **{f'M{index}': kernel('') for index in range(127)}})
        emit('private-function', {'Main': kernel('Function.call(Util:Math:Add [1, 2]):'),
                                 'Util': helper.replace('noticed u64 Add', 'silent u64 Add')},
             failure='private|visible|noticed')
        emit('private-entry', {'Main': kernel('').replace('noticed brain Start', 'silent brain Start')},
             failure='entry|noticed')
        emit('nonvoid-entry', {'Main': kernel('').replace('noticed brain Start[]', 'noticed u64 Start[]').replace(' )\n)', ' feed(1):\n )\n)')},
             failure='entry|brain')

        def library(pid, state, extra=''):
            return f'''zsharp = type.script
noticed room Kernel[] (
 u64 State = {state}:
 silent u64 Hidden[] (feed(State):)
 noticed u64 Read[] (feed(Function.call(Main:Kernel:Hidden [])):)
 noticed u64 Relative[] (feed(Function.call(Main:Kernel:Read [])):)
 noticed u64 Self[] (feed(Function.call({pid}.Main:Kernel:Read [])):)
 noticed brain Start[] (Kernel.serial.write("LIBRARY_START_MUST_NOT_RUN"):)
 {extra}
)
'''

        package_modules = {
            # Libraries intentionally precede the root and reuse its module
            # and room names. Root entry and relative library calls must not
            # depend on the order of source descriptors.
            'accounts/Main': library('accounts', 11, '''
noticed u64 Dotted[] (feed(Function.call(Drivers.Serial:UART:Read [])):)
noticed u64 Dependency[] (feed(Function.call(desktop.Main:Kernel:Read [])):)
'''),
            'desktop/Main': library('desktop', 22),
            'accounts/Drivers.Serial': 'zsharp = type.script\nnoticed room UART[] (noticed u64 Read[] (feed(33):))',
            'desktop/Drivers.Serial': 'zsharp = type.script\nnoticed room UART[] (noticed u64 Read[] (feed(44):))',
            'Main': kernel('''
Kernel.serial.number(Function.call(Main:Kernel:Read [])):
Kernel.serial.write(","):
Kernel.serial.number(Function.call(accounts.Main:Kernel:Read [])):
Kernel.serial.write(","):
Kernel.serial.number(Function.call(accounts.Main:Kernel:Relative [])):
Kernel.serial.write(","):
Kernel.serial.number(Function.call(accounts.Main:Kernel:Self [])):
Kernel.serial.write(","):
Kernel.serial.number(Function.call(accounts.Main:Kernel:Dotted [])):
Kernel.serial.write(","):
Kernel.serial.number(Function.call(accounts.Main:Kernel:Dependency [])):
Kernel.test.exit(0):
''', functions='noticed u64 Read[] (feed(State):)', globals='u64 State = 900:')
        }
        package_graph = {'': ['accounts'], 'accounts': ['desktop'], 'desktop': []}
        execute('package-namespaces', package_modules, package_dependencies=package_graph,
                expected='900,11,11,11,33,22')
        root_direct = dict(package_modules)
        root_direct['Main'] = kernel('Kernel.serial.number(Function.call(desktop.Main:Kernel:Self [])):\nKernel.test.exit(0):')
        execute('root-direct-package', root_direct,
                package_dependencies={**package_graph, '': ['accounts', 'desktop']}, expected='22')
        emit('root-transitive-denied', root_direct, package_dependencies=package_graph,
             failure='undeclared|unknown|unsupported')
        emit('library-root-permission-not-inherited', package_modules,
             package_dependencies={'': ['accounts', 'desktop'], 'accounts': [], 'desktop': []},
             failure='undeclared|unknown|unsupported')
        no_root_fallback = {
            'Main': kernel('', functions='noticed u64 Read[] (feed(99):)'),
            'accounts/Worker': 'zsharp = type.script\nnoticed room Kernel[] (noticed u64 Read[] (feed(Function.call(Main:Kernel:Read [])):))'
        }
        emit('library-relative-cannot-reach-root', no_root_fallback,
             package_dependencies={'': ['accounts'], 'accounts': []},
             failure='undeclared|unknown|unsupported')
        hidden = dict(package_modules)
        hidden['Main'] = kernel('Kernel.serial.number(Function.call(accounts.Main:Kernel:Hidden [])):')
        emit('private-package-function', hidden, package_dependencies=package_graph,
             failure='private|visible|noticed')
        emit('dependency-cannot-be-entry', package_modules, package_dependencies=package_graph,
             entry='accounts.Main:Kernel:Start', failure='root|entry')
        emit('library-main-cannot-supply-root-entry', {'accounts/Main': library('accounts', 11)},
             package_dependencies={'accounts': []}, failure='root|entry')
        shadow_modules = {
            'Main': kernel('Kernel.serial.number(Function.call(accounts.Main:Kernel:Read [])):\nKernel.test.exit(0):'),
            'accounts/Main': 'zsharp = type.script\nnoticed room Kernel[] (noticed u64 Read[] (feed(Function.call(desktop.Main:Kernel:Read [])):))',
            'accounts/desktop.Main': 'zsharp = type.script\nnoticed room Kernel[] (noticed u64 Read[] (feed(77):))',
            'desktop/Main': library('desktop', 22),
        }
        execute('package-local-module-first', shadow_modules, package_dependencies=package_graph, expected='77')
        shadow_modules['accounts/desktop.Main'] = 'zsharp = type.script\nnoticed room Kernel[] (noticed u64 Different[] (feed(77):))'
        emit('local-module-missing-member-no-fallback', shadow_modules,
             package_dependencies=package_graph, failure='undeclared|unknown|unsupported')
        emit('package-module-duplicate',
             [('Main', kernel('')), ('accounts/Main', library('accounts', 11)),
              ('accounts/Main', library('accounts', 12))],
             package_dependencies={'': ['accounts'], 'accounts': []}, failure='duplicate')
        emit('missing-package-metadata-target', {'Main': kernel('')},
             package_dependencies={'': ['ghost']}, failure='missing|package|dependency')
        library_modules = {
            name: text.replace(' noticed brain Start[] (Kernel.serial.write("LIBRARY_START_MUST_NOT_RUN"):)', '')
            for name, text in package_modules.items() if '/' in name
        }
        directory, generated, _ = emit('standalone-library-no-entry', library_modules, entry=None,
                                       package_dependencies={'accounts': ['desktop'], 'desktop': []})
        if can_execute:
            compiled = subprocess.run([options.cc, '-std=c17', '-Wall', '-Wextra', '-Werror',
                                       '-ffreestanding', '-I', str(source_root / 'native/kernel'),
                                       '-c', str(generated), '-o', str(directory / 'library.o')],
                                      capture_output=True, text=True, timeout=45, env=environment)
            assert compiled.returncode == 0, compiled.stdout + compiled.stderr
            checks += 1
        malformed_library = dict(library_modules)
        malformed_library['accounts/Invalid'] = 'zsharp = type.script\nnoticed room Kernel[] (noticed brain Invalid[] (number HostValue = 1:))'
        emit('library-mode-still-validates-all-source', malformed_library, entry=None,
             package_dependencies={'accounts': ['desktop'], 'desktop': []},
             failure='unsupported|fixed|number')
        emit('library-mode-cannot-bypass-dependency-scope', root_direct, entry=None,
             package_dependencies=package_graph, failure='undeclared|unknown|unsupported')
        _, _, diagnostic = emit('source-diagnostic', {'Main': kernel(''),
            'Bad': 'zsharp = type.script\nnoticed room Broken[] (\n noticed brain Inspect[] (\n  u8 BadValue = 999:\n )\n)\n'},
             failure='fit|range')
        assert 'Bad.zsharp' in diagnostic and re.search(r'\b[1-9][0-9]*:[1-9][0-9]*\b', diagnostic), diagnostic
        checks += 1
        alias_directory = scratch / 'source-output-aliases'
        alias_directory.mkdir()
        original = alias_directory / 'Main.zsharp'
        original.write_text(kernel(''))
        original_bytes = original.read_bytes()
        aliases = [original]
        for name, create in [('hardlink.c', os.link), ('symlink.c', os.symlink)]:
            alias = alias_directory / name
            try:
                create(original, alias)
            except OSError:
                continue
            aliases.append(alias)
        for alias in aliases:
            result = subprocess.run([str(binary), 'kernel-emit', str(alias),
                                     'Main:Kernel:Start', 'Main=' + str(original)],
                                    env=environment, capture_output=True, text=True, timeout=15)
            assert result.returncode == 1 and 'input source file' in result.stderr, result.stderr
            assert original.read_bytes() == original_bytes and alias.read_bytes() == original_bytes
            checks += 1
    print(f'Kernel compiler checks passed: {checks} (hosted semantic stub; real QEMU boot tested separately)')
    if not can_execute:
        print('Host-execution checks skipped: guest profile is x86_64.')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
