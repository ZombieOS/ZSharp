"""Exercise freestanding record layouts and checked slices with a hosted xHCI model."""

import argparse
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile


SDK = Path(__file__).resolve().parents[3] / "native/kernel"
TRB = """record Trb[packed, align=16, size=16] (
    u64 Parameter at 0:
    u32 Length at 8:
    u32 Control at 12:
)"""

PROGRAM = """zsharp = type.script
noticed room Kernel[] (
    """ + TRB + """
    record Packet[packed, align=16, size=16] (
        u8 Kind at 0:
        u32 Token at 1:
        u8 Padding[11] at 5:
    )
    storage Ring[Trb, 2]:
    storage Events[Trb, 2]:
    storage Data[Packet, 2]:
    storage Raw[u8, 64, align=64]:

    silent brain Submit[buffer Transfer, buffer Event] import[xhci_submit]:
    silent brain Confirm[u64 Pointer, u32 Result, u32 Control] import[xhci_confirm]:
    silent brain Bytes[buffer Base, buffer Packed] import[check_bytes]:

    noticed usize At[usize Index] export[ring_at] (
        feed(Kernel.slice.at(Ring, Index)):
    )
    noticed usize Byte[usize Index] export[raw_at] (
        feed(Kernel.slice.at(Raw, Index)):
    )
    noticed usize View[usize Base, usize Count, usize Index] export[trb_view] (
        feed(Kernel.slice.view(Trb, Base, Count, Index)):
    )

    noticed brain Start[] (
        usize Base = Kernel.memory.addressOf(Ring):
        usize Command = Kernel.slice.at(Ring, 1):
        usize Event = Kernel.slice.view(Trb, Kernel.memory.addressOf(Events), 2, 1):
        if[Kernel.layout.sizeOf(Trb) != 16 or Kernel.layout.alignOf(Trb) != 16] (feed:) else()
        if[Kernel.layout.offsetOf(Trb.Parameter) != 0 or Command != Base + 16] (feed:) else()
        if[Kernel.layout.offsetOf(Trb.Length) != 8 or Kernel.layout.offsetOf(Trb.Control) != 12] (feed:) else()

        // Normal TRB with a 64-bit DMA address, IOC, and producer cycle bit.
        Kernel.ram.write64(Command + Kernel.layout.offsetOf(Trb.Parameter), 0x123456008000):
        Kernel.ram.write32(Command + Kernel.layout.offsetOf(Trb.Length), 512):
        Kernel.dma.writeBarrier():
        Kernel.ram.write32(Command + Kernel.layout.offsetOf(Trb.Control), 0x421):
        Function.call(Main:Kernel:Submit [Command, Event]):

        u32 Flags = Kernel.ram.read32(Event + Kernel.layout.offsetOf(Trb.Control)):
        if[Flags % 2 != 1] (feed:) else()
        Kernel.dma.readBarrier():
        u64 Pointer = Kernel.ram.read64(Event + Kernel.layout.offsetOf(Trb.Parameter)):
        u32 Result = Kernel.ram.read32(Event + Kernel.layout.offsetOf(Trb.Length)):
        Function.call(Main:Kernel:Confirm [Pointer, Result, Flags]):

        usize PacketBase = Kernel.memory.addressOf(Data):
        usize Second = Kernel.slice.at(Data, 1):
        if[Kernel.layout.sizeOf(Packet) != 16 or Kernel.layout.alignOf(Packet) != 16] (feed:) else()
        Kernel.ram.write8(Second + Kernel.layout.offsetOf(Packet.Kind), 0xab):
        Kernel.ram.write32(Second + Kernel.layout.offsetOf(Packet.Token), 0xfedcba98):
        Kernel.ram.write8(Second + Kernel.layout.offsetOf(Packet.Padding) + 10, 0xef):
        Kernel.ram.write8(Kernel.slice.at(Raw, 63), 0xfe):
        Function.call(Main:Kernel:Bytes [Kernel.memory.addressOf(Raw), PacketBase]):
    )
)

noticed room Other[] (
    record Trb[packed, align=1, size=1] (u8 Tag at 0:)
    storage Ring[Trb, 2]:
    noticed usize Local[] export[other_ring] (
        if[Kernel.layout.sizeOf(Trb) != 1] (feed(0):) else()
        feed(Kernel.slice.at(Ring, 1) - Kernel.memory.addressOf(Ring)):
    )
)
"""

HEADER = """#include "zsharp_kernel_runtime.h"
void zsharp_kernel_main(void);
void xhci_submit(void *, void *);
void xhci_confirm(uint64_t, uint32_t, uint32_t);
void check_bytes(void *, void *);
uintptr_t ring_at(uintptr_t);
uintptr_t raw_at(uintptr_t);
uintptr_t trb_view(uintptr_t, uintptr_t, uintptr_t);
uintptr_t other_ring(void);
"""

