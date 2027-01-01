"""Test ISO packaging orchestration with owned fake tools and synthetic ELF files.

No guest is booted, network accessed, or user integration changed. Real kernel
compiler/runtime/BIOS/UEFI integration is checked separately with the built CLI.
"""
from __future__ import annotations

import importlib.util
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest


HELPER = Path(__file__).resolve().parents[3] / "native/kernel/build_iso.py"
SPEC = importlib.util.spec_from_file_location("zsharp_kernel_build_iso", HELPER)
BUILDER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILDER)


def kernel_elf(*, undefined=False, dynamic=False, interp=False, machine=62, kind=2):
    """A small well-formed ELF64 fixture with executable entry and symbols."""
    code = b"\xc3"
    strings = b"\0entry\0missing\0"
    symbols = bytes(24) + struct.pack("<IBBHQQ", 1, 0x12, 0, 1, 0x100078, 1)
    if undefined:
        symbols += struct.pack("<IBBHQQ", 7, 0x12, 0, 0, 0, 0)
    string_offset = 120 + len(code)
    symbol_offset = string_offset + len(strings)
    dynamic_offset = symbol_offset + len(symbols)
    dynamic_data = struct.pack("<qQqQ", 1, 0, 0, 0) if dynamic else b""
    section_offset = dynamic_offset + len(dynamic_data)
    sections = [bytes(64),
        struct.pack("<IIQQQQIIQQ", 0, 1, 6, 0x100078, 120, len(code), 0, 0, 1, 0),
        struct.pack("<IIQQQQIIQQ", 0, 3, 0, 0, string_offset, len(strings), 0, 0, 1, 0),
        struct.pack("<IIQQQQIIQQ", 0, 2, 0, 0, symbol_offset, len(symbols), 2, 1, 8, 24)]
    if dynamic:
        sections.append(struct.pack("<IIQQQQIIQQ", 0, 6, 0, 0, dynamic_offset, len(dynamic_data), 2, 0, 8, 16))
    length = section_offset + 64 * len(sections)
    header = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01" + bytes(9),
                         kind, machine, 1, 0x100078, 64, section_offset, 0, 64, 56, 1, 64, len(sections), 0)
    program = struct.pack("<IIQQQQQQ", 3 if interp else 1, 5, 0, 0x100000, 0x100000, length, length, 4096)
    return header + program + code + strings + symbols + dynamic_data + b"".join(sections)


def archive_member(name, payload):
    header = f"{name:<16}{0:<12}{0:<6}{0:<6}{644:<8}{len(payload):<10}`\n".encode()
    assert len(header) == 60
    return header + payload + b"\n" * (len(payload) % 2)


class PackagingTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="zsharp-kernel-package-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.project = self.root / "project with spaces # Ω"
        self.assets = self.root / "bundled assets"
        self.tools = self.root / "fake tools"
        self.project.mkdir()
        self.assets.mkdir()
        self.tools.mkdir()
        self.output = self.root / "owned output.iso"
        self.build = Path(str(self.output) + ".build")
        self.settings = '''zsharp = type.settings
Project: "Owned test":
PID: "owned_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "PID: fake field in a string must not be parsed":
ZSharp: [1.5.0.0]:
Dependencies (
):
'''
        (self.project / "project.zsettings").write_text(self.settings)
        (self.project / "Main.zsharp").write_text("zsharp = type.script\nnoticed room Kernel[] (noticed brain Start[] ())\n")
        self.descriptor = self.project / "Kernel.zkern"
        self.descriptor.write_text('zsharp = type.kernel\nStart: "Main.zsharp":\n')
        self.manifest = {"schema": 1, "files": {}, "bootloader": {"version": "fixture"}}
        for relative in BUILDER.REQUIRED_ASSETS:
            path = self.assets / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("owned fixture: " + relative)
            self.manifest["files"][relative] = BUILDER.sha256(path)
        self.write_manifest()
        self.elf = self.root / "fixture.elf"
        self.elf.write_bytes(kernel_elf())
        self.command_log = self.root / "commands.jsonl"
        common = '''import json, os, pathlib, sys
args=sys.argv[1:]
with open(os.environ['FAKE_COMMAND_LOG'],'a') as log:
 log.write(json.dumps([pathlib.Path(sys.argv[0]).name,*args])+'\\n')
if args and args[-1] in ('--version','-version'):
 print('owned fake tool 1.0'); sys.exit(0)
'''
        self.zsharp = self.tool("fake zsharp", common + '''
if args[0]=='kernel-settings':
 if '--json' in args:
  print(json.dumps({'pid':'owned_test','name':'Owned test','version':[1,0,0,0],'zsharp':[1,5,0,0],'dependencies':[]}))
 sys.exit(2 if os.environ.get('FAKE_FAIL')=='settings' else 0)
if args[0]=='kernel-dependencies': sys.exit(0)
if args[0]!='kernel-emit': sys.exit(3)
if os.environ.get('FAKE_FAIL')=='emit': sys.exit(2)
pathlib.Path(args[1]).write_text('/* owned generated kernel */')
''')
        self.cc = self.tool("fake cc", common + '''
import shutil
output=pathlib.Path(args[args.index('-o')+1])
host=any(item.endswith('/limine/limine.c') for item in args)
if os.environ.get('FAKE_FAIL')==('host' if host else 'cc'): sys.exit(2)
if host:
 code="#!"+sys.executable+"\\nimport os,pathlib,sys\\np=pathlib.Path(sys.argv[-1])\\nmode=os.environ.get('FAKE_FAIL')\\nif mode=='bios': sys.exit(2)\\nif mode=='bios-empty': p.write_bytes(b'')\\nelse: p.write_bytes(p.read_bytes()+b'BIOS-INSTALLED')\\n"
 output.write_text(code); output.chmod(0o755)
else: shutil.copyfile(os.environ['FAKE_ELF'],output)
''')
        self.xorriso = self.tool("fake xorriso", common + '''
output=pathlib.Path(args[args.index('-o')+1])
output.write_bytes(b'OWNED-HYBRID-ISO')
if os.environ.get('FAKE_FAIL')=='iso': sys.exit(2)
''')
        self.environment = {**os.environ, "FAKE_COMMAND_LOG": str(self.command_log), "FAKE_ELF": str(self.elf)}

    def tool(self, name, body):
        path = self.tools / name
        path.write_text("#!" + sys.executable + "\n" + body)
        path.chmod(0o755)
        return path

    def write_manifest(self):
        (self.assets / "manifest.json").write_text(json.dumps(self.manifest))

    def invoke(self, *, failure=None, extra=(), expected=0, env=None):
        environment = {**self.environment, **(env or {})}
        if failure:
            environment["FAKE_FAIL"] = failure
        result = subprocess.run([sys.executable, str(HELPER), "--zsharp", str(self.zsharp),
            "--assets", str(self.assets), str(self.project), str(self.output),
            "--cc", shlex.quote(str(self.cc)), "--host-cc", shlex.quote(str(self.cc)),
            "--xorriso", str(self.xorriso), *extra], cwd=self.root, env=environment,
            capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result

    def test_output_extension_is_optional_without_replacing_version_suffixes(self):
        for name in ("ZombieOS", "ZombieOS-1.5.0.0", "ZombieOS.iso", "ZombieOS.ISO"):
            with self.subTest(name=name):
                self.output = self.root / name
                target = self.output if name.lower().endswith(".iso") else self.root / (name + ".iso")
                self.invoke()
                self.assertEqual(target.read_bytes(), b"OWNED-HYBRID-ISOBIOS-INSTALLED")
                self.assertEqual(json.loads(Path(str(target) + ".build/metadata.json").read_text())["output"], str(target))
                if target != self.output:
                    self.assertFalse(self.output.exists())

    def test_success_layout_commands_metadata_and_rebuild(self):
        (self.project / "Zed.zsharp").write_text("second module")
        nested = self.project / "Tools"
        nested.mkdir()
        (nested / "Math.zsharp").write_text("nested module")
        for excluded in BUILDER.EXCLUDED_DIRECTORIES:
            folder = self.project / excluded
            folder.mkdir()
            (folder / "Ignored.zsharp").write_text("must not compile")
        external = self.root / "outside.zsharp"
        external.write_text("must not compile")
        (self.project / "Escaping.zsharp").symlink_to(external)
        (self.project / "EscapingDirectory").symlink_to(self.tools, target_is_directory=True)
        self.invoke()
        self.assertEqual(self.output.read_bytes(), b"OWNED-HYBRID-ISOBIOS-INSTALLED")
        metadata = json.loads((self.build / "metadata.json").read_text())
        self.assertEqual(metadata["status"], "ready")
        self.assertEqual([item["module"] for item in metadata["sources"]], ["Main", "Tools.Math", "Zed"])
        self.assertEqual(metadata["asset_sha256"], self.manifest["files"])
        self.assertEqual(metadata["iso_sha256"], BUILDER.sha256(self.output))
        self.assertEqual(metadata["elf"]["undefined_symbols"], 0)
        self.assertEqual(metadata["descriptor"], {
            "path": str(self.descriptor), "relative_path": "Kernel.zkern",
            "sha256": BUILDER.sha256(self.descriptor), "start": "Main.zsharp", "module": "Main"})
        emit = next(command["argv"] for command in metadata["commands"] if command["step"] == "ZSharp kernel compilation")
        self.assertEqual(emit[1:4], ["kernel-emit", str(self.build / "kernel.c"), "Main:Kernel:Start"])
        self.assertEqual(emit[4:], ["--kernel-package", "=", *[f'{item["module"]}={item["path"]}' for item in metadata["sources"]]])
        link = next(command["argv"] for command in metadata["commands"] if command["step"] == "freestanding ELF link")
        for flag in ("-nostdlib", "-static", "-fno-pie", "-fno-stack-protector", "-mno-red-zone", "-mgeneral-regs-only", "-mcmodel=kernel", "-fwrapv", "-no-pie"):
            self.assertIn(flag, link)
        host = next(command["argv"] for command in metadata["commands"] if command["step"] == "Limine host tool")
        self.assertNotIn("-nostdlib", host)
        stage = self.build / "iso_root"
        for relative in ("boot/kernel.elf", "boot/limine/limine-bios-cd.bin", "boot/limine/limine-uefi-cd.bin",
                         "boot/limine/limine-bios.sys", "boot/limine/LICENSE", "boot/limine/3RDPARTY.md",
                         "boot/limine/PROTOCOL-LICENSE", "boot/limine/ZSHARP-LICENSE", "EFI/BOOT/BOOTX64.EFI"):
            self.assertTrue((stage / relative).is_file(), relative)
        self.assertIn("protocol: limine\n    path: boot():/boot/kernel.elf", (stage / "boot/limine/limine.conf").read_text())
        self.invoke()
        self.assertEqual(json.loads((self.build / "metadata.json").read_text())["entry"], "Main:Kernel:Start")

    def test_nested_non_main_descriptor_entry_is_authoritative(self):
        nested = self.project / "Boot"
        nested.mkdir()
        (nested / "Entry.zsharp").write_text("zsharp = type.script\nnoticed room Kernel[] (noticed brain Start[] ())\n")
        self.descriptor.write_text('// descriptor chooses executable script\nzsharp = type.kernel\nStart: "Boot/Entry.zsharp": // no Main fallback\n')
        self.invoke()
        metadata = json.loads((self.build / "metadata.json").read_text())
        self.assertEqual(metadata["entry"], "Boot.Entry:Kernel:Start")
        self.assertEqual(metadata["descriptor"]["start"], "Boot/Entry.zsharp")
        self.assertEqual(metadata["descriptor"]["sha256"], BUILDER.sha256(self.descriptor))
        emit = next(command["argv"] for command in metadata["commands"] if command["step"] == "ZSharp kernel compilation")
        self.assertEqual(emit[3], "Boot.Entry:Kernel:Start")

    def test_descriptor_is_required_with_exact_root_name(self):
        self.descriptor.unlink()
        self.assertIn("exact root filename Kernel.zkern", self.invoke(expected=1).stderr)
        (self.project / "kernel.zkern").write_text('zsharp = type.kernel\nStart: "Main.zsharp":\n')
        self.assertIn("exact root filename Kernel.zkern", self.invoke(expected=1).stderr)
        self.assertFalse(self.command_log.exists())

    def test_descriptor_rejects_bad_grammar_and_preserves_iso(self):
        valid = 'zsharp = type.kernel\nStart: "Main.zsharp":\n'
        for label, text, diagnostic in (
            ("script header", valid.replace("type.kernel", "type.script"), "type.kernel"),
            ("missing Start", "zsharp = type.kernel\n", "Start"),
            ("missing colon", valid.rstrip().rstrip(":"), "Start"),
            ("unquoted Start", valid.replace('"Main.zsharp"', "Main.zsharp"), "Start"),
            ("unknown first field", valid.replace("Start:", "Other:"), "Start"),
            ("unknown extra field", valid + 'Other: "Main.zsharp":', "only the Start field"),
            ("duplicate", valid + 'Start: "Main.zsharp":', "duplicate Start"),
            ("executable statement", valid + 'Print("must not run"):', "trailing statements"),
            ("room declaration", valid + 'noticed room Kernel[] ()', "trailing statements"),
            ("raw NUL", valid + "\0ignored", "NUL"),
            ("oversize", valid + "//" + "x" * BUILDER.KERNEL_DESCRIPTOR_LIMIT, "64 KiB"),
        ):
            with self.subTest(label=label):
                self.descriptor.write_text(text)
                self.output.write_bytes(b"EXISTING")
                self.assertIn(diagnostic, self.invoke(expected=1).stderr)
                self.assertEqual(self.output.read_bytes(), b"EXISTING")
        self.assertFalse(self.command_log.exists())

    def test_descriptor_rejects_unsafe_or_missing_start_paths(self):
        for value, diagnostic in (
            ("../Outside.zsharp", "safe project-relative"), ("/Main.zsharp", "safe project-relative"),
            ("C:/Main.zsharp", "safe project-relative"), ("Boot\\Main.zsharp", "safe project-relative"),
            ("./Main.zsharp", "safe project-relative"), ("Boot//Main.zsharp", "safe project-relative"),
            ("Main.zbc", "safe project-relative"), ("Main.zsharp\0suffix", "safe project-relative"),
            ("Missing.zsharp", "missing or unreadable"),
        ):
            with self.subTest(value=value):
                self.descriptor.write_text('zsharp = type.kernel\nStart: ' + json.dumps(value) + ':\n')
                self.assertIn(diagnostic, self.invoke(expected=1).stderr)
        self.assertFalse(self.command_log.exists())

    def test_descriptor_and_start_sources_cannot_be_symlinks(self):
        saved = self.root / "owned descriptor copy"
        self.descriptor.rename(saved)
        self.descriptor.symlink_to(saved)
        self.assertIn("not a symlink", self.invoke(expected=1).stderr)
        self.descriptor.unlink()
        saved.rename(self.descriptor)
        for target in (self.project / "Main.zsharp", self.root / "Outside.zsharp"):
            with self.subTest(target=target):
                if not target.exists():
                    target.write_text("owned outside fixture")
                link = self.project / "Linked.zsharp"
                link.symlink_to(target)
                self.descriptor.write_text('zsharp = type.kernel\nStart: "Linked.zsharp":\n')
                self.assertIn("must not traverse symlinks", self.invoke(expected=1).stderr)
                link.unlink()
        nested = self.project / "Boot"
        nested.mkdir()
        (nested / "Entry.zsharp").write_text("owned script fixture")
        (self.project / "Alias").symlink_to(nested, target_is_directory=True)
        self.descriptor.write_text('zsharp = type.kernel\nStart: "Alias/Entry.zsharp":\n')
        self.assertIn("must not traverse symlinks", self.invoke(expected=1).stderr)

    def test_extra_descriptors_are_rejected_but_generated_trees_ignored(self):
        extra = self.project / "Other.zkERN"
        extra.write_text("extra descriptor")
        self.assertIn("exactly one .zkern", self.invoke(expected=1).stderr)
        extra.unlink()
        nested = self.project / "Boot"
        nested.mkdir()
        extra = nested / "Kernel.zkern"
        extra.write_text("extra descriptor")
        self.assertIn("exactly one .zkern", self.invoke(expected=1).stderr)
        extra.unlink()
        for excluded in (*BUILDER.EXCLUDED_DIRECTORIES, "Previous.iso.build"):
            folder = self.project / excluded
            folder.mkdir()
            (folder / "Kernel.zkern").write_text("ignored generated descriptor")
            (folder / "Ignored.zsharp").write_text("ignored generated script")
        self.invoke()
        self.assertEqual(json.loads((self.build / "metadata.json").read_text())["entry"], "Main:Kernel:Start")

    def test_output_cannot_overwrite_descriptor(self):
        previous = self.descriptor.read_bytes()
        self.output = self.descriptor
        self.build = Path(str(self.output) + ".build")
        self.assertIn("must not overwrite project inputs", self.invoke(expected=1).stderr)
        self.assertEqual(self.descriptor.read_bytes(), previous)
        self.assertFalse(self.command_log.exists())

    def test_start_must_be_among_collected_sources(self):
        excluded = self.project / "Packages"
        excluded.mkdir()
        (excluded / "Entry.zsharp").write_text("excluded script")
        self.descriptor.write_text('zsharp = type.kernel\nStart: "Packages/Entry.zsharp":\n')
        self.assertIn("not among the collected", self.invoke(expected=1).stderr)
        self.assertFalse(self.command_log.exists())

    def test_internal_directory_symlinks_and_cycles(self):
        nested = self.project / "Tools"
        nested.mkdir()
        (nested / "Math.zsharp").write_text("owned source")
        (self.project / "Alias").symlink_to(nested, target_is_directory=True)
        (nested / "Cycle").symlink_to(self.project, target_is_directory=True)
        sources = BUILDER.collect_sources(self.project, self.build)
        self.assertEqual([item["module"] for item in sources], ["Alias.Math", "Main", "Tools.Math"])

    def test_every_tool_failure_preserves_existing_iso(self):
        for failure in ("settings", "emit", "cc", "host", "iso", "bios", "bios-empty"):
            with self.subTest(failure=failure):
                self.output.write_bytes(b"EXISTING ISO MUST SURVIVE")
                self.invoke(failure=failure, expected=1)
                self.assertEqual(self.output.read_bytes(), b"EXISTING ISO MUST SURVIVE")
                self.assertEqual(json.loads((self.build / "metadata.json").read_text())["status"], "failed")

    def test_bad_elfs_preserve_existing_iso(self):
        for label, payload in (("machine", kernel_elf(machine=183)), ("dynamic executable", kernel_elf(kind=3)),
                               ("undefined", kernel_elf(undefined=True)), ("interpreter", kernel_elf(interp=True)),
                               ("needed shared library", kernel_elf(dynamic=True)), ("truncated", b"\x7fELF")):
            with self.subTest(label=label):
                self.elf.write_bytes(payload)
                self.output.write_bytes(b"EXISTING")
                self.invoke(expected=1)
                self.assertEqual(self.output.read_bytes(), b"EXISTING")
                metadata = json.loads((self.build / "metadata.json").read_text())
                self.assertFalse(any(command["step"] == "hybrid ISO creation" for command in metadata["commands"]))

    def test_asset_integrity_and_manifest_coverage(self):
        (self.assets / "limine/BOOTX64.EFI").write_bytes(b"changed")
        result = self.invoke(expected=1)
        self.assertIn("SHA256 mismatch", result.stderr)
        self.assertFalse(self.command_log.exists())
        self.manifest["files"].pop("limine/BOOTX64.EFI")
        self.write_manifest()
        self.assertIn("required inputs", self.invoke(expected=1).stderr)

    def test_manifest_escape_and_symlink_escape(self):
        self.manifest["files"]["../outside"] = "0" * 64
        self.write_manifest()
        self.assertIn("unsafe path", self.invoke(expected=1).stderr)
        self.manifest["files"].pop("../outside")
        self.write_manifest()
        outside = self.root / "outside asset"
        outside.write_text("owned outside asset")
        target = self.assets / "limine/BOOTX64.EFI"
        target.unlink()
        target.symlink_to(outside)
        self.assertIn("escapes", self.invoke(expected=1).stderr)

    def test_settings_gate_and_safe_pid(self):
        for old, new, diagnostic in (("[1.5.0.0]", "[1.4.1.2]", "1.5.0.0"),
            ('PID: "owned_test":', 'PID: "../escape":', "PID"),
            ('PID: "owned_test":', 'PID: "Has spaces":', "PID"),
            ("zsharp = type.settings", "zsharp = type.script", "type.settings")):
            with self.subTest(new=new):
                (self.project / "project.zsettings").write_text(self.settings.replace(old, new))
                self.assertIn(diagnostic, self.invoke(expected=1).stderr)
                self.assertFalse(self.command_log.exists())

    def test_missing_tool_error_is_actionable(self):
        result = self.invoke(extra=("--cc", "zsharp-nonexistent-compiler-27181"), expected=1)
        self.assertIn("--cc", result.stderr)
        self.assertIn("not found", result.stderr)
        self.assertFalse(self.output.exists())

    def test_output_and_build_input_protection(self):
        self.build.mkdir()
        sentinel = self.build / "user-owned"
        sentinel.write_bytes(b"keep")
        self.assertIn("unmarked", self.invoke(expected=1).stderr)
        self.assertEqual(sentinel.read_bytes(), b"keep")
        sentinel.unlink()
        external = self.root / "external marker"
        external.write_text("keep")
        (self.build / BUILDER.BUILD_MARKER).symlink_to(external)
        self.assertIn("marker must not be a symlink", self.invoke(expected=1).stderr)
        self.assertEqual(external.read_text(), "keep")

    def test_concurrent_build_is_refused(self):
        lock = Path(str(self.output) + ".build.lock")
        lock.write_text('{"pid": 123}')
        self.output.write_bytes(b"EXISTING")
        self.assertIn("locked", self.invoke(expected=1).stderr)
        self.assertEqual(self.output.read_bytes(), b"EXISTING")
        self.assertFalse(self.command_log.exists())
        lock.unlink()
        self.invoke()
        self.assertFalse(lock.exists())

    def test_entry_override_and_bad_module_are_rejected(self):
        self.assertIn("unrecognized arguments: --entry", self.invoke(extra=("--entry", "Other:Kernel:Start"), expected=2).stderr)
        (self.project / "bad-name.zsharp").write_text("bad module name")
        self.assertIn("identifier module names", self.invoke(expected=1).stderr)

    def test_link_objects_are_opt_in_ordered_and_only_passed_to_target_link(self):
        (self.project / "ignored.o").write_bytes(b"not an object")
        self.invoke()
        self.assertEqual(json.loads((self.build / "metadata.json").read_text())["link_objects"], [])

        first = self.root / "@list with spaces # Ω.o"
        first.write_bytes(kernel_elf(kind=1))
        library = self.project / "-Wl,extra option.a"
        # Exercise GNU name tables and BSD extended names without extracting files.
        member = first.read_bytes()
        library.write_bytes(b"!<arch>\n" + archive_member("/", bytes(4)) +
                            archive_member("//", b"long object name.o/\n") + archive_member("/0", member) +
                            archive_member("#1/5", b"foo.o" + member))
        self.invoke(extra=("--link-object", first.name, "--link-object", str(library)))
        metadata = json.loads((self.build / "metadata.json").read_text())
        objects = metadata["link_objects"]
        self.assertEqual([item["path"] for item in objects], [str(first), str(library)])
        staged = [item["staged"] for item in objects]
        for original, item in zip((first, library), objects):
            self.assertEqual(item["sha256"], BUILDER.sha256(original))
            self.assertEqual(item["bytes"], original.stat().st_size)
            self.assertEqual(Path(item["staged"]).read_bytes(), original.read_bytes())
        for command in metadata["commands"]:
            args = command["argv"]
            if command["step"] == "freestanding ELF link":
                start = args.index(str(self.assets / "kernel_runtime.c")) + 1
                self.assertEqual(args[start:start + len(staged)], staged)
            else:
                self.assertFalse(set(staged).intersection(args))
            self.assertNotIn(str(first), args)
            self.assertNotIn(str(library), args)
        self.assertFalse((self.build / "iso_root/inputs").exists())

    def test_invalid_link_inputs_do_not_invoke_tools_or_replace_output(self):
        self.output.write_bytes(b"previous image")
        bad = self.root / "bad.o"
        linked = self.root / "link.o"
        linked.symlink_to(bad)
        archive = self.root / "bad.a"
        good_member = archive_member("good.o/", kernel_elf(kind=1))
        for filename, data, reason in (
            (bad, b"INPUT(/tmp/missing)", "ELF64"),
            (bad, kernel_elf(), "ET_REL"),
            (bad, kernel_elf(kind=1, machine=183), "x86_64"),
            (bad, kernel_elf(kind=1)[:-1], "section table"),
            (archive, b"!<thin>\n" + good_member, "non-thin"),
            (archive, b"!<arch>\n", "no object"),
            (archive, b"!<arch>\n" + good_member[:-5], "truncated"),
            (archive, b"!<arch>\n" + good_member + archive_member("bad.o/", kernel_elf()), "ET_REL"),
            (archive, b"!<arch>\n" + good_member + b"garbage", "malformed"),
        ):
            with self.subTest(reason=reason):
                filename.write_bytes(data)
                self.assertIn(reason, self.invoke(expected=1, extra=("--link-object", filename)).stderr)
        for invalid in (self.root / "missing.o", self.descriptor, linked):
            self.assertIn("--link-object", self.invoke(expected=1, extra=("--link-object", invalid)).stderr)
        self.assertFalse(self.command_log.exists())
        self.assertEqual(self.output.read_bytes(), b"previous image")

    def test_stale_link_input_inside_previous_build_is_preserved_and_rejected(self):
        self.invoke()
        previous = self.build / "previous.o"
        previous.write_bytes(kernel_elf(kind=1))
        self.assertIn("outside", self.invoke(expected=1, extra=("--link-object", previous)).stderr)
        self.assertEqual(previous.read_bytes(), kernel_elf(kind=1))

    def test_private_helper_arguments_cannot_be_overridden(self):
        for value in (("--assets", self.project), ("--zsharp=override",), ("--library",)):
            self.assertIn("private", self.invoke(expected=2, extra=value).stderr)
        self.assertFalse(self.command_log.exists())

    def test_unstripped_symbols_and_entry_are_required(self):
        payload = bytearray(kernel_elf())
        struct.pack_into("<Q", payload, 24, 0x400000)
        self.elf.write_bytes(payload)
        with self.assertRaisesRegex(BUILDER.BuildError, "entry point"):
            BUILDER.inspect_elf(self.elf)
        payload = bytearray(kernel_elf())
        section_offset = struct.unpack_from("<Q", payload, 40)[0]
        struct.pack_into("<I", payload, section_offset + 3 * 64 + 4, 1)
        self.elf.write_bytes(payload)
        with self.assertRaisesRegex(BUILDER.BuildError, "no symbol table"):
            BUILDER.inspect_elf(self.elf)


if __name__ == "__main__":
    if os.name != "posix":
        print("ISO orchestration fixtures require POSIX executable scripts; native settings/compiler tests run separately.")
        raise SystemExit(77)
    unittest.main()
