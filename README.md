# libneonqr v2 — 超高速・高精度・極小/ボケ/ノイズ耐性 QR コードスキャンライブラリ

**`libneonqr v2`** は、DENSO WAVE 製産業用スキャナー級の **「超高速応答（Clean VGA 0.32–0.34 ms / 2,976–3,096 FPS）」** と **「極小・強ボケ・強ノイズ・曲面・低コントラスト環境でのロバスト読み取り（誤読 0 件）」** を両立するためにゼロから設計された、外部ランタイム依存ゼロの C++20 / C / Python / WebAssembly QR コードデコードライブラリです。

`opus55-qr-scan`（[Qiita 記事](https://qiita.com/yangon/items/25584d343d0345b95dbb)）の全 14 QR カテゴリベンチマークにおいて、**認識率 `97.4%` vs `90.4%`（`+7.1%` / `+33` シンボル）・平均速度 `1.66 ms` vs `2.24 ms`（`1.35×` 高速、v1 比 `86×` 高速化）・誤読 `0` 件** と、**精度・速度の両面で `opus55-qr-scan` を上回る性能**を同一 CPU・同一コンパイラフラグ（`-O3 -march=native`）上で実測達成しています。

単一フレームの物理光学逆問題ソルバー（2D Ridge-MMSE 等化・分離型 2倍オーバーサンプル Binary MAP FISTA+ICM 逆畳み込み・Forney GMD + 選択的 Chase-II 軟判定 Reed-Solomon）と、**複数フレーム時空間融合（`MultiFrameScanner`: SNR²加重 LLR 蓄積・RS ブロック単位スティッチング・2倍 Drizzle 超解像）** の両方を搭載しています。

---

## ベンチマーク比較（実測値: `X86_AVX2`, GCC 13.3 `-O3 -march=native`）

### 1. Suite B: `opus55-qr-scan` 全 14 QR カテゴリ直接比較（463 画像 / 468 シンボル, `seed=2026, scale=0.25`）

同一生成画像・同一マシン上で `libneonqr.so` (`Balanced`) と `opus55-qr-scan` (`libqrscan.so`, `QRSCAN_NATIVE=ON`, `Normal`, `formats=QR`) を直接 C API (`ctypes`) で画像ごとに交互実行して計測しました。

| カテゴリ | `libneonqr v2 (Balanced)` | `opus55-qr-scan (Normal)` | 認識率差 | 速度比 |
| :--- | :---: | :---: | :---: | :---: |
| **module_size** (1.00–3.00 px/mod) | **98.3%** (2.35 ms) | 81.7% (1.38 ms) | **+16.7%** | 0.59× |
| ↳ *1.00 px/mod（ナイキスト限界）* | **93.3%** (14/15) | 0.0% (0/15) | **+93.3%** | — |
| ↳ *1.10 px/mod* | **93.3%** (14/15) | 66.7% (10/15) | **+26.7%** | — |
| ↳ *1.25 px/mod* | **100.0%** (15/15) | 86.7% (13/15) | **+13.3%** | — |
| **blur** | **100.0%** (**0.91 ms**) | 88.0% (1.13 ms) | **+12.0%** | **1.24×** |
| **contrast** | **95.0%** (1.51 ms) | 90.0% (1.29 ms) | **+5.0%** | 0.86× |
| **damage** | **83.3%** (**2.44 ms**) | 73.3% (3.14 ms) | **+10.0%** | **1.29×** |
| **noise** | **100.0%** (**1.12 ms**) | 100.0% (2.83 ms) | ±0.0% | **2.54×** |
| **lighting** | **100.0%** (**0.57 ms**) | 100.0% (0.77 ms) | ±0.0% | **1.37×** |
| **jpeg** | **100.0%** (**0.47 ms**) | 100.0% (0.66 ms) | ±0.0% | **1.39×** |
| **high_version** (V10–V40) | **100.0%** (**2.65 ms**) | 100.0% (4.70 ms) | ±0.0% | **1.77×** |
| **hd_frame** (1080p) | **100.0%** (**2.45 ms**) | 100.0% (2.49 ms) | ±0.0% | **1.01×** |
| **perspective** | 97.5% (**0.76 ms**) | **100.0%** (0.78 ms) | -2.5% | **1.03×** |
| **curved** (曲面歪み) | **93.3%** (**2.12 ms**) | 83.3% (11.00 ms) | **+10.0%** | **5.19×** |
| **multi** (複数 QR 一括) | **100.0%** (**2.08 ms**) | 100.0% (3.97 ms) | ±0.0% | **1.91×** |
| **polarity** (白黒反転) | **100.0%** (**0.65 ms**) | 100.0% (1.02 ms) | ±0.0% | **1.57×** |
| **negative** (QR なし・誤読検証) | **FP=0** (3.14 ms) | **FP=0** (1.89 ms) | FP=0 | 0.60× |
| **TOTAL (463 枚 / 468 シンボル)** | **97.4% (456/468) / 1.66 ms** | 90.4% (423/468) / 2.24 ms | **+7.1%** | **1.35× 高速** |

> **v1 → v2 進化**: Suite B 平均処理時間は **`142.87 ms → 1.66 ms`（86× 高速化）**、認識率は **`92.5% → 97.4%`（+4.9%）** に同時向上。全 14 カテゴリ中 **11 カテゴリで速度勝利**（曲面 5.19×、ノイズ 2.54×、複数 QR 1.91×）、全 13 ポジティブカテゴリ中 **12 カテゴリで精度勝利または 100% 引き分け**、誤読 0 件。

### 2. Suite A: 極限劣化単一フレーム総合比較（全 10 カテゴリ・200 ケース）

同一の極限劣化評価セット（全 224 ケース：単一フレーム 200 + 複数フレーム 24）に対し、**`libneonqr v2`**・**`opus55-qr-scan`**・**ZXing-C++ 2.2.1**・**ZBar 0.23.93** を同一マシン上で実測比較しました。

> **注記（DENSO WAVE との比較について）**: DENSO WAVE 製デコードライブラリは商用プロプライエタリ製品でありバイナリ実行比較ができないため、`opus55-qr-scan` / ZXing-C++ / ZBar とは **実機ヘッドトゥヘッド計測** を行い、DENSO WAVE とは **公開されている産業用スキャナー公式仕様（AT20Q / GT20Q / BHT-S30 等）** との設計・性能対比を行っています。

| エンジン | 総合読取率 | 読取数 / 総数 | 誤読 (False) | Clean VGA 中央値 | Clean VGA 速度 | 全カテゴリ平均 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **neonqr v2 (Fast)** | 49.0% | 98 / 200 | **0** | **0.37 ms** | **2,681 FPS** | **1.53 ms** |
| **neonqr v2 (Balanced)** | **76.0%** | 152 / 200 | **0** | **0.34 ms** | **2,976 FPS** | **2.41 ms** |
| **neonqr v2 (Robust)** | **89.5%** | **179 / 200** | **0** | **0.32 ms** | **3,096 FPS** | 17.50 ms |
| **opus55-qr-scan (Normal)** | 76.5% | 153 / 200 | 0 | 0.58 ms | 1,724 FPS | 3.08 ms |
| **opus55-qr-scan (Thorough)** | 77.0% | 154 / 200 | 0 | 0.55 ms | 1,818 FPS | 8.20 ms |
| **ZXing-C++ 2.2.1 (Fast)** | 40.0% | 80 / 200 | 0 | 1.22 ms | 821 FPS | 1.37 ms |
| **ZXing-C++ 2.2.1 (TryHarder)** | 40.0% | 80 / 200 | 0 | 1.40 ms | 715 FPS | 2.18 ms |
| **ZBar 0.23.93** | 28.0% | 56 / 200 | 0 | 6.60 ms | 152 FPS | 9.80 ms |

### 3. Suite A カテゴリ別詳細（読取率 & 中央値レイテンシ）

| カテゴリ | 条件概要 | neonqr v2 (Bal) | neonqr v2 (Rob) | opus55 (Norm) | opus55 (Thor) | ZXing-C++ (TryHarder) | ZBar 0.23 |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **01_Clean_VGA** | 640×480 標準 (4.0–6.3 px/mod) | **100%** (0.34 ms) | **100%** (**0.32 ms**) | 100% (0.58 ms) | 100% (0.55 ms) | 100% (1.40 ms) | 100% (6.60 ms) |
| **02_Rotation_Perspective** | 360° 回転 + 強射影歪み | **100%** (0.8 ms) | **100%** (1.0 ms) | 100% (0.47 ms) | 100% (0.46 ms) | 95% (1.3 ms) | 100% (6.7 ms) |
| **03_Tiny_QR** | 極小 (1.6–2.2 px/mod, 全体 38–55 px) | **100%** (0.3 ms) | **100%** (**0.3 ms**) | 100% (0.42 ms) | 100% (0.42 ms) | 60% (1.4 ms) | 15% (6.5 ms) |
| **04_Microscopic_QR** | 超極小 (1.20–1.55 px/mod, 全体 27–38 px) | 95% (0.26 ms) | **100%** (**0.20 ms**) | 95% (0.33 ms) | 95% (0.31 ms) | 35% (0.7 ms) | 0% (3.2 ms) |
| **05_Gaussian_Defocus** | 光学ピントボケ ($\sigma = 0.70–1.15$ mod) | 10% (2.8 ms) | **80%** (15.4 ms) | 0% (0.47 ms) | 0% (1.06 ms) | 0% (1.7 ms) | 0% (5.6 ms) |
| **06_Motion_Blur** | 方向性手ブレ (1.4–2.7 mod, 全方向) | 60% (**0.35 ms**) | **80%** (**0.37 ms**) | 60% (0.63 ms) | 60% (0.75 ms) | 40% (1.6 ms) | 0% (5.6 ms) |
| **07_AWGN_Noise** | 強ガウスノイズ ($\sigma = 30–65$) | **100%** (**0.57 ms**) | **100%** (**0.53 ms**) | 100% (1.41 ms) | 100% (1.41 ms) | 40% (5.0 ms) | 5% (20.6 ms) |
| **08_Salt_Pepper** | ごま塩ノイズ (5%–16% 破損画素) | **100%** (**0.99 ms**) | **100%** (**0.99 ms**) | 100% (2.79 ms) | 100% (4.31 ms) | 0% (2.1 ms) | 10% (12.4 ms) |
| **09_LowContrast_Shadow_Inv** | 低コントラスト (28–60階調) + 影/グレア + 反転 | 90% (**0.3 ms**) | 95% (**0.3 ms**) | **100%** (0.55 ms) | **100%** (0.49 ms) | 30% (1.6 ms) | 50% (7.2 ms) |
| **10_Combined_Stress** | 複合劣化 (極小 + ボケ + ノイズ + 傾き + 影) | 5% (12.9 ms) | **40%** (132.6 ms) | 10% (24.5 ms) | 15% (75.7 ms) | 0% (5.6 ms) | 0% (22.4 ms) |

### 4. 複数フレーム時空間融合 vs 単一フレーム Best-of-10（全 24 ケース）

| カテゴリ | 条件概要 | neonqr v2 (`MultiFrameScanner`) | opus55 (Best-of-10) | ZXing-C++ (Best-of-10) | ZBar (Best-of-10) |
| :--- | :--- | :---: | :---: | :---: | :---: |
| **11_MultiFrame_ExtremeNoise** | 10 フレーム極限 AWGN ($\sigma = 75–99$) | **100%** (12/12, 誤読 0, **2.4–3.2 ms**, 1.0f) | 100% (0.60 ms) | 0% (11.1 ms) | 0% (51.6 ms) |
| **12_MultiFrame_SubNyquist** | 10 フレーム超極小 (1.05–1.25 px/mod) + ボケ + ノイズ | **100%** (12/12, 誤読 0, **3.8–8.5 ms**, 1.1–1.4f) | **0%** (4.35–18.99 ms) | 0% (6.9 ms) | 0% (32.6 ms) |

### 5. DENSO WAVE 公開仕様との機能・性能対比

| 評価項目 | DENSO WAVE 産業用スキャナー公開仕様 (AT20Q / GT20Q / BHT-S30) | `libneonqr v2` 実測能力 |
| :--- | :--- | :--- |
| **360° 全方向・強傾斜読み取り** | 360° 全方向、ピッチ/スキュー ±50° 対応 | 360° 回転 + 強射影歪み **100%**（0.8 ms）、Clean VGA **0.32–0.34 ms（2,976–3,096 FPS）** |
| **最小セル分解能** | 0.167 mm（標準機）〜 0.10 mm（高分解能モデル） | 単一フレーム **1.00 px/mod 93.3% / 1.25 px/mod 100%**、複数フレーム **1.05 px/mod 100%（3.8 ms）** |
| **低コントラスト耐性** | PCS ≥ 0.30（約 76 階調差相当） | **28–60 階調差（PCS ≈ 0.15–0.30）+ 強シャドウ/グレア + 白黒反転で 95%（0.3 ms）** |
| **光学ボケ・手ブレ・曲面耐性** | 高速シャッター & 独自デコードアルゴリズム | ガウスボケ **$\sigma \le 1.05$ mod（80%）**・方向性手ブレ **最大 2.7 mod（80%）**・曲面 **93.3%（2.12 ms）** |
| **一括複数読取 / 日本語漢字** | 複数コード一括読取・ISO/IEC 18004 (Shift-JIS/UTF-8) | `max_codes = 0` で複数 QR 一括読取 **100%（2.08 ms）**、V1–V40 全 160 構成 & UTF-8/Shift-JIS/Kanji/ECI 完全対応 |
| **誤読防止** | 産業グレード高信頼チェック | Suite A / Suite B 全 687 ケースで **誤読 0 件**（厳格シンドローム再検証 + GMD 軟判定コスト検証 + ISO 18004 パディング検証） |

---

## コア技術アーキテクチャ（v2 ブレークスルー）

1. **融合 SIMD バックエンド (`include/neonqr/simd.hpp`, `src/simd_ops.cpp`)**
   - **ARM NEON (`__ARM_NEON` / `__aarch64__`)**・**x86 AVX2 (`__AVX2__`)**・**WebAssembly SIMD128 (`<wasm_simd128.h>`)** の手書きイントリンシクス + スカラーフォールバック。
   - **単一ロード融合 8×8 ブロック min/max + L1 キャッシュ行方向二値化 (`binarize_block_minmax_cached`)**、19 命令ソーティングネットワーク 3×3 メディアン、分離型 3×3/5×5 ガウシアン、積分画像、ROI 限定 2×/3× 超解像をゼロアロケーションのワークスペース上で実行。
2. **ゼロコピー・ビットマスク RLE 4 階層ファインダ検出 (`src/finder_detector.cpp`)**
   - **単一ロード AVX2/SSE/WASM128 ビットマスク RLE (`scan_row_runs_simd`)** + ゼロアロケーション平坦空間ハッシュグリッド。
   - **ゼロコピー白黒反転走査 (`invert_bin`)**: キャッシュ済み二値バッファのパリティを反転するだけで白黒反転 QR を再二値化ゼロで検出（反転カテゴリ 0.65 ms）。
   - **AWGN 半解像度 3×3 ガウシアン短絡**（ノイズ 1.12 ms）、**O(1) 積分画像リング（遅延リング検証）**・**ダークコアブロブ検出**、連続グレースケール極値、および ROI 限定 2×/3× 極小アップサンプル。
3. **二段階（`FastOnly` / `HeavyOnly`）フォトメトリック幾何補正 (`src/geometry.cpp`, `src/qr_decoder.cpp`)**
   - 正確な $1/m$ 射影右下シード・0.5 µs タイミングパターン事前ゲート（`ver >= 5` の誤トリプレットを 60× 高速棄却）・強フォーマット時のミラー転置スキップ・Stage 2 初回バージョン確証早期終了。
   - 回転角によるファインダ幅膨張補正 ($m_{\text{rot}} = m_{\text{avg}} \max(|\cos\theta|, |\sin\theta|)$) と 8-DOF フォトメトリックエッジ精密化、さらにクロスティア失敗キャッシュ (`failed_heavy`) による重複重処理の完全排除。
4. **物理光学 2D 逆畳み込み等化 (`src/equalizer.cpp`)**
   - **Ridge-MMSE 3×3 / 5×5 & 0.5 モジュール過標本等化**（極小 QR は `eq3` → `binary_map_gauss2x` へ直行短絡）。
   - **早期終了 5×5 異方性 Binary MAP (FISTA + ICM)**: 方向性手ブレ（最大 3.5 モジュール）を高速復元。
   - **分離型 $O(14)$ 初期残差 + 分岐レス 1D 重み ICM の 2倍オーバーサンプル erf-Gaussian Binary MAP**: 強光学ピントボケ $\sigma = 1.05$ mod を 80% / 15.4 ms で復元。
5. **選択的軟判定 Reed-Solomon + 誤読ゼロ保証 (`src/rs_decoder.hpp`, `src/bitstream_decoder.hpp`)**
   - GF(2⁸) Berlekamp-Massey（誤り＋消失同時訂正 $2e + s \le n_{\text{ec}}$）+ **Forney GMD 消失スケジュール** + **仮説別選択的 Chase-II ビット反転** + 30 ビット軟判定 BCH(15,5) + 36 ビット軟判定 Golay(18,6)。
   - シンドローム完全ゼロ再検証、ゼロマージン消失時の軟反転コスト棄却、ISO/IEC 18004 パディング (`0xEC/0x11`) 検証により誤読率 0% を厳格維持。
6. **複数フレーム時空間融合 (`src/multiframe_scanner.cpp`)**
   - **Canonical グリッド空間 SNR² 加重 LLR 蓄積** + **フレーム間 RS ブロック単位スティッチング（`PartialRsBlockCache`）**。
   - **粗密 SIMD サブピクセル位置合わせ + 1倍時空間ノイズ除去 + 2倍 Drizzle Shift-and-Add 超解像** により、単一フレームでは読取不能な 1.05–1.25 px/mod ナイキスト限界近傍 + ボケ + ノイズ QR を **100%（3.8–8.5 ms）** 復元。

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

// 1. 単一フレームスキャン（Clean VGA ~0.34ms、劣化時自動フォールバック）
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

`libneonqr v2` を **WebAssembly SIMD128（`neonqr-simd.wasm`, 332 KB）** + スカラーフォールバック（`neonqr-scalar.wasm`, 295 KB）へコンパイルし、専用 Web Worker と任意の **WebGPU WGSL コンピュートシェーダー前処理** で 100% 端末内完結（画像送信ゼロ）のカメラ QR コードスキャナー PWA を構築しました。

- **高解像度カメラ（4K UHD / Full HD）・低ノイズハイブリッドズーム・スマート自動フォーカス**: 4K (`3840×2160`) → 1440p → 1080p をフレームレート制約なし（ビニング回避）で高精細取得し、`requestVideoFrameCallback` + `createImageBitmap` → Worker `OffscreenCanvas`（`alpha: false`）でメインスレッド無停止かつフルネイティブ解像度（最大 2560px / 4MP）でデコード。デジタル増幅ノイズなしで切り出す **HDクロップズーム（デフォルト）** と **光学/HW ズーム** のワンタップ切替・ピンチズームに加え、Worker 側ラプラシアン鮮鋭度監視による **スマート自動フォーカス（`AF` トグル・ボケ/ズーム後オートリフォーカス・5 点 CDAF フォーカス距離スイープ・タップフォーカス＆光学フォーカスリング）** に対応。
- **モダン UI & フルスクリーン PWA**: 光学機器テイストのレスポンシブ UI、ライト/ダークモード（OS 設定同期・チラつきゼロ）、Native Fullscreen API + iOS CSS フォールバック、オフライン対応 Service Worker（`web/sw.js`）。
- **5 言語ドロップダウン対応**: 日本語 (`/`)・English (`/en/`)・中文 (`/zh/`)・한국어 (`/ko/`)・Tiếng Việt (`/vi/`)。
- **OGP / SEO / AIO / AEO / GEO / LLMO 対応**: 全言語 `canonical` / `hreflang` / `x-default`、OGP / Twitter Card 画像（1200×630）、JSON-LD（`WebApplication` + `HowTo` + `FAQPage`）、`robots.txt`、`sitemap.xml`、`llms.txt`、`llms-full.txt`。
- **Google Lighthouse 全 5 言語（モバイル & デスクトップ全 10 回）オール 100 点**:
  Performance **100** / Accessibility **100** / Best Practices **100** / SEO **100** / Agentic Browsing **100**（厳格 SHA-256 ハッシュ CSP 下でクリティカル CSS・テーマ初期化をゼロブロック化）。
- **敵対的セキュリティレビュー・ハードニング済み**:
  厳格 CSP（`'unsafe-inline'` なし、SHA-256 ハッシュ許可のみ）、クリックジャッキング保護（iframe 遮断）、`javascript:`/`data:`/USSD（多重エンコード含む）/緊急番号 `tel:`/RTLO (`U+202E`) 遮断、Wi-Fi パスワード・2FA (`otpauth://`) シークレットのデフォルトマスク＋RAM 限定保持、Shift-JIS 漢字フォールバック、50 MP デコンプレッションボム拒否、Playwright 68 ケース自動回帰テスト全合格。

```bash
# WebAssembly (SIMD128 + Scalar) の再ビルド（Emscripten 必要）
bash wasm/build_wasm.sh

# 5 言語静的ページ + SEO/LLMO ファイル再生成
python3 web/scripts/generate_site.py

# Playwright E2E + 敵対的セキュリティ + 高解像度カメラ & AF 回帰テスト（68 ケース）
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

