#!/usr/bin/env python3
# Test and verification fixture for independent Breakout performance comparisons.
"""Compare three source-compiled Breakout variants on identical machine states."""

import json
import subprocess
import sys
from pathlib import Path


BASELINE_SCENARIOS = (
    "normal",
    "empty",
    "half_cleared_near_brick",
    "near_brick",
    "first_brick_hit",
    "continuous_collision",
)
SCENARIOS = BASELINE_SCENARIOS + (
    "tied_bricks",
    "circle_corner",
    "final_win",
    "final_loss",
    "cleared_right_columns_vertical",
)
VARIANTS = (
    ("binary_sqrt", "breakout-perf-binary_sqrt.json", False),
    ("lut_only", "breakout-perf-lut_only.json", False),
    ("lut_filtered", "breakout.subleq.json", True),
)


def main(build_dir: Path) -> None:
    snapshot = build_dir / "subleq-breakout-snapshot"
    images = {}
    for name, filename, _ in VARIANTS:
        image_path = build_dir / filename
        images[name] = (image_path, len(json.loads(image_path.read_text())["image"]))
    print("variant,image_cells")
    for name, _, _ in VARIANTS:
        print(f"{name},{images[name][1]}")
    print("scenario,variant,ticks,cycles,dx,dy,score_delta,bricks_removed")
    for scenario in SCENARIOS:
        results = {}
        for name, _, has_rows in VARIANTS:
            command = [str(snapshot), str(images[name][0]), scenario]
            if has_rows:
                command.append("row-counters")
            result = json.loads(subprocess.run(command, check=True, capture_output=True,
                                               text=True).stdout)
            frame = result["frame"]
            assert result["status"] == 4 and len(frame) == 74
            assert frame[22] == 10 * (50 - frame[23])
            assert sum(frame[24:74]) == frame[23]
            results[name] = result
            print(f"{scenario},{name},{result['ticks']},{result['cycles']},"
                  f"{frame[11] - result['start_x']},{frame[12] - result['start_y']},"
                  f"{frame[22] - result['start_score']},"
                  f"{result['start_remaining'] - frame[23]}")
        reference = results["binary_sqrt"]
        for name in ("lut_only", "lut_filtered"):
            actual = results[name]
            assert (actual["frame"] == reference["frame"] and
                    actual["start_x"] == reference["start_x"] and
                    actual["start_y"] == reference["start_y"] and
                    actual["start_score"] == reference["start_score"] and
                    actual["start_remaining"] == reference["start_remaining"]), (
                        scenario, name, "Frame or start state diverged")
        if scenario in BASELINE_SCENARIOS:
            assert results["lut_filtered"]["cycles"] < reference["cycles"], (
                scenario, "optimized LUT did not reduce Guest cycles")
        if scenario == "empty":
            assert reference["frame"][21:24] == [1, 500, 0]
        elif scenario == "first_brick_hit":
            assert reference["frame"][22:24] == [10, 49]
        elif scenario == "continuous_collision":
            frame = reference["frame"]
            assert (frame[11:15] == [19394, 41897, -768, 1024] and
                    frame[22:24] == [20, 48] and
                    frame[24 + 40] == 0 and frame[24 + 41] == 0)
        elif scenario == "tied_bricks":
            assert (reference["frame"][22:24] == [490, 1] and
                    reference["frame"][24 + 40] == 0 and
                    reference["frame"][24 + 41] == 1)
        elif scenario in ("circle_corner", "final_win"):
            assert reference["frame"][21:24] == [1, 500, 0]
        elif scenario == "final_loss":
            assert reference["frame"][21] == 2
    print("PASS: all eleven scenarios match independent integer physics and identical Frames across three variants")


if __name__ == "__main__":
    main(Path(sys.argv[1] if len(sys.argv) > 1 else "build-native").resolve())
