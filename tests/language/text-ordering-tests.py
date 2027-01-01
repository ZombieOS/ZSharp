"""Exercise ordinal text and decimal ordering through source and saved bytecode."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


SETTINGS = """zsharp = type.settings
Project: "Text ordering":
PID: "text_ordering_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Native operator regression":
ZSharp: [2.0.0.0]:
Dependencies ():
"""


def program(body):
    return f"""zsharp = type.script
noticed room Main[] (
    noticed brain Start[] (
        {body}
    )
)
"""


def check(binary, root):
    env = {k: v for k, v in os.environ.items() if not k.startswith("ZSHARP_")}
    env.update(ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", HOME=str(root), LOCALAPPDATA=str(root),
               XDG_CONFIG_HOME=str(root), XDG_DATA_HOME=str(root), XDG_STATE_HOME=str(root))
    (root / "project.zsettings").write_text(SETTINGS, encoding="utf-8")

    def run(*args, error=None):
        result = subprocess.run([binary, *args], cwd=root, env=env, capture_output=True,
                                encoding="utf-8", errors="replace", timeout=30)
        output = result.stdout + result.stderr
        if error:
            assert result.returncode > 0 and error in output, (args, error, result.returncode, output)
        else:
            assert result.returncode == 0, (args, result.returncode, output)
        return result.stdout.splitlines()

    def exercise(name, body, expected=None, error=None):
        source, bytecode = name + ".zsharp", name + ".zbc"
        (root / source).write_text(program(body), encoding="utf-8")
        run("compile", source, "-o", bytecode)
        for mode, path in (("run", source), ("run-bytecode", bytecode)):
            output = run(mode, path, error=error)
            if expected is not None:
                assert output == expected, (mode, body, expected, output)

    # Prefixes, equality, case, lexical digits and code points on both sides
    # of ASCII. Canonically equivalent spellings retain their original bytes.
    cases = [
        ('""', '""', 0),
        ('""', '"a"', -1),
        ('"ab"', '"a"', 1),
        ('"item10"', '"item2"', -1),
        ('"Z"', '"a"', -1),
        ('"é"', '"z"', 1),
        ('"é"', '"e\u0301"', 1),
        ('"\U00010000"', '"\ue000"', 1),
        ('Prefix + "b"', '"ab"', 0),
        ('Prefix + "c"', 'Prefix + "b"', 1),
        ('10', '2', 1),
        ('-3.25', '-3.2', -1),
        ('1.00', '1', 0),
        ('9007199254740993', '9007199254740992', 1),
    ]
    statements = ['text Prefix = "a":']
    expected = []
    for left, right, order in cases:
        for op, value in (("<", order < 0), ("<=", order <= 0), (">", order > 0),
                          (">=", order >= 0), ("==", order == 0), ("!=", order != 0)):
            statements.append(f"Print({left} {op} {right}):")
            expected.append("alive" if value else "dead")
    statements.append('if[Prefix < "b" and "late" >= "early"] (Print("ordered"):) else (Print("wrong"):)')
    exercise("Order", "\n        ".join(statements), expected + ["ordered"])

    invalid = ('"10" < 2', '10 >= "2"', 'null < 1', '"x" <= null', 'alive > dead')
    for index, expression in enumerate(invalid):
        exercise(f"Invalid{index}", f"Print({expression}):", error="number comparison requires two numbers")
    exercise("MixedEquality", 'Print("1" == 1):', error="comparison requires values of the same type")
    print(f"PASS: {len(expected)} comparisons, branching and {len(invalid) + 1} errors in source and bytecode.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="zsharp text order ") as folder:
        check(args.binary.resolve(strict=True), Path(folder))
