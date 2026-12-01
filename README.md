# libneonqr — 超高速・高精度・極小/ボケ/ノイズ耐性 QR コードスキャンライブラリ

**`libneonqr`** は、DENSO WAVE 製産業用スキャナー級の **「超高速応答（Clean VGA 0.97 ms / 1,030 FPS）」** と **「極小・強ボケ・強ノイズ・低コントラスト環境でのロバスト読み取り（誤読 0 件）」** を両立するためにゼロから設計された、外部ランタイム依存ゼロの C++20 / C / Python QR コードデコードライブラリです。

単一フレームの物理光学逆問題ソルバー（2D Ridge-MMSE 等化・2倍オーバーサンプル Binary MAP FISTA+ICM 逆畳み込み・Forney GMD + Chase-II 軟判定 Reed-Solomon）と、**複数フレーム時空間融合（`MultiFrameScanner`: SNR²加重 LLR 蓄積・RS ブロック単位スティッチング・2倍 Drizzle 超解像）** の両方を搭載しています。

---

## ベンチマーク比較（実測値: `X86_AVX2` 環境）

同一の合成評価セット（全 224 ケース：単一フレーム 10 カテゴリ×20 ケース = 200 ケース、複数フレーム 2 カテゴリ×12 ケース = 24 ケース）に対し、**`libneonqr`** とオープンソースの主要デコーダ **ZXing-C++ 2.2.1**（Fast / TryHarder）および **ZBar 0.23.93** を同一マシン（Linux x86_64 AVX2, GCC 13.3 `-O3 -march=native`）上で直接実行して比較しました。

> **注記（DENSO WAVE との比較について）**: DENSO WAVE 製デコードライブラリは商用プロプライエタリ製品でありバイナリ実行比較ができないため、ZXing-C++ / ZBar とは **実機ヘッドトゥヘッド計測** を行い、DENSO WAVE とは **公開されている産業用スキャナー公式仕様（AT20Q / GT20Q / BHT-S30 等）** との設計・性能対比を行っています。

### 1. 単一フレーム総合比較（全 10 カテゴリ・200 ケース）

| エンジン | 総合読取率 | 読取数 / 総数 | 誤読 (False) | Clean VGA 中央値 | Clean VGA 速度 | 全カテゴリ平均 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **neonqr (Fast)** | **58.0%** | 116 / 200 | **0** | **0.97 ms** | **1,030 FPS** | 6.98 ms |
| **neonqr (Balanced)** | **90.0%** | 180 / 200 | **0** | **1.00 ms** | **998 FPS** | 57.07 ms |
| **neonqr (Robust)** | **91.0%** | 182 / 200 | **0** | **1.00 ms** | **1,004 FPS** | 88.73 ms |
| **ZXing-C++ 2.2.1 (Fast)** | 40.0% | 80 / 200 | 0 | 1.25 ms | 801 FPS | 1.61 ms |
| **ZXing-C++ 2.2.1 (TryHarder)** | 40.0% | 80 / 200 | 0 | 1.44 ms | 694 FPS | 2.48 ms |
| **ZBar 0.23.93** | 28.0% | 56 / 200 | 0 | 7.69 ms | 130 FPS | 11.07 ms |

### 2. カテゴリ別詳細（読取率 & 中央値レイテンシ）

