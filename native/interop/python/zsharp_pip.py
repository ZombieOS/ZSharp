"""Project-local Python dependencies for the desktop Z# CLI."""

import argparse
import filecmp
import importlib.metadata as metadata
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys


def canonical(name):
    return re.sub(r"[-_.]+", "-", name).lower()


def distributions(site):
    found = {}
    for dist in metadata.distributions(path=[str(site)]):
        name, version = dist.metadata["Name"], dist.version
        # Keep the lock file a list of pins, even for direct URL and local installs.
        if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9._-]*", name or "") or not re.fullmatch(
                r"[a-zA-Z0-9][a-zA-Z0-9.!+_-]*", version or ""):
            raise ValueError("invalid installed Python package name or version")
        key = canonical(name)
        if key in found:
            raise ValueError(f"multiple versions of {name} in {site}")
        found[key] = dist
    return dict(sorted(found.items()))


def pins(installed):
    return "".join(f"{dist.metadata['Name']}=={dist.version}\n" for dist in installed.values())


def project_directory():
    current = Path.cwd()
    for root in (current, *current.parents):
        if (root / "project.zsettings").is_file():
            return root
    raise ValueError("run this command inside a Z# project containing project.zsettings")


def check_entry(path):
    info = path.lstat()
    # Reject reparse points which redirect the path, including junctions.
    # Cloud-synced ordinary files can also have the reparse attribute.
    if (not (stat.S_ISREG(info.st_mode) or stat.S_ISDIR(info.st_mode))
            or getattr(info, "st_reparse_tag", 0) & 0x20000000):
        raise ValueError(f"refusing to manage a link or special file: {path}")


def files(root):
    # Inspect each directory before descending, including Windows junctions.
    for child in root.iterdir():
        check_entry(child)
        if child.is_dir():
            if child.name != "__pycache__":
                yield from files(child)
        else:
            yield child


def run_pip(*args):
    # Never let a user's pip configuration change the install destination.
    env = dict(os.environ, PIP_CONFIG_FILE=os.devnull)
    command = [sys.executable, "-I", "-B", "-m", "pip", "--isolated",
               "--disable-pip-version-check", "--no-input", *args]
    result = subprocess.run(command, env=env)
    if result.returncode:
        raise SystemExit(result.returncode)


def check_dependencies(installed):
    # A separate --target install cannot see the other packages we retained.
    # Use the same PEP 508 requirement parsing as pip before swapping folders.
    try:
        from packaging.requirements import Requirement
    except ImportError:
        from pip._vendor.packaging.requirements import Requirement
    for dist in installed.values():
        for spec in dist.requires or ():
            requirement = Requirement(spec)
            if requirement.marker and not requirement.marker.evaluate({"extra": ""}):
                continue
            dependency = installed.get(canonical(requirement.name))
            if not dependency or not requirement.specifier.contains(dependency.version, prereleases=True):
                actual = "missing" if not dependency else dependency.version
                raise ValueError(f"{dist.metadata['Name']} requires {requirement}, found {actual}. "
                                 "Project packages were left unchanged.")


def install(args, target, installed):
    options = []
    if args.no_index:
        options.append("--no-index")
    if args.no_deps:
        options.append("--no-deps")
    if args.upgrade:
        options.append("--upgrade")
    for directory in args.find_links:
        options.extend(["--find-links", directory])
    for filename in args.requirement:
        options.extend(["--requirement", filename])
    if not args.packages and not args.requirement:
        raise ValueError("provide a package name, wheel, or -r requirements.txt")
    packages = []
    for package in args.packages:
        present = installed.get(canonical(package))
        if present and not args.upgrade and not package.endswith(".whl"):
            print(f"Already installed: {package}=={present.version} (use -U to upgrade)")
        else:
            packages.append(package)
    if not packages and not args.requirement:
        return False
    run_pip("install", "--target", str(target), "--no-compile", "--no-warn-script-location",
            *options, "--", *packages)
    # Generated entry points and direct URL metadata contain local paths.
    # ZVM imports libraries and does not expose a Python scripts directory.
    for directory in ("Scripts", "bin"):
        scripts = target / directory
        if scripts.is_dir() and not (scripts / "__init__.py").exists():
            shutil.rmtree(scripts)
    for origin in target.glob("*.dist-info/direct_url.json"):
        origin.unlink()
    return True


def retain(site, target, installed, removing):
    # RECORD paths can include ../ and absolute entries. Use them only for
    # membership tests against files discovered under the managed directory.
    removed, retained = set(), set()
    for key, dist in installed.items():
        entries = dist.files
        if entries is None:
            raise ValueError(f"{key} has no file manifest, cannot update safely")
        owner = removed if key in removing else retained
        owner.update(Path(entry) for entry in entries)
    for source in files(site):
        relative = source.relative_to(site)
        if relative in removed and relative not in retained:
            continue
        destination = target / relative
        if destination.exists():
            if not filecmp.cmp(destination, source, shallow=False):
                raise ValueError(f"two Python packages provide different versions of {relative}")
            continue
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)


