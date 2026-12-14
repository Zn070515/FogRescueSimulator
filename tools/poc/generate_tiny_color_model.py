#!/usr/bin/env python3
"""Generate a tiny ONNX image classifier for model-profile/preprocessing tests.

Model: input images float[1,3,8,8] (NCHW RGB 0..1), ReduceMean over H,W,
MatMul by a fixed 3x2 weight matrix and Add zero bias -> logits float[1,2].
Red-dominant images score class 1 ("red"); blue-dominant images score class 0 ("blue").

Requires the optional `onnx` package, e.g.:
    uv run --extra poc --with onnx python tools/poc/generate_tiny_color_model.py tests/models/tiny_color_classifier.onnx
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper


def build_model() -> bytes:
    input_info = helper.make_tensor_value_info("images", TensorProto.FLOAT, [1, 3, 8, 8])
    output_info = helper.make_tensor_value_info("logits", TensorProto.FLOAT, [1, 2])

    reduce_mean = helper.make_node(
        "ReduceMean", ["images"], ["pooled"], axes=[2, 3], keepdims=0
    )
    weights = np.array(
        [[-10.0, 10.0], [0.0, 0.0], [10.0, -10.0]], dtype=np.float32
    )
    bias = np.zeros((2,), dtype=np.float32)
    w_init = numpy_helper.from_array(weights, name="W")
    b_init = numpy_helper.from_array(bias, name="bias")
    matmul = helper.make_node("MatMul", ["pooled", "W"], ["weighted"])
    add = helper.make_node("Add", ["weighted", "bias"], ["logits"])

    graph = helper.make_graph(
        [reduce_mean, matmul, add],
        "tiny_color_classifier",
        [input_info],
        [output_info],
        initializer=[w_init, b_init],
    )
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 13)])
    model.ir_version = 8
    model.producer_name = "fogrescue-tools"
    onnx.checker.check_model(model)
    return model.SerializeToString()


def main() -> int:
    out_path = (
        Path(sys.argv[1])
        if len(sys.argv) > 1
        else Path("tests/models/tiny_color_classifier.onnx")
    )
    out_path.parent.mkdir(parents=True, exist_ok=True)
    data = build_model()
    out_path.write_bytes(data)
    print(f"wrote {out_path} ({len(data)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
