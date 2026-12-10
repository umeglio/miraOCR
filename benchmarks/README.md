# Benchmark snapshots

These are measured outputs for `miraOCR.cpp` SHA-256 `8B229F25C1E16A295C605F41F2F0381C8AE3FC1E9497661431A2B0C9E30CFC51`. The ZXing comparator was kept outside the miraOCR library and used ZXing-C++ 3.2.0, commit `f66b8ab4909e2ce33a1dc68add372e8d2ef99007`. These CSVs are data, not linked dependencies.

| File | Contents |
| --- | --- |
| `native_8b229f.csv` | miraOCR C++ in-memory frame benchmark |
| `predictive_video_8b229f.csv` | 120 distinct video frames over eight rounds |
| `qr_decode_8b229f.txt` | QR payload decoder on sampled module matrices |
| `zxing_default_8b229f.csv`, `zxing_fullres_8b229f.csv` | Shared Gray8 synthetic scenarios, 200 samples after 30 warmup |
| `zxing_photos_default_8b229f.csv`, `zxing_photos_thorough_8b229f.csv` | Fifteen sample photographs, 29 mode comparisons; decoded payload text omitted from the published copies |
| `differential_8b229f.csv` | Deterministic 1,024-case differential test, seed `0x5eed1234` |

See [BENCHMARK.md](../BENCHMARK.md) and [CONFRONTO_ZXING.md](../CONFRONTO_ZXING.md) for methods, results, and limitations. The measured 4× target was not reached on every scenario.
