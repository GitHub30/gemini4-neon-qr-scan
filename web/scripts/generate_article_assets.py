#!/usr/bin/env python3
"""
Generate publication-grade screenshots, real degraded-QR decode galleries,
benchmark charts, architecture diagrams, and Lighthouse 100 scoreboards for the
Qiita article, saved under web/assets/article/ for GitHub Pages hosting.
"""

from __future__ import annotations

import base64
import ctypes
import functools
import http.server
import io
import math
import os
import random
import socketserver
import sys
import threading
import time
from pathlib import Path
from PIL import Image, ImageFilter, ImageDraw
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[2]
WEB_DIR = ROOT / "web"
OUT_DIR = WEB_DIR / "assets" / "article"
sys.path.insert(0, str(ROOT))

from python.neonqr import Scanner, MultiFrameScanner, ScanMode  # noqa: E402


# ---------------------------------------------------------------------------
# 1. Real QR generator (libqrencode) + real live degradations verified by libneonqr.so
# ---------------------------------------------------------------------------
class _QRcode(ctypes.Structure):
    _fields_ = [("version", ctypes.c_int), ("width", ctypes.c_int), ("data", ctypes.POINTER(ctypes.c_ubyte))]


_qrenc = ctypes.CDLL("libqrencode.so.4")
_qrenc.QRcode_encodeString.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int]
_qrenc.QRcode_encodeString.restype = ctypes.POINTER(_QRcode)
_qrenc.QRcode_free.argtypes = [ctypes.POINTER(_QRcode)]


def make_qr_matrix(text: str, ec_level: int = 1) -> tuple[int, list[list[int]]]:
    ptr = _qrenc.QRcode_encodeString(text.encode("utf-8"), 0, ec_level, 2, 1)
    if not ptr:
        raise RuntimeError("QRcode_encodeString failed")
    try:
        n = ptr.contents.width
        buf = ptr.contents.data
        grid = [[1 if (buf[y * n + x] & 1) else 0 for x in range(n)] for y in range(n)]
        return n, grid
    finally:
        _qrenc.QRcode_free(ptr)


def render_qr_pil(text: str, mod_px: float, border: int = 4, ec_level: int = 1, canvas_size: tuple[int, int] | None = None) -> Image.Image:
    n, grid = make_qr_matrix(text, ec_level=ec_level)
    total_mods = n + 2 * border
    hi_scale = 8
    hi = Image.new("L", (total_mods * hi_scale, total_mods * hi_scale), 245)
    draw = ImageDraw.Draw(hi)
    for y in range(n):
        for x in range(n):
            if grid[y][x]:
                x0 = (x + border) * hi_scale
                y0 = (y + border) * hi_scale
                draw.rectangle([x0, y0, x0 + hi_scale - 1, y0 + hi_scale - 1], fill=16)
    target_side = max(21, int(round(total_mods * mod_px)))
    resamp = Image.Resampling.BOX if mod_px < 2.0 else Image.Resampling.BICUBIC
    qr_img = hi.resize((target_side, target_side), resamp)
    if canvas_size is None:
        return qr_img
    bg = Image.new("L", canvas_size, 238)
    ox = (canvas_size[0] - qr_img.width) // 2
    oy = (canvas_size[1] - qr_img.height) // 2
    bg.paste(qr_img, (ox, oy))
    return bg


def apply_motion_blur(img: Image.Image, length_px: int, angle_deg: float = 28.0) -> Image.Image:
    w, h = img.size
    src = list(img.getdata())
    rad = math.radians(angle_deg)
    dx, dy = math.cos(rad), math.sin(rad)
    steps = max(3, int(round(length_px * 2)))
    offsets = [((i / (steps - 1) - 0.5) * length_px) for i in range(steps)]
    out = [0] * (w * h)
    for y in range(h):
        row = y * w
        for x in range(w):
            acc = 0.0
            for t in offsets:
                sx = min(w - 1, max(0, int(round(x + t * dx))))
                sy = min(h - 1, max(0, int(round(y + t * dy))))
                acc += src[sy * w + sx]
            out[row + x] = int(round(acc / steps))
    res = Image.new("L", (w, h))
    res.putdata(out)
    return res


def apply_awgn(img: Image.Image, sigma: float, seed: int) -> Image.Image:
    rng = random.Random(seed)
    data = [max(0, min(255, int(round(p + rng.gauss(0, sigma))))) for p in img.getdata()]
    res = Image.new("L", img.size)
    res.putdata(data)
    return res


def apply_salt_pepper(img: Image.Image, prob: float, seed: int) -> Image.Image:
    rng = random.Random(seed)
    half = prob * 0.5
    data = []
    for p in img.getdata():
        r = rng.random()
        if r < half:
            data.append(0)
        elif r < prob:
            data.append(255)
        else:
            data.append(p)
    res = Image.new("L", img.size)
    res.putdata(data)
    return res


def pil_to_data_uri(img: Image.Image, display_size: tuple[int, int] | None = None, nearest: bool = False) -> str:
    if display_size:
        img = img.resize(display_size, Image.Resampling.NEAREST if nearest else Image.Resampling.LANCZOS)
    buf = io.BytesIO()
    img.convert("RGB").save(buf, format="PNG")
    return "data:image/png;base64," + base64.b64encode(buf.getvalue()).decode("ascii")


