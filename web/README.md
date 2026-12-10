# miraOCR — realtà aumentata nel browser

Per provare l'AR HTML di **miraOCR**, aprire un terminale nella cartella del progetto, quella che contiene `CMakeLists.txt`. Se mancano gli strumenti di compilazione, usare `.\tools\setup_build_windows.ps1 -Install` su Windows o `bash ./tools/setup_build_unix.sh --install` su Linux/macOS. Su macOS senza Homebrew/MacPorts, oppure su Linux con CMake troppo vecchio, usare la [compilazione diretta](../UTILIZZO.md) dopo aver installato il compilatore C++17. Poi avviare il server locale:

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

Aprire [http://127.0.0.1:8765/](http://127.0.0.1:8765/), selezionare **Realtà aumentata**, premere **Avvia camera** e autorizzare l'accesso. I codici letti appaiono come riquadri sul video; **Cambia camera** seleziona l'altra camera disponibile e **Ferma** chiude il flusso. La pagina invia i frame allo stesso origin; il loopback è un contesto sicuro per `getUserMedia`. Su un altro host serve HTTPS. Per integrare il flusso in un software C++, seguire [UTILIZZO.md](../UTILIZZO.md).

Gli eventi DOM della demo usano il prefisso pubblico `miraOCR:*`; aggiornare gli ascoltatori del software ospite ai nomi indicati nella tabella qui sotto.

## Contratto HTTP

La pagina chiama `POST /scan?width=W&height=H&mode=single|ar&session_id=UUID` con `Content-Type: application/octet-stream`. Il corpo contiene esattamente `W*H` byte grayscale 8 bit, una riga dopo l’altra. Il browser genera un nuovo UUID a ogni avvio della camera e quando cambia modalità. `session_id` è obbligatorio per AR, facoltativo per le richieste singole; se presente deve essere un UUID esadecimale nella forma `8-4-4-4-12`. Il server conserva al massimo 32 sessioni AR e rimuove quelle inattive da 60 secondi alla richiesta successiva. Quando il limite è raggiunto, nuove sessioni ricevono HTTP 503 finché una sessione scade. La risposta attesa è:

```json
{
  "ok": true,
  "width": 640,
  "height": 360,
  "codes": [
    { "format": "ean_13", "text": "8001234567890", "x": 0.2, "y": 0.3, "w": 0.4, "h": 0.1, "confidence": 1.0, "stable": true, "hits": 3 }
  ],
  "detections": [
    { "format": "ean_13", "text": "8001234567890", "x": 0.2, "y": 0.3, "w": 0.4, "h": 0.1, "confidence": 1.0, "stable": false, "hits": 1 }
  ],
  "full_scan": false
}
```

Le coordinate `x`, `y`, `w`, `h` sono normalizzate fra 0 e 1 rispetto al frame inviato. In AR, `codes` contiene le tracce per gli overlay, che possono persistere brevemente dopo la scomparsa del codice; `detections` contiene solo le letture del frame corrente. `full_scan` indica una scansione completa anziché delle sole regioni previste. In modalità singola, `codes` e `detections` coincidono e `full_scan` è `true`. Il contatore di stato del browser usa `detections`, mentre gli overlay usano `codes`. In modalità **Singolo codice** appare solo il primo risultato; in **Realtà aumentata** appaiono fino a 12 riquadri sul video. La camera richiede idealmente 1920×1080; il client conserva fino a 1920 pixel sul lato maggiore (le risoluzioni superiori sono ridimensionate). In AR avvia al più una richiesta ogni 50 ms, in singolo ogni 260 ms. Una sola richiesta resta in corso alla volta: se il server è occupato, i frame successivi vengono saltati senza creare una coda. Dopo un errore il client sospende temporaneamente i tentativi.

`app.js` non usa funzioni o risorse miraNET. Per incorporarlo in un’altra applicazione, servire `index.html`, `style.css` e `app.js` insieme all’endpoint `/scan` sullo stesso origin, oppure adattare la URL in `scanFrame()` e configurare CORS nel server.

## Registrazione video

1. Avvia la camera e scegli la modalità **Realtà aumentata**. La registrazione funziona anche con **Singolo codice**, mostrando solo il primo riquadro.
2. Premi **Registra video con overlay**. Il browser compone camera e riquadri su un canvas e codifica il video in tempo reale con `MediaRecorder` e `canvas.captureStream`, senza audio.
3. Premi **Termina e salva video**, oppure **Ferma** per chiudere anche la camera. Attendi **Salvataggio video…**: il browser avvia il download. Se il download automatico viene bloccato, usa **Scarica video** sotto l’anteprima.

Il formato effettivo dipende dagli encoder del browser: WebM (VP9/VP8) o MP4. Il video usa la risoluzione della camera, limitata a 1920 pixel sul lato maggiore (1920×1080 o 1080×1920), con bitrate richiesto di 6 Mbps. `captureStream(25)` richiede al massimo 25 frame video al secondo; i frame effettivi dipendono dalla camera e dal browser. Gli aggiornamenti dei riquadri OCR sono separati dai frame video e dipendono dalle risposte di `/scan`. I segmenti codificati restano nella memoria del browser fino alla fine della registrazione, quindi per video molto lunghi è preferibile registrare più clip.

## Eventi per il software ospite

La pagina emette eventi su `window` senza dipendenze aggiuntive:

| Evento | `detail` | Quando |
| --- | --- | --- |
| `miraOCR:codes` | `{ codes, detections, fullScan, width, height, mode }` | Dopo ogni risposta valida di `/scan`, anche con `codes` vuoto. `codes` sono le tracce per gli overlay; `detections` sono le letture correnti. `fullScan` è `null` con un vecchio server che non fornisce il campo. Le dimensioni sono quelle del frame Gray8 inviato; le coordinate dei codici sono normalizzate. |
| `miraOCR:video-chunk` | `{ blob, mimeType }` | A ogni `MediaRecorder.dataavailable` durante la registrazione. `MediaRecorder.start(250)` richiede segmenti di circa 250 ms, ma la cadenza non è garantita dal browser. Un segmento può avere dimensione zero e non è necessariamente riproducibile da solo. |
| `miraOCR:video` | `{ blob, mimeType, fileName }` | Quando il video completo è stato finalizzato; il download della demo resta disponibile. |

```js
window.addEventListener('miraOCR:codes', ({ detail }) => {
  console.log(detail.mode, detail.width, detail.height, detail.codes);
});

window.addEventListener('miraOCR:video-chunk', ({ detail }) => {
  if (detail.blob.size) inviaSegmentoAlTuoSoftware(detail.blob, detail.mimeType);
});

window.addEventListener('miraOCR:video', ({ detail }) => {
  salvaNelTuoSoftware(detail.blob, detail.fileName);
});
```

Le funzioni `inviaSegmentoAlTuoSoftware` e `salvaNelTuoSoftware` nell'esempio sono punti di integrazione da implementare nell'applicazione ospite. Per ricostruire il video in streaming, conservare l'ordine dei segmenti; per un file completo usare `miraOCR:video`.
