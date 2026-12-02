/**
 * NeonQR Camera & Image QR Scanner Application (Security & Lifecycle Hardened)
 * - Race-condition-free camera state machine (Start/Stop/Flip/Ended/Visibility/Debounce).
 * - Lazy Web Worker + WebAssembly SIMD128 (0 KB Wasm downloaded until scan begins).
 * - Multi-Frame Temporal Fusion (768px cap enabling live 2x Drizzle SR) + optional WebGPU.
 * - Fullscreen PWA support (Standard + WebKit Fullscreen API + CSS fallback + in-stage toast).
 * - Zero innerHTML with QR data; strict payload sanitization, secret masking, clickjacking &
 *   decompression-bomb protection, tapjacking guard, and accessible inert/focus-trap modal.
 */

import { analyzePayload } from "./qr-payload.js";

const STORAGE_PREFIX = "neonqr_g4_";
const MAX_UPLOAD_EDGE = 2048;
const MAX_IMAGE_BYTES = 25 * 1024 * 1024; // 25 MB upload cap (M-3)
const MAX_IMAGE_PIXELS = 50_000_000; // 50 MP decompression-bomb guard (M-3)
const MAX_IMAGE_SIDE = 20000;
const MAX_SESSION_HISTORY = 30;
const DEDUP_COOLDOWN_MS = 2500;
const START_DEBOUNCE_MS = 350;
const TAPJACK_GUARD_MS = 500;

const RES_PRESETS = {
  uhd: { width: 3840, height: 2160 },
  fhd: { width: 1920, height: 1080 },
  hd: { width: 1280, height: 720 },
};

const RES_CASCADE = {
  uhd: [
    { width: 3840, height: 2160 },
    { width: 2560, height: 1440 },
    { width: 1920, height: 1080 },
    { width: 1280, height: 720 },
  ],
  fhd: [
    { width: 1920, height: 1080 },
    { width: 1280, height: 720 },
  ],
  hd: [{ width: 1280, height: 720 }],
};

function loadStrings() {
  const el = document.getElementById("i18n-data");
  if (!el) return {};
  try {
    return JSON.parse(el.textContent || "{}");
  } catch {
    return {};
  }
}

const I18N = loadStrings();
const T = (key, fallback = "") => (Object.prototype.hasOwnProperty.call(I18N, key) ? I18N[key] : fallback || key);

const ROOT_PREFIX = document.documentElement.dataset.root || "./";

function getPageLangCode() {
  const raw = (document.documentElement.lang || "ja").toLowerCase();
  if (raw.startsWith("en")) return "en";
  if (raw.startsWith("zh")) return "zh";
  if (raw.startsWith("ko")) return "ko";
  if (raw.startsWith("vi")) return "vi";
  return "ja";
}

// DOM references
const els = {
  header: document.querySelector(".site-header"),
  main: document.getElementById("main-content"),
  footer: document.querySelector(".site-footer"),
  langSelect: document.getElementById("lang-select"),
  btnTheme: document.getElementById("btn-theme"),
  btnInstall: document.getElementById("btn-install"),
  scannerCard: document.getElementById("scanner-card"),
  viewport: document.getElementById("viewport-frame"),
  video: document.getElementById("camera-video"),
  overlay: document.getElementById("overlay-canvas"),
  focusRing: document.getElementById("focus-ring"),
  fsToast: document.getElementById("fs-toast"),
  hudBackend: document.getElementById("hud-backend"),
  btnAf: document.getElementById("btn-af"),
  btnTorch: document.getElementById("btn-torch"),
  btnFlip: document.getElementById("btn-flip"),
  btnFullscreen: document.getElementById("btn-fullscreen"),
  zoomWrap: document.getElementById("stage-zoom"),
  zoomRange: document.getElementById("zoom-range"),
  zoomValue: document.getElementById("zoom-value"),
  btnZoomMode: document.getElementById("btn-zoom-mode"),
  btnCamera: document.getElementById("btn-camera"),
  btnUpload: document.getElementById("btn-upload"),
  fileInput: document.getElementById("file-input"),
  modeButtons: Array.from(document.querySelectorAll("[data-scan-mode]")),
  chkContinuous: document.getElementById("chk-continuous"),
  chkMultiQr: document.getElementById("chk-multi-qr"),
  chkSound: document.getElementById("chk-sound"),
  chkWebGpu: document.getElementById("chk-webgpu"),
  webGpuLabel: document.getElementById("webgpu-toggle-wrap"),
  resSelect: document.getElementById("res-select"),
  statusBanner: document.getElementById("status-banner"),
  resultContainer: document.getElementById("result-container"),
  historyList: document.getElementById("history-list"),
  historyEmpty: document.getElementById("history-empty"),
  btnClearHistory: document.getElementById("btn-clear-history"),
  modalBackdrop: document.getElementById("result-modal"),
  modalBody: document.getElementById("modal-body"),
  btnModalClose: document.getElementById("btn-modal-close"),
};

// Application state
const state = {
  cameraStatus: "idle", // idle | starting | active
  cameraStartAt: 0,
  sessionId: 0,
  stream: null,
  track: null,
  facingMode: "environment",
  videoDevices: [],
  activeDeviceId: null,
  resPreset: "uhd", // uhd (4K max) | fhd (1080p) | hd (720p)
  streamWidth: 0,
  streamHeight: 0,
  lastBackend: "",
  lastMs: null,
  torchOn: false,
  autoFocusOn: true,
  focusCaps: null, // { modes, hasSingleShot, hasContinuous, hasManual, hasPoi, distance }
  afHunting: false,
  afPulseTimer: 0,
  afZoomTimer: 0,
  afRingTimer: 0,
  afLastTriggerAt: 0,
  afBlurryStreak: 0,
  afSharpnessPeak: 0,
  afLastLuma: null,
  afFailedPulses: 0,
  cdaf: null,
  hwZoomCaps: null, // { min, max, step } if track supports hardware zoom
  zoomMode: "crop", // "crop" (lossless HD sensor crop) | "hw" (optical/hardware zoom)
  digitalZoom: 1,
  hwZoom: 1,
  zoomPending: false,
  zoomDesired: null,
  activePinchDist: 0,
  activePinchStartZoom: 1,
  lastFrameCrop: null,
  worker: null,
  workerReady: false,
  workerOffscreen: false,
  cameraInFlight: 0,
  imageInFlight: 0,
  unsolvedFrames: 0,
  jobSeq: 0,
  scanMode: "balanced", // fast | balanced | multiframe
  continuous: false,
  multiQr: false,
  soundOn: false,
  useWebGpu: false,
  rafId: 0,
  vfcId: 0,
  lastScanDispatchAt: 0,
  captureCanvas: null,
  captureCtx: null,
  lastOverlayClearTimer: 0,
  fsToastTimer: 0,
  lastSeenPayloadAt: new Map(),
  history: [], // Kept in RAM only so secrets (Wi-Fi/OTP/URL passwords) never hit shared-origin storage
  modalOpen: false,
  modalSensitive: false,
  lastFocusedBeforeModal: null,
  secretResetters: new Set(),
  deferredInstallPrompt: null,
  audioCtx: null,
};

function safeGetPref(key, fallback) {
  try {
    const v = localStorage.getItem(STORAGE_PREFIX + key);
    return v !== null ? v : fallback;
  } catch {
    return fallback;
  }
}

function safeSetPref(key, val) {
  try {
    localStorage.setItem(STORAGE_PREFIX + key, String(val));
  } catch {
    // Ignore storage errors in private browsing
  }
}

function setStatus(message, tone = "neutral") {
  if (!els.statusBanner) return;
  els.statusBanner.textContent = message;
  els.statusBanner.className =
    "status-banner" + (tone === "ok" ? " is-ok" : tone === "warn" ? " is-warn" : tone === "error" ? " is-error" : "");
}

function syncScrollLock() {
  const locked = Boolean(state.modalOpen || (els.scannerCard && els.scannerCard.classList.contains("is-fullscreen")));
  document.body.classList.toggle("scroll-locked", locked);
}

// =========================================================================
// Theme (Light / Dark + live OS prefers-color-scheme sync)
// =========================================================================
function applyTheme(theme) {
  const dark = theme === "dark";
  document.documentElement.setAttribute("data-theme", dark ? "dark" : "light");
  if (els.btnTheme) {
    els.btnTheme.setAttribute("aria-pressed", String(dark));
    els.btnTheme.setAttribute(
      "aria-label",
      dark ? T("theme_to_light", "Switch to Light Mode") : T("theme_to_dark", "Switch to Dark Mode")
    );
    const label = els.btnTheme.querySelector("[data-theme-label]");
    if (label) label.textContent = dark ? T("theme_dark", "Dark") : T("theme_light", "Light");
  }
  const metaTheme = document.querySelector('meta[name="theme-color"]');
  if (metaTheme) metaTheme.setAttribute("content", dark ? "#0b0f14" : "#f6f8fa");
}

function initTheme() {
  const current = document.documentElement.getAttribute("data-theme") || "light";
  applyTheme(current);
  if (els.btnTheme) {
    els.btnTheme.addEventListener("click", () => {
      const next = document.documentElement.getAttribute("data-theme") === "dark" ? "light" : "dark";
      safeSetPref("theme", next);
      applyTheme(next);
    });
  }
  // Follow OS theme changes when user has not set an explicit preference (L-4)
  if (window.matchMedia) {
    const mq = window.matchMedia("(prefers-color-scheme: dark)");
    const onMqChange = (ev) => {
      const explicit = safeGetPref("theme", "");
      if (explicit !== "dark" && explicit !== "light") {
        applyTheme(ev.matches ? "dark" : "light");
      }
    };
    if (typeof mq.addEventListener === "function") mq.addEventListener("change", onMqChange);
  }
}

// =========================================================================
// Language Dropdown Navigation (ja / en / zh / ko / vi) + BFCache sync
// =========================================================================
function syncLanguageDropdown() {
  if (!els.langSelect) return;
  els.langSelect.value = getPageLangCode();
}

function initLanguageMenu() {
  if (!els.langSelect) return;
  syncLanguageDropdown();
  window.addEventListener("pageshow", syncLanguageDropdown);
  els.langSelect.addEventListener("change", () => {
    const lang = els.langSelect.value;
    const allowed = new Set(["ja", "en", "zh", "ko", "vi"]);
    if (!allowed.has(lang)) return;
    stopCamera();
    const target = lang === "ja" ? ROOT_PREFIX : `${ROOT_PREFIX}${lang}/`;
    window.location.assign(target);
  });
}

// =========================================================================
// Gentle Scan Confirmation Beep (Web Audio API unlocked on user gesture)
// =========================================================================
function unlockAudio() {
  if (!state.soundOn) return;
  try {
    const Ctor = window.AudioContext || window.webkitAudioContext;
    if (!Ctor) return;
    if (!state.audioCtx) state.audioCtx = new Ctor();
    if (state.audioCtx.state === "suspended") {
      state.audioCtx.resume().catch(() => {});
    }
  } catch {
    // Ignore audio errors
  }
}

function closeAudio() {
  if (!state.audioCtx) return;
  try {
    state.audioCtx.close().catch(() => {});
  } catch {
    // Ignore
  }
  state.audioCtx = null;
}

function playScanFeedback() {
  if (navigator.vibrate) {
    try {
      navigator.vibrate(35);
    } catch {
      // Ignore
    }
  }
  if (!state.soundOn) return;
  try {
    const Ctor = window.AudioContext || window.webkitAudioContext;
    if (!Ctor) return;
    if (!state.audioCtx) state.audioCtx = new Ctor();
    if (state.audioCtx.state === "suspended") {
      state.audioCtx.resume().catch(() => {});
    }
    const osc = state.audioCtx.createOscillator();
    const gain = state.audioCtx.createGain();
    osc.type = "sine";
    osc.frequency.setValueAtTime(1046.5, state.audioCtx.currentTime);
    gain.gain.setValueAtTime(0.08, state.audioCtx.currentTime);
    gain.gain.exponentialRampToValueAtTime(0.001, state.audioCtx.currentTime + 0.11);
    osc.connect(gain);
    gain.connect(state.audioCtx.destination);
    osc.start();
    osc.stop(state.audioCtx.currentTime + 0.12);
  } catch {
    // Ignore audio errors
  }
}

