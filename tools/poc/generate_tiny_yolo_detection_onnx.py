#!/usr/bin/env python3
"""Generate a tiny deterministic ONNX YOLO-grid detection model (no dependencies).

Graph (opset 13, float32):
  images float[1,3,8,8] (NCHW RGB 0..1)
    -> ReduceMean(axes=[2,3], keepdims=0)        [1,3]
    -> MatMul(W [3,28]) + Add(bias [28])          [1,28]
    -> Reshape([1,2,2,7])                         [1,2,2,7]

Output layout is [1, grid_h=2, grid_w=2, anchors=1 * (5 + 2 classes)].
Cell (row 0, col 0) has high objectness; class 0 ("blue") is driven by the blue
channel mean and class 1 ("red") by the red channel mean, so solid blue/red
frames produce exactly one real detection for the matching label.

Usage:
    python tools/poc/generate_tiny_yolo_detection_onnx.py <out.onnx>
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path

GRID_H = 2
GRID_W = 2
ANCHORS = 1
NUM_CLASSES = 2
CHANNELS = 5 + NUM_CLASSES
TOTAL = GRID_H * GRID_W * ANCHORS * CHANNELS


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


def attr_ints(name: str, values: list[int]) -> bytes:
    payload = field_string(1, name) + b"".join(field_varint(8, v) for v in values)
    return payload + field_varint(20, 7)  # AttributeType.INTS


def attr_int(name: str, value: int) -> bytes:
    payload = field_string(1, name) + field_varint(3, value)
    return payload + field_varint(20, 2)  # AttributeType.INT


def node(op_type: str, inputs: list[str], outputs: list[str], attrs: list[bytes] | None = None) -> bytes:
    data = b""
    for name in inputs:
        data += field_string(1, name)
    for name in outputs:
        data += field_string(2, name)
    data += field_string(3, op_type.lower() + "_node")
    data += field_string(4, op_type)
    for attr in attrs or []:
        data += field_bytes(5, attr)
    return data


def float_tensor(name: str, dims: list[int], values: list[float]) -> bytes:
    data = b"".join(field_varint(1, d) for d in dims)
    data += field_varint(2, 1)  # FLOAT
    data += field_string(8, name)
    data += field_bytes(9, struct.pack(f"<{len(values)}f", *values))
    return data


def int64_tensor(name: str, dims: list[int], values: list[int]) -> bytes:
    data = b"".join(field_varint(1, d) for d in dims)
    data += field_varint(2, 7)  # INT64
    data += field_string(8, name)
    data += field_bytes(9, struct.pack(f"<{len(values)}q", *values))
    return data


def build_weights() -> tuple[list[float], list[float]]:
    weights = [0.0] * (3 * TOTAL)
    bias = [0.0] * TOTAL
    # Column-major [in_channel][out_index] weight layout for MatMul [1,3] @ [3,28].
    def set_weight(channel: int, out_index: int, value: float) -> None:
        weights[channel * TOTAL + out_index] = value

    for row in range(GRID_H):
        for col in range(GRID_W):
            for anchor in range(ANCHORS):
                base = ((row * GRID_W + col) * ANCHORS + anchor) * CHANNELS
                # tx, ty, tw, th stay at 0 (sigmoid 0.5, exp 0 -> anchor size).
                # Objectness: only cell (0, 0), anchor 0 is confident.
                bias[base + 4] = 6.0 if (row == 0 and col == 0 and anchor == 0) else -6.0
                if row == 0 and col == 0 and anchor == 0:
                    # Class logits depend on channel means: blue channel -> class 0,
                    # red channel -> class 1.
                    set_weight(2, base + 5, 10.0)  # class 0 ("blue") from B mean
                    set_weight(0, base + 6, 10.0)  # class 1 ("red") from R mean
    return weights, bias


def build_model() -> bytes:
    weights, bias = build_weights()
    initializers = [
        float_tensor("W", [3, TOTAL], weights),
        float_tensor("bias", [TOTAL], bias),
        int64_tensor("shape", [4], [1, GRID_H, GRID_W, CHANNELS]),
    ]
    nodes = [
        node(
            "ReduceMean",
            ["images"],
            ["pooled"],
            [attr_ints("axes", [2, 3]), attr_int("keepdims", 0)],
        ),
        node("MatMul", ["pooled", "W"], ["weighted"]),
        node("Add", ["weighted", "bias"], ["flat"]),
        node("Reshape", ["flat", "shape"], ["grid"]),
    ]
    graph = (
        b"".join(field_bytes(1, item) for item in nodes)
        + field_string(2, "tiny_yolo_detection")
        + b"".join(field_bytes(5, item) for item in initializers)
        + field_bytes(11, value_info("images", [1, 3, 8, 8]))
        + field_bytes(12, value_info("grid", [1, GRID_H, GRID_W, CHANNELS]))
    )
    opset = field_string(1, "") + field_varint(2, 13)
    return (
        field_varint(1, 8)  # ir_version
        + field_string(2, "fogrescue-tools")
        + field_bytes(7, graph)
        + field_bytes(8, opset)
    )


def main() -> int:
    out_path = (
        Path(sys.argv[1])
        if len(sys.argv) > 1
        else Path("tests/models/tiny_yolo_detection.onnx")
    )
    out_path.parent.mkdir(parents=True, exist_ok=True)
    data = build_model()
    out_path.write_bytes(data)
    print(f"wrote {out_path} ({len(data)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
