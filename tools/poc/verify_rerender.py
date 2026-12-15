#!/usr/bin/env python3
"""Verify fogrescue_rerender outputs and report JSON.

Usage:
    uv run --extra poc python tools/poc/verify_rerender.py <out_dir> \
        [--expect-view developer]... [--expect-min-renders N]
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import cv2
import numpy as np


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("out_dir")
    parser.add_argument("--expect-view", action="append", default=[])
    parser.add_argument("--expect-min-renders", type=int, default=1)
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    failures: list[str] = []

    def check(cond: bool, message: str) -> None:
        if cond:
            print(f"PASS: {message}")
        else:
            print(f"FAIL: {message}")
            failures.append(message)

    report_path = out_dir / "rerender_report.json"
    check(report_path.is_file(), "rerender_report.json exists")
    report = json.loads(report_path.read_text(encoding="utf-8")) if report_path.is_file() else {}
    renders = report.get("renders") or []
    check(len(renders) >= args.expect_min_renders,
          f"render count {len(renders)} >= {args.expect_min_renders}")
    check(report.get("optics_calibrated") is False, "report marks optics uncalibrated")
    check(report.get("vehicle_calibrated") is False, "report marks vehicle uncalibrated")
    check(report.get("pose_source") == "virtual_ground_truth",
          "report records virtual ground truth pose source")

    seen_views = {entry.get("view") for entry in renders}
    for expected in args.expect_view:
        check(expected in seen_views, f"report contains view {expected!r}")

    images: dict[str, list[np.ndarray]] = {}
    for entry in renders:
        view = entry.get("view", "")
        width = int(entry.get("width", 0))
        height = int(entry.get("height", 0))
        file_path = out_dir / str(entry.get("file", ""))
        check(file_path.is_file(), f"{view} render file exists: {entry.get('file')}")
        if not file_path.is_file():
            continue
        image = cv2.imread(str(file_path), cv2.IMREAD_COLOR)
        check(image is not None and image.shape == (height, width, 3),
              f"{view} shape = {None if image is None else image.shape} "
              f"expected {(height, width, 3)}")
        if image is None:
            continue
        check(float(image.mean()) > 5.0 and float(image.std()) > 5.0,
              f"{view} image non-blank (mean={image.mean():.2f}, std={image.std():.2f})")
        images.setdefault(view, []).append(image)
        requested = float(entry.get("requested_time_ms", -1.0))
        snapshot = float(entry.get("snapshot_time_ms", -1.0))
        check(snapshot <= requested + 1e-9,
              f"{view} snapshot_time_ms {snapshot} <= requested {requested}")

    for view, frames in images.items():
        if len(frames) >= 2:
            check(any(not np.array_equal(frames[0], other) for other in frames[1:]),
                  f"{view} renders differ across requested times")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