// =========================================================================
// Lazy Web Worker + WebAssembly SIMD128 Engine (Fatal Recovery + SW Warming)
// =========================================================================
function resetWorker() {
  if (state.worker) {
    try {
      state.worker.terminate();
    } catch {
      // Ignore
    }
  }
  state.worker = null;
  state.workerReady = false;
  state.workerOffscreen = false;
  state.cameraInFlight = 0;
  state.imageInFlight = 0;
}

function warmWasmInServiceWorker(baseName) {
  if (!baseName || !("serviceWorker" in navigator)) return;
  const send = (sw) => {
    if (!sw) return;
    try {
      sw.postMessage({ type: "WARM_WASM", baseName });
    } catch {
      // Ignore
    }
  };
  if (navigator.serviceWorker.controller) {
    send(navigator.serviceWorker.controller);
  } else {
    navigator.serviceWorker.ready
      .then((reg) => send(reg.active))
      .catch(() => {});
  }
}

function updateHudBadge(backend = null, ms = null) {
  if (backend) state.lastBackend = backend;
  if (typeof ms === "number" && Number.isFinite(ms)) state.lastMs = ms;
  if (!els.hudBackend) return;
  const parts = [];
  if (state.cameraStatus === "active" && state.streamWidth > 0 && state.streamHeight > 0) {
    const zVal = state.zoomMode === "crop" ? state.digitalZoom : state.hwZoom;
    const zTag = Math.abs(zVal - 1) > 0.04 ? ` (${state.zoomMode === "crop" ? "HD " : ""}${zVal.toFixed(1)}x)` : "";
    parts.push(`${state.streamWidth}×${state.streamHeight}${zTag}`);
  }
  parts.push(state.lastBackend || "WASM SIMD128");
  if (state.lastMs !== null) {
    parts.push(`${Number(state.lastMs).toFixed(1)} ms`);
  }
  els.hudBackend.textContent = parts.join(" · ");
}

function ensureWorker() {
  if (state.worker) return state.worker;
  const workerUrl = new URL("./scanner-worker.js", import.meta.url);
  const w = new Worker(workerUrl, { type: "module" });
  state.worker = w;

  w.addEventListener("message", (ev) => {
    if (state.worker !== w) return;
    const msg = ev.data;
    if (!msg) return;

    if (msg.type === "ready") {
      state.workerReady = true;
      state.workerOffscreen = Boolean(msg.offscreen);
      updateHudBadge(msg.backend || "WASM", null);
      if (msg.gpuSupported && els.webGpuLabel) {
        els.webGpuLabel.hidden = false;
      }
      warmWasmInServiceWorker(msg.wasmBaseName);
      return;
    }

    if (msg.type === "error") {
      if (msg.isImage) {
        state.imageInFlight = Math.max(0, state.imageInFlight - 1);
      } else {
        state.cameraInFlight = Math.max(0, state.cameraInFlight - 1);
      }
      if (msg.fatal) {
        resetWorker();
        if (state.cameraStatus === "active" || state.cameraStatus === "starting") {
          stopCamera();
        }
        setStatus(T("err_wasm", "Failed to load WebAssembly decoder."), "error");
        return;
      }
      if (!msg.isImage && msg.sessionId !== undefined && msg.sessionId !== state.sessionId) {
        return;
      }
      setStatus(T("err_decode", "Scan error: ") + (msg.error || ""), "error");
      return;
    }

    if (msg.type === "result") {
      const isImage = Boolean(msg.isImage);
      if (isImage) {
        state.imageInFlight = Math.max(0, state.imageInFlight - 1);
      } else {
        state.cameraInFlight = Math.max(0, state.cameraInFlight - 1);
      }
      if (msg.backend) {
        updateHudBadge(msg.backend, Number(msg.ms || 0));
      }
      // Still-image uploads are independent of live camera sessions (M-3);
      // camera frames from stale sessions must be ignored!
      if (!isImage && msg.sessionId !== undefined && msg.sessionId !== state.sessionId) {
        return;
      }
      const results = msg.results || [];
      if (!isImage) {
        evaluateAutoFocus(msg.sessionId ?? state.sessionId, results, msg.sharpness, msg.meanLuma);
      }
      handleScanResults(results, msg.ms || 0, {
        isImage,
        frameWidth: msg.width || 0,
        frameHeight: msg.height || 0,
        frameCrop: isImage ? null : state.lastFrameCrop,
      });
    }
  });

  w.addEventListener("error", () => {
    if (state.worker !== w) return;
    resetWorker();
    if (state.cameraStatus === "active" || state.cameraStatus === "starting") {
      stopCamera();
    }
    setStatus(T("err_wasm", "Failed to load WebAssembly decoder."), "error");
  });

  w.postMessage({ type: "init" });
  return w;
}

// =========================================================================
// Overlay Drawing (Exact Worker Frame Coords -> Object-Fit: Cover + Zoom)
// =========================================================================
function clearOverlay() {
  clearTimeout(state.lastOverlayClearTimer);
  state.lastOverlayClearTimer = 0;
  if (!els.overlay) return;
  const ctx = els.overlay.getContext("2d");
  if (ctx) ctx.clearRect(0, 0, els.overlay.width, els.overlay.height);
}

function drawResultPolygons(results, srcW, srcH, frameCrop = null) {
  if (!els.overlay || !els.viewport) return;
  const rect = els.viewport.getBoundingClientRect();
  const dw = Math.max(1, Math.round(rect.width));
  const dh = Math.max(1, Math.round(rect.height));
  if (els.overlay.width !== dw || els.overlay.height !== dh) {
    els.overlay.width = dw;
    els.overlay.height = dh;
  }
  const ctx = els.overlay.getContext("2d");
  if (!ctx) return;
  ctx.clearRect(0, 0, dw, dh);
  if (!results.length || !srcW || !srcH) return;

  const useExactCrop = Boolean(frameCrop && frameCrop.vw > 0 && frameCrop.vh > 0 && frameCrop.sw > 0 && frameCrop.sh > 0);
  const coverScale = useExactCrop
    ? Math.max(dw / frameCrop.vw, dh / frameCrop.vh)
    : Math.max(dw / srcW, dh / srcH);
  const zScale = useExactCrop ? Math.max(1, frameCrop.digitalZoom || 1) : 1;
  const offsetX = (dw - srcW * coverScale) * 0.5;
  const offsetY = (dh - srcH * coverScale) * 0.5;

  ctx.lineWidth = 3;
  ctx.strokeStyle = "#2dd4bf";
  ctx.fillStyle = "rgba(45, 212, 191, 0.16)";

  for (const r of results) {
    if (!Array.isArray(r.corners) || r.corners.length !== 4) continue;
    ctx.beginPath();
    for (let i = 0; i < 4; i += 1) {
      let px;
      let py;
      if (useExactCrop) {
        const vx = frameCrop.sx + (r.corners[i][0] / srcW) * frameCrop.sw;
        const vy = frameCrop.sy + (r.corners[i][1] / srcH) * frameCrop.sh;
        px = dw * 0.5 + (vx - frameCrop.vw * 0.5) * coverScale * zScale;
        py = dh * 0.5 + (vy - frameCrop.vh * 0.5) * coverScale * zScale;
      } else {
        px = r.corners[i][0] * coverScale + offsetX;
        py = r.corners[i][1] * coverScale + offsetY;
      }
      if (i === 0) ctx.moveTo(px, py);
      else ctx.lineTo(px, py);
    }
    ctx.closePath();
    ctx.fill();
    ctx.stroke();
  }

  clearTimeout(state.lastOverlayClearTimer);
  state.lastOverlayClearTimer = setTimeout(clearOverlay, 900);
}

// =========================================================================
// Safe Formatting & Secret Masking Helpers (H-1, M-5)
// =========================================================================
function formatOriginForButton(origin) {
  if (!origin) return "";
  if (origin.length <= 56) return origin;
  // Preserve scheme prefix AND registrable domain tail so attackers cannot hide the true host
  return `${origin.slice(0, 18)}…${origin.slice(-34)}`;
}

function redactUrlCredentials(urlStr) {
  try {
    const u = new URL(urlStr);
    if (!u.password) return urlStr;
    u.password = "••••••";
    return u.href;
  } catch {
    return urlStr;
  }
}

function summarizeItemSafely(item) {
  const p = item.parsed;
  if (p.sensitive) {
    if (p.kind === "wifi") {
      return `[${T("kind_wifi", "Wi-Fi")}] ${p.wifi && p.wifi.ssid ? p.wifi.ssid : "••••••"}`;
    }
    if (p.kind === "otp") {
      const label = (p.otp && (p.otp.issuer || p.otp.label)) || "••••••";
      return `[${T("kind_otp", "2FA / OTP")}] ${label}`;
    }
    return `[${T(`kind_${p.kind}`, p.kind)}] ${redactUrlCredentials(p.displayText)}`;
  }
  return p.displayText;
}

function remaskAllSecrets() {
  for (const resetFn of state.secretResetters) {
    try {
      resetFn();
    } catch {
      // Ignore
    }
  }
}

function showFullscreenToast(item) {
  if (!els.fsToast) return;
  els.fsToast.textContent = summarizeItemSafely(item);
  els.fsToast.hidden = false;
  clearTimeout(state.fsToastTimer);
  state.fsToastTimer = setTimeout(() => {
    if (els.fsToast) els.fsToast.hidden = true;
  }, 2600);
}

