# libneonqr Benchmark Report (`X86_AVX2`)

## Overall Single-Frame Summary (200 cases across 10 categories)

| Engine | Overall Accuracy | Decoded / Total | False Decodes | Clean VGA Median (ms) | Clean VGA FPS | All-Category Mean (ms) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **neonqr (Fast)** | **58.0%** | 116/200 | 0 | 0.97 ms | 1030 FPS | 6.98 ms |
| **neonqr (Balanced)** | **90.0%** | 180/200 | 0 | 1.00 ms | 998 FPS | 57.07 ms |
| **neonqr (Robust)** | **91.0%** | 182/200 | 0 | 1.00 ms | 1004 FPS | 88.73 ms |
| **ZXing-C++ (Fast)** | **40.0%** | 80/200 | 0 | 1.25 ms | 801 FPS | 1.61 ms |
| **ZXing-C++ (TryHarder)** | **40.0%** | 80/200 | 0 | 1.44 ms | 694 FPS | 2.48 ms |
| **ZBar 0.23** | **28.0%** | 56/200 | 0 | 7.69 ms | 130 FPS | 11.07 ms |

## Per-Category Single-Frame Breakdown

| Category | neonqr (Fast) | neonqr (Balanced) | neonqr (Robust) | ZXing-C++ (Fast) | ZXing-C++ (TryHarder) | ZBar 0.23 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **01_Clean_VGA** | 100% (1.0ms) | 100% (1.0ms) | 100% (1.0ms) | 100% (1.2ms) | 100% (1.4ms) | 100% (7.7ms) |
| **02_Rotation_Perspective** | 100% (1.5ms) | 100% (1.5ms) | 100% (1.6ms) | 95% (1.3ms) | 95% (1.4ms) | 100% (7.3ms) |
| **03_Tiny_QR** | 100% (0.7ms) | 100% (0.7ms) | 100% (0.7ms) | 60% (1.2ms) | 60% (1.6ms) | 15% (7.6ms) |
| **04_Microscopic_QR** | 85% (0.4ms) | 100% (0.4ms) | 100% (0.4ms) | 35% (0.7ms) | 35% (0.8ms) | 0% (3.6ms) |
| **05_Gaussian_Defocus** | 0% (3.8ms) | 65% (64.7ms) | 65% (74.3ms) | 0% (1.2ms) | 0% (1.9ms) | 0% (6.2ms) |
| **06_Motion_Blur** | 55% (0.8ms) | 90% (0.8ms) | 90% (0.8ms) | 40% (1.3ms) | 40% (1.9ms) | 0% (6.4ms) |
| **07_AWGN_Noise** | 50% (4.9ms) | 100% (6.0ms) | 100% (6.2ms) | 40% (2.8ms) | 40% (5.8ms) | 5% (22.9ms) |
| **08_Salt_Pepper** | 10% (3.9ms) | 100% (4.7ms) | 100% (4.8ms) | 0% (1.1ms) | 0% (2.3ms) | 10% (13.9ms) |
| **09_LowContrast_Shadow_Inv** | 80% (4.0ms) | 90% (1.6ms) | 95% (1.5ms) | 30% (1.2ms) | 30% (1.9ms) | 50% (8.1ms) |
| **10_Combined_Stress** | 0% (50.0ms) | 55% (460.8ms) | 60% (650.9ms) | 0% (3.1ms) | 0% (6.3ms) | 0% (24.9ms) |

## Multi-Frame Temporal Fusion vs Best-of-N Single-Frame

| Category | neonqr (MultiFrame) | ZXing-C++ (Best-of-N) | ZBar (Best-of-N) |
| :--- | :---: | :---: | :---: |
| **11_MultiFrame_ExtremeNoise** | 100% (6.3ms, 1.0f) | 0% (12.4ms) | 0% (58.5ms) |
| **12_MultiFrame_SubNyquist** | 100% (187.7ms, 1.5f) | 0% (7.3ms) | 0% (35.4ms) |
