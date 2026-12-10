# miraOCR

Versione sorgente: **2.0.0**. API pubblica: `miraOCR.hpp`, `miraOCR.cpp` e namespace `miraOCR`.

**Sito web:** [Italiano](https://umeglio.github.io/miraOCR/) · [English](https://umeglio.github.io/miraOCR/en/)

Libreria C++17 **miraOCR** per leggere EAN, UPC, Code 128, Code 39 e QR da foto o frame video, anche quando nel frame ci sono più codici. Include tracking e overlay di realtà aumentata (AR), senza librerie di terze parti.

- `miraOCR.hpp` / `miraOCR.cpp`: API e sorgente C++ autonomo di miraOCR. Bastano questi due file per integrarlo in un altro software C++17.
- `internal/`: decoder lineari e QR originali in forma modulare, per manutenzione e test.
- `web/`: pagina HTML che acquisisce i frame della camera e disegna gli overlay.
- `examples/`: CLI PGM e server HTTP locale per la demo.
- `UTILIZZO.md`: istruzioni di compilazione, chiamate API e integrazione con altri software.
- `BENCHMARK.md`: metodo e tempi riproducibili, con misure separate per decoder e frame.
- `CONFRONTO_ZXING.md`: confronto controllato di prestazioni e correttezza, con ZXing compilato fuori dal progetto.

## Preparazione dell'ambiente

Apri un terminale nella cartella di miraOCR, quella che contiene `CMakeLists.txt`. Per installare compilatore C++17, CMake e Ninja usa lo script del tuo sistema:

```powershell
# Windows, PowerShell
.\tools\setup_build_windows.ps1 -Install
```

```sh
# Linux o macOS
bash ./tools/setup_build_unix.sh --install
```

Gli script preparano gli strumenti di compilazione; la libreria miraOCR non aggiunge dipendenze di terze parti. Per controllare l'ambiente senza installare nulla, usare `-Check` su Windows o `--check` su Linux/macOS; `-DryRun` e `--dry-run` mostrano le azioni previste. Su macOS gli Apple Command Line Tools richiedono un passaggio interattivo e una seconda esecuzione. CMake e Ninja vengono installati automaticamente solo se Homebrew o MacPorts sono già presenti; su macOS senza questi gestori, o su Linux con CMake troppo vecchio, la [guida d'uso](UTILIZZO.md) mostra la compilazione diretta con C++17.

## Avvio rapido AR miraOCR

Esegui questi comandi **dalla cartella di miraOCR**, qualunque sia il suo percorso:

```powershell
# Windows, PowerShell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target miraocr_web --parallel 8
.\build\miraocr_web.exe
```

```sh
# Linux o macOS
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target miraocr_web --parallel 8
./build/miraocr_web
```

Apri [http://127.0.0.1:8765/](http://127.0.0.1:8765/), scegli **Realtà aumentata**, premi **Avvia camera** e autorizza l'accesso. miraOCR legge più codici dai frame correnti e mostra le etichette sovrapposte al video. Per registrare il video con gli overlay, premi **Registra video con overlay** e poi **Termina e salva video**. [UTILIZZO.md](UTILIZZO.md) spiega l'integrazione AR in C++ con `PredictiveArSession`, i frame Gray8/RGB e la differenza tra letture correnti e tracce disegnate; la [guida web](web/README.md) descrive registrazione ed eventi HTML.

Il target di **4× rispetto a ZXing su tutti i casi** resta aperto: il confronto attuale passa 19/21 scenari sintetici al p50 e 17/21 al p95; le fotografie difficili sono documentate separatamente.

Per codice singolo e integrazione in altri software, inizia da [UTILIZZO.md](UTILIZZO.md).

Il sito usa i font [miraFONT](https://github.com/umeglio/miraFONT), distribuiti separatamente con licenza [CC0-1.0](docs/assets/fonts/LICENSE). Il codice di miraOCR resta sotto [BSD-3-Clause](LICENSE).
