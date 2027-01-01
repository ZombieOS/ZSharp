"""Compile a generated Z# UEFI application with the local Zig toolchain."""

from __future__ import annotations

import hashlib
from pathlib import Path
import struct


def inspect_pe(path: Path) -> dict:
    """Check the executable format and firmware entry before publication."""
    data = path.read_bytes()
    if len(data) < 64 or data[:2] != b"MZ":
        raise ValueError("UEFI target requires a PE executable")
    pe = struct.unpack_from("<I", data, 60)[0]
    if pe < 64 or pe + 24 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("invalid UEFI PE header")
    machine, count, _, _, _, size, flags = struct.unpack_from("<HHIIIHH", data, pe + 4)
    optional = pe + 24
    sections = optional + size
    if machine != 0x8664 or not flags & 2 or flags & 0x2001:
        raise ValueError("UEFI requires a relocatable x86_64 executable")
    if not 1 <= count <= 96 or size < 240 or sections + 40 * count > len(data):
        raise ValueError("truncated or invalid UEFI section table")
    magic = struct.unpack_from("<H", data, optional)[0]
    subsystem = struct.unpack_from("<H", data, optional + 68)[0]
    if magic != 0x20B or subsystem != 10:
        raise ValueError("expected a PE32+ EFI application (subsystem 10)")
    entry = struct.unpack_from("<I", data, optional + 16)[0]
    image_size = struct.unpack_from("<I", data, optional + 56)[0]
    directories = struct.unpack_from("<I", data, optional + 108)[0]
    if directories < 16 or 112 + 8 * directories > size:
        raise ValueError("invalid UEFI data directory count")

    def directory(index):
        return struct.unpack_from("<II", data, optional + 112 + 8 * index)

    if any(directory(i) != (0, 0) for i in (1, 11, 12, 13)):
        raise ValueError("UEFI applications cannot import hosted libraries")
    reloc, reloc_size = directory(5)
    entry_found = False
    reloc_found = False
    for i in range(count):
        pos = sections + 40 * i
        length, rva, raw_size, offset = struct.unpack_from("<IIII", data, pos + 8)
        attrs = struct.unpack_from("<I", data, pos + 36)[0]
        if offset + raw_size > len(data) or rva + length > image_size:
            raise ValueError("invalid UEFI section bounds")
        if attrs & 0x20000000 and attrs & 0x80000000:
            raise ValueError("writable executable UEFI section")
        end = rva + min(length, raw_size)
        if rva <= entry < end and attrs & 0x20000000:
            entry_found = True
        if rva <= reloc and reloc_size >= 12 and reloc + reloc_size <= end:
            reloc_found = True
    if not entry or not entry_found:
        raise ValueError("UEFI entry does not point into executable code")
    if not reloc or not reloc_found:
        raise ValueError("missing UEFI base relocations")
    return {"format": "PE32+", "architecture": "x86_64", "subsystem": "EFI_APPLICATION",
            "entry": "efi_main", "entry_rva": hex(entry), "relocation_bytes": reloc_size,
            "sha256": hashlib.sha256(data).hexdigest()}


def build(generated: Path, assets: Path, output: Path, zig: str, runner) -> dict:
    """Run in the caller's owned staging directory. The caller publishes the image."""
    obj = generated.with_suffix(".obj")
    runner.run("UEFI C compilation", [
        zig, "cc", "-target", "x86_64-uefi-msvc", "-std=gnu11", "-O2", "-g0",
        "-ffreestanding", "-nostdlib", "-fno-builtin", "-fno-stack-protector",
        "-fno-sanitize=all", "-fwrapv", "-fshort-wchar", "-mno-red-zone",
        "-ffunction-sections", "-fdata-sections", "-I", str(assets),
        "-include", str(assets / "zsharp_kernel_efi.h"), "-c", str(generated), "-o", str(obj),
    ])
    runner.run("UEFI PE link", [
        zig, "lld-link", "/machine:x64", "/subsystem:efi_application", "/entry:efi_main",
        "/nodefaultlib", "/opt:ref", "/include:zk_efi_entry", "/timestamp:0",
        "/out:" + str(output), str(obj),
    ])
    if output.is_symlink() or not output.is_file():
        raise ValueError("UEFI linker did not create a regular executable")
    return inspect_pe(output)
