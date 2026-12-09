#!/usr/bin/env python3
# Test and verification fixture for the compiler-generated FibPower image.
"""Independent iterative Fibonacci expectations for the Native BDD adapter."""

import random
import sys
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


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("usage: fib_power_bigint_oracle.py OUTPUT_ROWS")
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
    rows = (
        ((n, 0, 0, 0, int(custom), *words(first), *words(second)) +
         tuple(words(fibonacci(n, first if custom else 0,
                               second if custom else 1))) +
         tuple(word for value in power_pair(n) for word in words(value)))
        for n, first, second, custom in cases
    )
    Path(sys.argv[1]).write_text(
        "\n".join(" ".join(map(str, row)) for row in rows) + "\n",
        encoding="utf-8")
    print(f"PASS: generated {len(cases)} independent iterative Fibonacci expectations")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
