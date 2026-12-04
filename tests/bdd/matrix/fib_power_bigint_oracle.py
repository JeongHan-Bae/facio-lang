#!/usr/bin/env python3
# Test and verification fixture for the compiler-generated FibPower image.
"""Independent iterative Fibonacci oracle for the compiled FibPower image."""

import json
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from u128_bigint_oracle import MASK, words


def fibonacci(n: int, first: int, second: int) -> int:
    if n == 0:
        return first & MASK
    left, right = first & MASK, second & MASK
    for _ in range(1, n):
        left, right = right, (left + right) & MASK
    return right


def power_pair(n: int) -> tuple[int, int]:
    return (fibonacci(n, 0, 1),
            1 if n == 0 else fibonacci(n - 1, 0, 1))


def run_case(base: dict, vm: Path, path: Path,
             n: int, first: int, second: int,
             custom: bool) -> tuple[tuple[int, ...], tuple[int, ...]]:
    image = base["image"].copy()
    exports = base["exports"]
    for name, value in (("n", n), ("mode", 0),
                        ("left_exponent", 0), ("right_exponent", 0),
                        ("use_custom", int(custom))):
        image[exports[name]["address"]] = value
    for name, value in (("init0", first), ("init1", second)):
        address = exports[name]["address"]
        for index, word in enumerate(words(value)):
            image[address + index] = word
    artifact = dict(base)
    artifact["image"] = image
    path.write_text(json.dumps(artifact), encoding="utf-8")
    completed = subprocess.run([str(vm), str(path)], capture_output=True,
                               text=True, check=False, timeout=120)
    if completed.returncode != 0:
        raise RuntimeError(f"VM failed for n={n}, custom={custom}: "
                           f"{completed.stdout}\n{completed.stderr}")
    published = {}
    for name, value in re.findall(r"^OUTPUT (out|power_words)=\[([^\]]+)\]$",
                                  completed.stdout, re.MULTILINE):
        published[name] = tuple(int(word) for word in value.split(","))
    if len(published.get("out", ())) != 4 or len(published.get("power_words", ())) != 8:
        raise RuntimeError(f"missing complete Fibonacci publication: {completed.stdout}")
    return published["out"], published["power_words"]


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit("usage: fib_power_bigint_oracle.py IMAGE VM")
    base = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    vm = Path(sys.argv[2]).resolve()
    cases = [
        (0, 0, 1, False), (1, 0, 1, False), (5, 0, 1, False),
        (186, 0, 1, False), (187, 0, 1, False),
        (0, 3, 7, True), (1, 3, 7, True), (5, 3, 7, True),
        (0, 1 << 127, MASK, True), (1, 1 << 127, MASK, True),
        (5, 1 << 127, MASK, True),
    ]
    seeded = random.Random(128187)
    cases.extend((n, seeded.getrandbits(128), seeded.getrandbits(128), True)
                 for n in (2, 31, 64, 187))
    with tempfile.TemporaryDirectory(prefix="facio-fib-power-oracle-") as directory:
        path = Path(directory) / "case.subleq.json"
        for index, (n, first, second, custom) in enumerate(cases):
            actual_output, actual_pair = run_case(
                base, vm, path, n, first, second, custom)
            expected_output = words(fibonacci(n, first if custom else 0,
                                              second if custom else 1))
            expected_pair = tuple(word for value in power_pair(n)
                                  for word in words(value))
            if actual_output != expected_output or actual_pair != expected_pair:
                raise AssertionError(
                    f"case {index} n={n}: output={actual_output}, "
                    f"expected={expected_output}, pair={actual_pair}, "
                    f"expected pair={expected_pair}")
    print(f"PASS: {len(cases)} independent iterative Fibonacci cases")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
