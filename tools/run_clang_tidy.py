#!/usr/bin/env python3
"""Run clang-tidy over selected source trees using a CMake compile database.

Usage:
    python tools/run_clang_tidy.py --build-dir build/linux-gcc-debug \
        --paths src/core --paths src/algorithms
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, help="directory containing compile_commands.json")
    parser.add_argument(
        "--paths",
        action="append",
        default=[],
        help="source path prefix relative to repository root; repeatable",
    )
    parser.add_argument("--clang-tidy", default="clang-tidy", help="clang-tidy executable")
    parser.add_argument(
        "--jobs",
        type=int,
        default=max(1, min(4, os.cpu_count() or 1)),
        help="parallel clang-tidy processes",
    )
    parser.add_argument(
        "--extra-arg",
        action="append",
        default=[],
        help="additional clang-tidy argument; repeatable",
    )
    return parser.parse_args()


def resolve_executable(name: str) -> str:
    candidate = Path(name)
    if candidate.is_file():
        return str(candidate)
    found = shutil.which(name)
    if found is not None:
        return found
    if Path(name).name == "clang-tidy":
        for suffix in (22, 21, 20, 19, 18, 17, 16):
            candidate = shutil.which(f"clang-tidy-{suffix}")
            if candidate is not None:
                return candidate
    raise SystemExit(f"FAIL: clang-tidy executable not found: {name}")


def select_sources(build_dir: Path, prefixes: list[str]) -> list[str]:
    database = build_dir / "compile_commands.json"
    if not database.is_file():
        raise SystemExit(f"FAIL: compile_commands.json not found: {database}")
    data = json.loads(database.read_text(encoding="utf-8"))
    normalized = [prefix.replace("\\", "/").strip("/") for prefix in prefixes if prefix]
    selected: set[str] = set()
    for entry in data:
        raw = entry.get("file")
        if not raw:
            continue
        path = Path(raw)
        try:
            relative = path.resolve().relative_to(ROOT.resolve()).as_posix()
        except (OSError, ValueError):
            continue
        if any(relative == prefix or relative.startswith(prefix + "/") for prefix in normalized):
            selected.add(relative)
    return sorted(selected)


def main() -> int:
    args = parse_args()
    build_dir = Path(args.build_dir)
    if not build_dir.is_absolute():
        build_dir = (Path.cwd() / build_dir).resolve()
    prefixes = args.paths or ["src/core", "src/algorithms"]
    try:
        executable = resolve_executable(args.clang_tidy)
    except SystemExit as error:
        print(error)
        return 2
    sources = select_sources(build_dir, prefixes)
    if not sources:
        print(f"FAIL: no matching compile database entries for {prefixes}")
        return 2
    version = subprocess.run(
        [executable, "--version"], capture_output=True, text=True, encoding="utf-8", errors="replace"
    )
    if version.returncode == 0:
        print(version.stdout.splitlines()[0])
    print(f"Running clang-tidy on {len(sources)} files with {args.jobs} job(s)")

    def run_one(relative: str) -> tuple[str, int, str]:
        command = [
            executable,
            "-p",
            str(build_dir),
            "--quiet",
            "--warnings-as-errors=*",
        ]
        for extra in args.extra_arg:
            command.append(f"--extra-arg={extra}")
        command.append(str(ROOT / relative))
        result = subprocess.run(
            command,
            cwd=ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        output = (result.stdout + result.stderr).strip()
        return relative, result.returncode, output

    failures = 0
    with ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        for relative, returncode, output in pool.map(run_one, sources):
            if returncode != 0:
                failures += 1
                print(f"FAIL: clang-tidy reported issues in {relative}")
                if output:
                    print(output)
            else:
                print(f"PASS: {relative}")
    if failures:
        print(f"RESULT: FAIL ({failures}/{len(sources)} files had clang-tidy issues)")
        return 1
    print(f"RESULT: PASS ({len(sources)} files clean)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
