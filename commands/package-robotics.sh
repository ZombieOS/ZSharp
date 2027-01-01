#!/bin/sh
# Package only local binaries, examples, documentation and licenses.
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: sh commands/package-robotics.sh ARM64_BUILD BYTECODE_DIR OUTPUT_DIR" >&2
    exit 2
fi
build=$(cd "$1" && pwd)
bc=$(cd "$2" && pwd)
mkdir -p "$3"
out=$(cd "$3" && pwd)
cd "$(dirname "$0")/../native/robotics"
root="$out/rZVM-LED-Pi64"
mkdir "$root"
for app in rzvm rzvm-tiny; do
    file "$build/$app" | grep -q 'ARM aarch64' || { echo "Expected aarch64 $app" >&2; exit 1; }
    install -m 755 "$build/$app" "$root/$app"
done
for name in Toggle Blink; do
    cp "$bc/$name.zbc" "$root/"
    cp "../../examples/rzvm-led/$name.zsharp" "$root/"
done
cp ../../examples/rzvm-led/project.zsettings README.md ../../LICENSE "$root/"
cp ../rype/generated/LICENSE "$root/RYPE-LICENSE.txt"
tr -d '\r' < ../../commands/install-robotics.sh > "$root/install.sh"
chmod 755 "$root/install.sh"
(cd "$root" && sha256sum rzvm rzvm-tiny *.zsharp *.zbc project.zsettings > SHA256SUMS)
tar --owner=0 --group=0 -czf "$root.tar.gz" -C "$out" rZVM-LED-Pi64
echo "$root.tar.gz"
