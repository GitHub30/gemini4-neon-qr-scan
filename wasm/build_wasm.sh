#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${ROOT_DIR}/web/wasm"
mkdir -p "${OUT_DIR}"

SOURCES=(
  "${ROOT_DIR}/src/simd_ops.cpp"
  "${ROOT_DIR}/src/finder_detector.cpp"
  "${ROOT_DIR}/src/geometry.cpp"
  "${ROOT_DIR}/src/equalizer.cpp"
  "${ROOT_DIR}/src/qr_decoder.cpp"
  "${ROOT_DIR}/src/scanner.cpp"
  "${ROOT_DIR}/src/multiframe_scanner.cpp"
  "${ROOT_DIR}/wasm/neonqr_wasm.cpp"
)

COMMON_FLAGS=(
  -std=c++20
  -O3
  -fno-exceptions
  -fno-rtti
  -I"${ROOT_DIR}/include"
  -I"${ROOT_DIR}/src"
  -sMODULARIZE=1
  -sEXPORT_ES6=1
  -sEXPORT_NAME=createNeonQrModule
  -sENVIRONMENT=worker,web
  -sFILESYSTEM=0
  -sALLOW_MEMORY_GROWTH=1
  -sINITIAL_MEMORY=16777216
  -sMAXIMUM_MEMORY=268435456
  -sASSERTIONS=0
  -sMALLOC=emmalloc
  "-sEXPORTED_FUNCTIONS=[\"_neonqr_wasm_backend\",\"_neonqr_wasm_get_input_buf\",\"_neonqr_wasm_release_buffers\",\"_neonqr_wasm_scan_rgba\",\"_neonqr_wasm_scan_gray\",\"_neonqr_wasm_mf_reset\",\"_neonqr_wasm_mf_push_rgba\",\"_neonqr_wasm_mf_push_gray\",\"_neonqr_wasm_result_ptr\",\"_neonqr_wasm_result_len\"]"
  "-sEXPORTED_RUNTIME_METHODS=[\"UTF8ToString\",\"HEAPU8\"]"
)

echo "Building WebAssembly SIMD128 module..."
em++ "${SOURCES[@]}" "${COMMON_FLAGS[@]}" -msimd128 -o "${OUT_DIR}/neonqr-simd.js"

echo "Building WebAssembly Scalar fallback module..."
em++ "${SOURCES[@]}" "${COMMON_FLAGS[@]}" -o "${OUT_DIR}/neonqr-scalar.js"

ls -lh "${OUT_DIR}"