// =========================================================================
// Safe DOM Rendering for Decoded Results & Modal (100% textContent!)
// =========================================================================
function buildResultElement(item, { inModal = false, tapjackGuard = false } = {}) {
  const parsed = item.parsed;
  const wrap = document.createElement("div");
  wrap.className = "result-box";

  // Type & warning tags
  const tagRow = document.createElement("div");
  tagRow.className = "result-type-row";

  const kindTag = document.createElement("span");
  kindTag.className = "type-tag" + (parsed.kind === "danger" ? " is-danger" : parsed.sensitive ? " is-warn" : "");
  kindTag.textContent = T(`kind_${parsed.kind}`, parsed.kind.toUpperCase());
  tagRow.appendChild(kindTag);

  if (parsed.sensitive) {
    const privTag = document.createElement("span");
    privTag.className = "type-tag is-warn";
    privTag.textContent = T("badge_session_only", "RAM-only (not stored)");
    tagRow.appendChild(privTag);
  }

  for (const wKey of parsed.warnings) {
    const wt = document.createElement("span");
    const isWarnOnly = wKey === "warn_punycode" || wKey === "warn_http_insecure" || wKey === "warn_local_network";
    wt.className = isWarnOnly ? "type-tag is-warn" : "type-tag is-danger";
    wt.textContent = T(wKey, wKey);
    tagRow.appendChild(wt);
  }
  wrap.appendChild(tagRow);

  // Structured Wi-Fi display (password masked by default; never leaked via generic Copy)
  if (parsed.kind === "wifi" && parsed.wifi) {
    const dl = document.createElement("dl");
    dl.className = "wifi-grid";
    const addRow = (k, v) => {
      const dt = document.createElement("dt");
      dt.textContent = k;
      const dd = document.createElement("dd");
      dd.textContent = v;
      dl.appendChild(dt);
      dl.appendChild(dd);
      return dd;
    };
    if (parsed.wifi.ssid) addRow("SSID", parsed.wifi.ssid);
    if (parsed.wifi.type) addRow(T("wifi_enc", "Security"), parsed.wifi.type);
    let passDd = null;
    if (parsed.wifi.password) {
      passDd = addRow(T("wifi_pass", "Password"), "••••••••");
    }
    wrap.appendChild(dl);

    if (parsed.wifi.password && passDd) {
      let revealed = false;
      const actRow = document.createElement("div");
      actRow.className = "result-actions";

      const btnReveal = document.createElement("button");
      btnReveal.type = "button";
      btnReveal.className = "btn btn-sm";
      btnReveal.textContent = T("btn_reveal", "Show Password");

      const hidePass = () => {
        revealed = false;
        passDd.textContent = "••••••••";
        btnReveal.textContent = T("btn_reveal", "Show Password");
      };
      state.secretResetters.add(hidePass);

      btnReveal.addEventListener("click", () => {
        revealed = !revealed;
        passDd.textContent = revealed ? parsed.wifi.password : "••••••••";
        btnReveal.textContent = revealed ? T("btn_hide", "Hide Password") : T("btn_reveal", "Show Password");
      });

      const btnCopyPass = document.createElement("button");
      btnCopyPass.type = "button";
      btnCopyPass.className = "btn btn-sm btn-primary";
      btnCopyPass.textContent = T("btn_copy_pass", "Copy Password");
      btnCopyPass.addEventListener("click", () => copyText(parsed.wifi.password, btnCopyPass));

      actRow.appendChild(btnReveal);
      actRow.appendChild(btnCopyPass);
      wrap.appendChild(actRow);
    }
  } else if (parsed.kind === "otp" && parsed.otp) {
    // Structured 2FA / TOTP display (secret ALWAYS masked by default - H-1)
    const dl = document.createElement("dl");
    dl.className = "wifi-grid";
    const addRow = (k, v) => {
      const dt = document.createElement("dt");
      dt.textContent = k;
      const dd = document.createElement("dd");
      dd.textContent = v;
      dl.appendChild(dt);
      dl.appendChild(dd);
      return dd;
    };
    if (parsed.otp.issuer) addRow(T("otp_issuer", "Issuer"), parsed.otp.issuer);
    if (parsed.otp.label) addRow(T("otp_account", "Account"), parsed.otp.label);
    const secretVal = parsed.otp.secret || parsed.displayText;
    const secretDd = addRow(T("otp_secret", "Secret"), "••••••••••••");
    wrap.appendChild(dl);

    let revealed = false;
    const actRow = document.createElement("div");
    actRow.className = "result-actions";

    const btnReveal = document.createElement("button");
    btnReveal.type = "button";
    btnReveal.className = "btn btn-sm";
    btnReveal.textContent = T("btn_reveal_secret", "Show Secret");

    const hideSecret = () => {
      revealed = false;
      secretDd.textContent = "••••••••••••";
      btnReveal.textContent = T("btn_reveal_secret", "Show Secret");
    };
    state.secretResetters.add(hideSecret);

    btnReveal.addEventListener("click", () => {
      revealed = !revealed;
      secretDd.textContent = revealed ? secretVal : "••••••••••••";
      btnReveal.textContent = revealed ? T("btn_hide_secret", "Hide Secret") : T("btn_reveal_secret", "Show Secret");
    });

    const btnCopySecret = document.createElement("button");
    btnCopySecret.type = "button";
    btnCopySecret.className = "btn btn-sm btn-primary";
    btnCopySecret.textContent = T("btn_copy_secret", "Copy Secret");
    btnCopySecret.addEventListener("click", () => copyText(secretVal, btnCopySecret));

    actRow.appendChild(btnReveal);
    actRow.appendChild(btnCopySecret);
    wrap.appendChild(actRow);
  } else {
    const pre = document.createElement("pre");
    pre.className = "result-payload";
    const isSecretUrl = parsed.kind === "url" && parsed.sensitive;
    pre.textContent = isSecretUrl ? redactUrlCredentials(parsed.displayText) : parsed.displayText;
    wrap.appendChild(pre);

    if (isSecretUrl) {
      let revealed = false;
      const btnReveal = document.createElement("button");
      btnReveal.type = "button";
      btnReveal.className = "btn btn-sm";
      btnReveal.textContent = T("btn_reveal", "Show Password");
      const hideUrlPass = () => {
        revealed = false;
        pre.textContent = redactUrlCredentials(parsed.displayText);
        btnReveal.textContent = T("btn_reveal", "Show Password");
      };
      state.secretResetters.add(hideUrlPass);
      btnReveal.addEventListener("click", () => {
        revealed = !revealed;
        pre.textContent = revealed ? parsed.displayText : redactUrlCredentials(parsed.displayText);
        btnReveal.textContent = revealed ? T("btn_hide", "Hide Password") : T("btn_reveal", "Show Password");
      });
      const rRow = document.createElement("div");
      rRow.className = "result-actions";
      rRow.appendChild(btnReveal);
      wrap.appendChild(rRow);
    }
  }

  // Technical telemetry
  const meta = document.createElement("div");
  meta.className = "result-meta";
  const parts = [
    `V${item.version}-${item.ec}`,
    `${Number(item.ms || 0).toFixed(1)} ms`,
    `${Number(item.modulePx || 0).toFixed(2)} px/mod`,
  ];
  if (item.frames > 1) parts.push(`${item.frames}f fused`);
  if (item.rsErrors > 0 || item.rsErasures > 0) {
    parts.push(`RS ${item.rsErrors}e/${item.rsErasures}er`);
  }
  meta.textContent = parts.join(" · ");
  wrap.appendChild(meta);

  // Safe action buttons (allowlist-only external link, safe copy, inspect)
  const actions = document.createElement("div");
  actions.className = "result-actions";

  if (parsed.safeUrl && (parsed.kind === "url" || parsed.kind === "tel" || parsed.kind === "email")) {
    const a = document.createElement("a");
    a.className = "btn btn-sm btn-primary";
    a.href = parsed.safeUrl;
    if (parsed.kind === "url") {
      a.target = "_blank";
      a.rel = "noopener noreferrer";
      a.append(document.createTextNode(`${T("btn_open_link", "Open Link")} (`));
      const originSpan = document.createElement("span");
      originSpan.className = "url-origin-ltr";
      originSpan.textContent = formatOriginForButton(parsed.origin);
      a.append(originSpan, document.createTextNode(")"));
    } else if (parsed.kind === "tel") {
      a.textContent = T("btn_call", "Call");
    } else {
      a.textContent = T("btn_email", "Send Email");
    }

    // Continuous-mode tapjacking stabilization guard (M-1)
    if (tapjackGuard && !inModal) {
      let guarded = true;
      a.setAttribute("aria-disabled", "true");
      a.tabIndex = -1;
      a.addEventListener("click", (ev) => {
        if (guarded) ev.preventDefault();
      });
      setTimeout(() => {
        guarded = false;
        a.removeAttribute("aria-disabled");
        a.removeAttribute("tabindex");
      }, TAPJACK_GUARD_MS);
    }

    actions.appendChild(a);
  }

  // Generic Copy: NEVER silently copy Wi-Fi passwords or 2FA secrets (H-1)
  if (parsed.kind === "wifi" && parsed.wifi) {
    if (parsed.wifi.ssid) {
      const btnCopySsid = document.createElement("button");
      btnCopySsid.type = "button";
      btnCopySsid.className = "btn btn-sm";
      btnCopySsid.textContent = T("btn_copy_ssid", "Copy SSID");
      btnCopySsid.addEventListener("click", () => copyText(parsed.wifi.ssid, btnCopySsid));
      actions.appendChild(btnCopySsid);
    }
  } else if (parsed.kind !== "otp") {
    const btnCopy = document.createElement("button");
    btnCopy.type = "button";
    btnCopy.className = "btn btn-sm";
    btnCopy.textContent = T("btn_copy", "Copy");
    const copyPayload = parsed.kind === "url" && parsed.sensitive ? redactUrlCredentials(parsed.displayText) : parsed.displayText;
    btnCopy.addEventListener("click", () => copyText(copyPayload, btnCopy));
    actions.appendChild(btnCopy);
  }

  if (!inModal) {
    const btnInspect = document.createElement("button");
    btnInspect.type = "button";
    btnInspect.className = "btn btn-sm";
    btnInspect.textContent = T("btn_details", "Details");
    btnInspect.addEventListener("click", () => openResultModal(item));
    actions.appendChild(btnInspect);
  }

  wrap.appendChild(actions);
  return wrap;
}

async function copyText(text, btn) {
  try {
    await navigator.clipboard.writeText(text);
    if (!btn.dataset.origLabel) {
      btn.dataset.origLabel = btn.textContent;
    }
    btn.textContent = T("copied", "Copied!");
    clearTimeout(btn._copyTimer);
    btn._copyTimer = setTimeout(() => {
      btn.textContent = btn.dataset.origLabel || T("btn_copy", "Copy");
    }, 1400);
  } catch {
    setStatus(T("err_copy", "Clipboard copy failed."), "warn");
  }
}

function renderActiveResults(items, { tapjackGuard = false } = {}) {
  if (!els.resultContainer) return;
  if (!state.modalOpen) {
    state.secretResetters.clear();
  }
  const nodes = items.map((item) => buildResultElement(item, { inModal: false, tapjackGuard }));
  els.resultContainer.replaceChildren(...nodes);
}

function renderHistory() {
  if (!els.historyList || !els.historyEmpty) return;
  els.historyList.replaceChildren();
  els.historyEmpty.hidden = state.history.length > 0;
  if (els.btnClearHistory) els.btnClearHistory.hidden = state.history.length === 0;

  for (const item of state.history) {
    const li = document.createElement("li");
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "history-item";
    btn.addEventListener("click", () => openResultModal(item));

    const txt = document.createElement("span");
    txt.className = "history-text";
    txt.textContent = summarizeItemSafely(item);

    const tm = document.createElement("span");
    tm.className = "history-time";
    tm.textContent = item.timeStr;

    btn.appendChild(txt);
    btn.appendChild(tm);
    li.appendChild(btn);
    els.historyList.appendChild(li);
  }
}

// =========================================================================
// Frozen Snapshot Modal with inert Background & Keyboard Focus Trap (M-1, M-5)
// =========================================================================
function setBackgroundInert(inert) {
  for (const el of [els.header, els.main, els.footer]) {
    if (el) el.inert = inert;
  }
}

function getModalFocusable() {
  if (!els.modalBackdrop) return [];
  return Array.from(
    els.modalBackdrop.querySelectorAll(
      'a[href]:not([aria-disabled="true"]), button:not([disabled]), input:not([disabled]), select:not([disabled]), textarea:not([disabled]), [tabindex]:not([tabindex="-1"])'
    )
  ).filter((el) => el.offsetParent !== null);
}

function openResultModal(itemSnapshot) {
  if (!els.modalBackdrop || !els.modalBody) return;
  state.lastFocusedBeforeModal = document.activeElement instanceof HTMLElement ? document.activeElement : null;
  state.modalOpen = true;
  state.modalSensitive = Boolean(itemSnapshot.parsed && itemSnapshot.parsed.sensitive);
  els.modalBody.replaceChildren(buildResultElement(itemSnapshot, { inModal: true, tapjackGuard: false }));
  setBackgroundInert(true);
  els.modalBackdrop.hidden = false;
  syncScrollLock();
  if (els.btnModalClose) els.btnModalClose.focus();
}

function closeResultModal() {
  if (!els.modalBackdrop || !state.modalOpen) return;
  state.modalOpen = false;
  state.modalSensitive = false;
  els.modalBackdrop.hidden = true;
  els.modalBody.replaceChildren();
  setBackgroundInert(false);
  syncScrollLock();
  if (state.lastFocusedBeforeModal && state.lastFocusedBeforeModal.isConnected) {
    state.lastFocusedBeforeModal.focus();
  }
  state.lastFocusedBeforeModal = null;
}

// =========================================================================
// Scan Result Handling
// =========================================================================
function pruneDedupCache(now) {
  if (state.lastSeenPayloadAt.size <= 64) return;
  for (const [key, ts] of state.lastSeenPayloadAt) {
    if (now - ts > DEDUP_COOLDOWN_MS * 2) {
      state.lastSeenPayloadAt.delete(key);
    }
  }
}

function handleScanResults(results, totalMs, { isImage, frameWidth, frameHeight, frameCrop = null }) {
  if (!results.length) {
    if (isImage) {
      setStatus(T("status_not_found", "No QR code detected in this image."), "warn");
    }
    return;
  }

  if (!isImage) {
    drawResultPolygons(results, frameWidth, frameHeight, frameCrop);
  }

  const now = Date.now();
  pruneDedupCache(now);
  const freshItems = [];

  for (const r of results) {
    const parsed = analyzePayload(r.text || "");
    const lastTs = state.lastSeenPayloadAt.get(r.text) || 0;
    const isFresh = isImage || now - lastTs > DEDUP_COOLDOWN_MS;
    if (isFresh) {
      state.lastSeenPayloadAt.set(r.text, now);
      const item = {
        ...r,
        ms: r.ms || totalMs,
        parsed,
        timeStr: new Date().toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", second: "2-digit" }),
      };
      freshItems.push(item);
      state.history.unshift(item);
      if (state.history.length > MAX_SESSION_HISTORY) state.history.pop();
    }
  }

  if (freshItems.length > 0) {
    const primaryItem = freshItems[0];
    const hasWarnings = freshItems.some((it) => it.parsed.warnings.length > 0);
    playScanFeedback();
    setStatus(
      `${T("status_decoded", "Decoded")} (${freshItems.length} · ${Number(primaryItem.ms || totalMs).toFixed(1)} ms)`,
      hasWarnings ? "warn" : "ok"
    );

    renderActiveResults(freshItems, { tapjackGuard: !isImage && state.continuous });
    renderHistory();

    if (!isImage && !state.continuous) {
      stopCamera();
      if (isFullscreenActive()) {
        exitFullscreenCompat();
      }
    } else if (!isImage) {
      if (isFullscreenActive()) {
        showFullscreenToast(primaryItem);
      }
      if (state.scanMode === "multiframe" && state.worker) {
        state.worker.postMessage({ type: "mf_reset" });
      }
    }
  }
}

