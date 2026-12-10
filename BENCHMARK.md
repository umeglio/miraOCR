# Benchmark miraOCR

Sorgente misurato: SHA-256 `8B229F25C1E16A295C605F41F2F0381C8AE3FC1E9497661431A2B0C9E30CFC51`. Host: 2× Intel Xeon E5-2643 v2, GCC MinGW 15.2, build Release `-O3 -DNDEBUG`. I frame Gray8 sono già in memoria: i tempi non comprendono camera, HTTP, HTML, disegno o codifica video. Il confronto con ZXing è in [CONFRONTO_ZXING.md](CONFRONTO_ZXING.md).

## Scansione C++ su frame statici

`tools/benchmark.cpp` usa immagini sintetiche deterministiche, 20 warmup e 100 misure con `steady_clock`; verifica il numero minimo di codici attesi. I [dati completi](benchmarks/native_8b229f.csv) contengono minimo, p50, p95, media e checksum.

| Caso | Modalità | Codici | p50 ms | p95 ms |
| --- | --- | ---: | ---: | ---: |
| EAN-13, ROI 512×192 | singolo | 1 | 0,009 | 0,009 |
| QR, ROI 256×256 | singolo | 1 | 0,034 | 0,037 |
| Quattro codici, 640×360 | AR, scansione completa | 4 | 1,067 | 1,916 |
| Cinque codici, 1280×720 | AR, scansione completa | 5 | 4,023 | 5,992 |
| Vuoto, 640×360 | AR | 0 | 0,101 | 0,115 |
| Vuoto, 1280×720 | AR | 0 | 0,284 | 0,302 |

Il file separa anche `linear_core`, `qr_detect_core` e `qr_decode_core`; questi tempi interni non si sommano sempre, perché i decoder lineare e QR possono lavorare in parallelo. La misura del decoder QR puro su matrici già campionate dà p50 di **3,543 µs** (v1-M, 21×21), **47,170 µs** (v10-Q, 57×57) e **588,982 µs** (v40-H, 177×177), cinque round ciascuno; [log](benchmarks/qr_decode_8b229f.txt). La ricerca del QR nel frame è esclusa da questi valori.

## Video con predizione

Il [benchmark video](benchmarks/predictive_video_8b229f.csv) usa 120 frame **distinti** Gray8 1280×720 per otto round, alternando l'ordine dei due percorsi. Un Code 128 entra al frame 40 e il QR scompare al frame 80. `PredictiveArSession::detections` coincide con la scansione completa corrente in **960/960** frame; il nuovo Code 128 è rilevato al frame 40. La sessione predittiva esegue **208 scansioni complete e 752 scansioni ROI**. Le tracce persistenti per l'overlay non sono contate come letture correnti.

| Percorso | p50 ms | p95 ms | media ms |
| --- | ---: | ---: | ---: |
| `ArSession`, scansione piena ogni frame | 2,836 | 6,356 | 3,944 |
| `PredictiveArSession` | 1,109 | 4,680 | 1,642 |

Su questa sequenza la predizione riduce p50 di **2,56×** e la media di **2,40×**; il p95 migliora di circa **1,36×** perché alcuni frame richiedono comunque una scansione completa. È un confronto interno a miraOCR, separato dal benchmark statico ZXing. Non dimostra 4× su ogni frame video.

## Riproduzione

Aprire un terminale nella cartella di miraOCR. Se mancano compilatore C++17, CMake o Ninja, eseguire prima lo script per il proprio sistema descritto in [README.md](README.md).

```powershell
# Windows, PowerShell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure
.\build\miraocr_benchmark.exe --samples=100 --warmup=20 > .\build\benchmark_final.csv
.\build\miraocr_qr_decode_benchmark.exe > .\build\qr_decode_benchmark_final.txt
.\build\miraocr_predictive_video_benchmark.exe --rounds=8 --warmup=2 > .\build\predictive_video_benchmark_final.csv
```

```sh
# Linux o macOS
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure
./build/miraocr_benchmark --samples=100 --warmup=20 > ./build/benchmark_final.csv
./build/miraocr_qr_decode_benchmark > ./build/qr_decode_benchmark_final.txt
./build/miraocr_predictive_video_benchmark --rounds=8 --warmup=2 > ./build/predictive_video_benchmark_final.csv
```

Il confronto esterno con ZXing usa 21 scenari e 200 misure per caso; la sua metodologia e i casi non superati sono documentati in [CONFRONTO_ZXING.md](CONFRONTO_ZXING.md). Prestazioni e qualità cambiano con CPU, risoluzione, contrasto, prospettiva e carico del sistema.

