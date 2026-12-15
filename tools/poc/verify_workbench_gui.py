#!/usr/bin/env python3
"""Verify fogrescue_workbench_gui offscreen auto-mode outputs.

Usage:
    uv run --extra poc python tools/poc/verify_workbench_gui.py <out_dir> \
        --screenshot <png> [--width 1600] [--height 900] \
        [--expect-param-name NAME]... [--expect-speed VALUE]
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
    parser.add_argument("--width", type=int, default=1600)
    parser.add_argument("--height", type=int, default=900)
    parser.add_argument("--expect-param-name", action="append", default=[])
    parser.add_argument("--expect-speed", type=float, default=None)
    parser.add_argument("--expect-reset", action="store_true")
    parser.add_argument("--expect-active-algorithm-id", default=None)
    parser.add_argument("--expect-algorithm-mode", choices=["sync", "async"], default=None)
    parser.add_argument("--expect-debug-text", action="append", default=[])
    parser.add_argument("--expect-sensors", action="store_true")
    parser.add_argument("--expect-range-fog", type=float, default=None)
    parser.add_argument("--expect-target-service-ms", type=float, default=None)
    parser.add_argument("--expect-localization", action="store_true")
    parser.add_argument("--expect-dual-view", action="store_true")
    parser.add_argument("--expect-dual-view-corner", choices=["tr", "tl", "br", "bl"], default=None)
    parser.add_argument("--expect-scene-id", default="demo_fog_rescue")
    parser.add_argument("--expect-sensor-triggered", action="store_true")
    parser.add_argument("--expect-frame-store", action="store_true")
    parser.add_argument("--expect-vehicle-model", default=None)
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    screenshot_path = Path(args.screenshot)
    failures: list[str] = []

    def check(cond: bool, message: str) -> None:
        if cond:
            print(f"PASS: {message}")
        else:
            print(f"FAIL: {message}")
            failures.append(message)

    image = cv2.imread(str(screenshot_path), cv2.IMREAD_COLOR) if screenshot_path.is_file() else None
    check(image is not None and image.shape == (args.height, args.width, 3),
          f"screenshot shape = {None if image is None else image.shape} "
          f"expected {(args.height, args.width, 3)}")
    if image is not None:
        check(float(image.mean()) > 5.0 and float(image.std()) > 10.0,
              f"screenshot is non-blank (mean={image.mean():.2f}, std={image.std():.2f})")
        unique_colors = len(np.unique(image.reshape(-1, 3), axis=0))
        check(unique_colors > 50, f"screenshot has rendered UI content ({unique_colors} colors)")

    state_path = out_dir / "workbench_state.json"
    check(state_path.is_file(), "workbench_state.json exists")
    state = json.loads(state_path.read_text(encoding="utf-8")) if state_path.is_file() else {}
    check(state.get("scene_id") == args.expect_scene_id,
          f"state scene_id matches {args.expect_scene_id}")
    check(state.get("scene_status") == "experimental_not_official",
          "state scene status is experimental_not_official")
    check(state.get("algorithm_id") == "DemoVisionAlgorithm", "algorithm_id is DemoVisionAlgorithm")
    active_algorithm_id = state.get("active_algorithm_id", "DemoVisionAlgorithm")
    if args.expect_active_algorithm_id is not None:
        check(active_algorithm_id == args.expect_active_algorithm_id,
              f"active algorithm id = {active_algorithm_id!r} "
              f"expected {args.expect_active_algorithm_id!r}")
    if args.expect_algorithm_mode is not None:
        expected_mode = ("asynchronous_worker" if args.expect_algorithm_mode == "async"
                         else "deterministic_synchronous")
        check(state.get("algorithm_mode") == expected_mode,
              f"algorithm_mode = {state.get('algorithm_mode')!r} expected {expected_mode!r}")
    check(state.get("optics_calibrated") is False, "state marks optics as uncalibrated")
    check(state.get("vehicle_calibrated") is False, "state marks vehicle as uncalibrated")
    check(bool(state.get("vehicle_model_id")), "state records vehicle model id")
    if args.expect_vehicle_model is not None:
        check(state.get("vehicle_model_id") == args.expect_vehicle_model,
              f"vehicle_model_id = {state.get('vehicle_model_id')!r} "
              f"expected {args.expect_vehicle_model!r}")
    check(int(state.get("sim_time_ns", 0)) > 0, "state sim_time_ns advanced")
    check(state.get("healthy") is True, "state healthy is true")

    if args.expect_dual_view:
        display_state = state.get("display") or {}
        check(display_state.get("layout") == "dual_experimental",
              "display layout is dual_experimental")
        check(display_state.get("dual_view_enabled") is True, "dual-view enabled in state")
        check(display_state.get("dual_view_protocol") == "experimental_not_official",
              "dual-view marked experimental_not_official")
        if args.expect_dual_view_corner is not None:
            check(display_state.get("dual_view_corner") == args.expect_dual_view_corner,
                  f"dual-view corner = {args.expect_dual_view_corner}")
        latest_display = state.get("latest_display") or {}
        check(latest_display.get("dual_view_applied") is True,
              "latest_display reports dual_view_applied")
    elif args.expect_dual_view_corner is None:
        display_state = state.get("display") or {}
        check(display_state.get("layout") == "single", "display layout defaults to single")

    telemetry = state.get("telemetry", {})
    check(int(telemetry.get("delivered_observations", 0)) >= 1,
          "telemetry delivered_observations >= 1")
    check(int(telemetry.get("effective_commands", 0)) >= 1,
          "telemetry effective_commands >= 1")
    check(int(telemetry.get("algorithm_errors", -1)) == 0, "telemetry algorithm_errors == 0")
    check(telemetry.get("recorded_events", 0) == state.get("event_count", -1),
          "telemetry recorded_events matches event_count")
    if args.expect_sensor_triggered:
        check(int(telemetry.get("sensor_triggered_algorithm_steps", 0)) > 0,
              "sensor-triggered algorithm steps > 0")

    observation = state.get("latest_observation") or {}
    check(observation.get("source") == "screen_capture",
          "latest observation source is screen_capture")
    check(observation.get("width") == 720 and observation.get("height") == 540,
          "latest observation is fixed 720x540")
    check(int(observation.get("byte_size", 0)) == 720 * 540 * 3,
          "latest observation pixel buffer size matches 720x540 RGB8")
    check(int(observation.get("generation", -1)) == int(state.get("generation", -2)),
          "latest observation generation matches session generation")
    check(float(observation.get("age_ms", -1.0)) >= 0.0 and
          float(observation.get("latency_ms", -1.0)) >= 0.0,
          "latest observation age/latency are non-negative")

    debug = state.get("latest_debug_output") or {}
    target_delayed = (args.expect_target_service_ms is not None and
                      debug.get("matched") is not True)
    if target_delayed:
        # Target timing intentionally delays result delivery past the last
        # observation step, so the latest frame may have no applied result yet.
        check(int(debug.get("expected_frame_id", -1)) == int(observation.get("frame_id", -2)),
              "debug result pending for latest frame under target timing delay")
    else:
        check(debug.get("matched") is True, "debug output matched latest observation frame")
        check(int(debug.get("source_frame_id", -1)) == int(observation.get("frame_id", -2)),
              "debug output source_frame_id matches observation frame_id")
        if active_algorithm_id == "DemoVisionAlgorithm":
            check(len(debug.get("detections", [])) >= 1,
                  "algorithm produced at least one detection for overlay")
            check(any("road_center_x=" in text for text in debug.get("texts", [])),
                  "algorithm debug texts contain road_center_x")
        else:
            check(len(debug.get("texts", [])) >= 1,
                  f"active algorithm {active_algorithm_id} produced debug text")
        for needle in args.expect_debug_text:
            check(any(needle in text for text in debug.get("texts", [])),
                  f"debug texts contain {needle!r}")

    captured = state.get("latest_captured_frame") or {}
    check(captured.get("source") == "screen_capture", "latest captured frame source is screen_capture")
    check(int(captured.get("frame_id", 0)) >= 1, "latest captured frame id exists")

    if args.expect_sensors:
        sensors = state.get("sensors") or {}
        check(isinstance(sensors, dict), "sensors state object present")
        check(sensors.get("imu") is not None, "IMU sample present in state")
        check(sensors.get("encoder") is not None, "encoder sample present in state")
        check(len(sensors.get("range_sensors", [])) >= 1,
              "at least one range sensor sample present")
        entity_states = state.get("entity_states") or {}
        check(len(entity_states.get("virtual", [])) >= 1,
              "runtime virtual entity states present in snapshot")

    check("collision_events_recorded" in state, "collision event counter present in state")

    if args.expect_frame_store:
        frame_store = state.get("frame_store") or {}
        check(frame_store.get("enabled") is True, "frame store enabled in state")
        check(frame_store.get("healthy") is True, "frame store healthy in state")
        check(frame_store.get("format") == "FGFS" and frame_store.get("format_version") == 3,
              "frame store format is FGFS v3")
        check(frame_store.get("file") == "experiment.frames.bin",
              "frame store sidecar file name recorded")
        check(int(frame_store.get("frames_stored", 0)) >= 1,
              "frame store stored frames >= 1")
        check(int(frame_store.get("active_records", 0)) >= 1,
              "frame store has active records")
        check(int(frame_store.get("current_bytes", 0)) > 0,
              "frame store current bytes > 0")
        check(int(frame_store.get("frames_compressed", 0)) <=
              int(frame_store.get("frames_stored", 0)),
              "frame store compressed frame count bounded by stored frames")
        check(int(frame_store.get("frames_inter", 0)) <=
              int(frame_store.get("frames_compressed", 0)),
              "frame store inter-frame count bounded by compressed frames")
        check(frame_store.get("compression") in ("auto_frsq_inter", "auto_frsq", "raw"),
              "frame store compression mode recorded in state")
        check(int(frame_store.get("stored_payload_bytes_written", 0)) <=
              int(frame_store.get("payload_bytes_written", 0)),
              "frame store stored payload bytes <= raw payload bytes")
        sidecar = out_dir / "experiment.frames.bin"
        check(sidecar.is_file() and sidecar.stat().st_size == int(frame_store.get("current_bytes", -1)),
              "binary sidecar exists with reported byte size")
        check(not (frame_store.get("error") or ""), "frame store has no error")
        experiment_path_for_store = out_dir / "experiment.json"
        if experiment_path_for_store.is_file():
            manifest = json.loads(experiment_path_for_store.read_text(encoding="utf-8"))
            metadata_frame_store = ((manifest.get("metadata") or {}).get("recording") or {}).get(
                "frame_store") or {}
            check(metadata_frame_store.get("enabled") is True and
                  metadata_frame_store.get("format") == "FGFS" and
                  metadata_frame_store.get("format_version") == 3 and
                  metadata_frame_store.get("compression") in
                  ("auto_frsq_inter", "auto_frsq", "raw") and
                  int(metadata_frame_store.get("max_inter_frames", -1)) >= 0 and
                  metadata_frame_store.get("file") == "experiment.frames.bin",
                  "experiment manifest records FGFS v3 frame store identity")
            observations = [
                event for event in manifest.get("events", [])
                if event.get("kind") == "observation"
            ]
            check(any((event.get("payload") or {}).get("frame_store", {}).get("file") ==
                      "experiment.frames.bin" for event in observations),
                  "observation events contain frame_store references")
            check(not any("frame_pixels_base64" in (event.get("payload") or {})
                          for event in observations),
                  "frame store path does not duplicate inline base64 pixels")
        else:
            check(False, "experiment.json exists for frame store manifest check")
    check(state.get("collisions_calibrated") is False,
          "collision envelope is explicitly marked uncalibrated")
    check("latest_collision" in state, "latest_collision field present in state")

    if args.expect_range_fog is not None:
        sensors = state.get("sensors") or {}
        check(sensors.get("atmospheric_fog_enabled") is True,
              "atmospheric fog attenuation enabled in state")
        check(
            abs(float(sensors.get("atmospheric_fog_extinction_per_m", -1.0)) -
                args.expect_range_fog) < 1e-9,
            f"atmospheric fog extinction matches {args.expect_range_fog}",
        )

    if args.expect_target_service_ms is not None:
        telemetry = state.get("telemetry") or {}
        check(telemetry.get("target_timing_enabled") is True,
              "target timing service enabled in state")
        service_ns = int(telemetry.get("last_target_service_time_ns", -1))
        check(abs(service_ns / 1.0e6 - args.expect_target_service_ms) < 1e-9,
              f"target service time matches {args.expect_target_service_ms} ms")

    if args.expect_localization:
        loc = state.get("localization") or {}
        check(isinstance(loc, dict) and bool(loc), "localization state object present")
        check(loc.get("valid") is True, "localization sample is valid")
        check(state.get("localization_calibrated") is False,
              "localization is explicitly marked uncalibrated")
        import math
        check(all(math.isfinite(float(loc.get(key, "nan"))) for key in ("x_m", "y_m", "yaw_rad")),
              "localization pose values are finite")
        sim_time = int(state.get("sim_time_ns", -1))
        sample_time = int(loc.get("sample_time_ns", -1))
        source_time = int(loc.get("source_time_ns", -1))
        check(0 <= source_time <= sample_time <= sim_time,
              "localization source_time <= sample_time <= sim_time (causal)")

    command = state.get("latest_command") or {}
    check(bool(command), "latest_command exists")
    if command:
        expected_speed = float(command.get("original_speed_mps", 0.0)) + float(
            command.get("speed_noise_delta_mps", 0.0)
        )
        check(abs(float(command.get("effective_speed_mps", 0.0)) - expected_speed) < 1e-6,
              "effective speed equals original + noise delta")
        expected_steer = float(command.get("original_steering_value", 0.0)) + float(
            command.get("steering_noise_delta", 0.0)
        )
        check(abs(float(command.get("effective_steering_value", 0.0)) - expected_steer) < 1e-6,
              "effective steering equals original + delta")
        check(int(command.get("issued_time_ns", 1)) <= int(command.get("target_effective_time_ns", 0))
              <= int(command.get("actual_effective_time_ns", -1)),
              "command timing order issued <= target <= actual")

    for name in args.expect_param_name:
        check(name in state.get("applied_parameters", []),
              f"applied_parameters contains {name}")
    if args.expect_speed is not None and command:
        check(abs(float(command.get("original_speed_mps", -1.0)) - args.expect_speed) < 1e-6,
              f"latest command original speed = {args.expect_speed}")

    experiment_path = out_dir / "experiment.json"
    check(experiment_path.is_file(), "experiment.json exists")
    experiment = json.loads(experiment_path.read_text(encoding="utf-8")) if experiment_path.is_file() else {}
    check(experiment.get("schema_version") == 1, "experiment schema_version == 1")
    events = experiment.get("events", [])
    kinds = {event.get("kind") for event in events}
    for required_kind in ("session_start", "frame_submit", "observation", "debug_output",
                          "algorithm_timing", "effective_command"):
        check(required_kind in kinds, f"experiment contains {required_kind} events")
    if args.expect_param_name:
        check("parameter_change" in kinds, "experiment contains parameter_change events")
        param_events = [e for e in events if e.get("kind") == "parameter_change"]
        names = [e.get("payload", {}).get("name") for e in param_events]
        for name in args.expect_param_name:
            check(name in names, f"parameter_change event recorded for {name}")
        check(all(e.get("payload", {}).get("applied") is True for e in param_events),
              "all parameter_change events applied=true")
    if args.expect_reset:
        check("session_reset" in kinds, "experiment contains session_reset events")
        reset_events = [e for e in events if e.get("kind") == "session_reset"]
        check(len(reset_events) >= 1, "at least one session_reset recorded")
        if reset_events:
            payload = reset_events[-1].get("payload", {})
            check(payload.get("new_generation") == state.get("generation"),
                  "last session_reset new_generation matches state generation")
        check(int(state.get("generation", 0)) >= 2, "state generation incremented after reset")
        check(int(observation.get("generation", -1)) == int(state.get("generation", -2)),
              "latest observation belongs to post-reset generation")
        check(int(debug.get("generation", -1)) == int(state.get("generation", -2)),
              "latest debug output belongs to post-reset generation")
        check(int(command.get("generation", -1)) == int(state.get("generation", -2)),
              "latest command belongs to post-reset generation")

    metadata = experiment.get("metadata", {})
    expected_metadata_algorithm_id = (
        "DemoVisionAlgorithm" if active_algorithm_id == "DemoVisionAlgorithm"
        else "DynamicAlgorithm" if active_algorithm_id.startswith("plugin:")
        else "ConfiguredModelAlgorithm"
    )
    check(metadata.get("algorithm_id") == expected_metadata_algorithm_id,
          f"experiment metadata algorithm_id matches {expected_metadata_algorithm_id}")
    check(metadata.get("scenario_id") == args.expect_scene_id,
          f"experiment metadata scenario_id matches {args.expect_scene_id}")
    check(metadata.get("vehicle", {}).get("calibrated") is False,
          "experiment metadata marks vehicle uncalibrated")
    run_config = metadata.get("run_config", {})
    check("observation" in run_config and "command" in run_config,
          "experiment metadata records observation/command config")

    if args.expect_speed is not None:
        speed_events = [
            e for e in events
            if e.get("kind") == "effective_command"
            and abs(float(e.get("payload", {}).get("original_speed_mps", -1.0)) - args.expect_speed)
            < 1e-6
        ]
        check(len(speed_events) >= 1,
              f"experiment contains effective_command with original speed {args.expect_speed}")

    csv_path = out_dir / "experiment.csv"
    check(csv_path.is_file() and csv_path.stat().st_size > 0, "experiment.csv exists and non-empty")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
