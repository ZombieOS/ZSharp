"""Compile named Z# imports and exports against the same native object in two source orders."""

import argparse
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile


SDK = Path(__file__).resolve().parents[3] / "native/kernel"
HEADER = """\
#include "zsharp_kernel_runtime.h"

void zsharp_kernel_main(void);
typedef bool (*accept_fn)(void *, uint32_t);
uint32_t host_exchange(void *, uintptr_t *, accept_fn);
void host_report(uint32_t);
bool abi_accept(void *, uint32_t);
bool abi_decode(int8_t, uint16_t, int32_t, uint64_t, uint32_t *);
uint32_t abi_invoke(uintptr_t);
"""

NATIVE = r'''
#include "abi.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Noreturn void zk_trap(const char *reason) { puts(reason); abort(); }
uint8_t zk_memory_read8(uintptr_t p) { return *(const uint8_t *)p; }
void zk_memory_write8(uintptr_t p, uint8_t b) { *(uint8_t *)p = b; }
void zk_memory_write32(uintptr_t p, uint32_t n) { memcpy((void *)p, &n, sizeof n); }

static unsigned calls, reports;
uint32_t host_exchange(void *data, uintptr_t *size, accept_fn reply) {
    const uint8_t message[] = {0x41, 0, 0x80, 0xff};
    assert(data && reply && calls < 2);
    memcpy(data, message, sizeof message);
    if (calls == 0) {
        assert(size && !*size);
        *size = UINT64_C(0x1234567800000004);
    } else {
        assert(size == NULL);
    }
    assert(reply(data, sizeof message));
    const uint8_t *bytes = data;
    assert(bytes[0] == 0x41 && bytes[1] == (calls ? 0x59 : 0x5a));
    assert(bytes[2] == 0x80 && bytes[3] == 0xff);
    return ++calls;
}

void host_report(uint32_t result) {
    assert(calls == 2 && result == 3);
    ++reports;
}

static uint32_t show(uintptr_t address, uint32_t value) {
    const uint16_t *text = (const uint16_t *)address;
    /* A BMP code point, a surrogate pair and the terminator. */
    assert(text[0] == 0x03A9 && text[1] == 0xD83C && text[2] == 0xDF0D && text[3] == 0);
    return value + 1;
}

int main(void) {
    assert(abi_invoke((uintptr_t)show) == 42);
    zsharp_kernel_main();
    assert(calls == 2 && reports == 1);
    uint8_t data[] = {0x41, 0, 0x80, 0xff};
    assert(!abi_accept(data, 0) && !data[1]);
    assert(abi_accept(data, sizeof data) && data[1] == 0x5a);
    uint32_t result = 0;
    assert(abi_decode(-7, 65000, -1234567, UINT64_C(0xfedcba9876543210), &result));
    assert(result == UINT32_C(0x87654321));
    puts("ABI round trip OK");
    return 0;
}
'''

ENTRY = """
noticed room Kernel[] (
    silent brain Report[u32 Result] import[host_report]:
    noticed brain Start[] (
        Function.call(Main:Kernel:Report [Function.call(Main:Channel:Transfer [])]):
    )
)
"""

CHANNEL = [
    """
    silent u32 Show[usize Text, u32 Value] import[host_show_signature]:
    noticed u32 Invoke[usize Address] export[abi_invoke] (
        feed(Function.invoke(Channel:Show, Address [Kernel.memory.utf16("Ω🌍"), 41])):
    )
    """,
    """
    silent u32 Exchange[buffer Data, out[usize] Size, callback[Channel:Accept] Reply] import[host_exchange]:
    """,
    """
    noticed u32 Transfer[] (
        u32 Data = 0:
        usize Size = 0:
        usize Address = Kernel.memory.addressOf(Data):
        u32 First = Function.call(Main:Channel:Exchange [Address, Kernel.memory.addressOf(Size), Function.address(Channel:Accept)]):
        if[Size != 0x1234567800000004 or Kernel.memory.read8(Address + 1) != 0x5a] (feed(0):) else()
        u32 Second = Function.call(Main:Channel:Exchange [Address, 0, Function.address(Channel:Alternate)]):
        feed(First + Second):
    )
    """,
    """
    noticed status Accept[buffer Data, u32 Size] export[abi_accept] (
        if[Size != 4] (feed(dead):) else()
        if[Kernel.memory.read8(Data + 1) != 0 or Kernel.memory.read8(Data + 3) != 0xff] (feed(dead):) else()
        Kernel.memory.write8(Data + 1, 0x5a):
        feed(alive):
    )
    """,
    """
    silent status Alternate[buffer Data, u32 Size] (
        Kernel.memory.write8(Data + 1, 0x59):
        feed(Size == 4):
    )
    """,
    """
    silent status Decode[i8 A, u16 B, i32 C, u64 D, out[u32] Result] export[abi_decode] (
        Kernel.memory.write32(Result, 0x87654321):
        feed(A == -7 and B == 65000 and C == -1234567 and D == 0xfedcba9876543210):
    )
    """,
]


