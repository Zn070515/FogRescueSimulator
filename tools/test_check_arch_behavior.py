#!/usr/bin/env python3
"""Self-tests for tools/check_arch_behavior.py (stdlib unittest)."""

from __future__ import annotations

import argparse
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_arch_behavior  # noqa: E402


def run_compare(native: object, target: object, abs_tol: float = 1e-9, rel_tol: float = 1e-7):
    stats = check_arch_behavior.Stats()
    args = argparse.Namespace(abs_tol=abs_tol, rel_tol=rel_tol, max_report=10)
    check_arch_behavior.compare(native, target, "$", args, stats)
    return stats


class ArchBehaviorTests(unittest.TestCase):
    def test_exact_structural_match(self) -> None:
        value = {"a": 1, "b": [True, None, "x", {"c": 2.5}]}
        stats = run_compare(value, value)
        self.assertEqual(stats.mismatches, [])
        self.assertEqual(stats.fields, 8)
        self.assertEqual(stats.floats, 1)
        self.assertEqual(stats.max_abs, 0.0)

    def test_float_within_tolerance(self) -> None:
        stats = run_compare({"x": 1.0}, {"x": 1.0 + 1e-10})
        self.assertEqual(stats.mismatches, [])
        self.assertLess(stats.max_abs, 2e-10)

    def test_float_exceeding_tolerance(self) -> None:
        stats = run_compare({"x": 1.0}, {"x": 1.001})
        self.assertEqual(len(stats.mismatches), 1)
        self.assertIn("numeric diff", stats.mismatches[0])

    def test_integer_and_structural_mismatch(self) -> None:
        stats = run_compare({"a": 1, "b": [1, 2]}, {"a": 2, "b": [1], "c": True})
        messages = " | ".join(stats.mismatches)
        self.assertIn("$.a: 1 != 2", messages)
        self.assertIn("$.b: list length 2 != 1", messages)
        self.assertIn("$.c: unexpected in target", messages)

    def test_type_mismatch(self) -> None:
        stats = run_compare({"a": []}, {"a": 1})
        self.assertEqual(len(stats.mismatches), 1)
        self.assertIn("type mismatch", stats.mismatches[0])


if __name__ == "__main__":
    unittest.main()