// =========================================================================
// Camera Lifecycle State Machine (Race-Free Start / Stop / Flip / Ended)
// =========================================================================
function updateCameraButton() {
  if (!els.btnCamera) return;
  const active = state.cameraStatus === "active" || state.cameraStatus === "starting";
  els.btnCamera.textContent = active ? T("btn_stop", "Stop Camera") : T("btn_start", "Start Camera");
  els.btnCamera.classList.toggle("btn-danger", active);
  els.btnCamera.classList.toggle("btn-primary", !active);
  els.btnCamera.setAttribute("aria-pressed", String(active));
  if (els.viewport) {
    els.viewport.classList.toggle("is-scanning", state.cameraStatus === "active");
  }
}

function releaseMediaTracks(stream) {
  if (!stream) return;
  for (const t of stream.getTracks()) {
    try {
      t.stop();
    } catch {
      // Ignore
    }
  }
}

function neutralHwZoom() {
  if (!state.hwZoomCaps) return 1;
  const { min, max } = state.hwZoomCaps;
  // Prefer 1.0x main wide sensor when available (avoids noisy 0.5x ultrawide or digital zoom)
  return Math.max(min, Math.min(1, max));
}

function maxCropZoom() {
  const maxDim = Math.max(state.streamWidth, state.streamHeight);
  return maxDim >= 1920 ? 4.0 : 3.0;
}

function resetVideoTransform() {
  if (els.video) {
    els.video.style.transform = "";
  }
}

function clearAutoFocusTimers() {
  clearTimeout(state.afPulseTimer);
  clearTimeout(state.afZoomTimer);
  clearTimeout(state.afRingTimer);
  state.afPulseTimer = 0;
  state.afZoomTimer = 0;
  state.afRingTimer = 0;
}

function hideFocusRing() {
  clearTimeout(state.afRingTimer);
  state.afRingTimer = 0;
  if (els.focusRing) {
    els.focusRing.hidden = true;
    els.focusRing.classList.remove("is-hunting", "is-locked");
  }
}

function showFocusRing(nx, ny, mode = "hunting") {
  if (!els.focusRing) return;
  const cx = Math.max(0.08, Math.min(0.92, Number.isFinite(nx) ? nx : 0.5));
  const cy = Math.max(0.08, Math.min(0.92, Number.isFinite(ny) ? ny : 0.5));
  clearTimeout(state.afRingTimer);
  els.focusRing.style.left = `${(cx * 100).toFixed(1)}%`;
  els.focusRing.style.top = `${(cy * 100).toFixed(1)}%`;
  els.focusRing.classList.remove("is-hunting", "is-locked");
  els.focusRing.hidden = false;
  // Force reflow only when switching animation class on an already-visible ring
  void els.focusRing.offsetWidth;
  if (mode === "locked") {
    els.focusRing.classList.add("is-locked");
    state.afRingTimer = setTimeout(() => {
      hideFocusRing();
    }, 950);
  } else {
    els.focusRing.classList.add("is-hunting");
  }
}

function setAfHuntingUi(hunting) {
  state.afHunting = hunting;
  if (els.btnAf) {
    els.btnAf.classList.toggle("is-hunting", hunting);
  }
}

function resetAutoFocusState() {
  clearAutoFocusTimers();
  state.focusCaps = null;
  state.afHunting = false;
  state.afLastTriggerAt = 0;
  state.afBlurryStreak = 0;
  state.afSharpnessPeak = 0;
  state.afLastLuma = null;
  state.afFailedPulses = 0;
  state.cdaf = null;
  state.unsolvedFrames = 0;
  hideFocusRing();
  if (els.btnAf) {
    els.btnAf.hidden = true;
    els.btnAf.classList.remove("is-hunting");
    els.btnAf.setAttribute("aria-pressed", String(state.autoFocusOn));
  }
}

function cancelScheduledFrame() {
  if (state.rafId) {
    cancelAnimationFrame(state.rafId);
    state.rafId = 0;
  }
  if (state.vfcId && els.video && typeof els.video.cancelVideoFrameCallback === "function") {
    try {
      els.video.cancelVideoFrameCallback(state.vfcId);
    } catch {
      // Ignore
    }
    state.vfcId = 0;
  }
}

function stopCamera() {
  state.sessionId += 1;
  cancelScheduledFrame();
  resetAutoFocusState();
  releaseMediaTracks(state.stream);
  state.stream = null;
  state.track = null;
  state.streamWidth = 0;
  state.streamHeight = 0;
  state.torchOn = false;
  state.hwZoomCaps = null;
  state.zoomMode = "crop";
  state.digitalZoom = 1;
  state.hwZoom = 1;
  state.zoomPending = false;
  state.zoomDesired = null;
  state.activePinchDist = 0;
  state.lastFrameCrop = null;
  state.cameraInFlight = 0;
  state.cameraStatus = "idle";
  state.lastSeenPayloadAt.clear();

  if (els.video) {
    els.video.pause();
    els.video.srcObject = null;
    resetVideoTransform();
  }
  if (els.btnTorch) {
    els.btnTorch.hidden = true;
    els.btnTorch.setAttribute("aria-pressed", "false");
  }
  if (els.btnFlip) {
    els.btnFlip.hidden = true;
  }
  if (els.zoomWrap) els.zoomWrap.hidden = true;
  if (els.btnZoomMode) els.btnZoomMode.hidden = true;
  if (els.fsToast) els.fsToast.hidden = true;
  clearTimeout(state.fsToastTimer);
  clearOverlay();
  updateCameraButton();
  if (state.lastBackend) {
    updateHudBadge(state.lastBackend, state.lastMs);
  }
}

async function openHighResStream(preferredDeviceId) {
  const cascade = RES_CASCADE[state.resPreset] || RES_CASCADE.uhd;
  const attempts = [];
  // Omit frameRate constraint (matching opus55-qr-scan) so mobile ISPs stay in crisp
  // full-resolution low-noise sensor readout instead of high-FPS pixel-binned mode.
  for (const res of cascade) {
    const base = {
      width: { ideal: res.width },
      height: { ideal: res.height },
    };
    if (preferredDeviceId) {
      attempts.push({ ...base, deviceId: { exact: preferredDeviceId } });
    } else {
      attempts.push({ ...base, facingMode: { ideal: state.facingMode } });
    }
  }
  // Safe fallbacks if exact deviceId or high-res ideal is rejected by a driver
  if (preferredDeviceId) {
    attempts.push({
      facingMode: { ideal: state.facingMode },
      width: { ideal: 1920 },
      height: { ideal: 1080 },
    });
  }
  attempts.push({ facingMode: { ideal: state.facingMode } });
  attempts.push(true);

  let lastErr = null;
  for (let i = 0; i < attempts.length; i += 1) {
    const videoConstraints = attempts[i];
    try {
      const stream = await navigator.mediaDevices.getUserMedia({ audio: false, video: videoConstraints });
      // Clear stale saved camera ID if we had to fall back past exact deviceId attempts
      if (preferredDeviceId && (!videoConstraints.deviceId || videoConstraints === true)) {
        safeSetPref("device", "");
      }
      return stream;
    } catch (err) {
      lastErr = err;
      if (err && (err.name === "NotAllowedError" || err.name === "PermissionDeniedError")) {
        throw err;
      }
    }
  }
  throw lastErr || new Error("Could not open camera");
}

function syncStreamDimensions() {
  const settings = state.track && typeof state.track.getSettings === "function" ? state.track.getSettings() : {};
  const vw = (els.video && els.video.videoWidth) || settings.width || 0;
  const vh = (els.video && els.video.videoHeight) || settings.height || 0;
  if (vw > 0 && vh > 0 && (vw !== state.streamWidth || vh !== state.streamHeight)) {
    state.streamWidth = vw;
    state.streamHeight = vh;
    updateHudBadge();
    return true;
  }
  return false;
}

async function startCamera(preferredDeviceId = null) {
  if (state.cameraStatus === "starting" || state.cameraStatus === "active") {
    return;
  }
  // Clickjacking defense: refuse camera access when framed (H-6)
  if (document.documentElement.dataset.framed === "1") {
    setStatus(T("err_framed", "Camera access is disabled when embedded inside an iframe."), "error");
    return;
  }
  if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) {
    setStatus(T("err_no_camera_api", "Camera API is unavailable. Use HTTPS or upload an image."), "error");
    return;
  }

  state.cameraStatus = "starting";
  state.cameraStartAt = performance.now();
  state.lastSeenPayloadAt.clear();
  resetAutoFocusState();
  const mySession = ++state.sessionId;
  updateCameraButton();
  setStatus(T("status_starting", "Starting camera & loading WebAssembly engine…"), "neutral");

  let worker;
  try {
    worker = ensureWorker();
    if (state.scanMode === "multiframe") {
      worker.postMessage({ type: "mf_reset" });
    }
  } catch {
    if (mySession !== state.sessionId) return;
    state.cameraStatus = "idle";
    updateCameraButton();
    setStatus(T("err_wasm", "Failed to load WebAssembly decoder."), "error");
    return;
  }

  const savedDev = safeGetPref("device", "");
  const deviceToTry = preferredDeviceId || (savedDev ? savedDev : null);

  let stream = null;
  try {
    stream = await openHighResStream(deviceToTry);
  } catch (err) {
    if (mySession !== state.sessionId) return;
    state.cameraStatus = "idle";
    updateCameraButton();
    const denied = err && (err.name === "NotAllowedError" || err.name === "PermissionDeniedError");
    setStatus(
      denied
        ? T("err_permission", "Camera permission denied. You can also drop or upload an image.")
        : T("err_camera_open", "Could not open camera. Check device availability."),
      "error"
    );
    return;
  }

  if (mySession !== state.sessionId) {
    releaseMediaTracks(stream);
    return;
  }

  const track = stream.getVideoTracks()[0] || null;
  if (!track) {
    releaseMediaTracks(stream);
    state.cameraStatus = "idle";
    updateCameraButton();
    setStatus(T("err_camera_open", "Could not open camera."), "error");
    return;
  }

  state.stream = stream;
  state.track = track;
  state.activeDeviceId = typeof track.getSettings === "function" ? track.getSettings().deviceId || null : null;

  // Handle OS/hardware camera disconnect cleanly (M-2)
  track.addEventListener("ended", () => {
    if (mySession !== state.sessionId) return;
    stopCamera();
    setStatus(T("status_interrupted", "Camera stream disconnected. Please start again."), "warn");
  });

  els.video.srcObject = stream;

  try {
    await els.video.play();
  } catch {
    if (mySession !== state.sessionId) {
      releaseMediaTracks(stream);
      return;
    }
    stopCamera();
    setStatus(T("err_camera_open", "Could not open camera."), "error");
    return;
  }

  if (mySession !== state.sessionId) {
    releaseMediaTracks(stream);
    return;
  }

  state.cameraStatus = "active";
  updateCameraButton();
  syncStreamDimensions();
  setupCameraCapabilities(mySession);
  setStatus(T("status_scanning", "Scanning live camera feed (100% on-device)…"), "neutral");
  scheduleNextFrame(mySession);
}

