#!/usr/bin/env python3
"""Verify the public sanitized baseline against MANIFEST.json.

Every path listed in MANIFEST.json is resolved relative to the repository
root. All listed files must exist and match the recorded SHA-256.

Usage:
    uv run python tools/verify_baseline.py
Exit code 0 = all files present and matching; 1 = at least one failure.
"""

from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> int:
    manifest_path = ROOT / "MANIFEST.json"
    if not manifest_path.is_file():
        print("FAIL: MANIFEST.json not found at repository root")
        return 1

    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    entries = manifest.get("files", [])
    failures: list[tuple[str, str]] = []

    for entry in entries:
        rel = entry["path"]
        resolved = ROOT / rel
        if not resolved.is_file():
            failures.append((rel, f"MISSING (looked for {resolved.relative_to(ROOT)})"))
            continue
        actual = sha256_file(resolved)
        if actual != entry["sha256"]:
            failures.append((rel, f"SHA256 mismatch: {actual[:16]}..."))

    distribution = manifest.get("distribution", "public-sanitized")
    print(f"Baseline manifest {manifest.get('baseline', '?')} ({distribution}): "
          f"{len(entries)} files checked, {len(failures)} failed")
    for rel, reason in failures:
        print(f"  FAIL {rel}: {reason}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
