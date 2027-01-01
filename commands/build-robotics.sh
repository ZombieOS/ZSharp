#!/bin/sh
# Build from a clean RYPE emit-c output and the matching library runtime.
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: sh commands/build-robotics.sh RYPE_EMIT_DIR OUTPUT_DIR aarch64|x86_64" >&2
    exit 2
fi
gen=$(cd "$1" && pwd)
mkdir -p "$2"
out=$(cd "$2" && pwd)
case "$3" in
    aarch64|x86_64) target="$3-linux-musl" ;;
    *) echo "Expected aarch64 or x86_64" >&2; exit 2 ;;
esac
cd "$(dirname "$0")/../native/robotics"
zig=${ZIG:-zig}
check_file() {
    actual=$(tr -d '\r' < "$1" | sha256sum | cut -d' ' -f1)
    expected=$(tr -d '\r\n ' < "$2")
    if [ "$actual" != "$expected" ]; then
        echo "Stale RYPE input: $1" >&2
        exit 1
    fi
}
check_file ../rype/generated/BootStrap.c ../rype/generated/BootStrap.c.sha256
check_file src/led.ryp "$gen/led.ryp.sha256"
set -- -target "$target" -std=c23 -D_POSIX_C_SOURCE=200809L -Oz -s -static \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -DZSHARP_GEN2_PREVIEW=1 -DRYPE_STATIC=1 -I"$gen" -I../src -I../include \
    -I../rype/generated -I. loader.c "$gen/RzLed.c" \
    ../src/language/bytecode.c ../src/language/hash.c
"$zig" cc "$@" main.c gpio_linux.c ../src/language/parser.c ../src/language/lexer.c ../src/language/decimal.c ../src/language/time_api.c \
    -lm -o "$out/rzvm"
"$zig" cc "$@" main.c gpio_linux.c -DRZVM_BYTECODE_ONLY=1 -lm -o "$out/rzvm-tiny"
"$zig" cc "$@" -DRZVM_BYTECODE_ONLY=1 -DRZVM_INTEGRATION=1 tests/gpio_mock.c \
    -lm -o "$out/cli-mock"
"$zig" cc -target "$target" -std=c23 -O2 -static -Wall -Wextra -Werror \
    tests/gpio_mock.c -o "$out/gpio-mock"