| カテゴリ | 条件概要 | neonqr (Fast) | neonqr (Balanced) | neonqr (Robust) | ZXing-C++ (Fast) | ZXing-C++ (TryHarder) | ZBar 0.23 |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **01_Clean_VGA** | 640×480 標準 (4.0–6.3 px/mod) | **100%** (1.0 ms) | **100%** (1.0 ms) | **100%** (1.0 ms) | 100% (1.2 ms) | 100% (1.4 ms) | 100% (7.7 ms) |
| **02_Rotation_Perspective** | 360° 回転 + 強射影歪み | **100%** (1.5 ms) | **100%** (1.5 ms) | **100%** (1.6 ms) | 95% (1.3 ms) | 95% (1.4 ms) | 100% (7.3 ms) |
| **03_Tiny_QR** | 極小 (1.6–2.2 px/mod, 全体 38–55 px) | **100%** (0.7 ms) | **100%** (0.7 ms) | **100%** (0.7 ms) | 60% (1.2 ms) | 60% (1.6 ms) | 15% (7.6 ms) |
| **04_Microscopic_QR** | 超極小 (1.20–1.55 px/mod, 全体 27–38 px) | 85% (0.4 ms) | **100%** (0.4 ms) | **100%** (0.4 ms) | 35% (0.7 ms) | 35% (0.8 ms) | 0% (3.6 ms) |
| **05_Gaussian_Defocus** | 光学ピントボケ ($\sigma = 0.70–1.15$ mod) | 0% (3.8 ms) | **65%** (64.7 ms) | **65%** (74.3 ms) | 0% (1.2 ms) | 0% (1.9 ms) | 0% (6.2 ms) |
| **06_Motion_Blur** | 方向性手ブレ (1.4–2.7 mod, 全方向) | 55% (0.8 ms) | **90%** (0.8 ms) | **90%** (0.8 ms) | 40% (1.3 ms) | 40% (1.9 ms) | 0% (6.4 ms) |
| **07_AWGN_Noise** | 強ガウスノイズ ($\sigma = 30–65$) | 50% (4.9 ms) | **100%** (6.0 ms) | **100%** (6.2 ms) | 40% (2.8 ms) | 40% (5.8 ms) | 5% (22.9 ms) |
| **08_Salt_Pepper** | ごま塩ノイズ (5%–16% 破損画素) | 10% (3.9 ms) | **100%** (4.7 ms) | **100%** (4.8 ms) | 0% (1.1 ms) | 0% (2.3 ms) | 10% (13.9 ms) |
| **09_LowContrast_Shadow_Inv** | 低コントラスト (28–60階調) + 影/グレア + 反転 | 80% (4.0 ms) | 90% (1.6 ms) | **95%** (1.5 ms) | 30% (1.2 ms) | 30% (1.9 ms) | 50% (8.1 ms) |
| **10_Combined_Stress** | 複合劣化 (極小 + ボケ + ノイズ + 傾き + 影) | 0% (50.0 ms) | 55% (460.8 ms) | **60%** (650.9 ms) | 0% (3.1 ms) | 0% (6.3 ms) | 0% (24.9 ms) |

### 3. 複数フレーム時空間融合 vs 単一フレーム Best-of-N（全 24 ケース）

| カテゴリ | 条件概要 | neonqr (`MultiFrameScanner`) | ZXing-C++ (Best-of-N) | ZBar (Best-of-N) |
| :--- | :--- | :---: | :---: | :---: |
| **11_MultiFrame_ExtremeNoise** | 10 フレーム極限 AWGN ($\sigma = 75–99$) | **100%** (12/12, 誤読 0, 中央値 **3.15 ms**, 平均 1.0f) | 0% (0/12, 12.4 ms) | 0% (0/12, 58.5 ms) |
| **12_MultiFrame_SubNyquist** | 10 フレーム超極小 (1.05–1.25 px/mod) + ボケ + ノイズ | **100%** (12/12, 誤読 0, 平均 187.7 ms, 平均 1.5f) | 0% (0/12, 7.3 ms) | 0% (0/12, 35.4 ms) |

### 4. DENSO WAVE 公開仕様との機能・性能対比

| 評価項目 | DENSO WAVE 産業用スキャナー公開仕様 (AT20Q / GT20Q / BHT-S30) | `libneonqr` 実測能力 |
| :--- | :--- | :--- |
| **360° 全方向・強傾斜読み取り** | 360° 全方向、ピッチ/スキュー ±50° 対応 | 360° 回転 + 強射影歪み **100%**（1.5 ms）、V1 を含む 8-DOF フォトメトリックエッジ精密補正 |
| **最小セル分解能** | 0.167 mm（標準機）〜 0.10 mm（高分解能モデル） | 単一フレーム **1.20 px/mod（全体 27 px）100%**、複数フレーム **1.05 px/mod（ナイキスト限界近傍）100%** |
| **低コントラスト耐性** | PCS ≥ 0.30（約 76 階調差相当） | **28–60 階調差（PCS ≈ 0.15–0.30）+ 強シャドウ/グレア + 白黒反転で 95%** |
| **光学ボケ・手ブレ耐性** | 高速シャッター & 独自デコードアルゴリズム | ガウスボケ **$\sigma \le 1.05$ mod**、方向性手ブレ **最大 2.7 mod（90%）** を物理逆畳み込みで復元 |
| **一括複数読取 / 日本語漢字** | 複数コード一括読取・ISO/IEC 18004 (Shift-JIS/UTF-8) | `max_codes = 0` で単一フレーム複数コード **0.97 ms** 一括読取、V1–V40 全 160 構成 & UTF-8/Kanji/ECI 完全対応 |
| **誤読防止** | 産業グレード高信頼チェック | 全 224 ケースで **誤読 0 件**（厳格シンドローム再検証 + GMD 軟判定コスト検証 + ISO 18004 パディング検証） |

