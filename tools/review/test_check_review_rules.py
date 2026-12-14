#!/usr/bin/env python3
"""Self-tests for the review architecture gate (stdlib unittest)."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

from check_review_rules import (
    Finding,
    ReviewContext,
    allow_reason,
    check_ci_workflow_policy,
    check_model_numeric_safety,
    check_scene_world_membership,
)


def write(root: Path, relative: str, text: str) -> None:
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


class ReviewRuleTests(unittest.TestCase):
    def test_scene_world_membership_detects_bad_layer_and_collidable(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                "config/scenes/bad.json",
                json.dumps(
                    {
                        "schema_version": 1,
                        "id": "bad",
                        "entities": [
                            {
                                "id": "road",
                                "kind": "road",
                                "layer": "physical",
                                "collidable": True,
                            },
                            {
                                "id": "qr",
                                "kind": "qr_marker",
                                "layer": "virtual",
                                "collidable": True,
                            },
                        ],
                    }
                ),
            )
            findings = check_scene_world_membership(ReviewContext(root))
            messages = " | ".join(item.message for item in findings)
            self.assertIn("kind 'road' must belong to layer 'virtual'", messages)
            self.assertIn("physical collidable=true", messages)
            self.assertIn("qr_marker requires label", messages)

    def test_scene_world_membership_accepts_correct_world_assignment(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                "config/scenes/good.json",
                json.dumps(
                    {
                        "schema_version": 1,
                        "id": "good",
                        "entities": [
                            {"id": "road", "kind": "road", "layer": "virtual"},
                            {
                                "id": "qr",
                                "kind": "qr_marker",
                                "layer": "virtual",
                                "label": "ES1-142-B-P4",
                            },
                            {
                                "id": "barrel",
                                "kind": "real_obstacle",
                                "layer": "physical",
                                "collidable": True,
                            },
                        ],
                    }
                ),
            )
            self.assertEqual(check_scene_world_membership(ReviewContext(root)), [])

    def test_model_numeric_rule_flags_unclamped_round_and_missing_guards(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                "src/algorithms/tflite_model_algorithm.cpp",
                "void f(double scaled) { auto q = std::llround(scaled); }\n",
            )
            write(root, "src/core/detection.cpp", "void decode() {}\n")
            findings = check_model_numeric_safety(ReviewContext(root))
            messages = " | ".join(item.message for item in findings)
            self.assertIn("int8 quantization must clamp", messages)
            self.assertIn("non-finite classification logits", messages)
            self.assertIn("YOLO decode must reject non-finite", messages)

    def test_ci_workflow_rule_flags_unpinned_and_missing_timeout(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                ".github/workflows/ci.yml",
                "name: CI\non:\n  push:\npermissions:\n  contents: read\n"
                "concurrency:\n  group: ci-${{ github.workflow }}-${{ github.ref }}\n"
                "jobs:\n  build:\n    runs-on: ubuntu-latest\n    steps:\n"
                "      - uses: actions/checkout@v5\n",
            )
            findings = check_ci_workflow_policy(ReviewContext(root))
            messages = " | ".join(item.message for item in findings)
            self.assertIn("pinned to a full 40-char SHA", messages)
            self.assertIn("must set timeout-minutes", messages)
            self.assertIn("workflow_call", messages)
            self.assertIn("review architecture gate", messages)

    def test_allow_annotation_requires_rule_and_non_empty_reason(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                "src/example.cpp",
                "// fogre-review: allow RA-008: inspected adapter\nint value = 1;\n",
            )
            item = Finding("RA-008", "src/example.cpp", "message", 2)
            context = ReviewContext(root)
            self.assertEqual(allow_reason(context, item, "RA-008"), "inspected adapter")
            self.assertIsNone(allow_reason(context, item, "RA-003"))
            write(
                root,
                "src/example.cpp",
                "// fogre-review: allow RA-008:   \nint value = 1;\n",
            )
            self.assertIsNone(allow_reason(ReviewContext(root), item, "RA-008"))


if __name__ == "__main__":
    unittest.main()
