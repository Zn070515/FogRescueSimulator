#!/usr/bin/env python3
"""Verify stage demo outputs from fogrescue_render_stage_demo.

Usage:
    uv run --extra poc python tools/poc/verify_render_stage.py <out_dir> [--expect-qr-obscured]
"""

from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

import cv2
import numpy as np

EXPECTED_VIEW_SIZES = {
    "developer.png": (720, 540),
    "referee.png": (720, 540),
    "competition_display.png": (960, 720),
    "vehicle_camera.png": (720, 540),
    "capture_camera.png": (720, 540),
}


def decode_qr_labels(image: np.ndarray, target_count: int = 1) -> list[str]:
    detector = cv2.QRCodeDetector()
    labels: list[str] = []

    def add(text: str) -> None:
        if text and text not in labels:
            labels.append(text)

    if hasattr(detector, "detectAndDecodeMulti"):
        ok, decoded, _points, _straight = detector.detectAndDecodeMulti(image)
        if ok:
            for text in decoded:
                add(text)
    decoded_single, _points, _straight = detector.detectAndDecode(image)
    add(decoded_single)
    if len(labels) < target_count:
        # OpenCV's multi-detector misses multiple codes in one frame; scan
        # dense overlapping windows so each real QR board is decoded individually.
        height, width = image.shape[:2]
        step = 20
        for win in (120, 160, 200):
            if win > height or win > width:
                continue
            for y in range(0, height - win + 1, step):
                for x in range(0, width - win + 1, step):
                    text, _p, _s = detector.detectAndDecode(image[y:y + win, x:x + win])
                    add(text)
                    if len(labels) >= target_count:
                        return labels
    return labels


def main() -> int:
    args = [arg for arg in sys.argv[1:] if not arg.startswith("--")]
    flags = {arg for arg in sys.argv[1:] if arg.startswith("--")}
    expect_obscured = "--expect-qr-obscured" in flags
    expect_tear = "--expect-tear" in flags
    if len(args) < 1:
        print(__doc__, file=sys.stderr)
        return 2
    out_dir = Path(args[0])
    failures: list[str] = []

    def check(cond: bool, message: str) -> None:
        if cond:
            print(f"PASS: {message}")
        else:
            print(f"FAIL: {message}")
            failures.append(message)

    images: dict[str, np.ndarray] = {}
    for name, (width, height) in EXPECTED_VIEW_SIZES.items():
        path = out_dir / name
        check(path.is_file(), f"{name} exists")
        image = cv2.imread(str(path), cv2.IMREAD_COLOR) if path.is_file() else None
        check(image is not None and image.shape == (height, width, 3),
              f"{name} shape = {None if image is None else image.shape} expected {(height, width, 3)}")
        if image is not None:
            images[name] = image

    metadata_path = out_dir / "render_metadata.json"
    check(metadata_path.is_file(), "render_metadata.json exists")
    metadata = json.loads(metadata_path.read_text(encoding="utf-8")) if metadata_path.is_file() else {}
    check(metadata.get("optics_calibrated") is False,
          "metadata marks optics as uncalibrated")
    capture = metadata.get("capture", {})
    check(capture.get("source") == "screen_capture",
          "capture source is screen_capture")
    if expect_tear:
        tear_row = int(capture.get("expected_tear_row", 0))
        capture_image = images.get("capture_camera.png")
        if capture_image is not None and 0 < tear_row < capture_image.shape[0]:
            diffs = np.mean(np.abs(np.diff(capture_image.astype(np.int16), axis=0)), axis=(1, 2))
            boundary = float(diffs[tear_row - 1])
            others = np.delete(diffs, tear_row - 1)
            baseline = float(np.median(others)) + 1e-6
            check(boundary > baseline * 3.0,
                  f"rolling-shutter tear at row {tear_row} is visible "
                  f"(boundary diff={boundary:.2f}, median={baseline:.2f})")
        else:
            check(False, f"unable to inspect tear row {tear_row}")
    else:
        check(not capture.get("tear_demo", False), "tear demo disabled by default")
    views = {item.get("name"): item for item in metadata.get("views", [])}
    check(views.get("developer", {}).get("debug_overlay") is True,
          "developer view carries debug overlay flag")
    check(views.get("referee", {}).get("debug_overlay") is False,
          "referee view has no debug overlay flag")
    check(views.get("developer", {}).get("algorithm_input_allowed") is False,
          "developer view is not algorithm input")
    check(views.get("referee", {}).get("algorithm_input_allowed") is False,
          "referee view is not algorithm input")
    check(views.get("vehicle_camera", {}).get("algorithm_input_allowed") is True,
          "vehicle camera view is algorithm input")
    check(views.get("competition_display", {}).get("width") == 960,
          "competition display uses fixed display width 960")

    unique_hashes = {
        name: hashlib.sha256(image.tobytes()).hexdigest()
        for name, image in images.items()
    }
    if len(unique_hashes) == len(EXPECTED_VIEW_SIZES):
        check(len(set(unique_hashes.values())) == len(unique_hashes),
              "all stage views are pixel-distinct")
    check(unique_hashes.get("vehicle_camera.png") != unique_hashes.get("capture_camera.png"),
          "screen-captured frame differs from direct vehicle camera view")

    qr_labels = metadata.get("qr_labels", [])
    if qr_labels and "vehicle_camera.png" in images and "capture_camera.png" in images:
        direct_decoded = decode_qr_labels(images["vehicle_camera.png"], len(qr_labels))
        capture_decoded = decode_qr_labels(images["capture_camera.png"], len(qr_labels))
        if expect_obscured:
            check(not direct_decoded,
                  f"fog obscures QR in vehicle_camera.png (decoded={direct_decoded})")
            check(not capture_decoded,
                  f"fog obscures QR in capture_camera.png (decoded={capture_decoded})")
        else:
            check(set(qr_labels).issubset(set(direct_decoded)),
                  f"QR labels decoded from vehicle_camera.png = {direct_decoded}, expected {qr_labels}")
            check(set(qr_labels).issubset(set(capture_decoded)),
                  f"QR labels decoded from capture_camera.png = {capture_decoded}, expected {qr_labels}")
    else:
        print("SKIP: no QR labels in scene")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