function updateZoomUiControls() {
  if (!els.zoomWrap || !els.zoomRange) return;
  const isCrop = state.zoomMode === "crop" || !state.hwZoomCaps;
  if (isCrop) {
    els.zoomRange.min = "1";
    els.zoomRange.max = String(maxCropZoom());
    els.zoomRange.step = "0.1";
    els.zoomRange.value = String(state.digitalZoom);
    if (els.zoomValue) els.zoomValue.textContent = `${Number(state.digitalZoom).toFixed(1)}x`;
  } else {
    const capMax = Math.min(state.hwZoomCaps.max, 10.0);
    els.zoomRange.min = String(state.hwZoomCaps.min);
    els.zoomRange.max = String(Math.max(state.hwZoomCaps.min + 0.1, capMax));
    els.zoomRange.step = String(state.hwZoomCaps.step || 0.1);
    els.zoomRange.value = String(state.hwZoom);
    if (els.zoomValue) els.zoomValue.textContent = `${Number(state.hwZoom).toFixed(1)}x`;
  }
  if (els.btnZoomMode) {
    els.btnZoomMode.hidden = !state.hwZoomCaps;
    els.btnZoomMode.setAttribute("aria-pressed", String(isCrop));
    els.btnZoomMode.textContent = isCrop
      ? T("zoom_mode_crop", "HD Crop")
      : T("zoom_mode_hw", "Optical/HW");
  }
  els.zoomWrap.hidden = false;
  updateHudBadge();
}

function scheduleZoomRefocus(mySession) {
  if (!state.autoFocusOn || !state.focusCaps || mySession !== state.sessionId) return;
  clearTimeout(state.afZoomTimer);
  state.afZoomTimer = setTimeout(() => {
    state.afZoomTimer = 0;
    if (mySession !== state.sessionId || state.cameraStatus !== "active" || !state.autoFocusOn) return;
    runAutoFocusPulse(mySession, { x: 0.5, y: 0.5 });
  }, 260);
}

function applyZoomValue(rawVal, mySession) {
  if (mySession !== state.sessionId || state.cameraStatus !== "active") return;
  const val = Number(rawVal);
  if (!Number.isFinite(val)) return;

  if (state.zoomMode === "crop" || !state.hwZoomCaps) {
    const clamped = Math.max(1, Math.min(maxCropZoom(), val));
    state.digitalZoom = Math.round(clamped * 10) / 10;
    if (els.video) {
      els.video.style.transform = state.digitalZoom > 1.001 ? `scale(${state.digitalZoom.toFixed(3)})` : "";
    }
    if (els.zoomRange) els.zoomRange.value = String(state.digitalZoom);
    if (els.zoomValue) els.zoomValue.textContent = `${state.digitalZoom.toFixed(1)}x`;
  } else {
    const capMax = Math.min(state.hwZoomCaps.max, 10.0);
    const clamped = Math.max(state.hwZoomCaps.min, Math.min(capMax, val));
    state.hwZoom = Math.round(clamped * 10) / 10;
    state.digitalZoom = 1;
    resetVideoTransform();
    if (els.zoomRange) els.zoomRange.value = String(state.hwZoom);
    if (els.zoomValue) els.zoomValue.textContent = `${state.hwZoom.toFixed(1)}x`;
    state.zoomDesired = state.hwZoom;
    flushZoomConstraint(mySession);
  }

  if (state.scanMode === "multiframe" && state.worker) {
    state.worker.postMessage({ type: "mf_reset" });
  }
  updateHudBadge();
  scheduleZoomRefocus(mySession);
}

function setZoomMode(nextMode, mySession) {
  if (mySession !== state.sessionId || state.cameraStatus !== "active") return;
  if (nextMode === "hw" && !state.hwZoomCaps) return;
  state.zoomMode = nextMode;
  if (nextMode === "crop") {
    // Pin hardware sensor zoom to clean 1.0x (no HAL digital-zoom ISO grain)
    if (state.hwZoomCaps) {
      state.hwZoom = neutralHwZoom();
      state.zoomDesired = state.hwZoom;
      flushZoomConstraint(mySession);
    }
    state.digitalZoom = 1;
    resetVideoTransform();
  } else {
    state.digitalZoom = 1;
    resetVideoTransform();
    const settings = state.track && typeof state.track.getSettings === "function" ? state.track.getSettings() : {};
    state.hwZoom = typeof settings.zoom === "number" ? settings.zoom : neutralHwZoom();
  }
  if (state.scanMode === "multiframe" && state.worker) {
    state.worker.postMessage({ type: "mf_reset" });
  }
  updateZoomUiControls();
  scheduleZoomRefocus(mySession);
}

function parseFocusCapabilities(caps) {
  const modes = Array.isArray(caps && caps.focusMode) ? caps.focusMode : [];
  const distance =
    caps && caps.focusDistance && caps.focusDistance.max > caps.focusDistance.min
      ? {
          min: Number(caps.focusDistance.min),
          max: Number(caps.focusDistance.max),
          step: Number(caps.focusDistance.step) || 0.05,
        }
      : null;
  const hasSingleShot = modes.includes("single-shot");
  const hasContinuous = modes.includes("continuous");
  const hasManual = modes.includes("manual");
  const hasPoi = Boolean(caps && caps.pointsOfInterest);
  const supported = hasSingleShot || hasContinuous || (hasManual && Boolean(distance));
  return supported ? { modes, hasSingleShot, hasContinuous, hasManual, hasPoi, distance } : null;
}

async function setupCameraCapabilities(mySession) {
  if (!state.track || mySession !== state.sessionId) return;
  try {
    const caps = typeof state.track.getCapabilities === "function" ? state.track.getCapabilities() : {};
    const settings = typeof state.track.getSettings === "function" ? state.track.getSettings() : {};

    // 1. Upgrade to the highest clean resolution within the selected preset if the driver started smaller
    const target = RES_PRESETS[state.resPreset] || RES_PRESETS.uhd;
    const capMaxW = caps.width && caps.width.max ? caps.width.max : target.width;
    const capMaxH = caps.height && caps.height.max ? caps.height.max : target.height;
    const wantW = Math.min(target.width, capMaxW);
    const wantH = Math.min(target.height, capMaxH);
    const curW = settings.width || (els.video && els.video.videoWidth) || 0;
    const curH = settings.height || (els.video && els.video.videoHeight) || 0;
    if (Math.max(wantW, wantH) > Math.max(curW, curH) + 64 && typeof state.track.applyConstraints === "function") {
      try {
        await state.track.applyConstraints({
          width: { ideal: wantW },
          height: { ideal: wantH },
        });
      } catch {
        // Keep current stream resolution if resize constraint is unsupported
      }
    }
    if (mySession !== state.sessionId || !state.track) return;

    // 2. Focus capabilities & independent continuous autofocus activation
    // Apply focusMode independently so an unsupported secondary constraint (e.g. resizeMode)
    // can never abort continuous autofocus on strict mobile drivers!
    state.focusCaps = parseFocusCapabilities(caps);
    if (els.btnAf) {
      els.btnAf.hidden = !state.focusCaps;
      els.btnAf.setAttribute("aria-pressed", String(state.autoFocusOn));
      els.btnAf.classList.remove("is-hunting");
    }
    if (typeof state.track.applyConstraints === "function") {
      if (state.focusCaps && state.focusCaps.hasContinuous) {
        await state.track.applyConstraints({ advanced: [{ focusMode: "continuous" }] }).catch(() => {});
      }
      if (mySession !== state.sessionId || !state.track) return;

      const auxTuning = [];
      if (Array.isArray(caps.exposureMode) && caps.exposureMode.includes("continuous")) {
        auxTuning.push({ exposureMode: "continuous" });
      }
      if (Array.isArray(caps.whiteBalanceMode) && caps.whiteBalanceMode.includes("continuous")) {
        auxTuning.push({ whiteBalanceMode: "continuous" });
      }
      if (Array.isArray(caps.resizeMode) && caps.resizeMode.includes("none")) {
        auxTuning.push({ resizeMode: "none" });
      }
      for (const item of auxTuning) {
        if (mySession !== state.sessionId || !state.track) return;
        await state.track.applyConstraints({ advanced: [item] }).catch(() => {});
      }
    }
    if (mySession !== state.sessionId || !state.track) return;

    syncStreamDimensions();

    // 3. Torch capability
    if (els.btnTorch) {
      els.btnTorch.hidden = !caps.torch;
      els.btnTorch.setAttribute("aria-pressed", "false");
    }

    // 4. Hybrid Zoom setup: default to noise-free Lossless HD Crop on >=1440px streams (1080p/4K)
    if (caps.zoom && caps.zoom.max > caps.zoom.min) {
      state.hwZoomCaps = {
        min: Number(caps.zoom.min),
        max: Number(caps.zoom.max),
        step: Number(caps.zoom.step) || 0.1,
      };
    } else {
      state.hwZoomCaps = null;
    }

    const activeMaxEdge = Math.max(state.streamWidth, state.streamHeight);
    state.digitalZoom = 1;
    resetVideoTransform();
    if (!state.hwZoomCaps || activeMaxEdge >= 1440) {
      state.zoomMode = "crop";
      if (state.hwZoomCaps) {
        state.hwZoom = neutralHwZoom();
        const curHw = typeof settings.zoom === "number" ? settings.zoom : state.hwZoom;
        if (Math.abs(curHw - state.hwZoom) > 0.05) {
          state.zoomDesired = state.hwZoom;
          flushZoomConstraint(mySession);
        }
      }
    } else {
      state.zoomMode = "hw";
      state.hwZoom = typeof settings.zoom === "number" ? settings.zoom : neutralHwZoom();
    }
    updateZoomUiControls();

    // 5. Multi-camera flip button
    if (navigator.mediaDevices.enumerateDevices && els.btnFlip) {
      const devs = await navigator.mediaDevices.enumerateDevices();
      if (mySession !== state.sessionId) return;
      const cams = devs.filter((d) => d.kind === "videoinput");
      state.videoDevices = cams;
      els.btnFlip.hidden = cams.length < 2;
    }
  } catch {
    // Even if capability probing fails on restricted browsers, still offer clean HD Crop zoom!
    if (mySession === state.sessionId && state.cameraStatus === "active") {
      state.hwZoomCaps = null;
      state.zoomMode = "crop";
      state.digitalZoom = 1;
      updateZoomUiControls();
    }
  }
}

async function applyResolutionChange(newPreset) {
  if (!Object.prototype.hasOwnProperty.call(RES_PRESETS, newPreset)) return;
  state.resPreset = newPreset;
  safeSetPref("res", newPreset);
  if (state.cameraStatus !== "active" || !state.track) return;

  const target = RES_PRESETS[newPreset];
  const mySession = state.sessionId;
  setStatus(T("status_switching_res", "Switching camera resolution…"), "neutral");

  let resizedInPlace = false;
  if (typeof state.track.applyConstraints === "function") {
    try {
      await state.track.applyConstraints({
        width: { ideal: target.width },
        height: { ideal: target.height },
      });
      if (mySession !== state.sessionId || !state.track) return;
      const s = typeof state.track.getSettings === "function" ? state.track.getSettings() : {};
      const nw = s.width || (els.video && els.video.videoWidth) || 0;
      const nh = s.height || (els.video && els.video.videoHeight) || 0;
      if (
        nw > 0 &&
        nh > 0 &&
        (nw !== state.streamWidth || nh !== state.streamHeight || Math.abs(Math.max(nw, nh) - target.width) <= 64)
      ) {
        resizedInPlace = true;
        syncStreamDimensions();
        updateZoomUiControls();
        scheduleZoomRefocus(mySession);
      }
    } catch {
      resizedInPlace = false;
    }
  }

  if (!resizedInPlace && mySession === state.sessionId) {
    const devId = state.activeDeviceId;
    stopCamera();
    await new Promise((r) => setTimeout(r, 120));
    await startCamera(devId);
    return;
  }

  if (mySession === state.sessionId && state.cameraStatus === "active") {
    setStatus(T("status_scanning", "Scanning live camera feed (100% on-device)…"), "neutral");
  }
}

// =========================================================================
// Closed-Loop Smart Auto-Focus + CDAF Focus-Distance Sweep + Tap-to-Focus
// =========================================================================
function buildCdafSteps(distCap) {
  const min = distCap.min;
  const max = distCap.max;
  const step = distCap.step > 0 ? distCap.step : (max - min) / 20;
  // Bias probe points slightly toward close/mid QR scanning distances (0.12..0.95)
  const fracs = [0.12, 0.30, 0.50, 0.72, 0.94];
  const vals = [];
  for (const f of fracs) {
    const raw = min + (max - min) * f;
    const snapped = Math.max(min, Math.min(max, Math.round((raw - min) / step) * step + min));
    const rounded = Number(snapped.toFixed(4));
    if (!vals.length || Math.abs(vals[vals.length - 1] - rounded) > 1e-5) {
      vals.push(rounded);
    }
  }
  return vals.length ? vals : [min];
}

