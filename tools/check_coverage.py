#!/usr/bin/env python3
"""Line coverage gate for the GCC/coverage CMake preset (stdlib only).

Scans `<build_dir>` for `.gcno` files, asks `gcov --json-format --stdout` for
per-line execution counts, aggregates source files under `src/` and enforces a
minimum line coverage threshold.

Optional runtime-loaded backends (`src/core/onnx_model.cpp`,
`src/core/litert_model.cpp`, `src/algorithms/onnx_model_algorithm.cpp`,
`src/algorithms/tflite_model_algorithm.cpp`) are excluded in CI because public
CI intentionally does not install ONNX Runtime/LiteRT shared libraries; pass
`--exclude` to exclude additional paths (prefix match).

Usage:
    python3 tools/check_coverage.py --build-dir build/linux-gcc-coverage \
        --min-lines 80 --min-functions 85 --min-file-lines 70 \
        --exclude src/core/onnx_model.cpp ...
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, help="coverage build directory")
    parser.add_argument(
        "--root",
        type=Path,
        default=ROOT,
        help="repository root for relative source classification",
    )
    parser.add_argument(
        "--min-lines",
        type=float,
        default=80.0,
        help="minimum overall line coverage percentage (default: 80)",
    )
    parser.add_argument(
        "--min-functions",
        type=float,
        default=0.0,
        help="minimum overall function coverage percentage (default: 0, disabled)",
    )
    parser.add_argument(
        "--min-file-lines",
        type=float,
        default=0.0,
        help="minimum per-file line coverage percentage (default: 0, disabled)",
    )
    parser.add_argument(
        "--allow-gcov-failures",
        action="store_true",
        help="downgrade gcov invocation/JSON parse failures to a warning instead of failing",
    )
    parser.add_argument(
        "--exclude",
        action="append",
        default=[],
        help="source path prefix (relative to root) to exclude; repeatable",
    )
    parser.add_argument("--verbose", action="store_true", help="print per-file coverage")
    parser.add_argument("--gcov", default="gcov", help="gcov executable path")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    root = args.root.resolve()
    build_dir = Path(args.build_dir)
    if not build_dir.is_absolute():
        build_dir = (Path.cwd() / build_dir).resolve()
    if not build_dir.is_dir():
        print(f"FAIL: coverage build directory not found: {build_dir}")
        return 2

    gcno_files = sorted(build_dir.rglob("*.gcno"))
    if not gcno_files:
        print(f"FAIL: no .gcno files found under {build_dir}; configure with --coverage")
        return 2

    excluded = [prefix.replace("\\", "/") for prefix in args.exclude]
    line_counts: dict[str, dict[int, int]] = {}
    function_counts: dict[str, dict[str, tuple[int, int]]] = {}
    gcov_failures = 0
    for gcno in gcno_files:
        # A static library object may not be linked into any test executable;
        # skip objects without runtime data instead of treating them as failures.
        if not gcno.with_suffix(".gcda").is_file():
            continue
        result = subprocess.run(
            [args.gcov, "--json-format", "--stdout", str(gcno)],
            cwd=build_dir,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if result.returncode != 0:
            gcov_failures += 1
            continue
        for line in result.stdout.splitlines():
            stripped = line.strip()
            if not stripped.startswith("{"):
                continue
            try:
                payload = json.loads(stripped)
            except json.JSONDecodeError:
                gcov_failures += 1
                continue
            for entry in payload.get("files", []):
                source = Path(entry.get("file", ""))
                try:
                    resolved = source.resolve()
                    relative = resolved.relative_to(root).as_posix()
                except (OSError, ValueError):
                    continue
                if not relative.startswith("src/") or not resolved.is_file():
                    continue
                if any(relative.startswith(prefix) for prefix in excluded):
                    continue
                lines = line_counts.setdefault(relative, {})
                for item in entry.get("lines", []):
                    number = int(item.get("line_number", 0))
                    count = int(item.get("count", 0))
                    if number > 0:
                        lines[number] = max(lines.get(number, 0), count)
                functions = function_counts.setdefault(relative, {})
                for item in entry.get("functions", []):
                    name = str(item.get("demangled_name") or item.get("name") or "?")
                    count = int(item.get("execution_count", 0))
                    functions[name] = (1 if count > 0 else 0, 1)

    if not line_counts:
        print("FAIL: no instrumented source files found under src/")
        return 2

    total_lines = 0
    covered_lines = 0
    total_functions = 0
    covered_functions = 0
    low_coverage_files: list[tuple[str, float]] = []
    print("Coverage by file (src/):")
    for relative in sorted(line_counts):
        lines = line_counts[relative]
        covered = sum(1 for count in lines.values() if count > 0)
        total = len(lines)
        total_lines += total
        covered_lines += covered
        funcs = function_counts.get(relative, {})
        f_covered = sum(1 for value in funcs.values() if value[0] > 0)
        f_total = len(funcs)
        total_functions += f_total
        covered_functions += f_covered
        percent = (100.0 * covered / total) if total else 0.0
        if total and percent + 1e-9 < args.min_file_lines:
            low_coverage_files.append((relative, percent))
        if args.verbose:
            print(f"  {relative:50s} {covered:5d}/{total:5d} {percent:6.1f}%")
        else:
            print(f"  {relative:50s} {percent:6.1f}%")

    line_percent = 100.0 * covered_lines / total_lines if total_lines else 0.0
    function_percent = (
        100.0 * covered_functions / total_functions if total_functions else 0.0
    )
    failures: list[str] = []
    if gcov_failures:
        message = f"{gcov_failures} gcov invocation(s) failed and were skipped"
        if args.allow_gcov_failures:
            print(f"WARNING: {message}")
        else:
            failures.append(message)
    print(
        f"Coverage summary: lines {covered_lines}/{total_lines} ({line_percent:.2f}%), "
        f"functions {covered_functions}/{total_functions} ({function_percent:.2f}%)"
    )
    if args.exclude:
        print("Excluded source prefixes: " + ", ".join(args.exclude))
    if args.min_file_lines > 0.0:
        if low_coverage_files:
            details = ", ".join(
                f"{relative} ({percent:.1f}%)" for relative, percent in low_coverage_files
            )
            failures.append(
                f"{len(low_coverage_files)} file(s) below per-file minimum "
                f"{args.min_file_lines:.2f}%: {details}"
            )
        else:
            print(
                f"Per-file minimum: all files >= {args.min_file_lines:.2f}% line coverage"
            )
    if line_percent + 1e-9 < args.min_lines:
        failures.append(
            f"line coverage {line_percent:.2f}% < required {args.min_lines:.2f}%"
        )
    if args.min_functions > 0.0 and function_percent + 1e-9 < args.min_functions:
        failures.append(
            f"function coverage {function_percent:.2f}% < required "
            f"{args.min_functions:.2f}%"
        )
    if failures:
        print("RESULT: FAIL (" + "; ".join(failures) + ")")
        return 1
    print(
        f"RESULT: PASS (line coverage {line_percent:.2f}% >= {args.min_lines:.2f}%, "
        f"function coverage {function_percent:.2f}% >= {args.min_functions:.2f}%)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
