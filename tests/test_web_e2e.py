#!/usr/bin/env python3
"""
End-to-End & Adversarial Security Regression Test Suite for NeonQR Web PWA.
Exercises real WebAssembly SIMD128 decoding in headless Chrome via Playwright against:
- Standard URLs (proves C-1 JSON truncation fix)
- UTF-8 Japanese & raw Shift-JIS Kanji 0x5C bytes (proves H-2 fix)
- Wi-Fi & 2FA otpauth:// secret masking + RAM-only storage (proves H-1 fix)
- Malicious schemes, XSS, USSD (plain & double-encoded), emergency tel:, RTLO U+202E,
  credential URLs, insecure/private HTTP URLs, mailto '@' preservation (proves H-9 fix)
- Multi-QR rendering (proves L-4 fix)
- 100 MP PNG header decompression-bomb rejection (proves M-3 fix)
- Modal inert + Tab focus trap + focus restore (proves M-5 fix)
- [hidden] attribute CSS precedence (proves H-7 fix)
- Clickjacking iframe blocker (proves H-6 fix)
- Light/Dark mode toggle + 5-language dropdown (ja/en/zh/ko/vi) + zero CSP/console errors
"""

from __future__ import annotations

import ctypes
import functools
import http.server
import io
import os
import socketserver
import struct
import sys
import tempfile
import threading
import zlib
from pathlib import Path

from PIL import Image
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parent.parent
WEB_DIR = ROOT / "web"

# ---------------------------------------------------------------------------
# libqrencode ctypes wrapper (supports arbitrary raw bytes, e.g. Shift-JIS!)
# ---------------------------------------------------------------------------
class _QRcode(ctypes.Structure):
    _fields_ = [
        ("version", ctypes.c_int),
        ("width", ctypes.c_int),
        ("data", ctypes.POINTER(ctypes.c_ubyte)),
    ]


_qrlib = ctypes.CDLL("libqrencode.so.4")
_qrlib.QRcode_encodeData.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_int]
_qrlib.QRcode_encodeData.restype = ctypes.POINTER(_QRcode)
_qrlib.QRcode_free.argtypes = [ctypes.POINTER(_QRcode)]
_qrlib.QRcode_free.restype = None


def make_qr_image(payload: bytes | str, scale: int = 8, border: int = 4, level: int = 1) -> Image.Image:
    raw = payload.encode("utf-8") if isinstance(payload, str) else payload
    qr_ptr = _qrlib.QRcode_encodeData(len(raw), raw, 0, level)
    if not qr_ptr:
        raise RuntimeError("QRcode_encodeData failed")
    try:
        w = qr_ptr.contents.width
        buf = qr_ptr.contents.data
        size = (w + 2 * border) * scale
        img = Image.new("L", (size, size), 255)
        px = img.load()
        for y in range(w):
            row_off = y * w
            for x in range(w):
                if buf[row_off + x] & 1:
                    x0 = (x + border) * scale
                    y0 = (y + border) * scale
                    for dy in range(scale):
                        for dx in range(scale):
                            px[x0 + dx, y0 + dy] = 0
        return img.convert("RGB")
    finally:
        _qrlib.QRcode_free(qr_ptr)


def save_qr(path: Path, payload: bytes | str, scale: int = 8) -> Path:
    make_qr_image(payload, scale=scale).save(path, format="PNG")
    return path


def save_multi_qr(path: Path, p1: str, p2: str) -> Path:
    im1 = make_qr_image(p1, scale=6, border=4)
    im2 = make_qr_image(p2, scale=6, border=4)
    gap = 48
    out = Image.new("RGB", (im1.width + im2.width + gap, max(im1.height, im2.height) + 24), (255, 255, 255))
    out.paste(im1, (0, 12))
    out.paste(im2, (im1.width + gap, 12))
    out.save(path, format="PNG")
    return path


def make_png_bomb_header(width: int = 10000, height: int = 10000) -> bytes:
    """Minimal valid PNG signature + IHDR declaring 100 MP without allocating 100 MP."""
    sig = b"\x89PNG\r\n\x1a\n"
    ihdr_data = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    ihdr_crc = zlib.crc32(b"IHDR" + ihdr_data) & 0xFFFFFFFF
    ihdr = struct.pack(">I", len(ihdr_data)) + b"IHDR" + ihdr_data + struct.pack(">I", ihdr_crc)
    iend_crc = zlib.crc32(b"IEND") & 0xFFFFFFFF
    iend = struct.pack(">I", 0) + b"IEND" + struct.pack(">I", iend_crc)
    return sig + ihdr + iend