async function startCdafSweep(mySession, poi = { x: 0.5, y: 0.5 }) {
  if (mySession !== state.sessionId || state.cameraStatus !== "active" || !state.track) return;
  const fc = state.focusCaps;
  if (!fc || !fc.hasManual || !fc.distance || typeof state.track.applyConstraints !== "function") return;

  const steps = buildCdafSteps(fc.distance);
  clearTimeout(state.afPulseTimer);
  state.afLastTriggerAt = performance.now();
  setAfHuntingUi(true);
  showFocusRing(poi.x, poi.y, "hunting");
  state.cdaf = {
    active: true,
    steps,
    idx: 0,
    bestDist: steps[0],
    bestScore: -1,
    stepAt: performance.now(),
    framesAtStep: 0,
    lockedDist: null,
    lockedLuma: null,
    poi,
  };
  try {
    await state.track.applyConstraints({
      advanced: [{ focusMode: "manual", focusDistance: steps[0] }],
    });
    if (state.cdaf) state.cdaf.stepAt = performance.now();
  } catch {
    state.cdaf = null;
    setAfHuntingUi(false);
    hideFocusRing();
  }
}

async function stepCdafSweep(mySession, sharpness, meanLuma, hasDecoded) {
  const cdaf = state.cdaf;
  if (!cdaf || !cdaf.active || mySession !== state.sessionId || !state.track) return;

  const currentDist = cdaf.steps[cdaf.idx];
  if (hasDecoded) {
    // QR already decoded cleanly at this focus distance — lock immediately!
    cdaf.active = false;
    cdaf.lockedDist = currentDist;
    cdaf.lockedLuma = meanLuma;
    state.afFailedPulses = 0;
    setAfHuntingUi(false);
    showFocusRing(cdaf.poi.x, cdaf.poi.y, "locked");
    return;
  }

  cdaf.framesAtStep += 1;
  // Give real VCM lens actuators ~150 ms (and >= 2 frames) to physically settle before sampling sharpness
  if (cdaf.framesAtStep < 2 || performance.now() - cdaf.stepAt < 150) {
    return;
  }

  const score = typeof sharpness === "number" ? sharpness : 0;
  if (score > cdaf.bestScore) {
    cdaf.bestScore = score;
    cdaf.bestDist = currentDist;
  }

  cdaf.idx += 1;
  if (cdaf.idx < cdaf.steps.length) {
    cdaf.framesAtStep = 0;
    cdaf.stepAt = performance.now();
    const nextDist = cdaf.steps[cdaf.idx];
    try {
      await state.track.applyConstraints({
        advanced: [{ focusMode: "manual", focusDistance: nextDist }],
      });
      if (state.cdaf === cdaf) cdaf.stepAt = performance.now();
    } catch {
      cdaf.active = false;
      setAfHuntingUi(false);
      hideFocusRing();
    }
    return;
  }

  // Sweep complete: lock lens at sharpest measured focusDistance
  cdaf.active = false;
  cdaf.lockedDist = cdaf.bestDist;
  cdaf.lockedLuma = meanLuma;
  state.afFailedPulses = 0;
  state.afLastTriggerAt = performance.now();
  try {
    await state.track.applyConstraints({
      advanced: [{ focusMode: "manual", focusDistance: cdaf.bestDist }],
    });
  } catch {
    // Ignore
  }
  if (mySession === state.sessionId) {
    setAfHuntingUi(false);
    showFocusRing(cdaf.poi.x, cdaf.poi.y, "locked");
  }
}

async function runAutoFocusPulse(mySession, poi = { x: 0.5, y: 0.5 }, { manual = false } = {}) {
  if (mySession !== state.sessionId || state.cameraStatus !== "active" || !state.track) return;
  if (typeof state.track.applyConstraints !== "function") return;
  const fc = state.focusCaps || parseFocusCapabilities(typeof state.track.getCapabilities === "function" ? state.track.getCapabilities() : {});
  if (!fc) return;
  state.focusCaps = fc;

  // Devices exposing only manual focusDistance (e.g. UVC webcams) use CDAF sweep directly
  if (!fc.hasSingleShot && !fc.hasContinuous && fc.hasManual && fc.distance) {
    await startCdafSweep(mySession, poi);
    return;
  }

  clearTimeout(state.afPulseTimer);
  state.cdaf = null;
  state.afLastTriggerAt = performance.now();
  setAfHuntingUi(true);
  showFocusRing(poi.x, poi.y, "hunting");

  const adv = {};
  if (fc.hasPoi) {
    adv.pointsOfInterest = [{ x: poi.x, y: poi.y }];
  }
  if (fc.hasSingleShot) {
    adv.focusMode = "single-shot";
  } else if (fc.hasContinuous) {
    adv.focusMode = "continuous";
  }

  if (Object.keys(adv).length === 0) {
    setAfHuntingUi(false);
    hideFocusRing();
    return;
  }

  try {
    await state.track.applyConstraints({ advanced: [adv] });
  } catch {
    // Retry without pointsOfInterest if the driver rejected POI
    if (adv.pointsOfInterest && adv.focusMode) {
      await state.track.applyConstraints({ advanced: [{ focusMode: adv.focusMode }] }).catch(() => {});
    }
  }
  if (mySession !== state.sessionId) return;

  const restoreDelay = adv.focusMode === "single-shot" ? 650 : manual ? 450 : 400;
  state.afPulseTimer = setTimeout(() => {
    state.afPulseTimer = 0;
    if (mySession !== state.sessionId || !state.track) return;
    if (adv.focusMode === "single-shot" && fc.hasContinuous) {
      state.track.applyConstraints({ advanced: [{ focusMode: "continuous" }] }).catch(() => {});
    }
    setAfHuntingUi(false);
    showFocusRing(poi.x, poi.y, "locked");
  }, restoreDelay);
}

function evaluateAutoFocus(mySession, results, sharpness, meanLuma) {
  if (mySession !== state.sessionId || state.cameraStatus !== "active") return;
  const hasDecoded = Array.isArray(results) && results.length > 0;

  if (state.cdaf && state.cdaf.active) {
    stepCdafSweep(mySession, sharpness, meanLuma, hasDecoded);
    return;
  }

  if (hasDecoded) {
    state.unsolvedFrames = 0;
    state.afBlurryStreak = 0;
    state.afFailedPulses = 0;
    if (typeof sharpness === "number") {
      state.afSharpnessPeak = Math.max(state.afSharpnessPeak * 0.9, sharpness);
    }
    if (typeof meanLuma === "number") {
      state.afLastLuma = meanLuma;
    }
    return;
  }

  state.unsolvedFrames += 1;
  if (!state.autoFocusOn || state.afHunting || !state.focusCaps || typeof sharpness !== "number") return;

  const lumaDelta =
    typeof meanLuma === "number" && state.afLastLuma !== null ? Math.abs(meanLuma - state.afLastLuma) : 0;
  if (typeof meanLuma === "number") {
    state.afLastLuma = meanLuma;
  }

  // If previously locked by CDAF and the scene changed significantly, release back to continuous AF
  if (
    state.cdaf &&
    !state.cdaf.active &&
    state.cdaf.lockedLuma !== null &&
    typeof meanLuma === "number" &&
    Math.abs(meanLuma - state.cdaf.lockedLuma) > 18
  ) {
    state.cdaf = null;
    if (state.focusCaps.hasContinuous && state.track && typeof state.track.applyConstraints === "function") {
      state.track.applyConstraints({ advanced: [{ focusMode: "continuous" }] }).catch(() => {});
    }
  }

  state.afSharpnessPeak = Math.max(state.afSharpnessPeak * 0.97, sharpness);
  const isBlurry = sharpness < 12 || (state.afSharpnessPeak > 24 && sharpness < state.afSharpnessPeak * 0.5);
  if (isBlurry) {
    state.afBlurryStreak += 1;
  } else {
    state.afBlurryStreak = Math.max(0, state.afBlurryStreak - 1);
  }

  const now = performance.now();
  if (now - state.cameraStartAt < 450) return;
  if (state.afLastTriggerAt > 0 && now - state.afLastTriggerAt < 2200) return;

  if (state.afBlurryStreak >= 4 || (lumaDelta > 16 && state.unsolvedFrames >= 8)) {
    state.afBlurryStreak = 0;
    const fc = state.focusCaps;
    const shouldCdaf =
      fc.hasManual &&
      fc.distance &&
      ((!fc.hasSingleShot && !fc.hasContinuous) || state.afFailedPulses >= 2);
    if (shouldCdaf) {
      startCdafSweep(mySession, { x: 0.5, y: 0.5 });
    } else {
      state.afFailedPulses += 1;
      runAutoFocusPulse(mySession, { x: 0.5, y: 0.5 });
    }
  }
}

async function triggerTapFocus(ev) {
  if (state.cameraStatus !== "active" || !state.track || !els.viewport) return;
  if (ev.target && ev.target.closest && ev.target.closest("button, input, select, a, .stage-zoom, .stage-hud-top")) {
    return;
  }
  const rect = els.viewport.getBoundingClientRect();
  const nx = Math.max(0, Math.min(1, (ev.clientX - rect.left) / Math.max(1, rect.width)));
  const ny = Math.max(0, Math.min(1, (ev.clientY - rect.top) / Math.max(1, rect.height)));
  await runAutoFocusPulse(state.sessionId, { x: nx, y: ny }, { manual: true });
}

async function flushZoomConstraint(mySession) {
  if (state.zoomPending || state.zoomDesired === null) return;
  state.zoomPending = true;
  while (state.zoomDesired !== null && mySession === state.sessionId && state.track) {
    const val = state.zoomDesired;
    state.zoomDesired = null;
    try {
      await state.track.applyConstraints({ advanced: [{ zoom: val }] });
    } catch {
      break;
    }
  }
  state.zoomPending = false;
}

async function dispatchVideoFrame(mySession, ts) {
  const vw = els.video ? els.video.videoWidth : 0;
  const vh = els.video ? els.video.videoHeight : 0;
  if (vw < 15 || vh < 15) {
    scheduleNextFrame(mySession);
    return;
  }

  if (vw !== state.streamWidth || vh !== state.streamHeight) {
    state.streamWidth = vw;
    state.streamHeight = vh;
    updateZoomUiControls();
  }

  // Lossless HD Crop reads the exact centered zoomed ROI from the native 4K/1080p stream
  const z = state.zoomMode === "crop" ? Math.max(1, state.digitalZoom) : 1;
  const sw = vw / z;
  const sh = vh / z;
  const sx = (vw - sw) * 0.5;
  const sy = (vh - sh) * 0.5;

  // Full native resolution decoding (inspired by opus55-qr-scan):
  // - Balanced: up to 2560px (1:1 native 1080p, sharp supersampled 4K -> 2560x1440, 1:1 native 4K at >=1.5x crop)
  // - Fast: up to 1920px Full HD, escalating every 6th miss to Balanced (mode 1) for tiny/damaged codes
  // - Multi-Frame: 768px cap (<= 480k px) activating live 2x Drizzle SR + temporal denoise
  const maxEdge = state.scanMode === "multiframe" ? 768 : state.scanMode === "fast" ? 1920 : 2560;
  const scale = Math.min(1, maxEdge / Math.max(sw, sh));
  let cw = Math.max(15, Math.round(sw * scale));
  let ch = Math.max(15, Math.round(sh * scale));
  if (cw * ch > 4194304) {
    const pxScale = Math.sqrt(4194304 / (cw * ch));
    cw = Math.max(15, Math.floor(cw * pxScale));
    ch = Math.max(15, Math.floor(ch * pxScale));
  }

  const effectiveMode =
    state.scanMode === "fast" ? (state.unsolvedFrames > 0 && state.unsolvedFrames % 6 === 5 ? 1 : 0) : 1;

  state.lastFrameCrop = { sx, sy, sw, sh, vw, vh, digitalZoom: z };
  state.cameraInFlight += 1;
  state.lastScanDispatchAt = ts;
  const jobId = ++state.jobSeq;
  let posted = false;

  try {
    const worker = ensureWorker();

    // Fast path (matching opus55-qr-scan): GPU ImageBitmap -> Worker OffscreenCanvas (zero main-thread getImageData!)
    if (state.workerOffscreen && typeof createImageBitmap === "function") {
      try {
        const bitmap =
          z > 1.001
            ? await createImageBitmap(els.video, Math.round(sx), Math.round(sy), Math.max(15, Math.round(sw)), Math.max(15, Math.round(sh)))
            : await createImageBitmap(els.video);
        if (mySession !== state.sessionId || state.cameraStatus !== "active") {
          bitmap.close();
          return;
        }
        worker.postMessage(
          {
            type: "scan",
            id: jobId,
            sessionId: mySession,
            isImage: false,
            width: cw,
            height: ch,
            bitmap,
            mode: effectiveMode,
            maxCodes: state.multiQr ? 0 : 1,
            tryInverted: true,
            multiFrame: state.scanMode === "multiframe",
            useWebGpu: state.useWebGpu,
          },
          [bitmap]
        );
        posted = true;
      } catch {
        // Fall back to main-thread captureCanvas if createImageBitmap rejects video/crop
      }
    }

    if (!posted) {
      if (!state.captureCanvas) {
        state.captureCanvas = document.createElement("canvas");
        state.captureCtx = state.captureCanvas.getContext("2d", { willReadFrequently: true, alpha: false });
      }
      if (state.captureCanvas.width !== cw || state.captureCanvas.height !== ch) {
        state.captureCanvas.width = cw;
        state.captureCanvas.height = ch;
      }
      state.captureCtx.imageSmoothingEnabled = true;
      state.captureCtx.imageSmoothingQuality = "high";
      state.captureCtx.drawImage(els.video, sx, sy, sw, sh, 0, 0, cw, ch);
      const imgData = state.captureCtx.getImageData(0, 0, cw, ch);
      const buf = imgData.data.buffer;

      worker.postMessage(
        {
          type: "scan",
          id: jobId,
          sessionId: mySession,
          isImage: false,
          width: cw,
          height: ch,
          rgbaBuffer: buf,
          mode: effectiveMode,
          maxCodes: state.multiQr ? 0 : 1,
          tryInverted: true,
          multiFrame: state.scanMode === "multiframe",
          useWebGpu: state.useWebGpu,
        },
        [buf]
      );
      posted = true;
    }
  } catch {
    // Ignore transient video frame read errors
  } finally {
    if (!posted) {
      state.cameraInFlight = Math.max(0, state.cameraInFlight - 1);
    }
    scheduleNextFrame(mySession);
  }
}

