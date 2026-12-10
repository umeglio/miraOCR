# UTILIZZO — miraOCR

## Avvio rapido: AR con webcam

Aprire un terminale nella cartella di miraOCR, quella che contiene `CMakeLists.txt`, ed eseguire:

```powershell
# Windows, PowerShell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target miraocr_web --parallel 8
.\build\miraocr_web.exe
```

Su Linux o macOS usare gli stessi comandi CMake e avviare `./build/miraocr_web`:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target miraocr_web --parallel 8
./build/miraocr_web
```

Aprire [http://127.0.0.1:8765/](http://127.0.0.1:8765/), selezionare **Realtà aumentata**, premere **Avvia camera** e autorizzare la webcam. Inquadrare uno o più codici: miraOCR legge i frame e disegna i riquadri con testo sul video. Per salvare il flusso con gli overlay, premere **Registra video con overlay** e poi **Termina e salva video**. I capitoli **Realtà aumentata in C++** e **AR nel browser HTML** qui sotto spiegano come integrarlo in altri programmi.

**miraOCR** è una libreria C++17 indipendente da miraNET, senza librerie di terze parti. Si può usare su immagini singole o su un flusso video con overlay AR:

- **Codice singolo:** `Scanner::scan()` con `Mode::Single` restituisce il primo codice letto da un'immagine o ROI.
- **Realtà aumentata:** `PredictiveArSession::process()` legge i frame successivi, restituisce tutte le letture correnti e i riquadri stabilizzati da disegnare sul video. La demo completa è in `web/`.

Il motore `MultiFormat` è scritto nel pacchetto: legge EAN-13, EAN-8, UPC-A, UPC-E, Code 128, Code 39 e QR Model 2 (versioni 1–40). Esegue scansioni su più righe e orientamenti, conserva simboli uguali in posizioni diverse e può restituire più codici dello stesso frame. `NativeEan` è il percorso leggero EAN-13/UPC-A derivato da `rest_VISION_SCAN.cpp`. Questa libreria legge **codici ottici**, non testo libero da documenti.

La ricerca usa transizioni XOR per delimitare i bordi ad alto contrasto, matrici di moduli per i QR e una matrice di transizioni per tile nel flusso video. Il controllo SSE2 ha un percorso scalare equivalente sulle CPU prive di SSE2. Nella scansione multipla, un worker C++17 persistente può cercare i QR mentre il thread chiamante decodifica i codici lineari; il risultato attende entrambi i lavori prima di restituire il frame. `PredictiveArSession` stima le prossime regioni dai track e confronta le matrici dei bordi di frame consecutivi, con scansioni complete periodiche per trovare codici nuovi fuori dalle regioni previste.

**Dipendenze:** soltanto libreria standard C++17; l'esempio HTTP usa Winsock2 su Windows o socket POSIX su Linux. La demo HTML usa le API native di camera, Canvas e MediaRecorder del browser. Non usa `BarcodeDetector`, pacchetti, CDN, FetchContent o codice di librerie di terze parti. Gli eseguibili MinGW della demo collegano staticamente il runtime GCC/C++/winpthread e importano solo DLL di sistema Windows.

## Compilazione

Se non sono già installati un compilatore C++17, CMake e Ninja, dalla cartella di miraOCR usare `.\tools\setup_build_windows.ps1 -Install` in PowerShell oppure `bash ./tools/setup_build_unix.sh --install` su Linux/macOS. Per una verifica senza installazione usare `-Check` o `--check`. Su macOS gli Apple Command Line Tools richiedono un dialogo e una seconda esecuzione; CMake/Ninja vengono installati automaticamente solo con Homebrew o MacPorts già presenti. Senza questi gestori, lo script indica gli installer ufficiali e si può compilare direttamente con `clang++` dopo l'installazione degli strumenti Apple. Sono strumenti per compilare; miraOCR non aggiunge librerie esterne al prodotto.

Da un terminale aperto nella cartella di miraOCR:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure
```

Il progetto produce `build/libmiraOCR.a` con MinGW/GCC, `build/miraocr_scan.exe` e `build/miraocr_web.exe` su Windows; su Linux/macOS gli eseguibili non hanno suffisso `.exe`. Su MSVC la libreria statica sarà `.lib`. Le librerie C++ vanno compilate con la stessa toolchain e ABI del software chiamante. Se il progetto ospite contiene la sottocartella `miraOCR/` accanto al proprio `CMakeLists.txt`, includila così:

```cmake
add_subdirectory(miraOCR)
target_link_libraries(mio_programma PRIVATE miraOCR::miraOCR)
```

Se miraOCR è in un'altra cartella, passa il suo percorso al progetto ospite tramite la variabile cache `MIRAOCR_SOURCE_DIR` e indica una directory di build separata:

