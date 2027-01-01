# Z# standalone kernels

The desktop Z# compiler builds standalone x86_64 kernels. One `Kernel.zkern`
descriptor uses `type.kernel` to select the starting script. Executable
`.zsharp` files keep `type.script`. The build compiles Z# to typed C, links an ELF64 kernel,
and packages a bootable BIOS/UEFI ISO using the bundled Limine bootloader.
The resulting kernel runs without Linux, another host operating system, or
the hosted ZVM. Building the ISO uses tools on your development computer.

Use `zsharp package pack . MyLibrary --kernel` inside a library folder.
It creates `Packages/MyLibrary.zpackage` and needs only the desktop CLI
with its Python 3 helper. Only the bootable project has a `Kernel.zkern`.

## Build the test kernel

The complete example is in [`examples/kernel-test`](../examples/kernel-test).
It checks arithmetic, calls, wrapping, loops, and scratch memory, then prints
boot information and `ZSHARP_KERNEL_SELFTEST_OK`. It halts with its framebuffer
banner visible. It does not read or write disks or use the network.

From the repository root, with the matching Z# compiler and kernel assets:

```sh
zsharp package iso examples/kernel-test TestKernel
```

The output is `TestKernel.iso`: `.iso` is added automatically when omitted.
An explicit `.iso` extension is also accepted. The output's parent directory
must already exist. Packaging needs Python 3,
a GCC-compatible C compiler capable of freestanding x86_64 ELF output,
a native host C compiler for Limine's installation utility, and `xorriso`.
Bootloader and protocol assets are bundled and checked against their manifest.
Declared source packages use matching local copies first; missing requested
versions are downloaded from the Z# Store before compilation.

### Windows and Linux

Run the same commands from PowerShell or a Linux terminal. The phone and
browser players have no kernel build commands. On Windows, the desktop CLI
parses the Z# code locally. With no overrides it uses the default WSL
distribution for the C compiler, Limine utility and ISO writer when Windows
is missing `cc` or `xorriso`. On Ubuntu, install `build-essential` and
`xorriso` in that distribution. The ISO and its build logs stay beside the
requested output path.

To choose WSL explicitly, including when providing Linux tool paths, run

```powershell
zsharp package iso examples/kernel-test TestKernel.iso --wsl --cc /usr/bin/cc --xorriso /usr/bin/xorriso
```

On Linux the build uses the local tools directly. A project that supplies
its own linker or image layout may need its own build script and additional
tools. For ZombieOS, use its `tools/build-release` script in Linux or WSL
with `ZOS_ZSHARP` set to the Linux CLI and `ZOS_ZIG` set to its Zig compiler.

Build tools can be selected explicitly:

```sh
zsharp package iso examples/kernel-test TestKernel.iso \
  --cc x86_64-elf-gcc --host-cc cc \
  --xorriso xorriso
```

`--cc` and `--host-cc` may contain a command and its arguments. Environment
alternatives are `ZSHARP_KERNEL_CC`, `ZSHARP_KERNEL_HOST_CC`,
`ZSHARP_KERNEL_XORRISO`, and `ZSHARP_KERNEL_PYTHON`. The ISO build directory is
`TestKernel.iso.build` beside the output. It retains generated `kernel.c`,
`kernel.elf`, command logs, and `metadata.json` with tool versions and hashes.
The metadata records `Kernel.zkern`'s hash, selected script, and resolved entry.
A failed build preserves the previous final ISO.

For a graphical BIOS test in QEMU:

```sh
qemu-system-x86_64 -accel tcg -m 256M -nic none \
  -cdrom TestKernel.iso -serial stdio -no-reboot
```

UEFI testing needs a suitable x86_64 UEFI firmware image selected in QEMU.
Both firmware paths boot the same ISO. No disk image is needed by the example.
This initial target is standalone x86_64; Linux modules, Linux executables,
other CPU targets, and hosted bytecode boot are not kernel targets here.

## Project and source files

A kernel project has an ordinary `project.zsettings` whose minimum compiler
version is `ZSharp: [1.5.0.0]:` or newer. A minimal complete project setting is:

```zsharp
zsharp = type.settings
Project: "My Kernel":
PID: "my_kernel":
Version: [1.0.0.0]:
Authors: ["You"]:
Description: "A standalone test kernel.":
ZSharp: [1.5.0.0]:
Dependencies ():
```

