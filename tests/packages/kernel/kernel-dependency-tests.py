"""Kernel source dependencies: local reuse, real HTTPS downloads and integrity.

Only owned temporary projects and a loopback HTTPS Store fixture are used.
Optional QEMU arguments additionally build and boot the dependency example
under BIOS and UEFI, without attaching a host disk or network device.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import importlib.util
import json
import os
from pathlib import Path
import shutil
import signal
import ssl
import sys
import struct
import subprocess
import tempfile
import threading
import unittest
from urllib.parse import parse_qs, urlsplit
import zipfile


SOURCE = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("zsharp_kernel_dependency_builder", SOURCE / "native/kernel/build_iso.py")
BUILDER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILDER)
OPTIONS = None
STORE = None
SETTINGS = '''zsharp = type.settings
Project: "Kernel test {pid}":
PID: "{pid}":
Version: [{version}]:
Authors: ["Z# Tests"]:
Description: "Owned freestanding dependency regression fixture.":
ZSharp: [1.5.0.0]:
Dependencies (
{dependencies}
):
'''
LIBRARY = '''zsharp = type.script
noticed room Math[] (
 noticed u64 Add[u64 Left, u64 Right] (feed(Left + Right):)
)
'''


def settings(pid, version="1.0.0.0", dependencies=()):
    return SETTINGS.format(pid=pid, version=version,
                           dependencies="\n".join(f" {name}:{release}" for name, release in dependencies))


def project(path, pid, version="1.0.0.0", dependencies=()):
    path.mkdir(parents=True, exist_ok=True)
    (path / "project.zsettings").write_text(settings(pid, version, dependencies), encoding="utf-8")
    (path / "Main.zsharp").write_text(LIBRARY, encoding="utf-8")
    return path


def source_package(pid="helper", version="1.0.0.0", *, entries=(), source=LIBRARY):
    """Use the public stored-source format, with independently generated CRCs."""
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_STORED) as archive:
        archive.comment = b"ZSHARP-UNBYTECODED-1"
        archive.writestr("project.zsettings", settings(pid, version))
        archive.writestr("Main.zsharp", source)
        for name, data in entries:
            archive.writestr(name, data)
    return output.getvalue()


def isolated_environment(directory):
    environment = {key: value for key, value in os.environ.items() if not key.startswith("ZSHARP_")}
    for key, folder in (("XDG_CONFIG_HOME", "config"), ("XDG_DATA_HOME", "data"),
                        ("XDG_CACHE_HOME", "cache"), ("XDG_STATE_HOME", "state")):
        environment[key] = str(directory / folder)
    environment.update(ZSHARP_KERNEL_PYTHON=sys.executable, ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
        ZSHARP_SKIP_ASSOCIATION_INSTALL="1", ZSHARP_PROJECT_REGISTRY=str(directory / "projects.json"),
        ZSHARP_PACKAGE_REGISTRY=str(directory / "packages.json"),
        ZSHARP_PLAY_STATS_REGISTRY=str(directory / "playtime.json"), PYTHONDONTWRITEBYTECODE="1")
    return environment


@contextmanager
def fixture_store(directory):
    """Exercise the actual HTTPS-only native downloader with a private test CA."""
    if os.name == "nt" or not shutil.which("openssl") or not shutil.which("curl"):
        yield None
        return
    certificate, key = directory / "certificate.pem", directory / "key.pem"
    generated = subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
        "-keyout", str(key), "-out", str(certificate), "-days", "1", "-subj", "/CN=127.0.0.1",
        "-addext", "subjectAltName=IP:127.0.0.1"], capture_output=True, timeout=20)
    if generated.returncode:
        raise AssertionError("could not create owned HTTPS fixture certificate: " + generated.stderr.decode(errors="replace"))
    packages, requests = {}, []

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            query = parse_qs(urlsplit(self.path).query)
            requests.append(query)
            body = packages.get((query.get("project", [""])[0], query.get("release", [""])[0]))
            if query.get("action") != ["download"] or body is None:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *arguments):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(certificate, key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        yield {"url": f"https://127.0.0.1:{server.server_port}/", "certificate": certificate,
               "packages": packages, "requests": requests}
    finally:
        server.shutdown()
        server.server_close()
        worker.join(timeout=5)


class DependencyTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="zsharp-kernel-dependencies-")
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.root = project(self.directory / "project Ω #", "root", dependencies=(("helper", "1.0.0.0"),))
        self.environment = isolated_environment(self.directory)
        if STORE:
            STORE["packages"].clear()
            STORE["requests"].clear()
            self.environment.update(CURL_CA_BUNDLE=str(STORE["certificate"]), NO_PROXY="127.0.0.1,localhost",
                                    HTTPS_PROXY="", HTTP_PROXY="", ALL_PROXY="")
        self.installed = self.root / "Dependencies/helper/1.0.0.0"

    def run_cli(self, *arguments, failure=None):
        result = subprocess.run([str(OPTIONS.binary), *map(str, arguments)], cwd=self.directory,
                                env=self.environment, capture_output=True, text=True,
                                encoding="utf-8", errors="replace", timeout=30)
        output = result.stdout + result.stderr
        self.assertGreaterEqual(result.returncode, 0, output)
        if failure is None:
            self.assertEqual(result.returncode, 0, output)
        else:
            self.assertNotEqual(result.returncode, 0, output)
            self.assertRegex(output, failure)
        return result

    def resolve(self, *, failure=None):
        # Use an unreachable HTTPS loopback address where curl is unavailable;
        # a local hit must never need it, and failures cannot reach production.
        url = STORE["url"] if STORE else "https://127.0.0.1:1/"
        return self.run_cli("kernel-dependencies", self.root, "--store-url", url, failure=failure)

    def archive(self, payload=None, name="helper.zpackage"):
        directory = self.root / "Dependencies"
        directory.mkdir(exist_ok=True)
        path = directory / name
        path.write_bytes(source_package() if payload is None else payload)
        return path

    def test_matching_local_repository_is_reused_without_store_or_source_changes(self):
        project(self.installed, "helper")
        before = {path.relative_to(self.installed): path.read_bytes() for path in self.installed.rglob("*") if path.is_file()}
        self.resolve()
        self.resolve()
        after = {path.relative_to(self.installed): path.read_bytes() for path in self.installed.rglob("*") if path.is_file()}
        self.assertEqual(before, after)
        if STORE:
            self.assertFalse(STORE["requests"])

    def test_local_source_archive_is_installed_and_reused(self):
        path = self.archive()
        self.resolve()
        self.assertEqual((self.installed / "Main.zsharp").read_text(), LIBRARY)
        self.assertEqual((self.installed / ".zsharp-dependency-complete").read_text().strip(),
                         hashlib.sha256(path.read_bytes()).hexdigest())
        self.resolve()
        if STORE:
            self.assertFalse(STORE["requests"])

    def test_native_settings_json_preserves_exact_version_and_dependencies(self):
        result = self.run_cli("kernel-settings", self.root / "project.zsettings", "--json")
        value = json.loads(result.stdout)
        self.assertEqual(value["pid"], "root")
        self.assertEqual(value["version"], [1, 0, 0, 0])
        self.assertEqual(value["zsharp"], [1, 5, 0, 0])
        self.assertEqual(value["dependencies"], [{"pid": "helper", "version": [1, 0, 0, 0]}])

    def test_nested_local_dependencies_are_resolved(self):
        project(self.installed, "helper", dependencies=(("common", "1.2.3.4"),))
        common = project(self.installed / "Dependencies/common/1.2.3.4", "common", "1.2.3.4")
        self.resolve()
        self.assertTrue((common / "Main.zsharp").is_file())
        if STORE:
            self.assertFalse(STORE["requests"])

    def test_cycle_is_rejected_without_fetching(self):
        project(self.installed, "helper", dependencies=(("root", "1.0.0.0"),))
        project(self.installed / "Dependencies/root/1.0.0.0", "root", dependencies=(("helper", "1.0.0.0"),))
        self.resolve(failure="cyclic|cycle")
        if STORE:
            self.assertFalse(STORE["requests"])

    def test_changed_or_missing_archive_cache_file_is_rejected(self):
        self.archive()
        self.resolve()
        original = (self.installed / "Main.zsharp").read_bytes()
        (self.installed / "Main.zsharp").write_bytes(original.replace(b"Left + Right", b"Left - Right"))
        self.resolve(failure="cache|cached|modified|corrupt|contents|mismatch|verify|verification")
        (self.installed / "Main.zsharp").write_bytes(original)
        self.resolve()
        (self.installed / "Main.zsharp").unlink()
        self.resolve(failure="cache|cached|missing|read|contents|verify|verification")

    def test_same_version_archive_replacement_is_rejected(self):
        archive = self.archive()
        self.resolve()
        before = (self.installed / "Main.zsharp").read_bytes()
        archive.write_bytes(source_package(source=LIBRARY.replace("Left + Right", "Left - Right")))
        self.resolve(failure="different contents|changed|mismatch")
        self.assertEqual((self.installed / "Main.zsharp").read_bytes(), before)

    def test_unverified_source_added_to_download_cache_is_rejected(self):
        self.archive()
        self.resolve()
        (self.installed / "Unverified.zsharp").write_text(LIBRARY)
        self.resolve(failure="unverified|unexpected|cache")

    def test_archive_crc_corruption_is_rejected_transactionally(self):
        data = bytearray(source_package())
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            item = archive.getinfo("Main.zsharp")
            offset = item.header_offset
            name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
            data[offset + 30 + name_length + extra_length] ^= 1
        self.archive(bytes(data))
        self.resolve(failure="CRC|crc|corrupt|checksum")
        self.assertFalse(self.installed.exists())

    def test_archive_traversal_cannot_write_outside_destination(self):
        self.archive(source_package(entries=(("../escaped.txt", "bad"),)))
        self.resolve(failure="unsafe|path")
        self.assertFalse((self.root / "escaped.txt").exists())
        self.assertFalse((self.directory / "escaped.txt").exists())
        self.assertFalse(self.installed.exists())

    def test_duplicate_case_variant_archive_entries_are_rejected(self):
        self.archive(source_package(entries=(("main.zsharp", "bad"),)))
        self.resolve(failure="duplicate")
        self.assertFalse(self.installed.exists())

    def test_bytecode_is_not_accepted_as_dependency_source(self):
        self.archive(source_package(entries=(("Hidden.zbc", b"ZSBC\0bad"),)))
        self.resolve(failure="forbidden|bytecode|source")
        self.assertFalse(self.installed.exists())

    def test_symlink_dependency_directory_cannot_escape_project(self):
        if not hasattr(os, "symlink"):
            self.skipTest("symlinks are unavailable")
        outside = self.directory / "outside"
        outside.mkdir()
        try:
            (self.root / "Dependencies").symlink_to(outside, target_is_directory=True)
        except OSError as error:
            self.skipTest(str(error))
        self.resolve(failure="real directory|safe|symlink|reparse")
        self.assertEqual(list(outside.iterdir()), [])

    def test_missing_dependency_downloads_exact_store_release_over_verified_https(self):
        if not STORE:
            self.skipTest("the real HTTPS downloader proof needs POSIX curl and openssl")
        STORE["packages"][("helper", "1.0.0.0")] = source_package()
        self.resolve()
        self.assertEqual(STORE["requests"], [{"action": ["download"], "project": ["helper"], "release": ["1.0.0.0"]}])
        self.assertEqual((self.installed / "Main.zsharp").read_text(), LIBRARY)
        self.resolve()
        self.assertEqual(len(STORE["requests"]), 1)

    def test_outdated_local_version_downloads_requested_release_and_preserves_old(self):
        if not STORE:
            self.skipTest("the real HTTPS downloader proof needs POSIX curl and openssl")
        old = project(self.root / "Dependencies/helper/0.9.0.0", "helper", "0.9.0.0")
        old_bytes = (old / "project.zsettings").read_bytes()
        STORE["packages"][("helper", "1.0.0.0")] = source_package()
        self.resolve()
        self.assertEqual((old / "project.zsettings").read_bytes(), old_bytes)
        self.assertTrue(self.installed.is_dir())
        self.assertEqual(STORE["requests"][0]["release"], ["1.0.0.0"])

    def test_wrong_store_pid_or_version_is_rejected_without_install(self):
        if not STORE:
            self.skipTest("the real HTTPS downloader proof needs POSIX curl and openssl")
        for pid, version in (("other", "1.0.0.0"), ("helper", "2.0.0.0")):
            with self.subTest(pid=pid, version=version):
                STORE["packages"][("helper", "1.0.0.0")] = source_package(pid, version)
                self.resolve(failure="match|PID|version|requested")
                self.assertFalse(self.installed.exists())
                self.assertFalse(list((self.root / "Dependencies").glob("*.tmp")))

    def test_store_error_leaves_no_install_or_temporary_package(self):
        if not STORE:
            self.skipTest("the real HTTPS downloader proof needs POSIX curl and openssl")
        self.resolve(failure="download|404")
        self.assertFalse(self.installed.exists())
        self.assertFalse(list((self.root / "Dependencies").glob("*.tmp")))

    def test_store_override_cannot_downgrade_transport_to_http(self):
        self.run_cli("kernel-dependencies", self.root, "--store-url", "http://127.0.0.1:1/",
                     failure="HTTPS|https|secure")

    def graph(self):
        owner = self

        class Runner:
            def run(self, label, arguments):
                if arguments[1] == "kernel-dependencies":
                    arguments += ["--store-url", STORE["url"] if STORE else "https://127.0.0.1:1/"]
                result = subprocess.run(arguments, cwd=owner.directory, env=owner.environment,
                                        capture_output=True, text=True, encoding="utf-8", timeout=30)
                if result.returncode:
                    raise BUILDER.BuildError(result.stdout + result.stderr)
                return result.stdout.strip()

        return BUILDER.kernel_graph(self.root, self.directory / "build", [str(OPTIONS.binary)], Runner())

    def diamond(self, *, second_version="1.0.0.0", changed_source=False):
        project(self.root, "root", dependencies=(("left", "1.0.0.0"), ("right", "1.0.0.0")))
        for pid, version in (("left", "1.0.0.0"), ("right", second_version)):
            owner = project(self.root / "Dependencies" / pid / "1.0.0.0", pid,
                            dependencies=(("common", version),))
            common = project(owner / "Dependencies/common" / version, "common", version)
            if pid == "right" and changed_source:
                (common / "Main.zsharp").write_text(LIBRARY.replace("Left + Right", "Left - Right"))

    def test_identical_diamond_dependency_is_compiled_once(self):
        self.diamond()
        _, sources, records = self.graph()
        self.assertEqual([item["pid"] for item in records].count("common"), 1)
        self.assertEqual(len(sources), 4)
        source = next(item for item in sources if item["package_id"] == "common")
        self.assertEqual(source["module"], "Main")
        root = next(item for item in sources if item["package_id"] == "")
        self.assertEqual(root["dependency_ids"], ["left", "right"])

    def test_conflicting_transitive_versions_are_rejected(self):
        self.diamond(second_version="2.0.0.0")
        with self.assertRaisesRegex(BUILDER.BuildError, "conflicting.*version|version.*conflict"):
            self.graph()

    def test_different_same_version_local_copies_are_rejected(self):
        self.diamond(changed_source=True)
        with self.assertRaisesRegex(BUILDER.BuildError, "different.*contents|same version"):
            self.graph()

    def test_library_cannot_supply_a_second_kernel_descriptor(self):
        project(self.installed, "helper")
        (self.installed / "Kernel.zkern").write_text('zsharp = type.kernel\nStart: "Main.zsharp":\n')
        with self.assertRaisesRegex(BUILDER.BuildError, "library.*Kernel.zkern|library.*descriptor"):
            self.graph()

    def test_local_modules_cannot_shadow_a_dependency_namespace(self):
        project(self.installed, "helper")
        (self.root / "helper").mkdir()
        (self.root / "helper/Main.zsharp").write_text(LIBRARY)
        with self.assertRaisesRegex(BUILDER.BuildError, "conflicts.*namespace"):
            self.graph()

    def test_public_kernel_source_pack_can_be_installed_as_a_dependency(self):
        library = project(self.directory / "library", "helper")
        self.run_cli("package", "pack", library, "helper-1.0.0.0", "--kernel")
        archive = library / "Packages/helper-1.0.0.0.zpackage"
        self.assertTrue(archive.is_file())
        with zipfile.ZipFile(archive) as package:
            self.assertEqual(package.comment, b"ZSHARP-UNBYTECODED-1")
            self.assertIn("Main.zsharp", package.namelist())
            self.assertFalse(any(name.endswith(".zbc") for name in package.namelist()))
        self.archive(archive.read_bytes())
        self.resolve()
        self.assertEqual((self.installed / "Main.zsharp").read_text(), LIBRARY)

    def test_kernel_source_pack_rejects_hosted_code_and_preserves_previous_output(self):
        library = project(self.directory / "library", "helper")
        packages = library / "Packages"
        packages.mkdir()
        previous = packages / "helper.zpackage"
        previous.write_bytes(b"PREVIOUS VERIFIED PACKAGE")
        (library / "Main.zsharp").write_text('''zsharp = type.script
noticed room Library[] (
 noticed brain Write[] (File.write("must-not-be-created", "bad"):)
)
''')
        self.run_cli("package", "pack", library, "helper", "--kernel", failure="File.write|unsupported|unknown|kernel")
        self.assertEqual(previous.read_bytes(), b"PREVIOUS VERIFIED PACKAGE")

    def test_source_package_filters_cannot_remove_validated_modules(self):
        library = project(self.directory / "filtered_library", "helper")
        (library / "Second.zsharp").write_text(LIBRARY)
        (library / ".zignore").write_text("Main.zsharp\n")
        packages = library / "Packages"
        packages.mkdir()
        previous = packages / "helper.zpackage"
        previous.write_bytes(b"PREVIOUS VERIFIED PACKAGE")
        self.run_cli("package", "pack", library, "helper", "--kernel", failure=r"filters.*preserve|check .zignore")
        self.assertEqual(previous.read_bytes(), b"PREVIOUS VERIFIED PACKAGE")
        self.assertFalse((library / "must-not-be-created").exists())
        self.assertFalse((self.directory / "must-not-be-created").exists())

    def test_public_source_pack_preserves_dependency_declarations_for_recursive_download(self):
        if not STORE:
            self.skipTest("the real HTTPS downloader proof needs POSIX curl and openssl")
        library = project(self.directory / "library", "helper", dependencies=(("common", "1.0.0.0"),))
        project(library / "Dependencies/common/1.0.0.0", "common")
        self.run_cli("package", "pack", library, "helper", "--kernel")
        packaged = (library / "Packages/helper.zpackage").read_bytes()
        with zipfile.ZipFile(io.BytesIO(packaged)) as archive:
            self.assertIn(b"common:1.0.0.0", archive.read("project.zsettings"))
            self.assertFalse(any(name.startswith("Dependencies/") for name in archive.namelist()))
        self.archive(packaged)
        STORE["packages"][("common", "1.0.0.0")] = source_package("common")
        self.resolve()
        self.assertEqual(STORE["requests"], [{"action": ["download"], "project": ["common"], "release": ["1.0.0.0"]}])
        self.assertTrue((self.installed / "Dependencies/common/1.0.0.0/Main.zsharp").is_file())
        self.resolve()
        self.assertEqual(len(STORE["requests"]), 1)


def run_owned(arguments, environment, timeout):
    process = subprocess.Popen(arguments, env=environment, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, start_new_session=True)
    try:
        stdout, stderr = process.communicate(timeout=timeout)
    except subprocess.TimeoutExpired as error:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        stdout, stderr = process.communicate()
        raise AssertionError("owned kernel process timed out: " + (stdout + stderr).decode(errors="replace")) from error
    return subprocess.CompletedProcess(arguments, process.returncode, stdout, stderr)


def boot_proof(options, directory):
    root = directory / "project"
    shutil.copytree(SOURCE / "examples/kernel-dependency-test", root)
    entry = root / "Main.zsharp"
    entry.write_text(entry.read_text().replace("Kernel.cpu.halt():", "Kernel.test.exit(16):"))
    iso = directory / "kernel-dependency-test.iso"
    environment = isolated_environment(directory)
    command = [str(options.binary), "package", "iso", str(root), str(iso),
               "--cc", options.cc, "--xorriso", str(options.xorriso)]
    built = run_owned(command, environment, 300)
    (directory / "build.log").write_bytes(built.stdout + built.stderr)
    assert built.returncode == 0, (built.stdout + built.stderr).decode(errors="replace")
    metadata = json.loads(Path(str(iso) + ".build/metadata.json").read_text())
    results = {"iso": str(iso), "sha256": hashlib.sha256(iso.read_bytes()).hexdigest(),
               "build_metadata": metadata, "boots": {}}
    for firmware in ("bios", "uefi"):
        arguments = [str(options.qemu), "-accel", "tcg", "-m", "128M", "-smp", "1",
            "-display", "none", "-vga", "std", "-nic", "none", "-monitor", "none", "-serial", "stdio",
            "-no-reboot", "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04", "-cdrom", str(iso)]
        if firmware == "uefi":
            variables = directory / "ovmf-vars.fd"
            shutil.copyfile(options.ovmf_vars, variables)
            arguments.extend(["-drive", "if=pflash,format=raw,readonly=on,file=" + str(options.ovmf_code).replace(",", ",,"),
                              "-drive", "if=pflash,format=raw,file=" + str(variables).replace(",", ",,")])
        result = run_owned(arguments, environment, 45)
        (directory / f"{firmware}.log").write_bytes(result.stdout + result.stderr)
        output = result.stdout.decode(errors="replace")
        assert result.returncode == 33, (firmware, result.returncode, output, result.stderr.decode(errors="replace"))
        assert "ZSHARP_KERNEL_DEPENDENCIES_OK" in output, (firmware, output)
        assert "UNEXPECTED_LIBRARY_START" not in output, (firmware, output)
        assert "KERNEL TRAP" not in output, (firmware, output)
        results["boots"][firmware] = {"exit_code": result.returncode, "success_marker": True,
                                       "serial_log": str(directory / f"{firmware}.log")}
        print(f"PASS: root project → mathlib → common → {firmware.upper()} boot")
    (directory / "boot-results.json").write_text(json.dumps(results, indent=2) + "\n")


def main():
    global OPTIONS, STORE
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--qemu", type=Path)
    parser.add_argument("--xorriso", type=Path)
    parser.add_argument("--cc", default=shutil.which("cc") or "cc")
    parser.add_argument("--ovmf-code", type=Path)
    parser.add_argument("--ovmf-vars", type=Path)
    parser.add_argument("--output-directory", type=Path)
    OPTIONS = parser.parse_args()
    OPTIONS.binary = OPTIONS.binary.resolve(strict=True)
    if OPTIONS.qemu:
        if os.name != "posix" or not all((OPTIONS.xorriso, OPTIONS.ovmf_code, OPTIONS.ovmf_vars)):
            parser.error("QEMU proof needs POSIX plus --xorriso, --ovmf-code and --ovmf-vars")
        for name in ("qemu", "xorriso", "ovmf_code", "ovmf_vars"):
            setattr(OPTIONS, name, getattr(OPTIONS, name).resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix="zsharp-kernel-store-") as temporary:
        with fixture_store(Path(temporary)) as STORE:
            result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(DependencyTests))
            if not result.wasSuccessful():
                return 1
    if OPTIONS.qemu:
        if OPTIONS.output_directory:
            directory = OPTIONS.output_directory.resolve()
            directory.mkdir(parents=True, exist_ok=False)
            boot_proof(OPTIONS, directory)
            print(f"Dependency boot proof: {directory / 'boot-results.json'}")
        else:
            directory = Path(tempfile.mkdtemp(prefix="zsharp-kernel-dependency-boot-"))
            try:
                boot_proof(OPTIONS, directory)
            except BaseException:
                print(f"Preserved dependency boot artifacts: {directory}")
                raise
            else:
                shutil.rmtree(directory)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
