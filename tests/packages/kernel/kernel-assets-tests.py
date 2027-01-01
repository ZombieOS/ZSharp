"""Link the production kernel runtime with a simulated Limine executable file."""

import argparse
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import tempfile


HOST = r'''
#include "zsharp_kernel_runtime.h"
#include <limine.h>
#undef NDEBUG
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

uint8_t zk_io_read8(uint16_t port) { (void)port; abort(); }
void zk_io_write8(uint16_t port, uint8_t value) { (void)port; (void)value; abort(); }
void zk_cpu_pause(void) { abort(); }

static jmp_buf recovery;
static bool expecting_trap;
_Noreturn void zk_trap(const char *reason) {
    if (!expecting_trap || !reason || !*reason) abort();
    longjmp(recovery, 1);
}

static void expect_invalid_read(uintptr_t offset) {
    expecting_trap = true;
    if (!setjmp(recovery)) {
        zk_asset_file_read8(offset);
        abort();
    }
    expecting_trap = false;
}

static void unavailable(void) {
    assert(zk_asset_file_size() == 0);
    assert(zk_asset_file_slice(0, 0) == 0);
    assert(zk_asset_file_slice(0, 1) == 0);
    expect_invalid_read(0);
}

int main(void) {
    const uint64_t expected_id[] = LIMINE_EXECUTABLE_FILE_REQUEST_ID;
    for (size_t i = 0; i < 4; ++i) assert(zk_asset_file_request.id[i] == expected_id[i]);
    assert(zk_asset_file_request.revision == 0);
    unavailable();
    struct limine_executable_file_response response = {0};
    zk_asset_file_request.response = &response;
    unavailable();
    struct limine_file file = {.size = 16};
    response.executable_file = &file;
    unavailable();
    file.address = (void *)(UINTPTR_MAX - 7);
    unavailable();

    /* The trailer is deliberately outside the mock executable header. */
    static const uint8_t image[] = {0x7f, 'E', 'L', 'F', 0, 0x80, 0xff, 0x42};
    file.address = (void *)image;
    file.size = 0;
    unavailable();
    file.size = sizeof image;
    const uintptr_t n = sizeof image;
    assert(zk_asset_file_size() == n);
    assert(zk_asset_file_slice(0, n) == (uintptr_t)image);
    assert(zk_asset_file_slice(4, 4) == (uintptr_t)(image + 4));
    assert(zk_asset_file_slice(n, 0) == (uintptr_t)(image + n));
    for (uintptr_t i = 0; i < n; ++i) assert(zk_asset_file_read8(i) == image[i]);
    assert(!zk_asset_file_slice(n, 1));
    assert(!zk_asset_file_slice(n + 1, 0));
    assert(!zk_asset_file_slice(1, UINTPTR_MAX));
    assert(!zk_asset_file_slice(UINTPTR_MAX, 2));
    expect_invalid_read(n);
    expect_invalid_read(UINTPTR_MAX);
    zk_asset_file_request.response = NULL;
    unavailable();
    puts("PASS: retained kernel file, borrowed binary slices, missing mappings, overflow and read traps");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=shutil.which("cc") or shutil.which("gcc") or shutil.which("clang"))
    parser.add_argument("--sanitize", action="store_true")
    options = parser.parse_args()
    if not options.cc or platform.machine().lower() not in ("amd64", "x86_64"):
        print("Kernel asset tests require a native x86_64 C compiler.")
        return 77
    sdk = Path(__file__).resolve().parents[3] / "native/kernel"
    cc = [options.cc] if Path(options.cc).is_file() else shlex.split(options.cc)
    flags = ["-std=gnu11", "-O2", "-ffreestanding", "-fno-builtin", "-DZSHARP_KERNEL_TEST",
             "-Wall", "-Wextra", "-Werror=implicit-function-declaration", "-I", sdk, "-I", sdk / "limine-protocol"]
    if options.sanitize:
        flags.extend(["-fsanitize=address,undefined", "-fno-omit-frame-pointer"])
    with tempfile.TemporaryDirectory(prefix="zsharp-kernel-assets-") as tmp:
        directory = Path(tmp)
        output = directory / ("assets.exe" if os.name == "nt" else "assets")
        (directory / "host.c").write_text(HOST, encoding="utf-8")
        subprocess.run(cc + flags + ["host.c", sdk / "kernel_runtime.c", "-o", output],
                       cwd=directory, check=True, timeout=60)
        subprocess.run([output], cwd=directory, check=True, timeout=15,
                       env={**os.environ, "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