def change(args, directory):
    stage = directory.parent / ".zpip.install-lock"
    try:
        stage.mkdir()
    except FileExistsError:
        raise ValueError(f"another install is running or was interrupted, check {stage}") from None
    previous, new = stage / "previous", stage / "new"
    committed = False
    try:
        site = directory / "site-packages"
        lock = directory / "requirements.txt"
        if directory.exists():
            check_entry(directory)
            for entry in directory.iterdir():
                check_entry(entry)
                if entry.name not in ("requirements.txt", "site-packages"):
                    raise ValueError(f"unexpected file in the managed .zpip folder: {entry}")
            if not lock.is_file() and any(directory.iterdir()):
                raise ValueError("existing .zpip folder is missing its managed requirements.txt")
            if site.exists() and not site.is_dir():
                raise ValueError(f"expected a directory at {site}")
        installed = distributions(site)
        if lock.is_file() and lock.read_text(encoding="utf-8").strip() != pins(installed).strip():
            if args.command != "install" or not any(lock.samefile(f) for f in args.requirement):
                raise ValueError("saved packages differ from this checkout. Restore them with "
                                 "'zsharp pip install -r .zpip/requirements.txt' from the project root")
        target = new / "site-packages"
        target.mkdir(parents=True)
        if args.command == "install":
            if not install(args, target, installed):
                return
            removing = set(distributions(target))
        else:
            removing = {canonical(name) for name in args.packages}
            missing = removing - installed.keys()
            if missing:
                raise ValueError("not installed in this project: " + ", ".join(sorted(missing)))
            if not args.yes:
                print("Remove from this project:", ", ".join(sorted(removing)))
                if not sys.stdin.isatty() or input("Proceed [y/N]? ").lower() not in ("y", "yes"):
                    raise ValueError("cancelled, use -y to confirm removal")
        if site.is_dir():
            retain(site, target, installed, removing)
        resolved = distributions(target)
        if args.command == "install" and not args.no_deps:
            check_dependencies(resolved)
        (new / "requirements.txt").write_text(pins(resolved), encoding="utf-8")
        if directory.exists():
            directory.rename(previous)
        try:
            new.rename(directory)
            committed = True
        except BaseException:
            if previous.exists():
                previous.rename(directory)
            raise
        print(f"Recorded {len(resolved)} package(s) in .zpip/requirements.txt")
    finally:
        # If rollback itself failed, keep the original tree available for recovery.
        if not previous.exists() or committed:
            shutil.rmtree(stage)


def main():
    parser = argparse.ArgumentParser(prog="zsharp pip", allow_abbrev=False,
        description="Manage Python packages in the nearest Z# project's .zpip folder.")
    parser.add_argument("-V", "--version", action="store_true", help="show the selected pip and Python")
    commands = parser.add_subparsers(dest="command")
    add = commands.add_parser("install", allow_abbrev=False, help="install packages and record exact versions")
    add.add_argument("packages", nargs="*", metavar="PACKAGE")
    add.add_argument("-r", "--requirement", action="append", default=[], metavar="FILE")
    add.add_argument("-f", "--find-links", action="append", default=[], metavar="LOCATION")
    add.add_argument("-U", "--upgrade", action="store_true")
    add.add_argument("--no-index", action="store_true")
    add.add_argument("--no-deps", action="store_true")
    remove = commands.add_parser("uninstall", help="remove named project packages")
    remove.add_argument("packages", nargs="+", metavar="PACKAGE")
    remove.add_argument("-y", "--yes", action="store_true")
    commands.add_parser("list", help="list installed project packages")
    commands.add_parser("freeze", help="print exact project versions")
    show = commands.add_parser("show", help="show installed package details")
    show.add_argument("packages", nargs="+", metavar="PACKAGE")
    args = parser.parse_args()
    if args.version:
        return run_pip("--version")
    if not args.command:
        return parser.print_help()
    directory = project_directory() / ".zpip"
    if args.command in ("install", "uninstall"):
        return change(args, directory)
    site = directory / "site-packages"
    installed = distributions(site)
    if args.command == "freeze":
        print(pins(installed), end="")
    elif args.command == "list":
        print("Package\tVersion")
        for dist in installed.values():
            print(dist.metadata["Name"], dist.version, sep="\t")
    else:
        for name in args.packages:
            dist = installed.get(canonical(name))
            if dist is None:
                raise ValueError(f"{name} is not installed in this project")
            print(f"Name: {dist.metadata['Name']}\nVersion: {dist.version}\nLocation: {site}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, EOFError) as exc:
        sys.exit(f"zsharp pip: {exc}")