The kernel settings profile accepts exactly `Project`, `PID`, `Version`,
`Authors`, `Description`, `ZSharp`, and `Dependencies`. Hosted settings such as
window/game startup, icons, and launch preferences are rejected. The requested Z# version must also be supported by
the compiler being used. A PID uses lowercase ASCII letters, digits, and `_`.

The project root contains exactly one kernel descriptor, named `Kernel.zkern`:

```zsharp
zsharp = type.kernel

Start: "Main.zsharp":
```

For this version, the descriptor only selects the entry script. `Start` is
required once and takes a quoted project-relative `.zsharp` path. For example,
`Start: "Boot/Entry.zsharp":` selects that file instead. Other fields and code
are rejected. There is no implicit `Main.zsharp` fallback or command-line entry
override. The selected file must be inside the project and use no symlink or
parent-directory traversal. Additional `.zkern` files in the selected project
tree are rejected; normal build/excluded directories are ignored.
The header and `Start` are case-sensitive. Comments and whitespace are allowed;
paths use forward slashes. The descriptor is limited to 64 KiB.

Every executable `.zsharp` file, including the entry script, begins with:

```zsharp
zsharp = type.script
```

`type.kernel` belongs only in `Kernel.zkern`. That descriptor is configuration
and never a room/function source. `package iso` supplies the freestanding
compilation context for the ordinary script files; their shared `type.script`
marker does not enable hosted APIs in a kernel.

All selected project sources compile together. Their project-relative paths
identify modules: `Main.zsharp` is `Main`; `Drivers/Serial.zsharp` is
`Drivers.Serial`. Directory names and source basenames must be identifier
segments. Module names are case-sensitive. Build folders named `build`,
`Build`, `Packages`, `Dependencies`, `.zsharp`, and `.git` are excluded from
each project's own source scan. Declared dependencies are collected separately.

The selected script must contain a public `Kernel` room with a public,
zero-parameter `Start` brain. Thus `Start: "Main.zsharp":` resolves to
`Main:Kernel:Start`, and `Start: "Boot/Entry.zsharp":` resolves to
`Boot.Entry:Kernel:Start`. Only that entry runs automatically. Other
brains named `Start` and any functions named `Shutdown` require explicit
calls. Returning from the entry halts the CPU.

## Gen 2 native calls and callbacks

The x86_64 ISO uses the System V C ABI. Limine enters the runtime at
`_start`. After boot setup it calls `void zsharp_kernel_main(void)`, which
calls the entry selected above. Give any other function that native code
needs an explicit export. The linker sees the same name even if rooms,
modules or functions change order.

In `Main.zsharp` a native exchange can write a byte count and call back
into the same room.

```zsharp
zsharp = type.script

noticed room Kernel[] (
    silent u32 Exchange[buffer Data, out[usize] Size, callback[Kernel:Accept] Reply] import[host_exchange]:

    noticed status Accept[buffer Data, u32 Size] export[abi_accept] (
        if[Size != 4] (feed(dead):) else()
        feed(Kernel.ram.read8(Data) == 0x41):
    )

    noticed brain Start[] (
        u32 Bytes = 0:
        usize Size = 0:
        u32 Result = Function.call(Main:Kernel:Exchange [Kernel.memory.addressOf(Bytes), Kernel.memory.addressOf(Size), Function.address(Kernel:Accept)]):
        Kernel.serial.number(Result):
    )
)
```

Save the matching implementation as `host.c` and build it before packaging.

```c
#include <stdint.h>
#include <stdbool.h>
uint32_t host_exchange(void *data, uintptr_t *size, bool (*reply)(void *, uint32_t)) {
    uint8_t *p = data;
    p[0] = 0x41; p[1] = 0; p[2] = 0x80; p[3] = 0xff;
    *size = 4;
    return reply(data, 4);
}
```

```sh
cc -c -ffreestanding -fno-pie -fno-stack-protector -mno-red-zone -mgeneral-regs-only -mcmodel=kernel host.c -o host.o
zsharp package iso . Example.iso --link-object host.o
```

Repeat `--link-object` in linker order for existing little-endian x86_64
ELF relocatable objects and self-contained static archives. Put a library
after its callers. Supply regular files outside the output's build folder.
Paths resolve from the working directory. The builder stages each input
and records its size and SHA-256 in `metadata.json`. Native inputs run with
kernel privileges. Only link code you trust. C++ callers need C linkage.

