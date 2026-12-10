# miraOCR

**miraOCR** is a C++17 barcode and QR scanner for still images and video frames. It finds multiple symbols in one frame, tracks them across frames, and provides a local browser demo with augmented reality (AR) overlays and video recording. The scanner uses no third-party libraries.

**Version:** 2.0.0 · [Documentazione in italiano](README.it.md) · [License](LICENSE)

**Website:** [Italiano](https://umeglio.github.io/miraOCR/) · [English](https://umeglio.github.io/miraOCR/en/)

## Features

- Reads **EAN-13, EAN-8, UPC-A, UPC-E, Code 128, Code 39, and QR Code Model 2** (versions 1–40).
- Returns multiple codes, including repeated symbols at different positions, with normalized bounding boxes.
- Accepts pixel buffers in Gray8, RGB24, or RGBA32; the caller owns the buffer throughout each scan.
- Provides `Scanner` for still frames, `ArSession` for full scans on every frame, and `PredictiveArSession` for video tracking with periodic full refreshes.
- Uses XOR edge checks, QR module matrices, and parallel linear/QR work where applicable.
- Includes a local HTML camera demo that draws overlays and records video with the browser's native Canvas and MediaRecorder APIs.
- Ships as the self-contained pair `miraOCR.hpp` and `miraOCR.cpp` for integration into another C++17 program. No ZXing source or library is linked into miraOCR.

miraOCR reads **optical codes**, not free-form document text. Pass already decoded pixels: the C++ library does not open JPEG/PNG files or control a camera. The browser demo supplies camera frames.

## Prepare a build environment

Run these commands from the miraOCR directory, wherever you placed it. The setup scripts install **build tools**, not library dependencies.

```powershell
# Windows PowerShell
.\tools\setup_build_windows.ps1 -Check
.\tools\setup_build_windows.ps1 -Install
```

```sh
# Linux or macOS
bash ./tools/setup_build_unix.sh --check
bash ./tools/setup_build_unix.sh --install
```

Both scripts have a dry-run mode (`-DryRun` or `--dry-run`). On macOS, Apple Command Line Tools may require an interactive confirmation. Without an existing Homebrew or MacPorts installation, the Unix script shows direct C++ build commands instead of installing CMake and Ninja; see [UTILIZZO.md](UTILIZZO.md).

## Build and test

With a C++17 compiler, CMake 3.21+, and Ninja available:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The build produces the static `miraOCR` library, a PGM command-line scanner, and the local web server. The current native suite has eight CTest checks. To compile only the two source files into your own application, use your compiler's C++17 mode, for example:

```sh
c++ -std=c++17 -O3 -pthread -I. miraOCR.cpp your_app.cpp -o your_app
```

If miraOCR is a subdirectory of your CMake project:

```cmake
add_subdirectory(miraOCR)
target_link_libraries(your_app PRIVATE miraOCR::miraOCR)
```

For a checkout elsewhere on disk, [UTILIZZO.md](UTILIZZO.md) shows a cache variable and a separate binary directory.

## Scan a frame

```cpp
#include "miraOCR.hpp"
#include <cstdint>
#include <vector>

std::vector<miraOCR::Code> scan_all(const std::uint8_t* pixels, int width, int height) {
    // Keep pixels valid until scan() returns.
    const miraOCR::Frame frame{pixels, width, height, width, miraOCR::PixelFormat::Gray8};
    miraOCR::ScanOptions options;
    options.mode = miraOCR::Mode::AugmentedReality; // return multiple codes
    options.max_codes = 16;
    return miraOCR::Scanner{}.scan(frame, options);
}
```

Each returned code has a format, text, and a box normalized to the original frame. Set `options.mode` to `Mode::Single` to return the first code. An empty `options.formats` scans all supported formats. Set `options.thorough_photo = true` for a slower EAN/UPC fallback on difficult photographs.

## Video and AR overlays

Keep one session per camera and pass a monotonic timestamp in milliseconds for every new frame:

```cpp
#include "miraOCR.hpp"
#include <cstdint>

class VideoScanner {
public:
    VideoScanner() {
        options_.mode = miraOCR::Mode::AugmentedReality;
        options_.max_codes = 12;
    }

    miraOCR::PredictiveFrameResult process(const std::uint8_t* pixels,
                                           int width, int height, int stride,
                                           std::int64_t timestamp_ms) {
        const miraOCR::Frame frame{pixels, width, height, stride, miraOCR::PixelFormat::Gray8};
        return session_.process(frame, timestamp_ms, options_);
    }

    void reset() { session_.reset(); } // when the camera stops or changes

private:
    miraOCR::PredictiveArSession session_;
    miraOCR::ScanOptions options_;
};
```

Create one `VideoScanner` per camera, call `process()` for each new camera buffer, and use the returned `detections` for current-frame actions and counts. Draw `tracks` over the video; they can remain visible briefly after a code disappears. Call `reset()` only when the camera stops or changes. Use `ArSession` if every frame must receive a full scan. See the [complete C++ and HTML integration guide](UTILIZZO.md).

To try the browser demo, build and run the local server:

```powershell
# Windows
cmake --build build --target miraocr_web
.\build\miraocr_web.exe
```

```sh
# Linux or macOS
cmake --build build --target miraocr_web
./build/miraocr_web
```

Open [http://127.0.0.1:8765/](http://127.0.0.1:8765/), select **Realtà aumentata** (AR), and press **Avvia camera** (Start camera). Use **Registra video con overlay** (Record video with overlay) to record the camera and drawn labels. The page emits `miraOCR:codes`, `miraOCR:video-chunk`, and `miraOCR:video` events for host software; see the [web integration guide](web/README.md).

## Benchmarks and scope

The [native benchmark](BENCHMARK.md) measures in-memory frames. In the [controlled ZXing-C++ comparison](CONFRONTO_ZXING.md), both scanners returned the expected codes in all 21 synthetic scenarios; miraOCR reached the 4× target in **19/21 p50** and **17/21 p95** scenarios against the faster of two ZXing profiles. The target is **not met across every scenario**. On a selected set of 15 sample photographs, the optional `thorough_photo` mode read 15/15, but no photographic case reached 4×. These results are specific to the stated fixtures and machine.

ZXing is present only in the separate, optional comparison project; it is not a miraOCR build or runtime dependency.

## Project layout

| Path | Purpose |
| --- | --- |
| `miraOCR.hpp`, `miraOCR.cpp` | Public C++ API and standalone implementation |
| `internal/` | Modular source used to maintain the amalgamated CPP |
| `examples/` | PGM scanner and local HTTP server |
| `web/` | Browser camera, AR overlay, and video recording demo |
| `tests/` | Native smoke and integration tests |
| `tools/` | Build setup scripts, benchmarks, and source generation |
| `UTILIZZO.md` | Detailed Italian integration guide |
| `BENCHMARK.md`, `CONFRONTO_ZXING.md` | Methods, results, and limitations |

## License

miraOCR is released under the [BSD 3-Clause License](LICENSE).

The website self-hosts [miraFONT](https://github.com/umeglio/miraFONT) typefaces. Those font files are separately dedicated to the public domain under [CC0-1.0](docs/assets/fonts/LICENSE).

