#!/usr/bin/env python3
"""Build a freestanding x86_64 Z# kernel and a Limine BIOS/UEFI ISO.

Boot assets are pinned locally. Declared source dependencies are resolved by
the normal Z# Store installer before compilation; the resulting guest is offline.
ISO layout follows the official Limine C template and v12 usage instructions:
https://github.com/limine-bootloader/limine-c-template/blob/trunk/GNUmakefile
https://github.com/limine-bootloader/limine/blob/v12.x/USAGE.md
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import stat
import struct
import subprocess
import sys
import time
import zipfile


REQUIRED_ASSETS = (
    "LICENSE", "kernel_runtime.c", "zsharp_kernel_runtime.h", "zsharp_kernel_assets.h",
    "zsharp_kernel_memory.h", "linker.ld",
    "limine/limine.c", "limine/limine-bios-hdd.h", "limine/BOOTX64.EFI", "limine/limine-bios-cd.bin",
    "limine/limine-bios.sys", "limine/limine-uefi-cd.bin", "limine/LICENSE",
    "limine/3RDPARTY.md", "limine-protocol/limine.h", "limine-protocol/LICENSE",
)
EXCLUDED_DIRECTORIES = {".git", "build", "Build", "Packages", "Dependencies", ".zsharp"}
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*\Z")
KERNEL_DESCRIPTOR_LIMIT = 64 * 1024
BUILD_MARKER = ".zsharp-kernel-build.json"


class BuildError(Exception):
    pass


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def within(path, root):
    try:
        path.relative_to(root)
        return True
    except ValueError:
        return False


def verify_assets(assets):
    manifest_path = assets / "manifest.json"
    if not within(manifest_path.resolve(), assets):
        raise BuildError("kernel asset manifest escapes its asset directory")
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise BuildError(f"could not read pinned kernel asset manifest '{manifest_path}': {error}") from error
    if not isinstance(manifest, dict) or manifest.get("schema") != 1 or not isinstance(manifest.get("files"), dict):
        raise BuildError("kernel asset manifest must have schema 1 and a files/SHA256 mapping")
    files = manifest["files"]
    missing = sorted(set(REQUIRED_ASSETS) - set(files))
    if missing:
        raise BuildError("kernel asset manifest does not cover required inputs: " + ", ".join(missing))
    verified = {}
    for relative, expected in sorted(files.items()):
        if not isinstance(relative, str) or not isinstance(expected, str) or not re.fullmatch(r"[a-fA-F0-9]{64}", expected):
            raise BuildError("kernel asset manifest contains an invalid path or SHA256")
        path = Path(relative)
        if path.is_absolute() or ".." in path.parts or "\\" in relative:
            raise BuildError(f"unsafe path in kernel asset manifest: {relative!r}")
        resolved = (assets / path).resolve()
        if not within(resolved, assets) or not resolved.is_file():
            raise BuildError(f"required kernel asset is missing or escapes its asset directory: {relative}")
        actual = sha256(resolved)
        if actual != expected.lower():
            raise BuildError(f"pinned kernel asset SHA256 mismatch: {relative}; restore the bundled assets")
        verified[relative] = actual
    return manifest, verified


def project_settings(project):
    settings = project / "project.zsettings"
    resolved = settings.resolve()
    if not within(resolved, project) or not resolved.is_file():
        raise BuildError("ISO projects require a project.zsettings file inside the project")
    try:
        source = settings.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as error:
        raise BuildError(f"could not read project.zsettings: {error}") from error
    if "\0" in source:
        raise BuildError("project.zsettings contains a NUL byte")
    # Native `kernel-settings` below validates the complete settings grammar. Tokenize
    # strings/comments here so text in a description cannot spoof PID/ZSharp.
    tokens = []
    for match in re.finditer(r'"(?:[^"\\]|\\.)*"|//[^\n]*|\s+|[A-Za-z_][A-Za-z0-9_]*|[0-9]+|.', source):
        token = match.group()
        if not token.isspace() and not token.startswith("//"):
            tokens.append(token)
    if tokens[:5] != ["zsharp", "=", "type", ".", "settings"]:
        raise BuildError("project.zsettings must start with zsharp = type.settings")
    fields = {}
    depth = 0
    for index, token in enumerate(tokens[5:], start=5):
        if token in ("(", "["):
            depth += 1
        elif token in (")", "]"):
            depth -= 1
        elif depth == 0 and token in ("PID", "ZSharp", "Project"):
            if token in fields:
                raise BuildError(f"duplicate {token} in project.zsettings")
            if tokens[index + 1:index + 2] != [":"]:
                raise BuildError(f"invalid {token} field in project.zsettings")
            if token == "ZSharp":
                value = tokens[index + 2:index + 12]
                if len(value) != 10 or value[0] != "[" or value[8:] != ["]", ":"] or any(value[i] != "." for i in (2, 4, 6)) or any(not value[i].isdigit() for i in (1, 3, 5, 7)):
                    raise BuildError("project.zsettings requires ZSharp: [1.5.0.0]: or newer")
                fields[token] = tuple(int(value[i]) for i in (1, 3, 5, 7))
            else:
                try:
                    fields[token] = json.loads(tokens[index + 2])
                except (IndexError, ValueError) as error:
                    raise BuildError(f"invalid quoted {token} in project.zsettings") from error
    if not isinstance(fields.get("PID"), str) or not re.fullmatch(r"[a-z0-9_]+", fields["PID"]):
        raise BuildError("ISO project PID must use lowercase ASCII letters, numbers, and underscores only")
    if fields.get("ZSharp", ()) < (1, 5, 0, 0):
        raise BuildError("kernel ISO packaging requires ZSharp: [1.5.0.0]: or newer in project.zsettings")
    return {"pid": fields["PID"], "name": fields.get("Project", fields["PID"]),
            "zsharp": list(fields["ZSharp"]), "settings_sha256": sha256(settings)}


def selected_project_files(project, build_directory):
    """Walk the same selected tree for source collection and descriptor count."""
    for directory, names, filenames in os.walk(project, followlinks=True):
        parent = Path(directory)
        ancestors = set()
        cursor = parent
        while within(cursor, project):
            ancestors.add(cursor.resolve())
            if cursor == project:
                break
            cursor = cursor.parent
        selected = []
        for name in sorted(names):
            try:
                resolved = (parent / name).resolve()
            except (OSError, RuntimeError):
                continue
            if (name in EXCLUDED_DIRECTORIES or name.endswith(".iso.build") or
                    not within(resolved, project) or resolved in ancestors or
                    within(resolved, build_directory)):
                continue
            if any(part in EXCLUDED_DIRECTORIES for part in resolved.relative_to(project).parts):
                continue
            selected.append(name)
        names[:] = selected
        for name in sorted(filenames):
            yield parent / name


def collect_sources(project, build_directory):
    result = []
    for path in selected_project_files(project, build_directory):
        if not path.name.endswith(".zsharp"):
            continue
        try:
            resolved = path.resolve()
        except (OSError, RuntimeError):
            continue
        if not within(resolved, project) or not resolved.is_file():
            continue
        if any(part in EXCLUDED_DIRECTORIES for part in resolved.relative_to(project).parts[:-1]):
            continue
        relative = path.relative_to(project)
        parts = (*relative.parts[:-1], relative.stem)
        if not all(IDENTIFIER.fullmatch(part) for part in parts):
            raise BuildError(f"kernel source path must form identifier module names: {relative}")
        result.append({"module": ".".join(parts), "path": str(resolved),
                       "relative_path": relative.as_posix(), "sha256": sha256(resolved)})
    result.sort(key=lambda item: item["relative_path"])
    modules = [item["module"] for item in result]
    if not result:
        raise BuildError("kernel project contains no .zsharp source files")
    if len(modules) != len(set(modules)):
        raise BuildError("kernel source paths produce duplicate module names")
    return result


def kernel_graph(project, build_directory, zsharp, runner, *, library=False):
    """Resolve exact versions, then collect one isolated source namespace per PID.

    Settings are parsed by the native compiler, not a second settings grammar.
    Dependencies are installed by its existing ZIP/CRC/SHA256-checked resolver.
    Every edge is relative to the project declaring it, as in hosted projects.
    """
    def read_settings(root):
        path = root / "project.zsettings"
        if descriptor_link(path) or not within(path.resolve(), root):
            raise BuildError(f"kernel dependency settings must be a real file inside {root}")
        try:
            data = json.loads(runner.run("kernel settings", zsharp + ["kernel-settings", str(path), "--json"]))
        except ValueError as error:
            raise BuildError(f"native compiler returned invalid settings metadata for {root}") from error
        data["settings_sha256"] = sha256(path)
        return data

    root_settings = read_settings(project)
    if root_settings["dependencies"]:
        runner.run("resolve kernel dependencies", zsharp + ["kernel-dependencies", str(project)])
    packages = {}
    active = []
    sources = []
    records = []

    def visit(root, settings, package_id):
        if len(active) >= 32:
            raise BuildError("kernel dependency graph exceeds 32 levels")
        pid, version = settings["pid"], tuple(settings["version"])
        if pid in active:
            raise BuildError("kernel dependency cycle: " + " -> ".join([*active, pid]))
        if package_id and not re.fullmatch(r"[a-z_][a-z0-9_]*", pid):
            raise BuildError(f"kernel dependency PID must form a module identifier: {pid}")
        direct = [item["pid"] for item in settings["dependencies"]]
        local = collect_sources(root, build_directory)
        if package_id:
            for path in selected_project_files(root, build_directory):
                if path.suffix.lower() == ".zkern":
                    raise BuildError(f"kernel library {pid} must contain scripts, not a Kernel.zkern descriptor")
        for item in local:
            if any(item["module"] == dep or item["module"].startswith(dep + ".") for dep in direct):
                raise BuildError(f"local module {item['module']} conflicts with a declared dependency namespace in {pid}")
        signature = (settings["settings_sha256"], tuple((item["module"], item["sha256"]) for item in local))
        previous = packages.get(pid)
        if previous:
            if previous["version"] != version:
                raise BuildError(f"conflicting kernel dependency versions for {pid}: {previous['version']} and {version}")
            if previous["signature"] != signature:
                raise BuildError(f"different local contents for kernel dependency {pid} at the same version")
            return
        if len(packages) >= 128:
            raise BuildError("kernel dependency graph exceeds 128 projects")
        packages[pid] = {"version": version, "signature": signature}
        active.append(pid)
        for item in local:
            item.update({"package_id": package_id, "dependency_ids": direct})
        sources.extend(local)
        records.append({"pid": pid, "version": list(version), "package_id": package_id,
                        "project": str(root), "settings_sha256": settings["settings_sha256"],
                        "dependencies": settings["dependencies"]})
        for dependency in settings["dependencies"]:
            child = root
            for part in ("Dependencies", dependency["pid"], ".".join(map(str, dependency["version"]))):
                child = child / part
                if descriptor_link(child):
                    raise BuildError(f"kernel dependency path must not contain symlinks: {child}")
            child = child.resolve(strict=True)
            if not within(child, root) or not child.is_dir():
                raise BuildError(f"kernel dependency escapes its declaring project: {dependency['pid']}")
            child_settings = read_settings(child)
            if child_settings["pid"] != dependency["pid"] or child_settings["version"] != dependency["version"]:
                raise BuildError(f"kernel dependency PID/version mismatch: {dependency['pid']}")
            visit(child, child_settings, dependency["pid"])
        active.pop()

    visit(project, root_settings, root_settings["pid"] if library else "")
    if len(sources) > 128:
        raise BuildError("kernel compilation exceeds 128 source modules across all dependencies")
    return root_settings, sources, records


def kernel_emit_arguments(sources, records):
    arguments = []
    for item in records:
        arguments += ["--kernel-package", item["package_id"] + "=" + ",".join(dep["pid"] for dep in item["dependencies"])]
    for item in sources:
        name = (item["package_id"] + "/" if item["package_id"] else "") + item["module"]
        arguments.append(name + "=" + item["path"])
    return arguments


def verify_library_sources(archive, settings, sources):
    """The archive must contain exactly the source bytes just type-checked.

    The ordinary package writer honors .zignore, while kernel source selection
    is defined by this profile. Do not publish an apparently valid library
    whose package filters silently removed one of its required modules.
    """
    expected = {item["relative_path"]: item["sha256"] for item in sources
                if item["package_id"] == settings["pid"]}
    expected["project.zsettings"] = settings["settings_sha256"]
    try:
        with zipfile.ZipFile(archive) as package:
            actual = {name for name in package.namelist()
                      if name.endswith(".zsharp") or name == "project.zsettings"}
            if actual != set(expected):
                raise BuildError("kernel source package filters must preserve every selected .zsharp file and project.zsettings; check .zignore")
            for name, digest in expected.items():
                if hashlib.sha256(package.read(name)).hexdigest() != digest:
                    raise BuildError(f"kernel source package changed after validation: {name}")
    except (zipfile.BadZipFile, RuntimeError) as error:
        raise BuildError(f"kernel source archive verification failed: {error}") from error


def descriptor_link(path):
    status = path.lstat()
    return stat.S_ISLNK(status.st_mode) or bool(
        getattr(status, "st_file_attributes", 0) & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400))


def kernel_descriptor(project, build_directory, sources):
    descriptor = project / "Kernel.zkern"
    if not any(path.name == "Kernel.zkern" for path in project.iterdir()):
        raise BuildError("kernel project requires the exact root filename Kernel.zkern")
    if descriptor_link(descriptor) or not descriptor.is_file():
        raise BuildError("root Kernel.zkern must be a regular file, not a symlink or directory")
    descriptors = sorted(path.relative_to(project).as_posix()
                         for path in selected_project_files(project, build_directory)
                         if path.suffix.lower() == ".zkern")
    if descriptors != ["Kernel.zkern"]:
        raise BuildError("kernel project must contain exactly one .zkern file, root Kernel.zkern; found: " +
                         ", ".join(descriptors))
    try:
        with descriptor.open("rb") as stream:
            payload = stream.read(KERNEL_DESCRIPTOR_LIMIT + 1)
        if len(payload) > KERNEL_DESCRIPTOR_LIMIT:
            raise BuildError("Kernel.zkern exceeds the 64 KiB descriptor limit")
        if b"\0" in payload:
            raise BuildError("Kernel.zkern contains a NUL byte")
        source = payload.decode("utf-8")
    except (OSError, UnicodeError) as error:
        raise BuildError(f"could not read UTF-8 Kernel.zkern: {error}") from error
    tokens = []
    for match in re.finditer(r'"(?:[^"\\]|\\.)*"|//[^\r\n]*|[ \t\r\n]+|[A-Za-z_][A-Za-z0-9_]*|.', source):
        token = match.group()
        if not re.fullmatch(r"[ \t\r\n]+", token) and not token.startswith("//"):
            tokens.append(token)
    if tokens[:5] != ["zsharp", "=", "type", ".", "kernel"]:
        raise BuildError("Kernel.zkern must start with zsharp = type.kernel")
    if len(tokens) < 9 or tokens[5:7] != ["Start", ":"] or tokens[8] != ":":
        raise BuildError('Kernel.zkern requires only Start: "project-relative.zsharp": after its header')
    if len(tokens) != 9:
        if "Start" in tokens[9:]:
            raise BuildError("Kernel.zkern contains a duplicate Start field")
        raise BuildError("Kernel.zkern permits only the Start field; unknown fields and trailing statements are not supported")
    try:
        relative = json.loads(tokens[7])
    except ValueError as error:
        raise BuildError("Kernel.zkern Start must be a quoted project-relative .zsharp path") from error
    if (not isinstance(relative, str) or not relative or
            not relative.endswith(".zsharp") or
            any(ord(character) < 32 or 0xd800 <= ord(character) <= 0xdfff for character in relative) or
            any(character in relative for character in "\\:") or relative.startswith("/") or
            any(part in ("", ".", "..") for part in relative.split("/"))):
        raise BuildError("Kernel.zkern Start requires a safe project-relative .zsharp path")
    selected = project
    try:
        for part in relative.split("/"):
            selected = selected / part
            if descriptor_link(selected):
                raise BuildError("Kernel.zkern Start must not traverse symlinks or junctions")
        resolved = selected.resolve(strict=True)
    except OSError as error:
        raise BuildError(f"Kernel.zkern Start source is missing or unreadable: {relative}") from error
    if not within(resolved, project) or not resolved.is_file():
        raise BuildError("Kernel.zkern Start source must be a regular .zsharp file inside the project")
    entry = next((item for item in sources if item["relative_path"] == relative and item["path"] == str(resolved)), None)
    if entry is None:
        raise BuildError("Kernel.zkern Start source is not among the collected project sources (excluded or generated path)")
    return {"path": str(descriptor), "relative_path": "Kernel.zkern",
            "sha256": hashlib.sha256(payload).hexdigest(), "start": relative,
            "module": entry["module"]}


def tool_command(value, label, option):
    try:
        arguments = [value] if Path(value).is_file() else shlex.split(value)
    except ValueError as error:
        raise BuildError(f"invalid {option} command: {error}") from error
    if not arguments:
        raise BuildError(f"{label} command is empty; provide {option}")
    executable = shutil.which(arguments[0])
    if executable is None:
        raise BuildError(f"{label} '{arguments[0]}' was not found; provide {option} with a local executable")
    arguments[0] = str(Path(executable).resolve())
    return arguments


class ImageTools:
    """Keep the Z# compiler on its host. Only the ELF/ISO tools may run in WSL."""

    def __init__(self, options):
        cc = options.cc or os.environ.get("ZSHARP_KERNEL_CC")
        host = options.host_cc or os.environ.get("ZSHARP_KERNEL_HOST_CC")
        iso = options.xorriso or os.environ.get("ZSHARP_KERNEL_XORRISO") or os.environ.get("ZSHARP_XORRISO")
        self.prefix = []
        self.translated = {}
        if options.wsl and os.name != "nt":
            raise BuildError("--wsl is only needed on Windows")
        if options.wsl or (os.name == "nt" and not any((cc, host, iso))
                           and not (shutil.which("cc") and shutil.which("xorriso"))):
            wsl = Path(os.environ["SystemRoot"]) / "System32/wsl.exe"
            if not wsl.is_file():
                raise BuildError("ISO packaging needs WSL with cc and xorriso, or configured native build tools")
            self.prefix = [str(wsl), "--exec"]
        self.compiler = self.command(cc or "cc", "kernel C compiler", "--cc")
        self.host = self.command(host or "cc", "host C compiler", "--host-cc")
        self.iso = self.command(iso or "xorriso", "ISO creation tool xorriso", "--xorriso")

    def path(self, value):
        if not self.prefix:
            return str(value)
        # Use the distribution's mount configuration. Never interpolate a
        # project path or tool argument into a shell command.
        path = Path(value).absolute()
        for parent in path.parents:
            if parent in self.translated:
                return self.translated[parent] + "/" + path.relative_to(parent).as_posix()
        if path not in self.translated:
            try:
                result = subprocess.run(self.prefix + ["wslpath", "-a", "-u", str(path)],
                                        capture_output=True, timeout=30, check=True)
                translated = result.stdout.decode("utf-8").rstrip("\r\n")
            except (OSError, subprocess.SubprocessError, UnicodeError) as error:
                raise BuildError(f"Cannot map {path} into WSL. Check the default Linux distribution.") from error
            if not translated.startswith("/"):
                raise BuildError(f"WSL did not return a Linux path for {path}")
            self.translated[path] = translated
        return self.translated[path]

    def command(self, value, label, option):
        if not self.prefix:
            return tool_command(value, label, option)
        if Path(value).is_file():
            return self.prefix + [self.path(value)]
        try:
            command = shlex.split(value)
        except ValueError as error:
            raise BuildError(f"invalid {option} command: {error}") from error
        if not command:
            raise BuildError(f"{label} command is empty")
        return self.prefix + command