| Z# | C declaration |
| --- | --- |
| `brain`, `status` | `void`, `bool` |
| `u8` through `u64`, `i8` through `i64` | Corresponding `uintN_t`, `intN_t` |
| `usize`, `isize` | `uintptr_t`, `intptr_t` |
| `buffer Data` | `void *data` with a separate length when needed |
| `out[u32] Value` | `uint32_t *value`, likewise for other scalars |
| `callback[Kernel:Accept] Reply` | Function pointer matching the named Z# definition |

Imports end with a colon. Exports have ordinary bodies. Visibility
within Z# is separate from the external name. Use unique C identifiers
outside the reserved `_`, `z_`, `zk_` and `zsharp_` prefixes. Repeated imports
of one symbol must have identical signatures. Type declarations in a
separately compiled object remain the native developer's responsibility.

Only imports accept callback parameters. Pass a visible, defined function
in the same source module with `Function.address(Room:Function)`. The compiler
checks the full signature. For firmware tables use
`Function.invoke(Room:Prototype, Address [Arg1, Arg2])`. The prototype is
a visible import in the same module. The call uses the target ABI, checks
arguments, and traps on a null address. Verify the table, pointer and
signature before use. A nonzero integer alone cannot prove a pointer valid.

Buffers and output pointers are borrowed addresses inside Z#. A direct
`addressOf` passed to `out[T]` must address the correct scalar. Raw addresses
require caller checks for alignment, bounds, lifetime and nullability.
Do not keep pointers to local variables after a call returns.

## Packed layouts, arrays and slices

Records describe bytes within one room. A field's optional `at` and the
optional `size` check the computed layout during compilation. The C target
also verifies each size, alignment and field offset. Use explicit padding
fields to create gaps. Omit `packed` for natural x86_64 field alignment.

```zsharp
record Transfer[packed, align=16, size=16] (
    u64 Address at 0:
    u32 Length at 8:
    u32 Flags at 12:
)
storage Ring[Transfer, 256]:
storage Scratch[u8, 64, align=16]:

noticed brain SetFlags[usize Index, u32 Flags] (
    usize Slot = Kernel.slice.at(Ring, Index):
    Kernel.ram.write32(Slot + Kernel.layout.offsetOf(Transfer.Flags), Flags):
    Kernel.dma.writeBarrier():
)
```

Fields accept fixed scalar arrays such as `u32 Offsets[6] at 0:`.
`Kernel.layout.sizeOf(Transfer)`, `alignOf(Transfer)` and
`offsetOf(Transfer.Flags)` are `usize` constants. Alignments are powers of
two through 4096. Fixed storage is zero-initialized and lasts for the kernel
lifetime. `Kernel.memory.addressOf(Ring)` gives its base address.
`Kernel.slice.view(Transfer, Base, Count, Index)` checks a borrowed array.
Both slice operations return the element address and trap on an invalid
index, alignment, null base or overflowing span. The caller must supply a
valid mapping and the actual element count. No heap allocation is involved.

## EFI applications

Build [the console example](../examples/kernel-efi/Main.zsharp) using Zig
0.15.2 or 0.16.0 and the Gen 2 desktop compiler.

```sh
zsharp package efi examples/kernel-efi Hello.efi --zig /path/to/zig
```

The compiler also looks for `ZSHARP_KERNEL_ZIG` or `zig` on PATH.
An EFI project uses `project.zsettings` and Z# scripts without a
`Kernel.zkern`. Define exactly one root export with the signature
`noticed usize Entry[usize Image, usize System] export[efi_main] (...)`.
The output is a relocatable x86_64 PE32+ EFI application using the
Microsoft x64 calling convention. Firmware supplies the image handle
and system table. The example calls the console protocol and returns
an EFI status. `Kernel.memory.utf16("Hello")` gives a read-only pointer
to a zero-terminated UTF-16 literal. Normal RAM operations and layout
queries work here. Limine startup, graphics and boot-file requests belong
to the kernel runtime. The EFI builder does not install or sign the file.

## Source dependencies

Kernel projects use the ordinary settings dependency syntax, with an exact
four-part package version:

```zsharp
Dependencies (
    accounts:1.0.0.0
    desktop:1.2.0.0
):
```

A matching local source project in `Dependencies/accounts/1.0.0.0/` is used
directly. It needs its own `project.zsettings` declaring `PID: "accounts":`
and `Version: [1.0.0.0]:`. The resolver also accepts regular source-only
`.zpackage` archives in the project's `Dependencies/` folder. If the requested
version is missing, it downloads that exact release from the Z# Store and
installs it into the versioned directory. An older local version is left in
place; it does not satisfy a newer version declared in settings.

