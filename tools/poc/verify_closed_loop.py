#!/usr/bin/env python3
"""Verify the W2/W3 closed-loop demo outputs.

Usage:
    uv run --extra poc python tools/poc/verify_closed_loop.py <out_dir>
"""

from __future__ import annotations

import csv
import sys
from pathlib import Path

import cv2

WIDTH = 720
HEIGHT = 540
EXPECTED_PAYLOAD = "ES1-142-B-P4"
EXPECTED_COMMANDS = 10


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    out_dir = Path(sys.argv[1])
    failures: list[str] = []

    def check(cond: bool, message: str) -> None:
        if cond:
            print(f"PASS: {message}")
        else:
            print(f"FAIL: {message}")
            failures.append(message)

    frame_paths = sorted(out_dir.glob("frame_*.png"))
    check(len(frame_paths) == EXPECTED_COMMANDS,
          f"rendered observation frames = {len(frame_paths)} (expected {EXPECTED_COMMANDS})")
    if frame_paths:
        first = cv2.imread(str(frame_paths[0]), cv2.IMREAD_COLOR)
        check(first is not None and first.shape == (HEIGHT, WIDTH, 3),
              f"first frame shape = {None if first is None else first.shape}")
        if first is not None:
            decoded, _points, _straight = cv2.QRCodeDetector().detectAndDecode(first)
            check(decoded == EXPECTED_PAYLOAD,
                  f"QR decoded from first rendered observation frame = {decoded!r}")

    debug_path = out_dir / "debug.txt"
    check(debug_path.is_file(), "debug.txt exists")
    if debug_path.is_file():
        debug_text = debug_path.read_text(encoding="utf-8")
        check("road_center_x=" in debug_text, "debug output contains pixel road center estimate")
        check("red_entity_detected" in debug_text, "debug output contains pixel red-entity detection")
        check("detection: red_entity" in debug_text, "debug output contains red_entity detection box")

    pose_path = out_dir / "pose_trace.csv"
    check(pose_path.is_file(), "pose_trace.csv exists")
    if pose_path.is_file():
        with pose_path.open(encoding="utf-8", newline="") as handle:
            pose_rows = list(csv.DictReader(handle))
        check(len(pose_rows) == len(frame_paths),
              f"pose_trace rows = {len(pose_rows)} match rendered frames")
        if pose_rows:
            try:
                first = pose_rows[0]
                last = pose_rows[-1]
                first_x = float(first["vehicle_x_m"])
                last_x = float(last["vehicle_x_m"])
                check(abs(first_x - 0.15) < 1e-9,
                      f"first vehicle pose x matches configured initial pose ({first_x})")
                check(last_x > first_x,
                      f"vehicle pose advanced with effective commands ({first_x} -> {last_x})")
                check(abs(float(last["camera_x_m"]) - last_x) < 1e-9,
                      "camera x follows authoritative vehicle pose")
                check(abs(float(last["camera_z_m"]) - 0.85) < 1e-6,
                      "camera height matches mount configuration")
            except (KeyError, ValueError) as exc:
                check(False, f"pose_trace parsing error: {exc}")

    csv_path = out_dir / "commands.csv"
    check(csv_path.is_file(), "commands.csv exists")
    if csv_path.is_file():
        with csv_path.open(encoding="utf-8", newline="") as handle:
            rows = list(csv.DictReader(handle))
        check(len(rows) == EXPECTED_COMMANDS,
              f"effective command rows = {len(rows)} (expected {EXPECTED_COMMANDS})")
        for index, row in enumerate(rows):
            try:
                issued = int(row["issued_time_ns"])
                target = int(row["target_effective_time_ns"])
                actual = int(row["actual_effective_time_ns"])
                orig_v = float(row["original_speed_mps"])
                dv = float(row["speed_noise_delta_mps"])
                eff_v = float(row["effective_speed_mps"])
                orig_s = float(row["original_steering_value"])
                ds = float(row["steering_noise_delta"])
                eff_s = float(row["effective_steering_value"])
            except (KeyError, ValueError) as exc:
                check(False, f"row {index + 1} parsing error: {exc}")
                continue
            check(row["session_generation"] == "1",
                  f"row {index + 1} session generation is 1")
            check(row["steering_kind"] == "front_wheel_rad",
                  f"row {index + 1} steering kind preserved")
            check(actual >= target >= issued,
                  f"row {index + 1} timing order issued<=target<=actual ({issued},{target},{actual})")
            check(abs(eff_v - (orig_v + dv)) < 1e-6,
                  f"row {index + 1} effective speed equals original + noise delta")
            check(abs(eff_s - (orig_s + ds)) < 1e-6,
                  f"row {index + 1} effective steering equals original + noise delta")
            check(abs(orig_v - 0.5) < 1e-9 or abs(orig_v - 1.0) < 1e-9,
                  f"row {index + 1} original speed is a configured algorithm output")
        check(rows and any(abs(float(r["original_speed_mps"]) - 0.5) < 1e-9 for r in rows),
              "at least one command slowed for detected red entity")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