def programs():
    for reverse in (False, True):
        members = reversed(CHANNEL) if reverse else CHANNEL
        channel = "noticed room Channel[] (\n" + "".join(members) + ")\n"
        yield "zsharp = type.script\n" + (channel + ENTRY if reverse else ENTRY + channel)


def invalid_members():
    yield "null function pointer", "null", """
        brain Native[] import[ffi_call]:
        brain Bad[] (Function.invoke(Kernel:Native, 0 []):)
    """
    yield "invalid signature", "signature", """
        brain Bad[usize Address] (Function.invoke(Kernel:Start, Address []):)
    """
    yield "indirect arity", "requires", """
        brain Native[u8 Index] import[ffi_call]:
        brain Bad[usize Address] (Function.invoke(Kernel:Native, Address []):)
    """
    yield "invalid utf16", "literal", "brain Bad[] (usize Value = Kernel.memory.utf16(42):)"
    for name in ("zsharp_kernel_main", "zk_serial_write", "z_f_42", "switch", "bad-name", "123",
                 "UINT32_MAX", "uint_fast16_t", "INT64_C"):
        yield "invalid symbol " + name, "symbol|identifier", f"brain Bind[] import[{name}]:"
    yield "duplicate export", "duplicate", "brain A[] export[same] () brain B[] export[same] ()"
    yield "import/export collision", "conflict", "brain A[] import[same]: brain B[] export[same] ()"
    for first, second in (("u32", "u64"), ("usize", "buffer"), ("out[u8]", "out[u64]")):
        yield f"conflicting imports {first}/{second}", "conflict", (
            f"brain A[{first} P] import[native_io]: brain B[{second} P] import[native_io]:")
    yield "import with a body", "import", "brain A[] import[host_fn] ()"
    yield "missing export body", "block|body", "brain A[] export[missing]:"
    yield "invalid out type", "out|scalar", "brain A[out[brain] P] import[get_value]:"
    yield "out type mismatch", "out|address", """
        brain Read[out[usize] Size] import[host_read]:
        brain Bad[] (u32 Small = 0: Function.call(Main:Kernel:Read [Kernel.memory.addressOf(Small)]):)
    """
    yield "unknown callback", "callback", "brain Apply[callback[Kernel:Absent] Fn] import[apply]:"
    yield "import used as callback", "callback", """
        brain Native[] import[other_fn]:
        brain Apply[callback[Kernel:Native] Fn] import[apply]:
    """
    yield "callback on export", "callback", "brain Apply[callback[Kernel:Start] Fn] export[apply] ()"
    yield "callback stored as integer", "callback|address", """
        brain Bad[] (usize Value = Function.address(Kernel:Start):)
    """
    yield "conflicting callback imports", "conflict", """
        brain Accept[buffer Data] ()
        brain Different[usize Data] ()
        brain A[callback[Kernel:Accept] Fn] import[apply]:
        brain B[callback[Kernel:Different] Fn] import[apply]:
    """
    callback = """
        status Accept[buffer Data] (feed(alive):)
        brain Apply[callback[Kernel:Accept] Fn] import[apply]:
    """
    for label, argument in (
        ("raw address", "usize(12)"),
        ("undefined target", "Function.address(Kernel:Unknown)"),
        ("wrong return", "Function.address(Kernel:WrongResult)"),
        ("wrong argument", "Function.address(Kernel:WrongArg)"),
        ("wrong arity", "Function.address(Kernel:WrongArity)"),
    ):
        yield "callback " + label, "callback", callback + f"""
            u8 WrongResult[buffer Data] (feed(1):)
            status WrongArg[usize Data] (feed(alive):)
            status WrongArity[] (feed(alive):)
            brain Bad[] (Function.call(Main:Kernel:Apply [{argument}]):)
        """


