#!/usr/bin/env python3
"""Generate a tiny float32 TFLite classification test fixture.

Model: input images float32 [1,8,8,3] -> logits [1,2] where class 0 prefers blue
(b - r) and class 1 prefers red (r - b), scaled by 4. Test fixture only; requires
TensorFlow (verified with TensorFlow 2.11) and is not needed to build the simulator.

Usage:
    python tools/poc/generate_tiny_tflite_classifier.py <out.tflite>
"""

from __future__ import annotations

import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: generate_tiny_tflite_classifier.py <out.tflite>", file=sys.stderr)
        return 2
    import tensorflow as tf  # type: ignore[import-not-found]

    @tf.function(input_signature=[tf.TensorSpec([1, 8, 8, 3], tf.float32, name="images")])
    def model(images):
        red = tf.reduce_mean(images[..., 0:1], axis=[1, 2])
        blue = tf.reduce_mean(images[..., 2:3], axis=[1, 2])
        return tf.concat([blue - red, red - blue], axis=1) * 4.0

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
