"""Check the LED player without touching GPIO, including on an actual Pi."""
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
examples = Path(sys.argv[2]).resolve()
bytecode = Path(sys.argv[3]).resolve()
runner = sys.argv[4:]


def check(app, *args, error=None):
    p = subprocess.run([*runner, build / app, *args], capture_output=True, text=True, timeout=10)
    if error is None:
        assert p.returncode == 0, (args, p.stdout, p.stderr)
    else:
        assert p.returncode != 0 and error in p.stderr and not p.stdout, (args, p.stdout, p.stderr)
    return p.stdout


assert "mock checks passed" in check("gpio-mock")
assert "CLI checks passed" in check("cli-mock", bytecode/"Blink.zbc", bytecode/"Toggle.zbc")
for app in ["rzvm", "rzvm-tiny"]:
    assert "LED preview" in check(app, "--version")
    for sample, count, interval in (("Blink", 10, 500), ("Toggle", 2, 1000)):
        src = examples / (sample+".zsharp")
        code = bytecode / (sample+".zbc")
        trace = check(app, "simulate", code)
        assert trace.startswith("Simulation only.")
        assert trace.count("GPIO17 ON") == trace.count("GPIO17 OFF") == count//2
        for i in range(count):
            assert f"{i*interval:5} ms  GPIO17 {'OFF' if i%2 else 'ON'}\n" in trace
        if app == "rzvm":
            assert trace == check(app, "simulate", src)
        else:
            check(app, "simulate", src, error="bytecode-only")
        check(app, "run", code, error="Usage:")
        check(app, "run", code, "--gpio18", error="Usage:")

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)/"Check.zsharp"
    script = (examples/"Blink.zsharp").read_text()
    def invalid(before, after, diagnostic):
        assert before in script
        path.write_text(script.replace(before, after))
        check("rzvm", "simulate", path, error=diagnostic)
    invalid("17, dead", "18, dead", "GPIO17")
    invalid("17, alive", "17, 1", "valid arguments")
    invalid("Write", "Drop", "unsupported")
    invalid("import rzvm.GPIO():", "", "import")
    invalid("wait(500ms)", "wait(0ms)", "positive")
    invalid("wait(500ms)", "wait(30s)", "60 seconds")
    path.write_text(script.replace("500ms", "10ms").replace("Count >= 5", "Count >= 300"))
    check("rzvm", "simulate", path, error="budget")
    path.write_text(script[:script.index("rzvm.GPIO.Pins.LED.Write")] +
                    script[script.index("number.set:"):].replace("Count + 1", "Count + 0"))
    check("rzvm", "simulate", path, error="budget")
    invalid("Count = 0", "Count = 2147483647", "overflow")
    invalid("wait(500ms):", "wait(500ms)", "Check.zsharp")
    invalid("Count = 0", "Count = 0" + " "*65536, "64 KiB")
    code = bytearray((bytecode/"Blink.zbc").read_bytes())
    damaged = path.with_suffix(".zbc")
    code[-1] ^= 1
    damaged.write_bytes(code)
    check("rzvm-tiny","simulate", damaged, error="integrity")
    damaged.write_bytes(code[:15])
    check("rzvm","simulate",damaged,error="truncated")
print("LED example, CLI, invalid input and GPIO mock checks passed")