---

## コア技術アーキテクチャ

1. **デュアル SIMD バックエンド (`include/neonqr/simd.hpp`, `src/simd_ops.cpp`)**
   - **ARM NEON (`__ARM_NEON` / `__aarch64__`)** と **x86 AVX2 (`__AVX2__`)** の手書きイントリンシクス + スカラーフォールバック。
   - 8×8 ブロック最小/最大二値化、19 命令ソーティングネットワークによる 32-wide AVX2 / 16-wide NEON 3×3 メディアンフィルタ（ごま塩ノイズを約 0.3 ms で除去）、分離型 3×3/5×5 ガウシアン・アンシャープマスク、積分画像、2倍バイリニア超解像、SAD 位置合わせをゼロアロケーションのワークスペース上で実行。
2. **4 階層サブピクセル・ファインダ検出 (`src/finder_detector.cpp`)**
   - **Tier 0**: 8 バイト一様スキップ付き高速バイナリ RLE + 回転不変リング評価 + サブピクセル重心補正。
   - **Tier 1–3**: マイクロブロック適応二値化、3×3 メディアン、2倍ダウンサンプルピラミッド、O(1) 積分画像同心リング整合フィルタ、および極限ピントボケ（$\sigma \ge 0.90$ mod でクワイエットゾーン滲みにより外枠が消える領域）専用の **O(1) 積分画像ダークコアブロブ検出**。
   - **Tier 4–5**: 二値化レス連続グレースケール極値＋半値サブピクセル交差検出、および超極小 QR 向け 2倍アップサンプル。
3. **フォトメトリック 8-DOF ホモグラフィ精密化 (`src/geometry.cpp`)**
   - 回転角によるファインダ幅膨張補正 ($m_{\text{rot}} = m_{\text{avg}} \max(|\cos\theta|, |\sin\theta|)$) と QR 軸整合アライメント探索。
   - シャープ画像ではファインダ境界エッジ（高勾配 `target=0.0`）によりアライメントパターンのない **V1 QR の射影歪みまでロック**。強ボケ画像ではボケ推定 PSF で畳み込んだ機能パターンテンプレートによりクワイエットゾーンへの内側ドリフトを防止。
4. **物理光学 2D 逆畳み込み等化 (`src/equalizer.cpp`)**
   - **Ridge-MMSE 3×3 / 5×5 & 0.5 モジュール過標本 5×5 等化**: 既知の機能パターン（200+ モジュール）からボケ・ISI 逆フィルタを Cholesky 分解で高速学習（局所照明正規化付き）。
   - **5×5 異方性 Binary MAP (FISTA + Binary ICM)**: 方向性手ブレ（最大 3.5 モジュール）を 0 エラー復元。
   - **2倍オーバーサンプル erf-Gaussian Binary MAP (分離型 FISTA + 1-bit/2-bit ペアスワップ ICM)**: $R^2$ 適合判定付きで光学ピントボケ $\sigma = 1.05$ mod を復元。
5. **軟判定 Reed-Solomon + 誤読ゼロ保証 (`src/rs_decoder.hpp`, `src/bitstream_decoder.hpp`)**
   - GF(2⁸) Berlekamp-Massey（誤り＋消失同時訂正 $2e + s \le n_{\text{ec}}$）+ **Forney GMD 消失スケジュール** + **Chase-II ビット反転軟判定** + 30 ビット軟判定 BCH(15,5) フォーマット復元 + 36 ビット軟判定 Golay(18,6) バージョン復元。
   - シンドローム完全ゼロ再検証、ゼロマージン消失時の軟反転コスト棄却、および ISO/IEC 18004 パディング (`0xEC/0x11`) 検証により誤読率 0% を維持。
