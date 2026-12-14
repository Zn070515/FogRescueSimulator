#!/usr/bin/env python3
"""Generate a QR texture PNG for the W2 render PoC.

Usage:
    uv run --extra poc python tools/poc/generate_qr_asset.py <out.png> [payload]
"""

from __future__ import annotations

import sys
from pathlib import Path

import cv2
import numpy as np


def main() -> int:
    out_path = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("build/render_poc/qr.png")
    payload = sys.argv[2] if len(sys.argv) > 2 else "ES1-142-B-P4"

    encoder = cv2.QRCodeEncoder_create()
    qr = encoder.encode(payload)
    if qr is None:
        print("ERROR: OpenCV QRCodeEncoder not available", file=sys.stderr)
        return 1
    if qr.ndim == 3:
        qr = cv2.cvtColor(qr, cv2.COLOR_BGR2GRAY)
    if qr.dtype != np.uint8:
        qr = qr.astype(np.uint8)
    if qr.max() <= 1:
        qr = (qr * 255).astype(np.uint8)

    module = max(1, min(qr.shape[0], qr.shape[1]) // 21)
    border = 4 * module
    bordered = cv2.copyMakeBorder(
        qr, border, border, border, border, cv2.BORDER_CONSTANT, value=255
    )
    image = cv2.resize(bordered, (512, 512), interpolation=cv2.INTER_NEAREST)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    if not cv2.imwrite(str(out_path), image):
        print(f"ERROR: failed to write {out_path}", file=sys.stderr)
        return 1
    print(f"wrote {out_path} ({image.shape[1]}x{image.shape[0]}) payload={payload}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