Dependencies can declare their own dependencies. Each declaration is resolved
relative to the project that owns it, following the normal project layout.
Cycles and conflicting versions of the same PID are errors. Multiple copies
of one PID/version must have identical settings and source contents. Kernel
library PIDs must form lowercase module identifiers, such as `accounts` or
`window_manager`.

Libraries use ordinary `type.script` files and the same freestanding settings
profile as kernels, with `ZSharp: [1.5.0.0]:` or newer. They do not contain
`Kernel.zkern`. Only the root project chooses a boot entry. Existing hosted
packages that require Python, a host OS, a window runtime, or unsupported
language features cannot be compiled into this kernel profile.

Prefix a dependency's module name with its PID when calling its public brain:

```zsharp
u64 User = Function.call(accounts.Users:Accounts:Create [42]):
```

That call addresses `Users.zsharp` in the `accounts` package. Inside that
package, `Function.call(Users:Accounts:Create [42])` remains local to
`accounts`; it cannot accidentally call the root project's `Users.zsharp`.
Only directly declared dependencies are visible to a project. A library must
declare a dependency itself to call it, even when the root also uses it.
Local module names must not overlap a directly declared PID namespace.
These static calls do not need a hosted `import` statement.

To prepare a source library for the Store:

```sh
zsharp package pack /path/to/Accounts Accounts-1.0.0.0 --kernel
```

This validates the library and its dependency graph using the kernel compiler,
then creates `Accounts/Packages/Accounts-1.0.0.0.zpackage`. It uses the regular
source package format; dependencies are declared in settings rather than
bundled inside it. Uploading or publishing that package is a separate step.
Package filters such as `.zignore` must preserve all selected kernel source
files; packaging checks that the archived sources match the validated code.
The command requires Python 3 and Z#, without the ISO tools or a C compiler.

`package iso` compiles the resolved scripts into the final ELF and ISO. It
preserves source-package CRC/SHA256 checks, records the resolved graph and
source/settings hashes in `metadata.json`, and rejects unsupported code before
replacing an existing ISO. No dependency downloads happen in the booted kernel.
The [dependency example](../examples/kernel-dependency-test) calls a separate local library.

## Rooms, functions, and values

```zsharp
zsharp = type.script

noticed room Kernel[] (
 u64 Calls = 0:

 noticed u64 Add[u64 Left, u64 Right] (
  feed(Left + Right):
 )

 noticed brain Start[] (
  u64 Answer = Function.call(Main:Kernel:Add [20, 22]):
  Calls = Calls + 1:
  Kernel.console.write("Answer: "):
  Kernel.console.number(Answer):
  Kernel.console.write("\n"):
  Kernel.cpu.halt():
 )
)
```

Rooms are flat namespaces containing scalar globals and functions. There are
no kernel room instances, constructors, inheritance, or nested rooms.
`noticed` exposes a room or function to callers; `silent` makes it private.
Members inherit their room's visibility when no modifier is written. Global
names are accessed within their declaring room; cross-room scalar member
access is not provided. Use functions to expose an operation on room state.

The scalar types are:

| Type | Width and values |
| --- | --- |
| `u8`, `u16`, `u32`, `u64` | Unsigned integers of 8, 16, 32, or 64 bits |
| `i8`, `i16`, `i32`, `i64` | Signed two's-complement integers of those widths |
| `usize` | Unsigned 64-bit address/index type on this target |
| `isize` | Signed 64-bit address-sized integer |
| `status` | `alive` or `dead` |

Use `brain Name[parameters] (...)` for a function with no return value.
Replace `brain` with a scalar type for a function that returns that type.
Parameters use `Type Name`, separated by commas. `feed:` returns from a brain;
`feed(Value):` returns a scalar from a typed function. A typed function must
return a value on all paths.

`Type Name = Expression:` declares a local or room global. `Type Name:`
initializes it to zero, or `dead` for `status`. Global initializers must be
constant expressions. Local scopes follow blocks; a local may shadow an outer
name, but duplicate declarations in the same scope are rejected.
`Name = Expression:` assigns to an existing local or current-room global.

Function calls retain Z#'s qualified call form:

```zsharp
u64 Value = Function.call(Math:Arithmetic:Add [20, 22]):
Function.call(Drivers.Serial:UART:Flush []):
```

