"""Compare two local desktop ZVMs with identical bytecode and checked outputs."""
import argparse
import csv
import datetime as dt
import os
from pathlib import Path
import random
import statistics
import subprocess
import tempfile
import time


def checks():
    rng = random.Random(9317)
    cases = []
    for n in (1, 8, 9, 10, 18, 19, 64, 1024):
        for divisor in (1, -7, 1000003, -4294967295, 4294967296, 10**22 + 1):
            x = rng.randrange(10**(n - 1), 10**n)
            for sign in (1, -1):
                cases.append((f"({sign*x}) % ({divisor})", str(sign * (x % abs(divisor)))))
    cases.extend([("(-123.75) % 1.5", "-0.75"), ("11 % 2.5", "1"),
                  ("(-21) % (-7)", "0"), ("0 % 7", "0")])
    for year in (1, 4, 100, 400, 1582, 1900, 1969, 1970, 2000, 2026, 2100, 2400, 9999):
        for month, day in ((1, 1), (2, 28), (2, 29), (3, 1), (12, 31)):
            try:
                date = dt.date(year, month, day)
            except ValueError:
                continue
            stamp = (date - dt.date(1970, 1, 1)).days * 86400 + 86399
            cases.append((f'Time.convert("{date.isoformat()}", "23:59:59", UTC)', str(stamp)))
    cases.extend([('Time.convert("1970-01-01", "00:00:00", UTC)', "0"),
                  ('Time.convert("1/1/26", "00:00", UTC)', "1767225600")])
    body = "".join(f"  Print({expr}):\n" for expr, _ in cases)
    for expr in ("35 % 0", 'Time.convert("1900-02-29", "00:00:00", UTC)',
                 'Time.convert("2000-12-31", "24:00:00", UTC)'):
        body += f"  try (\n   Print({expr}):\n  ) catch[Failure] (\n   Print(Failure):\n  )\n"
    expected = [value for _, value in cases] + ["cannot divide by zero"]
    expected += ["Time: invalid date/time; use M/D/YY, M/D/YYYY or YYYY-MM-DD and HH:MM[:SS]"] * 2
    return "zsharp = type.script\nroom Main[] (\n noticed brain Start[] (\n" + body + " )\n)\n", expected


def loop(bindings, expression, iterations):
    return f"""zsharp = type.script
room Main[] (
 {bindings}
 noticed number Count = 0:
 noticed number Result = 0:
 noticed brain Start[] (
  loop (
   number.set:Result = {expression}:
   number.set:Count = Count + 1:
   if[Count >= {iterations}] (
    loop.end:
   ) else (
   )
  )
  Print(Result):
  Print(Count):
 )
)
"""


def compare(args, work):
    env = dict(os.environ, ZSHARP_SKIP_UPDATE_CHECK="1", ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
               ZSHARP_SKIP_ASSOCIATION_INSTALL="1", ZSHARP_HUB_CONSOLE_ONLY="1",
               ZSHARP_PACKAGE_CACHE=str(work / "packages"),
               ZSHARP_PROJECT_REGISTRY=str(work / "projects.json"),
               ZSHARP_PACKAGE_REGISTRY=str(work / "packages.json"),
               ZSHARP_PLAY_STATS_REGISTRY=str(work / "play-stats.json"))
    (work / "project.zsettings").write_text(
        'zsharp = type.settings\nProject: "VM trials":\nPID: "vm_trials":\n'
        'Version: [1.0.0.0]:\nAuthors: ["Z#"]:\nDescription: "Local tests":\n'
        'ZSharp: [2.0.0.0]:\nDependencies (\n):\n', encoding="utf-8")

    def invoke(binary, *command, expect=None):
        start = time.perf_counter_ns()
        result = subprocess.run([binary, *command], cwd=work, env=env, capture_output=True,
                                text=True, timeout=60)
        elapsed = (time.perf_counter_ns() - start) / 1e6
        if result.returncode:
            raise RuntimeError(f"{binary} {command}: {result.stderr[:1000]}")
        if expect is not None:
            actual = result.stdout.splitlines()
            if actual != expect:
                row = next((i for i, pair in enumerate(zip(actual, expect))
                            if pair[0] != pair[1]), min(len(actual), len(expect)))
                raise ValueError(f"{binary} line {row+1}: {actual[row:row+1]} vs {expect[row:row+1]}")
        return elapsed

    def compile_once(name, source):
        (work / (name + ".zsharp")).write_text(source, encoding="utf-8")
        invoke(args.baseline, "compile", name + ".zsharp", "-o", name + ".zbc")

    binaries = [args.baseline, args.trial]
    source, outputs = checks()
    compile_once("Checks", source)
    for binary in binaries:
        invoke(binary, "run", "Checks.zsharp", expect=outputs)
        invoke(binary, "run-bytecode", "Checks.zbc", expect=outputs)
    print(f"{len(outputs)} outputs matched for source and shared bytecode on both builds")
    jobs = []
    for digits in (64, 1024):
        number = ("1234567890" * 103)[:digits]
        bindings = f"noticed number Big = {number}:\n noticed number Divisor = 1000003:"
        jobs.append((f"Mod{digits}", bindings, "Big % Divisor", str(int(number) % 1000003)))
    jobs.append(("Utc", 'noticed text Day = "2000-02-29":\n noticed text Clock = "00:00:00":',
                 "Time.convert(Day, Clock, UTC)", "951782400"))
    rows = []
    for name, bindings, expr, answer in jobs:
        compile_once(name, loop(bindings, expr, args.iterations))
        samples = [[], []]
        for trial in range(args.runs + 1):
            for offset in range(2):
                index = (trial + offset) % 2
                ms = invoke(binaries[index], "run-bytecode", name + ".zbc",
                            expect=[answer, str(args.iterations)])
                if trial:
                    samples[index].append(ms)
                    rows.append((name, trial, ("baseline", "trial")[index], args.iterations, ms))
        a, b = map(statistics.median, samples)
        print(f"{name}: baseline {a:.3f} ms, trial {b:.3f} ms, trial change {100*(b/a-1):+.1f}%")
    if args.csv:
        with args.csv.open("w", newline="") as stream:
            writer = csv.writer(stream)
            writer.writerow(["case", "run", "build", "iterations", "ms"])
            writer.writerows(rows)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("trial", type=Path)
    parser.add_argument("--runs", type=int, default=11)
    parser.add_argument("--iterations", type=int, default=30000)
    parser.add_argument("--csv", type=Path)
    args = parser.parse_args()
    args.baseline, args.trial = args.baseline.resolve(), args.trial.resolve()
    if args.runs < 1 or args.iterations < 1 or args.baseline.samefile(args.trial):
        parser.error("Use two distinct builds and positive run and iteration counts")
    with tempfile.TemporaryDirectory(prefix="zvm-rype-") as directory:
        compare(args, Path(directory))
