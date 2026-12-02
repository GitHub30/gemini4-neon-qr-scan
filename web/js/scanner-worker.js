/**
 * Dedicated Web Worker for libneonqr WebAssembly SIMD128 + optional WebGPU decoding.
 * Fixes H-2 (Shift-JIS/rawHex decoding), H-3 (strict FIFO serialization queue),
 * H-4 (retryable init + 4MP cap + buffer release), and M-6 (returns exact frame width/height).
 */

import { WebGpuGrayPreprocessor } from "./webgpu-preproc.js";

const MAX_DIM = 4096;
const MAX_PIXELS = 4194304; // 4 MP hard cap matching wasm/neonqr_wasm.cpp

let wasmMod = null;
let wasmInitPromise = null;
let wasmBaseName = "neonqr-scalar";
let backendName = "WASM";
let gpuPreproc = null;
let offCanvas = null;
let offCtx = null;

// Strict serial execution queue so Wasm linear memory & WebGPU staging buffers never race!
let taskChain = Promise.resolve();
let latestCameraJobId = 0;

function extractBitmapRgba(bitmap, targetW, targetH) {
  let w = Number.isInteger(targetW) && targetW >= 15 ? targetW : bitmap.width;
  let h = Number.isInteger(targetH) && targetH >= 15 ? targetH : bitmap.height;
  // Enforce hard Wasm limits (4096 max dim, 4 MP max pixels)
  const dimScale = Math.min(1, MAX_DIM / Math.max(w, h));
  if (dimScale < 1) {
    w = Math.max(15, Math.round(w * dimScale));
    h = Math.max(15, Math.round(h * dimScale));
  }
  if (w * h > MAX_PIXELS) {
    const pxScale = Math.sqrt(MAX_PIXELS / (w * h));
    w = Math.max(15, Math.floor(w * pxScale));
    h = Math.max(15, Math.floor(h * pxScale));
  }
  if (!offCanvas) {
    offCanvas = new OffscreenCanvas(w, h);
    offCtx = offCanvas.getContext("2d", { willReadFrequently: true, alpha: false });
  }
  if (offCanvas.width !== w || offCanvas.height !== h) {
    offCanvas.width = w;
    offCanvas.height = h;
  }
  offCtx.imageSmoothingEnabled = true;
  offCtx.imageSmoothingQuality = "high";
  offCtx.drawImage(bitmap, 0, 0, w, h);
  const rgba = offCtx.getImageData(0, 0, w, h).data;
  return { rgba, width: w, height: h };
}

/**
 * Ultra-fast (<0.1 ms) subsampled Laplacian sharpness & luminance metric on the
 * center 50% ROI, computed off the main thread for closed-loop Auto-Focus.
 */
function computeCenterMetrics(rgba, w, h) {
  if (w < 16 || h < 16) return { sharpness: 0, meanLuma: 0 };
  const d = Math.max(w, h) > 1440 ? 2 : 1;
  const x0 = Math.max(d, Math.floor(w * 0.25));
  const x1 = Math.min(w - d - 1, Math.floor(w * 0.75));
  const y0 = Math.max(d, Math.floor(h * 0.25));
  const y1 = Math.min(h - d - 1, Math.floor(h * 0.75));
  const span = Math.max(1, Math.min(x1 - x0, y1 - y0));
  const step = Math.max(2, Math.floor(span / 32));
  const rowStride = w * 4;
  const dx4 = d * 4;
  const dyRow = d * rowStride;

  let sumLap = 0;
  let sumLuma = 0;
  let count = 0;

  for (let y = y0; y <= y1; y += step) {
    const row = y * rowStride;
    for (let x = x0; x <= x1; x += step) {
      const idx = row + x * 4;
      const c = (rgba[idx] * 77 + rgba[idx + 1] * 150 + rgba[idx + 2] * 29) >> 8;
      const il = idx - dx4;
      const ir = idx + dx4;
      const iu = idx - dyRow;
      const idn = idx + dyRow;
      const l = (rgba[il] * 77 + rgba[il + 1] * 150 + rgba[il + 2] * 29) >> 8;
      const r = (rgba[ir] * 77 + rgba[ir + 1] * 150 + rgba[ir + 2] * 29) >> 8;
      const u = (rgba[iu] * 77 + rgba[iu + 1] * 150 + rgba[iu + 2] * 29) >> 8;
      const dn = (rgba[idn] * 77 + rgba[idn + 1] * 150 + rgba[idn + 2] * 29) >> 8;
      sumLap += Math.abs(2 * c - l - r) + Math.abs(2 * c - u - dn);
      sumLuma += c;
      count += 1;
    }
  }
  if (!count) return { sharpness: 0, meanLuma: 0 };
  return {
    sharpness: sumLap / count,
    meanLuma: sumLuma / count,
  };
}

