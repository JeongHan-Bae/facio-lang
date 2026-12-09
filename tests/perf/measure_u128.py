#!/usr/bin/env python3
# Test and verification fixture for same-machine U128 Guest-cycle comparisons.
"""Compare fixed U128 requests on two real compiler images and Native VMs."""

import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

MASK = (1 << 128) - 1
WORD_MASK = (1 << 32) - 1
HALT = re.compile(r"^HALTED pc=\d+ cycles=(\d+)$", re.MULTILINE)
OUTPUT = re.compile(r"^OUTPUT response=\[([^\]]+)\]$", re.MULTILINE)


def words(value: int) -> list[int]:
    result = []
    for offset in (0, 32, 64, 96):
        word = (value >> offset) & WORD_MASK
        result.append(word if word < 1 << 31 else word - (1 << 32))
    return result


def run(image_path: Path, vm_path: Path, left: int, right: int) -> int:
    artifact = json.loads(image_path.read_text(encoding="utf-8"))
    request = artifact["exports"]["request"]["address"]
    image = artifact["image"].copy()
    image[request:request + 9] = [2, *words(left), *words(right)]
    artifact["image"] = image
    with tempfile.TemporaryDirectory(prefix="facio-u128-perf-") as directory:
        candidate = Path(directory) / "input.subleq.json"
        candidate.write_text(json.dumps(artifact), encoding="utf-8")
        completed = subprocess.run([str(vm_path), "--trace", str(candidate)],
                                   capture_output=True, text=True, check=True,
                                   timeout=120)
    halt = HALT.search(completed.stdout)
    output = OUTPUT.search(completed.stdout)
    if halt is None or output is None:
        raise RuntimeError(f"missing traced result: {completed.stdout}")
    actual = [int(value) for value in output.group(1).split(",")]
    expected = words((left * right) & MASK)
    if actual != expected:
        raise AssertionError(f"a={left}, b={right}: {actual} != {expected}")
    return int(halt.group(1))


def main() -> int:
    if len(sys.argv) != 5:
        raise SystemExit("usage: measure_u128.py BASE_IMAGE BASE_VM NEW_IMAGE NEW_VM")
    base_image, base_vm, new_image, new_vm = map(lambda path: Path(path).resolve(), sys.argv[1:])
    cases = (
        ("small-2x3", 2, 3),
        ("sign-bit", 3, 1 << 95),
        ("interior-zero-words", 7, (1 << 96) | 1),
        ("dense", (1 << 127) | (1 << 64) | 0xFEDCBA9876543210,
         (1 << 126) | (1 << 95) | 0x123456789ABCDEF0),
    )
    print("case,baseline_cycles,optimized_cycles")
    for name, left, right in cases:
        baseline = run(base_image, base_vm, left, right)
        optimized = run(new_image, new_vm, left, right)
        print(f"{name},{baseline},{optimized}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