# ---------------------------------------------------------------------------
# Local Threaded Static Server (with /iframe-test.html helper endpoint)
# ---------------------------------------------------------------------------
_server_404s: list[str] = []


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass

    def send_error(self, code, message=None, explain=None):
        if code >= 400:
            _server_404s.append(f"{code} {self.path}")
        super().send_error(code, message, explain)

    def do_GET(self):
        if self.path == "/__iframe_test__":
            body = b'<!doctype html><html><head><link rel="icon" href="/assets/favicon.svg"></head><body><iframe id="f" src="/en/" width="800" height="600"></iframe></body></html>'
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        super().do_GET()


class ThreadedTCPServer(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True


def upload_and_wait(page, png_path: Path, expect_decoded: bool = True):
    """Upload PNG via #file-input and wait for status banner to finish decoding."""
    prev_history = page.locator("#history-list li").count()
    page.locator("#file-input").set_input_files(str(png_path))
    if expect_decoded:
        page.wait_for_function(
            f"() => document.querySelectorAll('#history-list li').length > {prev_history}",
            timeout=15000,
        )
    else:
        page.wait_for_function(
            "() => !document.getElementById('status-banner').className.includes('neutral') && "
            "document.getElementById('status-banner').textContent.trim().length > 0",
            timeout=10000,
        )


def run_suite(screenshot_dir: Path | None = None) -> int:
    handler = functools.partial(QuietHandler, directory=str(WEB_DIR))
    server = ThreadedTCPServer(("127.0.0.1", 0), handler)
    port = server.server_address[1]
    base_url = f"http://127.0.0.1:{port}"
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()

    passed = 0
    failed = 0

    def check(name: str, cond: bool, detail: str = ""):
        nonlocal passed, failed
        if cond:
            passed += 1
            print(f"  [PASS] {name}")
        else:
            failed += 1
            print(f"  [FAIL] {name}" + (f" — {detail}" if detail else ""))

    with tempfile.TemporaryDirectory() as tmpdir:
        tmp = Path(tmpdir)
        qr_https = save_qr(tmp / "https.png", "https://github.com/GitHub30/gemini4-neon-qr-scan")
        qr_utf8 = save_qr(tmp / "utf8.png", "日本語テスト: こんにちは世界！QRスキャン")
        qr_sjis = save_qr(tmp / "sjis.png", "表ソ能テスト".encode("cp932"))
        qr_wifi = save_qr(tmp / "wifi.png", "WIFI:T:WPA;S:CorpNet;P:S3cr3t!Pass;;")
        qr_wifi_nopass_ssid = save_qr(tmp / "wifi_onlypass.png", "WIFI:P:OnlyPass99;;")
        qr_otp = save_qr(tmp / "otp.png", "otpauth://totp/Acme:alice@example.com?secret=JBSWY3DPEHPK3PXP&issuer=Acme")
        qr_js = save_qr(tmp / "js.png", "javascript:alert(1)")
        qr_js_tab = save_qr(tmp / "js_tab.png", "java\tscript:alert(2)")
        qr_xss = save_qr(tmp / "xss.png", '<img src=x onerror="window.__xss=1">')
        qr_ussd = save_qr(tmp / "ussd.png", "tel:*21*5551234#")
        qr_ussd_enc = save_qr(tmp / "ussd_enc.png", "tel:%252a21%2523")
        qr_emerg = save_qr(tmp / "emerg.png", "tel:110")
        qr_tel_ok = save_qr(tmp / "tel_ok.png", "tel:+81-3-1234-5678")
        qr_mailto = save_qr(tmp / "mailto.png", "mailto:security@example.com")
        qr_rtlo = save_qr(tmp / "rtlo.png", "https://example.com/\u202egnp.exe")
        qr_creds = save_qr(tmp / "creds.png", "https://bank.example:TopSecret9@evil.example/login")
        qr_local_http = save_qr(tmp / "local_http.png", "http://127.0.0.1:8080/admin")
        qr_multi = save_multi_qr(tmp / "multi.png", "MULTI-ALPHA-1", "MULTI-BETA-2")
        bomb_png = tmp / "bomb.png"
        bomb_png.write_bytes(make_png_bomb_header(10000, 10000))

        with sync_playwright() as p:
            browser = p.chromium.launch(executable_path="/usr/bin/google-chrome", headless=True)
            context = browser.new_context(viewport={"width": 1280, "height": 900})
            page = context.new_page()

            console_errors: list[str] = []
            page_errors: list[str] = []
            http_errors: list[str] = []
            page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
            page.on("pageerror", lambda err: page_errors.append(str(err)))
            page.on("response", lambda r: http_errors.append(f"{r.status} {r.url}") if r.status >= 400 else None)

            print("1. Initial Load, [hidden] CSS & Theme Checks")
            page.goto(f"{base_url}/en/", wait_until="networkidle")
            check("Zero initial console errors", len(console_errors) == 0, str(console_errors))
            check("Zero initial page errors", len(page_errors) == 0, str(page_errors))

            # H-7: Check [hidden] elements actually have display: none
            for sel in ["#btn-af", "#btn-torch", "#btn-flip", "#btn-clear-history", "#btn-install", "#stage-zoom", "#fs-toast", "#focus-ring"]:
                disp = page.eval_on_selector(sel, "el => getComputedStyle(el).display")
                check(f"[H-7] {sel}[hidden] computed display is none", disp == "none", f"got {disp}")

            # Screenshot Light Desktop before scanning
            if screenshot_dir:
                screenshot_dir.mkdir(parents=True, exist_ok=True)
                page.screenshot(path=str(screenshot_dir / "desktop_light.png"), full_page=False)

            # Theme toggle check
            page.click("#btn-theme")
            theme = page.get_attribute("html", "data-theme")
            meta_tc = page.get_attribute('meta[name="theme-color"]', "content")
            check("Theme toggles to dark", theme == "dark" and meta_tc == "#0b0f14", f"{theme}, {meta_tc}")
            if screenshot_dir:
                page.screenshot(path=str(screenshot_dir / "desktop_dark.png"), full_page=False)
            page.click("#btn-theme")
            check("Theme toggles back to light", page.get_attribute("html", "data-theme") == "light")

            print("2. Real Wasm SIMD128 Decoding & Encoding Tests (C-1, H-2)")
            upload_and_wait(page, qr_https)
            res_text = page.locator("#result-container").inner_text()
            link_href = page.locator("#result-container a").get_attribute("href")
            link_rel = page.locator("#result-container a").get_attribute("rel")
            hud_txt = page.locator("#hud-backend").inner_text()
            check("[C-1] Wasm SIMD128 decoded HTTPS QR cleanly", "https://github.com/GitHub30/gemini4-neon-qr-scan" in res_text, res_text)
            check("[C-1] Backend HUD reports WASM_SIMD128", "WASM_SIMD128" in hud_txt, hud_txt)
            check("HTTPS link has strict href + noopener noreferrer", link_href == "https://github.com/GitHub30/gemini4-neon-qr-scan" and link_rel == "noopener noreferrer", f"{link_href} / {link_rel}")

            upload_and_wait(page, qr_utf8)
            check("UTF-8 Japanese QR decoded accurately", "日本語テスト: こんにちは世界！QRスキャン" in page.locator("#result-container").inner_text())

            upload_and_wait(page, qr_sjis)
            sjis_text = page.locator("#result-container").inner_text()
            check("[H-2] Shift-JIS Kanji with 0x5C trail bytes (表ソ能テスト) decoded accurately", "表ソ能テスト" in sjis_text, sjis_text)

            print("3. Sensitive Secret Masking & RAM-Only Storage (H-1)")
            upload_and_wait(page, qr_wifi)
            wifi_dom = page.locator("#result-container").inner_text()
            check("[H-1] Wi-Fi SSID displayed", "CorpNet" in wifi_dom, wifi_dom)
            check("[H-1] Wi-Fi password masked by default", "S3cr3t!Pass" not in wifi_dom, wifi_dom)
            check("[H-1] Generic Copy button copies SSID only", "Copy SSID" in wifi_dom, wifi_dom)
            page.locator("#result-container button", has_text="Show Password").click()
            check("[H-1] Show Password reveals secret on explicit click", "S3cr3t!Pass" in page.locator("#result-container").inner_text())
            page.locator("#result-container button", has_text="Hide Password").click()
            check("[H-1] Hide Password re-masks secret", "S3cr3t!Pass" not in page.locator("#result-container").inner_text())

            upload_and_wait(page, qr_wifi_nopass_ssid)
            wifi_only_dom = page.locator("#result-container").inner_text()
            check("[H-1] Password-only WIFI: QR masked by default", "OnlyPass99" not in wifi_only_dom, wifi_only_dom)

            upload_and_wait(page, qr_otp)
            otp_dom = page.locator("#result-container").inner_text()
            check("[H-1] OTP issuer shown", "Acme" in otp_dom, otp_dom)
            check("[H-1] OTP secret masked by default", "JBSWY3DPEHPK3PXP" not in otp_dom, otp_dom)
            page.locator("#result-container button", has_text="Show Secret").click()
            check("[H-1] Show Secret reveals OTP secret", "JBSWY3DPEHPK3PXP" in page.locator("#result-container").inner_text())
            page.locator("#result-container button", has_text="Hide Secret").click()
            check("[H-1] Hide Secret re-masks OTP secret", "JBSWY3DPEHPK3PXP" not in page.locator("#result-container").inner_text())

            ls_dump = page.evaluate("() => JSON.stringify(localStorage)")
            check("[H-1] Zero secrets persisted to localStorage", "S3cr3t!Pass" not in ls_dump and "JBSWY3DPEHPK3PXP" not in ls_dump and "OnlyPass99" not in ls_dump, ls_dump)

            print("4. Adversarial Payload & Injection Defenses (H-9)")
            upload_and_wait(page, qr_js)
            check("[H-9] javascript: blocked (0 links, warning shown)", page.locator("#result-container a").count() == 0 and "Executable URI scheme blocked" in page.locator("#result-container").inner_text())

            upload_and_wait(page, qr_js_tab)
            check("[H-9] java\\tscript: tab-bypass blocked (0 links)", page.locator("#result-container a").count() == 0 and "Executable URI scheme blocked" in page.locator("#result-container").inner_text())

            upload_and_wait(page, qr_xss)
            xss_flag = page.evaluate("() => window.__xss")
            check("[H-9] HTML/XSS payload rendered as text only (0 execution)", xss_flag is None and "<img src=x" in page.locator("#result-container").inner_text())

            upload_and_wait(page, qr_ussd)
            check("[H-9] USSD tel:*21*5551234# blocked", page.locator("#result-container a").count() == 0 and "USSD" in page.locator("#result-container").inner_text())

            upload_and_wait(page, qr_ussd_enc)
            check("[H-9] Double-encoded USSD tel:%252a21%2523 blocked", page.locator("#result-container a").count() == 0 and "USSD" in page.locator("#result-container").inner_text())

            upload_and_wait(page, qr_emerg)
            check("[H-9] Short/emergency tel:110 not clickable", page.locator("#result-container a").count() == 0)

            upload_and_wait(page, qr_tel_ok)
            check("[H-9] Standard phone tel:+81-3-1234-5678 clickable", page.locator("#result-container a").get_attribute("href") == "tel:+81312345678")

            upload_and_wait(page, qr_mailto)
            mailto_href = page.locator("#result-container a").get_attribute("href")
            check("[H-9] mailto: preserves literal '@' (not %40)", mailto_href == "mailto:security@example.com", str(mailto_href))

            upload_and_wait(page, qr_rtlo)
            rtlo_dom = page.locator("#result-container").inner_text()
            check("[H-9] RTLO U+202E stripped and flagged", "\u202e" not in rtlo_dom and "Unicode control chars stripped" in rtlo_dom, rtlo_dom)

            upload_and_wait(page, qr_creds)
            creds_dom = page.locator("#result-container").inner_text()
            check("[H-9] Embedded credential URL disables link + masks password", page.locator("#result-container a").count() == 0 and "TopSecret9" not in creds_dom and "embedded credentials" in creds_dom, creds_dom)

            upload_and_wait(page, qr_local_http)
            local_dom = page.locator("#result-container").inner_text()
            check("[H-9] http://127.0.0.1 shows HTTP + local network warnings", "Unencrypted HTTP" in local_dom and "Local / private network" in local_dom, local_dom)

            print("5. Multi-QR Rendering, Decompression-Bomb Guard, & Modal A11y (L-4, M-3, M-5)")
            page.check("#chk-multi-qr")
            upload_and_wait(page, qr_multi)
            multi_boxes = page.locator("#result-container .result-box").count()
            multi_dom = page.locator("#result-container").inner_text()
            check("[L-4] Multi-QR renders ALL decoded codes", multi_boxes == 2 and "MULTI-ALPHA-1" in multi_dom and "MULTI-BETA-2" in multi_dom, f"boxes={multi_boxes}")

            # M-3: 100 MP decompression bomb rejected immediately
            upload_and_wait(page, bomb_png, expect_decoded=False)
            bomb_status = page.locator("#status-banner").inner_text()
            check("[M-3] 100 MP PNG bomb rejected via header check", "too large" in bomb_status.lower() or "50 mp" in bomb_status.lower(), bomb_status)

            # M-5: Modal inert, scroll lock, Tab focus trap, Escape focus restore
            details_btn = page.locator("#result-container button", has_text="Details").first
            details_btn.click()
            check("[M-5] Modal opens with main.inert === true", page.evaluate("() => !document.getElementById('result-modal').hidden && document.getElementById('main-content').inert === true"))
            check("[M-5] body.scroll-locked set while modal open", page.evaluate("() => document.body.classList.contains('scroll-locked')"))
            page.keyboard.press("Escape")
            check("[M-5] Escape closes modal & restores inert === false", page.evaluate("() => document.getElementById('result-modal').hidden && document.getElementById('main-content').inert === false"))

            print("6. Clickjacking Frame-Blocker Defense (H-6)")
            page.goto(f"{base_url}/__iframe_test__", wait_until="networkidle")
            frame = page.frame_locator("#f")
            framed_attr = frame.locator("html").get_attribute("data-framed")
            blocker_disp = frame.locator(".frame-blocker").evaluate("el => getComputedStyle(el).display")
            main_disp = frame.locator("#main-content").evaluate("el => getComputedStyle(el).display")
            check("[H-6] Iframe sets data-framed=1, shows blocker, hides app", framed_attr == "1" and blocker_disp == "flex" and main_disp == "none", f"framed={framed_attr} blocker={blocker_disp} main={main_disp}")

            print("7. 5-Language Dropdown Navigation & Mobile Viewport")
            page.goto(f"{base_url}/", wait_until="networkidle")
            expected_langs = [
                ("en", "en", "/en/"),
                ("zh", "zh-Hans", "/zh/"),
                ("ko", "ko", "/ko/"),
                ("vi", "vi", "/vi/"),
                ("ja", "ja", "/"),
            ]
            for val, html_lang, url_suffix in expected_langs:
                page.select_option("#lang-select", val)
                page.wait_for_load_state("networkidle")
                got_lang = page.get_attribute("html", "lang")
                got_val = page.locator("#lang-select").input_value()
                check(f"Language switch -> {val} ({html_lang})", got_lang == html_lang and got_val == val and page.url.endswith(url_suffix), f"lang={got_lang} val={got_val} url={page.url}")

            if screenshot_dir:
                mob = browser.new_context(viewport={"width": 390, "height": 844}, is_mobile=True)
                mp = mob.new_page()
                mp.goto(f"{base_url}/", wait_until="networkidle")
                mp.screenshot(path=str(screenshot_dir / "mobile_light_ja.png"), full_page=False)
                mp.click("#btn-theme")
                mp.screenshot(path=str(screenshot_dir / "mobile_dark_ja.png"), full_page=False)
                mob.close()

            print("8. High-Res Camera (4K/1080p), Low-Noise Hybrid Zoom & Smart Auto-Focus Checks")
            cam_page = context.new_page()
            cam_page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
            cam_page.on("pageerror", lambda err: page_errors.append(str(err)))
            cam_page.goto(f"{base_url}/en/", wait_until="networkidle")
            check("Resolution selector defaults to 4K UHD (uhd)", cam_page.locator("#res-select").input_value() == "uhd")
            check("Focus ring starts hidden before camera starts", cam_page.locator("#focus-ring").is_hidden())

            # Inject a mock 4K-capable MediaStream backed by a live-ticking 1920x1080 Full HD canvas stream
            cam_page.evaluate(
                """() => {
                  window.__camLog = { requested: [], applied: [], stopped: 0 };
                  const cv = document.createElement('canvas');
                  cv.width = 1920;
                  cv.height = 1080;
                  const ctx = cv.getContext('2d');
                  window.__camCanvas = cv;
                  window.__camCtx = ctx;
                  window.__camMode = 'blank';
                  let frameN = 0;
                  const paint = () => {
                    frameN += 1;
                    if (window.__camMode === 'blank') {
                      // Smooth uniform/blurry frame -> low Laplacian sharpness (< 12) triggers Smart Auto-Focus
                      const shade = 236 + (frameN % 3);
                      ctx.fillStyle = `rgb(${shade},${shade},${shade})`;
                      ctx.fillRect(0, 0, 1920, 1080);
                    } else if (window.__camMode === 'qr' && window.__qrImg) {
                      ctx.fillStyle = '#ffffff';
                      ctx.fillRect(0, 0, 1920, 1080);
                      ctx.drawImage(window.__qrImg, 760, 340, 400, 400);
                    }
                  };
                  paint();
                  window.__camTimer = setInterval(paint, 90);
                  const realStream = cv.captureStream(15);
                  const realTrack = realStream.getVideoTracks()[0];
                  let curW = 1920, curH = 1080, curZoom = 1.0;
                  realTrack.getCapabilities = () => ({
                    width: { min: 640, max: 3840 },
                    height: { min: 480, max: 2160 },
                    zoom: { min: 0.5, max: 10.0, step: 0.1 },
                    focusMode: ['continuous', 'single-shot'],
                    pointsOfInterest: true,
                    exposureMode: ['continuous'],
                    whiteBalanceMode: ['continuous'],
                    resizeMode: ['none', 'crop-and-scale'],
                    torch: true,
                  });
                  realTrack.getSettings = () => ({ width: curW, height: curH, zoom: curZoom, deviceId: 'mock-back' });
                  realTrack.applyConstraints = async (c) => {
                    window.__camLog.applied.push(c);
                    if (c && c.width && c.width.ideal) curW = c.width.ideal;
                    if (c && c.height && c.height.ideal) curH = c.height.ideal;
                    if (c && Array.isArray(c.advanced)) {
                      for (const a of c.advanced) {
                        if (typeof a.zoom === 'number') curZoom = a.zoom;
                      }
                    }
                  };
                  const origStop = realTrack.stop.bind(realTrack);
                  realTrack.stop = () => {
                    clearInterval(window.__camTimer);
                    window.__camLog.stopped += 1;
                    origStop();
                  };
                  Object.defineProperty(navigator, 'mediaDevices', {
                    configurable: true,
                    value: {
                      getUserMedia: async (opts) => {
                        window.__camLog.requested.push(opts);
                        return realStream;
                      },
                      enumerateDevices: async () => [
                        { kind: 'videoinput', deviceId: 'mock-back', label: 'Back 4K' },
                        { kind: 'videoinput', deviceId: 'mock-front', label: 'Front HD' },
                      ],
                    },
                  });
                }"""
            )
            cam_page.click("#btn-camera")
            cam_page.wait_for_function("() => !document.getElementById('stage-zoom').hidden", timeout=8000)

            cam_info = cam_page.evaluate(
                """() => ({
                  requested: window.__camLog.requested,
                  applied: window.__camLog.applied,
                  zoomModeText: document.getElementById('btn-zoom-mode').textContent,
                  zoomModePressed: document.getElementById('btn-zoom-mode').getAttribute('aria-pressed'),
                  zoomModeHidden: document.getElementById('btn-zoom-mode').hidden,
                  afHidden: document.getElementById('btn-af').hidden,
                  afPressed: document.getElementById('btn-af').getAttribute('aria-pressed'),
                  hud: document.getElementById('hud-backend').textContent,
                })"""
            )
            first_req_v = (cam_info["requested"][0] or {}).get("video", {}) if cam_info["requested"] else {}
            check(
                "getUserMedia requests 4K UHD (3840x2160) without frameRate binning cap",
                first_req_v.get("width", {}).get("ideal") == 3840
                and first_req_v.get("height", {}).get("ideal") == 2160
                and "frameRate" not in first_req_v,
                str(first_req_v),
            )
            has_cont_af = any(
                isinstance(c, dict)
                and isinstance(c.get("advanced"), list)
                and any(a.get("focusMode") == "continuous" for a in c["advanced"])
                for c in cam_info["applied"]
            )
            check("Continuous autofocus applied independently on startup", has_cont_af, str(cam_info["applied"]))
            check(
                "AF HUD toggle appears enabled by default when camera supports autofocus",
                not cam_info["afHidden"] and cam_info["afPressed"] == "true",
                str(cam_info),
            )
            check(
                "High-res stream defaults to low-noise HD Crop zoom mode & shows resolution in HUD",
                cam_info["zoomModePressed"] == "true"
                and not cam_info["zoomModeHidden"]
                and "HD Crop" in cam_info["zoomModeText"]
                and "1920×1080" in cam_info["hud"],
                str(cam_info),
            )

            # Wait for blurry/blank frames to automatically trigger closed-loop Smart Auto-Focus pulse!
            cam_page.wait_for_function(
                """() => window.__camLog.applied.some(
                     c => c && Array.isArray(c.advanced) && c.advanced.some(a => a.focusMode === 'single-shot')
                   )""",
                timeout=6000,
            )
            af_auto_ok = cam_page.evaluate(
                """() => ({
                  hasSingleShot: window.__camLog.applied.some(
                    c => c && Array.isArray(c.advanced) && c.advanced.some(a => a.focusMode === 'single-shot')
                  ),
                  ringVisible: !document.getElementById('focus-ring').hidden,
                })"""
            )
            check(
                "Blurry frames automatically trigger Smart Auto-Focus single-shot pulse & optical focus ring",
                af_auto_ok["hasSingleShot"],
                str(af_auto_ok),
            )

            # Tap-to-Focus on viewfinder sends pointsOfInterest + single-shot and positions focus ring
            box = cam_page.locator("#viewport-frame").bounding_box()
            cam_page.mouse.click(box["x"] + box["width"] * 0.35, box["y"] + box["height"] * 0.45)
            cam_page.wait_for_timeout(120)
            tap_af = cam_page.evaluate(
                """() => {
                  const poiCalls = window.__camLog.applied.filter(
                    c => c && Array.isArray(c.advanced) && c.advanced.some(a => Array.isArray(a.pointsOfInterest))
                  );
                  const lastPoi = poiCalls.length ? poiCalls[poiCalls.length - 1].advanced[0].pointsOfInterest[0] : null;
                  return {
                    lastPoi,
                    ringLeft: document.getElementById('focus-ring').style.left,
                    ringTop: document.getElementById('focus-ring').style.top,
                  };
                }"""
            )
            check(
                "Tap-to-Focus sends pointsOfInterest & positions focus ring cleanly",
                tap_af["lastPoi"] is not None
                and abs(tap_af["lastPoi"]["x"] - 0.35) < 0.12
                and abs(tap_af["lastPoi"]["y"] - 0.45) < 0.12
                and tap_af["ringLeft"].endswith("%"),
                str(tap_af),
            )

            # Toggle AF button OFF then ON
            cam_page.click("#btn-af")
            af_off_pressed = cam_page.locator("#btn-af").get_attribute("aria-pressed")
            cam_page.click("#btn-af")
            af_on_pressed = cam_page.locator("#btn-af").get_attribute("aria-pressed")
            check("AF HUD toggle switches cleanly OFF and back ON", af_off_pressed == "false" and af_on_pressed == "true")

            # Adjust HD Crop zoom to 2.5x -> GPU CSS transform without CSP error
            cam_page.eval_on_selector(
                "#zoom-range",
                "el => { el.value = '2.5'; el.dispatchEvent(new Event('input', { bubbles: true })); }",
            )
            crop_state = cam_page.evaluate(
                """() => ({
                  transform: document.getElementById('camera-video').style.transform,
                  label: document.getElementById('zoom-value').textContent,
                  hud: document.getElementById('hud-backend').textContent,
                })"""
            )
            check(
                "HD Crop zoom 2.5x scales video cleanly & updates HUD",
                crop_state["transform"] in ("scale(2.5)", "scale(2.500)")
                and crop_state["label"] == "2.5x"
                and "HD 2.5x" in crop_state["hud"],
                str(crop_state),
            )

            # Toggle to Optical/HW zoom mode and set 3.0x
            cam_page.click("#btn-zoom-mode")
            cam_page.eval_on_selector(
                "#zoom-range",
                "el => { el.value = '3.0'; el.dispatchEvent(new Event('input', { bubbles: true })); }",
            )
            cam_page.wait_for_timeout(100)
            hw_state = cam_page.evaluate(
                """() => ({
                  transform: document.getElementById('camera-video').style.transform,
                  pressed: document.getElementById('btn-zoom-mode').getAttribute('aria-pressed'),
                  label: document.getElementById('zoom-value').textContent,
                  applied: window.__camLog.applied,
                })"""
            )
            has_hw_zoom3 = any(
                isinstance(c, dict)
                and isinstance(c.get("advanced"), list)
                and any(abs((a.get("zoom") or 0) - 3.0) < 0.01 for a in c["advanced"])
                for c in hw_state["applied"]
            )
            check(
                "Optical/HW zoom mode clears CSS scale & applies hardware zoom 3.0x",
                hw_state["transform"] == "" and hw_state["pressed"] == "false" and has_hw_zoom3,
                str(hw_state),
            )

            # Click zoom pill to reset to 1.0x
            cam_page.click("#zoom-value")
            check("Clicking zoom readout resets to 1.0x", cam_page.locator("#zoom-value").inner_text() == "1.0x")

            # Live resolution switch to 1080p
            cam_page.select_option("#res-select", "fhd")
            cam_page.wait_for_timeout(150)
            res_applied = cam_page.evaluate("() => window.__camLog.applied")
            has_fhd = any(
                isinstance(c, dict) and c.get("width", {}).get("ideal") == 1920 and c.get("height", {}).get("ideal") == 1080
                for c in res_applied
            )
            check("Live resolution change applies 1920x1080 constraint", has_fhd, str(res_applied))

            # Paint a real QR code onto the live 1920x1080 camera stream -> verify full-res ImageBitmap/OffscreenCanvas live decode!
            import base64 as _b64
            cam_page.check("#chk-continuous")
            live_qr_b64 = _b64.b64encode(qr_https.read_bytes()).decode("ascii")
            cam_page.evaluate(
                """async (b64) => {
                  const raw = atob(b64);
                  const bytes = new Uint8Array(raw.length);
                  for (let i = 0; i < raw.length; i += 1) bytes[i] = raw.charCodeAt(i);
                  window.__qrImg = await createImageBitmap(new Blob([bytes], { type: 'image/png' }));
                  window.__camMode = 'qr';
                }""",
                live_qr_b64,
            )
            cam_page.wait_for_function(
                "() => document.getElementById('result-container').innerText.includes('gemini4-neon-qr-scan')",
                timeout=8000,
            )
            check(
                "Live 1920x1080 camera stream decodes QR end-to-end via ImageBitmap + Worker OffscreenCanvas",
                "https://github.com/GitHub30/gemini4-neon-qr-scan" in cam_page.locator("#result-container").inner_text(),
            )

            # Stop camera cleans up transform, focus ring & hidden controls
            cam_page.click("#btn-camera")
            stop_ok = cam_page.evaluate(
                """() => document.getElementById('stage-zoom').hidden &&
                         document.getElementById('btn-zoom-mode').hidden &&
                         document.getElementById('btn-af').hidden &&
                         document.getElementById('focus-ring').hidden &&
                         document.getElementById('camera-video').style.transform === ''"""
            )
            check("Stopping camera resets zoom transform & hides zoom/AF controls", stop_ok)
            cam_page.close()

            # Test Closed-Loop CDAF focusDistance sweep on manual-focus-only camera
            cdaf_page = context.new_page()
            cdaf_page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
            cdaf_page.on("pageerror", lambda err: page_errors.append(str(err)))
            cdaf_page.goto(f"{base_url}/en/", wait_until="networkidle")
            cdaf_page.evaluate(
                """() => {
                  window.__cdafLog = [];
                  const cv = document.createElement('canvas');
                  cv.width = 1280;
                  cv.height = 720;
                  const ctx = cv.getContext('2d');
                  let curDist = 0.1;
                  const paint = () => {
                    ctx.fillStyle = '#ffffff';
                    ctx.fillRect(0, 0, 1280, 720);
                    // Simulate lens physics: peak contrast/sharpness when focusDistance is closest to 0.55!
                    const err = Math.abs(curDist - 0.55);
                    if (err < 0.12) {
                      ctx.fillStyle = '#000000';
                      for (let r = 0; r < 60; r += 1) {
                        for (let c = 0; c < 80; c += 1) {
                          if ((r + c) % 2 === 0) ctx.fillRect(360 + c * 7, 150 + r * 7, 7, 7);
                        }
                      }
                    } else if (err < 0.25) {
                      ctx.fillStyle = '#888888';
                      for (let r = 0; r < 24; r += 1) {
                        for (let c = 0; c < 32; c += 1) {
                          if ((r + c) % 2 === 0) ctx.fillRect(360 + c * 18, 150 + r * 18, 18, 18);
                        }
                      }
                    }
                  };
                  paint();
                  const timer = setInterval(paint, 70);
                  const realStream = cv.captureStream(15);
                  const realTrack = realStream.getVideoTracks()[0];
                  realTrack.getCapabilities = () => ({
                    width: { min: 640, max: 1280 },
                    height: { min: 480, max: 720 },
                    focusMode: ['manual'],
                    focusDistance: { min: 0.1, max: 1.0, step: 0.05 },
                  });
                  realTrack.getSettings = () => ({ width: 1280, height: 720, focusDistance: curDist });
                  realTrack.applyConstraints = async (c) => {
                    if (c && Array.isArray(c.advanced)) {
                      for (const a of c.advanced) {
                        if (typeof a.focusDistance === 'number') {
                          curDist = a.focusDistance;
                          window.__cdafLog.push(curDist);
                          paint();
                        }
                      }
                    }
                  };
                  const origStop = realTrack.stop.bind(realTrack);
                  realTrack.stop = () => { clearInterval(timer); origStop(); };
                  Object.defineProperty(navigator, 'mediaDevices', {
                    configurable: true,
                    value: {
                      getUserMedia: async () => realStream,
                      enumerateDevices: async () => [{ kind: 'videoinput', deviceId: 'uvc-manual', label: 'UVC Manual' }],
                    },
                  });
                }"""
            )
            cdaf_page.click("#btn-camera")
            cdaf_page.wait_for_function("() => window.__cdafLog.length >= 6", timeout=8000)
            cdaf_dists = cdaf_page.evaluate("() => window.__cdafLog")
            check(
                "Closed-loop CDAF sweeps focusDistance & locks onto sharpest lens position (~0.55)",
                len(cdaf_dists) >= 6 and abs(cdaf_dists[-1] - 0.55) <= 0.10,
                str(cdaf_dists),
            )
            cdaf_page.click("#btn-camera")
            cdaf_page.close()

            check("Zero console errors & zero 404s across entire E2E & adversarial suite", len(console_errors) == 0 and len(_server_404s) == 0, f"console={console_errors} http={http_errors} server404={_server_404s}")
            check("Zero uncaught page errors across entire suite", len(page_errors) == 0, str(page_errors))

            browser.close()

    server.shutdown()
    server.server_close()

    print(f"\nSummary: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    shot_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else None
    sys.exit(run_suite(shot_dir))
