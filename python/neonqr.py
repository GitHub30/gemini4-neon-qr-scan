"""Python ctypes bindings for libneonqr (ultra-fast SIMD QR code scanner)."""

from __future__ import annotations

import ctypes
import os
from dataclasses import dataclass
from enum import IntEnum
from pathlib import Path
from typing import List, Optional, Sequence, Tuple


class PixelFormat(IntEnum):
    GRAY8 = 0
    RGB24 = 1
    BGR24 = 2
    RGBA32 = 3
    BGRA32 = 4


class ScanMode(IntEnum):
    FAST = 0
    BALANCED = 1
    ROBUST = 2
    EXTREME = 3


class EcLevel(IntEnum):
    L = 0
    M = 1
    Q = 2
    H = 3


class _Point2f(ctypes.Structure):
    _fields_ = [("x", ctypes.c_float), ("y", ctypes.c_float)]


class _Options(ctypes.Structure):
    _fields_ = [
        ("mode", ctypes.c_int),
        ("max_codes", ctypes.c_int),
        ("try_inverted", ctypes.c_int),
        ("try_harder_soft_rs", ctypes.c_int),
        ("enable_deconvolution", ctypes.c_int),
    ]


class _Result(ctypes.Structure):
    _fields_ = [
        ("text", ctypes.c_char_p),
        ("text_len", ctypes.c_size_t),
        ("raw_bytes", ctypes.POINTER(ctypes.c_uint8)),
        ("raw_len", ctypes.c_size_t),
        ("version", ctypes.c_int),
        ("ec_level", ctypes.c_int),
        ("mask_pattern", ctypes.c_int),
        ("corners", _Point2f * 4),
        ("module_size_px", ctypes.c_float),
        ("confidence", ctypes.c_float),
        ("rs_errors_corrected", ctypes.c_int),
        ("rs_erasures_corrected", ctypes.c_int),
        ("frames_used", ctypes.c_int),
        ("decode_time_ms", ctypes.c_double),
        ("pipeline_stage", ctypes.c_char * 64),
    ]


class _ResultList(ctypes.Structure):
    _fields_ = [("items", ctypes.POINTER(_Result)), ("count", ctypes.c_size_t)]


@dataclass
class QrResult:
    text: str
    raw_bytes: bytes
    version: int
    ec_level: EcLevel
    mask_pattern: int
    corners: Tuple[Tuple[float, float], ...]
    module_size_px: float
    confidence: float
    rs_errors_corrected: int
    rs_erasures_corrected: int
    frames_used: int
    decode_time_ms: float
    pipeline_stage: str


def _load_library(lib_path: Optional[str] = None) -> ctypes.CDLL:
    candidates = []
    if lib_path:
        candidates.append(Path(lib_path))
    env_path = os.environ.get("NEONQR_LIB")
    if env_path:
        candidates.append(Path(env_path))
    repo_root = Path(__file__).resolve().parent.parent
    candidates.extend([
        repo_root / "build" / "libneonqr.so",
        repo_root / "build" / "libneonqr.dylib",
        Path("libneonqr.so"),
        Path("libneonqr.dylib"),
    ])
    for p in candidates:
        if p.exists():
            lib = ctypes.CDLL(str(p))
            _configure_lib(lib)
            return lib
    lib = ctypes.CDLL("libneonqr.so")
    _configure_lib(lib)
    return lib


def _configure_lib(lib: ctypes.CDLL) -> None:
    lib.neonqr_simd_backend.restype = ctypes.c_char_p
    lib.neonqr_default_options.restype = _Options
    lib.neonqr_scanner_create.restype = ctypes.c_void_p
    lib.neonqr_scanner_destroy.argtypes = [ctypes.c_void_p]
    lib.neonqr_scanner_scan.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.POINTER(_Options),
        ctypes.POINTER(_ResultList),
    ]
    lib.neonqr_scanner_scan.restype = ctypes.c_int

    lib.neonqr_multiframe_create.argtypes = [ctypes.c_int]
    lib.neonqr_multiframe_create.restype = ctypes.c_void_p
    lib.neonqr_multiframe_destroy.argtypes = [ctypes.c_void_p]
    lib.neonqr_multiframe_reset.argtypes = [ctypes.c_void_p]
    lib.neonqr_multiframe_push.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.POINTER(_Options),
        ctypes.POINTER(_ResultList),
    ]
    lib.neonqr_multiframe_push.restype = ctypes.c_int
    lib.neonqr_result_list_free.argtypes = [ctypes.POINTER(_ResultList)]


