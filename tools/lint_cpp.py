#!/usr/bin/env python3
"""Repository C/C++ safety and formatting lint.

Policy: aggressive/low-level C++ constructs are NOT banned. They are allowed
when their consequences are explicitly handled and documented next to the use,
and they remain subject to ASan/UBSan/LeakSanitizer + tests in CI.

  - Risky primitives (raw new/delete, malloc/free family, unsafe C string/input
    functions) fail the lint unless the same line or the immediately preceding
    line carries a handling annotation with a non-empty reason:
      // fogre-lint: handled <rule[,rule...]>: <reason>
  - Formatting is checked with clang-format --dry-run --Werror (when installed).
  - Compiler warnings-as-errors and ASan/UBSan are enforced by CMake/CI:
      cmake --preset linux-gcc-sanitize
      -DFOGRE_WARNINGS_AS_ERRORS=ON

Usage:
    uv run python tools/lint_cpp.py
"""

from __future__ import annotations

import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CPP_EXTENSIONS = {".h", ".hh", ".hpp", ".hxx", ".c", ".cc", ".cpp", ".cxx"}
EXCLUDED_DIRS = {
    ".git",
    ".venv",
    "build",
    "out",
    "references",
    "third_party",
    ".github",
    "__pycache__",
    ".pytest_cache",
}

# (rule_id, regex, guidance)
RULES: list[tuple[str, re.Pattern[str], str]] = [
    (
        "raw-new",
        re.compile(r"(?<![A-Za-z0-9_])new\s+[A-Za-z_:]"),
        "raw 'new' is allowed only with documented ownership/deallocation handling",
    ),
    (
        "raw-delete",
        re.compile(r"\bdelete\s*(?:\[\s*\])?\s*[A-Za-z_]"),
        "raw 'delete' is allowed only with documented ownership/dtor handling",
    ),
    (
        "c-alloc",
        re.compile(r"\b(?:malloc|calloc|realloc|free)\s*\("),
        "manual C allocation is allowed only with documented ownership/release handling",
    ),
    (
        "unsafe-c-fn",
        re.compile(
            r"\b(?:strcpy|strncpy|strcat|strncat|sprintf|vsprintf|gets|scanf|sscanf|fscanf)\s*\("
        ),
        "unsafe C string/input function is allowed only with documented bounds/validation handling",
    ),
]

HANDLED_RE = re.compile(
    r"fogre-lint:\s*handled\s+([a-z0-9_,-]+)\s*[:：-]\s*(\S.*)$", re.IGNORECASE
)


def iter_cpp_files() -> list[Path]:
    files: list[Path] = []
    for path in sorted(ROOT.rglob("*")):
        if not path.is_file() or path.suffix.lower() not in CPP_EXTENSIONS:
            continue
        relative = path.relative_to(ROOT)
        if any(part in EXCLUDED_DIRS for part in relative.parts):
            continue
        files.append(path)
    return files


def strip_comments_and_strings(text: str) -> str:
    """Replaces comments and string/char literals with spaces, preserving newlines."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if ch == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if ch == "/" and nxt == "*":
            out.append("  ")
            i += 2
            while i < n and not (text[i] == "*" and i + 1 < n and text[i + 1] == "/"):
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append("  ")
                i += 2
            continue
        if ch in ('"', "'") or (ch == "R" and nxt == '"'):
            if ch == "R":
                j = i + 2
                delim_start = j
                while j < n and text[j] != "(" and text[j] != "\n":
                    j += 1
                if j < n and text[j] == "(":
                    delim = text[delim_start:j]
                    terminator = ")" + delim + '"'
                    end = text.find(terminator, j + 1)
                    end = (end + len(terminator)) if end != -1 else n
                    out.extend("\n" if text[k] == "\n" else " " for k in range(i, end))
                    i = end
                    continue
            quote = ch
            out.append(" ")
            i += 1
            while i < n:
                c = text[i]
                if c == "\\" and i + 1 < n:
                    out.append("  ")
                    i += 2
                    continue
                out.append("\n" if c == "\n" else " ")
                i += 1
                if c == quote:
                    break
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def handled_rules(raw_lines: list[str], line_no: int) -> dict[str, str]:
    """Collect handled rules with non-empty reasons from this or previous line."""
    handled: dict[str, str] = {}
    for candidate in (line_no - 2, line_no - 1):
        if 0 <= candidate < len(raw_lines):
            match = HANDLED_RE.search(raw_lines[candidate])
            if not match:
                continue
            reason = match.group(2).strip()
            if not reason:
                continue
            for rule in match.group(1).split(","):
                handled[rule.strip().lower()] = reason
    return handled


def lint_patterns(files: list[Path]) -> int:
    issues = 0
    reviewed = 0
    for path in files:
        raw = path.read_text(encoding="utf-8")
        stripped = strip_comments_and_strings(raw)
        raw_lines = raw.splitlines()
        stripped_lines = stripped.splitlines()
        rel = path.relative_to(ROOT).as_posix()
        for line_no, code_line in enumerate(stripped_lines, start=1):
            source_line = raw_lines[line_no - 1].strip() if line_no <= len(raw_lines) else ""
            handled = handled_rules(raw_lines, line_no)
            for rule_id, pattern, guidance in RULES:
                if not pattern.search(code_line):
                    continue
                if rule_id in handled:
                    reviewed += 1
                    print(f"REVIEWED {rel}:{line_no}: [{rule_id}] {handled[rule_id]}")
                    continue
                issues += 1
                print(f"FAIL {rel}:{line_no}: [{rule_id}] {guidance}")
                print(f"     {source_line}")
                print(
                    "     add handling annotation on this or the previous line: "
                    f"// fogre-lint: handled {rule_id}: <handling reason>"
                )
    if issues == 0:
        print(
            f"PASS: safety pattern lint ({len(files)} C/C++ files checked, "
            f"{reviewed} reviewed aggressive construct(s))"
        )
    return issues


def lint_formatting(files: list[Path]) -> bool:
    clang_format = shutil.which("clang-format")
    if clang_format is None:
        print("SKIP: clang-format not found on PATH (formatting check not run)")
        return True
    rel_files = [str(path.relative_to(ROOT)) for path in files]
    if not rel_files:
        return True
    result = subprocess.run(
        [clang_format, "--dry-run", "--Werror", *rel_files],
        cwd=ROOT,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if result.returncode != 0:
        print("FAIL: clang-format reported formatting violations")
        if result.stdout:
            print(result.stdout.rstrip())
        if result.stderr:
            print(result.stderr.rstrip())
        return False
    print(f"PASS: clang-format ({len(files)} files)")
    return True


def main() -> int:
    files = iter_cpp_files()
    if not files:
        print("FAIL: no C/C++ source files found")
        return 1
    issues = lint_patterns(files)
    formatting_ok = lint_formatting(files)
    if issues > 0 or not formatting_ok:
        print(f"RESULT: FAIL ({issues} unhandled safety construct(s), formatting_ok={formatting_ok})")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
