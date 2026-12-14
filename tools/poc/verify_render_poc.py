#!/usr/bin/env python3
"""Verify W2 render PoC outputs with OpenCV.

Usage:
    uv run --extra poc python tools/poc/verify_render_poc.py <out_dir_a> [<out_dir_b>]

Checks fixed 720x540 output, different multi-view frames, QR decoding from the
real rendered image, debug-overlay isolation (observation frames contain no
magenta projection marker), and (when a second directory rendered with a
different hidden window size is given) pixel-identical offscreen results.
"""

from __future__ import annotations

import hashlib
import sys
from pathlib import Path

import cv2
import numpy as np

WIDTH = 720
HEIGHT = 540
EXPECTED_PAYLOAD = "ES1-142-B-P4"


def magenta_mask(image: np.ndarray) -> np.ndarray:
    bgr = image.astype(np.int32)
    return (bgr[:, :, 2] > 180) & (bgr[:, :, 0] > 180) & (bgr[:, :, 1] < 90)


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    out_a = Path(sys.argv[1])
    out_b = Path(sys.argv[2]) if len(sys.argv) >= 3 else None

    failures: list[str] = []

    def check(cond: bool, message: str) -> None:
        if cond:
            print(f"PASS: {message}")
        else:
            print(f"FAIL: {message}")
            failures.append(message)

    front = cv2.imread(str(out_a / "front.png"), cv2.IMREAD_COLOR)
    side = cv2.imread(str(out_a / "side.png"), cv2.IMREAD_COLOR)
    debug = cv2.imread(str(out_a / "front_debug.png"), cv2.IMREAD_COLOR)
    check(front is not None and front.shape == (HEIGHT, WIDTH, 3),
          f"front.png is {WIDTH}x{HEIGHT} BGR (got {None if front is None else front.shape})")
    check(side is not None and side.shape == (HEIGHT, WIDTH, 3),
          f"side.png is {WIDTH}x{HEIGHT} BGR (got {None if side is None else side.shape})")
    check(debug is not None and debug.shape == (HEIGHT, WIDTH, 3),
          f"front_debug.png is {WIDTH}x{HEIGHT} BGR (got {None if debug is None else debug.shape})")

    if front is not None and side is not None:
        diff = float(np.mean(np.abs(front.astype(np.float32) - side.astype(np.float32))))
        check(diff > 5.0, f"front/side multi-view images differ (mean_abs_diff={diff:.2f})")

        front_marker_pixels = int(np.count_nonzero(magenta_mask(front)))
        side_marker_pixels = int(np.count_nonzero(magenta_mask(side)))
        check(front_marker_pixels == 0,
              f"observation front.png contains no debug marker (pixels={front_marker_pixels})")
        check(side_marker_pixels == 0,
              f"observation side.png contains no debug marker (pixels={side_marker_pixels})")

    if debug is not None:
        ys, xs = np.nonzero(magenta_mask(debug))
        check(len(xs) > 0, "debug-only front_debug.png contains projection marker")
        if len(xs) > 0:
            print(f"INFO: debug marker pixels={len(xs)} centroid=({xs.mean():.2f},{ys.mean():.2f})")

    if front is not None:
        detector = cv2.QRCodeDetector()
        decoded, _points, _straight = detector.detectAndDecode(front)
        check(decoded == EXPECTED_PAYLOAD, f"QR decoded from rendered front.png = {decoded!r}")

        b, g, r = (int(v) for v in front[0, 0])
        check(b > r and b > 100, f"front background pixel is blue-dominant (BGR={b},{g},{r})")

    if out_b is not None:
        front_b = cv2.imread(str(out_b / "front.png"), cv2.IMREAD_COLOR)
        side_b = cv2.imread(str(out_b / "side.png"), cv2.IMREAD_COLOR)
        debug_b = cv2.imread(str(out_b / "front_debug.png"), cv2.IMREAD_COLOR)
        check(front_b is not None and front_b.shape == (HEIGHT, WIDTH, 3),
              "window-size variant front.png shape")
        if front is not None and front_b is not None:
            max_diff = int(np.max(np.abs(front.astype(np.int32) - front_b.astype(np.int32))))
            check(max_diff == 0,
                  f"offscreen front output independent of window size (max_pixel_diff={max_diff})")
            print("INFO: front sha256 A=",
                  hashlib.sha256(front.tobytes()).hexdigest()[:16],
                  "B=", hashlib.sha256(front_b.tobytes()).hexdigest()[:16])
        if side is not None and side_b is not None:
            max_diff_side = int(np.max(np.abs(side.astype(np.int32) - side_b.astype(np.int32))))
            check(max_diff_side == 0,
                  f"offscreen side output independent of window size (max_pixel_diff={max_diff_side})")
        if debug is not None and debug_b is not None:
            max_diff_debug = int(np.max(np.abs(debug.astype(np.int32) - debug_b.astype(np.int32))))
            check(max_diff_debug == 0,
                  f"offscreen debug pass independent of window size (max_pixel_diff={max_diff_debug})")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
