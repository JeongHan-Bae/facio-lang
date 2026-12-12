#!/usr/bin/env python3
# Test and verification fixture: compare generated GNU89 events and source spans
# with an independent bounded oracle for eight FacIO programs.
"""Replay GNU89 through HALT or TRAP. No assumptions about budget counts or PC IDs."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent
MASK = (1 << 32) - 1
CASES = ("bounds-zero", "divisor-dead", "divisor-into", "divisor-reentry",
         "dynamic-overlap", "dynamic-source", "dynamic-target", "relay-proof")
INPUTS = (-(1 << 31), -1, 0, 1, 2, 4, (1 << 31) - 1)
RUNS = [(x, b) for b in (1, 7, 1000000) for x in INPUTS]
PAYLOAD = "".join(f"{x & MASK} {b}\n" for x, b in RUNS)


def oracle(case, source, x):
    def trap(code, fragment):
        if source.count(fragment) != 1:
            raise ValueError(f"{case} must contain exactly one {fragment!r}")
        begin = source.index(fragment)
        return f"T {code} {begin} {begin + len(fragment)}"

    if case == "bounds-zero":
        if x == -1:
            return trap(4, b"a[sample + 1] / 0")
        return trap(2, b"a[sample + 1]")
    if case.startswith("dynamic-"):
        if x not in (0, 1):
            return trap(2, b"a[cursor]")
        answer = (59, 75)[x] if case == "dynamic-target" else (7, 9)[x]
        return f"Y P {answer} H"
    if case == "relay-proof":
        return "P 79 H"
    if case == "divisor-reentry":
        return "P 8 " + trap(4, b"8 / d")
    if case not in ("divisor-into", "divisor-dead"):
        raise ValueError(case)
    if x == 0:
        return trap(4, b"8 / d")
    quotient = (8 // abs(x)) * (-1 if x < 0 else 1)
    answer = 99 if case == "divisor-dead" else quotient
    return f"P {answer & MASK} H"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--compiler", help="facioc executable")
    mode.add_argument("--generated", type=Path, help="C files generated from these exact sources")
    args = parser.parse_args()
    total = failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        host = Path(tmp) / "host"
        for case in CASES:
            path = ROOT / (case + ".facio")
            data = path.read_bytes()
            if args.compiler:
                cfile = Path(tmp) / (case + ".c")
                subprocess.run([args.compiler, "--target", "gnu89", str(path), "-o", str(cfile)],
                               check=True, timeout=60)
            else:
                cfile = (args.generated / (case + ".c")).resolve()
            bad = 0
            for level in ("-O0", "-O3"):
                subprocess.run([os.getenv("CC", "gcc"), "-std=gnu89", "-pedantic-errors", level,
                                f'-DUNIT="{cfile}"', str(ROOT / "events.c"), "-o", str(host)],
                               check=True, timeout=60)
                result = subprocess.run([str(host)], input=PAYLOAD, text=True,
                                        stdout=subprocess.PIPE, check=True, timeout=30)
                rows = result.stdout.splitlines()
                if len(rows) != len(RUNS):
                    raise RuntimeError(f"Incomplete event log for {case} {level}")
                for (x, budget), row in zip(RUNS, rows):
                    expected = oracle(case, data, x)
                    if case == "bounds-zero" and level == "-O3" and budget == 1000000 and x in (-1, 0):
                        print("GNU89", f"sample={x}", row)
                    if row != expected:
                        if bad < 3:
                            print(case, x, budget, level, repr(row), "expected", repr(expected))
                        bad += 1
                    total += 1
            print(case, 2 * len(RUNS), "checks", bad, "differences")
            failures += bad
    print("TOTAL", total, "differences", failures)
    return int(failures != 0)


if __name__ == "__main__":
    raise SystemExit(main())
