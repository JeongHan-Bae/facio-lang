#!/usr/bin/env python3
"""Test and verification fixture: compare complete GNU89 Breakout frame streams."""

from __future__ import annotations

import re
import subprocess
import sys


def replay(binary: str, frames: int, budget: int) -> tuple[tuple[tuple[int, ...], ...], int]:
    result = subprocess.run(
        [binary, str(frames), str(budget)],
        capture_output=True,
        text=True,
        check=True,
        timeout=120,
    )
    published = tuple(tuple(int(word) for word in line.split())
                      for line in result.stdout.splitlines())
    if len(published) != frames or any(len(frame) != 74 for frame in published):
        raise AssertionError(f"{binary}: expected {frames} complete 74-Cell frames")
    found = re.fullmatch(r"frames=(\d+) used=(\d+) calls=(\d+)\s*", result.stderr)
    if not found or int(found.group(1)) != frames:
        raise AssertionError(f"{binary}: missing bounded-run accounting")
    return published, int(found.group(2))


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: verify_gnu89_breakout_replay.py current-O0 current-O3",
              file=sys.stderr)
        return 2
    current_o0, current_o3 = sys.argv[1:]
    results: dict[tuple[str, int, int], tuple[tuple[tuple[int, ...], ...], int]] = {}
    for label, binary in (("current-O0", current_o0),
                          ("current-O3", current_o3)):
        for frames, budget in ((133, 1), (133, 7), (600, 1_000_000)):
            results[label, frames, budget] = replay(binary, frames, budget)
    for frames, budget in ((133, 1), (133, 7), (600, 1_000_000)):
        if results["current-O0", frames, budget][0] != results["current-O3", frames, budget][0]:
            raise AssertionError(f"optimization level changed frames at {frames} frames, budget {budget}")
    for label in ("current-O0", "current-O3"):
        if results[label, 133, 1][0] != results[label, 133, 7][0] or \
           results[label, 133, 1][1] != results[label, 133, 7][1]:
            raise AssertionError(f"{label}: budget slicing changed frames or cumulative steps")
    for label in ("current-O0", "current-O3"):
        print(f"{label}: 600 frames, {results[label, 600, 1_000_000][1]} steps")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