The target is always `Module:Room:Function`. Empty `[]` may be omitted when
there are no arguments. Calls are resolved and checked at compilation; there
are no dynamic function names or foreign-language calls in this profile.

## Integer expressions and casts

Integer literals are decimal or hexadecimal (`42`, `0x2a`, `0X2A`). There are
no floating-point literals, exponents, or type suffixes. An uncast literal
must fit its expected type; for example `u8 Value = 256:` is an error.

Arithmetic uses `+`, `-`, `*`, `/`, and `%`. Unary `+` and `-` are supported.
Integer addition, subtraction, multiplication, and negation wrap to their
result's width. Division truncates toward zero for signed integers; remainder
follows that quotient. Division or remainder by zero, and signed minimum
divided by `-1`, are rejected when constant and trap when reached at runtime.

Implicit conversions preserve values: widening within the same signedness is
allowed, as is conversion from unsigned to a strictly wider signed type.
Other narrowing or signedness changes require an explicit scalar cast:

```zsharp
u8 Low = u8(256):          // 0: an explicit cast retains the low 8 bits.
u64 AllBits = u64(-1):     // 18446744073709551615.
i64 Signed = i64(Low):
status Nonzero = status(AllBits):
```

Casts to integers retain the destination's low bits and interpret signed
destinations as two's complement. Signed values sign-extend before widening.
Casting to `status` yields `dead` for zero and `alive` for nonzero; converting
`status` to an integer yields 0 or 1.

Comparisons are `==`, `!=`, `<`, `<=`, `>`, and `>=`. Status values also support
`==` and `!=`. Conditions must have type `status`; integers are not implicit
conditions. `and`, `or`, and unary `not` combine statuses. Arithmetic precedence
is unary, multiplication/division/remainder, addition/subtraction, ordered
comparisons, equality, `and`, then `or`. Parentheses group expressions.
Operands and call arguments are evaluated from left to right. `and` and `or`
evaluate both operands; use explicit control flow when an operation must be
conditional.

Bit operations use explicit intrinsics rather than new punctuation:

```zsharp
u16 Flags = 0x100:
u16 Combined = Kernel.bits.or(Flags, u16(3)):
u16 Masked = Kernel.bits.and(Combined, u16(255)):
u16 Toggled = Kernel.bits.xor(Combined, u16(1)):
u16 Inverted = Kernel.bits.not(Combined):
u16 Shifted = Kernel.bits.shiftLeft(Combined, usize(1)):
u16 Lower = Kernel.bits.shiftRight(Combined, usize(1)):
```

Bit operands must be unsigned integers. The first operand determines the
result width; a second bit operand must convert to that type under the usual
implicit-conversion rules. Shift counts use `usize`. Right shift
is logical. A count greater than or equal to the value's width is a compile
error when constant, or a runtime trap otherwise.

## Conditions and loops

Kernel code preserves the Gen1 guard behavior of `if` without `else`:

```zsharp
noticed brain EmitWhenReady[status Ready] (
 if[Ready] (
  Kernel.serial.write("Ready\n"):
 )
 Kernel.serial.write("Still in the brain\n"):
)
```

When `Ready` is `dead`, this form returns from the brain immediately. It does
not continue after the `if`. A guard without `else` is rejected in a function
with a scalar return type, because its false path would return no value.

Use an explicit `else`, including an empty `else()`, for ordinary conditional
fallthrough. `else if` is supported and each final `if` follows the same guard
rule when its own `else` is absent.

```zsharp
if[Ready] (
 Kernel.serial.write("Ready\n"):
) else()
Kernel.serial.write("This runs for either value\n"):
```

Loops use the existing endless `loop (...)` form. `loop.end:` exits the nearest
loop and `continue:` begins its next iteration. Both require an enclosing loop.
The closing `)` of an `if` or `loop` does not take a trailing colon.
An independent `(statements)` block also creates a local scope. Comments start
with `//` and continue to the end of the line.

```zsharp
u8 Index = 0:
loop (
 Index = Index + 1:
 if[Index == 2] (continue:) else()
 if[Index >= 4] (loop.end:) else()
 Kernel.cpu.pause():
)
```

## Kernel intrinsics

Intrinsics are built into this profile; they require no `import` statement.
Their ordinary parentheses distinguish them from qualified user function
calls. Names are case-sensitive.

### Output