```cmake
set(MIRAOCR_SOURCE_DIR "" CACHE PATH "Cartella dei sorgenti miraOCR")
if(NOT MIRAOCR_SOURCE_DIR)
    message(FATAL_ERROR "Impostare MIRAOCR_SOURCE_DIR")
endif()
add_subdirectory("${MIRAOCR_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/miraOCR-build")
target_link_libraries(mio_programma PRIVATE miraOCR::miraOCR)
```

Per compilare direttamente, senza CMake, bastano `miraOCR.cpp` e `miraOCR.hpp`: `c++ -std=c++17 -O3 -pthread -c miraOCR.cpp -o miraOCR.o`. Il CPP è amalgamato e contiene i decoder dei formati indicati sopra; `internal/` conserva i moduli sorgente per manutenzione e test, ma non serve al software che integra la libreria. Non servono download o librerie aggiuntive.

Su Linux o macOS, se CMake/Ninja non sono disponibili o sono troppo vecchi, basta il compilatore C++17 per costruire la libreria e il server della demo dalla cartella di miraOCR:

```sh
c++ -std=c++17 -O3 -pthread -c miraOCR.cpp -o miraOCR.o
c++ -std=c++17 -O3 -pthread -I. miraOCR.cpp examples/scan_server.cpp -o miraocr_web
./miraocr_web
```

L'API C++ pubblica usa il namespace `miraOCR` e i file `miraOCR.hpp`/`miraOCR.cpp`. La pagina HTML emette gli eventi `miraOCR:*`.

## Codice singolo

Passare pixel già decodificati in memoria. `Frame::data` è preso in prestito: deve restare valido fino al ritorno di `scan()`. `stride=0` indica una riga contigua; altrimenti passare i byte effettivi per riga. Sono supportati Gray8, RGB24 e RGBA32.

```cpp
#include "miraOCR.hpp"
#include <iostream>
#include <vector>

void leggi_codice(const std::vector<std::uint8_t>& gray, int larghezza, int altezza) {
    miraOCR::Frame frame{gray.data(), larghezza, altezza, larghezza,
                        miraOCR::PixelFormat::Gray8};
    miraOCR::ScanOptions opzioni;
    opzioni.mode = miraOCR::Mode::Single;
    opzioni.formats = {"ean_13", "ean_8", "upc_a", "upc_e", "qr_code", "code_128"};
    const auto codici = miraOCR::Scanner{}.scan(frame, opzioni);
    if (!codici.empty())
        std::cout << codici[0].format << ": " << codici[0].text << '\n';
}
```

`text` è UTF-8 e conserva gli zeri iniziali; UPC-A è restituito nelle sue 12 cifre e UPC-E nella forma compressa a 8 cifre. `box` contiene `x,y,w,h` fra 0 e 1 rispetto al frame originale. `confidence` è un indicatore interno, non una probabilità calibrata. Si può limitare la ricerca con `formats`; i nomi ignorano maiuscole, underscore e trattini (`qr_code`, `ean_13`, `upc_a`, `code_128`, `code_39`). La CLI `miraocr_scan` legge PGM binari P5 (`miraocr_scan immagine.pgm --format=qr_code`); JPEG/PNG vanno prima decodificati nel formato pixel indicato, con il componente immagini del software chiamante.

Per una **foto EAN/UPC difficile**, impostare `opzioni.thorough_photo = true` (CLI: `--photo`). Dopo la lettura rapida prova bande e soglie aggiuntive, confermando il codice su una riga vicina. È un'opzione esplicita: aggiunge lavoro sui frame senza un EAN riconosciuto e non è usata nel benchmark veloce predefinito. Il risultato fotografico va valutato separatamente dal flusso AR in tempo reale.

## Realtà aumentata in C++

miraOCR riceve i pixel da un software che acquisisce la webcam: non apre la camera direttamente. Conservare **una sessione per camera**, chiamare `process()` a ogni frame con un timestamp monotono in millisecondi e chiamare `reset()` quando si ferma o si cambia camera. `Frame::data` deve restare valido fino al ritorno di `process()`. Per cercare più codici, usare `Mode::AugmentedReality`, `Engine::MultiFormat` e `max_codes` maggiore di uno. `formats` vuoto abilita tutti i sette formati; per limitarli si può assegnare, per esempio, `{"ean_13", "upc_a", "qr_code", "code_128"}`.

Questo esempio C++17 è compilabile. I tre frame bianchi simulano il callback della webcam: nel software reale sostituire `gray.data()` con i pixel di **ciascun nuovo frame**, mantenendo la stessa istanza `LettoreArMiraOcr`. Il parametro `stride` è in byte per riga: `larghezza` per Gray8, `larghezza * 3` per RGB24 e `larghezza * 4` per RGBA32, se le righe non hanno padding.