function scheduleNextFrame(mySession) {
  if (mySession !== state.sessionId || state.cameraStatus !== "active") return;
  const onTick = (now) => {
    state.rafId = 0;
    state.vfcId = 0;
    if (mySession !== state.sessionId || state.cameraStatus !== "active") return;

    const ts = typeof now === "number" ? now : performance.now();
    const minIntervalMs = state.scanMode === "fast" ? 30 : 50;
    if (
      !document.hidden &&
      !state.modalOpen &&
      state.cameraInFlight === 0 &&
      ts - state.lastScanDispatchAt >= minIntervalMs &&
      els.video.readyState >= 2
    ) {
      dispatchVideoFrame(mySession, ts);
      return;
    }
    scheduleNextFrame(mySession);
  };

  // Prefer requestVideoFrameCallback (matching opus55-qr-scan) so grabs lock cleanly onto new hardware frames
  if (els.video && typeof els.video.requestVideoFrameCallback === "function") {
    state.vfcId = els.video.requestVideoFrameCallback(onTick);
  } else {
    state.rafId = requestAnimationFrame(onTick);
  }
}

// =========================================================================
// Image Header Sniffing & Decompression-Bomb Guard (M-3)
// =========================================================================
function parseImageHeader(bytes) {
  const n = bytes.length;
  if (n < 12) return { isImage: false, width: 0, height: 0 };

  // PNG: 89 50 4E 47 0D 0A 1A 0A + IHDR
  if (
    n >= 24 &&
    bytes[0] === 0x89 &&
    bytes[1] === 0x50 &&
    bytes[2] === 0x4e &&
    bytes[3] === 0x47
  ) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, n);
    return { isImage: true, width: dv.getUint32(16, false), height: dv.getUint32(20, false) };
  }

  // GIF: GIF87a / GIF89a
  if (bytes[0] === 0x47 && bytes[1] === 0x49 && bytes[2] === 0x46 && bytes[3] === 0x38) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, n);
    return { isImage: true, width: dv.getUint16(6, true), height: dv.getUint16(8, true) };
  }

  // BMP: BM
  if (n >= 26 && bytes[0] === 0x42 && bytes[1] === 0x4d) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, n);
    return { isImage: true, width: Math.abs(dv.getInt32(18, true)), height: Math.abs(dv.getInt32(22, true)) };
  }

  // WebP: RIFF....WEBP
  if (
    n >= 30 &&
    bytes[0] === 0x52 &&
    bytes[1] === 0x49 &&
    bytes[2] === 0x46 &&
    bytes[3] === 0x46 &&
    bytes[8] === 0x57 &&
    bytes[9] === 0x45 &&
    bytes[10] === 0x42 &&
    bytes[11] === 0x50
  ) {
    const tag = String.fromCharCode(bytes[12], bytes[13], bytes[14], bytes[15]);
    const dv = new DataView(bytes.buffer, bytes.byteOffset, n);
    if (tag === "VP8X") {
      const w = 1 + (bytes[24] | (bytes[25] << 8) | (bytes[26] << 16));
      const h = 1 + (bytes[27] | (bytes[28] << 8) | (bytes[29] << 16));
      return { isImage: true, width: w, height: h };
    }
    if (tag === "VP8 " && n >= 30) {
      return { isImage: true, width: dv.getUint16(26, true) & 0x3fff, height: dv.getUint16(28, true) & 0x3fff };
    }
    if (tag === "VP8L" && n >= 25) {
      const bits = dv.getUint32(21, true);
      return { isImage: true, width: (bits & 0x3fff) + 1, height: ((bits >> 14) & 0x3fff) + 1 };
    }
    return { isImage: true, width: 0, height: 0 };
  }

  // JPEG: FF D8 FF -> scan SOF0..SOF3 / SOF5..SOF7 / SOF9..SOF11 / SOF13..SOF15
  if (bytes[0] === 0xff && bytes[1] === 0xd8 && bytes[2] === 0xff) {
    let off = 2;
    while (off + 9 < n) {
      if (bytes[off] !== 0xff) break;
      while (off < n && bytes[off] === 0xff) off += 1;
      if (off >= n) break;
      const marker = bytes[off];
      off += 1;
      if (marker === 0xd9 || marker === 0xda) break;
      if (off + 2 > n) break;
      const segLen = (bytes[off] << 8) | bytes[off + 1];
      if (segLen < 2) break;
      const isSof =
        (marker >= 0xc0 && marker <= 0xc3) ||
        (marker >= 0xc5 && marker <= 0xc7) ||
        (marker >= 0xc9 && marker <= 0xcb) ||
        (marker >= 0xcd && marker <= 0xcf);
      if (isSof && off + 7 <= n) {
        const h = (bytes[off + 3] << 8) | bytes[off + 4];
        const w = (bytes[off + 5] << 8) | bytes[off + 6];
        return { isImage: true, width: w, height: h };
      }
      off += segLen;
    }
    return { isImage: true, width: 0, height: 0 };
  }

  // ISO-BMFF (AVIF / HEIC / HEIF): ....ftyp
  if (bytes[4] === 0x66 && bytes[5] === 0x74 && bytes[6] === 0x79 && bytes[7] === 0x70) {
    return { isImage: true, width: 0, height: 0 };
  }

  return { isImage: false, width: 0, height: 0 };
}

async function decodeImageBlob(blob) {
  if (!blob) {
    setStatus(T("err_not_image", "Please select a valid image file."), "warn");
    return;
  }
  if (blob.size > MAX_IMAGE_BYTES) {
    setStatus(T("err_file_too_large", "Image is too large (limit: 25 MB / 50 MP)."), "error");
    return;
  }

  // Inspect first 64 KB for magic signature + dimension bomb guard BEFORE full decode
  let headerInfo = { isImage: false, width: 0, height: 0 };
  try {
    const headBuf = await blob.slice(0, 65536).arrayBuffer();
    headerInfo = parseImageHeader(new Uint8Array(headBuf));
  } catch {
    setStatus(T("err_image_load", "Failed to read image file."), "error");
    return;
  }

  const hasImageMime = Boolean(blob.type && blob.type.startsWith("image/"));
  const hasImageExt = Boolean(blob.name && /\.(png|jpe?g|webp|gif|bmp|avif|heic|heif|svg)$/i.test(blob.name));
  if (!headerInfo.isImage && !hasImageMime && !hasImageExt) {
    setStatus(T("err_not_image", "Please select a valid image file."), "warn");
    return;
  }

  if (
    headerInfo.width > MAX_IMAGE_SIDE ||
    headerInfo.height > MAX_IMAGE_SIDE ||
    headerInfo.width * headerInfo.height > MAX_IMAGE_PIXELS
  ) {
    setStatus(T("err_file_too_large", "Image is too large (limit: 25 MB / 50 MP)."), "error");
    return;
  }

  setStatus(T("status_decoding_image", "Decoding image locally via WebAssembly…"), "neutral");

  let bitmap = null;
  let canvas = null;
  try {
    bitmap = await createImageBitmap(blob);
    if (
      bitmap.width > MAX_IMAGE_SIDE ||
      bitmap.height > MAX_IMAGE_SIDE ||
      bitmap.width * bitmap.height > MAX_IMAGE_PIXELS
    ) {
      setStatus(T("err_file_too_large", "Image is too large (limit: 25 MB / 50 MP)."), "error");
      return;
    }
    const scale = Math.min(1, MAX_UPLOAD_EDGE / Math.max(bitmap.width, bitmap.height));
    const cw = Math.max(15, Math.round(bitmap.width * scale));
    const ch = Math.max(15, Math.round(bitmap.height * scale));
    canvas = document.createElement("canvas");
    canvas.width = cw;
    canvas.height = ch;
    const ctx = canvas.getContext("2d", { willReadFrequently: true });
    ctx.drawImage(bitmap, 0, 0, cw, ch);
    const imgData = ctx.getImageData(0, 0, cw, ch);
    const buf = imgData.data.buffer;

    const worker = ensureWorker();
    state.imageInFlight += 1;
    worker.postMessage(
      {
        type: "scan",
        id: -(++state.jobSeq),
        sessionId: 0,
        isImage: true,
        width: cw,
        height: ch,
        rgbaBuffer: buf,
        mode: 2, // Robust mode for single still images
        maxCodes: state.multiQr ? 0 : 1,
        tryInverted: true,
        multiFrame: false,
        useWebGpu: state.useWebGpu,
      },
      [buf]
    );
  } catch {
    setStatus(T("err_image_load", "Failed to read image file."), "error");
  } finally {
    if (bitmap && typeof bitmap.close === "function") bitmap.close();
    if (canvas) {
      canvas.width = 0;
      canvas.height = 0;
    }
  }
}

// =========================================================================
// Fullscreen Toggle (Standard + WebKit Fullscreen API + CSS fallback)
// =========================================================================
function getNativeFullscreenElement() {
  return document.fullscreenElement || document.webkitFullscreenElement || null;
}

function isFullscreenActive() {
  return Boolean(getNativeFullscreenElement()) || Boolean(els.scannerCard && els.scannerCard.classList.contains("is-fullscreen"));
}

function syncFullscreenUi() {
  const active = isFullscreenActive();
  if (els.btnFullscreen) {
    els.btnFullscreen.setAttribute("aria-pressed", String(active));
  }
  syncScrollLock();
}

async function exitFullscreenCompat() {
  if (els.scannerCard) els.scannerCard.classList.remove("is-fullscreen");
  if (els.fsToast) els.fsToast.hidden = true;
  if (getNativeFullscreenElement()) {
    try {
      if (document.exitFullscreen) await document.exitFullscreen();
      else if (document.webkitExitFullscreen) await document.webkitExitFullscreen();
    } catch {
      // Ignore
    }
  }
  syncFullscreenUi();
}

async function toggleFullscreen() {
  if (!els.scannerCard) return;
  if (isFullscreenActive()) {
    await exitFullscreenCompat();
    return;
  }
  const reqFs = els.scannerCard.requestFullscreen || els.scannerCard.webkitRequestFullscreen;
  if (typeof reqFs === "function") {
    try {
      await reqFs.call(els.scannerCard);
    } catch {
      els.scannerCard.classList.add("is-fullscreen");
    }
  } else {
    els.scannerCard.classList.add("is-fullscreen");
  }
  syncFullscreenUi();
}