def _unpack_results(lib: ctypes.CDLL, rlist: _ResultList) -> List[QrResult]:
    out: List[QrResult] = []
    try:
        for i in range(rlist.count):
            it = rlist.items[i]
            raw = bytes(it.raw_bytes[: it.raw_len]) if it.raw_len > 0 and it.raw_bytes else b""
            text = raw.decode("utf-8", errors="replace") if it.text is None else it.text.decode("utf-8", errors="replace")
            corners = tuple((it.corners[k].x, it.corners[k].y) for k in range(4))
            out.append(
                QrResult(
                    text=text,
                    raw_bytes=raw,
                    version=it.version,
                    ec_level=EcLevel(it.ec_level),
                    mask_pattern=it.mask_pattern,
                    corners=corners,
                    module_size_px=it.module_size_px,
                    confidence=it.confidence,
                    rs_errors_corrected=it.rs_errors_corrected,
                    rs_erasures_corrected=it.rs_erasures_corrected,
                    frames_used=it.frames_used,
                    decode_time_ms=it.decode_time_ms,
                    pipeline_stage=it.pipeline_stage.decode("ascii", errors="ignore"),
                )
            )
    finally:
        lib.neonqr_result_list_free(ctypes.byref(rlist))
    return out


def _extract_image_buffer(image) -> Tuple[bytes, int, int, int, PixelFormat]:
    # Support PIL.Image.Image directly
    if hasattr(image, "mode") and hasattr(image, "size") and hasattr(image, "tobytes"):
        w, h = image.size
        if image.mode == "L":
            return image.tobytes(), w, h, w, PixelFormat.GRAY8
        if image.mode == "RGB":
            return image.tobytes(), w, h, w * 3, PixelFormat.RGB24
        if image.mode == "RGBA":
            return image.tobytes(), w, h, w * 4, PixelFormat.RGBA32
        img_l = image.convert("L")
        return img_l.tobytes(), w, h, w, PixelFormat.GRAY8
    # Support NumPy ndarray directly
    if hasattr(image, "shape") and hasattr(image, "tobytes"):
        h, w = image.shape[0], image.shape[1]
        if len(image.shape) == 2:
            return image.tobytes(), w, h, w, PixelFormat.GRAY8
        c = image.shape[2]
        if c == 3:
            return image.tobytes(), w, h, w * 3, PixelFormat.RGB24
        if c == 4:
            return image.tobytes(), w, h, w * 4, PixelFormat.RGBA32
    raise TypeError("Expected PIL.Image, NumPy ndarray, or pass raw bytes via scan_raw()")


class Scanner:
    def __init__(self, lib_path: Optional[str] = None) -> None:
        self._lib = _load_library(lib_path)
        self._handle = self._lib.neonqr_scanner_create()

    def __del__(self) -> None:
        if getattr(self, "_handle", None):
            self._lib.neonqr_scanner_destroy(self._handle)
            self._handle = None

    @property
    def simd_backend(self) -> str:
        return self._lib.neonqr_simd_backend().decode("ascii")

    def scan_raw(
        self,
        data: bytes,
        width: int,
        height: int,
        stride: int = 0,
        fmt: PixelFormat = PixelFormat.GRAY8,
        mode: ScanMode = ScanMode.BALANCED,
        max_codes: int = 0,
    ) -> List[QrResult]:
        opts = self._lib.neonqr_default_options()
        opts.mode = int(mode)
        opts.max_codes = int(max_codes)
        rlist = _ResultList()
        buf = ctypes.create_string_buffer(data, len(data))
        self._lib.neonqr_scanner_scan(
            self._handle,
            buf,
            width,
            height,
            stride,
            int(fmt),
            ctypes.byref(opts),
            ctypes.byref(rlist),
        )
        return _unpack_results(self._lib, rlist)

    def scan(
        self, image, mode: ScanMode = ScanMode.BALANCED, max_codes: int = 0
    ) -> List[QrResult]:
        buf, w, h, stride, fmt = _extract_image_buffer(image)
        return self.scan_raw(buf, w, h, stride, fmt, mode, max_codes)


class MultiFrameScanner:
    def __init__(self, max_history_frames: int = 16, lib_path: Optional[str] = None) -> None:
        self._lib = _load_library(lib_path)
        self._handle = self._lib.neonqr_multiframe_create(max_history_frames)

    def __del__(self) -> None:
        if getattr(self, "_handle", None):
            self._lib.neonqr_multiframe_destroy(self._handle)
            self._handle = None

    def reset(self) -> None:
        self._lib.neonqr_multiframe_reset(self._handle)

    def push_frame(
        self, image, mode: ScanMode = ScanMode.ROBUST, max_codes: int = 1
    ) -> List[QrResult]:
        buf, w, h, stride, fmt = _extract_image_buffer(image)
        opts = self._lib.neonqr_default_options()
        opts.mode = int(mode)
        opts.max_codes = int(max_codes)
        rlist = _ResultList()
        cbuf = ctypes.create_string_buffer(buf, len(buf))
        self._lib.neonqr_multiframe_push(
            self._handle,
            cbuf,
            w,
            h,
            stride,
            int(fmt),
            ctypes.byref(opts),
            ctypes.byref(rlist),
        )
        return _unpack_results(self._lib, rlist)

    def scan_sequence(
        self, frames: Sequence, mode: ScanMode = ScanMode.ROBUST, max_codes: int = 1
    ) -> List[QrResult]:
        self.reset()
        for f in frames:
            res = self.push_frame(f, mode=mode, max_codes=max_codes)
            if res:
                return res
        return []
