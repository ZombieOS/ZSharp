"""Compare binary ZIP output with an independent stored ZIP writer."""
import hashlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


def reference(inputs):
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_STORED, allowZip64=False) as bundle:
        for path in inputs:
            info = zipfile.ZipInfo(path.name, (1980, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            bundle.writestr(info, path.read_bytes())
    return output.getvalue()


def test(binary, root):
    example = Path(__file__).resolve().parents[2] / "examples/cli-archive/Main.zsharp"
    env = dict(os.environ, ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", LOCALAPPDATA=str(root), HOME=str(root))
    output = root / "archive.zip"
    output.write_bytes(b"prior")
    folder = root / "input"
    folder.mkdir()
    inputs = [folder / "z game.zgame", root / "a.zapp", root / "Ω.bin"]
    for path, data in zip(inputs, (bytes(range(256)) * 769, b"", b"one\\two\0\xff")):
        path.write_bytes(data)
    for items in ([], inputs, inputs, inputs[::-1]):
        run = subprocess.run([binary, "run", example, "--", *items], cwd=root, env=env,
                             capture_output=True, timeout=30, check=True)
        expected = reference(items)
        assert output.read_bytes() == expected
        assert run.stdout.strip() == hashlib.sha256(expected).hexdigest().encode()
        with zipfile.ZipFile(output) as archive:
            assert archive.testzip() is None
            assert archive.namelist() == [path.name for path in items]
    other = folder / "a.zapp"
    other.write_bytes(b"duplicate")
    for items in ([output], [inputs[1], other], [inputs[0], folder], [inputs[0], root / "missing"]):
        run = subprocess.run([binary, "run", example, "--", *items], cwd=root, env=env,
                             capture_output=True, timeout=30)
        assert run.returncode and b"FS.storeZip" in run.stderr, run
        assert output.read_bytes() == expected
        assert not list(root.glob(".zsharp-*"))
    print("PASS deterministic ZIP members, offsets, bytes and digests, including failure recovery")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zsharp stored ZIP ") as tmp:
        test(Path(sys.argv[1]).resolve(), Path(tmp))
