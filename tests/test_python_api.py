"""Smoke test for python/neonqr.py ctypes bindings using Pillow."""

import sys
from pathlib import Path
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "python"))
import neonqr  # noqa: E402


def main() -> None:
    sc = neonqr.Scanner()
    print(f"Python neonqr loaded! SIMD backend: {sc.simd_backend}")

    # Test with an empty blank image (should return empty list cleanly without crash)
    blank = Image.new("L", (160, 120), 255)
    assert sc.scan(blank) == []

    # Test MultiFrameScanner lifecycle
    mf = neonqr.MultiFrameScanner(max_history_frames=8)
    assert mf.push_frame(blank) == []
    mf.reset()
    print("[PASS] Python bindings smoke test passed.")


if __name__ == "__main__":
    main()