MODEL = r'''
#include "layout.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned stage;
static uintptr_t transfer, event;
_Noreturn void zk_trap(const char *reason) {
    fprintf(stderr, "checked trap: %s\n", reason);
    exit(79);
}

void zk_ram_write8(uintptr_t p, uint8_t v) { memcpy((void *)p, &v, sizeof v); }
void zk_ram_write32(uintptr_t p, uint32_t v) {
    if (p == transfer + 12) assert(stage == 1);
    memcpy((void *)p, &v, sizeof v);
}
void zk_ram_write64(uintptr_t p, uint64_t v) { memcpy((void *)p, &v, sizeof v); }
uint32_t zk_ram_read32(uintptr_t p) {
    uint32_t v;
    if (p == event + 12) { assert(stage == 2); stage = 3; }
    else { assert(p == event + 8 && stage == 4); }
    memcpy(&v, (const void *)p, sizeof v);
    return v;
}
uint64_t zk_ram_read64(uintptr_t p) {
    uint64_t v;
    assert(p == event && stage == 4);
    memcpy(&v, (const void *)p, sizeof v);
    return v;
}
void zk_dma_write_barrier(void) {
    uint32_t words[4];
    memcpy(words, (const void *)transfer, sizeof words);
    assert(!stage && words[0] == 0x56008000 && words[1] == 0x1234);
    assert(words[2] == 512 && !words[3]);
    stage = 1;
}
void zk_dma_read_barrier(void) { assert(stage == 3); stage = 4; }

void xhci_submit(void *command, void *completion) {
    uint32_t words[4], result[4];
    event = (uintptr_t)completion;
    assert(stage == 1 && transfer == (uintptr_t)command);
    assert(event && !(event % 16) && event != transfer);
    memcpy(words, command, sizeof words);
    assert(words[0] == 0x56008000 && words[1] == 0x1234);
    assert(words[2] == 512 && words[3] == 0x421);
    memcpy(result, completion, sizeof result);
    assert(!result[0] && !result[1] && !result[2] && !result[3]);
    // Transfer Event for slot 2, endpoint 3. Report success, then publish C=1.
    result[0] = (uint32_t)transfer;
    result[1] = (uint32_t)(transfer >> 32);
    result[2] = 1u << 24;
    result[3] = (2u << 24) | (3u << 16) | (32u << 10) | 1u;
    memcpy(completion, result, sizeof result);
    stage = 2;
}
void xhci_confirm(uint64_t pointer, uint32_t result, uint32_t flags) {
    assert(stage == 4 && pointer == transfer);
    assert(result == 0x01000000 && flags == 0x02038001);
    stage = 5;
}
void check_bytes(void *raw, void *packed) {
    uint8_t expected[32] = {0};
    expected[16] = 0xab;
    expected[17] = 0x98; expected[18] = 0xba;
    expected[19] = 0xdc; expected[20] = 0xfe;
    expected[31] = 0xef;
    assert(stage == 5 && packed && !((uintptr_t)packed % 16));
    assert(!memcmp(packed, expected, sizeof expected));
    assert(raw && !((uintptr_t)raw % 64));
    assert((uintptr_t)raw == raw_at(0) && raw_at(63) == (uintptr_t)raw + 63);
    for (size_t i = 0; i < 64; ++i) assert(((uint8_t *)raw)[i] == (i == 63 ? 0xfe : 0));
    stage = 6;
}

int main(int argc, char **argv) {
    uintptr_t base = ring_at(0);
    transfer = ring_at(1);
    assert(base && !(base % 16) && transfer == base + 16);
    assert(trb_view(base, 2, 0) == base && trb_view(base, 2, 1) == transfer);
    if (argc > 1) {
        if (!strcmp(argv[1], "ring-end")) ring_at(2);
        else if (!strcmp(argv[1], "raw-end")) raw_at(64);
        else if (!strcmp(argv[1], "view-end")) trb_view(base, 2, 2);
        else if (!strcmp(argv[1], "empty")) trb_view(base, 0, 0);
        else if (!strcmp(argv[1], "null")) trb_view(0, 2, 0);
        else if (!strcmp(argv[1], "unaligned")) trb_view(base + 1, 1, 0);
        else if (!strcmp(argv[1], "bad-span")) trb_view(base, UINTPTR_MAX, 0);
        else if (!strcmp(argv[1], "multiply")) trb_view(base, UINTPTR_MAX, UINTPTR_MAX / 16 + 1);
        else if (!strcmp(argv[1], "add")) trb_view(UINTPTR_MAX - 15, 2, 1);
        return 1;
    }
    assert(other_ring() == 1);
    zsharp_kernel_main();
    assert(stage == 6);
    puts("TRB round trip OK");
    return 0;
}
'''