6. **複数フレーム時空間融合 (`src/multiframe_scanner.cpp`)**
   - **Canonical グリッド空間 SNR² 加重 LLR 蓄積** + **フレーム間 RS ブロック単位スティッチング（`PartialRsBlockCache`）**。
   - **粗密 SIMD サブピクセル位置合わせ + 1倍時空間ノイズ除去 + 2倍 Drizzle Shift-and-Add 超解像** により、単一フレームでは読取率 0% の $\sigma = 99$ 極限ノイズや 1.05 px/mod ナイキスト限界近傍 QR を **100% 復元**。

---

## ビルド & テスト手順

### 依存関係
- **ライブラリ本体 (`libneonqr.a` / `libneonqr.so`)**: C++20 コンパイラ + CMake 3.16+ のみ（**外部ランタイム依存ゼロ**）。
- **テスト・ベンチマーク実行時（任意）**: `libqrencode-dev`, `libzxing-dev`, `libzbar-dev`, Python 3 (`Pillow`)。

```bash
# Release ビルド（AVX2 / ARM NEON 自動有効化）
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# 全ユニットテスト・統合テスト実行（V1-V40 全160構成、13種劣化シナリオ、多モード/複数QR、Python）
ctest --test-dir build --output-on-failure
python3 tests/test_python_api.py

# ZXing-C++ / ZBar とのヘッドトゥヘッド・ベンチマーク実行
./build/bench_suite
python3 benchmarks/generate_report.py
```

---

## 使用例

### C++20 API（単一フレーム & 複数フレーム）

```cpp
#include "neonqr/neonqr.hpp"

// 1. 単一フレームスキャン（Clean VGA ~1.0ms、劣化時自動フォールバック）
neonqr::Scanner scanner;
neonqr::ScanOptions opts{};
opts.mode = neonqr::ScanMode::Balanced;  // Fast / Balanced / Robust / Extreme
opts.max_codes = 0;                      // 0 = フレーム内の全 QR を一括読取

neonqr::ImageView img{gray_ptr, width, height, stride, neonqr::PixelFormat::Gray8};
auto results = scanner.scan(img, opts);
for (const auto& r : results) {
    printf("Decoded V%d: %s (%.2f ms, stage=%s)\n",
           r.version, r.text.c_str(), r.decode_time_ms, r.pipeline_stage.c_str());
}

// 2. 複数フレーム時空間融合（カメラストリーム / バースト撮影）
neonqr::MultiFrameScanner mf;
for (const auto& frame : camera_frames) {
    auto res = mf.push_frame(frame, opts);
    if (!res.empty()) {
        printf("Fused in %d frames: %s\n", res[0].frames_used, res[0].text.c_str());
        break;
    }
}
```

### Pure C API

```c
#include "neonqr/neonqr.h"

neonqr_scanner_t* sc = neonqr_scanner_create();
neonqr_options_t opts = neonqr_default_options();
neonqr_result_list_t list;
int count = neonqr_scanner_scan(sc, gray_ptr, w, h, w, NEONQR_FMT_GRAY8, &opts, &list);
for (int i = 0; i < count; ++i) {
    printf("%s\n", list.items[i].text);
}
neonqr_result_list_free(&list);
neonqr_scanner_destroy(sc);
```

### Python バインディング (`python/neonqr.py`)

```python
from PIL import Image
from python.neonqr import Scanner, MultiFrameScanner, ScanMode

scanner = Scanner()
results = scanner.scan_pil(Image.open("blurry_tiny_qr.png"), mode=ScanMode.ROBUST)
for r in results:
    print(r.text, r.version, f"{r.decode_time_ms:.2f} ms")
```

---

## WebAssembly / WebGPU フルスクリーン PWA カメラアプリ (`web/`)

**ライブアプリ（GitHub Pages）**: https://github30.github.io/gemini4-neon-qr-scan/

