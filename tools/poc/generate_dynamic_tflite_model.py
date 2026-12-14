#!/usr/bin/env python3
"""Generate a tiny dynamic multi-input/output TFLite test fixture.

Model: two float32 inputs a,b of shape [None,3] -> outputs diff (a-b) and sum (a+b).
This is a test fixture generator only; it is not a training pipeline.

Requires TensorFlow (verified with TensorFlow 2.11 CPU/GPU Python package) and is
not required for building or running the simulator.

Usage:
    python tools/poc/generate_dynamic_tflite_model.py <out.tflite>
"""

from __future__ import annotations

import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: generate_dynamic_tflite_model.py <out.tflite>", file=sys.stderr)
        return 2
    import tensorflow as tf  # type: ignore[import-not-found]

    @tf.function(
        input_signature=[
            tf.TensorSpec([None, 3], tf.float32, name="a"),
            tf.TensorSpec([None, 3], tf.float32, name="b"),
        ]
    )
    def model(a, b):
        return {"sum": a + b, "diff": a - b}

    concrete = model.get_concrete_function()
    converter = tf.lite.TFLiteConverter.from_concrete_functions([concrete], model)
    data = converter.convert()
    out = Path(sys.argv[1])
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    print(f"wrote {len(data)} bytes to {out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
