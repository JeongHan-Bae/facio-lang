#!/usr/bin/env python3
# Test and verification fixture for the compiler-generated U128 image.
"""Independent Python-integer expectations for the Native BDD adapter."""

import random
import sys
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


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("usage: u128_bigint_oracle.py OUTPUT_ROWS")
    edges = [
        (0, 0), (1, 0), (MASK, 1), (1 << 31, 1),
        (1 << 32, 1), (1 << 64, 1), (1 << 127, 1),
        (MASK, MASK), (1 << 64, 1 << 64),
        (3, 1 << 31), (3, 1 << 63), (3, 1 << 95),
        (7, (1 << 96) | 1), (MASK, (1 << 64) | 1),
        ((1 << 127) | 17, (1 << 95) | (1 << 32) | 3),
    ]
    random_source = random.Random(1282026)
    vectors = [(op, left, right) for op in range(3) for left, right in edges]
    vectors.extend((op, random_source.getrandbits(128),
                    random_source.getrandbits(128))
                   for op in range(3) for _ in range(4))
    rows = ((op, *words(left), *words(right), *expected(op, left, right))
            for op, left, right in vectors)
    Path(sys.argv[1]).write_text(
        "\n".join(" ".join(map(str, row)) for row in rows) + "\n",
        encoding="utf-8")
    print(f"PASS: generated {len(vectors)} independent U128 expectations")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
