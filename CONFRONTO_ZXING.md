# miraOCR a confronto con ZXing-C++

Sorgente miraOCR misurato: SHA-256 `8B229F25C1E16A295C605F41F2F0381C8AE3FC1E9497661431A2B0C9E30CFC51`. ZXing-C++ [v3.2.0](https://github.com/zxing-cpp/zxing-cpp/releases/tag/v3.2.0), commit `f66b8ab4909e2ce33a1dc68add372e8d2ef99007`, è compilato **solo** nel progetto di confronto opzionale. I link ai CSV suppongono che la cartella `miraOCR_comparison_20261209` sia accanto alla cartella miraOCR; entrambe possono essere spostate insieme. miraOCR si compila anche senza il confronto e non include né collega ZXing.

## Esito del gate 4×

Sul set statico di **21 scenari comparabili**, entrambi i motori restituiscono esattamente i codici previsti in **200/200 chiamate per scenario**. Contro il profilo ZXing più rapido fra `default` e `fullres` in ciascuno scenario, miraOCR raggiunge almeno 4× in **19/21 scenari al p50** e **17/21 al p95**. Il requisito di 4× su tutti i casi **non è raggiunto**.

| Scenario, modalità multipla | miraOCR p50 ms | ZXing fullres p50 ms | Rapporto gate p50 / p95 |
| --- | ---: | ---: | ---: |
| EAN-13, ROI 512×192 | 0,251 | 1,156 | 4,61× / 4,59× |
| EAN-13, 1280×720 | 0,764 | 4,871 | 6,38× / 5,46× |
| QR poco contrastato, 640×360 | 0,360 | 1,476 | 4,10× / 3,72× |
| Due QR, uno in ombra, 640×360 | 0,479 | 1,997 | 4,17× / 3,80× |
| Quattro codici misti, 640×360 | 1,169 | 2,822 | 2,42× / 2,55× |
| Cinque codici misti, 1280×720 | 3,994 | 7,063 | 1,77× / 1,63× |

Il gate usa il rapporto più sfavorevole dei due profili ZXing per ciascun percentile; la tabella mostra il p50 fullres come riferimento leggibile, mentre il rapporto gate p95 può provenire dall'altro profilo. I [CSV default](benchmarks/zxing_default_8b229f.csv) e [fullres](benchmarks/zxing_fullres_8b229f.csv) contengono tutti i casi, i risultati normalizzati e i conteggi esatti. Il comando `check_4x.ps1 -RequireP95` termina con codice 1 quando resta anche un solo caso sotto soglia: qui ne restano due al p50 e quattro al p95.

## Foto campione

Quindici immagini del corpus di test ZXing (QR inclinati, sfocati, ombreggiati e piegati, codici lineari e una scena mista) sono convertite una volta in **identici buffer Gray8**. Si misurano entrambe le modalità per le 14 foto con un simbolo e solo la modalità multipla per la scena con due simboli: **29 confronti**, 20 warmup e 100 misure ABBA ciascuno. I valori attesi provengono dai file `.txt`/`.toml` del corpus.

| Impostazione miraOCR | Letture esatte miraOCR | Letture esatte ZXing | Casi miraOCR ≥4× |
| --- | ---: | ---: | ---: |
| Rapida predefinita | 27/29 | 29/29 | 0/29 |
| `thorough_photo=true` | 29/29 | 29/29 | 0/29 |

Con l'impostazione rapida manca l'EAN fotografico `632-1.webp` nelle due modalità; l'opzione approfondita lo recupera. Il prepass proiettivo del codice singolo riduce il costo dei QR deformati senza cambiare la scansione multipla. Su `shadow-01.webp` in modalità singola, miraOCR misura **6,250 ms p50** e ZXing **0,229 ms**; su `wrinkle1-01.webp`, **3,442 ms** contro **0,197 ms**. Nella modalità multipla miraOCR misura ancora circa **22 ms** e **25 ms** per queste due foto. Le [misure foto rapide](benchmarks/zxing_photos_default_8b229f.csv) e [approfondite](benchmarks/zxing_photos_thorough_8b229f.csv) riportano tutti i 29 rapporti, i tempi e la correttezza, senza ripubblicare i payload fotografici. Il [manifest delle misure](benchmarks/README.md) registra l'hash del sorgente.

## Metodo e limiti

I due motori usano la stessa CPU (2× Xeon E5-2643 v2), gli stessi pixel Gray8 già in memoria e build Release `-O3` con GCC 15.2. Nel confronto statico c'è un solo processo, ordine A-B/B-A, 30 warmup e 200 misure per caso. Il cronometro include chiamata API, formato e testo utilizzabili. ZXing è limitato ai sette formati comuni EAN-13, EAN-8, UPC-A, UPC-E, Code 128, Code 39 e QR; `tryHarder` e `tryRotate` sono attivi. Il profilo `default` conserva `tryInvert` e `tryDownscale`; `fullres` li disattiva. Nei frame con più codici si confronta soltanto la modalità multipla. Le forme UPC sono normalizzate per il confronto semantico; il CSV conserva anche i risultati grezzi.

La libreria e questo repository non includono il sorgente ZXing né il comparatore: i seguenti comandi valgono soltanto se si dispone separatamente della cartella `miraOCR_comparison_20261209` accanto al progetto. I [CSV pubblicati](benchmarks/README.md) permettono di esaminare i risultati senza installare ZXing.

Riproduzione dalla cartella esterna:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target miraocr_vs_zxing --parallel 6
.\build\miraocr_vs_zxing.exe --profile=fullres --samples=200 --warmup=30 > comparison_mira_8b229f_fullres.csv
.\build\miraocr_vs_zxing.exe --profile=default --samples=200 --warmup=30 > comparison_mira_8b229f_default.csv
.\check_4x.ps1 -DefaultCsv .\comparison_mira_8b229f_default.csv -FullresCsv .\comparison_mira_8b229f_fullres.csv -RequireP95
```

Il confronto statico esclude acquisizione camera, conversione pixel nel browser, HTTP, overlay e codifica video. Le 15 foto sono un campione scelto, non una stima statistica dell'accuratezza su qualunque fotografia. Questi risultati non attestano un primato generale o una garanzia 4× su ogni input.