| Call | Argument | Result |
| --- | --- | --- |
| `Kernel.serial.write(Text)` | Literal text | No value; writes COM1 serial |
| `Kernel.serial.number(Value)` | `u64` | No value; unsigned decimal on COM1 |
| `Kernel.console.write(Text)` | Literal text | No value; framebuffer text and COM1 |
| `Kernel.console.number(Value)` | `u64` | No value; unsigned decimal on both |

`write` accepts literal text only, including multiline `'''...'''` literals;
there are no runtime strings or string concatenation. Supported escapes are
`\n`, `\r`, `\t`, `\"`, and `\\`. NUL and other escape forms are rejected.
Serial transmits the literal's UTF-8 bytes. The small framebuffer font covers
ASCII; unsupported characters do not imply a general font engine. If a
supported framebuffer is unavailable, console output still goes to serial.

### Framebuffer drawing

| Call | Arguments | Result |
| --- | --- | --- |
| `Kernel.graphics.clear(Color)` | `u32` color | Fills the framebuffer |
| `Kernel.graphics.rectangle(X, Y, Width, Height, Color)` | Four `usize` values, `u32` color | Filled rectangle |
| `Kernel.graphics.circle(X, Y, Radius, Color)` | Three `usize` values, `u32` color | Filled circle centered at X/Y |
| `Kernel.graphics.text(X, Y, Text, Color, Scale)` | Two `usize`, literal text, `u32`, `usize` | Bitmap text |
| `Kernel.graphics.number(X, Y, Value, Color, Scale)` | Two `usize`, `u64`, `u32`, `usize` | Unsigned decimal bitmap text |

These calls return no value. Coordinates are framebuffer pixels, with the
origin at the top left. Colors use `0xRRGGBB`; the runtime converts them to the
selected framebuffer's channel masks. Drawing clips to its bounds, including
oversized coordinates and shapes. Zero-size rectangles and zero text scale do
not draw. No selected framebuffer means drawing is a no-op.

Text uses the small ASCII font, displays lowercase as uppercase, and accepts
literal text only. Scale 1 uses 5-by-7 glyphs with a 6-pixel advance; newlines
advance by 8 pixels, multiplied by scale. Number drawing formats a `u64`
directly, without dynamic strings. Graphics calls draw to the screen only;
use serial calls separately for diagnostic output.

```zsharp
Kernel.graphics.clear(0x08111e):
Kernel.graphics.rectangle(40, 60, 200, 100, 0x142b41):
Kernel.graphics.circle(140, 110, 16, 0xffd45e):
Kernel.graphics.text(40, 24, "ZOS", 0x63e5e8, 3):
Kernel.graphics.number(300, 24, 42, 0xffffff, 2):
```

### Polled keyboard and timing

`Kernel.input.keyDown(Code)` takes a `u16` PC set-1 scan code and returns
`status`: `alive` while held, `dead` after release or when unavailable. The
runtime initializes a PS/2 keyboard on first use and polls make/break bytes;
it does not require interrupts. Extended arrows and their keypad counterparts
share the following query codes. Values outside 0–127 return `dead`.

| Key | Code | Key | Code |
| --- | --- | --- | --- |
| Escape | `0x01` | Enter | `0x1c` |
| A | `0x1e` | D | `0x20` |
| W | `0x11` | R | `0x13` |
| Space | `0x39` | F3 | `0x3d` |
| Left | `0x4b` | Right | `0x4d` |
| Up | `0x48` | Down | `0x50` |

Call `Kernel.input.keyDown(0)` once before announcing an interactive screen is
ready, so initialization can discard stale firmware bytes before new input.
This is held-key state; implement press edges in Z# for actions that should
run once per press. It is not a text-entry, mouse, USB, or general input API.

`Kernel.time.sleepMs(Milliseconds):` accepts a `u32` and returns after polling
the PC PIT channel-2 timer. It blocks the calling kernel code, keeps the PC
speaker disabled during the wait, restores its prior control bits, and polls
keyboard events while waiting. Hardware timer ticks determine the delay;
polling has a watchdog that traps if the timer fails. This is not a scheduler
or an interrupt-driven sleep service.

```zsharp
status RightHeld = Kernel.input.keyDown(0x4d):
if[RightHeld] (
 Kernel.graphics.rectangle(40, 60, 28, 40, 0x63e5e8):
) else()
Kernel.time.sleepMs(16):
```

### I/O ports

