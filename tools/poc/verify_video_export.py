#!/usr/bin/env python3
"""Verify fogrescue_video_export outputs (standalone HTML preview + MP4 + poster).

Usage:
    uv run --extra poc python tools/poc/verify_video_export.py <out_dir> \
        [--require-mp4] [--expect-frames N] [--expect-fps F] [--expect-title TEXT]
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
    parser.add_argument("--require-mp4", action="store_true")
    parser.add_argument("--expect-frames", type=int, default=None)
    parser.add_argument("--expect-fps", type=float, default=None)
    parser.add_argument("--expect-title", type=str, default=None)
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    failures = 0

    def check(condition: bool, message: str) -> None:
        nonlocal failures
        if condition:
            print(f"PASS: {message}")
        else:
            failures += 1
            print(f"FAIL: {message}")

    meta_path = out_dir / "video_export.json"
    check(meta_path.is_file(), "video_export.json exists")
    if not meta_path.is_file():
        print(f"RESULT: FAIL ({failures} failing checks)")
        return 1
    meta = json.loads(meta_path.read_text(encoding="utf-8"))
    check(meta.get("tool") == "fogrescue_video_export", "summary identifies video exporter")
    check(meta.get("schema_version") == 1, "summary schema version is 1")

    frame_count = int(meta.get("frame_count", 0))
    width = int(meta.get("width", 0))
    height = int(meta.get("height", 0))
    fps = float(meta.get("fps", 0.0))
    check(frame_count >= 1, "exported frame count >= 1")
    check(width > 0 and height > 0, "exported dimensions are positive")
    check(fps > 0.0, "fps is positive")
    if args.expect_frames is not None:
        check(frame_count == args.expect_frames,
              f"exported frame count matches expected {args.expect_frames}")
    if args.expect_fps is not None:
        check(abs(fps - args.expect_fps) < 0.05,
              f"fps matches expected {args.expect_fps}")
    if args.expect_title is not None:
        check(meta.get("title") == args.expect_title,
              f"title matches expected {args.expect_title}")

    poster_path = out_dir / str(meta.get("poster_file", "poster.png"))
    check(poster_path.is_file(), "poster.png exists")
    poster = cv2.imread(str(poster_path)) if poster_path.is_file() else None
    check(poster is not None, "poster.png decodes as an image")
    if poster is not None:
        check(poster.shape[1] == width and poster.shape[0] == height,
              "poster dimensions match exported frame size")
        check(float(poster.std()) > 0.0, "poster image is non-blank")

    html_path = out_dir / str(meta.get("html_file", "preview.html"))
    check(html_path.is_file(), "preview.html exists")
    if html_path.is_file():
        html = html_path.read_text(encoding="utf-8")
        html_frames = int(meta.get("html_frames", 0))
        check(html_frames >= 1, "HTML embeds at least one frame")
        check(html.count("data:image/png;base64,") == html_frames,
              "HTML embeds expected number of PNG frames")
        check("const frames=[" in html and "const fps=" in html,
              "HTML contains player data script")
        check('id="frame"' in html and 'id="play"' in html and 'id="seek"' in html and
              'id="prev"' in html and 'id="next"' in html and 'id="loop"' in html,
              "HTML contains image, play/pause, seek, frame-step and loop controls")
        check("requestAnimationFrame" in html and "keydown" in html,
              "HTML implements animation loop and keyboard controls")
        check(f"const totalFrames={frame_count};" in html,
              "HTML total frame count matches summary")
        check(html_path.stat().st_size == int(meta.get("html_bytes", -1)),
              "HTML file size matches summary")
        check(len(meta.get("title", "")) == 0 or meta["title"].split("<")[0] in html,
              "HTML contains exported title text")

    mp4_written = bool(meta.get("mp4_written", False))
    mp4_path = out_dir / str(meta.get("mp4_file", "video.mp4"))
    if args.require_mp4:
        check(mp4_written, "summary reports MP4 written")
    if mp4_written:
        check(mp4_path.is_file() and mp4_path.stat().st_size > 0, "video.mp4 exists and is non-empty")
        if mp4_path.is_file():
            cap = cv2.VideoCapture(str(mp4_path))
            decoded_frames = []
            while cap.isOpened():
                ok, frame = cap.read()
                if not ok:
                    break
                decoded_frames.append(frame)
            cap.release()
            check(len(decoded_frames) == frame_count,
                  f"MP4 decodes all {frame_count} frames")
            mp4_width = int(meta.get("mp4_width", width))
            mp4_height = int(meta.get("mp4_height", height))
            if decoded_frames:
                check(decoded_frames[0].shape[1] == mp4_width and
                      decoded_frames[0].shape[0] == mp4_height,
                      "MP4 decoded frame dimensions match summary")
                check(float(decoded_frames[0].std()) > 0.0, "MP4 first frame is non-blank")
                if poster is not None and poster.shape[0] <= mp4_height and poster.shape[1] <= mp4_width:
                    reference = poster[:mp4_height, :mp4_width].astype(np.float32)
                    actual = decoded_frames[0][:poster.shape[0], :poster.shape[1]].astype(np.float32)
                    reference = reference[:actual.shape[0], :actual.shape[1]]
                    mad = float(np.mean(np.abs(reference - actual)))
                    check(mad < 20.0, f"MP4 first frame approximates poster.png (MAD={mad:.2f})")
    else:
        if args.require_mp4:
            check(False, "MP4 was required but not written")
        else:
            print("SKIP: MP4 not written (ffmpeg unavailable or --no-mp4); HTML preview still valid")

    if failures == 0:
        print("RESULT: PASS")
        return 0
    print(f"RESULT: FAIL ({failures} failing checks)")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