// =========================================================================
// Event Wiring & PWA Registration
// =========================================================================
function initControls() {
  if (els.btnCamera) {
    els.btnCamera.addEventListener("click", () => {
      unlockAudio();
      if (state.cameraStatus === "starting" && performance.now() - state.cameraStartAt < START_DEBOUNCE_MS) {
        return; // Prevent accidental double-tap cancelling startup (M-2)
      }
      if (state.cameraStatus === "active" || state.cameraStatus === "starting") {
        stopCamera();
        setStatus(T("status_stopped", "Camera stopped."), "neutral");
      } else {
        startCamera();
      }
    });
  }

  if (els.btnFlip) {
    els.btnFlip.addEventListener("click", async () => {
      const wasRunning = state.cameraStatus === "active" || state.cameraStatus === "starting";
      let nextDeviceId = null;
      if (state.videoDevices.length >= 2) {
        const curIdx = state.videoDevices.findIndex((d) => d.deviceId === state.activeDeviceId);
        const nextIdx = curIdx >= 0 ? (curIdx + 1) % state.videoDevices.length : 1;
        nextDeviceId = state.videoDevices[nextIdx].deviceId || null;
      }
      if (nextDeviceId) {
        safeSetPref("device", nextDeviceId);
      }
      state.facingMode = state.facingMode === "environment" ? "user" : "environment";
      if (wasRunning) {
        stopCamera();
        // Give mobile camera HAL 120ms to release sensor lock before reopening (M-2)
        await new Promise((r) => setTimeout(r, 120));
        startCamera(nextDeviceId);
      }
    });
  }

  state.autoFocusOn = safeGetPref("af", "1") !== "0";
  if (els.btnAf) {
    els.btnAf.setAttribute("aria-pressed", String(state.autoFocusOn));
    els.btnAf.addEventListener("click", () => {
      if (state.cameraStatus !== "active") return;
      state.autoFocusOn = !state.autoFocusOn;
      safeSetPref("af", state.autoFocusOn ? "1" : "0");
      els.btnAf.setAttribute("aria-pressed", String(state.autoFocusOn));
      if (state.autoFocusOn) {
        state.afBlurryStreak = 0;
        state.afFailedPulses = 0;
        setStatus(T("af_on", "Auto-focus ON: refocuses automatically when blurry."), "neutral");
        runAutoFocusPulse(state.sessionId, { x: 0.5, y: 0.5 }, { manual: true });
      } else {
        clearAutoFocusTimers();
        state.cdaf = null;
        setAfHuntingUi(false);
        hideFocusRing();
        setStatus(T("af_off", "Auto-focus OFF (tap the preview to focus manually)."), "neutral");
      }
    });
  }

  if (els.btnTorch) {
    els.btnTorch.addEventListener("click", async () => {
      const mySession = state.sessionId;
      if (!state.track) return;
      try {
        const next = !state.torchOn;
        await state.track.applyConstraints({ advanced: [{ torch: next }] });
        if (mySession !== state.sessionId) return;
        state.torchOn = next;
        els.btnTorch.setAttribute("aria-pressed", String(next));
      } catch {
        if (mySession !== state.sessionId) return;
        setStatus(T("err_torch", "Torch control is unavailable on this device."), "warn");
      }
    });
  }

  if (els.zoomRange) {
    els.zoomRange.addEventListener("input", () => {
      if (state.cameraStatus !== "active") return;
      applyZoomValue(Number(els.zoomRange.value), state.sessionId);
    });
  }

  if (els.zoomValue) {
    els.zoomValue.addEventListener("click", () => {
      if (state.cameraStatus !== "active") return;
      const resetVal = state.zoomMode === "crop" || !state.hwZoomCaps ? 1 : neutralHwZoom();
      applyZoomValue(resetVal, state.sessionId);
    });
  }

  if (els.btnZoomMode) {
    els.btnZoomMode.addEventListener("click", () => {
      if (state.cameraStatus !== "active" || !state.hwZoomCaps) return;
      setZoomMode(state.zoomMode === "crop" ? "hw" : "crop", state.sessionId);
    });
  }

  if (els.resSelect) {
    const savedRes = safeGetPref("res", "uhd");
    if (Object.prototype.hasOwnProperty.call(RES_PRESETS, savedRes)) {
      state.resPreset = savedRes;
    }
    els.resSelect.value = state.resPreset;
    els.resSelect.addEventListener("change", () => {
      applyResolutionChange(els.resSelect.value);
    });
  }

  if (els.viewport) {
    els.viewport.addEventListener("click", (ev) => {
      triggerTapFocus(ev);
    });

    // Two-finger pinch-to-zoom on mobile touchscreens
    els.viewport.addEventListener(
      "touchstart",
      (ev) => {
        if (state.cameraStatus !== "active" || ev.touches.length !== 2) return;
        const dx = ev.touches[0].clientX - ev.touches[1].clientX;
        const dy = ev.touches[0].clientY - ev.touches[1].clientY;
        state.activePinchDist = Math.hypot(dx, dy);
        state.activePinchStartZoom = state.zoomMode === "crop" || !state.hwZoomCaps ? state.digitalZoom : state.hwZoom;
      },
      { passive: true }
    );
    els.viewport.addEventListener(
      "touchmove",
      (ev) => {
        if (state.cameraStatus !== "active" || ev.touches.length !== 2 || state.activePinchDist <= 10) return;
        const dx = ev.touches[0].clientX - ev.touches[1].clientX;
        const dy = ev.touches[0].clientY - ev.touches[1].clientY;
        const dist = Math.hypot(dx, dy);
        if (dist > 0) {
          applyZoomValue(state.activePinchStartZoom * (dist / state.activePinchDist), state.sessionId);
        }
      },
      { passive: true }
    );
    els.viewport.addEventListener(
      "touchend",
      (ev) => {
        if (ev.touches.length < 2) state.activePinchDist = 0;
      },
      { passive: true }
    );
  }

  if (els.btnFullscreen) {
    els.btnFullscreen.addEventListener("click", toggleFullscreen);
    document.addEventListener("fullscreenchange", syncFullscreenUi);
    document.addEventListener("webkitfullscreenchange", syncFullscreenUi);
  }

  // Mode buttons
  const savedMode = safeGetPref("mode", "balanced");
  if (savedMode === "fast" || savedMode === "balanced" || savedMode === "multiframe") {
    state.scanMode = savedMode;
  }
  const syncModeBtns = () => {
    for (const b of els.modeButtons) {
      b.setAttribute("aria-pressed", String(b.dataset.scanMode === state.scanMode));
    }
  };
  syncModeBtns();
  for (const b of els.modeButtons) {
    b.addEventListener("click", () => {
      state.scanMode = b.dataset.scanMode;
      safeSetPref("mode", state.scanMode);
      syncModeBtns();
      if (state.scanMode === "multiframe" && state.worker) {
        state.worker.postMessage({ type: "mf_reset" });
      }
    });
  }

  if (els.chkContinuous) {
    els.chkContinuous.addEventListener("change", () => {
      state.continuous = els.chkContinuous.checked;
    });
  }
  if (els.chkMultiQr) {
    els.chkMultiQr.addEventListener("change", () => {
      state.multiQr = els.chkMultiQr.checked;
    });
  }
  if (els.chkSound) {
    state.soundOn = safeGetPref("sound", "0") === "1";
    els.chkSound.checked = state.soundOn;
    els.chkSound.addEventListener("change", () => {
      state.soundOn = els.chkSound.checked;
      safeSetPref("sound", state.soundOn ? "1" : "0");
      if (state.soundOn) unlockAudio();
    });
  }
  if (els.chkWebGpu) {
    els.chkWebGpu.addEventListener("change", () => {
      state.useWebGpu = els.chkWebGpu.checked;
    });
  }

  // Image upload, drag-drop (flicker-free & prevents stray tab navigation), paste
  if (els.btnUpload && els.fileInput) {
    els.btnUpload.addEventListener("click", () => els.fileInput.click());
    els.fileInput.addEventListener("change", () => {
      const f = els.fileInput.files && els.fileInput.files[0];
      if (f) decodeImageBlob(f);
      els.fileInput.value = "";
    });
  }

  window.addEventListener("dragover", (e) => e.preventDefault());
  window.addEventListener("drop", (e) => e.preventDefault());

  if (els.viewport) {
    els.viewport.addEventListener("dragover", (e) => {
      e.preventDefault();
      els.viewport.classList.add("drag-over");
    });
    els.viewport.addEventListener("dragleave", (e) => {
      if (e.relatedTarget && els.viewport.contains(e.relatedTarget)) return;
      els.viewport.classList.remove("drag-over");
    });
    els.viewport.addEventListener("drop", (e) => {
      e.preventDefault();
      els.viewport.classList.remove("drag-over");
      const f = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0];
      if (f) decodeImageBlob(f);
    });
  }

  window.addEventListener("paste", (e) => {
    const items = e.clipboardData && e.clipboardData.items;
    if (!items) return;
    for (const it of items) {
      if (it.type && it.type.startsWith("image/")) {
        const blob = it.getAsFile();
        if (blob) {
          e.preventDefault();
          decodeImageBlob(blob);
          break;
        }
      }
    }
  });

  if (els.btnClearHistory) {
    els.btnClearHistory.addEventListener("click", () => {
      state.history = [];
      state.lastSeenPayloadAt.clear();
      renderHistory();
    });
  }

  if (els.btnModalClose) {
    els.btnModalClose.addEventListener("click", closeResultModal);
  }
  if (els.modalBackdrop) {
    els.modalBackdrop.addEventListener("click", (e) => {
      if (e.target === els.modalBackdrop) closeResultModal();
    });
  }

  window.addEventListener("keydown", (e) => {
    if (e.key === "Escape") {
      if (state.modalOpen) closeResultModal();
      else if (isFullscreenActive()) exitFullscreenCompat();
      return;
    }
    // Strict Tab focus trap inside open inspection modal (M-5)
    if (e.key === "Tab" && state.modalOpen) {
      const focusable = getModalFocusable();
      if (!focusable.length) return;
      const first = focusable[0];
      const last = focusable[focusable.length - 1];
      if (e.shiftKey && document.activeElement === first) {
        e.preventDefault();
        last.focus();
      } else if (!e.shiftKey && document.activeElement === last) {
        e.preventDefault();
        first.focus();
      }
    }
  });

  // Automatically pause camera & re-mask revealed secrets when tab goes hidden (H-1, M-2)
  document.addEventListener("visibilitychange", () => {
    if (document.hidden) {
      remaskAllSecrets();
      if (state.modalOpen && state.modalSensitive) {
        closeResultModal();
      }
      if (state.cameraStatus === "active" || state.cameraStatus === "starting") {
        stopCamera();
        setStatus(T("status_paused_hidden", "Camera paused while tab was in background."), "neutral");
      }
    } else if (state.cameraStatus === "active" && state.track) {
      if (els.video && els.video.paused) {
        els.video.play().catch(() => {});
      }
      if (!state.rafId && !state.vfcId) {
        scheduleNextFrame(state.sessionId);
      }
    }
  });

  window.addEventListener("pagehide", () => {
    stopCamera();
    closeAudio();
    if (state.worker) {
      try {
        state.worker.postMessage({ type: "release" });
      } catch {
        // Ignore
      }
    }
  });
}

function initPwa() {
  window.addEventListener("beforeinstallprompt", (e) => {
    e.preventDefault();
    state.deferredInstallPrompt = e;
    if (els.btnInstall) els.btnInstall.hidden = false;
  });

  if (els.btnInstall) {
    els.btnInstall.addEventListener("click", async () => {
      if (!state.deferredInstallPrompt) return;
      const promptEv = state.deferredInstallPrompt;
      state.deferredInstallPrompt = null;
      els.btnInstall.hidden = true;
      try {
        await promptEv.prompt();
      } catch {
        // Ignore
      }
    });
  }

  if ("serviceWorker" in navigator) {
    window.addEventListener("load", () => {
      const registerSw = () => {
        navigator.serviceWorker.register(`${ROOT_PREFIX}sw.js`, { scope: ROOT_PREFIX }).catch(() => {
          // Ignore SW errors in unsupported contexts
        });
      };
      if (typeof window.requestIdleCallback === "function") {
        window.requestIdleCallback(registerSw, { timeout: 2500 });
      } else {
        setTimeout(registerSw, 1200);
      }
    });
  }
}

initTheme();
initLanguageMenu();
initControls();
initPwa();
renderHistory();
