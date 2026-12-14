#!/usr/bin/env python3
"""Documentation completeness and link gate (inspired by ArtFlow check_docs).

Checks:
  - Required public documents exist.
  - Relative Markdown links resolve to existing paths inside this repository.
  - Active public docs contain no hardcoded personal home-directory paths or
    stale internal baseline markers.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[1]

REQUIRED_FILES = [
    "README.md",
    "AGENTS.md",
    "MANIFEST.json",
    "docs/README.md",
    "docs/01_SCOPE.md",
    "docs/02_EVIDENCE.md",
    "docs/03_WORLD.md",
    "docs/04_TIME_AND_FIDELITY.md",
    "docs/05_INTEGRATION.md",
    "docs/06_WORKBENCH.md",
    "docs/07_STACK_AND_ADR.md",
    "docs/08_DELIVERY_AND_TESTS.md",
    "docs/09_OPEN_QUESTIONS.md",
    "docs/adr/README.md",
    "spec/README.md",
]

EXCLUDED_PARTS = {".git", ".venv", "build", "references", "third_party", "__pycache__"}
LINK_RE = re.compile(r"\[[^\]]*\]\((?P<target><[^>]+>|[^)\s]+)(?:\s+[\"'][^\"']*[\"'])?\)")
EXTERNAL_SCHEME_RE = re.compile(r"^[A-Za-z][A-Za-z0-9+.-]*:")

FORBIDDEN_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    (
        "hardcoded personal home path",
        re.compile(r"(?:[A-Za-z]:[\\/]+Users[\\/]+(?!<user>)|/mnt/[a-z]/Users/|/home/[A-Za-z0-9_-]+/)"),
    ),
    ("stale public-sanitized marker", re.compile(r"\bpublic-sanitized\b")),
]


def iter_markdown_files() -> list[Path]:
    files: list[Path] = []
    for path in sorted(ROOT.rglob("*.md")):
        relative = path.relative_to(ROOT)
        if any(part in EXCLUDED_PARTS for part in relative.parts):
            continue
        files.append(path)
    return files


def is_inside_root(path: Path) -> bool:
    try:
        path.resolve().relative_to(ROOT.resolve())
        return True
    except ValueError:
        return False


def main() -> int:
    failures: list[str] = []

    for required in REQUIRED_FILES:
        if not (ROOT / required).is_file():
            failures.append(f"required document missing: {required}")

    documents = iter_markdown_files()
    for document in documents:
        text = document.read_text(encoding="utf-8")
        rel_doc = document.relative_to(ROOT).as_posix()
        for match in LINK_RE.finditer(text):
            target = match.group("target").strip("<>")
            if (
                not target
                or target.startswith("#")
                or target.startswith("//")
                or EXTERNAL_SCHEME_RE.match(target)
            ):
                continue
            path_part = target.split("#", 1)[0].split("?", 1)[0]
            if not path_part:
                continue
            decoded = unquote(path_part)
            resolved = (document.parent / decoded).resolve()
            if not is_inside_root(resolved):
                failures.append(f"{rel_doc}: link escapes repository root: {target}")
                continue
            if not resolved.exists():
                failures.append(f"{rel_doc}: broken link: {target}")

        for description, pattern in FORBIDDEN_PATTERNS:
            if pattern.search(text):
                failures.append(f"{rel_doc}: contains {description}")

    docs_index_path = ROOT / "docs" / "README.md"
    docs_index = docs_index_path.read_text(encoding="utf-8") if docs_index_path.is_file() else ""
    for adr in sorted((ROOT / "docs" / "adr").glob("[0-9]*.md")):
        text = adr.read_text(encoding="utf-8")
        rel = adr.relative_to(ROOT).as_posix()
        first_line = text.splitlines()[0] if text.splitlines() else ""
        if not first_line.startswith("# ADR"):
            failures.append(f"{rel}: first heading must start with '# ADR'")
        if "**日期**" not in text or "**状态**" not in text:
            failures.append(f"{rel}: ADR metadata must include '**日期**' and '**状态**'")
        if f"adr/{adr.name}" not in docs_index:
            failures.append(f"{rel}: ADR must be linked from docs/README.md")
    for report in sorted((ROOT / "docs" / "reports").glob("*.md")):
        rel = report.relative_to(ROOT).as_posix()
        if f"reports/{report.name}" not in docs_index:
            failures.append(f"{rel}: report must be linked from docs/README.md")

    if failures:
        for failure in failures:
            print(f"FAIL: {failure}")
        print(f"RESULT: FAIL ({len(failures)} documentation issue(s))")
        return 1

    print(
        f"PASS: documentation gate ({len(documents)} markdown files checked, "
        f"{len(REQUIRED_FILES)} required files present)"
    )
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
