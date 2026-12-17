#!/usr/bin/env python3
"""Verify scene workspace auto-mode outputs from fogrescue_workbench_gui.

Usage:
    uv run --extra poc python tools/poc/verify_scene_workspace.py <out_dir> \
        --screenshot <png> --expect-status loaded|error|not_configured \
        [--expect-dirty] [--expect-saved] [--expect-entity-count N] \
        [--expect-save-count N] [--expect-selected-id ID] \
        [--expect-entity-id ID] [--expect-absent-entity-id ID] \
        [--expect-undo-depth N] [--expect-redo-depth N] \
        [--expect-layout-warning-count N] \
        [--saved-scene <edited_scene.json>] [--width 1600] [--height 900]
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
    parser.add_argument("--expect-status", choices=["loaded", "error", "not_configured"],
                        required=True)
    parser.add_argument("--expect-dirty", action="store_true")
    parser.add_argument("--expect-saved", action="store_true")
    parser.add_argument("--expect-entity-count", type=int, default=None)
    parser.add_argument("--expect-save-count", type=int, default=None)
    parser.add_argument("--expect-selected-id", type=str, default=None)
    parser.add_argument("--expect-entity-id", action="append", default=[])
    parser.add_argument("--expect-absent-entity-id", action="append", default=[])
    parser.add_argument("--expect-undo-depth", type=int, default=None)
    parser.add_argument("--expect-redo-depth", type=int, default=None)
    parser.add_argument("--expect-layout-warning-count", type=int, default=None)
    parser.add_argument("--saved-scene", type=str, default=None)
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
          f"scene workspace screenshot shape = {None if image is None else image.shape} "
          f"expected {(args.height, args.width, 3)}")
    if image is not None:
        check(float(image.mean()) > 5.0 and float(image.std()) > 10.0,
              f"scene workspace screenshot is non-blank (mean={image.mean():.2f}, "
              f"std={image.std():.2f})")
        unique_colors = len(np.unique(image.reshape(-1, 3), axis=0))
        check(unique_colors > 50,
              f"scene workspace screenshot has rendered UI content ({unique_colors} colors)")

    state_path = out_dir / "scene_state.json"
    check(state_path.is_file(), "scene_state.json exists")
    state = json.loads(state_path.read_text(encoding="utf-8")) if state_path.is_file() else {}
    check(state.get("status") == args.expect_status,
          f"scene status = {state.get('status')!r} expected {args.expect_status!r}")

    if args.expect_status == "loaded":
        check(state.get("loaded") is True, "scene loaded=true")
        check(bool(state.get("error")) is False, "loaded scene has no load error")
        check(state.get("validation_state") == "valid", "scene validation_state is valid")
        check(state.get("validation_ok") is True, "scene validation_ok=true")
        entities = state.get("entities") or []
        check(len(entities) >= 1, "scene has entities")
        if args.expect_entity_count is not None:
            check(int(state.get("entity_count", -1)) == args.expect_entity_count,
                  f"entity_count == {args.expect_entity_count}")
            check(len(entities) == args.expect_entity_count,
                  f"entities list length == {args.expect_entity_count}")
        entity_ids = {item.get("id") for item in entities if isinstance(item, dict)}
        for expected_id in args.expect_entity_id:
            check(expected_id in entity_ids,
                  f"entity id {expected_id!r} present in scene state")
        for absent_id in args.expect_absent_entity_id:
            check(absent_id not in entity_ids,
                  f"entity id {absent_id!r} absent from scene state")
        selected = state.get("selected_entity")
        check(isinstance(selected, dict), "selected_entity present")
        if args.expect_selected_id is not None and isinstance(selected, dict):
            check(selected.get("id") == args.expect_selected_id,
                  f"selected entity id == {args.expect_selected_id}")
        if args.expect_dirty:
            check(state.get("dirty") is True, "scene dirty=true")
            check(int(state.get("edit_count", 0)) >= 1, "scene edit_count >= 1")
        if args.expect_undo_depth is not None:
            check(int(state.get("undo_depth", -1)) == args.expect_undo_depth,
                  f"scene undo_depth == {args.expect_undo_depth}")
        if args.expect_redo_depth is not None:
            check(int(state.get("redo_depth", -1)) == args.expect_redo_depth,
                  f"scene redo_depth == {args.expect_redo_depth}")
        if args.expect_layout_warning_count is not None:
            check(int(state.get("layout_warning_count", -1)) ==
                  args.expect_layout_warning_count,
                  f"scene layout_warning_count == {args.expect_layout_warning_count}")
        if args.expect_saved:
            check(state.get("saved") is True, "scene saved=true")
            check(not (state.get("save_error") or ""), "scene save_error is empty")
            if args.expect_save_count is not None:
                check(int(state.get("save_count", -1)) == args.expect_save_count,
                      f"save_count == {args.expect_save_count}")
        if args.saved_scene is not None:
            saved_path = Path(args.saved_scene)
            check(saved_path.is_file(), "saved edited scene JSON exists")
            if saved_path.is_file() and isinstance(selected, dict):
                saved = json.loads(saved_path.read_text(encoding="utf-8"))
                check(saved.get("schema_version") == 1, "saved scene schema_version == 1")
                check(saved.get("id") == state.get("scene_id"), "saved scene id matches state")
                check(bool(saved.get("status")), "saved scene has status")
                arena = saved.get("arena") or {}
                state_arena = state.get("arena") or {}
                check(abs(float(arena.get("width_m", -1)) -
                          float(state_arena.get("width_m", -2))) < 1e-9 and
                      abs(float(arena.get("height_m", -1)) -
                          float(state_arena.get("height_m", -2))) < 1e-9,
                      "saved arena dimensions match scene state")
                saved_entities = saved.get("entities") or []
                check(len(saved_entities) == len(entities),
                      "saved scene entity count matches state")
                by_id = {item.get("id"): item for item in saved_entities}
                for expected_id in args.expect_entity_id:
                    check(expected_id in by_id,
                          f"entity id {expected_id!r} present in saved scene")
                for absent_id in args.expect_absent_entity_id:
                    check(absent_id not in by_id,
                          f"entity id {absent_id!r} absent from saved scene")
                check(selected.get("id") in by_id,
                      "selected entity present in saved scene")
                if selected.get("id") in by_id:
                    saved_entity = by_id[selected.get("id")]
                    position = saved_entity.get("position_m") or [0.0, 0.0, 0.0]
                    extent = saved_entity.get("extent_m") or [0.0, 0.0, 0.0]
                    check(abs(float(position[0]) - float(selected.get("x_m", 1e9))) < 1e-9 and
                          abs(float(position[1]) - float(selected.get("y_m", 1e9))) < 1e-9 and
                          abs(float(position[2]) - float(selected.get("z_m", 1e9))) < 1e-9,
                          "saved selected entity position matches state")
                    check(abs(float(extent[0]) - float(selected.get("extent_x_m", -1))) < 1e-9 and
                          abs(float(extent[1]) - float(selected.get("extent_y_m", -1))) < 1e-9 and
                          abs(float(extent[2]) - float(selected.get("extent_z_m", -1))) < 1e-9,
                          "saved selected entity extent matches state")
                    check(saved_entity.get("visible") == selected.get("visible") and
                          saved_entity.get("collidable") == selected.get("collidable") and
                          saved_entity.get("virtual_collidable") ==
                          selected.get("virtual_collidable"),
                          "saved selected entity flags match state")
    elif args.expect_status == "error":
        check(state.get("loaded") is False, "error scene loaded=false")
        check(bool(state.get("error")), "error state contains non-empty error message")
    else:
        check(state.get("configured") is False, "not configured scene configured=false")
        check(state.get("loaded") is False, "not configured scene loaded=false")

    print("RESULT:", "PASS" if not failures else f"FAIL ({len(failures)} checks)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