def write_metadata(directory, metadata):
    temporary = directory / "metadata.json.tmp"
    temporary.write_text(json.dumps(metadata, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    os.replace(temporary, directory / "metadata.json")


@contextmanager
def exclusive_build(output):
    lock = output.with_name(output.name + ".build.lock")
    try:
        descriptor = os.open(lock, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    except FileExistsError as error:
        raise BuildError(f"ISO output is locked by another or interrupted build: {lock}; remove the lock only after confirming no build is running") from error
    identity = os.fstat(descriptor)
    try:
        with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
            json.dump({"pid": os.getpid(), "output": str(output), "created": time.time()}, stream)
            stream.write("\n")
        yield
    finally:
        try:
            current = lock.lstat()
            if (current.st_dev, current.st_ino) == (identity.st_dev, identity.st_ino):
                lock.unlink()
        except FileNotFoundError:
            pass


def prepare_build(directory, output):
    if directory.is_symlink():
        raise BuildError(f"build directory must not be a symlink: {directory}")
    marker = directory / BUILD_MARKER
    if marker.is_symlink():
        raise BuildError(f"build ownership marker must not be a symlink: {marker}")
    identity = {"schema": 1, "kind": "zsharp-kernel-iso", "output": str(output)}
    if directory.exists():
        if not directory.is_dir():
            raise BuildError(f"build path is not a directory: {directory}")
        if any(directory.iterdir()):
            try:
                previous = json.loads(marker.read_text(encoding="utf-8"))
            except (OSError, ValueError) as error:
                raise BuildError(f"refusing to replace a nonempty unmarked build directory: {directory}") from error
            if previous != identity:
                raise BuildError(f"build directory belongs to a different output: {directory}")
    else:
        directory.mkdir()
    # This is a dedicated marked build directory; never delete project files or
    # the existing final ISO. unlink/rmtree do not follow top-level symlinks.
    for item in directory.iterdir():
        if item.name == BUILD_MARKER:
            continue
        if item.is_symlink() or item.is_file():
            item.unlink()
        elif item.is_dir():
            shutil.rmtree(item)
        else:
            raise BuildError(f"unexpected entry in build directory: {item}")
    marker.write_text(json.dumps(identity) + "\n", encoding="utf-8")


class Runner:
    def __init__(self, directory, metadata):
        self.directory, self.metadata = directory, metadata
        self.environment = os.environ.copy()
        for key in ("ZSHARP_SKIP_DESKTOP_INTEGRATION", "ZSHARP_SKIP_ASSOCIATION_INSTALL", "ZSHARP_SKIP_UPDATE_CHECK"):
            self.environment[key] = "1"

    def run(self, label, arguments):
        record = {"step": label, "argv": list(map(str, arguments))}
        self.metadata["commands"].append(record)
        write_metadata(self.directory, self.metadata)
        try:
            process = subprocess.run(record["argv"], cwd=self.directory, env=self.environment,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     timeout=300, check=False)
        except (OSError, subprocess.TimeoutExpired) as error:
            record["error"] = str(error)
            write_metadata(self.directory, self.metadata)
            raise BuildError(f"{label} could not complete: {error}") from error
        log = f"{len(self.metadata['commands']):02d}-{label.replace(' ', '-')}.log"
        (self.directory / log).write_bytes(process.stdout)
        record.update({"returncode": process.returncode, "log": log})
        write_metadata(self.directory, self.metadata)
        if process.returncode:
            detail = process.stdout.decode("utf-8", errors="replace")[-12000:].strip()
            raise BuildError(f"{label} failed (exit {process.returncode}); see {self.directory / log}\n{detail}")
        return process.stdout.decode("utf-8", errors="replace").strip()


def inspect_elf(path):
    try:
        data = path.read_bytes()
    except OSError as error:
        raise BuildError(f"kernel compiler did not produce a readable ELF file: {error}") from error
    if len(data) < 64 or data[:7] != b"\x7fELF\x02\x01\x01":
        raise BuildError("kernel must be a little-endian ELF64 executable for x86_64")
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    _, kind, machine, version, entry, phoff, shoff, _, ehsize, phsize, phcount, shsize, shcount, _ = header
    if kind != 2 or machine != 62 or version != 1 or ehsize != 64:
        raise BuildError("kernel must be an x86_64 ET_EXEC ELF64 file; select an x86_64 freestanding C compiler")
    if not phcount or phcount == 0xffff or phsize != 56 or not shcount or shsize != 64:
        raise BuildError("kernel ELF requires ordinary program headers and an unstripped symbol table")

    def region(offset, size, label):
        if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
            raise BuildError(f"truncated or invalid kernel ELF {label}")
        return data[offset:offset + size]

    region(phoff, phsize * phcount, "program headers")
    region(shoff, shsize * shcount, "section headers")
    executable_entry = False
    loads = 0
    dynamic_regions = set()
    for index in range(phcount):
        ptype, flags, offset, address, _, filesz, memsz, _ = struct.unpack_from("<IIQQQQQQ", data, phoff + phsize * index)
        region(offset, filesz, "segment")
        if ptype == 3:
            raise BuildError("kernel ELF contains PT_INTERP; hosted dynamic executables cannot boot as this kernel")
        if ptype == 2:
            dynamic_regions.add((offset, filesz))
        if ptype == 1:
            loads += 1
            if filesz > memsz:
                raise BuildError("kernel ELF load segment has files larger than its memory size")
            executable_entry |= bool(flags & 1) and address <= entry < address + memsz
    if not executable_entry:
        raise BuildError("kernel ELF entry point is not inside an executable load segment")
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + shsize * index) for index in range(shcount)]
    symbol_tables = 0
    for section in sections:
        _, section_type, _, _, offset, size, link, _, _, entsize = section
        if section_type != 8:
            region(offset, size, "section")
        if section_type == 6:
            dynamic_regions.add((offset, size))
        if section_type not in (2, 11):
            continue
        symbol_tables += 1
        if entsize != 24 or size < 24 or size % entsize or link >= len(sections) or sections[link][1] != 3:
            raise BuildError("invalid kernel ELF symbol table")
        strings_section = sections[link]
        strings = region(strings_section[4], strings_section[5], "symbol names")
        if not strings or strings[0] != 0 or region(offset, 24, "null symbol") != bytes(24):
            raise BuildError("invalid kernel ELF null symbol or string table")
        for symbol_offset in range(offset, offset + size, entsize):
            name, _, _, section_index, _, _ = struct.unpack_from("<IBBHQQ", data, symbol_offset)
            if name >= len(strings):
                raise BuildError("invalid kernel ELF symbol name")
            if section_index == 0xffff:
                raise BuildError("extended kernel ELF symbol indexes are not supported")
            if section_index == 0 and symbol_offset != offset:
                end = strings.find(b"\0", name)
                if end < 0:
                    raise BuildError("unterminated kernel ELF symbol name")
                symbol = strings[name:end].decode("utf-8", errors="replace") or "<unnamed>"
                raise BuildError(f"kernel ELF contains undefined symbol '{symbol}'; provide freestanding definitions")
    if not symbol_tables:
        raise BuildError("kernel ELF has no symbol table; do not strip it before ISO validation")
    for offset, size in dynamic_regions:
        if size % 16:
            raise BuildError("invalid kernel ELF dynamic table")
        for current in range(offset, offset + size, 16):
            tag, _ = struct.unpack_from("<qQ", data, current)
            if tag == 1:
                raise BuildError("kernel ELF contains DT_NEEDED; shared host libraries are not supported")
            if tag == 0:
                break
    return {"format": "ELF64", "architecture": "x86_64", "type": "ET_EXEC",
            "entry": hex(entry), "load_segments": loads, "undefined_symbols": 0,
            "pt_interp": False, "dt_needed": False, "sha256": hashlib.sha256(data).hexdigest()}


def check_relocatable(stream, size, label):
    """Reject scripts, executables and foreign objects before invoking the linker."""
    header = stream.read(64) if size >= 64 else b""
    if len(header) != 64 or header[:7] != b"\x7fELF\x02\x01\x01":
        raise BuildError(f"--link-object requires a little-endian ELF64 object: {label}")
    _, kind, machine, version, _, _, sections, _, header_size, _, _, stride, count, _ = \
        struct.unpack("<16sHHIQQQIHHHHHH", header)
    if (kind, machine, version, header_size) != (1, 62, 1, 64):
        raise BuildError(f"--link-object requires x86_64 ET_REL objects: {label}")
    if sections < 64 or stride != 64 or sections + stride * max(1, count) > size:
        raise BuildError(f"--link-object has an invalid ELF section table: {label}")


def check_archive(stream, size, label):
    # Thin archives would resolve external filenames at link time. Only accept
    # self-contained ar files, checking even members the linker may not need.
    if stream.read(8) != b"!<arch>\n":
        raise BuildError(f"--link-object requires a regular (non-thin) static archive: {label}")
    found = False
    while stream.tell() < size:
        header = stream.read(60)
        if len(header) != 60 or header[58:] != b"`\n" or not header[48:58].strip().isdigit():
            raise BuildError(f"--link-object has a malformed archive header: {label}")
        length = int(header[48:58])
        start = stream.tell()
        end = start + length + length % 2
        if end > size:
            raise BuildError(f"--link-object has a truncated archive member: {label}")
        name = header[:16].rstrip()
        if name.startswith(b"#1/"):  # BSD extended filename before member data
            if not name[3:].isdigit() or int(name[3:]) > length:
                raise BuildError(f"--link-object has an invalid archive member name: {label}")
            skip = int(name[3:])
            name = stream.read(min(skip, 256)).rstrip(b"\0")
            length -= skip
            stream.seek(start + skip)
        # GNU symbol/filename tables and BSD archive indexes are not objects.
        if name not in (b"/", b"//", b"/SYM64/") and not re.fullmatch(rb"__\.SYMDEF(?:_64)?(?: SORTED)?/?", name):
            check_relocatable(stream, length, f"{label} ({name.decode(errors='replace')})")
            found = True
        stream.seek(end)
    if not found:
        raise BuildError(f"--link-object archive contains no object files: {label}")


def link_inputs(paths, directory):
    # Resolve relative paths in the caller's working directory, before any
    # previous build tree is cleaned. No project or dependency file is scanned.
    result = []
    for path in paths:
        if path.suffix.lower() not in (".o", ".a"):
            raise BuildError(f"--link-object expects a .o or .a filename: {path}")
        if not path.is_file() or descriptor_link(path):
            raise BuildError(f"--link-object needs an existing regular file (symlinks are disabled): {path}")
        resolved = path.resolve(strict=True)
        if within(resolved, directory):
            raise BuildError(f"--link-object must be outside the ISO build directory: {path}")
        result.append(resolved)
    return result


def stage_link_inputs(paths, directory):
    """Link exactly the bytes recorded in metadata, in command-line order."""
    objects = []
    if paths:
        (directory / "inputs").mkdir()
    for index, path in enumerate(paths):
        # Keep filenames out of the tool's option/response-file syntax.
        staged = directory / "inputs" / f"{index:04d}{path.suffix.lower()}"
        digest = hashlib.sha256()
        with path.open("rb") as source, staged.open("x+b") as target:
            for block in iter(lambda: source.read(1024 * 1024), b""):
                target.write(block)
                digest.update(block)
            size = target.tell()
            target.seek(0)
            if staged.suffix == ".a":
                check_archive(target, size, path)
            else:
                check_relocatable(target, size, path)
        objects.append({"path": str(path), "staged": str(staged), "bytes": size, "sha256": digest.hexdigest()})
    return objects


def build(options):
    project = options.project.resolve(strict=True)
    if project.is_file() and project.name == "project.zsettings":
        project = project.parent
    if not project.is_dir():
        raise BuildError("kernel project must be a directory or its project.zsettings file")
    assets = options.assets.resolve(strict=True)
    manifest, asset_hashes = verify_assets(assets)
    settings = project_settings(project)
    if options.output.name in ("", ".", ".."):
        raise BuildError("ISO output requires a filename")
    requested_output = options.output.absolute()
    parent = requested_output.parent.resolve(strict=True)
    requested_output = parent / requested_output.name
    output = requested_output if requested_output.name.lower().endswith(".iso") else requested_output.with_name(requested_output.name + ".iso")
    if output.is_symlink() or (output.exists() and not output.is_file()):
        raise BuildError("ISO output must be a regular file path, not a directory or symlink")
    directory = output.with_name(output.name + ".build")
    if within(project, directory) or within(assets, directory):
        raise BuildError("ISO build directory must not contain the project or bundled assets")
    inputs = link_inputs(options.link_object, directory)
    sources = collect_sources(project, directory)
    descriptor = kernel_descriptor(project, directory, sources)
    entry = descriptor["module"] + ":Kernel:Start"
    protected = {Path(item["path"]) for item in sources} | {project / "project.zsettings", project / "Kernel.zkern", *inputs}
    if output in protected or requested_output in protected or within(output, assets):
        raise BuildError("ISO output must not overwrite project inputs or bundled assets")
    zsharp = tool_command(str(options.zsharp), "Z# compiler", "--zsharp")
    tools = ImageTools(options)
    compiler, host_compiler, xorriso = tools.compiler, tools.host, tools.iso
    path = tools.path
    with exclusive_build(output):
        prepare_build(directory, output)
        metadata = {"schema": 1, "status": "building", "profile": "zsharp-kernel-x86_64",
                    "project": str(project), "settings": settings, "descriptor": descriptor, "entry": entry,
                    "output": str(output), "assets": str(assets), "asset_sha256": asset_hashes,
                    "bootloader": manifest.get("bootloader"), "protocol": manifest.get("protocol"),
                    "sources": sources, "commands": [], "tools": {}, "started_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
        runner = Runner(directory, metadata)
        try:
            metadata["link_objects"] = stage_link_inputs(inputs, directory)
            for label, command, flag in (("zsharp", zsharp, "--version"), ("kernel-cc", compiler, "--version"),
                                         ("host-cc", host_compiler, "--version"), ("xorriso", xorriso, "-version")):
                metadata["tools"][label] = {"argv": command, "version": runner.run(label + " version", command + [flag])}
            settings, sources, packages = kernel_graph(project, directory, zsharp, runner)
            protected.update(Path(item["path"]) for item in sources)
            protected.update(Path(item["project"]) / "project.zsettings" for item in packages)
            if output in protected:
                raise BuildError("ISO output must not overwrite dependency source or settings")
            metadata.update({"settings": settings, "sources": sources, "packages": packages})
            generated, elf = directory / "kernel.c", directory / "kernel.elf"
            runner.run("ZSharp kernel compilation", zsharp + ["kernel-emit", str(generated), entry] +
                       kernel_emit_arguments(sources, packages))
            if not generated.is_file():
                raise BuildError("Z# compiler reported success but did not emit kernel.c")
            flags = ["-std=gnu11", "-ffreestanding", "-fno-builtin", "-nostdlib", "-static", "-fno-pie",
                     "-fno-stack-protector", "-mno-red-zone", "-mgeneral-regs-only", "-mcmodel=kernel", "-fwrapv", "-O2"]
            path(directory)
            runner.run("freestanding ELF link", compiler + flags + ["-I", path(assets), "-I", path(assets / "limine-protocol"),
                       path(generated), path(assets / "kernel_runtime.c"),
                       *(path(item["staged"]) for item in metadata["link_objects"]),
                       "-Xlinker", "-T", "-Xlinker", path(assets / "linker.ld"),
                       "-Wl,--build-id=none", "-Wl,-z,max-page-size=0x1000", "-no-pie", "-o", path(elf)])
            metadata["elf"] = inspect_elf(elf)
            metadata["generated_c_sha256"] = sha256(generated)
            host_tool = directory / ("limine.exe" if os.name == "nt" and not tools.prefix else "limine")
            runner.run("Limine host tool", host_compiler + ["-std=gnu11", "-O2", path(assets / "limine/limine.c"), "-o", path(host_tool)])
            if not host_tool.is_file():
                raise BuildError("host compiler reported success but did not create the Limine installer")
            stage = directory / "iso_root"
            boot = stage / "boot/limine"
            boot.mkdir(parents=True)
            (stage / "EFI/BOOT").mkdir(parents=True)
            shutil.copyfile(elf, stage / "boot/kernel.elf")
            for name in ("limine-bios-cd.bin", "limine-bios.sys", "limine-uefi-cd.bin", "LICENSE", "3RDPARTY.md"):
                shutil.copyfile(assets / "limine" / name, boot / name)
            shutil.copyfile(assets / "limine/BOOTX64.EFI", stage / "EFI/BOOT/BOOTX64.EFI")
            shutil.copyfile(assets / "limine-protocol/LICENSE", boot / "PROTOCOL-LICENSE")
            shutil.copyfile(assets / "LICENSE", boot / "ZSHARP-LICENSE")
            (boot / "limine.conf").write_bytes(f"timeout: 0\n\n/Z# {settings['pid']}\n    protocol: limine\n    path: boot():/boot/kernel.elf\n".encode())
            candidate = directory / "candidate.iso"
            runner.run("hybrid ISO creation", xorriso + ["-as", "mkisofs", "-R", "-r", "-J", "-b", "boot/limine/limine-bios-cd.bin",
                       "-no-emul-boot", "-boot-load-size", "4", "-boot-info-table", "-hfsplus", "-apm-block-size", "2048",
                       "--efi-boot", "boot/limine/limine-uefi-cd.bin", "-efi-boot-part", "--efi-boot-image", "--protective-msdos-label",
                       path(stage), "-o", path(candidate)])
            if not candidate.is_file() or candidate.stat().st_size == 0:
                raise BuildError("xorriso reported success but did not create a nonempty ISO")
            runner.run("Limine BIOS installation", tools.prefix + [path(host_tool), "bios-install", path(candidate)])
            if candidate.is_symlink() or not candidate.is_file() or candidate.stat().st_size == 0:
                raise BuildError("Limine installer did not leave a nonempty regular ISO")
            metadata.update({"status": "ready", "iso_sha256": sha256(candidate), "iso_bytes": candidate.stat().st_size,
                             "completed_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())})
            # Complete every potentially failing build/metadata operation before the
            # atomic replacement. A failed compilation or installer preserves OUTPUT.
            write_metadata(directory, metadata)
            os.replace(candidate, output)
        except (BuildError, OSError, ValueError) as error:
            metadata.update({"status": "failed", "error": str(error)})
            try:
                write_metadata(directory, metadata)
            except OSError:
                pass
            raise
        print(f"Kernel ISO created: {output}\nKernel ELF: {elf}\nBuild metadata: {directory / 'metadata.json'}")


def package_efi(options):
    """Build a standalone x64 EFI application with the target's native ABI."""
    project = options.project.resolve(strict=True)
    if project.is_file() and project.name == "project.zsettings":
        project = project.parent
    if not project.is_dir() or options.output.name in ("", ".", ".."):
        raise BuildError("EFI packaging needs a project directory and an output filename")
    assets = options.assets.resolve(strict=True)
    _, hashes = verify_assets(assets)
    if not {"build_efi.py", "zsharp_kernel_efi.h"} <= hashes.keys():
        raise BuildError("restore the matching Gen 2 EFI SDK assets")
    import build_efi
    requested = options.output.parent.resolve(strict=True) / options.output.name
    output = requested if requested.suffix.lower() == ".efi" else requested.with_name(requested.name + ".efi")
    if (output.is_symlink() or (output.exists() and (descriptor_link(output) or not output.is_file()))
            or within(output, assets)):
        raise BuildError("EFI output must be a regular file outside the SDK")
    directory = output.with_name(output.name + ".build")
    if within(project, directory) or within(assets, directory):
        raise BuildError("EFI build directory must not contain the project or SDK")
    zsharp = tool_command(str(options.zsharp), "Z# compiler", "--zsharp")
    zig = tool_command(options.zig or os.environ.get("ZSHARP_KERNEL_ZIG") or "zig", "Zig", "--zig")
    if len(zig) != 1:
        raise BuildError("--zig requires a path to the Zig executable")
    with exclusive_build(output):
        prepare_build(directory, output)
        metadata = {"schema": 1, "status": "building", "profile": "zsharp-efi-x86_64",
                    "project": str(project), "entry": "efi_main", "output": str(output),
                    "assets": str(assets), "asset_sha256": hashes, "commands": [], "tools": {}}
        runner = Runner(directory, metadata)
        try:
            for name, cmd, flag in (("zsharp", zsharp, "--version"), ("zig", zig, "version")):
                metadata["tools"][name] = {"argv": cmd, "version": runner.run(name + " version", cmd + [flag])}
            if any(p.suffix.lower() == ".zkern" for p in selected_project_files(project, directory)):
                raise BuildError("EFI applications select export[efi_main] and cannot have a Kernel.zkern")
            settings, sources, packages = kernel_graph(project, directory, zsharp, runner)
            metadata.update({"settings": settings, "sources": sources, "packages": packages})
            generated = directory / "efi.c"
            runner.run("ZSharp EFI compilation", zsharp + ["kernel-emit", str(generated), "@efi"] +
                       kernel_emit_arguments(sources, packages))
            candidate = directory / "candidate.efi"
            image = build_efi.build(generated, assets, candidate, zig[0], runner)
            if candidate.is_symlink() or not candidate.is_file():
                raise BuildError("EFI linker did not produce a regular file")
            metadata.update({"status": "ready", "image": image, "generated_c_sha256": sha256(generated),
                             "efi_sha256": sha256(candidate), "efi_bytes": candidate.stat().st_size})
            write_metadata(directory, metadata)
            os.replace(candidate, output)
        except (BuildError, OSError, ValueError) as error:
            metadata.update({"status": "failed", "error": str(error)})
            write_metadata(directory, metadata)
            raise
    print(f"EFI application created: {output}\nBuild metadata: {directory / 'metadata.json'}")


def package_library(options):
    """Validate a freestanding source library, then use the regular package ZIP writer."""
    project = options.project.resolve(strict=True)
    if project.is_file() and project.name == "project.zsettings":
        project = project.parent
    if not project.is_dir():
        raise BuildError("kernel library must be a project directory")
    project_settings(project)
    name = str(options.output)
    if name in ("", ".", "..") or Path(name).name != name or any(c in name for c in "\\/:\0"):
        raise BuildError("kernel library filename must be a name without directories")
    if not name.endswith(".zpackage"):
        name += ".zpackage"
    packages_directory = project / "Packages"
    if packages_directory.exists() and (descriptor_link(packages_directory) or not packages_directory.is_dir()):
        raise BuildError("Packages must be a real directory inside the project")
    packages_directory.mkdir(exist_ok=True)
    output = packages_directory / name
    if output.is_symlink() or (output.exists() and not output.is_file()):
        raise BuildError("kernel library output must be a regular file")
    directory = output.with_name(output.name + ".build")
    zsharp = tool_command(str(options.zsharp), "Z# compiler", "--zsharp")
    with exclusive_build(output):
        prepare_build(directory, output)
        metadata = {"schema": 1, "status": "building", "profile": "zsharp-kernel-source-library",
                    "project": str(project), "output": str(output), "commands": []}
        runner = Runner(directory, metadata)
        try:
            for path in selected_project_files(project, directory):
                if path.suffix.lower() == ".zkern":
                    raise BuildError("kernel source libraries must not contain a Kernel.zkern descriptor")
            settings, sources, packages = kernel_graph(project, directory, zsharp, runner, library=True)
            metadata.update({"settings": settings, "sources": sources, "packages": packages})
            runner.run("ZSharp kernel library validation", zsharp +
                       ["kernel-emit", str(directory / "library.c"), "-"] + kernel_emit_arguments(sources, packages))
            candidate = directory / "candidate.zpackage"
            runner.run("source library package", zsharp + ["kernel-pack", str(project), str(candidate)])
            if not candidate.is_file() or candidate.is_symlink():
                raise BuildError("source package writer did not produce a regular .zpackage")
            verify_library_sources(candidate, settings, sources)
            metadata.update({"status": "ready", "package_sha256": sha256(candidate)})
            write_metadata(directory, metadata)
            os.replace(candidate, output)
        except (BuildError, OSError, ValueError) as error:
            metadata.update({"status": "failed", "error": str(error)})
            write_metadata(directory, metadata)
            raise
    print(f"Kernel source library created: {output}")


def main(argv=None):
    if os.name == "nt":
        # Redirected CLI output otherwise uses the legacy system code page.
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--zsharp", type=Path, required=True)
    parser.add_argument("--assets", type=Path, required=True)
    parser.add_argument("project", type=Path)
    parser.add_argument("output", type=Path, help="output filename; .iso is added automatically for kernel builds")
    parser.add_argument("--cc")
    parser.add_argument("--host-cc")
    parser.add_argument("--xorriso")
    parser.add_argument("--link-object", metavar="PATH", type=Path, action="append", default=[],
                        help="link an x86_64 ELF .o or static .a, repeat in link order")
    parser.add_argument("--wsl", action="store_true", help="run the C and ISO tools in the default WSL distribution")
    parser.add_argument("--library", action="store_true", help="validate and package a kernel source library")
    parser.add_argument("--efi", action="store_true", help="build a freestanding x86_64 EFI application")
    parser.add_argument("--zig", metavar="PATH", help="Zig executable for EFI builds")
    argv = sys.argv[1:] if argv is None else argv
    # The CLI supplies the compiler, pinned assets and packaging mode before
    # the project. Never let trailing public options replace those values.
    first_public = 5 if len(argv) > 4 and argv[4] in ("--library", "--efi") else 4
    for argument in argv[first_public:]:
        if argument.partition("=")[0] in ("--zsharp", "--assets", "--library", "--efi"):
            parser.error("private kernel helper option")
    options = parser.parse_args(argv)
    if (options.library or options.efi) and options.link_object:
        parser.error("--link-object is only available for package iso")
    if not options.efi and options.zig is not None:
        parser.error("--zig is only available for package efi")
    if options.efi and (options.cc or options.host_cc or options.xorriso or options.wsl):
        parser.error("use --zig for package efi, or run the Linux SDK in WSL")
    try:
        if options.efi:
            package_efi(options)
        elif options.library:
            package_library(options)
        else:
            build(options)
    except (BuildError, OSError, ValueError) as error:
        print(f"kernel {'EFI' if options.efi else 'library' if options.library else 'ISO'} error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
