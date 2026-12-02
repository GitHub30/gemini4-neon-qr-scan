#!/usr/bin/env python3
"""Static site generator for NeonQR PWA (5 languages: ja, en, zh, ko, vi) + SEO/OGP/AIO/AEO/GEO/LLMO files."""

from __future__ import annotations

import base64
import hashlib
import html
import json
import re
from pathlib import Path

BASE_URL = "https://github30.github.io/gemini4-neon-qr-scan"
REPO_URL = "https://github.com/GitHub30/gemini4-neon-qr-scan"
WEB_DIR = Path(__file__).resolve().parent.parent

LANG_META = [
    ("ja", "ja", "ja_JP", "日本語", ""),
    ("en", "en", "en_US", "English", "en/"),
    ("zh", "zh-Hans", "zh_CN", "中文", "zh/"),
    ("ko", "ko", "ko_KR", "한국어", "ko/"),
    ("vi", "vi", "vi_VN", "Tiếng Việt", "vi/"),
]

LOCALES = {
    "ja": {
        "title": "NeonQR — 超高速・極小/ボケ耐性 WebAssembly QRコードスキャナー",
        "description": "WebAssembly SIMD128と複数フレーム超解像で、極小(1.0px)・ピントボケ・手ブレ・強ノイズのQRコードをブラウザ内カメラで瞬時に読み取る完全オフラインPWAアプリ。",
        "og_alt": "NeonQR — WebAssembly SIMD128 搭載の高速カメラQRコードスキャナー",
        "skip": "メインコンテンツへ移動",
        "nav_label": "主要コントロール",
        "lang_label": "表示言語を選択",
        "theme_light": "ライト",
        "theme_dark": "ダーク",
        "theme_to_dark": "ダークモードに切り替え",
        "theme_to_light": "ライトモードに切り替え",
        "install": "インストール",
        "h1": "カメラ QR コードスキャナー",
        "hero_sub": "WebAssembly SIMD128 と複数フレーム時空間融合により、極小・ピントボケ・手ブレ・強ノイズの QR コードを端末内完結（画像送信なし・オフライン対応）で高速読み取り。",
        "idle_hint": "「カメラを開始」を押すか、QR コード画像をここへドロップ・貼り付け (Ctrl+V) してください。",
        "btn_start": "カメラを開始",
        "btn_stop": "カメラを停止",
        "btn_upload": "画像を選択",
        "btn_flip": "カメラ切替",
        "btn_af": "スマート自動フォーカス（ボケ検知で自動ピント合わせ）",
        "btn_torch": "ライト",
        "btn_fullscreen": "フルスクリーン切替",
        "zoom_label": "ズーム倍率",
        "zoom_reset_label": "ズームを 1.0x にリセット",
        "zoom_mode_label": "ズーム方式を切り替え（低ノイズ HDクロップ / カメラ光学・HWズーム）",
        "zoom_mode_crop": "HDクロップ",
        "mode_label": "解析モード",
        "mode_fast": "高速 (Fast)",
        "mode_balanced": "標準 (Balanced)",
        "mode_multiframe": "複数フレーム融合",
        "opt_continuous": "連続スキャン",
        "opt_multi_qr": "複数QR同時",
        "opt_sound": "読み取り音",
        "opt_webgpu": "WebGPU 前処理",
        "res_label": "解像度",
        "res_uhd": "4K UHD (最高)",
        "res_fhd": "Full HD (1080p)",
        "res_hd": "HD (720p)",
        "result_heading": "スキャン結果",
        "status_idle": "待機中 — カメラまたは画像からスキャンを開始できます（画像は外部送信されません）。",
        "result_placeholder": "QR コードを読み取ると、安全なリンク・Wi-Fi 情報・テキスト・解析メトリクスがここに表示されます。",
        "history_heading": "このセッションの履歴",
        "history_empty": "履歴はまだありません（Wi-Fi パスワードや 2FA 秘密鍵はストレージに保存されません）。",
        "btn_clear": "クリア",
        "modal_title": "スキャン結果の詳細",
        "btn_close": "閉じる",
        "spec_heading": "技術仕様と検証済みパフォーマンス",
        "spec_intro": "NeonQR は C++20 でゼロから開発された libneonqr v2 を WebAssembly SIMD128（332 KB）にコンパイルし、専用 Web Worker 上で実行します。すべての画像処理はブラウザ内で完結します。",
        "spec_th_item": "項目",
        "spec_th_value": "NeonQR (libneonqr v2)",
        "spec_th_note": "詳細・技術的根拠",
        "spec_rows": [
            ("標準 VGA 読取速度", "0.32–0.34 ms (2,976–3,096 FPS)", "C++20 AVX2/NEON 実測。14カテゴリ総合 97.4% / 1.66 ms（誤読 0 件）。ブラウザは WASM SIMD128 + Web Worker。"),
            ("極小 QR 分解能", "1.00 px 93.3% / 1.25 px 100%", "4階層サブピクセル検出 + ROI 2×/3× 超解像 + 複数フレーム Drizzle（1.05 px 100%）。"),
            ("光学ボケ・手ブレ耐性", "ガウス σ≤1.05m (80%) / 手ブレ 2.7m (80%)", "2D Ridge-MMSE 逆畳み込み + 分離型 2倍オーバーサンプル Binary MAP (FISTA+ICM)。"),
            ("強ノイズ・低コントラスト", "AWGN σ=65 (0.57 ms)・ごま塩 16% 100%", "19命令ソーティングネットワーク 3×3 メディアン + Forney GMD/Chase-II 軟判定 RS。"),
            ("セキュリティ・プライバシー", "100% 端末内処理・厳格 CSP", "画像送信ゼロ。javascript:/USSD/Bidi 制御文字偽装を遮断、秘密情報はメモリ限定。"),
        ],
        "howto_heading": "使い方（3 ステップ）",
        "howto_steps": [
            ("1. カメラを開始または画像をドロップ", "「カメラを開始」ボタンを押してカメラアクセスを許可するか、スクリーンショットや写真ファイルを枠内にドロップ・貼り付けします。"),
            ("2. 極小・ボケ環境では「複数フレーム融合」を選択", "遠くの極小コードや暗所ノイズが強い場合は、解析モードを「複数フレーム融合」に切り替えると複数フレームの軟判定情報を合成して復元します。"),
            ("3. 安全に検証された結果を開く・コピー", "URL は https/http のみ許可し接続先オリジンを明示します。Wi-Fi 接続情報はパスワードをマスク表示したままコピーできます。"),
        ],
        "faq_heading": "よくある質問 (FAQ)",
        "faqs": [
            ("スキャンしたカメラ映像や画像はサーバーに送信されますか？", "いいえ、一切送信されません。すべてのデコード処理はお使いの端末内の WebAssembly（Web Worker）で完結し、PWA としてオフラインでも動作します。"),
            ("通常の QR リーダーで読めない極小コードやピントボケが読める理由は？", "白黒を単純に二値化せず、サブピクセル座標の精密ホモグラフィ補正、2D 物理光学逆畳み込み（Ridge-MMSE / Binary MAP）、軟判定 Reed-Solomon 消失訂正、さらに複数フレームの時空間融合を組み合わせているためです。"),
            ("悪意のある QR コード（XSS・フィッシング・USSD 発信など）への対策は？", "出力はすべて textContent で描画し、リンク化は http/https のみに限定しています。javascript:・data:・USSD 発信コード（*や#を含む tel:）・Unicode 方向制御文字（U+202E 等）によるファイル名偽装を検出・無害化します。"),
            ("ホーム画面に追加してフルスクリーンアプリとして使えますか？", "はい。フルスクリーン PWA（Progressive Web App）に対応しており、iOS・Android・PC のブラウザからインストールしてネイティブアプリのように全画面・オフラインで利用できます。"),
        ],
        "footer_privacy": "100% ブラウザ内処理・トラッキングなし",
        "footer_source": "GitHub リポジトリ",
        "footer_llms": "AI 向け仕様 (llms.txt)",
        "frame_blocked_title": "埋め込み表示はセキュリティ保護のため無効です",
        "frame_blocked_msg": "カメラ権限の悪用とクリックジャッキングを防ぐため、NeonQR は単独のタブまたはウィンドウで直接開いてご利用ください。",
        "btn_open_top": "NeonQR を直接開く",
        "js": {
            "theme_light": "ライト",
            "theme_dark": "ダーク",
            "theme_to_dark": "ダークモードに切り替え",
            "theme_to_light": "ライトモードに切り替え",
            "btn_start": "カメラを開始",
            "btn_stop": "カメラを停止",
            "zoom_mode_crop": "HDクロップ",
            "zoom_mode_hw": "光学/HW",
            "af_on": "自動フォーカス ON：ボケを検知すると自動でピントを合わせ直します。",
            "af_off": "自動フォーカス OFF（タップでピント合わせは引き続き使えます）。",
            "status_starting": "カメラを起動し WebAssembly エンジンを読み込んでいます…",
            "status_switching_res": "カメラ解像度を切り替えています…",
            "status_scanning": "ライブカメラをスキャン中（100% 端末内処理）…",
            "status_stopped": "カメラを停止しました。",
            "status_interrupted": "カメラの接続が中断されました。再度開始してください。",
            "status_paused_hidden": "タブが非表示になったためカメラを一時停止しました。",
            "status_decoding_image": "WebAssembly で画像をローカル解析中…",
            "status_decoded": "読み取り完了",
            "status_not_found": "この画像から QR コードを検出できませんでした。",
            "err_no_camera_api": "カメラ API を利用できません。HTTPS でアクセスするか画像をアップロードしてください。",
            "err_framed": "セキュリティ保護のため、iframe 内からのカメラ起動は無効化されています。",
            "err_permission": "カメラのアクセス権限が拒否されました。画像のドロップやアップロードでも読み取れます。",
            "err_camera_open": "カメラを起動できませんでした。他のアプリが使用中でないか確認してください。",
            "err_torch": "この端末ではライト制御に対応していません。",
            "err_not_image": "画像ファイルを選択してください。",
            "err_file_too_large": "画像サイズが大きすぎます（上限 25 MB / 5,000 万画素）。",
            "err_image_load": "画像の読み込みに失敗しました。",
            "err_wasm": "WebAssembly デコーダの読み込みに失敗しました。",
            "err_decode": "解析エラー: ",
            "err_copy": "クリップボードへのコピーに失敗しました。",
            "kind_url": "URL",
            "kind_wifi": "Wi-Fi",
            "kind_tel": "電話番号",
            "kind_email": "メール",
            "kind_otp": "2FA / OTP",
            "kind_text": "テキスト",
            "kind_danger": "危険なスキーム検出",
            "badge_session_only": "メモリ限定（保存しない）",
            "warn_bidi": "警告: Unicode 制御文字を除去",
            "warn_dangerous_scheme": "警告: 実行可能スキームをブロック",
            "warn_ussd": "警告: USSD/特殊発信コードをブロック",
            "warn_userinfo_url": "警告: URL 内に認証情報(@)あり（リンク無効）",
            "warn_http_insecure": "注意: 暗号化なし (HTTP)",
            "warn_local_network": "注意: ローカル/社内ネットワーク宛先",
            "warn_punycode": "注意: Punycode 国際化ドメイン",
            "wifi_enc": "暗号方式",
            "wifi_pass": "パスワード",
            "otp_issuer": "発行元",
            "otp_account": "アカウント",
            "otp_secret": "シークレット",
            "btn_reveal": "パスワードを表示",
            "btn_hide": "パスワードを隠す",
            "btn_copy_pass": "パスワードをコピー",
            "btn_copy_ssid": "SSID をコピー",
            "btn_reveal_secret": "シークレットを表示",
            "btn_hide_secret": "シークレットを隠す",
            "btn_copy_secret": "シークレットをコピー",
            "btn_open_link": "リンクを開く",
            "btn_call": "電話をかける",
            "btn_email": "メールを作成",
            "btn_copy": "コピー",
            "btn_details": "詳細",
            "copied": "コピーしました",
        },
    },
    "en": {
        "title": "NeonQR — Ultra-Fast Microscopic & Blur-Robust WebAssembly QR Scanner",
        "description": "Free offline fullscreen PWA QR code camera scanner powered by WebAssembly SIMD128 and Multi-Frame Super-Resolution. Decodes microscopic (1.0px), blurred, and noisy QR codes 100% locally.",
        "og_alt": "NeonQR — Ultra-Fast WebAssembly SIMD128 In-Browser Camera QR Code Scanner",
        "skip": "Skip to main content",
        "nav_label": "Primary controls",
        "lang_label": "Select language",
        "theme_light": "Light",
        "theme_dark": "Dark",
        "theme_to_dark": "Switch to dark mode",
        "theme_to_light": "Switch to light mode",
        "install": "Install App",
        "h1": "Camera QR Code Scanner",
        "hero_sub": "Powered by WebAssembly SIMD128 and Multi-Frame Temporal Fusion to decode microscopic, defocused, motion-blurred, and noisy QR codes 100% on-device with zero uploads.",
        "idle_hint": "Press “Start Camera”, or drag & drop / paste (Ctrl+V) a QR code image here.",
        "btn_start": "Start Camera",
        "btn_stop": "Stop Camera",
        "btn_upload": "Upload Image",
        "btn_flip": "Switch Camera",
        "btn_af": "Smart auto-focus (refocuses automatically when blurry)",
        "btn_torch": "Torch",
        "btn_fullscreen": "Toggle Fullscreen",
        "zoom_label": "Camera zoom",
        "zoom_reset_label": "Reset zoom to 1.0x",
        "zoom_mode_label": "Switch zoom mode (low-noise HD Crop / camera optical-HW zoom)",
        "zoom_mode_crop": "HD Crop",
        "mode_label": "Decoder mode",
        "mode_fast": "Fast",
        "mode_balanced": "Balanced",
        "mode_multiframe": "Multi-Frame",
        "opt_continuous": "Continuous",
        "opt_multi_qr": "Multi-QR",
        "opt_sound": "Beep",
        "opt_webgpu": "WebGPU Preproc",
        "res_label": "Resolution",
        "res_uhd": "4K UHD (Max)",
        "res_fhd": "Full HD (1080p)",
        "res_hd": "HD (720p)",
        "result_heading": "Scan Result",
        "status_idle": "Ready — start your camera or drop an image (all decoding runs locally on-device).",
        "result_placeholder": "Decoded links, Wi-Fi credentials, text, and optical telemetry appear here safely.",
        "history_heading": "Session History",
        "history_empty": "No scans yet. Sensitive payloads (Wi-Fi passwords, 2FA secrets) are kept in RAM only.",
        "btn_clear": "Clear",
        "modal_title": "Scan Result Details",
        "btn_close": "Close",
        "spec_heading": "Technical Specifications & Verified Performance",
        "spec_intro": "NeonQR compiles the zero-dependency C++20 libneonqr v2 engine into a 332 KB WebAssembly SIMD128 module running in a dedicated Web Worker with optional WebGPU preprocessing.",
        "spec_th_item": "Capability",
        "spec_th_value": "NeonQR (libneonqr v2)",
        "spec_th_note": "Engineering Details",
        "spec_rows": [
            ("Clean VGA Throughput", "0.32–0.34 ms (2,976–3,096 FPS)", "Measured on C++20 AVX2/NEON; 97.4% @ 1.66 ms across 14 QR categories (0 FP); browser uses WASM SIMD128 + Web Worker."),
            ("Microscopic Resolution", "1.00 px 93.3% / 1.25 px 100%", "4-tier subpixel finder + ROI 2x/3x upsampling + Multi-Frame Drizzle (1.05 px 100%)."),
            ("Optical & Motion Blur", "Gaussian σ≤1.05m (80%) / Motion 2.7m (80%)", "2D Ridge-MMSE equalizer + separable 2x-oversampled Binary MAP (FISTA + 2-bit swap ICM)."),
            ("Extreme Noise & Low Contrast", "AWGN σ=65 (0.57 ms) & 16% Salt-Pepper 100%", "19-op SIMD sorting-network 3x3 median + Forney GMD & Chase-II soft Reed-Solomon."),
            ("Security & Privacy", "100% On-Device · Strict CSP", "Zero network uploads; blocks javascript:/data:/USSD/Bidi spoofing; RAM-only secrets."),
        ],
        "howto_heading": "How to Scan a QR Code",
        "howto_steps": [
            ("1. Start Camera or Drop an Image", "Tap “Start Camera” to scan live video, or upload, drag-and-drop, or paste (Ctrl+V) a screenshot or photo."),
            ("2. Enable Multi-Frame Fusion for Extreme Conditions", "For distant microscopic codes or heavy low-light noise, switch to “Multi-Frame” mode to fuse soft log-likelihoods across frames."),
            ("3. Inspect, Copy, or Open Safely", "Only verified http/https URLs become clickable with explicit destination origin preview; Wi-Fi passwords stay masked until revealed."),
        ],
        "faq_heading": "Frequently Asked Questions",
        "faqs": [
            ("Are my camera frames or images ever uploaded to a server?", "No. NeonQR runs 100% locally inside your browser using WebAssembly in a Web Worker and works completely offline once installed as a PWA."),
            ("Why can NeonQR read tiny and heavily blurred QR codes that other scanners miss?", "Instead of naive black-and-white thresholding, libneonqr combines photometric 8-DOF homography refinement, 2D physical optical deconvolution (Ridge-MMSE and Binary MAP), soft-decision Reed-Solomon erasure decoding, and Multi-Frame Temporal Fusion."),
            ("How does NeonQR protect against malicious QR codes?", "All decoded text is rendered strictly via textContent (immune to XSS). Only http/https links are clickable; javascript:, data:, USSD dialer codes (* and # in tel:), and Unicode Bidi spoofing characters (such as U+202E) are blocked and flagged."),
            ("Can I install NeonQR as a fullscreen offline app?", "Yes. NeonQR is a Fullscreen Progressive Web App (PWA) with offline Service Worker caching for iOS, Android, and desktop browsers."),
        ],
        "footer_privacy": "100% On-Device · Zero Tracking",
        "footer_source": "GitHub Repository",
        "footer_llms": "AI Docs (llms.txt)",
        "frame_blocked_title": "Embedded View Disabled for Security",
        "frame_blocked_msg": "To prevent clickjacking and unauthorized camera access, open NeonQR directly in its own browser tab or window.",
        "btn_open_top": "Open NeonQR Directly",
        "js": {
            "theme_light": "Light",
            "theme_dark": "Dark",
            "theme_to_dark": "Switch to dark mode",
            "theme_to_light": "Switch to light mode",
            "btn_start": "Start Camera",
            "btn_stop": "Stop Camera",
            "zoom_mode_crop": "HD Crop",
            "zoom_mode_hw": "Optical/HW",
            "af_on": "Auto-focus ON: refocuses automatically when the image gets blurry.",
            "af_off": "Auto-focus OFF (tap the preview to focus manually).",
            "status_starting": "Starting camera and loading WebAssembly engine…",
            "status_switching_res": "Switching camera resolution…",
            "status_scanning": "Scanning live camera feed (100% on-device)…",
            "status_stopped": "Camera stopped.",
            "status_interrupted": "Camera stream disconnected. Please start again.",
            "status_paused_hidden": "Camera paused while tab was in background.",
            "status_decoding_image": "Decoding image locally with WebAssembly…",
            "status_decoded": "Decoded",
            "status_not_found": "No QR code detected in this image.",
            "err_no_camera_api": "Camera API unavailable. Access via HTTPS or upload an image.",
            "err_framed": "Camera access is disabled when embedded inside an iframe.",
            "err_permission": "Camera permission denied. You can also drop or upload an image.",
            "err_camera_open": "Could not open camera. Make sure no other app is locking it.",
            "err_torch": "Torch control is unavailable on this device.",
            "err_not_image": "Please select a valid image file.",
            "err_file_too_large": "Image is too large (limit: 25 MB / 50 MP).",
            "err_image_load": "Failed to read image file.",
            "err_wasm": "Failed to load WebAssembly decoder.",
            "err_decode": "Decode error: ",
            "err_copy": "Clipboard copy failed.",
            "kind_url": "URL",
            "kind_wifi": "Wi-Fi",
            "kind_tel": "Phone",
            "kind_email": "Email",
            "kind_otp": "2FA / OTP",
            "kind_text": "Text",
            "kind_danger": "Blocked Scheme",
            "badge_session_only": "RAM-only (not stored)",
            "warn_bidi": "Warning: Hidden Unicode control chars stripped",
            "warn_dangerous_scheme": "Warning: Executable URI scheme blocked",
            "warn_ussd": "Warning: USSD/MMI dialer code blocked",
            "warn_userinfo_url": "Warning: URL contains embedded credentials (@) — link disabled",
            "warn_http_insecure": "Notice: Unencrypted HTTP link",
            "warn_local_network": "Notice: Local / private network destination",
            "warn_punycode": "Notice: Punycode internationalized domain",
            "wifi_enc": "Security",
            "wifi_pass": "Password",
            "otp_issuer": "Issuer",
            "otp_account": "Account",
            "otp_secret": "Secret",
            "btn_reveal": "Show Password",
            "btn_hide": "Hide Password",
            "btn_copy_pass": "Copy Password",
            "btn_copy_ssid": "Copy SSID",
            "btn_reveal_secret": "Show Secret",
            "btn_hide_secret": "Hide Secret",
            "btn_copy_secret": "Copy Secret",
            "btn_open_link": "Open Link",
            "btn_call": "Call",
            "btn_email": "Send Email",
            "btn_copy": "Copy",
            "btn_details": "Details",
            "copied": "Copied!",
        },
    },
    "zh": {
        "title": "NeonQR — 超高速・微距/抗模糊 WebAssembly 二维码扫描器",
        "description": "基于 WebAssembly SIMD128 与多帧超分辨率融合的离线全屏 PWA 浏览器二维码扫描器，可在本地高速识别极小(1.0px)、失焦模糊与强噪点二维码。",
        "og_alt": "NeonQR — 基于 WebAssembly SIMD128 的浏览器高速二维码扫描器",
        "skip": "跳转到主要内容",
        "nav_label": "主要控制栏",
        "lang_label": "选择语言",
        "theme_light": "浅色",
        "theme_dark": "深色",
        "theme_to_dark": "切换至深色模式",
        "theme_to_light": "切换至浅色模式",
        "install": "安装应用",
        "h1": "相机二维码扫描器",
        "hero_sub": "采用 WebAssembly SIMD128 与多帧时空融合技术，100% 本地离线快速解码极小、失焦、拖影与强噪点二维码，绝不上传图像。",
        "idle_hint": "点击“启动相机”，或将二维码图片拖放 / 粘贴 (Ctrl+V) 到此处。",
        "btn_start": "启动相机",
        "btn_stop": "停止相机",
        "btn_upload": "选择图片",
        "btn_flip": "切换摄像头",
        "btn_af": "智能自动对焦（检测到模糊时自动重新对焦）",
        "btn_torch": "闪光灯",
        "btn_fullscreen": "切换全屏",
        "zoom_label": "缩放倍率",
        "zoom_reset_label": "将缩放重置为 1.0x",
        "zoom_mode_label": "切换缩放方式（低噪点高清裁剪 / 相机光学硬件缩放）",
        "zoom_mode_crop": "高清裁剪",
        "mode_label": "解码模式",
        "mode_fast": "极速",
        "mode_balanced": "均衡",
        "mode_multiframe": "多帧融合",
        "opt_continuous": "连续扫描",
        "opt_multi_qr": "多码同扫",
        "opt_sound": "提示音",
        "opt_webgpu": "WebGPU 预处理",
        "res_label": "分辨率",
        "res_uhd": "4K 超清 (最高)",
        "res_fhd": "Full HD (1080p)",
        "res_hd": "HD (720p)",
        "result_heading": "扫描结果",
        "status_idle": "就绪 — 可启动相机或上传图片（所有计算均在本地完成）。",
        "result_placeholder": "解码后的安全链接、Wi-Fi 配置、纯文本及光学解码指标将显示于此。",
        "history_heading": "本次会话记录",
        "history_empty": "暂无记录（Wi-Fi 密码与 2FA 密钥仅保存在内存中，不会写入本地存储）。",
        "btn_clear": "清空",
        "modal_title": "扫描结果详情",
        "btn_close": "关闭",
        "spec_heading": "技术规格与实测性能",
        "spec_intro": "NeonQR 将零外部依赖的 C++20 引擎 libneonqr v2 编译为 332 KB WebAssembly SIMD128 模块，在独立 Web Worker 中离线运行。",
        "spec_th_item": "性能指标",
        "spec_th_value": "NeonQR (libneonqr v2)",
        "spec_th_note": "核心技术说明",
        "spec_rows": [
            ("标准 VGA 解码速度", "0.32–0.34 ms (2,976–3,096 FPS)", "C++20 AVX2/NEON 实测；14 类测试集综合 97.4% / 1.66 ms（零误读）；浏览器端使用 WASM SIMD128 + Web Worker。"),
            ("极小二维码分辨率", "1.00 px 93.3% / 1.25 px 100%", "4层亚像素定位 + ROI 2×/3× 超分 + 多帧 Drizzle（1.05 px 100%）。"),
            ("失焦与运动模糊", "高斯 σ≤1.05m (80%) / 拖影 2.7m (80%)", "2D Ridge-MMSE 均衡 + 可分离 2倍过采样 Binary MAP (FISTA+ICM) 反卷积。"),
            ("强噪点与低对比度", "AWGN σ=65 (0.57 ms) 与 16% 椒盐 100%", "19指令 SIMD 排序网络 3×3 中值滤波 + Forney GMD/Chase-II 软判决 RS。"),
            ("安全与隐私保护", "100% 本地运行 · 严格 CSP", "零网络上传；拦截 javascript:/USSD/Bidi 双向控制字符欺骗。"),
        ],
        "howto_heading": "使用步骤",
        "howto_steps": [
            ("1. 启动相机或拖入图片", "点击“启动相机”实时扫描，或上传、拖放、粘贴 (Ctrl+V) 包含二维码的图片。"),
            ("2. 极小或强模糊时开启“多帧融合”", "在远距离微距或弱光高噪场景下切换至“多帧融合”，跨帧累积软判决信息进行超分恢复。"),
            ("3. 安全查看、复制或打开链接", "仅白名单放行 http/https 链接并显示目标域名；Wi-Fi 密码默认隐藏显示。"),
        ],
        "faq_heading": "常见问题 (FAQ)",
        "faqs": [
            ("相机画面或图片会上传到服务器吗？", "不会。所有图像处理与二维码解码均在您设备的浏览器 WebAssembly 中本地执行，安装 PWA 后完全支持断网使用。"),
            ("为什么 NeonQR 能识别其他扫码器读不出的极小或模糊二维码？", "它摒弃了传统硬二值化，结合光度法 8 自由度单应性精修、2D 物理反卷积、软判决 Reed-Solomon 纠删解码以及多帧时空融合算法。"),
            ("如何防范恶意二维码攻击？", "所有内容严格以纯文本渲染，禁止 XSS；拦截 javascript:、data:、含 * 或 # 的 USSD 拨号代码以及 U+202E 等隐藏双向控制字符。"),
            ("支持全屏 PWA 安装吗？", "支持。可在手机或电脑浏览器中直接添加到主屏幕，以全屏离线应用方式使用。"),
        ],
        "footer_privacy": "100% 本地处理 · 无追踪",
        "footer_source": "GitHub 仓库",
        "footer_llms": "AI 文档 (llms.txt)",
        "frame_blocked_title": "出于安全保护已禁用嵌入视图",
        "frame_blocked_msg": "为防止点击劫持与未授权相机调用，请在新标签页或独立窗口中直接打开 NeonQR。",
        "btn_open_top": "直接打开 NeonQR",
        "js": {
            "theme_light": "浅色",
            "theme_dark": "深色",
            "theme_to_dark": "切换至深色模式",
            "theme_to_light": "切换至浅色模式",
            "btn_start": "启动相机",
            "btn_stop": "停止相机",
            "zoom_mode_crop": "高清裁剪",
            "zoom_mode_hw": "光学/硬件",
            "af_on": "自动对焦已开启：检测到模糊时自动重新对焦。",
            "af_off": "自动对焦已关闭（仍可点按画面手动对焦）。",
            "status_starting": "正在启动相机并加载 WebAssembly 引擎…",
            "status_switching_res": "正在切换相机分辨率…",
            "status_scanning": "正在实时扫描（100% 本地运行）…",
            "status_stopped": "已停止相机。",
            "status_interrupted": "相机连接已中断，请重新启动。",
            "status_paused_hidden": "标签页进入后台，已自动暂停相机。",
            "status_decoding_image": "正在通过 WebAssembly 本地解码图片…",
            "status_decoded": "解码成功",
            "status_not_found": "未在该图片中检测到二维码。",
            "err_no_camera_api": "无法调用相机 API，请通过 HTTPS 访问或直接上传图片。",
            "err_framed": "出于安全原因，禁止在 iframe 嵌入页中调用相机。",
            "err_permission": "相机权限被拒绝，您也可以拖放或上传图片扫描。",
            "err_camera_open": "无法打开相机，请检查设备是否被其他程序占用。",
            "err_torch": "当前设备不支持闪光灯控制。",
            "err_not_image": "请选择有效的图片文件。",
            "err_file_too_large": "图片过大（上限 25 MB / 5000 万像素）。",
            "err_image_load": "图片读取失败。",
            "err_wasm": "WebAssembly 解码器加载失败。",
            "err_decode": "解码错误：",
            "err_copy": "复制到剪贴板失败。",
            "kind_url": "链接",
            "kind_wifi": "Wi-Fi",
            "kind_tel": "电话",
            "kind_email": "邮箱",
            "kind_otp": "双重验证",
            "kind_text": "文本",
            "kind_danger": "已拦截危险协议",
            "badge_session_only": "仅内存保存",
            "warn_bidi": "警告：已清除隐藏 Unicode 控制字符",
            "warn_dangerous_scheme": "警告：已拦截可执行 URI 协议",
            "warn_ussd": "警告：已拦截 USSD 特殊拨号代码",
            "warn_userinfo_url": "警告：URL 包含内嵌凭据 (@)，已禁用直达链接",
            "warn_http_insecure": "提示：未加密的 HTTP 链接",
            "warn_local_network": "提示：本地或内网目标地址",
            "warn_punycode": "提示：Punycode 国际化域名",
            "wifi_enc": "加密方式",
            "wifi_pass": "密码",
            "otp_issuer": "签发方",
            "otp_account": "账号",
            "otp_secret": "密钥",
            "btn_reveal": "显示密码",
            "btn_hide": "隐藏密码",
            "btn_copy_pass": "复制密码",
            "btn_copy_ssid": "复制 SSID",
            "btn_reveal_secret": "显示密钥",
            "btn_hide_secret": "隐藏密钥",
            "btn_copy_secret": "复制密钥",
            "btn_open_link": "打开链接",
            "btn_call": "拨打电话",
            "btn_email": "发送邮件",
            "btn_copy": "复制",
            "btn_details": "详情",
            "copied": "已复制",
        },
    },
    "ko": {
        "title": "NeonQR — 초고속·초소형/흐림 강인 WebAssembly QR 코드 스캐너",
        "description": "WebAssembly SIMD128과 다중 프레임 초해상도로 초소형(1.0px)·초점 흐림·흔들림·고노이즈 QR 코드를 브라우저 카메라로 즉시 읽는 오프라인 전체화면 PWA.",
        "og_alt": "NeonQR — WebAssembly SIMD128 기반 초고속 브라우저 QR 코드 스캐너",
        "skip": "본문으로 바로가기",
        "nav_label": "주요 컨트롤",
        "lang_label": "언어 선택",
        "theme_light": "라이트",
        "theme_dark": "다크",
        "theme_to_dark": "다크 모드로 전환",
        "theme_to_light": "라이트 모드로 전환",
        "install": "앱 설치",
        "h1": "카메라 QR 코드 스캐너",
        "hero_sub": "WebAssembly SIMD128과 다중 프레임 시공간 융합을 통해 초소형·흐림·손떨림·강한 노이즈 QR 코드를 100% 기기 내에서 빠르게 인식합니다.",
        "idle_hint": "‘카메라 시작’을 누르거나 QR 코드 이미지를 이곳에 드롭 또는 붙여넣기(Ctrl+V)하세요.",
        "btn_start": "카메라 시작",
        "btn_stop": "카메라 중지",
        "btn_upload": "이미지 선택",
        "btn_flip": "카메라 전환",
        "btn_af": "스마트 자동 초점 (흐림 감지 시 자동 재초점)",
        "btn_torch": "플래시",
        "btn_fullscreen": "전체화면 전환",
        "zoom_label": "줌 배율",
        "zoom_reset_label": "줌을 1.0x로 재설정",
        "zoom_mode_label": "줌 방식 전환(저노이즈 HD 크롭 / 카메라 광학·HW 줌)",
        "zoom_mode_crop": "HD 크롭",
        "mode_label": "디코딩 모드",
        "mode_fast": "고속",
        "mode_balanced": "균형",
        "mode_multiframe": "다중 프레임",
        "opt_continuous": "연속 스캔",
        "opt_multi_qr": "다중 QR",
        "opt_sound": "알림음",
        "opt_webgpu": "WebGPU 전처리",
        "res_label": "해상도",
        "res_uhd": "4K UHD (최고)",
        "res_fhd": "Full HD (1080p)",
        "res_hd": "HD (720p)",
        "result_heading": "스캔 결과",
        "status_idle": "대기 중 — 카메라를 시작하거나 이미지를 업로드하세요(외부 전송 없음).",
        "result_placeholder": "인식된 안전 링크, Wi-Fi 정보, 텍스트 및 광학 디코딩 지표가 여기에 표시됩니다.",
        "history_heading": "현재 세션 기록",
        "history_empty": "기록이 없습니다(Wi-Fi 비밀번호·2FA 비밀키는 저장소에 기록되지 않습니다).",
        "btn_clear": "지우기",
        "modal_title": "스캔 결과 상세",
        "btn_close": "닫기",
        "spec_heading": "기술 사양 및 검증 성능",
        "spec_intro": "NeonQR은 외부 의존성이 없는 C++20 libneonqr v2 엔진을 332 KB WebAssembly SIMD128 모듈로 컴파일하여 전용 Web Worker에서 실행합니다.",
        "spec_th_item": "항목",
        "spec_th_value": "NeonQR (libneonqr v2)",
        "spec_th_note": "기술적 세부 사항",
        "spec_rows": [
            ("표준 VGA 속도", "0.32–0.34 ms (2,976–3,096 FPS)", "C++20 AVX2/NEON 실측; 14개 카테고리 종합 97.4% / 1.66 ms(오독 0건); 브라우저는 WASM SIMD128 + Web Worker."),
            ("초소형 분해능", "1.00 px 93.3% / 1.25 px 100%", "4단계 서브픽셀 탐색 + ROI 2×/3× 업샘플링 + 다중 프레임 Drizzle(1.05 px 100%)."),
            ("광학 흐림·모션 블러", "가우시안 σ≤1.05m (80%) / 모션 2.7m (80%)", "2D Ridge-MMSE 등화 + 분리형 2배 오버샘플 Binary MAP (FISTA+ICM) 역합성곱."),
            ("강한 노이즈·저대비", "AWGN σ=65 (0.57 ms)·소금후추 16% 100%", "19연산 SIMD 3×3 미디언 + Forney GMD/Chase-II 연판정 RS 복호."),
            ("보안 및 개인정보", "100% 온디바이스 · 엄격한 CSP", "서버 전송 없음; javascript:/USSD/Bidi 제어문자 위조 차단."),
        ],
        "howto_heading": "사용 방법",
        "howto_steps": [
            ("1. 카메라 시작 또는 이미지 드롭", "‘카메라 시작’을 눌러 실시간으로 스캔하거나, QR 이미지를 드래그·업로드·붙여넣기(Ctrl+V)합니다."),
            ("2. 초소형·어두운 환경에서는 ‘다중 프레임’ 모드 선택", "여러 프레임의 연판정 LLR과 서브픽셀 정보를 누적하여 단일 프레임으로 불가능한 코드를 복원합니다."),
            ("3. 안전 검증 후 열기 또는 복사", "http/https 링크만 허용하며 대상 도메인을 명확히 표시합니다. Wi-Fi 비밀번호는 기본 마스킹됩니다."),
        ],
        "faq_heading": "자주 묻는 질문 (FAQ)",
        "faqs": [
            ("카메라 영상이나 이미지가 서버로 전송되나요?", "아니요. 모든 디코딩은 브라우저 내 WebAssembly(Web Worker)에서 100% 로컬 처리되며 오프라인에서도 동작합니다."),
            ("일반 QR 스캐너보다 초소형·흐린 QR을 잘 읽는 이유는 무엇인가요?", "단순 이진화 대신 8-DOF 광도계 호모그래피 보정, 2D 물리 역합성곱, 연판정 Reed-Solomon 소실 정정, 다중 프레임 초해상도를 결합했기 때문입니다."),
            ("악성 QR 코드 공격은 어떻게 방어하나요?", "모든 출력은 textContent로 렌더링해 XSS를 차단하고, javascript:/data:/USSD(*,# 포함 tel:)/Unicode Bidi(U+202E 등) 위조를 차단 및 경고합니다."),
            ("전체화면 PWA로 설치할 수 있나요?", "네. 모바일과 데스크톱 브라우저에서 홈 화면에 설치해 전체화면 오프라인 앱으로 사용할 수 있습니다."),
        ],
        "footer_privacy": "100% 로컬 처리 · 추적 없음",
        "footer_source": "GitHub 저장소",
        "footer_llms": "AI 문서 (llms.txt)",
        "frame_blocked_title": "보안을 위해 삽입 보기가 비활성화되었습니다",
        "frame_blocked_msg": "클릭재킹 및 무단 카메라 접근을 방지하기 위해 NeonQR을 새 탭이나 단독 창에서 직접 열어 사용하세요.",
        "btn_open_top": "NeonQR 직접 열기",
        "js": {
            "theme_light": "라이트",
            "theme_dark": "다크",
            "theme_to_dark": "다크 모드로 전환",
            "theme_to_light": "라이트 모드로 전환",
            "btn_start": "카메라 시작",
            "btn_stop": "카메라 중지",
            "zoom_mode_crop": "HD 크롭",
            "zoom_mode_hw": "광학/HW",
            "af_on": "자동 초점 켜짐: 흐려지면 자동으로 초점을 다시 맞춥니다.",
            "af_off": "자동 초점 꺼짐 (화면을 탭하여 수동으로 초점 맞추기).",
            "status_starting": "카메라 시작 및 WebAssembly 엔진 로딩 중…",
            "status_switching_res": "카메라 해상도를 전환하는 중…",
            "status_scanning": "실시간 카메라 스캔 중(100% 기기 내 처리)…",
            "status_stopped": "카메라가 중지되었습니다.",
            "status_interrupted": "카메라 연결이 중단되었습니다. 다시 시작해 주세요.",
            "status_paused_hidden": "탭이 백그라운드로 이동하여 카메라가 일시 중지되었습니다.",
            "status_decoding_image": "WebAssembly로 이미지를 로컬 분석 중…",
            "status_decoded": "인식 완료",
            "status_not_found": "이미지에서 QR 코드를 찾지 못했습니다.",
            "err_no_camera_api": "카메라 API를 사용할 수 없습니다. HTTPS로 접속하거나 이미지를 업로드하세요.",
            "err_framed": "보안상 iframe 내부에서는 카메라를 시작할 수 없습니다.",
            "err_permission": "카메라 권한이 거부되었습니다. 이미지를 드롭하거나 업로드할 수 있습니다.",
            "err_camera_open": "카메라를 열 수 없습니다. 다른 앱에서 사용 중인지 확인하세요.",
            "err_torch": "이 기기에서는 플래시 제어를 지원하지 않습니다.",
            "err_not_image": "유효한 이미지 파일을 선택하세요.",
            "err_file_too_large": "이미지 크기가 너무 큽니다(제한: 25 MB / 5,000만 화소).",
            "err_image_load": "이미지를 불러오지 못했습니다.",
            "err_wasm": "WebAssembly 디코더 로드에 실패했습니다.",
            "err_decode": "디코딩 오류: ",
            "err_copy": "클립보드 복사에 실패했습니다.",
            "kind_url": "URL",
            "kind_wifi": "Wi-Fi",
            "kind_tel": "전화번호",
            "kind_email": "이메일",
            "kind_otp": "2FA / OTP",
            "kind_text": "텍스트",
            "kind_danger": "위험 스킴 차단",
            "badge_session_only": "메모리 전용",
            "warn_bidi": "경고: 숨겨진 Unicode 제어문자 제거됨",
            "warn_dangerous_scheme": "경고: 실행 가능 URI 스킴 차단됨",
            "warn_ussd": "경고: USSD 특수 다이얼 코드 차단됨",
            "warn_userinfo_url": "경고: URL에 인증정보(@) 포함(링크 비활성화)",
            "warn_http_insecure": "안내: 암호화되지 않은 HTTP 링크",
            "warn_local_network": "안내: 로컬/사설 네트워크 대상",
            "warn_punycode": "안내: Punycode 다국어 도메인",
            "wifi_enc": "보안 방식",
            "wifi_pass": "비밀번호",
            "otp_issuer": "발급자",
            "otp_account": "계정",
            "otp_secret": "비밀키",
            "btn_reveal": "비밀번호 보기",
            "btn_hide": "비밀번호 숨기기",
            "btn_copy_pass": "비밀번호 복사",
            "btn_copy_ssid": "SSID 복사",
            "btn_reveal_secret": "비밀키 보기",
            "btn_hide_secret": "비밀키 숨기기",
            "btn_copy_secret": "비밀키 복사",
            "btn_open_link": "링크 열기",
            "btn_call": "전화 걸기",
            "btn_email": "이메일 보내기",
            "btn_copy": "복사",
            "btn_details": "상세",
            "copied": "복사됨",
        },
    },
    "vi": {
        "title": "NeonQR — Trình Quét Mã QR WebAssembly Siêu Tốc & Chống Mờ",
        "description": "Ứng dụng PWA toàn màn hình quét mã QR bằng camera ngay trong trình duyệt nhờ WebAssembly SIMD128 và hợp nhất đa khung hình. Đọc mã siêu nhỏ (1.0px), mờ, nhiễu 100% ngoại tuyến.",
        "og_alt": "NeonQR — Trình Quét Mã QR Camera WebAssembly SIMD128 Trong Trình Duyệt",
        "skip": "Chuyển đến nội dung chính",
        "nav_label": "Điều khiển chính",
        "lang_label": "Chọn ngôn ngữ",
        "theme_light": "Sáng",
        "theme_dark": "Tối",
        "theme_to_dark": "Chuyển sang chế độ tối",
        "theme_to_light": "Chuyển sang chế độ sáng",
        "install": "Cài ứng dụng",
        "h1": "Trình Quét Mã QR Camera",
        "hero_sub": "Sử dụng WebAssembly SIMD128 và Hợp nhất Đa khung hình để giải mã QR siêu nhỏ, mất nét, rung tay và nhiễu nặng 100% trên thiết bị — không gửi ảnh ra ngoài.",
        "idle_hint": "Nhấn “Bật Camera”, hoặc kéo thả / dán (Ctrl+V) ảnh chứa mã QR vào đây.",
        "btn_start": "Bật Camera",
        "btn_stop": "Tắt Camera",
        "btn_upload": "Chọn Ảnh",
        "btn_flip": "Đổi Camera",
        "btn_af": "Lấy nét tự động thông minh (tự lấy nét lại khi bị mờ)",
        "btn_torch": "Đèn Flash",
        "btn_fullscreen": "Toàn màn hình",
        "zoom_label": "Mức thu phóng",
        "zoom_reset_label": "Đặt lại thu phóng về 1.0x",
        "zoom_mode_label": "Đổi chế độ thu phóng (Cắt HD ít nhiễu / Thu phóng quang học-HW)",
        "zoom_mode_crop": "Cắt HD",
        "mode_label": "Chế độ giải mã",
        "mode_fast": "Nhanh",
        "mode_balanced": "Cân bằng",
        "mode_multiframe": "Đa khung hình",
        "opt_continuous": "Quét liên tục",
        "opt_multi_qr": "Nhiều QR",
        "opt_sound": "Âm báo",
        "opt_webgpu": "Tiền xử lý WebGPU",
        "res_label": "Độ phân giải",
        "res_uhd": "4K UHD (Tối đa)",
        "res_fhd": "Full HD (1080p)",
        "res_hd": "HD (720p)",
        "result_heading": "Kết Quả Quét",
        "status_idle": "Sẵn sàng — bật camera hoặc tải ảnh lên (xử lý hoàn toàn cục bộ).",
        "result_placeholder": "Liên kết an toàn, thông tin Wi-Fi, văn bản và thông số giải mã sẽ hiển thị tại đây.",
        "history_heading": "Lịch Sử Phiên",
        "history_empty": "Chưa có kết quả nào (mật khẩu Wi-Fi và khóa 2FA chỉ giữ trong RAM).",
        "btn_clear": "Xóa",
        "modal_title": "Chi Tiết Kết Quả Quét",
        "btn_close": "Đóng",
        "spec_heading": "Thông Số Kỹ Thuật & Hiệu Năng Thực Đo",
        "spec_intro": "NeonQR biên dịch thư viện C++20 libneonqr v2 (không phụ thuộc ngoài) thành mô-đun WebAssembly SIMD128 332 KB chạy trong Web Worker riêng biệt.",
        "spec_th_item": "Hạng mục",
        "spec_th_value": "NeonQR (libneonqr v2)",
        "spec_th_note": "Chi tiết kỹ thuật",
        "spec_rows": [
            ("Tốc độ VGA chuẩn", "0.32–0.34 ms (2,976–3,096 FPS)", "Đo trên C++20 AVX2/NEON; tổng hợp 14 nhóm 97.4% / 1.66 ms (0 lỗi sai); trình duyệt chạy WASM SIMD128 + Web Worker."),
            ("Độ phân giải siêu nhỏ", "1.00 px 93.3% / 1.25 px 100%", "Định vị subpixel 4 tầng + phóng đại ROI 2x/3x + siêu phân giải Drizzle đa khung (1.05 px 100%)."),
            ("Chống mờ quang học & rung", "Gauss σ≤1.05m (80%) / Mờ chuyển động 2.7m (80%)", "Cân bằng 2D Ridge-MMSE + giải chập Binary MAP 2x tách biệt (FISTA+ICM)."),
            ("Nhiễu nặng & tương phản thấp", "AWGN σ=65 (0.57 ms) & muối tiêu 16%: 100%", "Lọc trung vị SIMD 3×3 19 phép toán + giải mã mềm Forney GMD/Chase-II RS."),
            ("Bảo mật & Quyền riêng tư", "100% Cục bộ · CSP Nghiêm ngặt", "Không tải ảnh lên mạng; chặn javascript:/data:/USSD/ký tự điều hướng Bidi."),
        ],
        "howto_heading": "Hướng Dẫn Sử Dụng",
        "howto_steps": [
            ("1. Bật Camera hoặc Kéo Thả Ảnh", "Nhấn “Bật Camera” để quét trực tiếp, hoặc chọn tệp, kéo thả, dán ảnh (Ctrl+V) từ khay nhớ tạm."),
            ("2. Chọn “Đa khung hình” Khi Mã Quá Nhỏ Hoặc Nhiễu", "Chế độ Đa khung hình tổng hợp độ tin cậy mềm qua nhiều khung video liên tiếp để khôi phục mã khó."),
            ("3. Kiểm Tra An Toàn Trước Khi Mở Hoặc Sao Chép", "Chỉ liên kết http/https hợp lệ mới bấm được kèm tên miền gốc; mật khẩu Wi-Fi mặc định được ẩn."),
        ],
        "faq_heading": "Câu Hỏi Thường Gặp (FAQ)",
        "faqs": [
            ("Hình ảnh từ camera có bị gửi lên máy chủ không?", "Không bao giờ. Mọi quá trình xử lý diễn ra 100% trong trình duyệt bằng WebAssembly (Web Worker) và hoạt động hoàn toàn ngoại tuyến."),
            ("Tại sao NeonQR đọc được mã QR siêu nhỏ và mờ mà ứng dụng khác bó tay?", "Nhờ kết hợp tinh chỉnh homography quang học 8 bậc tự do, giải chập 2D (Ridge-MMSE & Binary MAP), giải mã mềm Reed-Solomon và hợp nhất đa khung hình."),
            ("NeonQR bảo vệ người dùng trước mã QR độc hại như thế nào?", "Toàn bộ nội dung hiển thị qua textContent chống XSS; chặn các lược đồ nguy hiểm như javascript:, data:, mã quay số USSD (*, #) và ký tự đảo hướng Unicode (U+202E)."),
            ("Có thể cài đặt thành ứng dụng toàn màn hình ngoại tuyến không?", "Có. NeonQR hỗ trợ PWA toàn màn hình cùng Service Worker lưu đệm ngoại tuyến trên iOS, Android và máy tính."),
        ],
        "footer_privacy": "100% Trên Thiết Bị · Không Theo Dõi",
        "footer_source": "Mã nguồn GitHub",
        "footer_llms": "Tài liệu AI (llms.txt)",
        "frame_blocked_title": "Đã Tắt Chế Độ Nhúng Để Bảo Mật",
        "frame_blocked_msg": "Để ngăn chặn tấn công clickjacking và truy cập camera trái phép, vui lòng mở trực tiếp NeonQR trong tab hoặc cửa sổ riêng.",
        "btn_open_top": "Mở Trực Tiếp NeonQR",
        "js": {
            "theme_light": "Sáng",
            "theme_dark": "Tối",
            "theme_to_dark": "Chuyển sang chế độ tối",
            "theme_to_light": "Chuyển sang chế độ sáng",
            "btn_start": "Bật Camera",
            "btn_stop": "Tắt Camera",
            "zoom_mode_crop": "Cắt HD",
            "zoom_mode_hw": "Quang học",
            "af_on": "Đã BẬT lấy nét tự động: tự lấy nét lại khi hình bị mờ.",
            "af_off": "Đã TẮT lấy nét tự động (chạm vào khung hình để lấy nét).",
            "status_starting": "Đang bật camera và tải bộ giải mã WebAssembly…",
            "status_switching_res": "Đang chuyển độ phân giải camera…",
            "status_scanning": "Đang quét trực tiếp (100% cục bộ)…",
            "status_stopped": "Đã tắt camera.",
            "status_interrupted": "Kết nối camera bị ngắt. Vui lòng bật lại.",
            "status_paused_hidden": "Đã tạm dừng camera khi tab chuyển sang nền.",
            "status_decoding_image": "Đang giải mã ảnh cục bộ bằng WebAssembly…",
            "status_decoded": "Đã giải mã",
            "status_not_found": "Không tìm thấy mã QR trong ảnh này.",
            "err_no_camera_api": "Không thể dùng Camera API. Hãy mở qua HTTPS hoặc tải ảnh lên.",
            "err_framed": "Vì lý do bảo mật, camera bị vô hiệu hóa khi nhúng trong iframe.",
            "err_permission": "Quyền truy cập camera bị từ chối. Bạn vẫn có thể kéo thả hoặc tải ảnh.",
            "err_camera_open": "Không thể mở camera. Hãy kiểm tra xem ứng dụng khác có đang dùng không.",
            "err_torch": "Thiết bị này không hỗ trợ bật đèn flash từ trình duyệt.",
            "err_not_image": "Vui lòng chọn tệp hình ảnh hợp lệ.",
            "err_file_too_large": "Ảnh quá lớn (giới hạn: 25 MB / 50 MP).",
            "err_image_load": "Không thể đọc tệp hình ảnh.",
            "err_wasm": "Không thể tải bộ giải mã WebAssembly.",
            "err_decode": "Lỗi giải mã: ",
            "err_copy": "Không thể sao chép vào khay nhớ tạm.",
            "kind_url": "Liên kết",
            "kind_wifi": "Wi-Fi",
            "kind_tel": "Điện thoại",
            "kind_email": "Email",
            "kind_otp": "2FA / OTP",
            "kind_text": "Văn bản",
            "kind_danger": "Đã chặn lược đồ nguy hiểm",
            "badge_session_only": "Chỉ lưu trong RAM",
            "warn_bidi": "Cảnh báo: Đã loại bỏ ký tự điều khiển Unicode ẩn",
            "warn_dangerous_scheme": "Cảnh báo: Đã chặn URI thực thi nguy hiểm",
            "warn_ussd": "Cảnh báo: Đã chặn mã quay số đặc biệt USSD",
            "warn_userinfo_url": "Cảnh báo: URL chứa thông tin xác thực (@) — đã tắt liên kết",
            "warn_http_insecure": "Lưu ý: Liên kết HTTP không mã hóa",
            "warn_local_network": "Lưu ý: Địa chỉ mạng cục bộ / nội bộ",
            "warn_punycode": "Lưu ý: Tên miền quốc tế hóa Punycode",
            "wifi_enc": "Bảo mật",
            "wifi_pass": "Mật khẩu",
            "otp_issuer": "Đơn vị cấp",
            "otp_account": "Tài khoản",
            "otp_secret": "Khóa bí mật",
            "btn_reveal": "Hiện mật khẩu",
            "btn_hide": "Ẩn mật khẩu",
            "btn_copy_pass": "Sao chép mật khẩu",
            "btn_copy_ssid": "Sao chép SSID",
            "btn_reveal_secret": "Hiện khóa bí mật",
            "btn_hide_secret": "Ẩn khóa bí mật",
            "btn_copy_secret": "Sao chép khóa bí mật",
            "btn_open_link": "Mở liên kết",
            "btn_call": "Gọi điện",
            "btn_email": "Gửi email",
            "btn_copy": "Sao chép",
            "btn_details": "Chi tiết",
            "copied": "Đã sao chép!",
        },
    },
}