| Call | Arguments | Result |
| --- | --- | --- |
| `Kernel.io.read8/16/32(Port)` | `u16` port | `u8` / `u16` / `u32` |
| `Kernel.io.write8/16/32(Port, Value)` | `u16` port, matching unsigned value | No value |

The slash notation lists separate names, such as `Kernel.io.read8` and
`Kernel.io.write32`. These issue x86 I/O-port operations at kernel privilege.

### Raw memory

| Call | Arguments | Result |
| --- | --- | --- |
| `Kernel.memory.addressOf(Name)` | Current local/global scalar name | `usize` virtual address |
| `Kernel.memory.read8/16/32/64(Address)` | `usize` virtual address | Matching unsigned scalar |
| `Kernel.memory.write8/16/32/64(Address, Value)` | `usize`, matching unsigned value | No value |

Reads and writes are volatile accesses. An address is a numeric `usize`, not a
managed pointer; there is no automatic mapping, bounds tracking, allocation,
or lifetime extension. The kernel author must use mapped addresses and valid
storage. A local address remains valid only while that invocation is active.
For an owned scalar, match the access width to its storage:

```zsharp
u64 Cell = 0:
usize Address = Kernel.memory.addressOf(Cell):
Kernel.memory.write64(Address, 123):
u64 Loaded = Kernel.memory.read64(Address):
```

### Boot information

Gen 2 exposes the original Limine executable through
`Kernel.asset.fileSize()`, `Kernel.asset.fileSlice(Offset, Length)` and
`Kernel.asset.read8(Offset)`. Offsets include any trailers after ELF data.
Missing files return size zero. Invalid ranges return a null slice address
and invalid byte reads trap. The slice borrows the original boot mapping.
Keep it mapped and treat the bytes as immutable. Raw addresses have no
hardware write protection from these APIs.

Use `Kernel.ram.read8/16/32/64` and matching writes for ordinary memory,
including unaligned packed fields. `Kernel.mmio.read8/16/32/64` and matching
writes perform one volatile device access and require natural alignment.
`Kernel.dma.readBarrier()`, `writeBarrier()` and `barrier()` issue x86_64
LFENCE, SFENCE and MFENCE for coherent DMA. Device mapping, noncoherent
cache handling and waiting for hardware completion remain driver tasks.

`Kernel.boot.outputCount()` reports the firmware framebuffer slots.
For each zero-based index, the following `Kernel.boot` getters expose the
raw descriptor. Missing slots and invalid indices return zero.

| Getters with an index | Result |
| --- | --- |
| `outputAddress`, `outputWidth`, `outputHeight`, `outputPitch` | Address, dimensions and bytes per row as `usize` |
| `outputBpp`, `outputModel` | Bits per pixel as `u16` and memory model as `u8` |
| `outputRedSize`, `outputRedShift`, `outputGreenSize`, `outputGreenShift`, `outputBlueSize`, `outputBlueShift` | Channel sizes and shifts as `u8` |
| `outputEdidAddress`, `outputEdidSize` | Borrowed EDID address and length as `usize` |

`Kernel.boot.rsdpAddress()`, `smbios32Address()` and `smbios64Address()`
return physical firmware addresses or zero. Validate the corresponding
memory ranges and table contents before use. The original accessors below
continue to report the framebuffer selected by the runtime.

| Call | Result |
| --- | --- |
| `Kernel.boot.directMapOffset()` | `usize`, bootloader's higher-half direct-map offset |
| `Kernel.boot.memoryMapCount()` | `usize`, number of memory ranges |
| `Kernel.boot.memoryMapBase(Index)` | `u64`, physical range base |
| `Kernel.boot.memoryMapLength(Index)` | `u64`, range length in bytes |
| `Kernel.boot.memoryMapType(Index)` | `u64`, Limine memory type |
| `Kernel.boot.framebufferAddress()` | `usize`, mapped framebuffer virtual address, or zero |
| `Kernel.boot.framebufferWidth()` | `usize`, pixel width, or zero |
| `Kernel.boot.framebufferHeight()` | `usize`, pixel height, or zero |
| `Kernel.boot.framebufferPitch()` | `usize`, bytes per scanline, or zero |

Memory-map indices are `usize` and must be less than `memoryMapCount()`;
out-of-range access traps. Bases and lengths are physical values, while memory
intrinsics take virtual addresses. The direct-map offset describes the
bootloader's physical-memory mapping; it does not make arbitrary addresses
valid or mark reserved memory as free.

