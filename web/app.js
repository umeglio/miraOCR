(() => {
  'use strict';

  const stage = document.getElementById('videoStage');
  const video = document.getElementById('cameraVideo');
  const overlay = document.getElementById('overlayCanvas');
  const ctx = overlay.getContext('2d');
  const status = document.getElementById('status');
  const metrics = document.getElementById('metrics');
  const resultHint = document.getElementById('resultHint');
  const codeList = document.getElementById('codeList');
  const startButton = document.getElementById('startButton');
  const switchButton = document.getElementById('switchButton');
  const stopButton = document.getElementById('stopButton');
  const recordButton = document.getElementById('recordButton');
  const downloadLink = document.getElementById('downloadLink');
  const mirrorInput = document.getElementById('mirrorInput');
  const modeInputs = [...document.querySelectorAll('input[name="mode"]')];

  const sampleCanvas = document.createElement('canvas');
  const sampleCtx = sampleCanvas.getContext('2d', { willReadFrequently: true });
  const recordCanvas = document.createElement('canvas');
  const recordCtx = recordCanvas.getContext('2d');
  const MAX_SCAN_SIDE = 1920;
  const MAX_CODES_SHOWN = 12;
  const LITTLE_ENDIAN = new Uint8Array(new Uint32Array([0x01020304]).buffer)[0] === 0x04;

  let stream = null;
  let running = false;
  let facingMode = 'environment';
  let frameHandle = null;
  let frameHandleKind = '';
  let requestController = null;
  let requestInFlight = false;
  let generation = 0;
  let lastScanAt = 0;
  let retryAfter = 0;
  let scanCount = 0;
  let currentCodes = [];
  let sessionId = null;
  let recording = null;
  let downloadUrl = null;

  const mode = () => modeInputs.find((input) => input.checked)?.value || 'single';
  const clamp01 = (value) => Math.max(0, Math.min(1, value));

  function newSessionId() {
    if (typeof window.crypto?.randomUUID === 'function') return window.crypto.randomUUID();
    if (typeof window.crypto?.getRandomValues !== 'function') {
      throw new Error('Generatore di ID sicuri non disponibile');
    }
    const bytes = window.crypto.getRandomValues(new Uint8Array(16));
    bytes[6] = (bytes[6] & 15) | 64;
    bytes[8] = (bytes[8] & 63) | 128;
    const hex = Array.from(bytes, (byte) => byte.toString(16).padStart(2, '0')).join('');
    return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`;
  }

  function setStatus(message, error = false) {
    status.textContent = message;
    status.dataset.error = String(error);
  }

  function setButtons() {
    startButton.disabled = running;
    switchButton.disabled = !running;
    stopButton.disabled = !running;
    recordButton.disabled = !running || recording?.finishing === true ||
      typeof MediaRecorder === 'undefined' || typeof recordCanvas.captureStream !== 'function';
    recordButton.dataset.recording = String(recording?.recorder.state === 'recording');
    recordButton.textContent = recording?.finishing ? 'Salvataggio video…' :
      recording?.recorder.state === 'recording' ? 'Termina e salva video' : 'Registra video con overlay';
  }

  function drawEncodedFrame() {
    if (recording?.recorder.state !== 'recording' || !video.videoWidth) return;
    const rect = displayedVideoRect();
    const width = recordCanvas.width;
    const height = recordCanvas.height;
    recordCtx.clearRect(0, 0, width, height);
    if (mirrorInput.checked) {
      recordCtx.save();
      recordCtx.translate(width, 0);
      recordCtx.scale(-1, 1);
      recordCtx.drawImage(video, 0, 0, width, height);
      recordCtx.restore();
    } else {
      recordCtx.drawImage(video, 0, 0, width, height);
    }
    const pixelScaleX = overlay.width / Math.max(1, stage.clientWidth);
    const pixelScaleY = overlay.height / Math.max(1, stage.clientHeight);
    if (rect.width > 0 && rect.height > 0) {
      recordCtx.drawImage(overlay,
        rect.x * pixelScaleX, rect.y * pixelScaleY,
        rect.width * pixelScaleX, rect.height * pixelScaleY,
        0, 0, width, height);
    }
    recording.frames += 1;
  }

  function stopRecording() {
    if (!recording || recording.finishing) return;
    if (recording.recorder.state !== 'recording' && recording.recorder.state !== 'paused') return;
    recording.finishing = true;
    try {
      recording.recorder.stop();
      setStatus('Finalizzazione del video…');
    } catch (error) {
      recording.stream.getTracks().forEach((track) => track.stop());
      recording = null;
      setStatus(`Video non salvato: ${error.message || error}`, true);
    }
    setButtons();
  }

  function finishRecording(session) {
    session.stream.getTracks().forEach((track) => track.stop());
    if (recording === session) recording = null;
    setButtons();

    if (session.error) {
      setStatus(`Codifica video fallita: ${session.error}`, true);
      return;
    }
    if (!session.chunks.length || !session.frames) {
      setStatus('Nessun frame video registrato.', true);
      return;
    }
    try {
      if (downloadUrl) URL.revokeObjectURL(downloadUrl);
      const mimeType = session.recorder.mimeType || session.mimeType || 'video/webm';
      const blob = new Blob(session.chunks, { type: mimeType });
      const stamp = new Date().toISOString().replaceAll(/[:.]/g, '-');
      const fileName = `miraocr-ar-${stamp}.${mimeType.includes('mp4') ? 'mp4' : 'webm'}`;
      window.dispatchEvent(new CustomEvent('miraOCR:video', {
        detail: { blob, mimeType, fileName }
      }));
      downloadUrl = URL.createObjectURL(blob);
      downloadLink.href = downloadUrl;
      downloadLink.download = fileName;
      downloadLink.hidden = false;
      downloadLink.click();
      setStatus('Video pronto. Se il download non parte, usa il collegamento “Scarica video”.');
    } catch (error) {
      setStatus(`Video non salvato: ${error.message || error}`, true);
    }
  }

  function startRecording() {
    if (!running || recording) return;
    if (typeof MediaRecorder === 'undefined' || typeof recordCanvas.captureStream !== 'function') {
      setStatus('Registrazione video non supportata da questo browser.', true);
      return;
    }
    if (!video.videoWidth || !video.videoHeight) {
      setStatus('Attendi il primo frame della camera prima di registrare.', true);
      return;
    }
    resizeOverlay();
    const scale = Math.min(1, 1920 / Math.max(video.videoWidth, video.videoHeight));
    recordCanvas.width = Math.max(2, Math.floor(video.videoWidth * scale / 2) * 2);
    recordCanvas.height = Math.max(2, Math.floor(video.videoHeight * scale / 2) * 2);

    let encodedStream;
    try {
      encodedStream = recordCanvas.captureStream(25);
    } catch (error) {
      setStatus(`Cattura video non disponibile: ${error.message || error}`, true);
      return;
    }

    const candidates = ['video/webm;codecs=vp9', 'video/webm;codecs=vp8', 'video/webm', 'video/mp4', ''];
    let lastError = null;
    for (const mimeType of candidates) {
      if (mimeType && typeof MediaRecorder.isTypeSupported === 'function' &&
          !MediaRecorder.isTypeSupported(mimeType)) continue;
      try {
        const options = { videoBitsPerSecond: 6000000 };
        if (mimeType) options.mimeType = mimeType;
        const recorder = new MediaRecorder(encodedStream, options);
        const session = { recorder, stream: encodedStream, mimeType, chunks: [], frames: 0, finishing: false, error: '' };
        recorder.addEventListener('dataavailable', (event) => {
          if (event.data?.size) session.chunks.push(event.data);
          window.dispatchEvent(new CustomEvent('miraOCR:video-chunk', {
            detail: { blob: event.data, mimeType: recorder.mimeType || mimeType }
          }));
        });
        recorder.addEventListener('error', (event) => {
          session.error = event.error?.message || 'errore del codificatore';
        });
        recorder.addEventListener('stop', () => finishRecording(session), { once: true });
        recorder.start(250);
        recording = session;
        drawEncodedFrame();
        setButtons();
        setStatus('Registrazione e codifica video in corso.');
        return;
      } catch (error) {
        lastError = error;
      }
    }
    encodedStream.getTracks().forEach((track) => track.stop());
    setStatus(`Encoder video non avviato: ${lastError?.message || 'nessun formato disponibile'}`, true);
  }

  function normalizeCode(item) {
    if (!item || typeof item !== 'object') return null;
    const text = String(item.text ?? '').trim().slice(0, 256);
    if (!text) return null;
    const x = Number(item.x);
    const y = Number(item.y);
    const w = Number(item.w);
    const h = Number(item.h);
    if (![x, y, w, h].every(Number.isFinite)) return null;
    const left = clamp01(x);
    const top = clamp01(y);
    return {
      format: String(item.format ?? 'code').trim().slice(0, 32) || 'code',
      text,
      x: left,
      y: top,
      w: Math.max(0, Math.min(clamp01(w), 1 - left)),
      h: Math.max(0, Math.min(clamp01(h), 1 - top)),
      confidence: clamp01(Number(item.confidence) || 0),
      stable: item.stable === true,
      hits: Math.max(0, Math.floor(Number(item.hits) || 0))
    };
  }

  function renderResults() {
    const visible = mode() === 'single' ? currentCodes.slice(0, 1) : currentCodes.slice(0, MAX_CODES_SHOWN);
    codeList.replaceChildren();
    resultHint.textContent = visible.length
      ? mode() === 'single' ? 'Primo codice rilevato nel frame.' : `${visible.length} tracce AR visibili.`
      : running ? 'Nessuna traccia visibile.' : 'I codici riconosciuti appariranno qui.';

    for (const code of visible) {
      const row = document.createElement('li');
      const format = document.createElement('span');
      const value = document.createElement('strong');
      const meta = document.createElement('span');
      format.className = 'code-format';
      value.className = 'code-text';
      meta.className = 'code-meta';
      format.textContent = code.format.replaceAll('_', ' ');
      value.textContent = code.text;
      meta.textContent = `${Math.round(code.confidence * 100)}% · ${code.stable ? 'stabile' : 'in verifica'} · ${code.hits} frame`;
      row.append(format, value, meta);
      codeList.append(row);
    }
  }

  function resizeOverlay() {
    const width = Math.max(1, stage.clientWidth);
    const height = Math.max(1, stage.clientHeight);
    const scale = Math.min(window.devicePixelRatio || 1, 3);
    const pixelWidth = Math.round(width * scale);
    const pixelHeight = Math.round(height * scale);
    if (overlay.width !== pixelWidth || overlay.height !== pixelHeight) {
      overlay.width = pixelWidth;
      overlay.height = pixelHeight;
    }
    ctx.setTransform(scale, 0, 0, scale, 0, 0);
    return { width, height };
  }

  function displayedVideoRect() {
    const stageRect = stage.getBoundingClientRect();
    const videoRect = video.getBoundingClientRect();
    const sourceWidth = video.videoWidth || 1;
    const sourceHeight = video.videoHeight || 1;
    const containScale = Math.min(videoRect.width / sourceWidth, videoRect.height / sourceHeight);
    const width = sourceWidth * containScale;
    const height = sourceHeight * containScale;
    return {
      x: videoRect.left - stageRect.left + (videoRect.width - width) / 2,
      y: videoRect.top - stageRect.top + (videoRect.height - height) / 2,
      width,
      height
    };
  }

  function renderOverlay() {
    const { width, height } = resizeOverlay();
    ctx.clearRect(0, 0, width, height);
    if (!running || !video.videoWidth || !video.videoHeight) return;
    const rect = displayedVideoRect();
    const visible = mode() === 'single' ? currentCodes.slice(0, 1) : currentCodes.slice(0, MAX_CODES_SHOWN);

    for (const code of visible) {
      if (code.w <= 0 || code.h <= 0) continue;
      const normalizedX = mirrorInput.checked ? 1 - code.x - code.w : code.x;
      const x = rect.x + normalizedX * rect.width;
      const y = rect.y + code.y * rect.height;
      const boxWidth = code.w * rect.width;
      const boxHeight = code.h * rect.height;
      const color = code.stable ? '#50f1cf' : '#f7be64';

      ctx.lineWidth = code.stable ? 3 : 2;
      ctx.strokeStyle = color;
      ctx.fillStyle = code.stable ? 'rgba(80, 241, 207, .12)' : 'rgba(247, 190, 100, .09)';
      ctx.fillRect(x, y, boxWidth, boxHeight);
      ctx.strokeRect(x, y, boxWidth, boxHeight);

      const label = `${code.format.toUpperCase()}  ${code.text}`.slice(0, 54);
      ctx.font = '600 13px system-ui, sans-serif';
      const labelWidth = Math.min(rect.width, ctx.measureText(label).width + 16);
      const labelY = y >= 27 ? y - 25 : Math.min(rect.y + rect.height - 25, y + boxHeight + 3);
      ctx.fillStyle = '#091621';
      ctx.fillRect(x, labelY, labelWidth, 22);
      ctx.fillStyle = color;
      ctx.fillText(label, x + 8, labelY + 16, Math.max(1, labelWidth - 14));
    }
  }

  function grayFrame() {
    const sourceWidth = video.videoWidth;
    const sourceHeight = video.videoHeight;
    if (!sourceWidth || !sourceHeight) return null;
    const scale = Math.min(1, MAX_SCAN_SIDE / Math.max(sourceWidth, sourceHeight));
    const width = Math.max(1, Math.round(sourceWidth * scale));
    const height = Math.max(1, Math.round(sourceHeight * scale));
    if (sampleCanvas.width !== width || sampleCanvas.height !== height) {
      sampleCanvas.width = width;
      sampleCanvas.height = height;
    }
    sampleCtx.drawImage(video, 0, 0, width, height);
    const rgba = sampleCtx.getImageData(0, 0, width, height).data;
    const gray = new Uint8Array(width * height);
    if (LITTLE_ENDIAN && rgba.byteOffset % 4 === 0) {
      const pixels = new Uint32Array(rgba.buffer, rgba.byteOffset, gray.length);
      for (let i = 0; i < gray.length; i += 1) {
        const pixel = pixels[i];
        gray[i] = (77 * (pixel & 255) + 150 * ((pixel >>> 8) & 255) + 29 * ((pixel >>> 16) & 255)) >> 8;
      }
    } else {
      for (let source = 0, target = 0; target < gray.length; source += 4, target += 1) {
        gray[target] = (77 * rgba[source] + 150 * rgba[source + 1] + 29 * rgba[source + 2]) >> 8;
      }
    }
    return { width, height, gray };
  }

  async function scanFrame() {
    if (!running || requestInFlight || video.readyState < HTMLMediaElement.HAVE_CURRENT_DATA) return;
    const now = performance.now();
    const interval = mode() === 'ar' ? 50 : 260;
    if (now - lastScanAt < interval || now < retryAfter) return;
    lastScanAt = now;

    const frame = grayFrame();
    if (!frame) return;
    const activeMode = mode();
    const requestGeneration = generation;
    const requestSessionId = sessionId;
    const controller = new AbortController();
    requestController = controller;
    requestInFlight = true;
    const started = performance.now();

    try {
      const url = new URL('/scan', window.location.origin);
      url.searchParams.set('width', String(frame.width));
      url.searchParams.set('height', String(frame.height));
      url.searchParams.set('mode', activeMode);
      url.searchParams.set('session_id', requestSessionId);
      const response = await fetch(url, {
        method: 'POST',
        headers: { 'Content-Type': 'application/octet-stream' },
        body: frame.gray,
        cache: 'no-store',
        signal: controller.signal
      });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      const payload = await response.json();
      if (payload?.ok !== true || !Array.isArray(payload.codes)) {
        throw new Error(payload?.error ? String(payload.error).slice(0, 120) : 'Risposta non valida');
      }
      if (!running || requestGeneration !== generation || activeMode !== mode()) return;
      currentCodes = payload.codes.map(normalizeCode).filter(Boolean);
      const detections = (Array.isArray(payload.detections) ? payload.detections : payload.codes)
        .map(normalizeCode).filter(Boolean);
      scanCount += 1;
      metrics.textContent = `${scanCount} frame analizzati · ${Math.round(performance.now() - started)} ms/risposta`;
      setStatus(detections.length ? `${detections.length} codice/i rilevati.` : 'Ricerca codici in corso.');
      renderResults();
      renderOverlay();
      window.dispatchEvent(new CustomEvent('miraOCR:codes', {
        detail: {
          codes: currentCodes.map((code) => ({ ...code })),
          detections: detections.map((code) => ({ ...code })),
          fullScan: typeof payload.full_scan === 'boolean' ? payload.full_scan : null,
          width: frame.width,
          height: frame.height,
          mode: activeMode
        }
      }));
    } catch (error) {
      if (controller.signal.aborted || !running || requestGeneration !== generation) return;
      retryAfter = performance.now() + 1500;
      setStatus(`Scansione non disponibile: ${error.message || error}`, true);
    } finally {
      if (requestController === controller) {
        requestController = null;
        requestInFlight = false;
      }
    }
  }

  function nextFrame() {
    if (!running) return;
    if (typeof video.requestVideoFrameCallback === 'function') {
      frameHandleKind = 'video';
      frameHandle = video.requestVideoFrameCallback(onVideoFrame);
    } else {
      frameHandleKind = 'animation';
      frameHandle = requestAnimationFrame(onVideoFrame);
    }
  }

  function onVideoFrame() {
    if (!running) return;
    void scanFrame();
    drawEncodedFrame();
    nextFrame();
  }

  function cancelFrame() {
    if (frameHandle === null) return;
    if (frameHandleKind === 'video' && typeof video.cancelVideoFrameCallback === 'function') {
      video.cancelVideoFrameCallback(frameHandle);
    } else if (frameHandleKind === 'animation') {
      cancelAnimationFrame(frameHandle);
    }
    frameHandle = null;
    frameHandleKind = '';
  }

  function stopCamera() {
    stopRecording();
    generation += 1;
    running = false;
    sessionId = null;
    cancelFrame();
    requestController?.abort();
    requestController = null;
    requestInFlight = false;
    if (stream) {
      stream.getTracks().forEach((track) => track.stop());
      stream = null;
    }
    video.pause();
    video.srcObject = null;
    stage.classList.remove('running');
    currentCodes = [];
    setButtons();
    setStatus('Camera ferma.');
    renderResults();
    renderOverlay();
  }

  async function startCamera() {
    if (running) return;
    if (!navigator.mediaDevices?.getUserMedia) {
      setStatus('La camera richiede un browser compatibile e un’origine sicura (localhost o HTTPS).', true);
      return;
    }
    startButton.disabled = true;
    setStatus('Apertura camera…');
    try {
      stream = await navigator.mediaDevices.getUserMedia({
        audio: false,
        video: { facingMode: { ideal: facingMode }, width: { ideal: 1920 }, height: { ideal: 1080 } }
      });
      video.srcObject = stream;
      await video.play();
      sessionId = newSessionId();
      running = true;
      generation += 1;
      lastScanAt = 0;
      retryAfter = 0;
      scanCount = 0;
      currentCodes = [];
      mirrorInput.checked = facingMode === 'user';
      video.style.transform = mirrorInput.checked ? 'scaleX(-1)' : '';
      metrics.textContent = '0 frame analizzati';
      stage.classList.add('running');
      setButtons();
      setStatus('Camera attiva. Inquadra un codice.');
      renderResults();
      renderOverlay();
      nextFrame();
    } catch (error) {
      stopCamera();
      const messages = {
        NotAllowedError: 'Accesso alla camera negato. Consenti il permesso nel browser.',
        NotFoundError: 'Nessuna camera disponibile.',
        NotReadableError: 'Camera occupata da un’altra applicazione.'
      };
      setStatus(messages[error?.name] || `Impossibile avviare la camera: ${error?.message || error}`, true);
    } finally {
      setButtons();
    }
  }

  startButton.addEventListener('click', () => { void startCamera(); });
  stopButton.addEventListener('click', stopCamera);
  recordButton.addEventListener('click', () => {
    if (recording) stopRecording();
    else startRecording();
  });
  switchButton.addEventListener('click', () => {
    stopCamera();
    facingMode = facingMode === 'environment' ? 'user' : 'environment';
    void startCamera();
  });
  mirrorInput.addEventListener('change', () => {
    video.style.transform = mirrorInput.checked ? 'scaleX(-1)' : '';
    renderOverlay();
  });
  modeInputs.forEach((input) => input.addEventListener('change', () => {
    generation += 1;
    if (running) sessionId = newSessionId();
    requestController?.abort();
    requestController = null;
    requestInFlight = false;
    currentCodes = [];
    lastScanAt = 0;
    renderResults();
    renderOverlay();
    if (running) setStatus(input.value === 'ar' ? 'Modalità realtà aumentata attiva.' : 'Modalità singolo codice attiva.');
  }));
  window.addEventListener('resize', renderOverlay);
  video.addEventListener('resize', renderOverlay);
  window.addEventListener('pagehide', stopCamera);
  setButtons();
  renderResults();
  renderOverlay();
})();
