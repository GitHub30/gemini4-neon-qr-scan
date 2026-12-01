# libneonqr Benchmark Report (`X86_AVX2`)

## Overall Single-Frame Summary (200 cases across 10 categories)

| Engine | Overall Accuracy | Decoded / Total | False Decodes | Clean VGA Median (ms) | Clean VGA FPS | All-Category Mean (ms) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **neonqr (Fast)** | **49.0%** | 98/200 | 0 | 0.37 ms | 2681 FPS | 1.53 ms |
| **neonqr (Balanced)** | **76.0%** | 152/200 | 0 | 0.34 ms | 2976 FPS | 2.41 ms |
| **neonqr (Robust)** | **89.5%** | 179/200 | 0 | 0.32 ms | 3096 FPS | 17.50 ms |
| **ZXing-C++ (Fast)** | **40.0%** | 80/200 | 0 | 1.22 ms | 821 FPS | 1.37 ms |
| **ZXing-C++ (TryHarder)** | **40.0%** | 80/200 | 0 | 1.40 ms | 715 FPS | 2.18 ms |
| **ZBar 0.23** | **28.0%** | 56/200 | 0 | 6.60 ms | 152 FPS | 9.80 ms |

## Per-Category Single-Frame Breakdown

| Category | neonqr (Fast) | neonqr (Balanced) | neonqr (Robust) | ZXing-C++ (Fast) | ZXing-C++ (TryHarder) | ZBar 0.23 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **01_Clean_VGA** | 100% (0.4ms) | 100% (0.3ms) | 100% (0.3ms) | 100% (1.2ms) | 100% (1.4ms) | 100% (6.6ms) |
| **02_Rotation_Perspective** | 5% (1.0ms) | 100% (0.8ms) | 100% (1.0ms) | 95% (1.2ms) | 95% (1.3ms) | 100% (6.7ms) |
| **03_Tiny_QR** | 100% (0.3ms) | 100% (0.3ms) | 100% (0.3ms) | 60% (1.1ms) | 60% (1.4ms) | 15% (6.5ms) |
| **04_Microscopic_QR** | 85% (0.2ms) | 95% (0.2ms) | 100% (0.2ms) | 35% (0.7ms) | 35% (0.7ms) | 0% (3.2ms) |
| **05_Gaussian_Defocus** | 0% (0.8ms) | 10% (2.8ms) | 80% (15.4ms) | 0% (1.0ms) | 0% (1.7ms) | 0% (5.6ms) |
| **06_Motion_Blur** | 55% (0.4ms) | 60% (0.4ms) | 80% (0.3ms) | 40% (1.1ms) | 40% (1.6ms) | 0% (5.6ms) |
| **07_AWGN_Noise** | 60% (1.3ms) | 100% (0.6ms) | 100% (0.6ms) | 40% (2.6ms) | 40% (5.0ms) | 5% (20.6ms) |
| **08_Salt_Pepper** | 10% (1.0ms) | 100% (0.9ms) | 100% (1.0ms) | 0% (1.0ms) | 0% (2.1ms) | 10% (12.4ms) |
| **09_LowContrast_Shadow_Inv** | 75% (0.4ms) | 90% (0.3ms) | 95% (0.3ms) | 30% (1.0ms) | 30% (1.6ms) | 50% (7.2ms) |
| **10_Combined_Stress** | 0% (9.3ms) | 5% (13.2ms) | 40% (132.6ms) | 0% (2.8ms) | 0% (5.6ms) | 0% (22.4ms) |

## Multi-Frame Temporal Fusion vs Best-of-N Single-Frame

| Category | neonqr (MultiFrame) | ZXing-C++ (Best-of-N) | ZBar (Best-of-N) |
| :--- | :---: | :---: | :---: |
| **11_MultiFrame_ExtremeNoise** | 100% (2.4ms, 1.0f) | 0% (11.1ms) | 0% (51.6ms) |
| **12_MultiFrame_SubNyquist** | 100% (8.5ms, 1.1f) | 0% (6.9ms) | 0% (32.6ms) |