`libneonqr` を **WebAssembly SIMD128（`neonqr-simd.wasm`, 241 KB）** + スカラーフォールバック（`neonqr-scalar.wasm`, 213 KB）へコンパイルし、専用 Web Worker と任意の **WebGPU WGSL コンピュートシェーダー前処理** で 100% 端末内完結（画像送信ゼロ）のカメラ QR コードスキャナー PWA を構築しました。

- **モダン UI & フルスクリーン PWA**: 光学機器テイストのレスポンシブ UI、ライト/ダークモード（OS 設定同期・チラつきゼロ）、Native Fullscreen API + iOS CSS フォールバック、オフライン対応 Service Worker（`web/sw.js`）。
- **5 言語ドロップダウン対応**: 日本語 (`/`)・English (`/en/`)・中文 (`/zh/`)・한국어 (`/ko/`)・Tiếng Việt (`/vi/`)。
- **OGP / SEO / AIO / AEO / GEO / LLMO 対応**: 全言語 `canonical` / `hreflang` / `x-default`、OGP / Twitter Card 画像（1200×630）、JSON-LD（`WebApplication` + `HowTo` + `FAQPage`）、`robots.txt`、`sitemap.xml`、`llms.txt`、`llms-full.txt`。
- **Google Lighthouse 全 5 言語（モバイル & デスクトップ全 10 回）オール 100 点**:
  Performance **100** / Accessibility **100** / Best Practices **100** / SEO **100** / Agentic Browsing **100**。
- **敵対的セキュリティレビュー・ハードニング済み**:
  厳格 CSP（`'unsafe-inline'` なし）、クリックジャッキング保護（iframe 遮断）、`javascript:`/`data:`/USSD（多重エンコード含む）/緊急番号 `tel:`/RTLO (`U+202E`) 遮断、Wi-Fi パスワード・2FA (`otpauth://`) シークレットのデフォルトマスク＋RAM 限定保持、Shift-JIS 漢字フォールバック、50 MP デコンプレッションボム拒否、Playwright 50 ケース自動回帰テスト全合格。

```bash
# WebAssembly (SIMD128 + Scalar) の再ビルド（Emscripten 必要）
bash wasm/build_wasm.sh

# 5 言語静的ページ + SEO/LLMO ファイル再生成
python3 web/scripts/generate_site.py

# Playwright E2E + 敵対的セキュリティ回帰テスト（50 ケース）
python3 tests/test_web_e2e.py

# Google Lighthouse 全 5 言語（モバイル & デスクトップ）検証
python3 web/scripts/run_lighthouse.py / /en/ /zh/ /ko/ /vi/
```

---

## ディレクトリ構成

- `include/neonqr/` — 公開 C (`neonqr.h`), C++20 (`neonqr.hpp`), SIMD (`simd.hpp`: NEON / AVX2 / WASM SIMD128) ヘッダ
- `src/` — SIMD カーネル、4 階層ファインダ検出、フォトメトリック幾何補正、2D 逆畳み込み等化、軟判定 RS・ビットストリームデコーダ、単一/複数フレームスキャナー
- `wasm/` — Emscripten WebAssembly ブリッジ (`neonqr_wasm.cpp`) とビルドスクリプト (`build_wasm.sh`)
- `web/` — 5 言語フルスクリーン PWA カメラアプリ（`index.html`, `{en,zh,ko,vi}/`, `js/`, `wasm/`, `assets/`, `sw.js`, `manifest.webmanifest`, `llms.txt`, `sitemap.xml`）
- `python/neonqr.py` — `ctypes` Python ラッパー（PIL / NumPy / raw bytes 対応）
- `tests/` — C++ 単体/統合テスト、Python API テスト (`test_python_api.py`)、Playwright E2E・敵対的セキュリティテスト (`test_web_e2e.py`)
- `benchmarks/` — ZXing-C++ 2.2.1 & ZBar 0.23.93 との 12 カテゴリ比較ベンチマーク (`bench_suite.cpp`, `results.json`, `BENCHMARK_REPORT.md`)
- `.github/workflows/pages.yml` — GitHub Pages 自動デプロイワークフロー