def invalid_programs():
    for label, diagnostic, members in invalid_members():
        yield label, diagnostic, ("zsharp = type.script\nnoticed room Kernel[] (\n"
                                  "  noticed brain Start[] ()\n" + members + "\n)\n")
    yield "imported entry", "entry", "zsharp = type.script\nnoticed room Kernel[] (brain Start[] import[native_entry]:)"
    yield "private callback", "callback|private", """zsharp = type.script
        noticed room Channel[] (silent brain Hidden[] ())
        noticed room Kernel[] (
            brain Apply[callback[Kernel:Start] Fn] import[apply]:
            brain Start[] (Function.call(Main:Kernel:Apply [Function.address(Channel:Hidden)]):)
        )
    """


def check(binary, compiler, root):
    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.update(ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", PYTHONDONTWRITEBYTECODE="1")

    def run(command, label, *, reject=None):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True,
                                encoding="utf-8", errors="replace", timeout=45)
        output = result.stdout + result.stderr
        if reject:
            assert result.returncode == 1, (label, result.returncode, output)
            assert re.search(r"kernel error:[1-9]\d*:[1-9]\d*: .*Main\.zsharp:", output), (label, output)
            assert re.search(reject, output, re.IGNORECASE), (label, reject, output)
        else:
            assert result.returncode == 0, (label, result.returncode, output)
        return output

    if compiler:
        (root / "abi.h").write_text(HEADER, encoding="utf-8")
        (root / "host.c").write_text(NATIVE, encoding="utf-8")
        cc = [compiler, "-std=c17", "-O2", "-fwrapv", "-Wall", "-Wextra", "-Werror", "-I", SDK]
        run(cc + ["-c", "host.c", "-o", "host.o"], "compile independent native fixture")

    emit = [binary, "kernel-emit", "kernel.c", "Main:Kernel:Start", "Main=Main.zsharp"]
    source = root / "Main.zsharp"
    generated = root / "kernel.c"
    for index, text in enumerate(programs()):
        label = ("original", "reordered")[index]
        source.write_text(text, encoding="utf-8")
        run(emit, label)
        code = generated.read_text(encoding="utf-8")
        for name in ("host_exchange", "host_report", "abi_accept", "abi_decode", "zsharp_kernel_main"):
            assert re.search(rf"\b{name}\b", code), (label, "missing symbol", name)
        if compiler:
            # Enforce actual C prototype compatibility, even for pointer types
            # whose machine representations happen to be identical.
            run(cc + ["-include", "abi.h", "-c", "kernel.c", "-o", "kernel.o"], label)
            exe = root / ("test.exe" if os.name == "nt" else "test")
            run([compiler, "host.o", "kernel.o", "-o", exe], label + " link")
            assert run([exe], label + " run").strip() == "ABI round trip OK"

    before = generated.read_bytes()
    rejected = 0
    for label, diagnostic, text in invalid_programs():
        source.write_text(text, encoding="utf-8")
        run(emit, label, reject=diagnostic)
        assert generated.read_bytes() == before, f"{label} replaced a valid translation unit"
        rejected += 1
    print(f"PASS: named ABI emission in both source orders and {rejected} invalid declarations or calls.")
    if compiler:
        print("PASS: both kernels linked with one native object and exchanged buffers, callbacks and out values.")
    else:
        print("Skipped host linking and execution. These require an x86_64 host and a GCC-compatible compiler.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--cc", default=shutil.which("cc") or shutil.which("gcc") or shutil.which("clang"))
    options = parser.parse_args()
    compiler = options.cc if platform.machine().lower() in ("x86_64", "amd64") else None
    with tempfile.TemporaryDirectory(prefix="zsharp ABI # ") as folder:
        check(options.binary.resolve(strict=True), compiler, Path(folder))


if __name__ == "__main__":
    main()
