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
    check_audit_invariants,
    check_ci_test_gates,
    check_ci_workflow_policy,
    check_model_numeric_safety,
    check_scene_world_membership,
    check_workflow_least_privilege_hygiene,
    check_workflow_security_hardening,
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

    def test_workflow_security_rule_flags_checkout_permissions_and_injection(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                ".github/workflows/bad.yml",
                "name: Bad\non:\n  pull_request:\n"
                "permissions: write-all\n"
                "jobs:\n  test:\n    runs-on: ubuntu-latest\n    timeout-minutes: 5\n"
                "    steps:\n"
                "      - uses: actions/checkout@08c6903cd8c0fde910a37f88322edcfb5dd907a8 # v5.0.0\n"
                "      - name: Unsafe\n"
                "        run: echo ${{ github.event.pull_request.title }}\n"
                "        permissions:\n"
                "          contents: write\n",
            )
            findings = check_workflow_security_hardening(ReviewContext(root))
            messages = " | ".join(item.message for item in findings)
            self.assertIn("persist-credentials: false", messages)
            self.assertIn("write-all is forbidden", messages)
            self.assertIn("not allowed", messages)
            self.assertIn("ubuntu-24.04", messages)
            self.assertIn("untrusted expression", messages)

    def test_workflow_security_rule_accepts_hardened_workflow(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                ".github/workflows/good.yml",
                "name: Good\non:\n  push:\n"
                "permissions:\n  contents: read\n"
                "jobs:\n  test:\n    runs-on: ubuntu-24.04\n    timeout-minutes: 5\n"
                "    steps:\n"
                "      - uses: actions/checkout@08c6903cd8c0fde910a37f88322edcfb5dd907a8 # v5.0.0\n"
                "        with:\n          persist-credentials: false\n"
                "      - name: Safe\n        run: echo \"$SAFE\"\n",
            )
            self.assertEqual(check_workflow_security_hardening(ReviewContext(root)), [])

    def test_ci_test_gate_rule_requires_jobs_and_ctest_flags(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                ".github/workflows/ci.yml",
                "name: CI\non:\n  push:\npermissions:\n  contents: read\n"
                "jobs:\n  build:\n    runs-on: ubuntu-24.04\n    timeout-minutes: 5\n"
                "    steps:\n      - run: ctest --preset linux-gcc-debug\n"
                "      - run: |\n          ctest --test-dir build/gui-release -E foo \\\n"
                "            --output-on-failure\n",
            )
            findings = check_ci_test_gates(ReviewContext(root))
            messages = " | ".join(item.message for item in findings)
            self.assertIn("Windows MSVC Debug", messages)
            self.assertIn("Release", messages)
            self.assertIn("sanitizer", messages)
            self.assertIn("coverage", messages)
            self.assertIn("--min-functions", messages)
            self.assertIn("--min-file-lines", messages)
            self.assertIn("--output-on-failure", messages)
            self.assertIn("--no-tests=error", messages)
            self.assertIn("workflow-lint.yml missing", messages)
            self.assertIn("review rule self-tests", messages)
            self.assertIn("coverage gate self-tests", messages)

    def test_workflow_least_privilege_rule_flags_broad_permissions_and_jobs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                ".github/workflows/bad.yml",
                "name: Bad\non:\n  push:\npermissions:\n  contents: read\n"
                "jobs:\n  test:\n    runs-on: ubuntu-24.04\n    timeout-minutes: 5\n"
                "    steps:\n      - run: echo ok\n        continue-on-error: true\n",
            )
            findings = check_workflow_least_privilege_hygiene(ReviewContext(root))
            messages = " | ".join(item.message for item in findings)
            self.assertIn("default-deny top-level permissions", messages)
            self.assertIn("explicit least-privilege permissions", messages)
            self.assertIn("continue-on-error: true is forbidden", messages)

    def test_workflow_least_privilege_rule_accepts_hardened_workflow(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                ".github/workflows/good.yml",
                "name: Good\non:\n  push:\npermissions: {}\n"
                "jobs:\n  test:\n    runs-on: ubuntu-24.04\n    timeout-minutes: 5\n"
                "    permissions:\n      contents: read\n"
                "    steps:\n      - run: echo ok\n",
            )
            self.assertEqual(check_workflow_least_privilege_hygiene(ReviewContext(root)), [])

    def test_audit_invariant_rule_flags_missing_anchor_and_forbidden_backfill(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(
                root,
                "tests/test_resimulation.cpp",
                "// FRS-53 FRS-54 FRS-55 FRS-56\n",
            )
            write(root, "src/core/resimulation.cpp", "recorded = &plan.observation_input_timeline.front();\n")
            findings = check_audit_invariants(ReviewContext(root))
            messages = " | ".join(item.message for item in findings)
            self.assertIn("missing FRS-39 regression anchor", messages)
            self.assertIn("forbidden regression pattern present", messages)
            self.assertIn("missing audit invariant guard", messages)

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
