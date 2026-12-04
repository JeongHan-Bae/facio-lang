#!/usr/bin/env python3
# Test and verification fixture for the compiler-generated U128 image.
"""Independent Python-integer oracle for the real facioc JSON and Native VM."""

import json
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

MASK = (1 << 128) - 1
WORD_MASK = (1 << 32) - 1


def words(value: int) -> tuple[int, int, int, int]:
    value &= MASK
    result = []
    for offset in (0, 32, 64, 96):
        word = (value >> offset) & WORD_MASK
        result.append(word if word < 1 << 31 else word - (1 << 32))
    return tuple(result)


def expected(op: int, left: int, right: int) -> tuple[int, int, int, int]:
    if op == 0:
        return words(left + right)
    if op == 1:
        return words(left - right)
    return words(left * right)


def run_case(base: dict, vm: Path, path: Path,
             op: int, left: int, right: int) -> tuple[int, int, int, int]:
    image = base["image"].copy()
    inputs = {"op": op}
    inputs.update({f"a{index}": word for index, word in enumerate(words(left))})
    inputs.update({f"b{index}": word for index, word in enumerate(words(right))})
    for name, value in inputs.items():
        image[base["exports"][name]["address"]] = value
    artifact = dict(base)
    artifact["image"] = image
    path.write_text(json.dumps(artifact), encoding="utf-8")
    completed = subprocess.run([str(vm), str(path)], capture_output=True,
                               text=True, check=False, timeout=120)
    if completed.returncode != 0:
        raise RuntimeError(f"VM failed for op={op}, a={left}, b={right}: "
                           f"{completed.stdout}\n{completed.stderr}")
    found = {}
    for name, value in re.findall(r"^OUTPUT (out[0-3])=\[(-?\d+)\]$",
                                  completed.stdout, re.MULTILINE):
        found[name] = int(value)
    if len(found) != 4:
        raise RuntimeError(f"missing four published words: {completed.stdout}")
    return tuple(found[f"out{index}"] for index in range(4))


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit("usage: u128_bigint_oracle.py IMAGE VM")
    base = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    vm = Path(sys.argv[2]).resolve()
    edges = [
        (0, 0), (1, 0), (MASK, 1), (1 << 31, 1),
        (1 << 32, 1), (1 << 64, 1), (1 << 127, 1),
        (MASK, MASK), (1 << 64, 1 << 64),
    ]
    random_source = random.Random(1282026)
    vectors = [(op, left, right) for op in range(3) for left, right in edges]
    vectors.extend((op, random_source.getrandbits(128),
                    random_source.getrandbits(128))
                   for op in range(3) for _ in range(4))
    with tempfile.TemporaryDirectory(prefix="facio-u128-oracle-") as directory:
        path = Path(directory) / "case.subleq.json"
        for index, (op, left, right) in enumerate(vectors):
            actual = run_case(base, vm, path, op, left, right)
            target = expected(op, left, right)
            if actual != target:
                raise AssertionError(
                    f"vector {index} op={op} a={left} b={right}: "
                    f"actual={actual}, expected={target}")
    print(f"PASS: {len(vectors)} U128 vectors on Native SUBLEQ")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
