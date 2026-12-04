#!/usr/bin/env python3
# Test and verification fixture for the compiler-generated Matrix2 image.
"""Reference 2x2 integer matrix arithmetic against a real Native SUBLEQ image."""

import json
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from u128_bigint_oracle import MASK, words


def reference(left: tuple[int, ...], right: tuple[int, ...]) -> tuple[int, ...]:
    a, b, c, d = left
    e, f, g, h = right
    return ((a * e + b * g) & MASK,
            (a * f + b * h) & MASK,
            (c * e + d * g) & MASK,
            (c * f + d * h) & MASK)


def run_case(base: dict, vm: Path, path: Path,
             left: tuple[int, ...], right: tuple[int, ...],
             alias: int) -> tuple[int, ...]:
    image = base["image"].copy()
    for name, matrix in (("a", left), ("b", right)):
        address = base["exports"][name]["address"]
        for entry, value in enumerate(matrix):
            for word_index, word in enumerate(words(value)):
                image[address + entry * 4 + word_index] = word
    image[base["exports"]["alias_mode"]["address"]] = alias
    artifact = dict(base)
    artifact["image"] = image
    path.write_text(json.dumps(artifact), encoding="utf-8")
    completed = subprocess.run([str(vm), str(path)], capture_output=True,
                               text=True, check=False, timeout=120)
    if completed.returncode != 0:
        raise RuntimeError(f"VM failed for a={left}, b={right}, alias={alias}: "
                           f"{completed.stdout}\n{completed.stderr}")
    found = re.findall(r"^OUTPUT out=\[([^\]]+)\]$", completed.stdout, re.MULTILINE)
    if len(found) != 1:
        raise RuntimeError(f"missing one complete matrix publication: {completed.stdout}")
    result = tuple(int(word) for word in found[0].split(","))
    if len(result) != 16:
        raise RuntimeError(f"matrix publication has {len(result)} words")
    return result


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit("usage: matrix2_bigint_oracle.py IMAGE VM")
    base = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    vm = Path(sys.argv[2]).resolve()
    identity = (1, 0, 0, 1)
    zero = (0, 0, 0, 0)
    asymmetric_a = (1, 2, 2, 3)
    asymmetric_b = (4, 5, 5, 6)
    cases = [
        (zero, asymmetric_b, 0),
        (identity, asymmetric_b, 0),
        (asymmetric_a, asymmetric_b, 0),
        (asymmetric_b, asymmetric_a, 0),
        (asymmetric_a, asymmetric_b, 1),
        (asymmetric_a, asymmetric_b, 2),
        ((MASK, 1 << 64, 1 << 127, MASK), (MASK, 2, 3, 1 << 64), 0),
        ((1 << 64, 0, 0, 1 << 127), (1 << 64, 0, 0, 2), 0),
    ]
    seeded = random.Random(22022026)
    for alias in (0, 1, 2, 0):
        cases.append((tuple(seeded.getrandbits(128) for _ in range(4)),
                      tuple(seeded.getrandbits(128) for _ in range(4)), alias))
    with tempfile.TemporaryDirectory(prefix="facio-matrix2-oracle-") as directory:
        path = Path(directory) / "case.subleq.json"
        for index, (left, right, alias) in enumerate(cases):
            actual = run_case(base, vm, path, left, right, alias)
            target = tuple(word for entry in reference(left, right) for word in words(entry))
            if actual != target:
                raise AssertionError(f"case {index}: actual={actual}, expected={target}")
    print(f"PASS: {len(cases)} Matrix2 products on Native SUBLEQ")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
