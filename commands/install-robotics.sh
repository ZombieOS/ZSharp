#!/bin/sh
# User-only installation. Leave the source and bytecode examples editable.
set -eu
cd "$(dirname "$0")"
if [ "$(uname -s)" != Linux ] || [ "$(uname -m)" != aarch64 ] || [ "$(getconf LONG_BIT)" != 64 ]; then
    echo "Use this build on 64-bit Raspberry Pi OS." >&2
    exit 1
fi
if [ "$(id -u)" = 0 ]; then
    echo "Run as your normal Pi user without sudo." >&2
    exit 1
fi
sha256sum -c SHA256SUMS
target="$HOME/.local/bin"
mkdir -p "$target"
for app in rzvm rzvm-tiny; do
    if [ -e "$target/$app" ] || [ -L "$target/$app" ]; then
        if ! cmp -s "$app" "$target/$app"; then
            echo "Existing $target/$app differs. Move it aside or run this preview from its folder." >&2
            exit 1
        fi
    fi
done
for app in rzvm rzvm-tiny; do
    if [ ! -e "$target/$app" ]; then
        install -m 755 "$app" "$target/$app"
    fi
    cmp -s "$app" "$target/$app" && [ -x "$target/$app" ] || {
        echo "Could not verify $target/$app" >&2
        exit 1
    }
done
echo 'Install complete. No GPIO was accessed.'
echo 'Test with  ~/.local/bin/rzvm simulate Blink.zsharp'
