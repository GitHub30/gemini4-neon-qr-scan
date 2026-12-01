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
  fsToast: document.getElementById("fs-toast"),
  hudBackend: document.getElementById("hud-backend"),
  btnTorch: document.getElementById("btn-torch"),
  btnFlip: document.getElementById("btn-flip"),
  btnFullscreen: document.getElementById("btn-fullscreen"),
  zoomWrap: document.getElementById("stage-zoom"),
  zoomRange: document.getElementById("zoom-range"),
  zoomValue: document.getElementById("zoom-value"),
  btnCamera: document.getElementById("btn-camera"),
  btnUpload: document.getElementById("btn-upload"),
  fileInput: document.getElementById("file-input"),
  modeButtons: Array.from(document.querySelectorAll("[data-scan-mode]")),
  chkContinuous: document.getElementById("chk-continuous"),
  chkMultiQr: document.getElementById("chk-multi-qr"),
  chkSound: document.getElementById("chk-sound"),
  chkWebGpu: document.getElementById("chk-webgpu"),
  webGpuLabel: document.getElementById("webgpu-toggle-wrap"),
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
  torchOn: false,
  zoomPending: false,
  zoomDesired: null,
  worker: null,
  workerReady: false,
  cameraInFlight: 0,
  imageInFlight: 0,
  jobSeq: 0,
  scanMode: "balanced", // fast | balanced | multiframe
  continuous: false,
  multiQr: false,
  soundOn: false,
  useWebGpu: false,
  rafId: 0,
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
      if (els.hudBackend) els.hudBackend.textContent = msg.backend || "WASM";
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
      if (els.hudBackend && msg.backend) {
        els.hudBackend.textContent = `${msg.backend} · ${Number(msg.ms || 0).toFixed(1)} ms`;
      }
      // Still-image uploads are independent of live camera sessions (M-3);
      // camera frames from stale sessions must be ignored!
      if (!isImage && msg.sessionId !== undefined && msg.sessionId !== state.sessionId) {
        return;
      }
      handleScanResults(msg.results || [], msg.ms || 0, {
        isImage,
        frameWidth: msg.width || 0,
        frameHeight: msg.height || 0,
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
// Overlay Drawing (Exact Worker Frame Coords -> Object-Fit: Cover Display)
// =========================================================================
function clearOverlay() {
  clearTimeout(state.lastOverlayClearTimer);
  state.lastOverlayClearTimer = 0;
  if (!els.overlay) return;
  const ctx = els.overlay.getContext("2d");
  if (ctx) ctx.clearRect(0, 0, els.overlay.width, els.overlay.height);
}

function drawResultPolygons(results, srcW, srcH) {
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

  // object-fit: cover scale & crop offset
  const scale = Math.max(dw / srcW, dh / srcH);
  const offsetX = (dw - srcW * scale) * 0.5;
  const offsetY = (dh - srcH * scale) * 0.5;

  ctx.lineWidth = 3;
  ctx.strokeStyle = "#2dd4bf";
  ctx.fillStyle = "rgba(45, 212, 191, 0.16)";

  for (const r of results) {
    if (!Array.isArray(r.corners) || r.corners.length !== 4) continue;
    ctx.beginPath();
    for (let i = 0; i < 4; i += 1) {
      const px = r.corners[i][0] * scale + offsetX;
      const py = r.corners[i][1] * scale + offsetY;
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

function handleScanResults(results, totalMs, { isImage, frameWidth, frameHeight }) {
  if (!results.length) {
    if (isImage) {
      setStatus(T("status_not_found", "No QR code detected in this image."), "warn");
    }
    return;
  }

  if (!isImage) {
    drawResultPolygons(results, frameWidth, frameHeight);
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

function stopCamera() {
  state.sessionId += 1;
  if (state.rafId) {
    cancelAnimationFrame(state.rafId);
    state.rafId = 0;
  }
  releaseMediaTracks(state.stream);
  state.stream = null;
  state.track = null;
  state.torchOn = false;
  state.zoomPending = false;
  state.zoomDesired = null;
  state.cameraInFlight = 0;
  state.cameraStatus = "idle";
  state.lastSeenPayloadAt.clear();

  if (els.video) {
    els.video.pause();
    els.video.srcObject = null;
  }
  if (els.btnTorch) {
    els.btnTorch.hidden = true;
    els.btnTorch.setAttribute("aria-pressed", "false");
  }
  if (els.btnFlip) {
    els.btnFlip.hidden = true;
  }
  if (els.zoomWrap) els.zoomWrap.hidden = true;
  if (els.fsToast) els.fsToast.hidden = true;
  clearTimeout(state.fsToastTimer);
  clearOverlay();
  updateCameraButton();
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

  const videoConstraints = {
    width: { ideal: 1280 },
    height: { ideal: 720 },
  };
  if (preferredDeviceId) {
    videoConstraints.deviceId = { exact: preferredDeviceId };
  } else {
    videoConstraints.facingMode = { ideal: state.facingMode };
  }

  let stream = null;
  try {
    stream = await navigator.mediaDevices.getUserMedia({ audio: false, video: videoConstraints });
  } catch (err) {
    if (preferredDeviceId && mySession === state.sessionId) {
      // Fallback to facingMode if exact deviceId failed
      try {
        stream = await navigator.mediaDevices.getUserMedia({
          audio: false,
          video: { facingMode: { ideal: state.facingMode }, width: { ideal: 1280 }, height: { ideal: 720 } },
        });
      } catch (err2) {
        err = err2;
      }
    }
    if (!stream) {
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
  setupCameraCapabilities(mySession);
  setStatus(T("status_scanning", "Scanning live camera feed (100% on-device)…"), "neutral");
  scheduleNextFrame(mySession);
}

async function setupCameraCapabilities(mySession) {
  if (!state.track || mySession !== state.sessionId) return;
  try {
    const caps = typeof state.track.getCapabilities === "function" ? state.track.getCapabilities() : {};
    if (els.btnTorch) {
      els.btnTorch.hidden = !caps.torch;
      els.btnTorch.setAttribute("aria-pressed", "false");
    }
    if (els.zoomWrap && els.zoomRange && caps.zoom && caps.zoom.max > caps.zoom.min) {
      els.zoomRange.min = String(caps.zoom.min);
      els.zoomRange.max = String(caps.zoom.max);
      els.zoomRange.step = String(caps.zoom.step || 0.1);
      const settings = typeof state.track.getSettings === "function" ? state.track.getSettings() : {};
      const curZoom = settings.zoom || caps.zoom.min;
      els.zoomRange.value = String(curZoom);
      if (els.zoomValue) els.zoomValue.textContent = `${Number(curZoom).toFixed(1)}x`;
      els.zoomWrap.hidden = false;
    }
    if (navigator.mediaDevices.enumerateDevices && els.btnFlip) {
      const devs = await navigator.mediaDevices.enumerateDevices();
      if (mySession !== state.sessionId) return;
      const cams = devs.filter((d) => d.kind === "videoinput");
      state.videoDevices = cams;
      els.btnFlip.hidden = cams.length < 2;
    }
  } catch {
    // Ignore capability probing errors on restricted browsers
  }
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

function scheduleNextFrame(mySession) {
  if (mySession !== state.sessionId || state.cameraStatus !== "active") return;
  state.rafId = requestAnimationFrame((now) => {
    if (mySession !== state.sessionId || state.cameraStatus !== "active") return;

    const minIntervalMs = state.scanMode === "fast" ? 33 : 65;
    if (
      !state.modalOpen &&
      state.cameraInFlight === 0 &&
      now - state.lastScanDispatchAt >= minIntervalMs &&
      els.video.readyState >= 2
    ) {
      try {
        const vw = els.video.videoWidth;
        const vh = els.video.videoHeight;
        if (vw >= 15 && vh >= 15) {
          // Multi-Frame caps at 768px so w*h <= 480,000 px activates 2x Drizzle SR live! (M-4)
          const maxEdge = state.scanMode === "multiframe" ? 768 : state.scanMode === "fast" ? 960 : 1280;
          const scale = Math.min(1, maxEdge / Math.max(vw, vh));
          const cw = Math.max(15, Math.round(vw * scale));
          const ch = Math.max(15, Math.round(vh * scale));

          if (!state.captureCanvas) {
            state.captureCanvas = document.createElement("canvas");
            state.captureCtx = state.captureCanvas.getContext("2d", { willReadFrequently: true });
          }
          if (state.captureCanvas.width !== cw || state.captureCanvas.height !== ch) {
            state.captureCanvas.width = cw;
            state.captureCanvas.height = ch;
          }
          state.captureCtx.drawImage(els.video, 0, 0, cw, ch);
          const imgData = state.captureCtx.getImageData(0, 0, cw, ch);

          state.cameraInFlight += 1;
          state.lastScanDispatchAt = now;
          const jobId = ++state.jobSeq;
          const buf = imgData.data.buffer;

          ensureWorker().postMessage(
            {
              type: "scan",
              id: jobId,
              sessionId: mySession,
              isImage: false,
              width: cw,
              height: ch,
              rgbaBuffer: buf,
              mode: state.scanMode === "fast" ? 0 : 1,
              maxCodes: state.multiQr ? 0 : 1,
              tryInverted: true,
              multiFrame: state.scanMode === "multiframe",
              useWebGpu: state.useWebGpu,
            },
            [buf]
          );
        }
      } catch {
        // Ignore transient video frame read errors
      }
    }
    scheduleNextFrame(mySession);
  });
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
      state.facingMode = state.facingMode === "environment" ? "user" : "environment";
      if (wasRunning) {
        stopCamera();
        // Give mobile camera HAL 120ms to release sensor lock before reopening (M-2)
        await new Promise((r) => setTimeout(r, 120));
        startCamera(nextDeviceId);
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
      if (!state.track) return;
      const val = Number(els.zoomRange.value);
      if (els.zoomValue) els.zoomValue.textContent = `${val.toFixed(1)}x`;
      state.zoomDesired = val;
      flushZoomConstraint(state.sessionId);
    });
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
    if (typeof navigator !== "undefined" && navigator.gpu && els.webGpuLabel) {
      els.webGpuLabel.hidden = false;
    }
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
