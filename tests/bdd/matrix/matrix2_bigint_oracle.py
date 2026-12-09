#!/usr/bin/env python3
# Test and verification fixture for the compiler-generated Matrix2 image.
"""Independent 2x2 integer matrix expectations for the Native BDD adapter."""

import random
import sys
from pathlib import Path

from u128_bigint_oracle import MASK, words


def reference(left: tuple[int, ...], right: tuple[int, ...]) -> tuple[int, ...]:
    a, b, c, d = left
    e, f, g, h = right
    return ((a * e + b * g) & MASK,
            (a * f + b * h) & MASK,
            (c * e + d * g) & MASK,
            (c * f + d * h) & MASK)


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("usage: matrix2_bigint_oracle.py OUTPUT_ROWS")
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
    rows = (
        (tuple(word for value in left for word in words(value)) +
         tuple(word for value in right for word in words(value)) +
         (alias,) +
         tuple(word for value in reference(left, right) for word in words(value)))
        for left, right, alias in cases
    )
    Path(sys.argv[1]).write_text(
        "\n".join(" ".join(map(str, row)) for row in rows) + "\n",
        encoding="utf-8")
    print(f"PASS: generated {len(cases)} independent Matrix2 expectations")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