```cpp
#include "miraOCR.hpp"
#include <chrono>
#include <cstdint>
#include <iostream>
#include <vector>

class LettoreArMiraOcr {
public:
    LettoreArMiraOcr() : sessione_(2, 1500, 8) {
        opzioni_.engine = miraOCR::Engine::MultiFormat;
        opzioni_.mode = miraOCR::Mode::AugmentedReality;
        opzioni_.max_codes = 12;
        // opzioni_.formats vuoto: EAN, UPC, Code 128/39 e QR.
    }

    miraOCR::PredictiveFrameResult elabora(
        const std::uint8_t* pixel, int larghezza, int altezza, int stride,
        miraOCR::PixelFormat formato, std::int64_t timestamp_ms) {
        const miraOCR::Frame frame{pixel, larghezza, altezza, stride, formato};
        return sessione_.process(frame, timestamp_ms, opzioni_);
    }

    void nuova_camera() { sessione_.reset(); }

private:
    miraOCR::PredictiveArSession sessione_;
    miraOCR::ScanOptions opzioni_;
};

int main() {
    constexpr int larghezza = 640, altezza = 360;
    std::vector<std::uint8_t> gray(larghezza * altezza, 255);
    LettoreArMiraOcr lettore;
    const auto inizio_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    for (int i = 0; i < 3; ++i) { // Nel programma reale: callback di ogni frame.
        const auto risultato = lettore.elabora(
            gray.data(), larghezza, altezza, larghezza,
            miraOCR::PixelFormat::Gray8, inizio_ms + i * 33);
        std::cout << risultato.detections.size() << " letture correnti; "
                  << (risultato.full_scan ? "frame pieno" : "ROI") << '\n';
        for (const auto& codice : risultato.tracks) {
            const int x = static_cast<int>(codice.box.x * larghezza);
            const int y = static_cast<int>(codice.box.y * altezza);
            const int w = static_cast<int>(codice.box.w * larghezza);
            const int h = static_cast<int>(codice.box.h * altezza);
            // Nel renderer reale: disegnare (x,y,w,h) e codice.text.
            std::cout << codice.format << ": " << codice.text
                      << " box=" << x << ',' << y << ',' << w << ',' << h
                      << (codice.stable ? " stabile" : " in verifica") << '\n';
        }
    }
    lettore.nuova_camera();
}
```

Salvare il blocco come `esempio_ar.cpp` nella cartella miraOCR e compilarlo senza altre librerie. Comandi dalla stessa cartella:

```powershell
# Windows, PowerShell
g++ -std=c++17 -O3 -pthread -I. esempio_ar.cpp miraOCR.cpp -o esempio_ar.exe
.\esempio_ar.exe
```

```sh
# Linux o macOS
c++ -std=c++17 -O3 -pthread -I. esempio_ar.cpp miraOCR.cpp -o esempio_ar
./esempio_ar
```

`detections` contiene **solo** i codici riletti dal frame corrente: usarlo per conteggi o azioni sul codice. `tracks` contiene i riquadri stabilizzati per l'overlay; possono restare visibili fino a 1500 ms dall'ultima lettura. `stable` diventa vero dopo due letture compatibili. `full_scan` indica una scansione completa, `scene_changed` segnala un cambio scena. Le ROI previste sono sempre decodificate sui pixel del frame corrente; una scansione piena periodica recupera i codici entrati fuori dalle ROI. Le coordinate `box.x/y/w/h` sono normalizzate fra zero e uno: moltiplicarle per la dimensione **della vista** su cui si disegna. Se la vista ritaglia, ruota o specchia il video, applicare la stessa trasformazione ai rettangoli.

Quando serve una scansione completa **a ogni frame**, sostituire `PredictiveArSession` con `ArSession`: `process(frame, timestamp_ms, opzioni)` restituisce i track per l'overlay, ma non separa le letture correnti. Il [benchmark video](BENCHMARK.md) tiene distinti i due percorsi.

## AR nel browser HTML

La demo miraOCR in `web/index.html` acquisisce la webcam, invia i frame al server C++ locale, disegna tutti i codici rilevati sopra il video e può registrare il video **con gli overlay**. Per provarla:

1. Dalla cartella di miraOCR, compilare con i comandi della sezione **Compilazione** e avviare `.\build\miraocr_web.exe` su Windows oppure `./build/miraocr_web` su Linux/macOS. Lasciare aperta questa finestra: serve anche `web/index.html`, `web/app.js` e `web/style.css`.
2. Aprire [http://127.0.0.1:8765/](http://127.0.0.1:8765/) nello stesso computer. Selezionare **Realtà aumentata**, premere **Avvia camera** e autorizzare l'accesso alla webcam. **Cambia camera** seleziona un altro dispositivo; **Specchia il video** cambia la vista e l'overlay insieme.
3. Inquadrare uno o più EAN, UPC, Code 128, Code 39 o QR. Ogni riquadro mostra formato e testo; il contatore usa le letture del frame corrente. In AR il server mantiene una sessione predittiva separata per ogni camera e restituisce fino a 12 riquadri stabilizzati.
4. Per salvare il flusso, premere **Registra video con overlay**, poi **Termina e salva video**. La pagina usa `canvas.captureStream` e `MediaRecorder` del browser, senza librerie esterne e senza audio. Se il download automatico non parte, usare **Scarica video** sotto l'anteprima. **Ferma** chiude anche la camera.

Il browser converte ogni immagine in Gray8 e chiama `POST /scan?width=W&height=H&mode=ar&session_id=UUID` con `Content-Type: application/octet-stream` e **esattamente `W*H` byte** nel body. L'UUID cambia quando si avvia la camera o si cambia modalità; in AR è obbligatorio. Il server conserva al massimo 32 sessioni, scadute dopo 60 secondi di inattività. Una sola richiesta resta in volo per pagina, così i frame della camera non si accodano. L'elaborazione avviene sul computer locale: la demo non invia immagini a miraNET o ad altri servizi.

La risposta JSON contiene `codes` (track per disegnare gli overlay, eventualmente ancora presenti nel TTL), `detections` (codici letti proprio in quel frame) e `full_scan`. Ogni codice fornisce `format`, `text`, `x`, `y`, `w`, `h`, `confidence`, `stable` e `hits`. Le coordinate sono normalizzate sul frame inviato. In modalità `single`, `codes` e `detections` coincidono e viene restituito il primo codice.

### Eventi per integrare un altro software

La pagina emette eventi `miraOCR:*` sul `window`. Questo esempio funziona direttamente nella console del browser:

```js
window.addEventListener('miraOCR:codes', ({ detail }) => {
  console.log('Modalità:', detail.mode, 'frame:', detail.width, detail.height);
  console.log('Letti ora:', detail.detections); // azioni e conteggi del frame
  console.log('Overlay:', detail.codes);        // riquadri stabilizzati
  console.log('Scansione completa:', detail.fullScan);
});
window.addEventListener('miraOCR:video-chunk', ({ detail }) => {
  if (detail.blob.size) console.log('Segmento video:', detail.mimeType, detail.blob.size);
});
window.addEventListener('miraOCR:video', ({ detail }) => {
  console.log('Video finale:', detail.fileName, detail.mimeType, detail.blob.size);
});
```

`miraOCR:video-chunk` consente di consegnare i segmenti codificati al software ospite nell'ordine ricevuto; `miraOCR:video` porta il Blob completo. Il formato del video dipende da `MediaRecorder` disponibile nel browser (WebM o MP4). Il contratto JSON completo, il ridimensionamento dei frame e i dettagli della registrazione sono in [web/README.md](web/README.md). Per un frontend diverso, mantenere il formato Gray8 e le sessioni per camera; il server di esempio ascolta solo su `127.0.0.1:8765` ed è pensato per uso locale.

## Prestazioni verificate

Il percorso EAN/UPC singolo usa un fast path: 0,009 ms p50 su ROI EAN-13 da 512×192 nel benchmark locale. Il frame AR con quattro codici a 640×360 misura 1,067 ms p50; con cinque codici a 1280×720, 4,023 ms p50. La sessione predittiva riduce il p50 nella sequenza video misurata, ma i frame di refresh hanno ancora il costo di una scansione piena. Metodo, p95, limiti e CSV sono in `BENCHMARK.md`; il confronto con ZXing e i casi ancora sotto 4× sono in `CONFRONTO_ZXING.md`. Il video HTML e il trasporto HTTP hanno tempi separati.

## Provenienza e limiti

`miraOCR.cpp` contiene l'adattamento del decoder EAN/UPC e del tracking già presenti in miraNET, più le implementazioni originali dei decoder lineari e QR presenti come sorgenti modulari in `internal/`. `tools/amalgamate.ps1` rigenera il CPP autonomo dopo modifiche ai moduli. Non contiene codice di librerie di terzi. Il QR supporta payload numerici, alfanumerici e byte (UTF-8 e Latin-1), livelli L/M/Q/H e correzione Reed–Solomon. QR Kanji, Data Matrix, PDF417, Aztec, OCR di testo libero, lookup articoli, DB MonetDB e ricostruzione 3D delle scene non sono inclusi. Il rilevamento QR comprende campionamento affine e un ripiego proiettivo; prospettiva forte e occlusioni possono comunque impedirne la lettura.