def build_json_ld(code: str, html_lang: str, canonical: str, loc: dict) -> str:
    data = {
        "@context": "https://schema.org",
        "@graph": [
            {
                "@type": "WebApplication",
                "@id": f"{canonical}#app",
                "name": "NeonQR",
                "alternateName": "libneonqr WebAssembly QR Code Scanner",
                "url": canonical,
                "inLanguage": html_lang,
                "description": loc["description"],
                "applicationCategory": "UtilitiesApplication",
                "operatingSystem": "Any (iOS, Android, Windows, macOS, Linux)",
                "browserRequirements": "Requires WebAssembly and camera API for live scanning; works offline as PWA.",
                "offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
                "image": f"{BASE_URL}/assets/og-image.png",
                "softwareVersion": "1.0.0",
                "isAccessibleForFree": True,
                "featureList": [
                    "WebAssembly SIMD128 on-device QR decoding",
                    "Optional WebGPU WGSL compute shader preprocessing",
                    "Multi-Frame Temporal Fusion super-resolution",
                    "Microscopic (1.00 px/module), defocus blur, and motion blur recovery",
                    "Fullscreen offline Progressive Web App (PWA)",
                    "Light and Dark mode with WCAG AAA contrast",
                    "5 languages: Japanese, English, Chinese, Korean, Vietnamese",
                ],
                "codeRepository": REPO_URL,
            },
            {
                "@type": "HowTo",
                "@id": f"{canonical}#howto",
                "name": loc["howto_heading"],
                "inLanguage": html_lang,
                "step": [
                    {
                        "@type": "HowToStep",
                        "position": idx + 1,
                        "name": name,
                        "text": text,
                    }
                    for idx, (name, text) in enumerate(loc["howto_steps"])
                ],
            },
            {
                "@type": "FAQPage",
                "@id": f"{canonical}#faq",
                "inLanguage": html_lang,
                "mainEntity": [
                    {
                        "@type": "Question",
                        "name": q,
                        "acceptedAnswer": {"@type": "Answer", "text": a},
                    }
                    for q, a in loc["faqs"]
                ],
            },
        ],
    }
    return json.dumps(data, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")


def minify_css(css: str) -> str:
    css = re.sub(r"/\*.*?\*/", "", css, flags=re.S)
    css = re.sub(r"\s+", " ", css)
    css = re.sub(r"\s*([{};,])\s*", r"\1", css)
    return css.replace(";}", "}").strip()


def minify_theme_js(js: str) -> str:
    return "".join(
        line.strip()
        for line in js.splitlines()
        if line.strip() and not line.strip().startswith("//")
    )


def csp_sha256(content: str) -> str:
    digest = hashlib.sha256(content.encode("utf-8")).digest()
    return f"'sha256-{base64.b64encode(digest).decode('ascii')}'"


def render_page(code: str, html_lang: str, og_locale: str, subdir: str) -> str:
    loc = LOCALES[code]
    root = "./" if not subdir else "../"
    canonical = f"{BASE_URL}/{subdir}"
    og_image = f"{BASE_URL}/assets/og-image.png"

    hreflang_links = []
    og_alt_locales = []
    for c, hl, ogl, _, sd in LANG_META:
        hreflang_links.append(f'  <link rel="alternate" hreflang="{hl}" href="{BASE_URL}/{sd}">')
        if ogl != og_locale:
            og_alt_locales.append(f'  <meta property="og:locale:alternate" content="{ogl}">')
    hreflang_links.append(f'  <link rel="alternate" hreflang="x-default" href="{BASE_URL}/">')

    lang_options = []
    for c, _, _, label, _ in LANG_META:
        sel = " selected" if c == code else ""
        lang_options.append(f'<option value="{c}"{sel}>{html.escape(label)}</option>')

    spec_rows_html = []
    for item, val, note in loc["spec_rows"]:
        spec_rows_html.append(
            f"            <tr>\n"
            f"              <td>{html.escape(item)}</td>\n"
            f'              <td class="mono">{html.escape(val)}</td>\n'
            f"              <td>{html.escape(note)}</td>\n"
            f"            </tr>"
        )

    howto_html = []
    for title_s, body_s in loc["howto_steps"]:
        howto_html.append(
            f'          <div class="faq-item"><strong>{html.escape(title_s)}</strong>'
            f"<p>{html.escape(body_s)}</p></div>"
        )

    faq_html = []
    for q, a in loc["faqs"]:
        faq_html.append(
            f'          <details class="faq-item">\n'
            f"            <summary>{html.escape(q)}<span aria-hidden=\"true\">+</span></summary>\n"
            f"            <p>{html.escape(a)}</p>\n"
            f"          </details>"
        )

    json_ld = build_json_ld(code, html_lang, canonical, loc)
    i18n_json = json.dumps(loc["js"], ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")

    theme_init_inline = minify_theme_js((WEB_DIR / "js" / "theme-init.js").read_text(encoding="utf-8"))
    css_inline = minify_css((WEB_DIR / "styles.css").read_text(encoding="utf-8"))
    script_hash = csp_sha256(theme_init_inline)
    style_hash = csp_sha256(css_inline)

    # Strict zero-unsafe-inline Content Security Policy with exact SHA-256 hashes (0 render-blocking requests!)
    csp = (
        "default-src 'self'; "
        f"script-src 'self' 'wasm-unsafe-eval' {script_hash}; "
        f"style-src 'self' {style_hash}; "
        "img-src 'self' blob:; "
        "worker-src 'self'; "
        "connect-src 'self'; "
        "media-src 'self' blob:; "
        "frame-src 'none'; "
        "object-src 'none'; "
        "base-uri 'none'; "
        "form-action 'none'"
    )

    e = html.escape
    return f"""<!DOCTYPE html>
<html lang="{html_lang}" data-theme="light" data-root="{root}">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
  <meta http-equiv="Content-Security-Policy" content="{csp}">
  <meta name="referrer" content="no-referrer">
  <title>{e(loc["title"])}</title>
  <meta name="description" content="{e(loc["description"])}">
  <meta name="robots" content="index, follow, max-snippet:-1, max-image-preview:large">
  <meta name="theme-color" content="#f6f8fa">
  <meta name="mobile-web-app-capable" content="yes">
  <meta name="apple-mobile-web-app-capable" content="yes">
  <meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
  <meta name="apple-mobile-web-app-title" content="NeonQR">
  <link rel="canonical" href="{canonical}">
{chr(10).join(hreflang_links)}
  <link rel="manifest" href="{root}manifest.webmanifest">
  <link rel="icon" type="image/svg+xml" href="{root}assets/favicon.svg">
  <link rel="icon" type="image/png" sizes="192x192" href="{root}assets/icon-192.png">
  <link rel="apple-touch-icon" sizes="180x180" href="{root}assets/apple-touch-icon.png">
  <meta property="og:type" content="website">
  <meta property="og:site_name" content="NeonQR">
  <meta property="og:title" content="{e(loc["title"])}">
  <meta property="og:description" content="{e(loc["description"])}">
  <meta property="og:url" content="{canonical}">
  <meta property="og:locale" content="{og_locale}">
{chr(10).join(og_alt_locales)}
  <meta property="og:image" content="{og_image}">
  <meta property="og:image:width" content="1200">
  <meta property="og:image:height" content="630">
  <meta property="og:image:alt" content="{e(loc["og_alt"])}">
  <meta name="twitter:card" content="summary_large_image">
  <meta name="twitter:title" content="{e(loc["title"])}">
  <meta name="twitter:description" content="{e(loc["description"])}">
  <meta name="twitter:image" content="{og_image}">
  <meta name="twitter:image:alt" content="{e(loc["og_alt"])}">
  <script>{theme_init_inline}</script>
  <style>{css_inline}</style>
  <script type="application/ld+json">{json_ld}</script>
</head>
<body>
  <div class="frame-blocker" role="region" aria-label="{e(loc["frame_blocked_title"])}">
    <div class="frame-blocker-card">
      <p><strong>{e(loc["frame_blocked_title"])}</strong></p>
      <p class="hero-sub">{e(loc["frame_blocked_msg"])}</p>
      <p><a id="btn-open-top" class="btn btn-primary" href="{canonical}" target="_top" rel="noopener noreferrer">{e(loc["btn_open_top"])}</a></p>
    </div>
  </div>

  <a class="skip-link" href="#main-content">{e(loc["skip"])}</a>

  <header class="site-header">
    <div class="header-inner">
      <a class="brand" href="{root}{subdir}">
        <img class="brand-mark" src="{root}assets/favicon.svg" alt="" width="28" height="28">
        <span>NeonQR</span>
      </a>

      <nav class="header-controls" aria-label="{e(loc["nav_label"])}">
        <button id="btn-install" type="button" class="icon-btn" hidden>{e(loc["install"])}</button>

        <div class="lang-wrap">
          <label for="lang-select" class="sr-only">{e(loc["lang_label"])}</label>
          <select id="lang-select" class="lang-select" aria-label="{e(loc["lang_label"])}">
            {"".join(lang_options)}
          </select>
          <svg class="lang-chevron" viewBox="0 0 20 20" fill="currentColor" aria-hidden="true">
            <path fill-rule="evenodd" d="M5.23 7.21a.75.75 0 011.06.02L10 11.168l3.71-3.938a.75.75 0 111.08 1.04l-4.25 4.5a.75.75 0 01-1.08 0l-4.25-4.5a.75.75 0 01.02-1.06z" clip-rule="evenodd"/>
          </svg>
        </div>

        <button id="btn-theme" type="button" class="icon-btn" aria-pressed="false" aria-label="{e(loc["theme_to_dark"])}">
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
            <circle cx="12" cy="12" r="4"/>
            <path d="M12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41M2 12h2M20 12h2M6.34 17.66l-1.41 1.41M19.07 4.93l-1.41 1.41"/>
          </svg>
          <span data-theme-label>{e(loc["theme_light"])}</span>
        </button>
      </nav>
    </div>
  </header>

  <main id="main-content" class="main-wrap">
    <div class="hero-compact">
      <div>
        <h1>{e(loc["h1"])}</h1>
        <p class="hero-sub">{e(loc["hero_sub"])}</p>
      </div>
    </div>

    <div class="workspace-grid">
      <!-- Optical Camera Stage -->
      <section id="scanner-card" class="scanner-card" aria-label="{e(loc["h1"])}">
        <div id="viewport-frame" class="viewport-frame">
          <video id="camera-video" class="viewport-video" playsinline muted autoplay></video>
          <canvas id="overlay-canvas" class="viewport-overlay" aria-hidden="true"></canvas>

          <div id="focus-ring" class="focus-ring" aria-hidden="true" hidden></div>
          <div class="reticle" aria-hidden="true">
            <span></span>
            <div class="reticle-line"></div>
          </div>

          <div class="stage-hud-top">
            <span id="hud-backend" class="hud-badge">WASM SIMD128 · Lazy</span>
            <div class="hud-actions">
              <button id="btn-af" type="button" class="hud-btn hud-btn-af" aria-label="AF: {e(loc["btn_af"])}" aria-pressed="true" hidden>AF</button>
              <button id="btn-torch" type="button" class="hud-btn" aria-label="{e(loc["btn_torch"])}" aria-pressed="false" hidden>
                <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
                  <path d="M13 2L3 14h9l-1 8 10-12h-9l1-8z"/>
                </svg>
              </button>
              <button id="btn-flip" type="button" class="hud-btn" aria-label="{e(loc["btn_flip"])}" hidden>
                <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
                  <path d="M17 2l4 4-4 4"/><path d="M3 11v-1a4 4 0 014-4h14"/><path d="M7 22l-4-4 4-4"/><path d="M21 13v1a4 4 0 01-4 4H3"/>
                </svg>
              </button>
              <button id="btn-fullscreen" type="button" class="hud-btn" aria-label="{e(loc["btn_fullscreen"])}" aria-pressed="false">
                <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
                  <path d="M8 3H5a2 2 0 00-2 2v3m18 0V5a2 2 0 00-2-2h-3m0 18h3a2 2 0 002-2v-3M3 16v3a2 2 0 002 2h3"/>
                </svg>
              </button>
            </div>
          </div>

          <div class="viewport-idle">
            <svg class="idle-icon" viewBox="0 0 48 48" fill="none" stroke="currentColor" stroke-width="2.5" aria-hidden="true">
              <path d="M8 16V10a2 2 0 012-2h6M40 16V10a2 2 0 00-2-2h-6M8 32v6a2 2 0 002 2h6M40 32v6a2 2 0 01-2 2h-6"/>
              <rect x="14" y="14" width="8" height="8" rx="1.5"/>
              <rect x="26" y="14" width="8" height="8" rx="1.5"/>
              <rect x="14" y="26" width="8" height="8" rx="1.5"/>
              <path d="M26 26h4v4h-4zM32 30h2v4h-4v-2"/>
            </svg>
            <p class="idle-hint">{e(loc["idle_hint"])}</p>
          </div>

          <div id="fs-toast" class="fs-toast" role="status" aria-live="polite" hidden></div>

          <div id="stage-zoom" class="stage-zoom" hidden>
            <label for="zoom-range" class="sr-only">{e(loc["zoom_label"])}</label>
            <input id="zoom-range" type="range" min="1" max="4" step="0.1" value="1">
            <button id="zoom-value" type="button" class="zoom-pill" aria-label="{e(loc["zoom_reset_label"])}" title="{e(loc["zoom_reset_label"])}">1.0x</button>
            <button id="btn-zoom-mode" type="button" class="zoom-pill" aria-pressed="true" aria-label="{e(loc["zoom_mode_label"])}" title="{e(loc["zoom_mode_label"])}" hidden>{e(loc["zoom_mode_crop"])}</button>
          </div>
        </div>

        <div class="stage-controls">
          <div class="btn-group">
            <button id="btn-camera" type="button" class="btn btn-primary" aria-pressed="false">{e(loc["btn_start"])}</button>
            <button id="btn-upload" type="button" class="btn">{e(loc["btn_upload"])}</button>
            <input id="file-input" type="file" accept="image/*" class="sr-only" aria-label="{e(loc["btn_upload"])}">
          </div>

          <div class="segmented" role="group" aria-label="{e(loc["mode_label"])}">
            <button type="button" data-scan-mode="fast" aria-pressed="false">{e(loc["mode_fast"])}</button>
            <button type="button" data-scan-mode="balanced" aria-pressed="true">{e(loc["mode_balanced"])}</button>
            <button type="button" data-scan-mode="multiframe" aria-pressed="false">{e(loc["mode_multiframe"])}</button>
          </div>
        </div>

        <div class="options-row">
          <label class="check-toggle"><input id="chk-continuous" type="checkbox"><span>{e(loc["opt_continuous"])}</span></label>
          <label class="check-toggle"><input id="chk-multi-qr" type="checkbox"><span>{e(loc["opt_multi_qr"])}</span></label>
          <label class="check-toggle"><input id="chk-sound" type="checkbox"><span>{e(loc["opt_sound"])}</span></label>
          <label id="webgpu-toggle-wrap" class="check-toggle" hidden><input id="chk-webgpu" type="checkbox"><span>{e(loc["opt_webgpu"])}</span></label>
          <div class="res-picker">
            <label for="res-select">{e(loc["res_label"])}</label>
            <select id="res-select" class="res-select" aria-label="{e(loc["res_label"])}">
              <option value="uhd" selected>{e(loc["res_uhd"])}</option>
              <option value="fhd">{e(loc["res_fhd"])}</option>
              <option value="hd">{e(loc["res_hd"])}</option>
            </select>
          </div>
        </div>
      </section>

      <!-- Result & Session History Panel -->
      <aside class="side-panel" aria-label="{e(loc["result_heading"])}">
        <section class="panel-card">
          <div class="panel-head">
            <h2>{e(loc["result_heading"])}</h2>
          </div>
          <div id="status-banner" class="status-banner" role="status" aria-live="polite">{e(loc["status_idle"])}</div>
          <div id="result-container" class="result-slot">
            <p class="hero-sub">{e(loc["result_placeholder"])}</p>
          </div>
        </section>

        <section class="panel-card">
          <div class="panel-head">
            <h2>{e(loc["history_heading"])}</h2>
            <button id="btn-clear-history" type="button" class="btn btn-sm" hidden>{e(loc["btn_clear"])}</button>
          </div>
          <p id="history-empty" class="hero-sub">{e(loc["history_empty"])}</p>
          <ul id="history-list" class="history-list"></ul>
        </section>
      </aside>
    </div>

    <!-- Structured Technical Specs, HowTo & FAQ (AEO / GEO / AIO / LLMO) -->
    <div class="info-sections">
      <section class="section-card">
        <h2>{e(loc["spec_heading"])}</h2>
        <p class="hero-sub spec-intro">{e(loc["spec_intro"])}</p>
        <div class="spec-table-wrap">
          <table class="spec-table">
            <thead>
              <tr>
                <th>{e(loc["spec_th_item"])}</th>
                <th>{e(loc["spec_th_value"])}</th>
                <th>{e(loc["spec_th_note"])}</th>
              </tr>
            </thead>
            <tbody>
{chr(10).join(spec_rows_html)}
            </tbody>
          </table>
        </div>
      </section>

      <section class="section-card">
        <h2>{e(loc["howto_heading"])}</h2>
        <div class="faq-list">
{chr(10).join(howto_html)}
        </div>
      </section>

      <section class="section-card">
        <h2>{e(loc["faq_heading"])}</h2>
        <div class="faq-list">
{chr(10).join(faq_html)}
        </div>
      </section>
    </div>
  </main>

  <footer class="site-footer">
    <span>NeonQR · {e(loc["footer_privacy"])}</span>
    <div class="btn-group">
      <a href="{REPO_URL}" target="_blank" rel="noopener noreferrer">{e(loc["footer_source"])}</a>
      <a href="{root}llms.txt">{e(loc["footer_llms"])}</a>
    </div>
  </footer>

  <!-- Frozen Result Detail Modal -->
  <div id="result-modal" class="modal-backdrop" role="dialog" aria-modal="true" aria-labelledby="modal-title" hidden>
    <div class="modal-dialog">
      <div class="modal-head">
        <h2 id="modal-title">{e(loc["modal_title"])}</h2>
        <button id="btn-modal-close" type="button" class="btn btn-sm">{e(loc["btn_close"])}</button>
      </div>
      <div id="modal-body"></div>
    </div>
  </div>

  <script id="i18n-data" type="application/json">{i18n_json}</script>
  <script type="module" src="{root}js/app.js"></script>
</body>
</html>
"""


def write_seo_llmo_files():
    # 1. robots.txt
    (WEB_DIR / "robots.txt").write_text(
        f"User-agent: *\nAllow: /\n\nSitemap: {BASE_URL}/sitemap.xml\n",
        encoding="utf-8",
    )

    # 2. sitemap.xml with full xhtml:link hreflang alternates
    urls_xml = []
    for _, _, _, _, sd in LANG_META:
        loc_url = f"{BASE_URL}/{sd}"
        alts = []
        for _, hl, _, _, asd in LANG_META:
            alts.append(f'    <xhtml:link rel="alternate" hreflang="{hl}" href="{BASE_URL}/{asd}"/>')
        alts.append(f'    <xhtml:link rel="alternate" hreflang="x-default" href="{BASE_URL}/"/>')
        urls_xml.append(
            f"  <url>\n"
            f"    <loc>{loc_url}</loc>\n"
            f"{chr(10).join(alts)}\n"
            f"    <changefreq>weekly</changefreq>\n"
            f"    <priority>{'1.0' if sd == '' else '0.9'}</priority>\n"
            f"  </url>"
        )
    sitemap = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9"\n'
        '        xmlns:xhtml="http://www.w3.org/1999/xhtml">\n'
        + "\n".join(urls_xml)
        + "\n</urlset>\n"
    )
    (WEB_DIR / "sitemap.xml").write_text(sitemap, encoding="utf-8")

    # 3. llms.txt (LLMO / AIO / GEO concise index)
    llms_txt = f"""# NeonQR — Ultra-Fast WebAssembly Camera QR Code Scanner

> In-browser, 100% offline fullscreen PWA QR code scanner powered by libneonqr v2 compiled to WebAssembly SIMD128 (332 KB) with Multi-Frame Temporal Fusion and optional WebGPU preprocessing.

## Key Capabilities
- **100% On-Device Privacy**: Camera frames and uploaded images never leave the browser; zero tracking, zero analytics, strict CSP (no unsafe-inline).
- **Ultra-Fast & Ultra-Robust v2 Engine**: Clean VGA 0.32–0.34 ms (2,976–3,096 FPS) on native AVX2; 97.4% accuracy at 1.66 ms mean (0 false decodes) across 14 QR categories vs opus55-qr-scan (90.4% at 2.24 ms).
- **Microscopic & Extreme Blur Recovery**: Decodes microscopic QR codes down to 1.00 px/module (93.3%) and 1.25 px/module (100%), optical Gaussian defocus blur up to sigma = 1.05 modules (80%), directional motion blur up to 2.7 modules (80%), heavy AWGN (sigma = 65, 0.57 ms), and 16% salt-and-pepper noise (100%).
- **Multi-Frame Temporal Fusion**: Accumulates soft log-likelihood ratios (LLRs), stitches Reed-Solomon blocks across frames, and performs 2x Drizzle Shift-and-Add super-resolution for sub-Nyquist (1.05 px/module, 100% in 3.8–8.5 ms) and extreme noise bursts.
- **High-Resolution Camera, Low-Noise Hybrid Zoom & Smart Auto-Focus**: Requests up to 4K UHD (3840x2160) / Full HD (1920x1080) without frame-rate binning constraints, locks frames via `requestVideoFrameCallback` + zero-copy `createImageBitmap` -> Worker `OffscreenCanvas`, defaults to lossless HD sensor crop zoom (with 1-tap Optical/HW telephoto toggle), and runs closed-loop Laplacian sharpness auto-focus (`single-shot` -> `continuous` refocus, CDAF `focusDistance` sweep, post-zoom refocus, and Tap-to-Focus).
- **Security Hardening**: Strict `http:`/`https:` link allowlist, blocks `javascript:`/`data:`/USSD dialer codes (`*`/`#`), strips and flags Unicode Bidirectional override spoofing (U+202E), and keeps sensitive Wi-Fi/2FA payloads in RAM only.

## Localized Web App URLs
- [Japanese (日本語)]({BASE_URL}/)
- [English]({BASE_URL}/en/)
- [Simplified Chinese (中文)]({BASE_URL}/zh/)
- [Korean (한국어)]({BASE_URL}/ko/)
- [Vietnamese (Tiếng Việt)]({BASE_URL}/vi/)

## Technical Documentation & Source
- [Full Technical Reference (llms-full.txt)]({BASE_URL}/llms-full.txt)
- [GitHub Repository (libneonqr C++20 / C / Python / Wasm)]({REPO_URL})
"""
    (WEB_DIR / "llms.txt").write_text(llms_txt, encoding="utf-8")

    # 4. llms-full.txt (Detailed factual reference for AI search / RAG / GEO)
    llms_full = f"""# NeonQR & libneonqr v2 — Full Technical Specification

Canonical Web App: {BASE_URL}/
Source Repository: {REPO_URL}
License / Privacy: Zero telemetry, 100% client-side execution inside Web Worker.

## Architecture Overview
1. **SIMD Core (`src/simd_ops.cpp`)**: Hand-written intrinsics for ARM NEON, x86 AVX2, and WebAssembly SIMD128 (`<wasm_simd128.h>`), including single-load fused 8x8 block min/max binarization with row-major L1-cached thresholding, 19-operation sorting-network 3x3 median filter, separable 3x3/5x5 Gaussian & unsharp mask, integral images, and ROI 2x/3x super-resolution.
2. **4-Tier Subpixel Finder Detector (`src/finder_detector.cpp`)**: Single-load AVX2/SSE/WASM128 bitmask RLE, zero-alloc flat intrusive linked spatial grid, zero-copy inverted-polarity scanning on cached binary buffers, binarization-free continuous grayscale extrema, O(1) integral-image concentric ring filter with deferred verification, and O(1) dark-core blur blob detection for sigma >= 0.90 module optical defocus.
3. **Two-Phase Photometric 8-DOF Homography (`src/geometry.cpp`, `src/qr_decoder.cpp`)**: Exact 1/m projective bottom-right seeding, 0.5-us timing-pattern pre-gate for high-version triplets, two-phase FastOnly/HeavyOnly decoding, rotation-angle module width compensation, and blur-matched functional templates preventing quiet-zone inward drift.
4. **2D Optical Deconvolution (`src/equalizer.cpp`)**: 3x3/5x5 and 0.5-module oversampled Ridge-MMSE equalizers, early-stop 5x5 anisotropic Binary MAP (FISTA + ICM) for motion blur up to 3.5 modules, and separable O(14)-residual 2x-oversampled erf-Gaussian Binary MAP (FISTA + branch-free 1-bit/2-bit pair-swap ICM) with exact R^2 fit gating.
5. **Soft-Decision Reed-Solomon (`src/rs_decoder.hpp`)**: GF(2^8) Berlekamp-Massey with erasures (2e + s <= n_ec), Forney GMD erasure scheduling, surgically gated Chase-II bit-flipping, 30-bit soft BCH(15,5) format recovery, strict syndrome re-verification, and ISO/IEC 18004 padding checks achieving 0 false decodes across all benchmark suites.
6. **Multi-Frame Temporal Fusion (`src/multiframe_scanner.cpp`)**: Canonical grid SNR^2-weighted LLR accumulation, cross-frame RS block stitching, and coarse-to-fine SIMD subpixel registration + 2x Drizzle Shift-and-Add super-resolution.
7. **Browser Acceleration & High-Res Camera (`web/js/app.js`, `web/js/scanner-worker.js`, `web/js/webgpu-preproc.js`)**: Lazy-loaded 332 KB `neonqr-simd.wasm` (with automatic 295 KB `neonqr-scalar.wasm` fallback), optional WebGPU WGSL compute shader RGBA32-to-Gray8 preprocessing, 4K UHD / Full HD 1080p `requestVideoFrameCallback` + `createImageBitmap` -> Worker `OffscreenCanvas` zero-main-thread-stall capture (decoding native Full HD / up to 2560px QHD), lossless HD sensor crop zoom + 1-tap Optical/HW telephoto zoom, and closed-loop worker-side Laplacian sharpness Auto-Focus (`single-shot` -> `continuous` refocus + 5-point CDAF `focusDistance` sweep + Tap-to-Focus).

## Verified Benchmark Summary (X86_AVX2, `-O3 -march=native`, 0 False Decodes)
- **Clean VGA (640x480)**: 0.32–0.34 ms median (2,976–3,096 FPS) vs opus55-qr-scan (0.55–0.58 ms), ZXing-C++ 2.2.1 (1.22–1.40 ms), and ZBar 0.23.93 (6.60 ms).
- **Suite B (opus55-qr-scan 14 QR categories, 463 images / 468 symbols)**: libneonqr v2 Balanced 97.4% (456/468) at 1.66 ms mean vs opus55-qr-scan Normal 90.4% (423/468) at 2.24 ms mean (+7.1% accuracy AND 1.35x faster, 86x faster than libneonqr v1's 142.87 ms, 0 FP). Microscopic 1.00 px/mod: 93.3% vs 0.0%.
- **Suite A Single-Frame Stress (200 extreme cases, 10 categories)**: libneonqr Robust 89.5% (179/200, 17.50 ms mean) / Balanced 76.0% (152/200, 2.41 ms mean) vs opus55-qr-scan Thorough 77.0% (8.20 ms) / Normal 76.5% (3.08 ms) vs ZXing-C++ 40.0% vs ZBar 28.0%.
- **Suite A Multi-Frame (24 extreme bursts)**: libneonqr MultiFrame 100.0% (sigma=75–99 AWGN in 2.4–3.2 ms and 1.05–1.25 px/mod sub-Nyquist + blur + noise in 3.8–8.5 ms) vs opus55-qr-scan Best-of-10 0.0% on SubNyquist vs ZXing-C++ & ZBar Best-of-10 0.0% on both.
- **ISO/IEC 18004 Compliance**: 160/160 configurations (Versions 1–40 x L/M/Q/H) verified against libqrencode; Numeric, Alphanumeric, Byte (UTF-8 / Shift-JIS), Kanji, ECI, and batch multi-QR supported.
"""
    (WEB_DIR / "llms-full.txt").write_text(llms_full, encoding="utf-8")


def main():
    for code, html_lang, og_locale, _, subdir in LANG_META:
        out_dir = WEB_DIR / subdir if subdir else WEB_DIR
        out_dir.mkdir(parents=True, exist_ok=True)
        html_str = render_page(code, html_lang, og_locale, subdir)
        (out_dir / "index.html").write_text(html_str, encoding="utf-8")
        print(f"Wrote {(out_dir / 'index.html').relative_to(WEB_DIR)} ({len(html_str)} bytes)")
    write_seo_llmo_files()
    print("Wrote robots.txt, sitemap.xml, llms.txt, llms-full.txt")


if __name__ == "__main__":
    main()
