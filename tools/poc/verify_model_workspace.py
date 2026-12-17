#!/usr/bin/env python3
"""Verify model workspace auto-mode outputs from fogrescue_workbench_gui.

Usage:
    uv run python tools/poc/verify_model_workspace.py <out_dir> --screenshot <png> \
        --expect-status ready|error|not_configured [--expect-backend onnx|tflite] \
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
    parser.add_argument("--expect-backend", choices=["onnx", "tflite"], default=None)
    parser.add_argument("--expect-task", choices=["classification", "detection"],
                        default="classification")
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
          f"model workspace screenshot shape = {None if image is None else image.shape} "
          f"expected {(args.height, args.width, 3)}")
    if image is not None:
        check(float(image.mean()) > 5.0 and float(image.std()) > 10.0,
              f"model workspace screenshot is non-blank (mean={image.mean():.2f}, std={image.std():.2f})")
        unique_colors = len(np.unique(image.reshape(-1, 3), axis=0))
        check(unique_colors > 50, f"model workspace screenshot has rendered UI content ({unique_colors} colors)")

    model_path = out_dir / "model_state.json"
    check(model_path.is_file(), "model_state.json exists")
    model = json.loads(model_path.read_text(encoding="utf-8")) if model_path.is_file() else {}
    workbench_path = out_dir / "workbench_state.json"
    check(workbench_path.is_file(), "workbench_state.json exists")
    workbench = json.loads(workbench_path.read_text(encoding="utf-8")) if workbench_path.is_file() else {}
    latest_obs = workbench.get("latest_observation") or {}
    check(model.get("status") == args.expect_status,
          f"model status = {model.get('status')!r} expected {args.expect_status!r}")
    check(model.get("latest_has_observation") is True,
          "model state saw a latest delivered observation")
    check(int(model.get("latest_frame_id", -1)) == int(latest_obs.get("frame_id", -2)),
          "model state latest frame id matches workbench latest observation")
    check(int(model.get("latest_generation", -1)) == int(workbench.get("generation", -2)),
          "model state latest generation matches workbench generation")

    if args.expect_status == "ready":
        check(bool(model.get("error")) is False, "ready model has no load error")
        check(int(model.get("success_count", 0)) >= 1, "at least one real inference succeeded")
        check(int(model.get("attempt_count", 0)) >= int(model.get("success_count", 0)),
              "attempt_count >= success_count")
        check(model.get("execution") == "async_worker", "model runs via async worker service")
        check(model.get("async_busy") is False, "model async worker is idle after wait")
        check(int(model.get("replaced_count", -1)) >= 0, "model replaced_count is recorded")
        check(model.get("has_result") is True, "model has inference result")
        check(model.get("result_stale") is False, "result is fresh for latest observation frame")
        check(int(model.get("result_frame_id", -1)) == int(latest_obs.get("frame_id", -2)),
              "result frame id matches latest observation frame")
        check(int(model.get("result_frame_id", -1)) == int(model.get("latest_frame_id", -2)),
              "result frame id matches model state latest frame")
        check(int(model.get("result_generation", -1)) == int(model.get("latest_generation", -2)),
              "result generation matches latest generation")
        check(float(model.get("wall_ms", -1.0)) >= 0.0, "real wall_ms is non-negative")
        check(len(model.get("texts", [])) >= 1, "real result texts present")
        texts = " ".join(model.get("texts", []))
        check("model=" in texts, "result text contains model id")
        profile = model.get("profile") or {}
        check(bool(profile.get("id")), "profile metadata present")
        check(len(model.get("tensor_info", [])) >= 1, "tensor metadata present")
        check(bool(model.get("runtime_version")), "runtime version recorded")
        preview = model.get("preview") or {}
        check(preview.get("available") is True, "preprocessed input preview available")
        check(int(preview.get("width", -1)) == int(profile.get("input_width", -2)) and
              int(preview.get("height", -1)) == int(profile.get("input_height", -2)),
              f"preview dimensions match profile input {profile.get('input_width')}x{profile.get('input_height')}")
        if args.expect_backend == "onnx":
            check(model.get("backend") == "onnx", "backend is onnx")
            check(profile.get("task") == args.expect_task,
                  f"ONNX model task is {args.expect_task}")
            if args.expect_task == "classification":
                check(model.get("has_probabilities") is True,
                      "ONNX classification exposes probabilities")
                probabilities = model.get("probabilities", [])
                labels = profile.get("labels", [])
                check(len(probabilities) == len(labels),
                      f"probability count {len(probabilities)} matches labels {len(labels)}")
                total = sum(float(item.get("probability", 0.0)) for item in probabilities)
                check(abs(total - 1.0) < 1e-4, f"probabilities sum to 1 (got {total:.6f})")
                check("label=" in texts and "confidence=" in texts,
                      "ONNX result text contains real label and confidence")
            else:
                check(model.get("has_probabilities") is False,
                      "ONNX detection does not expose classification probabilities")
                check("task=detection" in texts, "ONNX detection result text reports task")
                detections = model.get("detections", [])
                check(isinstance(detections, list), "ONNX detection detections list present")
                for det in detections:
                    check(det.get("label") in profile.get("labels", []),
                          f"detection label {det.get('label')!r} is a profile label")
                    check(float(det.get("width_px", 0.0)) >= 0.0 and
                          float(det.get("height_px", 0.0)) >= 0.0,
                          "detection box has non-negative size")
                tensor_info = " ".join(model.get("tensor_info", []))
                check("output:" in tensor_info,
                      "ONNX tensor metadata lists inferred output shape")
        if args.expect_backend == "tflite":
            check(model.get("backend") == "tflite", "backend is tflite")
            check("task=classification" in texts, "TFLite result text reports classification task")
            check("label=" in texts, "TFLite result text contains real label")
            tensor_info = " ".join(model.get("tensor_info", []))
            check("in[" in tensor_info and "out[" in tensor_info,
                  "TFLite tensor metadata lists input and output")
        if args.expect_backend is not None:
            check(model.get("backend") == args.expect_backend,
                  f"backend matches {args.expect_backend}")
    elif args.expect_status == "error":
        check(bool(model.get("error")), "error state contains non-empty error message")
        check(model.get("has_result") is False, "error state has no successful result")
        check(int(model.get("success_count", -1)) == 0, "error state success_count == 0")
        check(int(model.get("attempt_count", -1)) == 0, "error state attempt_count == 0")
        preview = model.get("preview") or {}
        check(preview.get("available") is not True, "error state has no preview")
        if args.expect_backend is not None:
            check(model.get("backend") == args.expect_backend,
                  f"error state records backend {args.expect_backend}")
    else:
        check(model.get("configured") is False, "not configured state configured=false")
        check(model.get("has_result") is False, "not configured state has no result")
        check(int(model.get("attempt_count", -1)) == 0, "not configured state attempt_count == 0")
        check(model.get("backend") == "none", "not configured backend is none")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
