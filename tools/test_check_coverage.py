#!/usr/bin/env python3
"""Self-tests for tools/check_coverage.py (stdlib unittest, cross-platform)."""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_coverage  # noqa: E402


def make_gcov_json(file_path: Path, lines: dict[int, int], functions: dict[str, int]) -> str:
    return json.dumps(
        {
            "files": [
                {
                    "file": str(file_path),
                    "lines": [
                        {"line_number": number, "count": count}
                        for number, count in lines.items()
                    ],
                    "functions": [
                        {"name": name, "execution_count": count}
                        for name, count in functions.items()
                    ],
                }
            ]
        }
    )


class CoverageGateTests(unittest.TestCase):
    def run_gate(self, root: Path, build_dir: Path, extra_args: list[str], stdout_json: str | None = None,
                 returncode: int = 0, gcno_count: int = 1,
                 responses: list[SimpleNamespace] | None = None) -> tuple[int, str]:
        build_dir.mkdir(parents=True, exist_ok=True)
        for index in range(gcno_count):
            (build_dir / f"unit{index}.gcno").write_text("stub", encoding="utf-8")
            (build_dir / f"unit{index}.gcda").write_text("stub", encoding="utf-8")
        result = SimpleNamespace(returncode=returncode, stdout=stdout_json or "", stderr="")
        output = io.StringIO()
        argv = ["--build-dir", str(build_dir), "--root", str(root), "--gcov", "fake-gcov", *extra_args]
        patcher = (
            mock.patch.object(check_coverage.subprocess, "run", side_effect=responses)
            if responses is not None
            else mock.patch.object(check_coverage.subprocess, "run", return_value=result)
        )
        with patcher:
            with contextlib.redirect_stdout(output):
                code = check_coverage.main(argv)
        return code, output.getvalue()

    def make_repo(self, tmp: str, file_lines: dict[int, int], file_functions: dict[str, int]):
        root = Path(tmp) / "repo"
        build_dir = Path(tmp) / "build"
        source = root / "src" / "core" / "sample.cpp"
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_text("int main() { return 0; }\n", encoding="utf-8")
        payload = make_gcov_json(source, file_lines, file_functions)
        return root, build_dir, payload

    def test_passes_with_all_thresholds(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root, build_dir, payload = self.make_repo(
                tmp, {1: 1, 2: 1, 3: 1, 4: 0}, {"main": 1, "helper": 0}
            )
            code, output = self.run_gate(
                root,
                build_dir,
                ["--min-lines", "70", "--min-functions", "50", "--min-file-lines", "70"],
                payload,
            )
            self.assertEqual(code, 0, output)
            self.assertIn("RESULT: PASS", output)
            self.assertIn("Per-file minimum: all files >= 70.00%", output)

    def test_fails_line_threshold(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root, build_dir, payload = self.make_repo(tmp, {1: 1, 2: 0, 3: 0}, {"main": 1})
            code, output = self.run_gate(root, build_dir, ["--min-lines", "80"], payload)
            self.assertEqual(code, 1)
            self.assertIn("line coverage 33.33% < required 80.00%", output)

    def test_fails_function_threshold(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root, build_dir, payload = self.make_repo(
                tmp, {1: 1, 2: 1, 3: 1}, {"main": 1, "helper": 0, "other": 0}
            )
            code, output = self.run_gate(
                root, build_dir, ["--min-lines", "80", "--min-functions", "80"], payload
            )
            self.assertEqual(code, 1)
            self.assertIn("function coverage 33.33% < required 80.00%", output)

    def test_fails_per_file_threshold(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root, build_dir, payload = self.make_repo(tmp, {1: 1, 2: 0}, {"main": 1})
            code, output = self.run_gate(root, build_dir, ["--min-file-lines", "80"], payload)
            self.assertEqual(code, 1)
            self.assertIn("1 file(s) below per-file minimum 80.00%", output)
            self.assertIn("src/core/sample.cpp", output)

    def test_gcov_failure_fails_unless_allowed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root, build_dir, payload = self.make_repo(tmp, {1: 1, 2: 1}, {"main": 1})
            responses = [
                SimpleNamespace(returncode=1, stdout="", stderr="boom"),
                SimpleNamespace(returncode=0, stdout=payload, stderr=""),
            ]
            code, output = self.run_gate(
                root, build_dir, ["--min-lines", "0"], gcno_count=2, responses=responses
            )
            self.assertEqual(code, 1, output)
            self.assertIn("1 gcov invocation(s) failed", output)
            code, output = self.run_gate(
                root,
                build_dir,
                ["--min-lines", "0", "--allow-gcov-failures"],
                gcno_count=2,
                responses=responses,
            )
            self.assertEqual(code, 0, output)
            self.assertIn("WARNING: 1 gcov invocation(s) failed", output)
            self.assertIn("RESULT: PASS", output)

    def test_missing_build_dir_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                code = check_coverage.main(["--build-dir", str(Path(tmp) / "missing")])
            self.assertEqual(code, 2)
            self.assertIn("coverage build directory not found", output.getvalue())


if __name__ == "__main__":
    unittest.main()
