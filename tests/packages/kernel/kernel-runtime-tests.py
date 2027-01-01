"""Compile and exercise production kernel graphics/input/timing with stubbed I/O."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default=shutil.which('cc') or shutil.which('gcc'))
    parser.add_argument('--sanitize', action='store_true')
    options = parser.parse_args()
    if not options.cc or platform.machine().lower() not in ('x86_64', 'amd64'):
        print('Kernel runtime host tests require an x86_64 host C compiler.')
        return 77
    root = Path(__file__).resolve().parents[3]
    with tempfile.TemporaryDirectory(prefix='zsharp-kernel-runtime-') as temporary:
        directory = Path(temporary)
        output = directory / ('runtime-tests.exe' if os.name == 'nt' else 'runtime-tests')
        arguments = shlex.split(options.cc) + ['-std=gnu11', '-ffreestanding', '-fno-builtin', '-Wall', '-Wextra', '-O2',
            '-I', str(root / 'native/kernel'), '-I', str(root / 'native/kernel/limine-protocol'),
            str(root / 'tests/packages/kernel/kernel-runtime-tests.c'), '-o', str(output)]
        if options.sanitize:
            arguments += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        compiled = subprocess.run(arguments, capture_output=True, text=True, timeout=60)
        assert compiled.returncode == 0, compiled.stdout + compiled.stderr
        environment = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
                       'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
        result = subprocess.run([str(output)], cwd=directory, capture_output=True, text=True,
                                env=environment, timeout=15)
        assert result.returncode == 0, result.stdout + result.stderr
        print(result.stdout.strip())
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
