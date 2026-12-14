#!/usr/bin/env python3
"""Generate a tiny deterministic ONNX test model (Y = X + B) without extra dependencies.

Model: opset 13, input X float[1,4], initializer B = [10, 20, 30, 40], output Y float[1,4] = X + B.

Usage:
    python tools/poc/generate_tiny_onnx_model.py <out.onnx>
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path


def varint(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def key(field: int, wire_type: int) -> bytes:
    return varint((field << 3) | wire_type)


def field_varint(field: int, value: int) -> bytes:
    return key(field, 0) + varint(value)


def field_bytes(field: int, data: bytes) -> bytes:
    return key(field, 2) + varint(len(data)) + data


def field_string(field: int, text: str) -> bytes:
    return field_bytes(field, text.encode("utf-8"))


def value_info(name: str, dims: list[int]) -> bytes:
    shape = b"".join(field_bytes(1, field_varint(1, d)) for d in dims)
    tensor_type = field_varint(1, 1) + field_bytes(2, shape)  # elem_type=FLOAT
    type_proto = field_bytes(1, tensor_type)
    return field_string(1, name) + field_bytes(2, type_proto)


def build_tiny_add_model() -> bytes:
    node = (
        field_string(1, "X")
        + field_string(1, "B")
        + field_string(2, "Y")
        + field_string(4, "Add")
    )
    const_values = struct.pack("<4f", 10.0, 20.0, 30.0, 40.0)
    initializer = (
        field_varint(1, 1)
        + field_varint(1, 4)
        + field_varint(2, 1)  # FLOAT
        + field_string(8, "B")
        + field_bytes(9, const_values)
    )
    graph = (
        field_bytes(1, node)
        + field_string(2, "tiny_add")
        + field_bytes(5, initializer)
        + field_bytes(11, value_info("X", [1, 4]))
        + field_bytes(12, value_info("Y", [1, 4]))
    )
    opset = field_string(1, "") + field_varint(2, 13)
    model = (
        field_varint(1, 8)  # ir_version
        + field_string(2, "fogrescue-tools")
        + field_bytes(7, graph)
        + field_bytes(8, opset)
    )
    return model


def main() -> int:
    out_path = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("tests/models/tiny_add.onnx")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    data = build_tiny_add_model()
    out_path.write_bytes(data)
    print(f"wrote {out_path} ({len(data)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