The bundled protocol defines memory types 0 usable, 1 reserved, 2 ACPI
reclaimable, 3 ACPI NVS, 4 bad memory, 5 bootloader reclaimable, 6 executable
and modules, 7 framebuffer, and 8 reserved mapped. These values describe the
boot map; reclaiming or allocating memory remains the kernel's responsibility.
The framebuffer accessors expose only the runtime's supported 32-bit RGB
framebuffer. They return zero when one was not selected.

### CPU and automated tests

`Kernel.cpu.pause():` issues the processor's spin-wait hint.
`Kernel.cpu.halt():` disables interrupts and halts indefinitely; it never
returns. The initial runtime enters the Z# entry with interrupts disabled.
This profile does not yet expose interrupt-handler registration or interrupt
enabling.

`Kernel.test.exit(Code):` accepts a `u32` and writes to QEMU's optional
`isa-debug-exit` device at port `0xf4`, then halts if execution continues. It
is a test helper, not a general machine shutdown API. For automated tests,
copy the example and replace its final halt with `Kernel.test.exit(16):`, then
add `-device isa-debug-exit,iobase=0xf4,iosize=0x04` to QEMU. The device reports
process status `(Code << 1) | 1`; code 16 therefore yields status 33. A normal
test-kernel ISO retains `Kernel.cpu.halt():` so its screen remains visible.

Runtime traps report a reason over serial and halt; with the QEMU test device
attached they request test exit code 127. The profile does not supply a hosted
exception system or fault recovery.

The repository's automated POSIX boot test copies the example, selects a nested
`Boot/Entry.zsharp` through `Kernel.zkern`, and builds its test-only exit
variant. A deliberately failing `Main.zsharp` catches accidental entry
fallbacks. The test checks both BIOS and UEFI boots for the success
marker, a nonempty memory map, a framebuffer, and process status 33:

```sh
python3 tests/packages/kernel/kernel-boot-tests.py /absolute/path/to/zsharp \
  --qemu /absolute/path/to/qemu-system-x86_64 \
  --xorriso /absolute/path/to/xorriso \
  --ovmf-code /absolute/path/to/OVMF_CODE_4M.fd \
  --ovmf-vars /absolute/path/to/OVMF_VARS_4M.fd
```

It copies the firmware variable template before booting. Add
`--output-directory /new/directory` to retain the ISO, generated C/ELF,
serial logs, and boot results. Failure logs are preserved automatically.

## Profile boundaries and compiler limits

Kernel code supports the scalar declarations, expressions, functions, blocks,
control flow, and intrinsics documented above. Hosted `number`, `text` values,
dynamic arrays, JSON, object instances, hosted function references, `horde`, named
brain outcomes, hosted imports and bridges, `Print`, file/network APIs, windows,
hosted game objects, application management, and hosted `wait`/`delay` are
unavailable. Other hardware drivers, a heap allocator, process
scheduling, paging changes, filesystems, and interrupt handling remain work
for subsequent kernel facilities or kernel code. The supplied framebuffer,
polled PS/2 keyboard, and PIT timer are small PC primitives. There is no
implicit access to the development computer's services from inside the kernel.

Compilation accepts up to 128 source modules across the root and its libraries,
4 MiB per source and 16 MiB total
through the command-line emitter. Functions accept at most 128 scalar
parameters including ABI pointer parameters. Parser and semantic nesting are bounded to 128. Very deeply nested
expressions or control flow are rejected. Each category of rooms, globals,
functions, and local bindings has a 65,536 declaration limit. Recursive calls
use the kernel stack and have no managed recursion guard.

For inspection or compiler tooling, the lower-level command emits C without
running a VM or invoking the ISO build tools:

```sh
zsharp kernel-emit kernel.c Main:Kernel:Start \
  Main=examples/kernel-test/Main.zsharp Math=examples/kernel-test/Math.zsharp
```

This internal command accepts a resolved function target for compiler tooling;
it does not select a packaged kernel's startup. `package iso` always obtains
that selection from `Kernel.zkern`. This stage is not a hosted `.zbc` producer
or an ISO by itself. Use `-` as the entry to emit a translation unit with
only declared exports and no startup wrapper. The EFI packager uses
`@efi` to check the application entry signature. Source diagnostics
identify the module file, line, and column.
Hosted `run`, `compile`/bytecode, and application packaging do not execute or
package this kernel profile; use `package iso` and boot the resulting image.
