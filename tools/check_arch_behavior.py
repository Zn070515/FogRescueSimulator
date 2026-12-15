#!/usr/bin/env python3
"""Compare native vs cross-architecture behavior probe JSON.

Discrete values (strings, booleans, null, integers, object keys, list lengths)
must match exactly. Floating point values must agree within absolute/relative
tolerances to detect semantic divergence while allowing libm rounding differences.

Usage:
    python tools/check_arch_behavior.py --native native.json --target target.json
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", required=True, type=Path)
    parser.add_argument("--target", required=True, type=Path)
    parser.add_argument("--abs-tol", type=float, default=1e-9)
    parser.add_argument("--rel-tol", type=float, default=1e-7)
    parser.add_argument("--max-report", type=int, default=25)
    return parser.parse_args()


def is_number(value: object) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool)


class Stats:
    def __init__(self) -> None:
        self.fields = 0
        self.floats = 0
        self.max_abs = 0.0
        self.max_rel = 0.0
        self.max_abs_path = ""
        self.mismatches: list[str] = []


def compare(native: object, target: object, path: str, args: argparse.Namespace, stats: Stats) -> None:
    stats.fields += 1
    if isinstance(native, bool) or isinstance(target, bool):
        if type(native) is not type(target) or native != target:
            stats.mismatches.append(f"{path}: {native!r} != {target!r}")
        return
    if native is None or target is None:
        if native != target:
            stats.mismatches.append(f"{path}: {native!r} != {target!r}")
        return
    if isinstance(native, str) or isinstance(target, str):
        if native != target:
            stats.mismatches.append(f"{path}: {native!r} != {target!r}")
        return
    if is_number(native) and is_number(target):
        if isinstance(native, int) and isinstance(target, int):
            if native != target:
                stats.mismatches.append(f"{path}: {native} != {target}")
            return
        a = float(native)
        b = float(target)
        if not (math.isfinite(a) and math.isfinite(b)):
            if not (math.isnan(a) and math.isnan(b)) and a != b:
                stats.mismatches.append(f"{path}: non-finite mismatch {a} vs {b}")
            return
        diff = abs(a - b)
        scale = max(abs(a), abs(b))
        rel = diff / scale if scale > 0.0 else diff
        stats.floats += 1
        if diff > stats.max_abs:
            stats.max_abs = diff
            stats.max_abs_path = path
        if rel > stats.max_rel:
            stats.max_rel = rel
        if diff > args.abs_tol + args.rel_tol * scale:
            stats.mismatches.append(
                f"{path}: numeric diff {a} vs {b} (abs={diff:.3e}, rel={rel:.3e})"
            )
        return
    if isinstance(native, dict) and isinstance(target, dict):
        native_keys = set(native)
        target_keys = set(target)
        for key in sorted(native_keys - target_keys):
            stats.mismatches.append(f"{path}.{key}: missing in target")
        for key in sorted(target_keys - native_keys):
            stats.mismatches.append(f"{path}.{key}: unexpected in target")
        for key in sorted(native_keys & target_keys):
            compare(native[key], target[key], f"{path}.{key}", args, stats)
        return
    if isinstance(native, list) and isinstance(target, list):
        if len(native) != len(target):
            stats.mismatches.append(f"{path}: list length {len(native)} != {len(target)}")
            return
        for index, (a, b) in enumerate(zip(native, target, strict=True)):
            compare(a, b, f"{path}[{index}]", args, stats)
        return
    stats.mismatches.append(f"{path}: type mismatch {type(native).__name__} vs {type(target).__name__}")


def main() -> int:
    args = parse_args()
    try:
        native = json.loads(args.native.read_text(encoding="utf-8"))
        target = json.loads(args.target.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        print(f"FAIL: cannot read probe JSON: {error}")
        return 2
    stats = Stats()
    compare(native, target, "$", args, stats)
    print(
        f"Compared {stats.fields} fields ({stats.floats} floating-point): "
        f"max_abs={stats.max_abs:.3e} at {stats.max_abs_path or '-'}, max_rel={stats.max_rel:.3e}"
    )
    if stats.mismatches:
        print(f"RESULT: FAIL ({len(stats.mismatches)} behavior mismatch(es))")
        for message in stats.mismatches[: args.max_report]:
            print(f"  - {message}")
        if len(stats.mismatches) > args.max_report:
            print(f"  ... {len(stats.mismatches) - args.max_report} more")
        return 1
    print(
        f"RESULT: PASS (behavior equivalent within abs={args.abs_tol:g}, rel={args.rel_tol:g})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
