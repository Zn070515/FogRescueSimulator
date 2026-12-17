#!/usr/bin/env python3
"""Verify replay workspace auto-mode outputs from fogrescue_workbench_gui.

Usage:
    uv run python tools/poc/verify_replay_workspace.py <out_dir> --screenshot <png> \
        --expect-status loaded|error|not_configured [--expect-frame] \
        [--expect-frame-store] [--expect-frame-source store|inline] \
        [--expect-generation N] [--width 1600] [--height 900]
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
    parser.add_argument("--screenshot", required=True)
    parser.add_argument("--expect-status", choices=["loaded", "error", "not_configured"], required=True)
    parser.add_argument("--expect-frame", action="store_true")
    parser.add_argument("--expect-frame-store", action="store_true")
    parser.add_argument("--expect-frame-source", choices=["store", "inline"], default=None)
    parser.add_argument("--expect-generation", type=int, default=None)
    parser.add_argument("--expect-playback-rate", type=float, default=None)
    parser.add_argument("--expect-filter-kind", type=str, default=None)
    parser.add_argument("--expect-min-matching-events", type=int, default=None)
    parser.add_argument("--expect-recorded-frames", type=int, default=None)
    parser.add_argument("--width", type=int, default=1600)
    parser.add_argument("--height", type=int, default=900)
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    failures: list[str] = []

    def check(cond: bool, message: str) -> None:
        if cond:
            print(f"PASS: {message}")
        else:
            print(f"FAIL: {message}")
            failures.append(message)

    image = cv2.imread(args.screenshot, cv2.IMREAD_COLOR)
    check(
        image is not None and image.shape == (args.height, args.width, 3),
        f"replay workspace screenshot shape = {None if image is None else image.shape} "
        f"expected {(args.height, args.width, 3)}",
    )
    if image is not None:
        check(
            float(image.mean()) > 5.0 and float(image.std()) > 10.0,
            f"replay workspace screenshot is non-blank (mean={image.mean():.2f}, "
            f"std={image.std():.2f})",
        )
        unique_colors = len(np.unique(image.reshape(-1, 3), axis=0))
        check(
            unique_colors > 50,
            f"replay workspace screenshot has rendered UI content ({unique_colors} colors)",
        )

    state_path = out_dir / "replay_state.json"
    check(state_path.is_file(), "replay_state.json exists")
    state = json.loads(state_path.read_text(encoding="utf-8")) if state_path.is_file() else {}
    check(state.get("status") == args.expect_status,
          f"replay status = {state.get('status')!r} expected {args.expect_status!r}")

    if args.expect_status == "loaded":
        check(state.get("loaded") is True, "replay loaded=true")
        check(bool(state.get("error")) is False, "loaded replay has no error")
        generations = state.get("generations") or []
        check(len(generations) >= 1, "replay has at least one generation")
        total_events = int(state.get("total_events", 0))
        check(total_events >= 1, "replay log has events")
        check(int(state.get("event_count_in_generation", 0)) >= 1,
              "selected generation has events")
        start_ns = int(state.get("start_time_ns", 0))
        end_ns = int(state.get("end_time_ns", 0))
        cursor_ns = int(state.get("cursor_time_ns", -1))
        check(start_ns <= end_ns, "start_time_ns <= end_time_ns")
        check(start_ns <= cursor_ns <= end_ns, "replay cursor stays within session time range")
        selected = state.get("selected_event")
        if int(state.get("cursor_event_count", 0)) > 0:
            check(selected is not None, "selected event present at cursor")
        if args.expect_generation is not None:
            check(int(state.get("selected_generation", -1)) == args.expect_generation,
                  f"selected_generation == {args.expect_generation}")
        if args.expect_playback_rate is not None:
            rate = float(state.get("playback_rate", -1.0))
            check(abs(rate - args.expect_playback_rate) < 1e-9,
                  f"playback_rate = {rate} expected {args.expect_playback_rate}")
        if args.expect_filter_kind is not None:
            check(state.get("event_kind_filter") == args.expect_filter_kind,
                  f"event_kind_filter = {state.get('event_kind_filter')!r} "
                  f"expected {args.expect_filter_kind!r}")
        if args.expect_min_matching_events is not None:
            matching = int(state.get("matching_event_count", 0))
            check(matching >= args.expect_min_matching_events,
                  f"matching_event_count {matching} >= {args.expect_min_matching_events}")
        if args.expect_recorded_frames is not None:
            recorded = int(state.get("recorded_frame_events", -1))
            check(recorded == args.expect_recorded_frames,
                  f"recorded_frame_events = {recorded} expected {args.expect_recorded_frames}")
            step_index = int(state.get("frame_step_index", -1))
            check(0 <= step_index <= recorded,
                  f"frame_step_index {step_index} within [0, {recorded}]")
        check(isinstance(state.get("event_kinds", None), list),
              "event_kinds list recorded in replay state")
        metadata_lines = state.get("metadata_lines") or []
        check(len(metadata_lines) >= 6, "manifest metadata lines present")
        frame = state.get("frame") or {}
        if args.expect_frame_store:
            frame_store = state.get("frame_store") or {}
            check(frame_store.get("loaded") is True,
                  "replay loaded binary FGFS frame store sidecar")
            check(int(frame_store.get("records", 0)) >= 1,
                  "frame store sidecar has indexed records")
            check(bool(frame_store.get("file")), "replay records frame store file name")
            check(not (frame_store.get("error") or ""), "frame store sidecar loaded without error")
        if args.expect_frame_source is not None:
            expected_source = args.expect_frame_source == "store"
            check(frame.get("from_frame_store") is expected_source,
                  f"replay frame source is {args.expect_frame_source}")
        if args.expect_frame:
            check(state.get("has_frame") is True, "replay decoded recorded observation frame")
            check(int(frame.get("width", 0)) > 0 and int(frame.get("height", 0)) > 0,
                  "decoded frame has positive dimensions")
            check(int(state.get("frames_with_pixels", 0)) >= 1,
                  "log contains observation frames with recorded pixels")
        check(state.get("playing") is False, "auto replay ends paused")
    elif args.expect_status == "error":
        check(state.get("loaded") is False, "error replay loaded=false")
        check(bool(state.get("error")), "error state contains non-empty error message")
    else:
        check(state.get("configured") is False, "not configured replay configured=false")
        check(state.get("loaded") is False, "not configured replay loaded=false")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