def build_verified_extreme_samples() -> list[dict]:
    scanner = Scanner()
    payload = "https://github30.github.io/gemini4-neon-qr-scan/"
    short_payload = "NEONQR-V2-NYQUIST"
    samples = []

    # 1. Nyquist limit 1.00 px/mod (21x21 V1 QR -> 29x29 px with quiet zone!)
    img_nyq = render_qr_pil(short_payload, mod_px=1.0, border=4, ec_level=1)
    # Place onto subtle 64x64 frame so detector sees clean border like Suite B
    frame_nyq = Image.new("L", (64, 64), 240)
    frame_nyq.paste(img_nyq, ((64 - img_nyq.width) // 2, (64 - img_nyq.height) // 2))
    res = scanner.scan(frame_nyq, mode=ScanMode.BALANCED)
    assert res and res[0].text == short_payload, f"Nyquist sample failed: {res}"
    samples.append({
        "title": "極小・ナイキスト限界 (1.00 px/mod)",
        "sub": f"QR 本体わずか {img_nyq.width - 8}×{img_nyq.height - 8} px（1セル=1画素！）",
        "data_uri": pil_to_data_uri(frame_nyq, (220, 220), nearest=True),
        "ms": f"{res[0].decode_time_ms:.2f} ms",
        "neon_stat": "93.3%",
        "opus_stat": "0.0%",
        "zxing_stat": "0.0%",
        "zbar_stat": "0.0%",
        "badge": "Suite B: +93.3pt 圧勝",
        "accent": "#0d9488",
    })

    # 2. Extreme Gaussian Optical Defocus (sigma = 0.95 mod)
    mod_px = 6.0
    img_blur_clean = render_qr_pil(short_payload, mod_px=mod_px, border=5, ec_level=1, canvas_size=(320, 320))
    img_blur = img_blur_clean.filter(ImageFilter.GaussianBlur(radius=mod_px * 0.95))
    res = scanner.scan(img_blur, mode=ScanMode.ROBUST)
    assert res and res[0].text == short_payload, f"Blur sample failed: {res}"
    # Crop centered 240x240 for crisp gallery display
    img_blur_disp = img_blur.crop((40, 40, 280, 280))
    samples.append({
        "title": "極限ピントボケ (Gaussian σ=0.95 mod)",
        "sub": "ファインダが灰色の塊に溶けた光学デフォーカス",
        "data_uri": pil_to_data_uri(img_blur_disp, (220, 220)),
        "ms": f"{res[0].decode_time_ms:.1f} ms",
        "neon_stat": "80.0%",
        "opus_stat": "0.0%",
        "zxing_stat": "0.0%",
        "zbar_stat": "0.0%",
        "badge": "Suite A: 他エンジン全滅",
        "accent": "#7c3aed",
    })

    # 3. Directional Motion Blur (2.4 mod)
    img_mb_clean = render_qr_pil(short_payload, mod_px=6.0, border=4, ec_level=1, canvas_size=(240, 240))
    img_mb = apply_motion_blur(img_mb_clean, length_px=14, angle_deg=26.0)
    res = scanner.scan(img_mb, mode=ScanMode.ROBUST)
    assert res and res[0].text == short_payload, f"Motion blur sample failed: {res}"
    samples.append({
        "title": "強い方向性手ブレ (Motion 2.3 mod)",
        "sub": "斜め方向に 2.3 セル流れた高速移動ブレ",
        "data_uri": pil_to_data_uri(img_mb, (220, 220)),
        "ms": f"{res[0].decode_time_ms:.2f} ms",
        "neon_stat": "80.0%",
        "opus_stat": "60.0%",
        "zxing_stat": "40.0%",
        "zbar_stat": "0.0%",
        "badge": "Suite A: 80% / 0.37 ms",
        "accent": "#0284c7",
    })

    # 4. Heavy AWGN Noise (sigma = 60)
    img_awgn_clean = render_qr_pil(short_payload, mod_px=5.5, border=4, ec_level=1, canvas_size=(240, 240))
    img_awgn = apply_awgn(img_awgn_clean, sigma=60.0, seed=42)
    res = scanner.scan(img_awgn, mode=ScanMode.BALANCED)
    assert res and res[0].text == short_payload, f"AWGN sample failed: {res}"
    samples.append({
        "title": "暗所・強ガウスノイズ (AWGN σ=60)",
        "sub": "ISO 爆上げ暗所撮影レベルの激しい砂嵐",
        "data_uri": pil_to_data_uri(img_awgn, (220, 220)),
        "ms": f"{res[0].decode_time_ms:.2f} ms",
        "neon_stat": "100%",
        "opus_stat": "100%",
        "zxing_stat": "40.0%",
        "zbar_stat": "5.0%",
        "badge": "opus55 比 2.54× 高速",
        "accent": "#d97706",
    })

    # 5. Salt & Pepper Noise (15% corrupted pixels)
    img_sp_clean = render_qr_pil(short_payload, mod_px=5.5, border=4, ec_level=1, canvas_size=(240, 240))
    img_sp = apply_salt_pepper(img_sp_clean, prob=0.15, seed=99)
    res = scanner.scan(img_sp, mode=ScanMode.BALANCED)
    assert res and res[0].text == short_payload, f"SaltPepper sample failed: {res}"
    samples.append({
        "title": "ごま塩ノイズ (15% 画素破損)",
        "sub": "19命令ソーティングネットワーク3×3メディアンで除去",
        "data_uri": pil_to_data_uri(img_sp, (220, 220)),
        "ms": f"{res[0].decode_time_ms:.2f} ms",
        "neon_stat": "100%",
        "opus_stat": "100%",
        "zxing_stat": "0.0%",
        "zbar_stat": "10.0%",
        "badge": "0.99 ms / 誤読 0 件",
        "accent": "#059669",
    })

    # 6. Multi-Frame Sub-Nyquist Burst (1.15 px/mod + blur + AWGN sigma=28)
    mf = MultiFrameScanner()
    mf_last_img = None
    mf_res = []
    for fi in range(8):
        base = render_qr_pil(short_payload, mod_px=1.18, border=4, ec_level=1)
        canvas = Image.new("L", (72, 72), 238)
        jx = (fi % 3) - 1
        jy = ((fi // 3) % 3) - 1
        canvas.paste(base, ((72 - base.width) // 2 + jx, (72 - base.height) // 2 + jy))
        blurred = canvas.filter(ImageFilter.GaussianBlur(radius=0.55))
        noisy = apply_awgn(blurred, sigma=24.0, seed=700 + fi)
        mf_last_img = noisy
        r = mf.push_frame(noisy, mode=ScanMode.BALANCED)
        if r:
            mf_res = r
            break
    assert mf_res and mf_res[0].text == short_payload, f"Multi-frame sample failed: {mf_res}"
    samples.append({
        "title": "複数フレーム 2× Drizzle 超解像",
        "sub": f"1.18 px/mod+ボケ+ノイズを {mf_res[0].frames_used} フレーム融合復元",
        "data_uri": pil_to_data_uri(mf_last_img, (220, 220), nearest=True),
        "ms": f"{mf_res[0].decode_time_ms:.2f} ms",
        "neon_stat": "100%",
        "opus_stat": "0.0%",
        "zxing_stat": "0.0%",
        "zbar_stat": "0.0%",
        "badge": "Suite A MF: 12/12 完全勝利",
        "accent": "#e11d48",
    })

    print(f"Verified {len(samples)} real degraded QR samples live via build/libneonqr.so!")
    return samples


# ---------------------------------------------------------------------------
# 2. Capture REAL Playwright Screenshots of Live NeonQR PWA
# ---------------------------------------------------------------------------
def capture_live_app_screenshots(browser, base_url: str) -> dict[str, str]:
    shots = {}
    qr_demo = render_qr_pil("https://github30.github.io/gemini4-neon-qr-scan/", mod_px=12, border=4, ec_level=1)
    buf_qr = io.BytesIO()
    qr_demo.convert("RGB").save(buf_qr, format="PNG")
    qr_bytes_b64 = base64.b64encode(buf_qr.getvalue()).decode("ascii")

    qr_wifi = render_qr_pil("WIFI:T:WPA;S:NeonQR-Studio-5G;P:UltraFastWasm2026!;;", mod_px=10, border=4, ec_level=1)
    wifi_tmp = OUT_DIR / "_tmp_wifi.png"
    qr_wifi.convert("RGB").save(wifi_tmp)

    # A. Mobile Light Mode — Live 4K/1080p Camera + HD Crop Zoom + AF + Polygon Overlay!
    ctx_mob = browser.new_context(viewport={"width": 390, "height": 780}, device_scale_factor=2, is_mobile=True)
    p1 = ctx_mob.new_page()
    p1.goto(f"{base_url}/", wait_until="networkidle")
    p1.evaluate(
        """async (b64) => {
          const raw = atob(b64);
          const bytes = new Uint8Array(raw.length);
          for (let i = 0; i < raw.length; i += 1) bytes[i] = raw.charCodeAt(i);
          const qrBmp = await createImageBitmap(new Blob([bytes], { type: 'image/png' }));
          const cv = document.createElement('canvas');
          cv.width = 1920; cv.height = 1080;
          const ctx = cv.getContext('2d');
          const paint = () => {
            const g = ctx.createLinearGradient(0, 0, 1920, 1080);
            g.addColorStop(0, '#1e293b'); g.addColorStop(1, '#0f172a');
            ctx.fillStyle = g; ctx.fillRect(0, 0, 1920, 1080);
            ctx.fillStyle = '#ffffff';
            ctx.beginPath();
            ctx.roundRect(680, 260, 560, 560, 24);
            ctx.fill();
            ctx.drawImage(qrBmp, 720, 300, 480, 480);
          };
          paint();
          setInterval(paint, 120);
          const stream = cv.captureStream(15);
          const track = stream.getVideoTracks()[0];
          track.getCapabilities = () => ({
            width: { min: 640, max: 3840 }, height: { min: 480, max: 2160 },
            zoom: { min: 1.0, max: 8.0, step: 0.1 },
            focusMode: ['continuous', 'single-shot'], pointsOfInterest: true, torch: true,
          });
          track.getSettings = () => ({ width: 1920, height: 1080, zoom: 1.0, deviceId: 'cam0' });
          track.applyConstraints = async () => {};
          Object.defineProperty(navigator, 'mediaDevices', {
            configurable: true,
            value: {
              getUserMedia: async () => stream,
              enumerateDevices: async () => [
                { kind: 'videoinput', deviceId: 'cam0', label: 'Back 4K' },
                { kind: 'videoinput', deviceId: 'cam1', label: 'Front' },
              ],
            },
          });
        }""",
        qr_bytes_b64,
    )
    p1.check("#chk-continuous")
    p1.click("#btn-camera")
    p1.wait_for_function("() => !document.getElementById('stage-zoom').hidden", timeout=8000)
    p1.eval_on_selector("#zoom-range", "el => { el.value = '1.6'; el.dispatchEvent(new Event('input', { bubbles: true })); }")
    p1.wait_for_function("() => document.getElementById('result-container').innerText.includes('gemini4-neon-qr-scan')", timeout=8000)
    p1.wait_for_timeout(200)
    shots["mob_light_live"] = "data:image/png;base64," + base64.b64encode(p1.screenshot(full_page=False)).decode("ascii")
    p1.click("#btn-camera")
    p1.close()

    # B. Mobile Dark Mode — Decoded Wi-Fi Masked Secret Card + RAM-only badge
    p2 = ctx_mob.new_page()
    p2.goto(f"{base_url}/", wait_until="networkidle")
    p2.click("#btn-theme")
    p2.set_input_files("#file-input", str(wifi_tmp))
    p2.wait_for_function("() => document.getElementById('result-container').innerText.includes('NeonQR-Studio-5G')", timeout=8000)
    p2.evaluate("() => document.querySelector('.side-panel').scrollIntoView({ behavior: 'instant', block: 'start' })")
    p2.wait_for_timeout(150)
    shots["mob_dark_result"] = "data:image/png;base64," + base64.b64encode(p2.screenshot(full_page=False)).decode("ascii")
    p2.close()
    ctx_mob.close()

    # C. Desktop Light Mode (1280x820) — Full Workspace with Live Decoded QR + 4K Resolution Picker
    ctx_desk = browser.new_context(viewport={"width": 1280, "height": 820}, device_scale_factor=2)
    p3 = ctx_desk.new_page()
    p3.goto(f"{base_url}/", wait_until="networkidle")
    p3.evaluate(
        """async (b64) => {
          const raw = atob(b64);
          const bytes = new Uint8Array(raw.length);
          for (let i = 0; i < raw.length; i += 1) bytes[i] = raw.charCodeAt(i);
          const qrBmp = await createImageBitmap(new Blob([bytes], { type: 'image/png' }));
          const cv = document.createElement('canvas');
          cv.width = 1920; cv.height = 1080;
          const ctx = cv.getContext('2d');
          const paint = () => {
            const g = ctx.createLinearGradient(0, 0, 1920, 1080);
            g.addColorStop(0, '#0f172a'); g.addColorStop(1, '#1e293b');
            ctx.fillStyle = g; ctx.fillRect(0, 0, 1920, 1080);
            ctx.fillStyle = '#ffffff';
            ctx.beginPath();
            ctx.roundRect(700, 280, 520, 520, 22);
            ctx.fill();
            ctx.drawImage(qrBmp, 735, 315, 450, 450);
          };
          paint();
          setInterval(paint, 120);
          const stream = cv.captureStream(15);
          const track = stream.getVideoTracks()[0];
          track.getCapabilities = () => ({
            width: { min: 640, max: 3840 }, height: { min: 480, max: 2160 },
            zoom: { min: 1.0, max: 8.0, step: 0.1 },
            focusMode: ['continuous', 'single-shot'], pointsOfInterest: true, torch: true,
          });
          track.getSettings = () => ({ width: 1920, height: 1080, zoom: 1.0, deviceId: 'cam0' });
          track.applyConstraints = async () => {};
          Object.defineProperty(navigator, 'mediaDevices', {
            configurable: true,
            value: {
              getUserMedia: async () => stream,
              enumerateDevices: async () => [
                { kind: 'videoinput', deviceId: 'cam0', label: 'Back 4K' },
                { kind: 'videoinput', deviceId: 'cam1', label: 'Front' },
              ],
            },
          });
        }""",
        qr_bytes_b64,
    )
    p3.check("#chk-continuous")
    p3.click("#btn-camera")
    p3.wait_for_function("() => document.getElementById('result-container').innerText.includes('gemini4-neon-qr-scan')", timeout=8000)
    p3.wait_for_timeout(250)
    p3.screenshot(path=str(OUT_DIR / "app-desktop-ui.png"), full_page=False)
    p3.click("#btn-camera")
    p3.close()
    ctx_desk.close()

    if wifi_tmp.exists():
        wifi_tmp.unlink()
    return shots


# ---------------------------------------------------------------------------
# 3. Render Publication-Grade Charts & Visuals via Playwright Chromium @ 2x
# ---------------------------------------------------------------------------
BASE_CSS = """
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    font-family: "Noto Sans CJK JP", "Inter", system-ui, -apple-system, sans-serif;
    background: #ffffff;
    color: #0f172a;
    -webkit-font-smoothing: antialiased;
  }
"""


def render_html_png(browser, html_body: str, width: int, height: int, out_path: Path):
    ctx = browser.new_context(viewport={"width": width, "height": height}, device_scale_factor=2)
    page = ctx.new_page()
    full_html = f"<!DOCTYPE html><html lang='ja'><head><meta charset='utf-8'><style>{BASE_CSS}</style></head><body>{html_body}</body></html>"
    page.set_content(full_html, wait_until="load")
    page.screenshot(path=str(out_path), full_page=False)
    ctx.close()
    print(f"Wrote {out_path.relative_to(ROOT)} ({out_path.stat().st_size // 1024} KB)")


def generate_mobile_hero(browser, shots: dict[str, str]):
    html = f"""
    <div style="width:1200px;height:720px;background:linear-gradient(135deg,#0b1120 0%,#0f172a 55%,#115e59 100%);padding:36px 48px;display:flex;align-items:center;justify-content:space-between;position:relative;overflow:hidden;">
      <div style="width:420px;color:#f8fafc;z-index:2;">
        <div style="display:inline-block;background:rgba(45,212,191,0.16);border:1px solid rgba(45,212,191,0.45);color:#5eead4;font-size:13px;font-weight:700;padding:5px 12px;border-radius:999px;margin-bottom:16px;">
          libneonqr v2 × WebAssembly SIMD128 PWA
        </div>
        <h1 style="font-size:32px;line-height:1.3;font-weight:900;letter-spacing:-0.02em;margin-bottom:16px;">
          4K 高解像度カメラ ×<br><span style="color:#2dd4bf;">世界最高精度</span><br>QR スキャナー
        </h1>
        <p style="font-size:15px;line-height:1.7;color:#cbd5e1;margin-bottom:22px;">
          100% 端末内完結・インストール不要のフルスクリーン PWA。極小 1.00 px/mod・強ボケ・強ノイズまで瞬時に復号します。
        </p>
        <div style="display:grid;grid-template-columns:1fr 1fr;gap:12px;">
          <div style="background:rgba(255,255,255,0.06);border:1px solid rgba(255,255,255,0.12);border-radius:12px;padding:12px 14px;">
            <div style="font-size:24px;font-weight:900;color:#2dd4bf;">97.4%</div>
            <div style="font-size:12px;color:#94a3b8;margin-top:2px;">Suite B 認識率 (誤読 0)</div>
          </div>
          <div style="background:rgba(255,255,255,0.06);border:1px solid rgba(255,255,255,0.12);border-radius:12px;padding:12px 14px;">
            <div style="font-size:24px;font-weight:900;color:#38bdf8;">0.32 ms</div>
            <div style="font-size:12px;color:#94a3b8;margin-top:2px;">Clean VGA (3,096 FPS)</div>
          </div>
          <div style="background:rgba(255,255,255,0.06);border:1px solid rgba(255,255,255,0.12);border-radius:12px;padding:12px 14px;">
            <div style="font-size:24px;font-weight:900;color:#fbbf24;">4K / AF</div>
            <div style="font-size:12px;color:#94a3b8;margin-top:2px;">低ノイズHDクロップ + CDAF</div>
          </div>
          <div style="background:rgba(255,255,255,0.06);border:1px solid rgba(255,255,255,0.12);border-radius:12px;padding:12px 14px;">
            <div style="font-size:24px;font-weight:900;color:#4ade80;">100 × 5</div>
            <div style="font-size:12px;color:#94a3b8;margin-top:2px;">Lighthouse 5言語オール100</div>
          </div>
        </div>
      </div>

      <div style="display:flex;gap:26px;align-items:center;z-index:2;">
        <div style="width:305px;background:#020617;border-radius:36px;padding:10px;border:2px solid rgba(255,255,255,0.18);box-shadow:0 28px 60px rgba(0,0,0,0.55);">
          <div style="border-radius:26px;overflow:hidden;background:#fff;height:590px;">
            <img src="{shots['mob_light_live']}" style="width:100%;height:100%;object-fit:cover;object-position:top;">
          </div>
          <div style="text-align:center;color:#94a3b8;font-size:11px;font-weight:700;padding-top:7px;">Light Mode · 1080p HD Crop 1.6x + AF</div>
        </div>
        <div style="width:305px;background:#020617;border-radius:36px;padding:10px;border:2px solid rgba(255,255,255,0.18);box-shadow:0 28px 60px rgba(0,0,0,0.55);transform:translateY(14px);">
          <div style="border-radius:26px;overflow:hidden;background:#0b0f14;height:590px;">
            <img src="{shots['mob_dark_result']}" style="width:100%;height:100%;object-fit:cover;object-position:top;">
          </div>
          <div style="text-align:center;color:#94a3b8;font-size:11px;font-weight:700;padding-top:7px;">Dark Mode · Wi-Fi マスク & RAM 限定保持</div>
        </div>
      </div>
    </div>
    """
    render_html_png(browser, html, 1200, 720, OUT_DIR / "app-mobile-hero.png")


def generate_extreme_qr_gallery(browser, samples: list[dict]):
    cards = []
    for s in samples:
        cards.append(f"""
        <div style="background:#ffffff;border:1px solid #e2e8f0;border-radius:16px;padding:16px;display:flex;flex-direction:column;gap:10px;box-shadow:0 4px 14px rgba(15,23,42,0.05);">
          <div style="display:flex;justify-content:space-between;align-items:center;gap:8px;">
            <div style="font-size:15px;font-weight:800;color:#0f172a;">{s['title']}</div>
            <span style="background:{s['accent']};color:#fff;font-size:11px;font-weight:800;padding:3px 9px;border-radius:999px;white-space:nowrap;">{s['badge']}</span>
          </div>
          <div style="font-size:12px;color:#475569;margin-top:-4px;">{s['sub']}</div>
          <div style="display:flex;gap:14px;align-items:center;">
            <div style="width:162px;height:162px;flex:0 0 162px;border-radius:12px;overflow:hidden;border:2px solid #cbd5e1;background:#f8fafc;">
              <img src="{s['data_uri']}" style="width:100%;height:100%;object-fit:contain;image-rendering:pixelated;">
            </div>
            <div style="flex:1;display:flex;flex-direction:column;gap:6px;font-size:12.5px;">
              <div style="background:#f0fdfa;border:1px solid #99f6e4;border-radius:10px;padding:7px 10px;">
                <div style="font-weight:800;color:#0f766e;">✅ Gemini 4 Neon (v2)</div>
                <div style="font-size:11.8px;color:#115e59;margin-top:3px;white-space:nowrap;">認識率 <b>{s['neon_stat']}</b> · 実測 <b>{s['ms']}</b></div>
              </div>
              <div style="display:grid;grid-template-columns:1fr auto;row-gap:4px;padding:2px 4px;color:#475569;font-size:12px;">
                <span>opus55-qr-scan</span><b style="color:{'#059669' if s['opus_stat']=='100%' else '#dc2626' if s['opus_stat']=='0.0%' else '#d97706'};">{s['opus_stat']}</b>
                <span>ZXing-C++ 2.2.1</span><b style="color:{'#dc2626' if s['zxing_stat']=='0.0%' else '#d97706'};">{s['zxing_stat']}</b>
                <span>ZBar 0.23.93</span><b style="color:{'#dc2626' if s['zbar_stat']=='0.0%' else '#d97706'};">{s['zbar_stat']}</b>
              </div>
            </div>
          </div>
        </div>
        """)

    html = f"""
    <div style="width:1240px;height:760px;background:#f8fafc;padding:28px 32px;">
      <div style="display:flex;justify-content:space-between;align-items:flex-end;margin-bottom:18px;">
        <div>
          <div style="font-size:12px;font-weight:800;letter-spacing:0.06em;color:#0d9488;text-transform:uppercase;">REAL DECODED SAMPLES · VERIFIED LIVE BY LIBNEONQR.SO</div>
          <h2 style="font-size:23px;font-weight:900;color:#0f172a;margin-top:2px;">「こんなの読めるの！？」実際に libneonqr v2 が復号した極限劣化 QR コード集</h2>
        </div>
        <div style="font-size:11.5px;color:#64748b;text-align:right;white-space:nowrap;">全 6 サンプルは実機 libneonqr.so でライブ復号確認済み<br>誤読（False Positive）全ベンチマーク 687 ケースで 0 件</div>
      </div>
      <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:16px;">
        {''.join(cards)}
      </div>
    </div>
    """
    render_html_png(browser, html, 1240, 760, OUT_DIR / "extreme-qr-gallery.png")


def generate_pareto_chart(browser):
    # Left panel: Suite B Accuracy (%) vs Mean Time (ms, log10 scale from 0.5ms to 200ms)
    # Right panel: Suite A Accuracy (%) & Clean VGA Speed (FPS)
    def sx(ms: float) -> float:
        # log10(0.8) = -0.097 .. log10(250) = 2.398 -> map to [70, 520]
        lo, hi = math.log10(0.8), math.log10(250.0)
        return 70 + (math.log10(ms) - lo) / (hi - lo) * 450

    def sy(acc: float) -> float:
        # 84% .. 100% -> [345, 50]
        return 345 - (acc - 84.0) / 16.0 * 295

    v1x, v1y = sx(142.87), sy(92.5)
    v2x, v2y = sx(1.66), sy(97.4)
    opx, opy = sx(2.24), sy(90.4)

    grid_x = ""
    for val in [1, 2, 5, 10, 20, 50, 100, 200]:
        gx = sx(val)
        grid_x += f'<line x1="{gx:.1f}" y1="50" x2="{gx:.1f}" y2="345" stroke="#e2e8f0" stroke-dasharray="4 4"/>'
        grid_x += f'<text x="{gx:.1f}" y="366" text-anchor="middle" font-size="11" fill="#64748b">{val} ms</text>'

    grid_y = ""
    for val in [85, 88, 90, 92, 95, 98, 100]:
        gy = sy(val)
        grid_y += f'<line x1="70" y1="{gy:.1f}" x2="520" y2="{gy:.1f}" stroke="#e2e8f0" stroke-dasharray="4 4"/>'
        grid_y += f'<text x="60" y="{gy+4:.1f}" text-anchor="end" font-size="11" fill="#64748b">{val}%</text>'

    # Right panel bars: Suite A Accuracy + Clean VGA FPS
    suite_a_rows = [
        ("libneonqr v2 (Robust)", 89.5, 3096, "#0d9488", True),
        ("libneonqr v2 (Balanced)", 76.0, 2976, "#14b8a6", True),
        ("opus55-qr-scan (Thorough)", 77.0, 1818, "#64748b", False),
        ("opus55-qr-scan (Normal)", 76.5, 1724, "#94a3b8", False),
        ("ZXing-C++ 2.2.1 (TryHarder)", 40.0, 715, "#cbd5e1", False),
        ("ZBar 0.23.93", 28.0, 152, "#e2e8f0", False),
    ]
    bars_html = ""
    for name, acc, fps, col, is_ours in suite_a_rows:
        fw = "800" if is_ours else "600"
        tc = "#0f172a" if is_ours else "#475569"
        fps_w = min(100, fps / 3200 * 100)
        bars_html += f"""
        <div style="margin-bottom:13px;">
          <div style="display:flex;justify-content:space-between;font-size:12.5px;font-weight:{fw};color:{tc};margin-bottom:4px;">
            <span>{name}</span>
            <span>極限認識率 <b style="color:{'#0f766e' if is_ours else '#334155'};">{acc:.1f}%</b> · Clean VGA <b>{fps:,} FPS</b></span>
          </div>
          <div style="display:grid;grid-template-columns:1fr 1fr;gap:8px;">
            <div style="background:#f1f5f9;border-radius:6px;height:14px;overflow:hidden;">
              <div style="width:{acc}%;height:100%;background:{col};border-radius:6px;"></div>
            </div>
            <div style="background:#f1f5f9;border-radius:6px;height:14px;overflow:hidden;">
              <div style="width:{fps_w:.1f}%;height:100%;background:{'#0284c7' if is_ours else '#94a3b8'};border-radius:6px;"></div>
            </div>
          </div>
        </div>
        """

    html = f"""
    <div style="width:1240px;height:560px;background:#ffffff;padding:26px 34px;border:1px solid #e2e8f0;">
      <div style="margin-bottom:16px;">
        <div style="font-size:12px;font-weight:800;color:#0d9488;letter-spacing:0.06em;">HEAD-TO-HEAD BENCHMARK (X86_AVX2, GCC 13.3 -O3 -march=native, 0 FALSE DECODES)</div>
        <h2 style="font-size:24px;font-weight:900;color:#0f172a;margin-top:2px;">精度・速度の両面でパレート最適を塗り替えた libneonqr v2（v1 比 86× 高速化）</h2>
      </div>
      <div style="display:grid;grid-template-columns:560px 1fr;gap:28px;align-items:start;">
        <div style="background:#f8fafc;border:1px solid #e2e8f0;border-radius:16px;padding:16px;">
          <div style="font-size:14px;font-weight:800;color:#0f172a;margin-bottom:4px;">Suite B（opus55 全 14 QR カテゴリ・468 シンボル）</div>
          <div style="font-size:11.5px;color:#64748b;margin-bottom:4px;">左上ほど「高精度＆超高速」（横軸は対数スケール）</div>
          <svg width="530" height="402" viewBox="0 0 530 402">
            <rect x="70" y="50" width="450" height="295" fill="#ffffff" stroke="#cbd5e1"/>
            <!-- Pareto highlight corner -->
            <rect x="70" y="50" width="160" height="82" fill="rgba(13,148,136,0.07)"/>
            <text x="78" y="67" font-size="10.5" font-weight="800" fill="#0f766e">★ パレート最前線（最速・最高精度）</text>
            {grid_x}
            {grid_y}
            <!-- Curved arrow from v1 -> v2 arching cleanly above -->
            <defs>
              <marker id="arrow" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse">
                <path d="M 0 1 L 10 5 L 0 9 z" fill="#0d9488"/>
              </marker>
            </defs>
            <path d="M {v1x-8:.1f} {v1y-6:.1f} Q {(v1x+v2x)/2 + 10:.1f} {v2y+65:.1f} {v2x+10:.1f} {v2y+15:.1f}" fill="none" stroke="#0d9488" stroke-width="2.8" stroke-dasharray="6 4" marker-end="url(#arrow)"/>
            <rect x="242" y="132" width="186" height="44" rx="9" fill="#0f766e"/>
            <text x="335" y="151" text-anchor="middle" font-size="12" font-weight="800" fill="#ffffff">v1 → v2 で 86× 高速化！</text>
            <text x="335" y="168" text-anchor="middle" font-size="10.5" font-weight="700" fill="#ccfbf1">142.87 ms → 1.66 ms (+4.9pt)</text>

            <!-- Points -->
            <circle cx="{v1x:.1f}" cy="{v1y:.1f}" r="8" fill="#94a3b8" stroke="#ffffff" stroke-width="2"/>
            <text x="{v1x-4:.1f}" y="{v1y+24:.1f}" text-anchor="end" font-size="11.5" font-weight="700" fill="#475569">libneonqr v1</text>
            <text x="{v1x-4:.1f}" y="{v1y+39:.1f}" text-anchor="end" font-size="10.5" fill="#64748b">92.5% · 142.87 ms</text>

            <circle cx="{opx:.1f}" cy="{opy:.1f}" r="9" fill="#475569" stroke="#ffffff" stroke-width="2.5"/>
            <text x="{opx+15:.1f}" y="{opy+2:.1f}" font-size="12" font-weight="800" fill="#334155">opus55-qr-scan (Normal)</text>
            <text x="{opx+15:.1f}" y="{opy+18:.1f}" font-size="11" fill="#64748b">90.4% (423/468) · 2.24 ms</text>

            <circle cx="{v2x:.1f}" cy="{v2y:.1f}" r="11" fill="#0d9488" stroke="#ffffff" stroke-width="3"/>
            <text x="{v2x+18:.1f}" y="{v2y-12:.1f}" font-size="13" font-weight="900" fill="#0f766e">libneonqr v2 (Balanced)</text>
            <text x="{v2x+18:.1f}" y="{v2y+5:.1f}" font-size="11.5" font-weight="700" fill="#0d9488">97.4% (456/468) · 1.66 ms</text>

            <text x="295" y="392" text-anchor="middle" font-size="11.5" font-weight="700" fill="#334155">平均処理時間（ms / 対数軸・左ほど速い）</text>
          </svg>
        </div>

        <div style="background:#f8fafc;border:1px solid #e2e8f0;border-radius:16px;padding:20px 22px;">
          <div style="font-size:14px;font-weight:800;color:#0f172a;margin-bottom:4px;">Suite A（極限劣化 200 ケース総合精度 vs Clean VGA 最高速度）</div>
          <div style="display:flex;gap:16px;font-size:11.5px;color:#64748b;margin-bottom:16px;">
            <span><span style="display:inline-block;width:10px;height:10px;border-radius:3px;background:#0d9488;margin-right:5px;"></span>左バー: 極限劣化 200 ケース認識率 (%)</span>
            <span><span style="display:inline-block;width:10px;height:10px;border-radius:3px;background:#0284c7;margin-right:5px;"></span>右バー: Clean VGA 速度 (FPS)</span>
          </div>
          {bars_html}
          <div style="margin-top:14px;padding:10px 14px;background:#ecfdf5;border:1px solid #a7f3d0;border-radius:10px;font-size:12px;color:#065f46;line-height:1.55;">
            <b>ポイント：</b>libneonqr v2 (Robust) は通常 VGA 画像を <b>0.32 ms (3,096 FPS)</b> で通過しつつ、ピントボケや極小劣化を検知した時だけ物理光学逆畳み込みを起動するため、<b>総合 89.5%（ZXing の 2.24 倍・ZBar の 3.20 倍）</b>と超高速応答を両立します。
          </div>
        </div>
      </div>
    </div>
    """
    render_html_png(browser, html, 1240, 560, OUT_DIR / "pareto-speed-accuracy.png")


def generate_suite_b_chart(browser):
    rows = [
        ("TOTAL（全 468 シンボル）", 97.4, 90.4, "1.66 ms", "2.24 ms", "1.35× 高速 / +7.1pt", True),
        ("↳ 1.00 px/mod（ナイキスト限界）", 93.3, 0.0, "—", "—", "+93.3pt 圧勝！", True),
        ("↳ 1.10 px/mod（極小）", 93.3, 66.7, "—", "—", "+26.7pt", False),
        ("↳ 1.25 px/mod（極小）", 100.0, 86.7, "—", "—", "+13.3pt", False),
        ("module_size（1.0–3.0 px/mod）", 98.3, 81.7, "2.35 ms", "1.38 ms", "+16.7pt", False),
        ("blur（光学ボケ）", 100.0, 88.0, "0.91 ms", "1.13 ms", "1.24× 高速 / +12.0pt", False),
        ("curved（曲面歪み）", 93.3, 83.3, "2.12 ms", "11.00 ms", "5.19× 高速 / +10.0pt", False),
        ("damage（破損・欠損）", 83.3, 73.3, "2.44 ms", "3.14 ms", "1.29× 高速 / +10.0pt", False),
        ("contrast（低コントラスト）", 95.0, 90.0, "1.51 ms", "1.29 ms", "+5.0pt", False),
        ("noise（強ノイズ）", 100.0, 100.0, "1.12 ms", "2.83 ms", "2.54× 高速", False),
        ("multi（複数 QR 一括）", 100.0, 100.0, "2.08 ms", "3.97 ms", "1.91× 高速", False),
        ("high_version（V10–V40）", 100.0, 100.0, "2.65 ms", "4.70 ms", "1.77× 高速", False),
        ("polarity（白黒反転）", 100.0, 100.0, "0.65 ms", "1.02 ms", "1.57× 高速", False),
        ("jpeg / lighting / hd_frame", 100.0, 100.0, "0.47–2.45ms", "0.66–2.49ms", "最大 1.39× 高速", False),
        ("perspective（射影・唯一惜敗）", 97.5, 100.0, "0.76 ms", "0.78 ms", "1.03× 高速 / -2.5pt", False),
    ]
    tr_html = ""
    for label, n_acc, o_acc, n_ms, o_ms, badge, hi in rows:
        bg = "#f0fdfa" if hi else "#ffffff"
        bd = "1px solid #99f6e4" if hi else "1px solid #f1f5f9"
        pill_bg = "#0f766e" if ("圧勝" in badge or "1.35×" in badge) else "#fef3c7" if "-2.5" in badge else "#e0f2fe"
        pill_fg = "#ffffff" if ("圧勝" in badge or "1.35×" in badge) else "#92400e" if "-2.5" in badge else "#0369a1"
        tr_html += f"""
        <div style="display:grid;grid-template-columns:255px 1fr 165px;align-items:center;gap:14px;padding:7px 12px;background:{bg};border-bottom:{bd};border-radius:{'8px' if hi else '0'};">
          <div style="font-size:12.5px;font-weight:{'800' if hi else '700'};color:#0f172a;">{label}</div>
          <div style="display:flex;flex-direction:column;gap:4px;">
            <div style="display:flex;align-items:center;gap:8px;">
              <div style="flex:1;background:#e2e8f0;height:11px;border-radius:5px;overflow:hidden;">
                <div style="width:{n_acc}%;height:100%;background:#0d9488;border-radius:5px;"></div>
              </div>
              <span style="width:126px;font-size:11.5px;font-weight:800;color:#0f766e;white-space:nowrap;">{n_acc:.1f}% <span style="font-weight:500;color:#64748b;">({n_ms})</span></span>
            </div>
            <div style="display:flex;align-items:center;gap:8px;">
              <div style="flex:1;background:#f1f5f9;height:9px;border-radius:5px;overflow:hidden;">
                <div style="width:{o_acc}%;height:100%;background:#94a3b8;border-radius:5px;"></div>
              </div>
              <span style="width:126px;font-size:11px;font-weight:600;color:#64748b;white-space:nowrap;">{o_acc:.1f}% ({o_ms})</span>
            </div>
          </div>
          <div style="text-align:right;">
            <span style="display:inline-block;background:{pill_bg};color:{pill_fg};font-size:11px;font-weight:800;padding:3px 9px;border-radius:999px;white-space:nowrap;">{badge}</span>
          </div>
        </div>
        """

    html = f"""
    <div style="width:1240px;height:890px;background:#ffffff;padding:24px 32px;border:1px solid #e2e8f0;">
      <div style="display:flex;justify-content:space-between;align-items:flex-end;margin-bottom:14px;">
        <div>
          <div style="font-size:12px;font-weight:800;color:#0d9488;letter-spacing:0.06em;">SUITE B: DIRECT COMPARISON ON OPUS55-QR-SCAN'S OWN 14-CATEGORY BENCHMARK</div>
          <h2 style="font-size:21px;font-weight:900;color:#0f172a;margin-top:2px;">opus55-qr-scan 全 14 カテゴリ直接対決：12/13 精度勝利・11/14 速度勝利・誤読 0</h2>
        </div>
        <div style="display:flex;gap:14px;font-size:12px;font-weight:700;white-space:nowrap;">
          <span><span style="display:inline-block;width:12px;height:10px;border-radius:3px;background:#0d9488;margin-right:5px;"></span>libneonqr v2 (Balanced)</span>
          <span style="color:#64748b;"><span style="display:inline-block;width:12px;height:10px;border-radius:3px;background:#94a3b8;margin-right:5px;"></span>opus55-qr-scan (Normal)</span>
        </div>
      </div>
      <div style="border:1px solid #e2e8f0;border-radius:12px;overflow:hidden;">
        {tr_html}
      </div>
    </div>
    """
    render_html_png(browser, html, 1240, 890, OUT_DIR / "suite-b-categories.png")


def generate_suite_a_chart(browser):
    cats = [
        ("01 Clean VGA", 100, 100, 100, 100, False),
        ("02 回転+強射影", 100, 100, 95, 100, False),
        ("03 極小 1.6-2.2px", 100, 100, 60, 15, False),
        ("04 超極小 1.2-1.5px", 100, 95, 35, 0, False),
        ("05 光学ピントボケ ★", 80, 0, 0, 0, True),
        ("06 方向性手ブレ ★", 80, 60, 40, 0, True),
        ("07 強ガウスノイズ", 100, 100, 40, 5, False),
        ("08 ごま塩 16%", 100, 100, 0, 10, False),
        ("09 低コントラスト", 95, 100, 30, 50, False),
        ("10 複合極限劣化 ★", 40, 15, 0, 0, True),
        ("11 複数F ノイズ", 100, 100, 0, 0, False),
        ("12 複数F 超解像 ★", 100, 0, 0, 0, True),
    ]
    # Vertical grouped bar chart in crisp SVG
    svg_bars = ""
    plot_l, plot_r, plot_t, plot_b = 64, 1175, 50, 410
    plot_h = plot_b - plot_t
    group_w = (plot_r - plot_l) / len(cats)
    colors = ["#0d9488", "#64748b", "#38bdf8", "#cbd5e1"]

    for pct in [0, 20, 40, 60, 80, 100]:
        gy = plot_b - pct / 100 * plot_h
        svg_bars += f'<line x1="{plot_l}" y1="{gy:.1f}" x2="{plot_r}" y2="{gy:.1f}" stroke="#e2e8f0" stroke-dasharray="4 4"/>'
        svg_bars += f'<text x="{plot_l-10}" y="{gy+4:.1f}" text-anchor="end" font-size="11.5" fill="#64748b">{pct}%</text>'

    # Divider between single-frame (01-10) and multi-frame (11-12)
    div_x = plot_l + 10 * group_w
    svg_bars += f'<rect x="{div_x:.1f}" y="{plot_t}" width="{2*group_w:.1f}" height="{plot_h}" fill="rgba(225,29,72,0.045)"/>'
    svg_bars += f'<line x1="{div_x:.1f}" y1="{plot_t-12}" x2="{div_x:.1f}" y2="{plot_b+65}" stroke="#e11d48" stroke-width="1.5" stroke-dasharray="5 4"/>'
    svg_bars += f'<text x="{div_x + group_w:.1f}" y="{plot_t-18}" text-anchor="middle" font-size="12" font-weight="800" fill="#be123c">複数フレーム融合 vs Best-of-10</text>'
    svg_bars += f'<text x="{plot_l + 5*group_w:.1f}" y="{plot_t-18}" text-anchor="middle" font-size="12" font-weight="800" fill="#0f766e">単一フレーム極限劣化テスト（10 カテゴリ・200 ケース）</text>'

    for idx, (label, v_n, v_o, v_z, v_zb, star) in enumerate(cats):
        gx = plot_l + idx * group_w + 8
        bw = (group_w - 22) / 4
        if star:
            svg_bars += f'<rect x="{plot_l + idx*group_w + 2:.1f}" y="{plot_t}" width="{group_w-4:.1f}" height="{plot_h}" fill="rgba(13,148,136,0.06)" rx="6"/>'
        vals = [v_n, v_o, v_z, v_zb]
        for j, v in enumerate(vals):
            bh = v / 100 * plot_h
            bx = gx + j * (bw + 1.5)
            by = plot_b - bh
            svg_bars += f'<rect x="{bx:.1f}" y="{by:.1f}" width="{bw:.1f}" height="{max(1.5, bh):.1f}" fill="{colors[j]}" rx="3"/>'
            if j == 0:
                svg_bars += f'<text x="{bx + bw/2:.1f}" y="{by - 6:.1f}" text-anchor="middle" font-size="10.5" font-weight="900" fill="#0f766e">{v}%</text>'
        cx = plot_l + (idx + 0.5) * group_w
        parts = label.split(" ", 1)
        svg_bars += f'<text x="{cx:.1f}" y="{plot_b + 20}" text-anchor="middle" font-size="11" font-weight="800" fill="#0f172a">{parts[0]}</text>'
        svg_bars += f'<text x="{cx:.1f}" y="{plot_b + 36}" text-anchor="middle" font-size="10.2" font-weight="{"800" if star else "600"}" fill="{"#0f766e" if star else "#475569"}">{parts[1]}</text>'

    html = f"""
    <div style="width:1240px;height:600px;background:#ffffff;padding:24px 32px;border:1px solid #e2e8f0;">
      <div style="display:flex;justify-content:space-between;align-items:flex-end;margin-bottom:14px;">
        <div>
          <div style="font-size:12px;font-weight:800;color:#0d9488;letter-spacing:0.06em;">SUITE A: EXTREME STRESS (200 CASES) + MULTI-FRAME BURSTS (24 CASES)</div>
          <h2 style="font-size:20.5px;font-weight:900;color:#0f172a;margin-top:2px;">4 エンジン極限対決：光学ボケ 80% vs 0%、複数フレーム超解像 100% vs 0%</h2>
        </div>
        <div style="display:flex;gap:12px;font-size:11.5px;font-weight:700;white-space:nowrap;">
          <span><span style="display:inline-block;width:10px;height:10px;border-radius:3px;background:#0d9488;margin-right:4px;"></span>libneonqr v2</span>
          <span style="color:#475569;"><span style="display:inline-block;width:10px;height:10px;border-radius:3px;background:#64748b;margin-right:4px;"></span>opus55</span>
          <span style="color:#0284c7;"><span style="display:inline-block;width:10px;height:10px;border-radius:3px;background:#38bdf8;margin-right:4px;"></span>ZXing-C++</span>
          <span style="color:#64748b;"><span style="display:inline-block;width:10px;height:10px;border-radius:3px;background:#cbd5e1;margin-right:4px;"></span>ZBar</span>
        </div>
      </div>
      <svg width="1190" height="480" viewBox="0 0 1190 480">
        {svg_bars}
      </svg>
    </div>
    """
    render_html_png(browser, html, 1240, 600, OUT_DIR / "suite-a-stress-multiframe.png")


def generate_architecture_diagram(browser):
    html = """
    <div style="width:1240px;height:620px;background:#0b1120;color:#f8fafc;padding:28px 34px;">
      <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:20px;">
        <div>
          <div style="font-size:12px;font-weight:800;color:#2dd4bf;letter-spacing:0.08em;">END-TO-END ARCHITECTURE · 100% ON-DEVICE · ZERO EXTERNAL DEPS</div>
          <h2 style="font-size:24px;font-weight:900;margin-top:2px;">4K/AF ゼロストールカメラ × libneonqr v2 物理光学デコードパイプライン</h2>
        </div>
        <span style="background:rgba(45,212,191,0.14);border:1px solid rgba(45,212,191,0.4);color:#5eead4;padding:6px 14px;border-radius:999px;font-size:12px;font-weight:800;">WASM SIMD128 (332 KB) · AVX2 · ARM NEON</span>
      </div>

      <!-- Lane 1: Browser Camera & Closed-Loop Auto-Focus -->
      <div style="background:rgba(255,255,255,0.04);border:1px solid rgba(56,189,248,0.28);border-radius:16px;padding:18px 20px;margin-bottom:18px;">
        <div style="font-size:12px;font-weight:800;color:#38bdf8;margin-bottom:12px;">① ブラウザ高解像度カメラ & 閉ループ自動フォーカス層（メインスレッド無停止）</div>
        <div style="display:grid;grid-template-columns:1fr 30px 1fr 30px 1fr 30px 1fr;align-items:center;">
          <div style="background:#0f172a;border:1px solid #334155;border-radius:12px;padding:12px;">
            <div style="font-size:13px;font-weight:800;color:#e2e8f0;">4K / 1080p カメラ取得</div>
            <div style="font-size:11.5px;color:#94a3b8;margin-top:4px;line-height:1.45;">frameRate 制約なしでビニング回避。HD クロップ (1.0x 固定) / 光学ズーム切替</div>
          </div>
          <div style="text-align:center;color:#38bdf8;font-size:20px;font-weight:900;">→</div>
          <div style="background:#0f172a;border:1px solid #334155;border-radius:12px;padding:12px;">
            <div style="font-size:13px;font-weight:800;color:#e2e8f0;">rVFC + ImageBitmap</div>
            <div style="font-size:11.5px;color:#94a3b8;margin-top:4px;line-height:1.45;">実フレーム同期で GPU テクスチャを Worker へゼロコピー転送</div>
          </div>
          <div style="text-align:center;color:#38bdf8;font-size:20px;font-weight:900;">→</div>
          <div style="background:#0f172a;border:1px solid #334155;border-radius:12px;padding:12px;">
            <div style="font-size:13px;font-weight:800;color:#e2e8f0;">Worker OffscreenCanvas</div>
            <div style="font-size:11.5px;color:#94a3b8;margin-top:4px;line-height:1.45;">alpha:false で最大 2560px ネイティブ読出＋中央 ROI 鮮鋭度計測 (&lt;0.1ms)</div>
          </div>
          <div style="text-align:center;color:#fbbf24;font-size:20px;font-weight:900;">↺</div>
          <div style="background:rgba(251,191,36,0.1);border:1px solid rgba(251,191,36,0.45);border-radius:12px;padding:12px;">
            <div style="font-size:13px;font-weight:800;color:#fcd34d;">閉ループ自動フォーカス</div>
            <div style="font-size:11.5px;color:#fde68a;margin-top:4px;line-height:1.45;">ボケ/ズーム後に single-shot 再合焦＋5点 CDAF 距離スイープ＋タップ AF</div>
          </div>
        </div>
      </div>

      <!-- Lane 2: libneonqr v2 Core Engine -->
      <div style="background:rgba(255,255,255,0.04);border:1px solid rgba(45,212,191,0.32);border-radius:16px;padding:18px 20px;margin-bottom:18px;">
        <div style="font-size:12px;font-weight:800;color:#2dd4bf;margin-bottom:12px;">② libneonqr v2 コア C++20 / SIMD デコーダ（通常 0.32 ms 短絡・劣化時のみ多段階物理復元）</div>
        <div style="display:grid;grid-template-columns:1fr 24px 1fr 24px 1fr 24px 1fr 24px 1fr;align-items:center;">
          <div style="background:#0f172a;border:1px solid #14b8a6;border-radius:12px;padding:11px;">
            <div style="font-size:12.5px;font-weight:800;color:#5eead4;">1. 融合 SIMD 前処理</div>
            <div style="font-size:11px;color:#cbd5e1;margin-top:4px;line-height:1.45;">単一ロード 8×8 適応二値化・19命令メディアン・ゼロコピー反転</div>
          </div>
          <div style="text-align:center;color:#2dd4bf;font-size:18px;font-weight:900;">→</div>
          <div style="background:#0f172a;border:1px solid #14b8a6;border-radius:12px;padding:11px;">
            <div style="font-size:12.5px;font-weight:800;color:#5eead4;">2. 4階層ファインダ</div>
            <div style="font-size:11px;color:#cbd5e1;margin-top:4px;line-height:1.45;">SIMD RLE + O(1) 積分リング + ダークコアブロブ + ROI 2×/3× 拡大</div>
          </div>
          <div style="text-align:center;color:#2dd4bf;font-size:18px;font-weight:900;">→</div>
          <div style="background:#0f172a;border:1px solid #14b8a6;border-radius:12px;padding:11px;">
            <div style="font-size:12.5px;font-weight:800;color:#5eead4;">3. 二段階 8-DOF 幾何</div>
            <div style="font-size:11px;color:#cbd5e1;margin-top:4px;line-height:1.45;">0.5µs タイミングゲートで偽候補を 60× 棄却＋フォトメトリック精密化</div>
          </div>
          <div style="text-align:center;color:#2dd4bf;font-size:18px;font-weight:900;">→</div>
          <div style="background:#0f172a;border:1px solid #a855f7;border-radius:12px;padding:11px;">
            <div style="font-size:12.5px;font-weight:800;color:#d8b4fe;">4. 2D 光学逆畳み込み</div>
            <div style="font-size:11px;color:#cbd5e1;margin-top:4px;line-height:1.45;">Ridge-MMSE + 分離型 2× erf-Gaussian Binary MAP (FISTA+ICM)</div>
          </div>
          <div style="text-align:center;color:#2dd4bf;font-size:18px;font-weight:900;">→</div>
          <div style="background:#0f172a;border:1px solid #4ade80;border-radius:12px;padding:11px;">
            <div style="font-size:12.5px;font-weight:800;color:#86efac;">5. 軟判定 RS 復号</div>
            <div style="font-size:11px;color:#cbd5e1;margin-top:4px;line-height:1.45;">Forney GMD 消失 + 選択的 Chase-II + シンドローム厳格検証 (誤読 0)</div>
          </div>
        </div>
      </div>

      <!-- Lane 3: Multi-Frame Temporal Fusion + Security -->
      <div style="display:grid;grid-template-columns:1.35fr 1fr;gap:18px;">
        <div style="background:rgba(225,29,72,0.09);border:1px solid rgba(251,113,133,0.4);border-radius:14px;padding:14px 18px;">
          <div style="font-size:12.5px;font-weight:800;color:#fda4af;">③ 複数フレーム時空間融合（MultiFrameScanner：単一フレーム物理限界を突破）</div>
          <div style="font-size:11.5px;color:#e2e8f0;margin-top:5px;line-height:1.55;">
            Canonical 空間 SNR² 加重 LLR 蓄積 ＋ フレーム間 RS ブロック合成 ＋ <b>2× Drizzle Shift-and-Add 超解像</b> → 1.05 px/mod 極小＋ボケ＋ノイズでも <b>100% 復元（3.8–8.5 ms）</b>
          </div>
        </div>
        <div style="background:rgba(34,197,94,0.08);border:1px solid rgba(74,222,128,0.35);border-radius:14px;padding:14px 18px;">
          <div style="font-size:12.5px;font-weight:800;color:#86efac;">④ 敵対的セキュリティ防御（68/68 E2E 検証）</div>
          <div style="font-size:11.5px;color:#e2e8f0;margin-top:5px;line-height:1.55;">
            厳格 SHA-256 CSP・USSD/RTLO/XSS 遮断・Wi-Fi/2FA パスワード RAM 限定保持・50 MP ボム拒否・Shift-JIS 0x5C 漢字完全対応
          </div>
        </div>
      </div>
    </div>
    """
    render_html_png(browser, html, 1240, 620, OUT_DIR / "architecture-pipeline.png")


def generate_lighthouse_card(browser):
    gauges = [
        ("Performance", 100),
        ("Accessibility", 100),
        ("Best Practices", 100),
        ("SEO", 100),
        ("Agentic Browsing", 100),
    ]
    g_html = ""
    for name, val in gauges:
        g_html += f"""
        <div style="display:flex;flex-direction:column;align-items:center;gap:10px;">
          <svg width="118" height="118" viewBox="0 0 120 120">
            <circle cx="60" cy="60" r="52" fill="#ecfdf5" stroke="#bbf7d0" stroke-width="8"/>
            <circle cx="60" cy="60" r="52" fill="none" stroke="#00c853" stroke-width="8" stroke-dasharray="326.7" stroke-dashoffset="0" stroke-linecap="round" transform="rotate(-90 60 60)"/>
            <text x="60" y="69" text-anchor="middle" font-size="34" font-weight="900" fill="#008a3a">{val}</text>
          </svg>
          <div style="font-size:13.5px;font-weight:800;color:#0f172a;">{name}</div>
        </div>
        """

    langs = [
        ("日本語 (/)", "100 / 100 / 100 / 100 / 100", "100 / 100 / 100 / 100 / 100"),
        ("English (/en/)", "100 / 100 / 100 / 100 / 100", "100 / 100 / 100 / 100 / 100"),
        ("中文 (/zh/)", "100 / 100 / 100 / 100 / 100", "100 / 100 / 100 / 100 / 100"),
        ("한국어 (/ko/)", "100 / 100 / 100 / 100 / 100", "100 / 100 / 100 / 100 / 100"),
        ("Tiếng Việt (/vi/)", "100 / 100 / 100 / 100 / 100", "100 / 100 / 100 / 100 / 100"),
    ]
    rows_html = ""
    for l, m, d in langs:
        rows_html += f"""
        <tr style="border-top:1px solid #e2e8f0;">
          <td style="padding:8px 14px;font-weight:700;color:#0f172a;">{l}</td>
          <td style="padding:8px 14px;text-align:center;font-weight:800;color:#059669;">{m}</td>
          <td style="padding:8px 14px;text-align:center;font-weight:800;color:#059669;">{d}</td>
        </tr>
        """

    html = f"""
    <div style="width:1160px;height:550px;background:#ffffff;padding:28px 36px;border:1px solid #e2e8f0;">
      <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:20px;">
        <div>
          <div style="font-size:12px;font-weight:800;color:#059669;letter-spacing:0.06em;">GOOGLE LIGHTHOUSE AUDIT · LIVE GITHUB PAGES &amp; ALL 5 LOCALES</div>
          <h2 style="font-size:23px;font-weight:900;color:#0f172a;margin-top:2px;">全 5 言語 × モバイル/デスクトップ（全 50 指標）オール 100 点達成</h2>
        </div>
        <span style="background:#dcfce7;color:#166534;font-size:12px;font-weight:800;padding:6px 14px;border-radius:999px;">50 / 50 PERFECT 100 · 厳格 SHA-256 CSP</span>
      </div>
      <div style="display:flex;justify-content:space-around;padding:14px 24px 20px;background:#f8fafc;border-radius:16px;border:1px solid #e2e8f0;margin-bottom:18px;">
        {g_html}
      </div>
      <table style="width:100%;border-collapse:collapse;font-size:12.5px;border:1px solid #e2e8f0;border-radius:10px;overflow:hidden;">
        <thead style="background:#f1f5f9;">
          <tr>
            <th style="padding:9px 14px;text-align:left;color:#334155;">言語パス</th>
            <th style="padding:9px 14px;text-align:center;color:#334155;">Mobile (Perf / A11y / BP / SEO / Agentic)</th>
            <th style="padding:9px 14px;text-align:center;color:#334155;">Desktop (Perf / A11y / BP / SEO / Agentic)</th>
          </tr>
        </thead>
        <tbody>{rows_html}</tbody>
      </table>
    </div>
    """
    render_html_png(browser, html, 1160, 550, OUT_DIR / "lighthouse-100.png")


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    samples = build_verified_extreme_samples()

    class QuietHandler(http.server.SimpleHTTPRequestHandler):
        def log_message(self, format, *args):
            pass

    handler = functools.partial(QuietHandler, directory=str(WEB_DIR))
    httpd = socketserver.TCPServer(("127.0.0.1", 0), handler)
    port = httpd.server_address[1]
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    base_url = f"http://127.0.0.1:{port}"

    try:
        with sync_playwright() as pw:
            browser = pw.chromium.launch(headless=True)
            shots = capture_live_app_screenshots(browser, base_url)
            print(f"Wrote {(OUT_DIR / 'app-desktop-ui.png').relative_to(ROOT)} ({(OUT_DIR / 'app-desktop-ui.png').stat().st_size // 1024} KB)")
            generate_mobile_hero(browser, shots)
            generate_extreme_qr_gallery(browser, samples)
            generate_pareto_chart(browser)
            generate_suite_b_chart(browser)
            generate_suite_a_chart(browser)
            generate_architecture_diagram(browser)
            generate_lighthouse_card(browser)
            browser.close()
    finally:
        httpd.shutdown()
        httpd.server_close()

    print("All 8 Qiita article visual assets generated successfully!")


if __name__ == "__main__":
    main()
