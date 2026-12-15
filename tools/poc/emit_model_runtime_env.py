#!/usr/bin/env python3
"""Locate installed ONNX Runtime and LiteRT shared libraries for CTest/model tests.

Intended for CI and local setup after installing the Python runtime wheels:

    python -m pip install --no-deps onnxruntime==1.32.0 ai-edge-litert==2.4.1
    python tools/poc/emit_model_runtime_env.py >> "$GITHUB_ENV"

The script does not import the native runtime modules (only inspects package
locations), so it works even when wheel dependencies such as numpy are absent.
"""

from __future__ import annotations

import importlib.util
import pathlib
import sys


def package_root(name: str) -> pathlib.Path:
    spec = importlib.util.find_spec(name)
    if spec is None or not spec.submodule_search_locations:
        raise SystemExit(f"required Python package is not installed: {name}")
    return pathlib.Path(next(iter(spec.submodule_search_locations)))


def find_onnx_runtime() -> pathlib.Path:
    capi = package_root("onnxruntime") / "capi"
    if sys.platform == "win32":
        candidates = [capi / "onnxruntime.dll"]
    else:
        exact = capi / "libonnxruntime.so"
        candidates = [exact] if exact.exists() else []
        candidates.extend(
            sorted(
                path
                for path in capi.glob("libonnxruntime.so*")
                if path.is_file() and "providers" not in path.name and path != exact
            )
        )
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise SystemExit(f"ONNX Runtime shared library not found under {capi}")


def find_litert() -> pathlib.Path:
    root = package_root("ai_edge_litert")
    names = ["libLiteRt.dll"] if sys.platform == "win32" else ["libLiteRt.so", "libLiteRt.so.2"]
    for name in names:
        candidate = root / name
        if candidate.is_file():
            return candidate
    if sys.platform != "win32":
        matches = sorted(path for path in root.glob("libLiteRt.so*") if path.is_file())
        if matches:
            return matches[0]
    raise SystemExit(f"LiteRT shared library not found under {root}")


def main() -> int:
    print(f"FOGRE_ORT_LIBRARY={find_onnx_runtime()}")
    print(f"FOGRE_LITERT_LIBRARY={find_litert()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