function supportsWasmSimd() {
  try {
    return WebAssembly.validate(
      new Uint8Array([
        0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
        0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7b,
        0x03, 0x02, 0x01, 0x00,
        0x0a, 0x0a, 0x01, 0x08, 0x00, 0x41, 0x00, 0xfd, 0x0f, 0xfd, 0x62, 0x0b,
      ])
    );
  } catch {
    return false;
  }
}

async function ensureWasm() {
  if (wasmMod) return wasmMod;
  if (!wasmInitPromise) {
    wasmInitPromise = (async () => {
      try {
        const hasSimd = supportsWasmSimd();
        wasmBaseName = hasSimd ? "neonqr-simd" : "neonqr-scalar";
        const base = new URL("../wasm/", import.meta.url);
        const jsUrl = new URL(`${wasmBaseName}.js`, base).href;
        const wasmUrl = new URL(`${wasmBaseName}.wasm`, base).href;

        const { default: createNeonQrModule } = await import(jsUrl);
        const mod = await createNeonQrModule({
          locateFile: (p) => (p.endsWith(".wasm") ? wasmUrl : new URL(p, base).href),
        });
        wasmMod = mod;
        const ptr = mod._neonqr_wasm_backend();
        backendName = mod.UTF8ToString(ptr);
        return mod;
      } catch (err) {
        // Clear poisoned promise so future attempts can retry (H-4)
        wasmInitPromise = null;
        throw err;
      }
    })();
  }
  return wasmInitPromise;
}

