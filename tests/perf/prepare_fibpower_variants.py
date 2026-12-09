#!/usr/bin/env python3
# Test and verification fixture for isolating U128, power, and seed changes.
"""Construct intermediate FacIO sources from the baseline and optimized sources."""

import sys
from pathlib import Path


def position(source: str, marker: str) -> int:
    found = source.find(marker)
    if found < 0:
        raise ValueError(f"missing source marker: {marker}")
    return found


def main() -> int:
    if len(sys.argv) != 4:
        raise SystemExit(
            "usage: prepare_fibpower_variants.py BASE_SOURCE OPT_SOURCE OUTPUT_DIRECTORY")
    baseline = Path(sys.argv[1]).read_text(encoding="utf-8")
    optimized = Path(sys.argv[2]).read_text(encoding="utf-8")
    output = Path(sys.argv[3])

    new_multiply = optimized[
        position(optimized, "procedure mul_u128(U128 x, U128 y) {"):
        position(optimized, "procedure fib_multiply(FibPower x, FibPower y) {")]
    old_prefix = baseline[:position(baseline, "procedure shift_left(U128 value) {")]
    old_prefix = old_prefix.replace("U128 shift_result;\n", "", 1)
    old_prefix = old_prefix.replace("int half_result;\n", "", 1)
    kernel_only = (old_prefix + new_multiply + baseline[
        position(baseline, "procedure fib_multiply(FibPower x, FibPower y) {"):])

    old_seed = baseline[
        position(baseline, "initial0 = U128 {"):
        position(baseline, "response.out = final_value;")]
    power_start = position(optimized, "initial0 = U128 {")
    power_end = position(optimized, "response.out = final_value;")
    kernel_and_power = optimized[:power_start] + old_seed + optimized[power_end:]

    (output / "fib-power-kernel-only.facio").write_text(
        kernel_only, encoding="utf-8")
    (output / "fib-power-kernel-and-power.facio").write_text(
        kernel_and_power, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
