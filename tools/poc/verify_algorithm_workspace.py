#!/usr/bin/env python3
"""Verify algorithm workspace auto-mode outputs from fogrescue_workbench_gui.

Usage:
    uv run python tools/poc/verify_algorithm_workspace.py <out_dir> --screenshot <png> \
        --expect-status ready|error|not_configured [--expect-plugin-text TEXT] \
        [--expect-speed F] [--expect-steering-kind KIND] [--expect-steering-value F] \
        [--width 1600] [--height 900]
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
    parser.add_argument("--expect-status", choices=["ready", "error", "not_configured"], required=True)
    parser.add_argument("--expect-plugin-text", default=None)
    parser.add_argument("--expect-speed", type=float, default=None)
    parser.add_argument("--expect-steering-kind", default=None)
    parser.add_argument("--expect-steering-value", type=float, default=None)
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
    check(image is not None and image.shape == (args.height, args.width, 3),
          f"algorithm workspace screenshot shape = {None if image is None else image.shape} "
          f"expected {(args.height, args.width, 3)}")
    if image is not None:
        check(float(image.mean()) > 5.0 and float(image.std()) > 10.0,
              f"algorithm workspace screenshot is non-blank (mean={image.mean():.2f}, std={image.std():.2f})")
        unique_colors = len(np.unique(image.reshape(-1, 3), axis=0))
        check(unique_colors > 50, f"algorithm workspace screenshot has rendered UI content ({unique_colors} colors)")

    state_path = out_dir / "algorithm_state.json"
    check(state_path.is_file(), "algorithm_state.json exists")
    state = json.loads(state_path.read_text(encoding="utf-8")) if state_path.is_file() else {}
    workbench_path = out_dir / "workbench_state.json"
    check(workbench_path.is_file(), "workbench_state.json exists")
    workbench = json.loads(workbench_path.read_text(encoding="utf-8")) if workbench_path.is_file() else {}
    latest_obs = workbench.get("latest_observation") or {}
    check(state.get("abi_version") == 2,
          "algorithm state reports C ABI v2 (v1 compatible)")
    check(set(state.get("abi_versions_supported", [])) == {1, 2},
          "algorithm state reports supported ABI versions [1, 2]")
    check(state.get("status") == args.expect_status,
          f"algorithm status = {state.get('status')!r} expected {args.expect_status!r}")
    check(state.get("latest_has_observation") is True,
          "algorithm state saw a latest delivered observation")
    check(int(state.get("latest_frame_id", -1)) == int(latest_obs.get("frame_id", -2)),
          "algorithm state latest frame id matches workbench latest observation")
    check(int(state.get("latest_generation", -1)) == int(workbench.get("generation", -2)),
          "algorithm state latest generation matches workbench generation")

    if args.expect_status == "ready":
        check(bool(state.get("error")) is False, "ready algorithm has no load error")
        check(bool(state.get("reload_error")) is False, "ready algorithm has no reload error")
        check(int(state.get("reload_count", 0)) >= 1, "plugin was loaded/reloaded")
        check(int(state.get("success_count", 0)) >= 1, "at least one real plugin run succeeded")
        check(int(state.get("attempt_count", 0)) >= int(state.get("success_count", 0)),
              "attempt_count >= success_count")
        check(state.get("execution") == "async_worker", "algorithm runs via async worker service")
        check(state.get("async_busy") is False, "algorithm async worker is idle after wait")
        check(int(state.get("replaced_count", -1)) >= 0, "algorithm replaced_count is recorded")
        check(state.get("has_result") is True, "algorithm has plugin result")
        check(state.get("result_stale") is False, "result is fresh for latest observation frame")
        check(int(state.get("result_frame_id", -1)) == int(latest_obs.get("frame_id", -2)),
              "result frame id matches latest observation frame")
        check(int(state.get("result_frame_id", -1)) == int(state.get("latest_frame_id", -2)),
              "result frame id matches algorithm state latest frame")
        check(int(state.get("result_generation", -1)) == int(state.get("latest_generation", -2)),
              "result generation matches latest generation")
        check(float(state.get("wall_ms", -1.0)) >= 0.0, "real wall_ms is non-negative")
        check(len(state.get("texts", [])) >= 1, "plugin debug texts present")
        texts = " ".join(state.get("texts", []))
        if args.expect_plugin_text:
            check(args.expect_plugin_text in texts,
                  f"plugin text contains {args.expect_plugin_text!r} (got {texts!r})")
        if args.expect_speed is not None:
            command = state.get("command") or {}
            check(state.get("has_command") is True, "plugin emitted a command")
            check(abs(float(command.get("speed_mps", -1.0)) - args.expect_speed) < 1e-6,
                  f"command speed matches {args.expect_speed} (got {command.get('speed_mps')})")
        if args.expect_steering_kind is not None:
            command = state.get("command") or {}
            check(command.get("steering_kind") == args.expect_steering_kind,
                  f"command steering kind matches {args.expect_steering_kind}")
        if args.expect_steering_value is not None:
            command = state.get("command") or {}
            check(abs(float(command.get("steering_value", 1e9)) - args.expect_steering_value) < 1e-6,
                  f"command steering value matches {args.expect_steering_value}")
    elif args.expect_status == "error":
        check(bool(state.get("error")), "error state contains non-empty error message")
        check(state.get("has_result") is False, "error state has no plugin result")
        check(int(state.get("success_count", -1)) == 0, "error state success_count == 0")
        check(int(state.get("attempt_count", -1)) == 0, "error state attempt_count == 0")
    else:
        check(state.get("configured") is False, "not configured state configured=false")
        check(state.get("has_result") is False, "not configured state has no result")
        check(int(state.get("attempt_count", -1)) == 0, "not configured state attempt_count == 0")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