function hexToBytes(hex) {
  const len = Math.floor(hex.length / 2);
  const out = new Uint8Array(len);
  for (let i = 0; i < len; i += 1) {
    out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

function decodeRawBytesFallback(hex) {
  const bytes = hexToBytes(hex);
  for (const enc of ["shift_jis", "iso-8859-1"]) {
    try {
      return new TextDecoder(enc, { fatal: enc === "shift_jis" }).decode(bytes);
    } catch {
      // Try next encoding
    }
  }
  return new TextDecoder("utf-8").decode(bytes);
}

function readJsonResults(mod) {
  const ptr = mod._neonqr_wasm_result_ptr();
  const len = mod._neonqr_wasm_result_len();
  if (!ptr || !len) return [];
  const bytes = mod.HEAPU8.subarray(ptr, ptr + len);
  const jsonText = new TextDecoder("utf-8").decode(bytes);
  const parsed = JSON.parse(jsonText);
  for (const item of parsed) {
    if (item && typeof item.rawHex === "string" && item.rawHex.length > 0) {
      item.text = decodeRawBytesFallback(item.rawHex);
      delete item.rawHex;
    }
  }
  return parsed;
}

async function processMessage(msg) {
  if (msg.type === "init") {
    try {
      await ensureWasm();
      const gpuSupported = typeof navigator !== "undefined" && Boolean(navigator.gpu);
      const offscreen = typeof OffscreenCanvas !== "undefined";
      self.postMessage({
        type: "ready",
        backend: backendName,
        wasmBaseName,
        gpuSupported,
        offscreen,
      });
    } catch (err) {
      self.postMessage({
        type: "error",
        id: msg.id || 0,
        fatal: true,
        error: err && err.message ? err.message : "Wasm initialization failed",
      });
    }
    return;
  }

  if (msg.type === "mf_reset") {
    try {
      if (wasmMod) wasmMod._neonqr_wasm_mf_reset();
    } catch {
      // Ignore
    }
    return;
  }

  if (msg.type === "release") {
    try {
      if (wasmMod && wasmMod._neonqr_wasm_release_buffers) {
        wasmMod._neonqr_wasm_release_buffers();
      }
      if (gpuPreproc) {
        gpuPreproc.destroy();
        gpuPreproc = null;
      }
      offCanvas = null;
      offCtx = null;
    } catch {
      // Ignore
    }
    return;
  }

  if (msg.type === "scan") {
    const { id, sessionId, isImage, mode, maxCodes, tryInverted, multiFrame, useWebGpu, bitmap } = msg;
    let width = msg.width;
    let height = msg.height;

    // Drop superseded live-camera frames if a newer camera frame arrived while queued
    if (!isImage && id < latestCameraJobId) {
      if (bitmap && typeof bitmap.close === "function") bitmap.close();
      self.postMessage({
        type: "result",
        id,
        sessionId,
        isImage: false,
        width: width || 0,
        height: height || 0,
        results: [],
        backend: backendName,
        ms: 0,
      });
      return;
    }

    try {
      let rgba;
      if (bitmap) {
        try {
          const extracted = extractBitmapRgba(bitmap, width, height);
          rgba = extracted.rgba;
          width = extracted.width;
          height = extracted.height;
        } finally {
          if (typeof bitmap.close === "function") bitmap.close();
        }
      } else {
        if (
          !Number.isInteger(width) ||
          !Number.isInteger(height) ||
          width < 15 ||
          height < 15 ||
          width > MAX_DIM ||
          height > MAX_DIM ||
          width * height > MAX_PIXELS
        ) {
          self.postMessage({
            type: "result",
            id,
            sessionId,
            isImage: Boolean(isImage),
            width: width || 0,
            height: height || 0,
            results: [],
            backend: backendName,
            ms: 0,
          });
          return;
        }
        rgba = new Uint8Array(msg.rgbaBuffer);
      }

      if (!rgba || rgba.byteLength < width * height * 4) {
        self.postMessage({
          type: "result",
          id,
          sessionId,
          isImage: Boolean(isImage),
          width: width || 0,
          height: height || 0,
          results: [],
          backend: backendName,
          ms: 0,
        });
        return;
      }

      const mod = await ensureWasm();
      const t0 = performance.now();

      const metrics = !isImage ? computeCenterMetrics(rgba, width, height) : null;

      let usedGpu = false;
      let grayFromGpu = null;
      if (useWebGpu) {
        if (!gpuPreproc) gpuPreproc = new WebGpuGrayPreprocessor();
        if (await gpuPreproc.init()) {
          grayFromGpu = await gpuPreproc.rgbaToGray(rgba, width, height);
          if (grayFromGpu) usedGpu = true;
        }
      }

      let count = 0;
      if (usedGpu && grayFromGpu) {
        const ptr = mod._neonqr_wasm_get_input_buf(grayFromGpu.byteLength);
        if (!ptr) throw new Error("Wasm buffer allocation failed");
        mod.HEAPU8.set(grayFromGpu, ptr);
        count = multiFrame
          ? mod._neonqr_wasm_mf_push_gray(width, height, mode, maxCodes, tryInverted ? 1 : 0)
          : mod._neonqr_wasm_scan_gray(width, height, mode, maxCodes, tryInverted ? 1 : 0);
      } else {
        const ptr = mod._neonqr_wasm_get_input_buf(width * height * 4);
        if (!ptr) throw new Error("Wasm buffer allocation failed");
        mod.HEAPU8.set(rgba.subarray(0, width * height * 4), ptr);
        count = multiFrame
          ? mod._neonqr_wasm_mf_push_rgba(width, height, mode, maxCodes, tryInverted ? 1 : 0)
          : mod._neonqr_wasm_scan_rgba(width, height, mode, maxCodes, tryInverted ? 1 : 0);
      }

      const results = count > 0 ? readJsonResults(mod) : [];
      const ms = performance.now() - t0;

      self.postMessage({
        type: "result",
        id,
        sessionId,
        isImage: Boolean(isImage),
        width,
        height,
        results,
        sharpness: metrics ? metrics.sharpness : null,
        meanLuma: metrics ? metrics.meanLuma : null,
        backend: usedGpu ? `WebGPU + ${backendName}` : backendName,
        ms,
      });
    } catch (err) {
      const fatal = err instanceof WebAssembly.RuntimeError;
      self.postMessage({
        type: "error",
        id,
        sessionId,
        isImage: Boolean(isImage),
        fatal,
        error: err && err.message ? err.message : "Decode error",
      });
    }
  }
}

self.addEventListener("message", (ev) => {
  const msg = ev.data;
  if (!msg || typeof msg !== "object") return;
  if (msg.type === "scan" && !msg.isImage && typeof msg.id === "number") {
    latestCameraJobId = Math.max(latestCameraJobId, msg.id);
  }
  taskChain = taskChain.then(() => processMessage(msg)).catch(() => {});
});