def invalid_programs():
    for label, diagnostic, member in (
        ("non-power alignment", "align", TRB.replace("align=16", "align=3")),
        ("zero alignment", "layout constant", TRB.replace("align=16", "align=0")),
        ("excess alignment", "align", TRB.replace("align=16", "align=8192")),
        ("mismatched size", "size", TRB.replace("size=16", "size=32")),
        ("repeated option", "option", TRB.replace("packed", "packed, packed")),
        ("empty record", "empty|field", "record Empty[] ()"),
        ("invalid field type", "scalar|field", TRB.replace("u32 Control", "brain Control")),
        ("truncated field", "size|offset|field|bounds", TRB.replace("at 12", "at 13")),
        ("overlapping fields", "overlap|offset|field", TRB.replace("at 8", "at 7")),
        ("duplicate field", "duplicate|field", TRB.replace("Control", "Length")),
        ("empty field array", "layout constant", TRB.replace("Control at", "Control[0] at")),
        ("oversize field array", "array|size|field|overflow|bounds", TRB.replace("Control at", "Control[2] at")),
        ("duplicate record", "duplicate|record", TRB + "\n" + TRB),
        ("missing record", "type|record|storage", "storage Ring[Missing, 1]:"),
        ("zero elements", "layout constant", "storage Raw[u8, 0]:"),
        ("unaligned storage", "align", "storage Raw[u32, 4, align=2]:"),
        ("storage/global collision", "storage|conflict", "storage Raw[u8, 1]: u8 Raw = 0:"),
        ("duplicate storage", "duplicate|storage", "storage Raw[u8, 1]: storage Raw[u8, 2]:"),
        ("oversize count", "layout constant", "storage Huge[u64, 18446744073709551615]:"),
        ("storage overflow", "storage|size|limit", "storage Huge[u64, 536870912]:"),
    ):
        yield label, diagnostic, f"zsharp = type.script\nnoticed room Kernel[] (\n{member}\nbrain Start[] ()\n)"
    for label, call in (
        ("unknown record", "Kernel.layout.sizeOf(Missing)"),
        ("missing field", "Kernel.layout.offsetOf(Trb.Missing)"),
        ("missing offset owner", "Kernel.layout.offsetOf(Trb)"),
        ("missing storage", "Kernel.slice.at(Missing, 0)"),
        ("record as storage", "Kernel.slice.at(Trb, 0)"),
        ("missing index", "Kernel.slice.at(Ring)"),
        ("unknown view type", "Kernel.slice.view(Missing, 16, 1, 0)"),
        ("missing view count", "Kernel.slice.view(Trb, 16, 0)"),
        ("storage as scalar", "Ring"),
    ):
        yield label, "record|layout|field|offset|slice|storage|name|argument|unknown|scalar", f"""zsharp = type.script
noticed room Kernel[] (
    {TRB}
    storage Ring[Trb, 2]:
    brain Start[] (usize Invalid = {call}:)
)
"""


def check(binary, compiler, root):
    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.update(ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", PYTHONDONTWRITEBYTECODE="1")

    def run(command, label, expected=0):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True,
                                encoding="utf-8", errors="replace", timeout=45)
        output = result.stdout + result.stderr
        assert result.returncode == expected, (label, result.returncode, output)
        return output

    source = root / "Main.zsharp"
    generated = root / "kernel.c"
    emit = [binary, "kernel-emit", generated, "Main:Kernel:Start", "Main=Main.zsharp"]
    source.write_text(PROGRAM, encoding="utf-8")
    run(emit, "emit TRB and packed array fixtures")
    if compiler:
        (root / "layout.h").write_text(HEADER, encoding="utf-8")
        (root / "model.c").write_text(MODEL, encoding="utf-8")
        exe = root / ("model.exe" if os.name == "nt" else "model")
        run([compiler, "-std=c17", "-O2", "-fwrapv", "-Wall", "-Wextra", "-Werror",
             "-I", SDK, "-include", "layout.h", "model.c", generated, "-o", exe], "link host model")
        assert run([exe], "xHCI model").strip() == "TRB round trip OK"
        traps = ("ring-end", "raw-end", "view-end", "empty", "null", "unaligned", "bad-span", "multiply", "add")
        for case in traps:
            output = run([exe, case], case, expected=79)
            assert "checked trap:" in output, (case, output)
        print(f"PASS: two TRB rings, packed fields, raw storage, room isolation and {len(traps)} checked traps.")
    else:
        print("Skipped host execution. It requires x86-64 and a GCC-compatible compiler.")

    before = generated.read_bytes()
    rejected = 0
    for label, diagnostic, text in invalid_programs():
        source.write_text(text, encoding="utf-8")
        output = run(emit, label, expected=1)
        assert re.search(r"kernel error:[1-9]\d*:[1-9]\d*: .*Main\.zsharp:", output), (label, output)
        assert re.search(diagnostic, output, re.IGNORECASE), (label, diagnostic, output)
        assert generated.read_bytes() == before, f"{label} replaced a valid translation unit"
        rejected += 1
    print(f"PASS: {rejected} invalid record, storage and slice cases preserved the last valid output.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--cc", default=shutil.which("cc") or shutil.which("gcc") or shutil.which("clang"))
    options = parser.parse_args()
    compiler = options.cc if platform.machine().lower() in ("x86_64", "amd64") else None
    with tempfile.TemporaryDirectory(prefix="zsharp layout # ") as folder:
        check(options.binary.resolve(strict=True), compiler, Path(folder))


if __name__ == "__main__":
    main()
