'use strict';

/* =====================================================================
 * Zeylu – the website: share a screen with its sound, or watch one, with the least delay.
 *
 * No WebRTC. The picture and the sound go with our own protocol – the one the Windows and Mac
 * apps speak (native/core): H.265 HEVC and lossless sound (FLAC, the apps' own C++ code as
 * WebAssembly – ss-web.js), encrypted end to end with our own cryptography (X25519, AES-128-GCM – the
 * apps' C++ code too, as WebAssembly), every frame passed on the moment it is ready, through the server's
 * WebSocket (direct-web.js).
 * Signaling: a WebSocket to this site's server (/ws).
 * ===================================================================== */

const RES_TARGETS = { native: null, 2160: [3840, 2160], 1440: [2560, 1440], 1080: [1920, 1080], 720: [1280, 720] };
const RES_LABEL = { native: 'natív', 2160: '4K', 1440: '1440p', 1080: '1080p', 720: '720p' };
const CONTENT_HINT = { motion: 'motion', detail: 'detail', balanced: '' };
// format: the picture's – 'hevc' (H.265, the default) or 'lossless' (SLP1 RGB, every pixel exact: a fast network)
const DEFAULT_SETTINGS = { res: 'auto', fps: 'auto', kbps: 'auto', mode: 'motion', audio: true, audioSource: 'display', format: 'hevc' };
const SETTINGS_VERSION = 3; // older saved settings are dropped so everyone starts from the best defaults
const NUMERIC_SETTINGS = new Set(['fps', 'kbps']);
// "auto": the source's own size at 60 FPS (HEVC via WebCodecs; hardware and network determine actual frame rate)
const HW_TARGET = { res: 'native', fps: 60 };
const SW_TARGET = { res: 'native', fps: 60 };
// The picture's two formats (the sound is FLAC in both). The sharer chooses one; a viewer lists the ones it plays.
// A viewer that cannot play the chosen one is told why – it is never sent the other one instead.
const HEVC_PROFILE = 'hevc-flac-f32-v1';
const SLP1_PROFILE = 'slp1-flac-f32-v1'; // lossless: SLP1 RGB, our C++ codec as WebAssembly (ss-web.js)
const CODEC_OF = { [HEVC_PROFILE]: 'HEVC', [SLP1_PROFILE]: 'SLP1' };
const MAX_KBPS = 3000000; // network budget; HEVC Main high tier has a lower codec ceiling
const MAX_HEVC_KBPS = 800000;
const HEVC_OUTPUT_TIMEOUT_MS = 500;
const HEVC_CODECS = ['hev1.1.6.H186.B0', 'hev1.1.6.L153.B0', 'hev1.1.6.L120.B0'];
const HEVC_MAIN10_CODECS = ['hev1.2.4.H186.B0', 'hev1.2.4.L153.B0', 'hev1.2.4.L120.B0'];
// the same profiles as hvc1: some browsers answer only to that name (the frames stay Annex B either way –
// with no description given, a decoder takes them so)
const hvc1 = (codecs) => codecs.map((c) => c.replace(/^hev1/, 'hvc1'));
async function hevcDecoderConfig(codecs = HEVC_CODECS) {
  if (typeof VideoDecoder !== 'function') return null;
  for (const codec of [...codecs, ...hvc1(codecs)]) {
    const config = { codec, optimizeForLatency: true, hardwareAcceleration: 'prefer-hardware' };
    try { if ((await VideoDecoder.isConfigSupported(config)).supported) return config; } catch {}
  }
  return null;
}
const strictMedia = (data, profile) => Boolean(CODEC_OF[profile]) && data.profile === profile && data.codec === CODEC_OF[profile];
/** Sharer: the picture's format now – its media profile. */
const hostLossless = () => settings.format === 'lossless';
const hostProfile = () => (hostLossless() ? SLP1_PROFILE : HEVC_PROFILE);
const serverPlays = () => host.serverDirect && host.serverCodecs?.includes(CODEC_OF[hostProfile()]);
const plays = (caps, profile) => caps?.profile === profile || (Array.isArray(caps?.profiles) && caps.profiles.includes(profile));
// in an audio packet's sub (pair | channels << 4): the pair's sound is lossless – FLAC, our own encoder
// (native/common/lossless.cpp, here as WebAssembly): [this frame's length][this frame][the one before]
const LOSSLESS = 8;
// iPhone / iPad – iPadOS Safari presents itself as a Mac, the touch screen gives it away
const IS_IOS = /iPad|iPhone|iPod/.test(navigator.userAgent) || (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1);
const IS_MAC = !IS_IOS && /Macintosh/.test(navigator.userAgent);
const IS_SAFARI = /^((?!chrome|android|crios|fxios|edg).)*safari/i.test(navigator.userAgent);
// started from the home-screen icon (iOS / Android web app)
const STANDALONE = Boolean(window.matchMedia?.('(display-mode: standalone)').matches || navigator.standalone);
const SITE_URL = `${location.origin}${location.pathname}`;

const ERROR_TEXT = {
  auth: 'Hibás megosztási jelszó.',
  account: 'A szerver nem fogadta el a belépésedet. Jelentkezz ki a profilodnál, majd lépj be újra.',
  storage: 'A szerver nem tudta menteni a szoba beállításait. A korábbi beállítások maradtak érvényben. Ellenőrizd a szerver adattárát.',
  rate: 'Túl sok próbálkozás. Várj egy kicsit, és próbáld újra.',
  full: 'A szerver vagy a szoba megtelt. Próbáld újra később.',
  notfound: 'Ez a szoba nem létezik, vagy már bezárult.',
  dismissed: 'A megosztó minden nézőt kiléptetett. Ha újra nézni szeretnéd, nyisd meg ismét a szobát.',
  access: 'Ebbe a szobába jelszóval lehet belépni.',
  invite: 'Ez a meghívó lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól.',
  'invite-access': 'Ehhez a meghívóhoz jelszó vagy belépőkód tartozik.',
  offline: 'Nem sikerült elérni a szervert.',
  timeout: 'A szerver nem válaszolt időben.',
};
const errorText = (err) => ERROR_TEXT[err?.code] || err?.message || 'Ismeretlen hiba.';

const PATH_LABEL = { lan: 'helyi hálózat', internet: 'interneten át', relay: 'a szerveren át', turn: 'TURN relén át', tcp: 'a szerveren át' };
// why a viewer gets no picture (yet) – shown to both sides
const WHY_TEXT = {
  'viewer-browser': 'a néző böngészője túl régi (friss Chrome, Edge, Firefox vagy Safari kell)',
  server: 'a szerver frissítése szükséges',
  profile: 'a néző nem tudja lejátszani a választott képformátumot',
  hevc: 'a néző eszköze nem tud H.265-öt lejátszani – a megosztó a veszteségmentes képet választhatja',
  encoder: 'nincs használható kódoló vagy képrögzítés',
  udp: 'a két gép nem érte el egymást',
  'udp-blocked': 'semmilyen úton nem jött létre kapcsolat – tűzfal?',
  timeout: 'a kapcsolat nem jött létre időben',
  unavailable: 'az átvitel nem indult el',
  failed: 'a kapcsolat megszakadt',
  insecure: 'a kapcsolat nem igazolta a szoba kulcsát – valaki közbeállhatott',
};

/* ---------------------------- helpers ---------------------------- */

const $ = (sel) => document.querySelector(sel);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const clockNow = () => performance.timeOrigin + performance.now();
const evenPx = (x) => Math.max(2, Math.floor(x / 2) * 2);

// Storage can be missing or throw (private mode, blocked site data) – never let it break the page.
const store = {
  area(kind) { return kind === 'session' ? window.sessionStorage : window.localStorage; },
  get(key, fallback, kind) {
    try { const v = this.area(kind).getItem(key); return v == null ? fallback : JSON.parse(v); } catch { return fallback; }
  },
  set(key, value, kind) {
    try { this.area(kind).setItem(key, JSON.stringify(value)); } catch { /* storage unavailable */ }
  },
  remove(key, kind) {
    try { this.area(kind).removeItem(key); } catch { /* storage unavailable */ }
  },
};

const { base32, unbase32, parseCode, parseRoomKey, parseInvite, isPass, passText, e2eProof, e2eProofOk } = window.RoomKey; // (room-key.js)
const ACCOUNT = window.ScreenShareAccount; // the gate, the account and its computers (account.js)
const STARTS = window.ScreenSharePowerView; // „Indítás és BIOS” of those computers (power-view.js)

// remote control from the browser: paired devices only (remote-control.js – the apps' protocol)
const REMOTE = window.ScreenShareRemote;
const SOUND = window.ScreenShareSound; // where the sound is on its way, in words (sound-state.js)
const CONTROL_KINDS = new Set(['remote', 'gaming']);
const wasmCrypto = async () => (await window.ScreenShareWasm.load()).crypto;
const b64 = (bytes) => btoa(String.fromCharCode(...bytes));

const randomId = () => Array.from(crypto.getRandomValues(new Uint8Array(8)), (b) => b.toString(16).padStart(2, '0')).join('');

const reducedMotion = () => window.matchMedia?.('(prefers-reduced-motion: reduce)').matches;

/** `then`: run once the view is there (it can take the focus then). */
function showView(id, then) {
  const apply = () => {
    for (const el of document.querySelectorAll('[data-view]')) el.hidden = el.id !== id;
    document.body.classList.toggle('viewing', id === 'view-viewer');
    window.scrollTo(0, 0); // (each starts at its top, however far down the one before was)
    then?.();
  };
  // from one view to another: the browser crosses them over where it can (style.css: view-transition)
  const shown = document.querySelector('[data-view]:not([hidden])');
  if (!shown || shown.id === id || !document.startViewTransition || reducedMotion()) apply();
  else document.startViewTransition(apply);
}

/** A field that was wrong: it shakes (as the Mac's login). */
function shake(el) {
  if (!el?.animate || reducedMotion()) return;
  el.animate([{ transform: 'none' }, { transform: 'translateX(-10px)' }, { transform: 'translateX(9px)' }, { transform: 'translateX(-7px)' },
    { transform: 'translateX(5px)' }, { transform: 'translateX(-2px)' }, { transform: 'none' }], { duration: 480, easing: 'cubic-bezier(0.22, 1, 0.36, 1)' });
}

/** Plays a CSS animation (a class) again. */
function replay(el, cls) {
  el.classList.remove(cls);
  void el.offsetWidth; // (so the browser sees it gone first)
  el.classList.add(cls);
}

/** The glass cards catch the pointer's light (style.css: --mx, --my – it glides after the pointer). */
function glassLight() {
  if (!window.matchMedia?.('(hover: hover)').matches || reducedMotion()) return;
  for (const card of document.querySelectorAll('.card')) {
    card.addEventListener('pointermove', (e) => {
      const r = card.getBoundingClientRect();
      card.style.setProperty('--mx', `${(((e.clientX - r.left) / r.width) * 100).toFixed(1)}%`);
      card.style.setProperty('--my', `${(((e.clientY - r.top) / r.height) * 100).toFixed(1)}%`);
    });
    card.addEventListener('pointerleave', () => {
      card.style.removeProperty('--mx');
      card.style.removeProperty('--my');
    });
  }
}

let toastTimer;
let toastAbout = ''; // (what the message is about, where something else may say it instead: untoast)
/** A message is seen in full screen too: there the browser shows nothing but the element that fills it. */
function placeToast() {
  const home = document.fullscreenElement || document.webkitFullscreenElement || document.body;
  if ($('#toast').parentNode !== home) home.append($('#toast'));
}

function toast(message, kind = 'info', ms = 4000, about = '') {
  const el = $('#toast');
  toastAbout = about;
  placeToast();
  el.textContent = message;
  el.className = `toast show ${kind}`;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { el.className = 'toast'; }, ms);
}
function untoast(about) { if (toastAbout === about) $('#toast').className = 'toast'; }

/** A question in a box over the page. With `field` (what to type there) it resolves with what was typed, without it
 *  with true; left (Esc, Mégse): null. tick: what has to be confirmed first; careful: a key that is still down when it
 *  opens must not answer it – the way out has the focus. */
function ask({ title, text = '', field = null, secret = false, tick = '', ok, cancel = 'Mégse', danger = false, careful = false }) {
  const box = $('#ask');
  if (box.open) return Promise.resolve(null);
  const input = $('#askInput');
  $('#askTitle').textContent = title;
  $('#askText').textContent = text;
  $('#askText').hidden = !text;
  input.hidden = field === null;
  input.required = field !== null;
  input.type = secret ? 'password' : 'text';
  input.placeholder = field || '';
  input.setAttribute('aria-label', field || title);
  input.value = '';
  const confirm = $('#askTick input');
  $('#askTick').hidden = !tick;
  $('#askTick span').textContent = tick;
  confirm.checked = false;
  confirm.onchange = () => { $('#askOk').disabled = Boolean(tick) && !confirm.checked; };
  confirm.onchange();
  $('#askOk').textContent = ok;
  $('#askOk').className = `btn ${danger ? 'btn-danger' : 'btn-primary'}`;
  $('#askCancel').textContent = cancel;
  $('#askCancel').onclick = () => box.close('');
  return new Promise((resolve) => {
    box.returnValue = '';
    box.addEventListener('close', () => {
      const typed = input.value;
      input.value = '';
      resolve(box.returnValue !== 'ok' ? null : field === null ? true : typed);
    }, { once: true });
    box.showModal();
    if (careful) $('#askCancel').focus();
  });
}

/** The sharing password of a server that does not require accounts (REQUIRE_ACCOUNT) but has one: what an earlier
 *  version of the page kept, else what was typed in this tab. It goes as soon as a room opens without it. */
const SHARE_PASSWORD = 'ss-host-password';
const sharePassword = {
  get: () => store.get(SHARE_PASSWORD, '', 'session') || store.get(SHARE_PASSWORD, ''),
  keep: (pw) => store.set(SHARE_PASSWORD, pw, 'session'),
  drop() {
    store.remove(SHARE_PASSWORD, 'session');
    store.remove(SHARE_PASSWORD);
  },
};

const nf1 = new Intl.NumberFormat('hu-HU', { maximumFractionDigits: 1 });
function fmtKbps(kbps) {
  if (kbps == null || !isFinite(kbps)) return '–';
  return kbps >= 1000 ? `${nf1.format(kbps / 1000)} Mbit/s` : `${Math.round(kbps)} kbit/s`;
}
const fmtMs = (ms) => (ms == null || !isFinite(ms) ? '–' : `${Math.round(ms)} ms`);

function median(list) {
  if (!list.length) return null;
  const sorted = [...list].sort((a, b) => a - b);
  return sorted[Math.floor(sorted.length / 2)];
}

let audioCtx = null;
function ensureAudioCtx() {
  if (!audioCtx) {
    const Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return null;
    audioCtx = new Ctx({ latencyHint: 'interactive' });
  }
  if (audioCtx.state === 'suspended') audioCtx.resume().catch(() => {});
  return audioCtx;
}

/* --------------------------- signaling --------------------------- */

/**
 * WebSocket to /ws that reconnects by itself. `request()` sends a message and
 * resolves with the first reply of the given types (or rejects on an error reply).
 */
function createSignal({ onMessage, onOpen, onClose }) {
  let ws = null;
  let closed = false;
  let attempt = 0;
  let timer = null;
  const waiters = new Set();
  const openWaiters = new Set();

  function connect() {
    const socket = new WebSocket(`${location.origin.replace(/^http/, 'ws')}/ws`);
    ws = socket;
    socket.onopen = () => {
      attempt = 0;
      for (const w of openWaiters) w();
      openWaiters.clear();
      onOpen?.();
    };
    socket.onmessage = (e) => {
      let msg;
      try { msg = JSON.parse(e.data); } catch { return; }
      if (!msg || typeof msg !== 'object') return;
      for (const w of waiters) {
        if (w.match(msg)) { waiters.delete(w); w.settle(msg); return; }
      }
      onMessage(msg);
    };
    socket.onclose = () => {
      if (ws !== socket) return;
      ws = null;
      for (const w of waiters) w.fail(Object.assign(new Error('offline'), { code: 'offline' }));
      waiters.clear();
      if (closed) return;
      onClose?.();
      timer = setTimeout(connect, Math.min(10000, 500 * 2 ** attempt++));
    };
    socket.onerror = () => {};
  }
  connect();

  const api = {
    get open() { return ws?.readyState === WebSocket.OPEN; },
    send(msg) {
      if (ws?.readyState !== WebSocket.OPEN) return false;
      ws.send(JSON.stringify(msg));
      return true;
    },
    whenOpen(ms = 10000) {
      if (api.open) return Promise.resolve();
      return new Promise((resolve, reject) => {
        const done = () => { clearTimeout(t); resolve(); };
        const t = setTimeout(() => { openWaiters.delete(done); reject(Object.assign(new Error('offline'), { code: 'offline' })); }, ms);
        openWaiters.add(done);
      });
    },
    request(msg, okTypes, ms = 10000) {
      return new Promise((resolve, reject) => {
        const w = {
          match: (m) => okTypes.includes(m.t) || m.t === 'error',
          settle: (m) => {
            clearTimeout(w.timer);
            if (m.t === 'error') reject(Object.assign(new Error(m.code), { code: m.code }));
            else resolve(m);
          },
          fail: (err) => { clearTimeout(w.timer); reject(err); },
        };
        w.timer = setTimeout(() => { waiters.delete(w); reject(Object.assign(new Error('timeout'), { code: 'timeout' })); }, ms);
        waiters.add(w);
        if (!api.send(msg)) { waiters.delete(w); w.fail(Object.assign(new Error('offline'), { code: 'offline' })); }
      });
    },
    close() {
      closed = true;
      clearTimeout(timer);
      ws?.close();
    },
  };
  return api;
}

/* ------------------------ the transport ------------------------ */

const TCP_URL = `${location.origin.replace(/^http/, 'ws')}/direct`;
let DIRECT = null; // direct-web.js, once this browser is known to manage it
let canDirect = { ok: false }; // what it can do (direct-web.js supported())
let directReady = Promise.resolve();

/** Sharing: the screen, VideoFrame and our WebAssembly (the FLAC audio encoder, the cryptography) and the
 *  transport. null when it works, else why not. */
async function shareProblem() {
  if (!navigator.mediaDevices?.getDisplayMedia) return 'display';
  if (typeof VideoFrame !== 'function' || (!hostLossless() && typeof VideoEncoder !== 'function')) return 'encoder';
  await directReady;
  if (!canDirect.ok) return 'encoder';
  if (!hostLossless() && !(await hevcEncodeSupported())) return 'hevc';
  return null;
}

/** Can this browser encode H.265 at all (1080p60 at a modest rate, Annex B)? Asked before sharing, so the
 *  sharer learns it at once, not only when the first viewer connects. */
async function hevcEncodeSupported() {
  for (const codec of [...HEVC_CODECS, ...hvc1(HEVC_CODECS)]) {
    const config = { codec, width: 1920, height: 1080, framerate: 60, bitrate: 8_000_000, latencyMode: 'realtime', hevc: { format: 'annexb' } };
    try { if ((await VideoEncoder.isConfigSupported(config)).supported) return true; } catch {}
  }
  return false;
}

/* ============================== HOST ============================== */

const savedSettings = store.get('ss-settings', {});
const settings = { ...DEFAULT_SETTINGS, ...(savedSettings.v === SETTINGS_VERSION ? savedSettings : {}), v: SETTINGS_VERSION };

const host = {
  signal: null,
  password: '', // the server's sharing password, only where an account does not open a room
  code: null,
  token: null,
  key: null, // the room's own key (see room-key.js): in the link, never sent to the server
  permanent: false, // the server keeps the room (its code) for good, also after it starts again
  iceServers: [],
  serverDirect: false,
  video: null,
  audio: null,
  audioDenied: false, // macOS refused system audio recording
  captureRequest: 0, // a newer source choice or a pause supersedes a pending picker
  audioRequest: null,
  viewers: new Map(),
  seq: 0,
  statsTimer: null,
  meter: null,
  dims: '',
  previewOn: true,
  active: false,
  starting: false, // the screen picker is open, or the room is being asked for
  leaving: false, // signed out: the sharing is being ended
  tick: 0,
};

const isLive = () => Boolean(host.video && host.video.readyState === 'live');
const hwEncoding = () => direct.hw !== false; // until it is known: the GPU (VideoEncoder tells)
const autoTarget = () => (hwEncoding() ? HW_TARGET : SW_TARGET);
const captureFps = () => (settings.fps === 'auto' ? HW_TARGET.fps : settings.fps);

const RAW_AUDIO = { echoCancellation: false, noiseSuppression: false, autoGainControl: false };
const useDeviceAudio = () => settings.audio && settings.audioSource !== 'display';

// Audio from an input device instead of the shared screen (the Hangforrás list).
async function captureDeviceAudio(deviceId) {
  try {
    const stream = await navigator.mediaDevices.getUserMedia({ audio: { ...RAW_AUDIO, deviceId: { exact: deviceId } } });
    const track = stream.getAudioTracks()[0];
    track.contentHint = 'music';
    return track;
  } catch (err) {
    toast(`A kiválasztott hangforrás nem érhető el (${err.name}). Hang nélkül megy tovább.`, 'warn', 8000);
    return null;
  }
}

async function captureScreen(source = settings.audio ? settings.audioSource : null) {
  const request = host.captureRequest;
  const fps = captureFps();
  const video = { frameRate: { ideal: fps, max: fps }, cursor: 'always' };
  // Safari never shares the computer's sound, and a second try would no longer count as
  // a click (Safari refuses screen capture outside one): ask for the picture only.
  const audio = source === 'display' && !IS_SAFARI ? { ...RAW_AUDIO, suppressLocalAudioPlayback: false } : false;
  const extras = {
    systemAudio: audio ? 'include' : 'exclude',
    selfBrowserSurface: 'exclude',
    surfaceSwitching: 'include',
    monitorTypeSurfaces: 'include',
  };
  let stream;
  try {
    stream = await navigator.mediaDevices.getDisplayMedia({ video, audio, ...extras });
  } catch (err) {
    // Browsers without display-audio support may reject the audio constraints.
    if (!audio || (err.name !== 'TypeError' && err.name !== 'NotSupportedError')) throw err;
    stream = await navigator.mediaDevices.getDisplayMedia({ video, ...extras });
  }
  const videoTrack = stream.getVideoTracks()[0];
  let audioTrack = stream.getAudioTracks()[0] || null;
  videoTrack.contentHint = CONTENT_HINT[settings.mode];
  // macOS hands over an already ended track when "System Audio Recording" is refused
  const audioDenied = audioTrack?.readyState === 'ended';
  if (audioDenied) audioTrack = null;
  if (audioTrack) audioTrack.contentHint = 'music';
  const result = { video: videoTrack, audio: audioTrack, audioDenied };
  if (source && source !== 'display' && request === host.captureRequest) result.audio = await captureDeviceAudio(source);
  return result;
}

// Swap only the audio (another source picked while sharing).
function setHostAudio(track) {
  const old = host.audio;
  host.audio = track;
  if (old && old !== track) old.stop();
  updateDirectPipelines();
  startMeter(track);
  updateCaptureInfo();
}

async function populateAudioSources() {
  const select = $('#setAudioSource');
  if (!navigator.mediaDevices?.enumerateDevices) return;
  const inputs = (await navigator.mediaDevices.enumerateDevices()).filter((d) => d.kind === 'audioinput' && d.deviceId && d.deviceId !== 'default' && d.deviceId !== 'communications');
  const options = [new Option('Képernyő / rendszerhang', 'display')];
  inputs.forEach((d, i) => options.push(new Option(d.label || `Hangbemenet ${i + 1}`, d.deviceId)));
  if (settings.audioSource !== 'display' && !inputs.some(d => d.deviceId === settings.audioSource)) {
    options.push(new Option(host.audio?.label || 'Korábban kiválasztott hangbemenet', settings.audioSource));
  }
  if (!inputs.some((d) => d.label)) options.push(new Option('Eszközök listázása…', 'list'));
  select.replaceChildren(...options);
  select.value = settings.audioSource;
}

// Do not transmit the old input while the picker is open. If the picker is
// cancelled, keep the old selection but require an explicit audio opt-in.
async function switchAudioSource(source) {
  const request = ++host.captureRequest;
  host.audioRequest = request;
  // A pause, a reload or a second screen picker during this prompt must
  // not restart the old microphone using its saved preference.
  settings.audio = false;
  store.set('ss-settings', settings);
  $('#setAudio').checked = false;
  setHostAudio(null);
  let tracks, input;
  try {
    if (source === 'display') tracks = await captureScreen(source);
    else input = await captureDeviceAudio(source);
  } catch (err) {
    if (request !== host.captureRequest) return;
    showCaptureError(err, (text) => toast(text, 'error', 8000));
  }
  if (request !== host.captureRequest || !isLive()) {
    tracks?.video.stop();
    tracks?.audio?.stop();
    input?.stop();
    return;
  }
  host.audioRequest = null;
  settings.audio = Boolean(tracks || input);
  if (settings.audio) settings.audioSource = source;
  store.set('ss-settings', settings);
  $('#setAudioSource').value = settings.audioSource;
  $('#setAudio').checked = settings.audio;
  if (tracks) setHostTracks(tracks);
  else setHostAudio(input || null);
}

async function onAudioSourceChange(e) {
  const value = e.target.value;
  if (value === 'list') {
    // device names are only visible after an audio permission
    try {
      const s = await navigator.mediaDevices.getUserMedia({ audio: true });
      s.getTracks().forEach((t) => t.stop());
    } catch { /* permission refused */ }
    await populateAudioSources();
    return;
  }
  if (isLive() && (settings.audio || host.audioRequest === host.captureRequest)) return switchAudioSource(value);
  ++host.captureRequest;
  settings.audioSource = value;
  store.set('ss-settings', settings);
}

function hostSignal() {
  if (!host.signal) {
    host.signal = createSignal({
      onMessage: onHostMessage,
      onOpen: () => { if (host.code && host.active) reclaimRoom(); },
      onClose: () => { if (host.code) setSignalStatus('Megszakadt a kapcsolat a szerverrel, újracsatlakozás…', 'warn'); },
    });
  }
  return host.signal;
}

/** Asks for the room on a signed-in connection: the account opens it. Only a server that does not require accounts
 *  but has a sharing password wants that instead: the kept one, else asked – until it is right, or left. */
async function requestRoom(signal, room) {
  const tryWith = (password) => signal.request({ t: 'host', ...(password ? { password } : {}), ...room }, ['hosted']);
  try {
    const res = await tryWith('');
    host.password = '';
    if (res.code !== room.resume?.code) sharePassword.drop(); // (a room taken back with its token says nothing about that)
    return res;
  } catch (err) {
    if (err.code !== 'auth') throw err;
  }
  let password = sharePassword.get();
  for (let wrong = false; ; wrong = true) {
    password ||= await ask({
      title: wrong ? 'Hibás megosztási jelszó' : 'Ehhez a szerverhez még jelszó kell',
      text: 'Ezen a szerveren böngészőből csak a megosztási jelszavával lehet megosztani.',
      field: 'megosztási jelszó', secret: true, ok: 'Megosztás',
    });
    if (!password) throw Object.assign(new Error('auth'), { code: 'auth', left: true });
    try {
      const res = await tryWith(password);
      host.password = password;
      sharePassword.keep(password);
      return res;
    } catch (err) {
      if (err.code !== 'auth') throw err;
      sharePassword.drop();
      password = '';
    }
  }
}

/** The connection the room will be opened on, signed in – nothing of the room itself yet. */
async function connectHost() {
  const signal = hostSignal();
  await signal.whenOpen(8000);
  await ACCOUNT.signIn(signal);
  return signal;
}

/** Nothing is shared from this tab after all: its connection goes, the tab can watch. */
function dropHostSignal() {
  host.signal?.close();
  host.signal = null;
}

async function openRoom(signal) {
  // the last room, if it can still be there (the server keeps one 10 minutes for its sharer): the same
  // code and link again – after a reload, a closed tab, the browser started again
  // a permanent room: always the same one (its code, token and key kept on this computer for good)
  // (unticked: the permanent room is taken back once more and becomes a normal one – it closes as they do)
  const permanent = $('#permanentRoom').checked;
  const kept = store.get('ss-permanent-room', null);
  const recent = store.get('ss-host-room', null);
  const saved = kept || (recent && Date.now() - (recent.at || 0) < ROOM_KEEP_MS ? recent : null);
  const resume = saved ? { code: saved.code, token: saved.token } : null;
  host.key = (resume && unbase32(saved.key || '')) || null;
  if (host.key?.length !== 16) host.key = crypto.getRandomValues(new Uint8Array(16));
  const res = await requestRoom(signal, { resume: resume || undefined, name: chatName(), permanent, access: '' });
  host.permanent = permanent;
  if (!permanent) store.remove('ss-permanent-room');
  applyHosted(res);
}

// After a lost server connection: take the room back with its token (the account – or the password – opens a new one if it is gone).
async function reclaimRoom() {
  try {
    await ACCOUNT.signIn(host.signal).catch(() => {});
    const res = await host.signal.request({ t: 'host', ...(host.password ? { password: host.password } : {}), resume: { code: host.code, token: host.token }, name: chatName(), permanent: host.permanent, access: '' }, ['hosted']);
    const changed = res.code !== host.code;
    applyHosted(res);
    if (changed) toast('A korábbi szoba lejárt, új link készült – küldd el újra a nézőknek.', 'warn', 8000);
  } catch (err) {
    setSignalStatus(`Nem sikerült visszacsatlakozni a szobához: ${errorText(err)}`, 'warn');
  }
}

const ROOM_KEEP_MS = 10 * 60 * 1000; // as long as the server waits for a sharer

/** The room, for coming back to it: kept on this computer while sharing (the time says how fresh). */
function keepRoom() {
  if (!host.code || !host.token) return;
  const room = { code: host.code, token: host.token, key: base32(host.key), at: Date.now() };
  store.set('ss-host-room', room);
  if (host.permanent) store.set('ss-permanent-room', room);
}

function applyHosted(res) {
  host.code = res.code;
  host.token = res.token;
  host.closeAck = res.closeAck === true;
  host.iceServers = res.iceServers || [];
  host.serverDirect = res.direct === true;
  // the pictures the server negotiates (an older one lists none: only the lossless one)
  host.serverCodecs = Array.isArray(res.codecs) ? res.codecs : ['SLP1'];
  keepRoom();
  $('#roomCode').textContent = res.code;
  $('#roomLink').value = `${SITE_URL}#${res.code}.${base32(host.key)}`;
  $('#btnCopy').disabled = false;
  $('#btnDismiss').disabled = false;
  $('#btnClose').textContent = host.permanent ? 'Megosztás befejezése' : 'Szoba bezárása';
  $('#btnDeleteRoom').hidden = !host.permanent;
  setSignalStatus(serverPlays() ? 'Kapcsolódva. A linkkel vagy a kóddal az nézheti, akinek van fiókja.' : `A nézők nem kapnak képet: ${WHY_TEXT.server}`, serverPlays() ? 'ok' : 'warn');
  host.signal.send({ t: 'state', live: isLive() });
  const present = new Set((res.viewers || []).map((v) => v.id));
  for (const id of [...host.viewers.keys()]) if (!present.has(id)) dropViewer(id);
  for (const v of res.viewers || []) { ensureViewer(v.id, v.caps, v.name); markGuest(v); }
  hostChat().joined(res, 'host');
  $('#btnInvite').disabled = false;
  $('#inviteOnly').disabled = false;
  renderInvites(res.invites, res.inviteOnly);
}

/* ------------------------------------------------------------ temporary invitations (sharer) */

// A guest came in with a temporary invitation: it only watches (the list says so).
function markGuest(msg) {
  const v = host.viewers.get(msg.id);
  if (!v || msg.guest !== true) return;
  v.guest = true;
  renderViewers();
}

function createInvite(e) {
  e.preventDefault();
  if (!host.signal || !host.code) return;
  const numeric = $('#inviteNumeric').checked;
  let ttl = Number($('#inviteTtl').value);
  if ($('#inviteTtl').value === 'custom') {
    const minutes = Math.round(Number($('#inviteCustom').value));
    if (!(minutes >= 5 && minutes <= 7 * 24 * 60)) return toast('Egyéni érvényesség: 5 perctől 7 napig (10080 perc).', 'error', 4000);
    ttl = minutes * 60;
  }
  host.signal.send({
    t: 'invite', ttl, uses: Number($('#inviteUses').value), viewers: Number($('#inviteViewers').value),
    label: $('#inviteLabel').value, ...(numeric ? { numeric: true } : {}), ...($('#inviteShort').checked ? { short: true } : {}),
  });
}

function inviteFormChanged() {
  $('#inviteCustomField').hidden = $('#inviteTtl').value !== 'custom';
}

function showNewInvite(msg) {
  if (typeof msg.token !== 'string') return;
  $('#inviteLink').value = `${SITE_URL}#${host.code}.${base32(host.key)}~${msg.token}`;
  $('#inviteNew').hidden = false;
  $('#inviteNewHint').hidden = false;
  const code = typeof msg.code === 'string' && /^[0-9]{6}$/.test(msg.code) ? msg.code : '';
  $('#inviteCodeValue').textContent = code;
  $('#inviteCode').hidden = !code;
  const pass = typeof msg.pass === 'string' && isPass(msg.pass) ? msg.pass : '';
  $('#invitePassValue').textContent = pass && passText(pass);
  $('#invitePass').hidden = $('#invitePassHint').hidden = !pass;
  $('#inviteLabel').value = '';
  toast('Kész a meghívó – másold ki, és küldd el.', 'info', 3000);
}

const fmtUntil = (ms) => new Date(ms).toLocaleString('hu-HU', { month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit' });

function renderInvites(list = [], only = false) {
  $('#inviteOnly').checked = Boolean(only);
  const rows = (Array.isArray(list) ? list : []).map((inv) => {
    const li = document.createElement('li');
    const text = document.createElement('span');
    const who = document.createElement('strong');
    who.textContent = inv.label || 'Meghívó';
    const left = inv.uses == null ? 'korlátlan' : `még ${inv.uses} belépés`;
    const until = inv.expires == null ? 'a megosztás végéig' : `${fmtUntil(inv.expires)}-ig`;
    const guard = inv.numeric ? ' · belépőkóddal' : inv.access ? ' · jelszóval' : '';
    text.append(who, ` · ${until} · ${left} · ${inv.watching || 0}/${inv.viewers} néz${inv.short ? ' · beírható kóddal is' : ''}${guard}`);
    const revoke = document.createElement('button');
    revoke.type = 'button';
    revoke.className = 'btn btn-sm';
    revoke.textContent = 'Visszavonás';
    revoke.addEventListener('click', () => host.signal?.send({ t: 'revoke', id: inv.id }));
    li.append(text, revoke);
    return li;
  });
  $('#inviteList').replaceChildren(...rows);
}

async function startHosting(e) {
  e?.preventDefault();
  if (host.starting) return; // (the picker is open already)
  host.starting = true;
  try {
    await startSharing();
  } finally {
    host.starting = false;
  }
}

async function startSharing() {
  $('#shareError').hidden = true;
  ensureAudioCtx(); // must happen inside the click gesture
  const capture = captureScreen(); // the screen picker needs the gesture: start it right away
  // Meanwhile the connection and the sign-in. The room is asked for only once there is a picture to share: taking
  // it ends the sharing another tab runs in the same room – a picker left with Cancel must change nothing.
  const connected = connectHost();
  connected.catch(() => {}); // handled below once the picker settles

  let tracks;
  try {
    tracks = await capture;
  } catch (err) {
    dropHostSignal();
    showCaptureError(err, showShareError);
    return;
  }
  try {
    await openRoom(await connected);
  } catch (err) {
    tracks.video.stop();
    tracks.audio?.stop();
    dropHostSignal();
    if (err.code === 'account-auth') signInAgain();
    else if (!err.left) showShareError(errorText(err));
    return;
  }

  store.set('ss-room-options', { permanent: host.permanent }); // (kept as the apps keep it)

  host.active = true;
  showView('view-host');
  window.addEventListener('beforeunload', confirmLeave);
  setHostTracks(tracks);
  if (!isLive()) pauseSharing(); // (stopped in the browser's own bar meanwhile)
  if (!host.statsTimer) host.statsTimer = setInterval(hostStatsTick, 1000);
}

const PERMISSION_TEXT = IS_MAC
  ? 'A macOS nem engedi a képernyőfelvételt. Rendszerbeállítások → Adatvédelem és biztonság → Képernyőfelvétel (újabb macOS-en: Képernyő- és rendszerhangfelvétel) → kapcsold be a böngészőt, majd indítsd újra.'
  : 'Az operációs rendszer nem engedi a képernyőfelvételt – nézd meg az adatvédelmi beállításokat.';

function showCaptureError(err, show) {
  if (err.name === 'NotAllowedError' && /by system/i.test(err.message)) show(PERMISSION_TEXT);
  else if (err.name !== 'NotAllowedError' && err.name !== 'AbortError') show(`A megosztás nem indult el: ${err.message}`);
}

function showShareError(text) {
  const el = $('#shareError');
  el.textContent = text;
  el.hidden = false;
}

function setSignalStatus(text, kind = '') {
  const el = $('#signalStatus');
  el.textContent = text;
  el.className = `hint ${kind}`;
}

function onHostMessage(msg) {
  switch (msg.t) {
    case 'viewer': ensureViewer(msg.id, msg.caps, msg.name); markGuest(msg); break;
    case 'invite': showNewInvite(msg); break;
    case 'invites': renderInvites(msg.list, msg.only); break;
    case 'error':
      if (msg.code === 'invite-limit') toast('Egy szobához legfeljebb 20 meghívó lehet. Vonj vissza egyet.', 'warn', 5000);
      else if (msg.code === 'invite-bad') toast('A meghívó beállításai érvénytelenek.', 'warn', 4000);
      else if (msg.code === 'kind') toast('Távoli vezérlés módban nincs meghívó: oda csak párosított eszközök léphetnek be.', 'warn', 5000);
      else if (msg.code === 'storage') toast(ERROR_TEXT.storage, 'warn', 8000);
      break;
    case 'viewer-name': {
      const v = host.viewers.get(msg.id);
      if (v && typeof msg.name === 'string') { v.name = msg.name; renderViewers(); }
      break;
    }
    case 'chat': hostChat().message(msg, 'host'); break;
    case 'chat-limit': chatTooFast(); break;
    case 'viewer-left': dropViewer(msg.id); break;
    case 'account': if (!msg.user) ACCOUNT.ended(msg); break; // (signed out on another tab or device)
    case 'signal': onViewerSignal(msg.from, msg.data); break;
    case 'direct': onDirectSession(msg); break;
    case 'count': $('#viewerCount').textContent = String(msg.n); break;
    case 'closed': // (its account gave the permanent room up – here, or on another device)
      store.remove('ss-permanent-room');
      store.set(HOME_NOTE, 'A szobát törölték, ezért a megosztás véget ért.', 'session');
      host.code = null;
      pauseSharing();
      leaveHost();
      break;
    case 'replaced':
      host.code = null;
      $('#btnDismiss').disabled = true;
      stopTracks();
      for (const id of [...host.viewers.keys()]) dropViewer(id);
      window.removeEventListener('beforeunload', confirmLeave);
      toast('A szobát egy másik ablakban vetted át – itt leállt a megosztás.', 'warn', 8000);
      setSignalStatus('A szobát egy másik ablak vette át.', 'warn');
      break;
    default: break;
  }
}

/* ---- the viewers ---- */

function ensureViewer(id, caps, name) {
  let v = host.viewers.get(id);
  if (v && typeof name === 'string' && name) v.name = name;
  if (v?.direct && !['failed', 'lost', 'closed'].includes(v.direct.state)) return;
  if (!v) {
    v = { id, n: ++host.seq, caps: caps || null, name: typeof name === 'string' ? name : '', stats: null, direct: null, remote: null };
    host.viewers.set(id, v);
  }
  if (!v.caps?.direct || !serverPlays() || !plays(v.caps, hostProfile())) {
    // an old browser (or an old server), or a viewer that cannot play the chosen format: it is told why
    // (never given the other format instead)
    v.unsupported = true;
    v.directWhy = !serverPlays() ? 'server' : !v.caps?.direct ? 'viewer-browser' : hostLossless() ? 'profile' : 'hevc';
    host.signal.send({ t: 'signal', to: v.id, data: { type: 'unsupported', why: v.directWhy } });
  } else {
    startDirectViewer(v);
  }
  renderViewers();
}

function dropViewer(id) {
  const v = host.viewers.get(id);
  if (!v) return;
  clearTimeout(v.retryTimer);
  host.viewers.delete(id);
  stopDirectViewer(v);
  updateDirectPipelines();
  renderViewers();
}

async function onViewerSignal(id, data) {
  const v = host.viewers.get(id);
  if (!v || !data || typeof data !== 'object') return;
  if (data.type === 'recall') {
    if (!v.unsupported && Date.now() - (v.createdAt || 0) > 3000) startDirectViewer(v);
    return;
  }
  if (data.session !== v.session) return;
  if (data.type === 'direct-answer' && v.direct?.state === 'connecting') {
    if (!strictMedia(data, v.direct.profile)) return directFailed(v, 'profile');
    // a viewer with the link proves it holds the room's key – then the key is in the keys too; a wrong proof
    // is someone in between. (Without one: a viewer that typed only the code – unchecked.)
    const d = v.direct;
    let psk;
    if (typeof data.proof === 'string') {
      const ok = await e2eProofOk(host.key, 'viewer', v.session, data.pub, data.proof);
      if (v.direct !== d || d.state !== 'connecting') return;
      if (!ok) {
        directFailed(v, 'insecure');
        return;
      }
      psk = host.key;
    }
    d.verified = Boolean(psk);
    DIRECT.connect(v.id, { pub: data.pub, cands: data.cands, tcp: data.tcp === true, aead: data.aead, psk });
  } else if (data.type === 'direct-fail') {
    directFailed(v, typeof data.why === 'string' && WHY_TEXT[data.why] ? data.why : 'failed');
  } else if (data.type === 'stats') {
    const num = (x) => (Number.isFinite(x) && x >= 0 && x < 1e6 ? x : null);
    v.remote = { lat: num(data.lat), fps: num(data.fps), loss: num(data.loss), measured: data.measured === true };
  }
}

/* ---- capture lifecycle ---- */

function setHostTracks({ video, audio, audioDenied = false }) {
  const old = [host.video, host.audio];
  Object.assign(host, { video, audio, audioDenied });
  video.addEventListener('ended', () => { if (host.video === video) pauseSharing(); });
  for (const t of old) if (t && t !== video && t !== audio) t.stop();

  direct.forceKey = true;
  updateDirectPipelines();

  host.dims = '';
  if (host.previewOn) $('#preview').srcObject = new MediaStream([video]);
  $('#previewPaused').hidden = true;
  $('#liveBadge').classList.remove('off');
  $('#liveBadge').textContent = 'ÉLŐ';
  $('#btnStop').hidden = false;
  host.signal?.send({ t: 'state', live: true });
  startMeter(audio);
  updateCaptureInfo();
  renderViewers();
}

function stopTracks() {
  ++host.captureRequest;
  $('#setAudioSource').value = settings.audioSource;
  host.video?.stop();
  host.audio?.stop();
  host.video = null;
  host.audio = null;
  stopMeter();
}

function pauseSharing() {
  stopTracks();
  updateDirectPipelines();
  $('#preview').srcObject = null;
  $('#previewPaused').hidden = false;
  $('#liveBadge').classList.add('off');
  $('#liveBadge').textContent = 'SZÜNETEL';
  $('#btnStop').hidden = true;
  $('#captureInfo').textContent = '';
  $('#audioStatus').textContent = '';
  host.signal?.send({ t: 'state', live: false });
  renderViewers();
}

async function switchSource() {
  ensureAudioCtx();
  const request = ++host.captureRequest;
  $('#setAudioSource').value = settings.audioSource;
  try {
    const tracks = await captureScreen();
    if (request !== host.captureRequest) {
      tracks.video.stop();
      tracks.audio?.stop();
      return;
    }
    setHostTracks(tracks);
  } catch (err) {
    if (request === host.captureRequest) showCaptureError(err, (text) => toast(text, 'error', 8000));
  }
}

/** Everyone watching is sent out; the sharing goes on, in an empty room. (A pause leaves them in: they see it go on.)
 *  Nobody comes back by itself – the server turns their pages away until they open the room again. */
async function dismissViewers() {
  if (!host.code || !host.signal) return;
  if (!(await ask({
    title: 'Kilépteted az összes nézőt?',
    text: 'Mindenki azonnal kilép, és a megosztásod folytatását sem látja magától: ahhoz újra be kell lépnie. (Szüneteltetéskor a nézők bent maradnak.)',
    ok: 'Mindenki kiléptetése', danger: true,
  }))) return;
  const button = $('#btnDismiss');
  button.disabled = true;
  try {
    await host.signal.request({ t: 'dismiss', ack: true }, ['dismiss-ok']);
    toast('Minden néző kilépett.');
  } catch (err) {
    toast(`A nézőket nem sikerült kiléptetni. ${errorText(err)}`, 'error', 8000);
  } finally {
    button.disabled = !host.code;
  }
}

/** The sharing ends, the room with it. `signedOut`: the account it ran with is gone – no question then, and the gate says so. */
async function closeRoom(signedOut = '') {
  if (!signedOut && host.viewers.size && !(await ask(host.permanent
    ? { title: 'Befejezed a megosztást?', text: 'Minden néző kilép, és a következő megosztásodat csak akkor látja, ha újra belép. Az állandó szoba kódja megmarad.', ok: 'Megosztás befejezése', danger: true }
    : { title: 'Bezárod a szobát?', text: 'Minden néző kilép.', ok: 'Szoba bezárása', danger: true }))) return;
  if (signedOut) store.set(GATE_NOTE, signedOut, 'session');
  const button = $('#btnClose');
  button.disabled = true;
  pauseSharing();
  if (host.closeAck && host.code) {
    try {
      await host.signal.request({ t: 'close', ack: true }, ['close-ok']);
    } catch (err) {
      if (signedOut) return leaveHost();
      button.disabled = false;
      const why = err.code === 'storage' ? 'A szerver nem tudta menteni a változást.' : errorText(err);
      setSignalStatus('A megosztás leállt, de a szoba bezárását a szerver nem igazolta. ' + why + ' Próbáld újra.', 'warn');
      return;
    }
  } else {
    host.signal?.send({ t: 'close' });
  }
  leaveHost();
}

function leaveHost() {
  host.active = false;
  window.removeEventListener('beforeunload', confirmLeave);
  store.remove('ss-host-room');
  for (const id of [...host.viewers.keys()]) dropViewer(id);
  setTimeout(() => { location.href = location.pathname; }, 200);
}

function confirmLeave(e) {
  if (!host.viewers.size) return;
  e.preventDefault();
  e.returnValue = '';
}

// What "Automatikus" picked for this machine, in words.
function renderAutoProfile() {
  const t = autoTarget();
  const res = settings.res === 'auto' ? t.res : settings.res;
  const fps = settings.fps === 'auto' ? t.fps : settings.fps;
  const why = hostLossless() ? 'veszteségmentes RGB (C++ WebAssembly)' : 'H.265 WebCodecs';
  $('#autoProfile').textContent = `Most: ${RES_LABEL[res] || res} · ${fps} FPS · ${fmtKbps(directTargetKbps())} – ${why}.`;
}

function updateCaptureInfo() {
  const s = host.video?.getSettings?.() || {};
  const cfg = direct.video?.config;
  const w = cfg?.width || s.width;
  const h = cfg?.height || s.height;
  const fps = Math.round(cfg?.framerate || s.frameRate || captureFps());
  $('#captureInfo').textContent = w && h ? `${w}×${h} · ${fps} FPS` : '';
  renderAutoProfile();

  const el = $('#audioStatus');
  if (!host.video) {
    el.textContent = '';
  } else if (host.audioRequest === host.captureRequest) {
    el.textContent = 'Hangforrás váltása folyamatban. Addig a nézők nem kapnak hangot.';
    el.className = 'hint';
  } else if (host.audio && !direct.canEncodeAudio) {
    el.textContent = 'Ez a böngésző nem tud hangot küldeni: a nézők hang nélkül kapják a képet. Hanghoz oszd meg friss Chrome-ból, Edge-ből vagy az asztali alkalmazásból.';
    el.className = 'hint warn';
  } else if (host.audio) {
    const quiet = { silent: ' Most nem szól semmi.', listening: ' A böngésző most nem ad át hangot. Lehet, hogy nem szól semmi.' };
    el.textContent = direct.audio?.error || (direct.audio?.flac
      ? `Hang: ${direct.audio.flac.rate} Hz, ${direct.audio.flac.channels} csatorna (böngészős rögzítés).${quiet[ownSound().state] || ''}`
      : 'Hangforrás csatlakoztatva.');
    el.className = direct.audio?.error ? 'hint warn' : 'hint ok';
  } else if (!settings.audio) {
    el.textContent = 'A nézők nem kapnak hangot. Az indításhoz jelöld be a „Hang megosztása” négyzetet.';
    el.className = 'hint';
  } else {
    if (useDeviceAudio()) {
      el.textContent = 'A kiválasztott hangforrás nem érhető el – válassz másikat a Hangforrás listában.';
    } else if (host.audioDenied) {
      el.textContent = 'A macOS nem engedi a rendszerhangot: Rendszerbeállítások → Adatvédelem és biztonság → Képernyő- és rendszerhangfelvétel → kapcsold be a böngészőt, majd indítsd újra.';
    } else if (IS_SAFARI) {
      el.textContent = 'A Safari a gép hangját nem tudja megosztani. Hanghoz válassz egy hangbemenetet a Hangforrás listában, vagy oszd meg Chrome-ból / a Mac alkalmazásból (az a teljes rendszerhangot viszi).';
    } else if (IS_MAC) {
      el.textContent = 'Nincs hang. A Mac teljes rendszerhangjához használd a Zeylu alkalmazást (semmit nem kell mellé telepíteni). Böngészőből egy lap hangja megosztható: Forrás váltása → „Chrome-lap” fül → lap hangjának megosztása.';
    } else {
      el.textContent = s.displaySurface === 'window'
        ? 'Nincs hang: ablak megosztásakor a Windows nem ad hangot. Válts „Teljes képernyő”-re, és pipáld be a „Rendszerhang megosztása” opciót.'
        : 'Nincs hang! A Forrás váltása gombbal válaszd újra a képernyőt, és pipáld be a „Rendszerhang megosztása” (vagy lapnál a lap hangja) opciót.';
    }
    el.className = 'hint warn';
  }
}

function startMeter(track) {
  stopMeter();
  const ctx = track && ensureAudioCtx();
  if (!ctx) return;
  const src = ctx.createMediaStreamSource(new MediaStream([track]));
  const analyser = ctx.createAnalyser();
  analyser.fftSize = 1024;
  src.connect(analyser); // analysis only – never routed to the speakers
  const buf = new Float32Array(analyser.fftSize);
  const bar = $('#audioMeter');
  let level = 0;
  const loop = () => {
    analyser.getFloatTimeDomainData(buf);
    let peak = 0;
    for (let i = 0; i < buf.length; i++) peak = Math.max(peak, Math.abs(buf[i]));
    level = Math.max(peak, level * 0.9);
    bar.style.transform = `scaleX(${Math.min(1, level * 1.4).toFixed(3)})`;
    host.meter.raf = requestAnimationFrame(loop);
  };
  host.meter = { src, raf: requestAnimationFrame(loop) };
}

function stopMeter() {
  if (!host.meter) return;
  cancelAnimationFrame(host.meter.raf);
  host.meter.src.disconnect();
  host.meter = null;
  $('#audioMeter').style.transform = 'scaleX(0)';
}

function updateSetting(key, value) {
  if (key === 'audio') {
    if (value && isLive()) return switchAudioSource($('#setAudioSource').value);
    ++host.captureRequest;
  }
  settings[key] = value;
  store.set('ss-settings', settings);
  if (key === 'fps' && isLive()) {
    const fps = captureFps();
    host.video.applyConstraints({ frameRate: { ideal: fps, max: fps } }).catch(() => {});
  }
  if (key === 'mode' && host.video) host.video.contentHint = CONTENT_HINT[value];
  if (key === 'kbps' && direct.kbps) { direct.kbps = Math.min(maxKbps(), directTargetKbps()); DIRECT?.bitrate(direct.kbps * 1000); } // (fixed: what was set)
  if (key === 'format' || (key === 'res' && direct.failed)) switchHostFormat();
  if (key === 'audio' && !value) return setHostAudio(null);
  updateCaptureInfo();
}

function hostStatsTick() {
  if (Date.now() - (host.keptAt || 0) > 10000) { // (still sharing: the room is fresh to come back to)
    host.keptAt = Date.now();
    keepRoom();
  }
  const s = host.video?.getSettings?.() || {};
  const dims = `${s.width}x${s.height}`;
  if (isLive() && dims !== host.dims) {
    host.dims = dims;
    updateCaptureInfo();
  }
  for (const v of host.viewers.values()) {
    v.stats = v.direct ? directStats(v) : null;
    if (v.stats && host.tick % 2 === 0) {
      const { encodeMs, hw } = v.stats;
      host.signal?.send({ t: 'signal', to: v.id, data: { type: 'stats', session: v.session, encodeMs, hw, encoder: hostLossless() ? 'SLP1 RGB lossless' : 'H.265 HEVC', codec: CODEC_OF[hostProfile()] } });
    }
  }
  host.tick++;
  renderViewers();
  renderEncoderStatus();
  updateCaptureInfo();
}

function renderEncoderStatus() {
  const el = $('#encoderStatus');
  const pipe = direct.video;
  if (!isLive() || !pipe?.config) {
    el.textContent = direct.failed ? `A kép nem kódolható: ${direct.failed}` : `Az első néző csatlakozásakor indul a ${hostLossless() ? 'veszteségmentes RGB' : 'H.265'}-kódolás.`;
    el.className = direct.failed ? 'hint warn' : 'hint';
    return;
  }
  const ms = pipe.encodeMs != null ? ` · ${nf1.format(pipe.encodeMs)} ms/kép` : '';
  const size = `${pipe.config.width}×${pipe.config.height}`;
  el.textContent = pipe.lossless
    ? `SLP1 RGB · veszteségmentes · ${size} · ${fmtKbps(pipe.config.bitrate / 1000)} keret${ms}. Kihagyott képkockák (ütemezés): ${pipe.skipped}.`
    : `H.265 HEVC · ${size} · ${fmtKbps(pipe.config.bitrate / 1000)} célbitráta${ms}. Kihagyott képkockák (ütemezés): ${pipe.skipped}.`;
  el.className = 'hint ok';
}

function renderViewers() {
  const rows = [];
  const seen = host.seenViewers || new Set();
  for (const [id, v] of host.viewers) {
    const li = document.createElement('li');
    if (!seen.has(id)) li.className = 'new'; // (comes in: style.css – the others stay still)
    const head = document.createElement('div');
    head.className = 'viewer-head';
    const name = document.createElement('span');
    name.textContent = v.name || `Néző #${v.n}`;
    if (v.guest) {
      const tag = document.createElement('span');
      tag.className = 'viewer-guest';
      tag.textContent = 'vendég, csak néz';
      name.append(tag);
    }
    const state = document.createElement('span');
    if (!isLive()) { state.textContent = 'vár (szünet)'; state.className = 'viewer-state'; }
    else if (v.direct?.state === 'connected') { state.textContent = `néz · ${PATH_LABEL[v.direct.path] || ''}`; state.className = 'viewer-state ok'; }
    else if (!v.direct && v.unsupported) { state.textContent = 'nem tud nézni'; state.className = 'viewer-state warn'; }
    else { state.textContent = 'kapcsolódik…'; state.className = 'viewer-state'; }
    head.append(name, state);
    li.append(head);
    if (isLive() && !v.direct && v.directWhy) {
      const note = document.createElement('div');
      note.className = 'viewer-stats warn';
      note.textContent = !v.unsupported ? `Kapcsolat újra… (${WHY_TEXT[v.directWhy] || v.directWhy})` : `Nem kap képet: ${WHY_TEXT[v.directWhy]}`;
      li.append(note);
    }
    const s = v.stats;
    if (s && isLive()) {
      const stats = document.createElement('div');
      stats.className = 'viewer-stats';
      const line1 = document.createElement('div');
      line1.textContent = `${s.w || '?'}×${s.h || '?'} · ${s.fps != null ? Math.round(s.fps) : '–'} FPS · ${fmtKbps(s.kbps)}`;
      const line2 = document.createElement('div');
      line2.textContent = `HEVC · ${s.hw === true ? 'videókártya' : s.hw === false ? 'szoftveres' : '…'} · RTT ${fmtMs(s.rtt)}`;
      stats.append(line1, line2);
      if (s.droppedVideo || s.droppedAudio) {
        const drops = document.createElement('div');
        drops.textContent = `Kihagyva: ${s.droppedVideo} kép · ${s.droppedAudio} hangcsomag`;
        stats.append(drops);
      }
      if (v.remote?.lat != null) {
        // measured end to end (capture → on the viewer's screen)
        const total = v.remote.measured ? v.remote.lat : v.remote.lat + (s.encodeMs || 0);
        const line = document.createElement('div');
        line.textContent = `Késés: ~${Math.round(total)} ms`;
        if (total > 150) line.className = 'warn';
        stats.append(line);
      }
      li.append(stats);
    }
    rows.push(li);
  }
  $('#viewerList').replaceChildren(...rows);
  host.seenViewers = new Set(host.viewers.keys());
  $('#viewerCount').textContent = String(host.viewers.size);
  $('#noViewers').hidden = host.viewers.size > 0;
}

function togglePreview() {
  host.previewOn = !host.previewOn;
  $('#btnPreview').textContent = host.previewOn ? 'Előnézet elrejtése' : 'Előnézet mutatása';
  $('#previewHidden').hidden = host.previewOn;
  $('#preview').srcObject = host.previewOn && host.video ? new MediaStream([host.video]) : null;
}

async function copyLink() {
  const input = $('#roomLink');
  try {
    await navigator.clipboard.writeText(input.value);
  } catch {
    input.select();
    document.execCommand('copy');
  }
  toast('Link kimásolva – küldd el a nézőknek!', 'info', 2500);
}

async function initHostUi() {
  hostChat(); // (its form works from the start)
  const fields = { setRes: 'res', setFps: 'fps', setKbps: 'kbps', setMode: 'mode', setFormat: 'format', shareFormat: 'format' };
  for (const [id, key] of Object.entries(fields)) {
    const el = $(`#${id}`);
    el.value = String(settings[key]);
    if (el.value !== String(settings[key])) {
      settings[key] = DEFAULT_SETTINGS[key];
      el.value = String(settings[key]);
    }
    el.addEventListener('change', () => updateSetting(key, NUMERIC_SETTINGS.has(key) && el.value !== 'auto' ? Number(el.value) : el.value));
  }
  const audio = $('#setAudio');
  audio.checked = settings.audio;
  audio.addEventListener('change', () => updateSetting('audio', audio.checked));

  const options = store.get('ss-room-options', null);
  if (options) {
    $('#permanentRoom').checked = Boolean(options.permanent);
    if (options.access) store.set('ss-room-options', { permanent: Boolean(options.permanent) }); // (rooms have no password now)
  }

  populateAudioSources();
  $('#setAudioSource').addEventListener('change', onAudioSourceChange);
  $('#btnRefreshAudioDevices').addEventListener('click', async () => {
    try { await populateAudioSources(); toast('Hangbemenetek frissítve'); }
    catch { toast('Nem sikerült lekérni a mikrofonokat', 'error'); }
  });
  navigator.mediaDevices?.addEventListener?.('devicechange', populateAudioSources);

  if (IS_IOS) {
    $('#iosInstall').hidden = STANDALONE; // already on the home screen
  } else {
    $('#downloads').hidden = false;
    $(IS_MAC ? '#dlMac' : '#dlWin').classList.add('btn-primary');
  }

  $('#shareForm').addEventListener('submit', startHosting);
  $('#btnSwitch').addEventListener('click', switchSource);
  $('#btnResume').addEventListener('click', switchSource);
  $('#btnStop').addEventListener('click', pauseSharing);
  $('#btnPreview').addEventListener('click', togglePreview);
  $('#btnDismiss').addEventListener('click', dismissViewers);
  $('#btnClose').addEventListener('click', () => closeRoom());
  $('#btnDeleteRoom').addEventListener('click', () => { if (host.code) ACCOUNT.deleteRoom(host.code); }); // (its end comes as 'closed')
  $('#btnCopy').addEventListener('click', copyLink);
  $('#roomLink').addEventListener('focus', (e) => e.target.select());
  $('#inviteForm').addEventListener('submit', createInvite);
  $('#inviteTtl').addEventListener('change', inviteFormChanged);
  $('#inviteNumeric').addEventListener('change', inviteFormChanged);
  $('#inviteOnly').addEventListener('change', (e) => host.signal?.send({ t: 'invite-only', on: e.target.checked }));
  $('#inviteLink').addEventListener('focus', (e) => e.target.select());
  $('#btnInviteCopy').addEventListener('click', async () => {
    try { await navigator.clipboard.writeText($('#inviteLink').value); } catch { $('#inviteLink').select(); document.execCommand('copy'); }
    toast('Meghívó kimásolva.', 'info', 2000);
  });

  await showShareProblem();
  $('#shareFormat').addEventListener('change', showShareProblem);
}

/** Whether this browser can share (in the format chosen), and if not, why – under the share button. */
let shareProblemAsked = 0;
async function showShareProblem() {
  const asked = ++shareProblemAsked;
  const problem = await shareProblem();
  if (asked !== shareProblemAsked) return; // (the format changed meanwhile: the newer answer counts)
  $('#btnShare').disabled = Boolean(problem);
  const note = $('#shareUnsupported');
  note.hidden = !problem;
  $('#macHint').hidden = Boolean(problem) || !IS_MAC;
  if (problem) {
    if (IS_IOS) {
      // Apple allows no screen capture in any iOS browser
      note.textContent = 'iPhone-on és iPaden a böngésző nem oszthat meg képernyőt (Apple-korlát) – nézni tudsz, megosztani számítógépről lehet.';
    } else if (problem === 'hevc') {
      note.textContent = 'Ez a böngésző ezen a gépen nem tud H.265 (HEVC) képet kódolni. Válaszd fent a veszteségmentes képet, próbáld a Safarit vagy a Chrome-ot/Edge-et hardveres H.265-támogatású gépen, vagy használd az asztali alkalmazást.';
    } else if (problem === 'display') {
      note.textContent = 'Ez a böngésző nem tud képernyőt megosztani. Számítógépen használj friss Chrome-ot, Edge-et, Firefoxot vagy Safarit – vagy az asztali alkalmazást.';
    } else {
      note.textContent = 'Ez a böngésző nem támogatja a szükséges képkocka-hozzáférést. Próbáld a Chrome-ot, Edge-et vagy az asztali alkalmazást.';
    }
  }
}

/* ===================== DIRECT MODE: the sharer ===================== */
// The sharer encodes once for every viewer (WebCodecs, on the GPU if it can), the frames go over
// our encrypted transport, and each viewer decodes and draws every frame the moment it arrives –
// no jitter buffer, no pacing queue.

const direct = {
  video: null, // the encoding pipelines
  audio: null,
  forceKey: false,
  wantKey: false,
  lastKey: 0,
  kbps: 0,
  hw: null, // the encoder runs on the GPU (null: not known yet)
  failed: null, // why the picture cannot be encoded at all
  canEncodeAudio: typeof AudioData === 'function' && typeof WebAssembly === 'object', // (the lossless sound: our FLAC encoder)
};

/** The TURN server (from the room's ICE servers) – the apps' last-resort relay. */
function turnInfo(iceServers) {
  for (const s of iceServers || []) {
    if (!s.username || !s.credential) continue;
    for (const url of [].concat(s.urls || [])) {
      const m = /^turn:([^:?]+)(?::(\d+))?(?:\?transport=(\w+))?$/i.exec(url);
      if (m && (!m[3] || m[3].toLowerCase() === 'udp')) return { host: m[1], port: Number(m[2] || 3478), username: s.username, credential: s.credential };
    }
  }
  return null;
}

function startDirectViewer(v) {
  clearTimeout(v.retryTimer);
  stopDirectViewer(v);
  if (!DIRECT) return;
  v.session = randomId();
  v.createdAt = Date.now();
  v.stats = null;
  v.remote = null;
  v.direct = { state: 'starting', path: null, rtt: null, report: null, minRtt: Infinity, profile: hostProfile() };
  host.signal?.send({ t: 'direct', to: v.id, profile: v.direct.profile, session: v.session });
  v.directTimer = setTimeout(() => { if (v.direct && v.direct.state !== 'connected') directFailed(v, 'timeout'); }, 12000);
}

function stopDirectViewer(v) {
  clearTimeout(v.directTimer);
  if (!v.direct) return;
  v.direct = null;
  DIRECT?.remove(v.id);
  updateDirectPipelines();
}

// A failed attempt is simply made again, after a pause.
function directFailed(v, why = 'failed') {
  if (host.viewers.get(v.id) !== v) return;
  stopDirectViewer(v);
  v.directWhy = why;
  if (why === 'profile' || why === 'hevc') {
    v.unsupported = true;
    clearTimeout(v.retryTimer);
    renderViewers();
    return;
  }
  v.directRetries = (v.directRetries || 0) + 1;
  clearTimeout(v.retryTimer);
  v.retryTimer = setTimeout(() => {
    if (host.viewers.get(v.id) === v && !v.direct) startDirectViewer(v);
  }, Math.min(15000, 1500 * v.directRetries));
  renderViewers();
}

async function onDirectSession(msg) {
  const v = host.viewers.get(msg.viewer);
  const d = v?.direct;
  if (!d || d.state !== 'starting') return;
  const res = await DIRECT.add('host', v.id, { session: msg.session, secret: msg.secret, port: msg.port, turn: turnInfo(host.iceServers) });
  if (v.direct !== d) return;
  if (!res || res.error) {
    directFailed(v, 'unavailable');
    return;
  }
  d.state = 'connecting';
  const proof = await e2eProof(host.key, 'host', v.session, res.pub); // (it holds the room's key)
  if (v.direct !== d) return;
  host.signal.send({ t: 'signal', to: v.id, data: { type: 'direct-offer', session: v.session, udp: msg.session, pub: res.pub, cands: res.cands, tcp: res.tcp === true, aead: res.aead, profile: d.profile, codec: CODEC_OF[d.profile], proof } });
}

function onHostDirectEvent(name, id, info) {
  if (name === 'keyframe') {
    direct.wantKey = true;
    return;
  }
  const v = host.viewers.get(id);
  if (!v?.direct || !info) return;
  if (name === 'state') {
    Object.assign(v.direct, { state: info.state, path: info.path, rtt: info.rtt });
    if (info.state === 'connected') {
      clearTimeout(v.directTimer);
      direct.kbps = Math.min(maxKbps(), directTargetKbps());
      DIRECT.bitrate(direct.kbps * 1000);
      updateDirectPipelines();
      direct.forceKey = true;
      tellSound(v);
    } else if (info.state === 'failed') {
      directFailed(v, info.diag && !info.diag.server && !info.diag.turn && !info.diag.tcp ? 'udp-blocked' : 'udp');
    } else if (info.state === 'lost' || info.state === 'closed') {
      directFailed(v, 'failed'); // the viewer's network changed or its page reloaded: connect again
    }
    renderViewers();
  } else if (name === 'report') {
    v.direct.report = info;
    if (Number.isFinite(info.rtt)) v.direct.minRtt = Math.min(v.direct.minRtt, info.rtt);
    if (info.fps > 0) {
      v.directRetries = 0;
      v.directWhy = null;
    }
    tellSound(v);
    adaptDirectBitrate();
  }
}

const directViewers = () => [...host.viewers.values()].filter((v) => v.direct?.state === 'connected');

// WebCodecs scales each input to this configured raster. Keep the aspect
// ratio and the source orientation, and use even dimensions for 4:2:0.
function hevcSize(width, height) {
  const limit = RES_TARGETS[settings.res];
  const scale = limit ? Math.min(1, limit[0] / Math.max(width, height), limit[1] / Math.min(width, height)) : 1;
  return { width: evenPx(width * scale), height: evenPx(height * scale) };
}

// The send budget. H.265: bounded by the user's network budget (encoder capabilities are checked separately).
// Lossless: what was set, else 80 Mbit/s – it never lowers the picture's quality (SLP1 cannot be made
// smaller), it only bounds what may wait in a viewer's socket: big frames then go less often.
function directTargetKbps(size) {
  if (settings.kbps !== 'auto' && Number.isFinite(Number(settings.kbps))) return Math.max(1000, Math.min(MAX_KBPS, Number(settings.kbps)));
  if (hostLossless()) return 80000;
  if (!size) {
    const cfg = host.video?.getSettings?.() || {};
    size = hevcSize(cfg.width || 1920, cfg.height || 1080);
  }
  const estimate = size.width * size.height * captureFps() * 0.12 / 1000;
  return Math.max(5000, Math.min(MAX_KBPS, Math.round(estimate)));
}

/** Use observed per-viewer drops to reduce the common encoder rate. Do not equate received bitrate with link capacity. */
const maxKbps = () => (hostLossless() ? MAX_KBPS : MAX_HEVC_KBPS);

function adaptDirectBitrate() {
  const viewers = directViewers();
  if (!direct.kbps || !viewers.length) return;
  if (hostLossless()) { // (fixed: what was set, never lowered for a viewer's trouble – that viewer misses frames)
    direct.kbps = directTargetKbps();
    DIRECT.bitrate(direct.kbps * 1000);
    return;
  }
  const t = performance.now();
  if (t - (direct.lastAdapt || 0) < 3000) return;
  direct.lastAdapt = t;
  let congested = false;
  for (const v of viewers) {
    const r = v.direct.report;
    if (!r) continue;
    const drops = Number(r.droppedVideo) || 0;
    if (drops > (v.direct.lastDrops || 0) || Number(r.skips) > 0) congested = true;
    v.direct.lastDrops = drops;
  }
  const ceiling = Math.min(MAX_HEVC_KBPS, directTargetKbps(direct.video?.config));
  const actual = direct.video?.config?.bitrate / 1000 || direct.kbps;
  const current = Math.min(actual, direct.kbps, ceiling);
  const next = Math.max(Math.min(1000, ceiling), Math.round(congested ? current * 0.75 : Math.min(ceiling, current * 1.10)));
  if (Math.abs(next - current) / current < 0.15 && !congested) {
    // Increase no faster than once per 9 seconds to avoid repeated encoder rebuilds.
    if (t - (direct.lastRaise || 0) < 9000) return;
    direct.lastRaise = t;
  }
  direct.kbps = next;
  DIRECT.bitrate(next * 1000);
}

/** Starts/stops the encoders to match the tracks and whether any viewer is connected. */
function updateDirectPipelines() {
  if (!DIRECT) return;
  if (!isLive() || !directViewers().length) {
    stopDirectVideo();
    stopDirectAudio();
    return;
  }
  if (direct.video?.track !== host.video) startDirectVideo(host.video);
  const audio = settings.audio && direct.canEncodeAudio ? host.audio : null;
  if ((direct.audio?.track || null) !== (audio || null)) startDirectAudio(audio);
}

/* ---- the sharer's picture ---- */

/** The track's frames, one at a time: MediaStreamTrackProcessor (Chrome, Edge), else from a
 *  video element as it shows them (Firefox, Safari). onFrame owns (closes) each frame. */
function readFrames(track, onFrame) {
  if (typeof MediaStreamTrackProcessor === 'function') {
    const reader = new MediaStreamTrackProcessor({ track, maxBufferSize: 1 }).readable.getReader();
    let stopped = false;
    (async () => {
      try {
        for (;;) {
          const { value: frame, done } = await reader.read();
          if (done) break;
          if (stopped) {
            frame.close();
            break;
          }
          await onFrame(frame);
        }
      } catch (err) {
        if (!stopped) console.warn('frames', err);
      }
    })();
    return () => {
      stopped = true;
      reader.cancel().catch(() => {});
    };
  }
  const el = document.createElement('video');
  el.muted = true;
  el.playsInline = true;
  el.srcObject = new MediaStream([track]);
  el.play().catch(() => {});
  let stopped = false;
  let busy = false;
  let timer = null;
  let callback = null;
  const grab = async () => {
    if (stopped || busy || el.readyState < 2 || !el.videoWidth) return;
    busy = true; // a frame that would wait for the encoder is only delay: skipped
    try {
      await onFrame(new VideoFrame(el, { timestamp: Math.round(performance.now() * 1000) }));
    } catch (err) {
      console.warn('frames', err);
    } finally {
      busy = false;
    }
  };
  if (el.requestVideoFrameCallback) {
    const next = () => {
      if (stopped) return;
      grab();
      callback = el.requestVideoFrameCallback(next);
    };
    callback = el.requestVideoFrameCallback(next);
  } else {
    timer = setInterval(grab, 1000 / captureFps());
  }
  return () => {
    stopped = true;
    clearInterval(timer);
    if (callback != null) el.cancelVideoFrameCallback?.(callback);
    el.pause();
    el.srcObject = null;
  };
}

function startDirectVideo(track) {
  stopDirectVideo();
  if (!track || track.readyState !== 'live') return;
  direct.failed = '';
  const pipe = { lossless: hostLossless(), track, stop: null, encoder: null, config: null, sizeKey: '', captured: new Map(), encodeMs: null, inFlight: 0, limit: 2, lastOutput: performance.now(), scale: 1, fed: 0, skipped: 0, sizeAt: 0, startedAt: 0, settled: false, stopped: false };
  direct.video = pipe;
  direct.forceKey = true;
  pipe.stop = readFrames(track, async (frame) => {
    if (pipe.stopped) {
      frame.close();
      return;
    }
    try {
      await encodeDirectFrame(pipe, frame);
    } catch (err) {
      if (pipe.stopped) return;
      console.warn('direct video', err);
      direct.failed = err?.message || WHY_TEXT.encoder;
      for (const v of host.viewers.values()) {
        if (v.direct) host.signal?.send({ t: 'signal', to: v.id, data: { type: 'unsupported', why: 'encoder' } });
      }
      stopDirectVideo();
      renderEncoderStatus();
    }
  });
}

function stopDirectVideo() {
  const pipe = direct.video;
  if (!pipe) return;
  direct.video = null;
  pipe.stopped = true;
  pipe.stop?.();
  pipe.codecWorker?.close();
  try { pipe.encoder?.close(); } catch { /* already closed */ }
}

async function encodeDirectFrame(pipe, frame) {
  if (pipe.lossless) return encodeLosslessFrame(pipe, frame);
  try {
    if (pipe.stopped) return;
    const start = performance.now();
    if (!frame.displayWidth || !frame.displayHeight) throw Error('A képméret nem támogatott.');
    const size = hevcSize(frame.displayWidth, frame.displayHeight);
    const { width: w, height: h } = size;
    if (w * h > 16777216) throw Error('A képméret nem támogatott.');
    const fps = captureFps();
    const sizeKey = `${w}x${h}/${fps}`;
    if (pipe.sizeKey !== sizeKey && settings.kbps === 'auto') {
      direct.kbps = Math.min(MAX_HEVC_KBPS, directTargetKbps(size));
      DIRECT?.bitrate?.(direct.kbps * 1000);
    }
    const budget = Math.min(MAX_HEVC_KBPS, direct.kbps || directTargetKbps(size)) * 1000;
    // Realtime encoders can silently drop inputs. Expire their timestamps
    // before applying backpressure. Rebuild if there is no output at all.
    if (pipe.encoder?.encodeQueueSize >= 2 && start - pipe.lastOutput >= HEVC_OUTPUT_TIMEOUT_MS) pipe.sizeKey = null;
    for (const [timestamp, pending] of pipe.captured) {
      if (start - pending.start < HEVC_OUTPUT_TIMEOUT_MS) break;
      if (start - (pipe.lastOutput ?? pending.start) >= HEVC_OUTPUT_TIMEOUT_MS) {
        pipe.sizeKey = null;
        break;
      }
      pipe.captured.delete(timestamp);
      ++pipe.skipped;
    }
    // only the bitrate changed (the line got slower or faster): the same encoder takes the new rate – no new
    // encoder, no keyframe, no frames lost while one is made (a rebuild only if the encoder refuses it)
    if (pipe.encoder && pipe.sizeKey === sizeKey && Math.abs(pipe.config.bitrate - budget) > pipe.config.bitrate * 0.05 && !pipe.reconfiguring && pipe.refused !== budget) {
      pipe.reconfiguring = true;
      const next = { ...pipe.config, bitrate: budget };
      let ok = false;
      try { ok = (await VideoEncoder.isConfigSupported(next)).supported === true; } catch {}
      pipe.reconfiguring = false;
      if (pipe.stopped) return;
      if (ok && pipe.encoder?.state === 'configured') {
        try { pipe.encoder.configure(next); pipe.config = next; } catch { pipe.sizeKey = null; }
      } else if (budget > pipe.config.bitrate) {
        pipe.refused = budget; // (the encoder does not go that high: it stays where it is, and is not asked again)
      } else pipe.sizeKey = null; // (lower not accepted in place: a new encoder)
    }
    if (!pipe.encoder || pipe.sizeKey !== sizeKey) {
      let config;
      for (let rate = budget; rate >= Math.min(budget, 5000000) && !config; rate = Math.floor(rate / 2)) {
        for (const codec of [...HEVC_CODECS, ...hvc1(HEVC_CODECS)]) {
          const candidate = { codec, width: w, height: h, framerate: fps, bitrate: rate, bitrateMode: 'variable', latencyMode: 'realtime', hardwareAcceleration: 'prefer-hardware', hevc: { format: 'annexb' } };
          try { if ((await VideoEncoder.isConfigSupported(candidate)).supported) { config = candidate; break; } } catch {}
        }
      }
      if (pipe.stopped) return;
      if (!config) throw Error('A H.265 kódoló nem támogatja ezt a felbontást/bitrátát. Válassz alacsonyabb értéket.');
      pipe.encoder?.close(); pipe.captured.clear();
      const encoder = new VideoEncoder({
        output(chunk) {
          if (pipe.stopped || pipe.encoder !== encoder) return;
          const source = pipe.captured.get(chunk.timestamp); pipe.captured.delete(chunk.timestamp);
          if (!source) { direct.forceKey = true; return; }
          const bytes = new Uint8Array(chunk.byteLength); chunk.copyTo(bytes);
          if (!isHevcAnnexB(bytes)) { direct.failed = 'A kódoló nem Annex B H.265 adatot adott.'; stopDirectVideo(); renderEncoderStatus(); return; }
          pipe.encodeMs = performance.now() - source.start; pipe.lastOutput = performance.now();
          DIRECT.send({stream: 0, key: chunk.type === 'key', ts: chunk.timestamp, capture: source.capture}, bytes);
        },
        error(error) { if (!pipe.stopped && pipe.encoder === encoder) { direct.failed = error.message; stopDirectVideo(); renderEncoderStatus(); } }
      });
      pipe.encoder = encoder; encoder.configure(config); pipe.config = config; pipe.sizeKey = sizeKey;
      pipe.lastOutput = performance.now();
      pipe.refused = null;
      direct.forceKey = true; direct.hw = null;
    }
    if (pipe.encoder.encodeQueueSize >= 2 || pipe.captured.size >= 8 || start < (pipe.nextAt || 0)) { pipe.skipped++; return; }
    // a viewer's request is served at most every 250 ms (each keyframe is big; several viewers ask at once)
    const sinceKey = start - (pipe.lastKeyAt || -Infinity);
    // – and not by the clock: it is ten times as big as the others, and the pictures behind it wait until the line
    // has carried it
    const key = direct.forceKey || (direct.wantKey && sinceKey >= 250);
    pipe.captured.set(frame.timestamp, { start, capture: clockNow() });
    pipe.encoder.encode(frame, { keyFrame: key });
    if (key) { pipe.lastKeyAt = start; direct.forceKey = direct.wantKey = false; }
    pipe.nextAt = start + 1000 / fps * 0.90;
  } finally { frame.close(); }
}
/** The lossless picture (SLP1): the frame's own 8-bit RGB pixels, encoded by our C++ codec (WebAssembly, in
 *  a worker). Its pace is the frame rate or the line, whichever is slower – never a smaller frame. */
async function encodeLosslessFrame(pipe, frame) {
  try {
    const start = performance.now();
    if (pipe.stopped) return;
    if (start < (pipe.nextAt || 0)) { pipe.skipped++; return; }
    const rect = frame.visibleRect;
    const w = rect?.width, h = rect?.height;
    if (!w || !h || w * h > 16777216) throw Error('A képméret meghaladja a veszteségmentes kép korlátját (kb. 16 millió pixel).');
    if (frame.displayWidth !== w || frame.displayHeight !== h || frame.rotation || frame.flip)
      throw Error('A képkocka méretezést vagy forgatást igényel.');
    const limit = RES_TARGETS[settings.res];
    if (limit && (Math.max(w, h) > limit[0] || Math.min(w, h) > limit[1]))
      throw Error('A forrás nagyobb a kiválasztott korlátnál. A veszteségmentes képhez válaszd a natív felbontást.');
    if (!['BGRA', 'RGBA', 'BGRX', 'RGBX'].includes(frame.format))
      throw Error(`Nem támogatott képpontformátum: ${frame.format || '?'} (8 bites RGB kell a veszteségmentes képhez).`);
    const cs = frame.colorSpace;
    if ((cs?.primaries && cs.primaries !== 'bt709') ||
        (cs?.transfer && cs.transfer !== 'iec61966-2-1') ||
        (cs?.matrix && cs.matrix !== 'rgb') || cs?.fullRange === false)
      throw Error('A veszteségmentes kép csak teljes tartományú sRGB színteret visz át.');
    const pixels = new Uint8Array(w * h * 4);
    // the frame's own layout and colours (asking for another format could convert them)
    await frame.copyTo(pixels, { rect, layout: [{ offset: 0, stride: w * 4 }] });
    const rgba = frame.format.startsWith('R');
    const opaque = frame.format.endsWith('X');
    if (rgba || opaque) {
      for (let i = 0; i < pixels.length; i += 4) {
        if (rgba) {
          const red = pixels[i];
          pixels[i] = pixels[i + 2];
          pixels[i + 2] = red;
        }
        if (opaque) pixels[i + 3] = 255;
      }
    }
    if (pipe.stopped) return;
    pipe.codecWorker ||= ScreenShareWasm.createPixelWorker();
    const data = await pipe.codecWorker.encode(pixels, w, h);
    if (pipe.stopped) return;
    const fps = captureFps(), budget = directTargetKbps() * 1000;
    pipe.nextAt = start + Math.max(1000 / fps, data.length * 8000 / budget);
    pipe.config = { width: w, height: h, framerate: fps, bitrate: budget };
    pipe.encodeMs = performance.now() - start; pipe.lastOutput = performance.now(); direct.hw = false;
    DIRECT.send({ stream: 0, key: true, independent: true, ts: frame.timestamp, capture: clockNow() - pipe.encodeMs }, data);
  } finally { frame.close(); }
}

/** Sharer: the picture's format changed – every viewer again, in the new one (or told why not). */
function switchHostFormat() {
  for (const id of ['#setFormat', '#shareFormat']) { const el = $(id); if (el) el.value = settings.format; }
  if (!host.code) return; // (not sharing yet: the first viewers get it)
  stopDirectVideo();
  direct.failed = '';
  for (const v of host.viewers.values()) {
    clearTimeout(v.retryTimer);
    stopDirectViewer(v);
    v.unsupported = false;
    v.directWhy = null;
    v.directRetries = 0;
    ensureViewer(v.id, v.caps);
  }
  if (direct.kbps) { direct.kbps = Math.min(maxKbps(), directTargetKbps()); DIRECT?.bitrate(direct.kbps * 1000); }
  setSignalStatus(serverPlays() ? 'Kapcsolódva. A linkkel vagy a kóddal az nézheti, akinek van fiókja.' : `A nézők nem kapnak képet: ${WHY_TEXT.server}`, serverPlays() ? 'ok' : 'warn');
  renderViewers();
  renderEncoderStatus();
  updateCaptureInfo();
}

function isHevcAnnexB(data) {
  const at = data[0] === 0 && data[1] === 0 ? (data[2] === 1 ? 3 : data[2] === 0 && data[3] === 1 ? 4 : 0) : 0;
  return at > 0 && data.length >= at + 3 && !(data[at] & 128) && Boolean(data[at + 1] & 7);
}

/* ---- the sharer's sound (lossless: FLAC, 2.5 ms packets) ---- */

const supportedAudioRate = (rate) => Number.isInteger(rate) && rate >= 8000 && rate <= 192000;

async function readAudio(track, onData, onError) {
  const settings = track.getSettings();
  if (settings.echoCancellation || settings.autoGainControl || settings.noiseSuppression)
    throw new Error('A böngésző hangfeldolgozást alkalmaz.');
  let reader;
  try {
    if (typeof MediaStreamTrackProcessor === 'function')
      reader = new MediaStreamTrackProcessor({ track }).readable.getReader();
  } catch { /* Some implementations only accept video tracks. */ }
  if (reader) {
    let stopped = false;
    (async () => {
      try {
        for (;;) {
          const { value, done } = await reader.read();
          if (done || stopped) { value?.close(); break; }
          onData(value);
        }
      } catch (err) {
        if (!stopped) onError(err);
      }
    })();
    return () => { stopped = true; reader.cancel().catch(() => {}); };
  }
  const rate = settings.sampleRate;
  if (!supportedAudioRate(rate) || !Number.isInteger(settings.channelCount) || settings.channelCount < 1 || settings.channelCount > 8)
    throw new Error('A hangforrás mintavétele vagy csatornaszáma ismeretlen.');
  const ctx = new AudioContext({ sampleRate: rate, latencyHint: 'interactive' });
  try {
    if (ctx.sampleRate !== rate) throw new Error('Eltérő mintavétel.');
    await ctx.audioWorklet.addModule('/capture-audio.js');
    const src = ctx.createMediaStreamSource(new MediaStream([track]));
    const node = new AudioWorkletNode(ctx, 'capture-audio', {
      numberOfOutputs: 1, channelCountMode: 'max', channelInterpretation: 'discrete',
    });
    const mute = ctx.createGain();
    mute.gain.value = 0;
    src.connect(node).connect(mute).connect(ctx.destination);
    node.port.onmessage = ({ data: { planes, startFrame } }) => {
      if (!planes[0]?.length) return;
      const actual = track.getSettings();
      if (actual.sampleRate !== rate || planes.length !== actual.channelCount) {
        onError(new Error('Megváltozott a hangforrás formátuma.'));
        return;
      }
      const frames = planes[0].length;
      const data = new Float32Array(frames * planes.length);
      planes.forEach((plane, c) => data.set(plane, c * frames));
      onData(new AudioData({ format: 'f32-planar', sampleRate: rate, numberOfFrames: frames, numberOfChannels: planes.length,
        timestamp: Math.round(startFrame * 1e6 / rate), data }));
    };
    ctx.resume().catch(onError);
    return () => { node.port.onmessage = null; src.disconnect(); ctx.close().catch(() => {}); };
  } catch (err) {
    ctx.close().catch(() => {});
    throw err;
  }
}

function startDirectAudio(track) {
  stopDirectAudio();
  if (!track || track.readyState !== 'live') return;
  const pipe = { track, stop: null, stopped: false, wasm: null, flac: null, blocks: SOUND.blocks(performance.now()) };
  direct.audio = pipe;
  const fail = (err) => {
    if (pipe.stopped || direct.audio !== pipe) return;
    pipe.stopped = true;
    pipe.stop?.();
    pipe.error = `A veszteségmentes hang nem küldhető: ${err.message}`;
    pipe.fault = err.sound || { step: 'start', code: err.name };
    updateCaptureInfo();
    tellSound();
  };
  const onData = (data) => {
    try {
      if (!pipe.stopped) encodeDirectAudio(pipe, data);
    } catch (err) { fail(err); }
    finally { data.close(); }
  };
  (async () => {
    pipe.wasm = await ScreenShareWasm.load();
    if (pipe.stopped) return;
    pipe.stop = await readAudio(track, onData, fail);
    if (pipe.stopped) pipe.stop();
  })().catch(fail);
}

/** What this computer's sound does, as far as this page can know. */
function ownSound() {
  const say = (state, step, code) => SOUND.sourceFrom({ state, step, code });
  if (!settings.audio) return say('off');
  if (host.audioRequest && host.audioRequest === host.captureRequest) return say('starting');
  if (!host.audio) return say('failed', host.audioDenied ? 'permission' : 'unshared');
  if (!direct.canEncodeAudio) return say('failed', 'browser');
  const pipe = direct.audio;
  if (pipe?.fault) return say('failed', pipe.fault.step, pipe.fault.code);
  return pipe ? pipe.blocks.at(performance.now()) : say('starting');
}

/** … for the viewers, so that where nothing is heard it can be said why: all of them when it changed, else one of them –
 *  every other second, a message that got lost is not sent again. (With their reports: in the background a page has no
 *  timers to speak of.) */
function tellSound(v) {
  const msg = { sound: SOUND.toMessage(ownSound()) };
  const changed = JSON.stringify(msg) !== direct.saidSound;
  direct.saidSound = JSON.stringify(msg);
  const now = performance.now();
  for (const to of changed || !v ? directViewers() : [v]) {
    if (!changed && now - (to.direct.soundAt ?? -Infinity) < 2000) continue;
    if (DIRECT.tell(to.id, msg)) to.direct.soundAt = now;
  }
}

function stopDirectAudio() {
  const pipe = direct.audio;
  if (!pipe) return;
  direct.audio = null;
  pipe.stopped = true;
  pipe.stop?.();
}

function encodeDirectAudio(pipe, data) {
  if (!supportedAudioRate(data.sampleRate) || data.numberOfChannels < 1 || data.numberOfChannels > 8 ||
      !['f32', 'f32-planar', 's16', 's16-planar', 'u8', 'u8-planar'].includes(data.format)) {
    const what = `${data.format}, ${data.sampleRate} Hz, ${data.numberOfChannels} csatorna`;
    throw Object.assign(new Error(`Nem támogatott forrás: ${what}.`), { sound: { step: 'format', code: what } });
  }
  encodeLossless(pipe, data, data.numberOfChannels);
}

/** Lossless: 2.5 ms FLAC frames a channel pair at a time, each with the pair's frame before it again while
 *  both fit in one packet (as the apps send – native/common/flac_sender.h). */
function encodeLossless(pipe, data, channels) {
  const FRAMES = 60;
  const MAX_PAYLOAD = 1100;
  let f = pipe.flac;
  const rate = data.sampleRate;
  if (!f || f.channels !== channels || f.rate !== rate || Math.abs(data.timestamp - f.next) > 1e6 / rate) {
    f = pipe.flac = { channels, rate, pending: new Float32Array(0), ts: 0, last: [], number: 0 };
  }
  const frames = data.numberOfFrames;
  f.next = data.timestamp + frames * 1e6 / rate;
  const inter = new Uint32Array(frames * channels);
  const plane = new Float32Array(frames);
  const bits = new Uint32Array(plane.buffer);
  let peak = 0;
  for (let c = 0; c < channels; c++) {
    data.copyTo(plane, { planeIndex: c, format: 'f32-planar' });
    for (let i = 0; i < frames; i++) {
      inter[i * channels + c] = bits[i];
      peak = Math.max(peak, Math.abs(plane[i])); // (a level to look at: no sound is kept)
    }
  }
  pipe.blocks.took(peak, performance.now());
  if (!f.pending.length) f.ts = data.timestamp;
  const all = new Uint32Array(f.pending.length + inter.length);
  all.set(f.pending);
  all.set(inter, f.pending.length);
  let at = 0;
  const pairs = Math.ceil(channels / 2);
  for (; all.length - at >= FRAMES * channels; at += FRAMES * channels) {
    for (let pair = 0; pair < pairs; pair++) {
      const ch = Math.min(2, channels - pair * 2);
      const pcm = new Float32Array(FRAMES * ch);
      const words = new Uint32Array(pcm.buffer);
      for (let i = 0; i < FRAMES; i++)
        for (let c = 0; c < ch; c++) words[i * ch + c] = all[at + i * channels + pair * 2 + c];
      const prefix = rate === 48000 ? 0 : 4;
      const exact24 = !prefix && pcm.every(x => Number.isInteger(x * 8388608) && x >= -1 && x < 1 && !Object.is(x, -0));
      let frame = exact24 ? pipe.wasm.flac.encode(pcm, ch, FRAMES, f.number) : null;
      const raw = !frame;
      if (raw) {
        frame = new Uint8Array(words.byteLength);
        const v = new DataView(frame.buffer);
        words.forEach((word, i) => v.setUint32(i * 4, word, true));
      }
      const prev = f.last[pair];
      const withPrev = prev && prefix + 2 + frame.length + prev.data.length <= MAX_PAYLOAD;
      const out = new Uint8Array(prefix + 2 + frame.length + (withPrev ? prev.data.length : 0));
      const v = new DataView(out.buffer);
      if (prefix) v.setUint32(0, rate, true);
      v.setUint16(prefix, frame.length | (raw ? 0x8000 : 0) | (withPrev && prev.raw ? 0x4000 : 0), true);
      out.set(frame, prefix + 2);
      if (withPrev) out.set(prev.data, prefix + 2 + frame.length);
      f.last[pair] = { data: frame, raw };
      DIRECT.send({ stream: 1, sub: pair | (prefix ? 4 : 0) | LOSSLESS | (channels << 4), ts: f.ts, capture: clockNow() }, out);
    }
    f.number++;
    f.ts += (FRAMES * 1e6) / rate;
  }
  f.pending = all.slice(at);
}

function sendDirectAudio(pipe, pair, channels, chunk) {
  if (pipe.stopped) return;
  const data = new Uint8Array(chunk.byteLength);
  chunk.copyTo(data);
  DIRECT.send({ stream: 1, sub: pair | (channels << 4), ts: chunk.timestamp, capture: clockNow() }, data);
}

function directStats(v) {
  const d = v.direct;
  if (d.state !== 'connected') return null;
  const r = d.report;
  const cfg = direct.video?.config;
  return {
    w: cfg?.width,
    h: cfg?.height,
    fps: r?.fps ?? null,
    kbps: r?.kbps ?? null,
    droppedVideo: r?.droppedVideo || 0,
    droppedAudio: r?.droppedAudio || 0,
    hw: direct.hw,
    encodeMs: direct.video?.encodeMs ?? null,
    rtt: r?.rtt ?? d.rtt,
  };
}

/* ============================= VIEWER ============================= */

const viewer = {
  signal: null,
  code: null,
  id: null,
  iceServers: [],
  caps: null,
  session: null,
  closed: false,
  live: false,
  hostPresent: false,
  retryTimer: null,
  offerTimer: null,
  statsTimer: null,
  volume: Math.min(1, Math.max(0, Number(store.get('ss-volume', 1)) || 0)),
  muted: false,
  spatial: store.get('ss-spatial', false) === true, // spatial sound for headphones
  wakeLock: null,
  idleTimer: null,
  hostStats: null, // the sender's encoder info (hardware, encode time)
  direct: null, // the connection to the sharer, see "DIRECT MODE: the viewer"
  key: null, // the room's key from the link (see room-key.js): the sharer has to prove it holds it
  access: '', // the room's entry password (when it has one)
  epoch: null, // how many times everyone had been sent out of the room when we came in (the server's count)
  tick: 0,
  unread: 0, // chat messages that came while the panel was closed
  kind: 'screen', // the room's kind (the server's): remote / gaming – only a paired device, which may control
  device: null, // this browser's device key (remote-control.js), once a control room asked for it
  computer: null, // one of the account's computers (the account's list: name, os), when opened from there
  host: '', // the computer that proved itself here, in a control room: its device key
  waits: '', // what stands in the picture's place, while it is only waited for (setOverlay)
  unapproved: false, // not let in, as long as the account has not approved this browser (onLists)
  wantPair: false, // the owner was asked to pair: the next offer brings the pairing request
  pair: null, // the pairing on its way: { host, nonce, session }
  // remote control: what is wanted, how it stands; request: the number of the question asked last (an answer says which);
  // screens, screen: the computer's, and the one it shares now
  control: { want: false, state: 'off', pads: 0, ctl: null, askTimer: 0, answerTimer: 0, request: 0, os: '', doubleClickMs: 0, screens: 1, screen: 0, screenTimer: 0, awaited: false },
  touch: null, // fingers as its mouse and keyboard (touch-control.js)
  ownFull: false, // the window was filled for them (not by the viewer: it goes back by itself)
};

const canvas = () => $('#directCanvas');

// WebKit: Safari, and every browser on an iPhone or iPad
const WEBKIT = IS_IOS || IS_SAFARI;

/** The picture drawn with WebGL: the frame from the decoder is taken as a texture on the graphics chip
 *  (WebKit's 2D canvas first turned each one into a full-size RGB picture – 33 MB at 4K, 60 times a
 *  second: what an iPhone ran out of memory with – it flickered, then Safari gave up). A downscaled
 *  picture is sampled four times a quarter of a screen pixel apart (no shimmer on fine text). */
function glRenderer(el) {
  const opts = { alpha: false, antialias: false, depth: false, stencil: false, powerPreference: 'high-performance' };
  const gl = el.getContext('webgl2', opts) || el.getContext('webgl', opts);
  if (!gl) return null;
  const shader = (type, src) => {
    const sh = gl.createShader(type);
    gl.shaderSource(sh, src);
    gl.compileShader(sh);
    if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(sh) || 'shader');
    return sh;
  };
  const prog = gl.createProgram();
  gl.attachShader(prog, shader(gl.VERTEX_SHADER, 'attribute vec2 p; varying vec2 uv; void main() { uv = vec2(p.x + 1.0, 1.0 - p.y) * 0.5; gl_Position = vec4(p, 0.0, 1.0); }'));
  gl.attachShader(prog, shader(gl.FRAGMENT_SHADER, `precision mediump float;
    varying vec2 uv; uniform sampler2D t; uniform vec2 d;
    void main() {
      vec3 c = texture2D(t, uv + vec2(-d.x, -d.y)).rgb + texture2D(t, uv + vec2(d.x, -d.y)).rgb + texture2D(t, uv + vec2(-d.x, d.y)).rgb + texture2D(t, uv + vec2(d.x, d.y)).rgb;
      gl_FragColor = vec4(c * 0.25, 1.0);
    }`));
  gl.linkProgram(prog);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(prog) || 'program');
  gl.useProgram(prog);
  const buf = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, buf);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
  const at = gl.getAttribLocation(prog, 'p');
  gl.enableVertexAttribArray(at);
  gl.vertexAttribPointer(at, 2, gl.FLOAT, false, 0, 0);
  const tex = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.uniform1i(gl.getUniformLocation(prog, 't'), 0);
  const spread = gl.getUniformLocation(prog, 'd');
  return {
    kind: 'gl',
    draw(frame, w, h) {
      if (gl.isContextLost()) throw new Error('webgl context lost');
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, frame);
      gl.viewport(0, 0, w, h);
      const down = frame.displayWidth / w > 1.25; // (1:1 or bigger: one sharp sample)
      gl.uniform2f(spread, down ? 0.25 / w : 0, down ? 0.25 / h : 0);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    },
  };
}

/** How the picture is drawn on this canvas – WebGL on WebKit (glRenderer), else the 2D canvas; kept with
 *  the canvas (a canvas has one kind of drawing for good). */
function pictureRenderer(el, frame) {
  if (el.ssRenderer) return el.ssRenderer;
  let r = null;
  // (above 1080p: where WebKit's 2D canvas ran out of memory – below it the 2D canvas is as before)
  if (WEBKIT && !el.ssNoGl && frame.displayWidth * frame.displayHeight > 1920 * 1080) {
    try { r = glRenderer(el); } catch (err) { console.warn('webgl picture', err); r = null; }
  }
  if (!r) {
    const ctx = el.getContext('2d', { desynchronized: true, alpha: false });
    if (!ctx) return null;
    r = { kind: '2d', draw: (frame, w, h) => ctx.drawImage(frame, 0, 0, w, h) };
  }
  el.ssRenderer = r;
  return r;
}

/** A canvas that cannot draw with WebGL (an older Safari, a lost context): a new one in its place, drawn in 2D. */
function freshCanvas(el) {
  const fresh = el.cloneNode(false);
  fresh.ssNoGl = true;
  el.replaceWith(fresh);
  return fresh;
}
const hasPicture = () => Boolean(viewer.direct?.drawn);

// 5.1/7.1 speakers in a Chromium browser: the sharer's surround sound plays there on every speaker.
function surroundSpeakers() {
  if (!navigator.userAgentData?.brands?.some((b) => /Chromium/i.test(b.brand))) return false;
  try {
    const ctx = new AudioContext();
    const channels = ctx.destination.maxChannelCount;
    ctx.close().catch(() => {});
    return channels >= 6;
  } catch {
    return false;
  }
}

/** The password that let us into a room, kept for it (in this browser – a reload, a link opened again,
 *  the browser started again: no need to type it again). */
const roomAccess = {
  get: (code) => store.get(`ss-access-${code}`, ''),
  set: (code, pw) => (pw ? store.set(`ss-access-${code}`, pw) : store.remove(`ss-access-${code}`)),
};

/** `invite`: a temporary viewing link's token: no account is needed with it, and a guest only watches.
 *  `computer`: one of the account's own, by its name. `control`: it is asked for at once ("Irányítás") – else only watched. */
async function startViewing(code, key = null, invite = null, computer = '', control = false) {
  showView('view-viewer');
  viewer.pass = !key && !invite && !computer && isPass(code); // (an invitation by its own code)
  viewer.refused = false;
  const guest = invite || (viewer.pass ? code : '');
  $('#viewerRoom').textContent = viewer.pass ? passText(code) : computer ? `${computer} (${code})` : code;
  // (the key – and an invitation – stay in the address: a reload keeps them)
  const room = (key ? `${code}.${base32(key)}` : code) + (invite ? `~${invite}` : '');
  if (location.hash.slice(1) !== room) history.replaceState(null, '', `#${room}`);
  viewer.code = code;
  viewer.key = key;
  viewer.invite = invite;
  // a guest's own token (the server's, for this tab): coming back after a reload uses no more of the invitation
  viewer.guest = guest ? store.get(`ss-guest-${guest}`, '', 'session') : '';
  viewer.access = guest ? '' : roomAccess.get(code);
  viewer.computer = computer;
  viewer.control.want = control;
  setOverlay('Csatlakozás a szobához…');
  await directReady;
  if (!canDirect.ok) {
    setOverlay(IS_IOS
      ? 'Ez az iOS-verzió még nem tudja fogadni a képet (iOS 16.4 vagy újabb kell). Frissítsd az iPhone-t / iPadet.'
      : 'Ez a böngésző túl régi a nézéshez (WebCodecs kell). Frissítsd, vagy nyisd meg friss Chrome-ban, Edge-ben, Firefoxban vagy Safariban – vagy az asztali alkalmazásban.', {
      spinner: false,
      actions: [{ label: 'Vissza a főoldalra', onClick: goHome }],
    });
    return;
  }
  viewer.hevcConfig = await hevcDecoderConfig();
  viewer.hevcMain10Config = await hevcDecoderConfig(HEVC_MAIN10_CODECS);
  // what this browser plays: H.265 when it decodes it, and always the lossless picture (our WebAssembly codec).
  // An older sharer reads only "profile": the lossless one.
  viewer.profiles = [...(viewer.hevcConfig || viewer.hevcMain10Config ? [HEVC_PROFILE] : []), SLP1_PROFILE];
  viewer.caps = { direct: true, profile: SLP1_PROFILE, profiles: viewer.profiles, ...(surroundSpeakers() ? { surround: true } : {}) };
  viewer.signal = createSignal({
    onMessage: onViewerMessage,
    onOpen: joinRoom,
    onClose: () => {
      if (!viewer.closed && !hasPicture()) setOverlay('Megszakadt a kapcsolat a szerverrel, újracsatlakozás…');
    },
  });
  viewer.statsTimer = setInterval(directStatsTick, 1000);
  window.addEventListener('pagehide', () => viewer.signal?.send({ t: 'leave' }));
}

async function joinRoom() {
  clearTimeout(viewer.retryTimer);
  if (viewer.closed) return;
  try {
    const invited = Boolean(viewer.invite || viewer.pass);
    const pass = invited
      ? { ...(viewer.invite ? { invite: viewer.invite } : {}), ...(viewer.guest ? { guest: viewer.guest } : {}), ...(viewer.access ? { inviteAccess: viewer.access } : {}) }
      : (viewer.access ? { access: viewer.access } : {});
    // (only accounts watch – this connection signs in first, every time; a guest's invitation stands in for that)
    if (!invited) await ACCOUNT.signIn(viewer.signal);
    const device = viewer.device ? { device: viewer.device.pub } : {};
    // (coming back after a broken line: if everyone was sent out meanwhile, we were too)
    const again = viewer.epoch === null ? {} : { epoch: viewer.epoch };
    const res = await viewer.signal.request({ t: 'join', code: viewer.code, caps: viewer.caps, name: chatName(), ...pass, ...device, ...again }, ['joined']);
    if (Number.isSafeInteger(res.epoch)) viewer.epoch = res.epoch;
    viewer.kind = typeof res.kind === 'string' ? res.kind : 'screen';
    syncControlUi();
    if (viewer.access && !invited) roomAccess.set(viewer.code, viewer.access); // (it let us in: kept for this room)
    if (invited && typeof res.guest === 'string') {
      viewer.guest = res.guest;
      store.set(`ss-guest-${viewer.invite || viewer.code}`, res.guest, 'session');
    }
    viewer.id = res.id;
    viewerChat().joined(res, res.id);
    viewer.iceServers = res.iceServers || [];
    viewer.live = Boolean(res.live);
    viewer.hostPresent = Boolean(res.hostPresent);
    if (!viewer.hostPresent) setOverlay('A megosztó épp nincs bent. Várakozás…');
    else if (!viewer.live) setOverlay('A megosztás szünetel. Amint folytatódik, itt lesz a kép.');
    else if (!hasPicture()) setOverlay('Csatlakozva. Kép betöltése…');
    watchForOffer();
  } catch (err) {
    if (err.code === 'offline') return; // reconnect will call joinRoom again
    if (err.code === 'account-auth' || err.code === 'account') return signInAgain(); // (then this room opens)
    if (err.code === 'dismissed') return viewingEnded('dismissed');
    if (err.code === 'access' || err.code === 'invite-access') {
      askAccess();
      return;
    }
    // a control room (remote desktop, gaming): this browser comes in as a device – with its device key
    if (err.code === 'device' && !viewer.device) {
      try {
        viewer.device = await REMOTE.getDevice(await wasmCrypto());
      } catch {
        setOverlay('Ez a böngésző nem tud eszközkulcsot tárolni (privát ablak?), ezért ezt a gépet innen nem lehet irányítani.', { spinner: false, actions: [{ label: 'Vissza a főoldalra', onClick: goHome, primary: true }] });
        return;
      }
      joinRoom();
      return;
    }
    if (err.code === 'device') { // (this browser's key is not the one it is signed in with: its stored data was cleared in part)
      setOverlay('Ez a gép csak a fiókod saját eszközeit engedi be. Jelentkezz ki ebben a böngészőben, majd lépj be újra.', {
        spinner: false, actions: [{ label: 'Vissza a főoldalra', onClick: goHome, primary: true }],
      });
      return;
    }
    if (err.code === 'owner') {
      setOverlay('Ez a gép egy másik fiókhoz tartozik: csak annak a fióknak az eszközei irányíthatják.', {
        spinner: false, actions: [{ label: 'Vissza a főoldalra', onClick: goHome, primary: true }],
      });
      return;
    }
    if (err.code === 'invite') { // final: an invitation that is not good (any more) is not tried again
      setOverlay(viewer.pass ? 'Ez az ideiglenes kód nem jó, lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól.'
        : viewer.invite ? ERROR_TEXT.invite : 'Ebbe a szobába most csak ideiglenes meghívóval lehet belépni.', {
        spinner: false, actions: [{ label: 'Vissza a főoldalra', onClick: goHome, primary: true }],
      });
      return;
    }
    // a room it was in and is not there now: the server started again – its sharer brings it back
    if (err.code === 'notfound' && viewer.id) {
      setOverlay('A szoba épp újraindul (a szerver újraindult) – várakozás a megosztóra…', { actions: [{ label: 'Vissza a főoldalra', onClick: goHome }] });
      viewer.retryTimer = setTimeout(joinRoom, 3000);
      return;
    }
    const delay = err.code === 'rate' ? 30000 : 5000;
    setOverlay(`${errorText(err)} Újrapróbálom…`, { actions: [{ label: 'Vissza a főoldalra', onClick: goHome }] });
    viewer.retryTimer = setTimeout(joinRoom, delay);
  }
}

/** A field in the overlay, with its button and the way home. */
function overlayForm({ field, secret = false, value = '', ok, onSubmit }) {
  const form = document.createElement('form');
  form.className = 'access-form';
  const input = document.createElement('input');
  input.type = secret ? 'password' : 'text';
  input.autocomplete = secret ? 'current-password' : 'off';
  input.autocapitalize = 'off';
  input.spellcheck = false;
  input.placeholder = field;
  input.setAttribute('aria-label', field);
  input.value = value;
  const button = document.createElement('button');
  button.type = 'submit';
  button.className = 'btn btn-primary';
  button.textContent = ok;
  const home = document.createElement('button');
  home.type = 'button';
  home.className = 'btn';
  home.textContent = 'Vissza a főoldalra';
  home.addEventListener('click', goHome);
  form.append(input, button, home);
  form.addEventListener('submit', (e) => {
    e.preventDefault();
    if (input.value.trim()) onSubmit(input.value, input);
  });
  $('#overlayActions').replaceChildren(form);
  input.focus();
  input.select();
  return input;
}

/** The room asks for its password (one shared from an older app), or the invitation for its code: a field in the overlay. */
function askAccess() {
  const wrong = Boolean(viewer.access);
  const invited = Boolean(viewer.invite || viewer.pass);
  if (wrong && !invited && roomAccess.get(viewer.code) === viewer.access) roomAccess.set(viewer.code, ''); // (the room's password changed)
  setOverlay(invited
    ? (wrong ? 'Hibás kód. Próbáld újra:' : 'A meghívóhoz kód tartozik. Írd be, amit a megosztótól kaptál:')
    : (wrong ? 'Hibás jelszó. Próbáld újra:' : 'A szobához jelszó tartozik. Írd be, amit a megosztótól kaptál:'), { spinner: false });
  const input = overlayForm({
    field: invited ? 'számkód' : 'jelszó',
    secret: true,
    value: viewer.access, // (a wrong one stays, selected: what is typed now takes its place)
    ok: 'Belépés',
    onSubmit(value) {
      viewer.access = value;
      setOverlay('Belépés…');
      joinRoom();
    },
  });
  if (wrong) shake(input);
}

// A sharer that sends nothing our way (an old version of the app): say so.
function watchForOffer() {
  clearTimeout(viewer.offerTimer);
  if (!viewer.live || !viewer.hostPresent || viewer.direct) return;
  viewer.offerTimer = setTimeout(() => {
    if (viewer.direct || viewer.closed || !viewer.live || !viewer.hostPresent) return;
    setOverlay('A megosztó nem küld képet ezen a módon – frissítse a Zeylu alkalmazást. Várakozás…');
  }, 15000);
}

function onViewerMessage(msg) {
  switch (msg.t) {
    case 'signal':
      if (msg.from === 'host' && msg.data && typeof msg.data === 'object') onHostSignal(msg.data).catch((err) => console.warn('signal handling failed', err));
      break;
    case 'state':
    case 'host-back':
      viewer.live = Boolean(msg.live);
      viewer.hostPresent = true;
      if (!viewer.live) setOverlay('A megosztás szünetel. Amint folytatódik, itt lesz a kép.');
      else if (hasPicture()) { hideOverlay(); setLive(true); }
      else setOverlay('Kép betöltése…');
      if (!viewer.live) setLive(false);
      watchForOffer();
      break;
    case 'host-away':
      viewer.hostPresent = false;
      // the picture may still come; only cover it if it stopped
      if (!hasPicture() || viewer.direct?.state !== 'connected') setOverlay('A megosztó kapcsolata megszakadt. Várakozás…');
      break;
    case 'direct':
      onViewerDirectSession(msg);
      break;
    case 'count':
      $('#viewerCountText').textContent = `${msg.n} néző`;
      break;
    case 'chat':
      viewerChat().message(msg, viewer.id);
      break;
    case 'chat-limit':
      chatTooFast();
      break;
    case 'closed': viewingEnded(msg.reason); break;
    default: break;
  }
}

/** It is over for this viewer: nothing here comes back by itself. */
function viewingEnded(reason) {
  viewer.closed = true;
  // (signed out, on another tab or device: signed in again, this room opens. Else the room goes from the address: a
  // reload, or the browser opened again with its tabs, does not bring its next sharing here unasked)
  if (reason === 'account' || reason === 'owner') ACCOUNT.forget();
  else history.replaceState(null, '', location.pathname);
  clearTimeout(viewer.retryTimer);
  clearTimeout(viewer.offerTimer);
  closeDirectView();
  setLive(false);
  const why = reason === 'account' || reason === 'owner' ? viewer.signedOut : '';
  setOverlay(why || CLOSED_TEXT[reason] || 'A megosztó befejezte a megosztást. Köszi, hogy néztél!', {
    spinner: false,
    actions: [{ label: 'Vissza a főoldalra', onClick: goHome, primary: true }],
  });
  viewer.signal?.close();
}

const CLOSED_TEXT = {
  dismissed: ERROR_TEXT.dismissed,
  timeout: 'A megosztó nem tért vissza, a szoba bezárult.',
  revoked: 'A megosztó visszavonta a meghívódat.',
  expired: 'A meghívód lejárt.',
  ended: 'A megosztó befejezte a megosztást, ezzel a meghívód is megszűnt.',
  deleted: 'Ezt a szobát törölték: a kódja és a meghívói sem élnek már.',
  attempts: 'Túl sok hibás belépőkód miatt a meghívó megszűnt.',
  'invite-only': 'A szobába ezentúl csak meghívóval lehet belépni.',
  kind: 'A szoba távoli vezérlésre váltott: ide csak párosított eszközök léphetnek be.',
  owner: 'Kijelentkeztél a fiókból, ezért a gép vezérlése is véget ért.',
  account: 'Kijelentkeztél a fiókból, ezért a nézés is véget ért.',
};

function sendToHost(data) {
  viewer.signal?.send({ t: 'signal', to: 'host', data: { ...data, session: viewer.session } });
}

async function onHostSignal(data) {
  if (data.type === 'direct-offer') {
    await onDirectOffer(data);
  } else if (data.type === 'unsupported') {
    clearTimeout(viewer.offerTimer);
    closeDirectView();
    setLive(false);
    if (data.why === 'device') return showRefused();
    setOverlay(data.why === 'hevc' ? 'Ez az eszköz nem tud H.265 képet lejátszani. A megosztó a veszteségmentes képre válthat, vagy nyisd meg az asztali alkalmazásban.'
      : data.why === 'profile' ? WHY_TEXT.profile : data.why === 'encoder' ? WHY_TEXT.encoder : data.why === 'server'
      ? 'A szerver frissítése szükséges.'
      : 'Ez a böngésző nem tudja fogadni a képet. Nyisd meg friss Chrome-ban, Edge-ben, Firefoxban vagy Safariban, vagy az alkalmazásban.', { spinner: false });
  } else if (data.type === 'stats') {
    if (data.session === viewer.session) viewer.hostStats = data;
  } else if (data.type === 'pair-ok' || data.type === 'pair-no') {
    await onPairAnswer(data);
  }
}

function setLive(on) {
  const badge = $('#viewerLive');
  badge.hidden = false;
  badge.classList.toggle('off', !on);
  badge.textContent = on ? 'ÉLŐ' : 'NINCS KÉP';
}

function setOverlay(text, { spinner = true, actions = [] } = {}) {
  const overlay = $('#overlay');
  overlay.classList.remove('leaving');
  overlay.hidden = false;
  $('#spinner').hidden = !spinner;
  const line = $('#overlayText');
  viewer.waits = spinner && !actions.length ? text : '';
  const start = viewer.waits && STARTS.overPicture(viewer.host); // (it is being started again from here: how far that is says more)
  if (start) {
    text = start;
    untoast('start');
  }
  if (line.textContent !== text) {
    line.textContent = text;
    replay(line, 'swap'); // (the new words come up)
  }
  $('#overlayActions').replaceChildren(...actions.map((a) => {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = `btn ${a.primary ? 'btn-primary' : ''}`;
    b.textContent = a.label;
    b.addEventListener('click', a.onClick);
    return b;
  }));
  showControls();
}

/** The waiting glass melts away (style.css: .overlay.leaving), then it is gone. */
function hideOverlay() {
  const overlay = $('#overlay');
  viewer.waits = '';
  if (overlay.hidden || overlay.classList.contains('leaving')) return;
  if (reducedMotion()) { overlay.hidden = true; return; }
  overlay.classList.add('leaving');
  setTimeout(() => {
    if (!overlay.classList.contains('leaving')) return; // (shown again meanwhile)
    overlay.classList.remove('leaving');
    overlay.hidden = true;
  }, 400);
}
function goHome() { location.href = location.pathname; }

async function requestWakeLock() {
  try {
    if ('wakeLock' in navigator && !viewer.wakeLock && document.visibilityState === 'visible') {
      viewer.wakeLock = await navigator.wakeLock.request('screen');
      viewer.wakeLock.addEventListener('release', () => { viewer.wakeLock = null; });
    }
  } catch { /* not allowed – fine */ }
}

function senderEncoderText(st) {
  if (!st) return '–';
  const name = st.hw === true ? st.encoder || 'hardveres' : st.hw === false ? 'szoftveres' : 'ismeretlen';
  return `${name}${Number.isFinite(st.encodeMs) ? ` · ${nf1.format(st.encodeMs)} ms` : ''}`;
}

/* ---- sound level, full screen, statistics ---- */

/** Spatial sound for headphones (our C++ head model, native/common/spatial.cpp): on or off, kept. */
function toggleSpatial() {
  if (IS_IOS) return; // (not there: see sendSpatial)
  viewer.spatial = !viewer.spatial;
  store.set('ss-spatial', viewer.spatial);
  sendSpatial(viewer.direct?.audio);
  syncSpatialUi();
}

/** To the player: spatial on or off – and the first time it is on, our WebAssembly, from which it makes
 *  its head model (only then: nothing extra in the sound's thread while it is off). Not on iPhone / iPad
 *  (WebKit's sound thread is no place for it). */
function sendSpatial(a) {
  if (!a || IS_IOS || a.rate !== 48000) return;
  // the sound's thread says whether the head model plays (direct-audio.js): where the compiled module
  // could not go there (a browser that cannot send one), its bytes go once more; not even then – said
  a.node.port.onmessage ||= ({ data }) => {
    if (!('spatialReady' in data) || !viewer.spatial || data.spatialReady || a.spatialFailed) return;
    if (!a.spatialBytes && a.wasm?.bytes) {
      a.spatialBytes = true;
      try {
        a.node.port.postMessage({ wasm: a.wasm.bytes.slice(0), spatial: true });
        return;
      } catch { /* below */ }
    }
    a.spatialFailed = true;
    toast('A térhatás ebben a böngészőben nem indult el – friss Chrome-ban, Edge-ben, Firefoxban vagy az alkalmazásban megy.', 'warn', 6000);
  };
  try {
    if (viewer.spatial && !a.spatialSent && a.wasm?.module) {
      a.spatialSent = true;
      try {
        a.node.port.postMessage({ wasm: a.wasm.module, spatial: true });
      } catch {
        a.spatialBytes = true;
        a.node.port.postMessage({ wasm: a.wasm.bytes.slice(0), spatial: true }); // (the bytes instead)
      }
    } else {
      a.node.port.postMessage({ spatial: viewer.spatial });
    }
  } catch (err) {
    console.warn('spatial', err); // (a browser that cannot send it there: the plain sound)
  }
}

function syncSpatialUi() {
  const b = $('#btnSpatial');
  b.classList.toggle('active', viewer.spatial);
  b.setAttribute('aria-pressed', String(viewer.spatial));
}

function syncMuteUi() {
  const muted = viewer.muted || viewer.volume === 0;
  $('#btnMute').classList.toggle('muted', muted);
  $('#touchMute').setAttribute('aria-pressed', String(muted));
  $('#volume').value = String(viewer.muted ? 0 : viewer.volume);
  syncDirectVolume();
}

function toggleMute() {
  viewer.muted = !viewer.muted;
  if (!viewer.muted && viewer.volume === 0) viewer.volume = 1;
  $('#btnUnmute').hidden = true;
  viewer.direct?.audio?.ctx.resume().catch(() => {});
  syncMuteUi();
}

function syncFullscreenExit() {
  const active = Boolean(document.fullscreenElement || document.webkitFullscreenElement || $('#watch').classList.contains('pseudo-full'));
  $('#btnExitFullscreen').hidden = !active;
  $('#btnFullscreen').setAttribute('aria-pressed', String(active));
  placeToast();
}

// Browser RAF sampling estimates presentation cadence, not the physical monitor EDID refresh.
function estimateDisplayHz() {
  if (!window.requestAnimationFrame) return;
  const label = $('#displayHz');
  let first, last, frames = 0;
  const intervals = [];
  function sample(t) {
    first ??= t;
    if (last !== undefined && t > last && t - last < 100) intervals.push(t - last);
    last = t;
    if (++frames < 90 && t - first < 3000 && intervals.length < 45) return window.requestAnimationFrame(sample);
    label.textContent = '– Hz';
    if (intervals.length < 15) return;
    intervals.sort((a, b) => a - b);
    const median = intervals[Math.floor(intervals.length / 2)];
    // At 360–500 Hz, even rounding to 0.1 ms affects the median. Average
    // nearby intervals while excluding missed frames and timing outliers.
    const steady = intervals.filter(dt => Math.abs(dt - median) <= median / 2);
    const hz = Math.round(1000 * steady.length / steady.reduce((sum, dt) => sum + dt, 0));
    if (hz >= 20 && hz <= 500) label.textContent = `~${hz} Hz`;
  }
  window.requestAnimationFrame(sample);
}

function toggleFullscreen() {
  const watch = $('#watch'); // the picture and the chat next to it (if open)
  if (document.fullscreenElement || document.webkitFullscreenElement) {
    (document.exitFullscreen || document.webkitExitFullscreen).call(document);
  } else if (watch.requestFullscreen) {
    watch.requestFullscreen({ navigationUI: 'hide' }).catch(() => {});
  } else if (watch.webkitRequestFullscreen) {
    watch.webkitRequestFullscreen();
  } else {
    watch.classList.toggle('pseudo-full'); // an iPhone: the whole window
    syncFullscreenExit();
  }
}

function toggleStats() {
  const box = $('#stats');
  box.hidden = !box.hidden;
  $('#btnStats').setAttribute('aria-pressed', String(!box.hidden));
  if (!box.hidden) directStatsTick();
}

function showControls() {
  const player = $('#player');
  player.classList.add('ui-visible');
  player.classList.remove('idle');
  clearTimeout(viewer.idleTimer);
  viewer.idleTimer = setTimeout(() => {
    if (!$('#overlay').hidden || !$('#btnUnmute').hidden) return;
    player.classList.remove('ui-visible');
    player.classList.add('idle');
  }, 2500);
}

function initViewerUi() {
  const player = $('#player');
  viewerChat();
  // (on the picture – whichever canvas shows it –, and not while a computer is controlled: that double click is its own)
  $('#picturePlace').addEventListener('dblclick', () => { if (!viewer.control.ctl) toggleFullscreen(); });
  player.addEventListener('pointermove', showControls);
  player.addEventListener('pointerdown', showControls);

  const vol = $('#volume');
  vol.value = String(viewer.volume);
  vol.addEventListener('input', () => {
    viewer.volume = Number(vol.value);
    viewer.muted = viewer.volume === 0;
    store.set('ss-volume', viewer.volume);
    if (!viewer.muted) $('#btnUnmute').hidden = true;
    viewer.direct?.audio?.ctx.resume().catch(() => {});
    syncMuteUi();
  });

  $('#btnMute').addEventListener('click', toggleMute);
  $('#btnSpatial').addEventListener('click', toggleSpatial);
  syncSpatialUi();
  $('#btnFullscreen').addEventListener('click', toggleFullscreen);
  $('#btnExitFullscreen').addEventListener('click', () => {
    if (document.fullscreenElement || document.webkitFullscreenElement) {
      const exit = document.exitFullscreen || document.webkitExitFullscreen;
      if (exit) Promise.resolve(exit.call(document)).catch(() => {});
    }
    $('#watch').classList.remove('pseudo-full');
    syncFullscreenExit();
  });
  document.addEventListener('fullscreenchange', syncFullscreenExit);
  document.addEventListener('webkitfullscreenchange', syncFullscreenExit);
  estimateDisplayHz();
  $('#btnStats').addEventListener('click', toggleStats);
  $('#btnControl').addEventListener('click', () => setControl(!viewer.control.want));
  $('#btnScreen').addEventListener('click', nextScreen);
  $('#btnStart').addEventListener('click', openStart);
  viewer.touch = window.ScreenShareTouch.create({
    watch: $('#watch'), stage: $('#picturePlace'), bar: $('#touchBar'), field: $('#touchField'), canvas, store,
    control: () => viewer.control.ctl,
    info: () => ({
      os: viewer.control.os, screens: viewer.control.screens, screen: viewer.control.screen, gaming: viewer.kind === 'gaming',
      width: viewer.direct?.srcW || 0, doubleClickMs: viewer.control.doubleClickMs,
    }),
    say: (text) => toast(text, 'info', 4000),
    changed: syncControlHint, // (its tools came up, or went)
    zoomed: () => { if (viewer.direct) viewer.direct.fitAt = 0; }, // (drawn with as many pixels as are seen now)
    tools: { touchEnd: () => setControl(false), touchScreen: nextScreen, touchMute: toggleMute, touchChat: () => toggleChat(), touchStart: openStart, touchFull: toggleFullscreen },
  });
  $('#touchFull').hidden = !($('#watch').requestFullscreen || $('#watch').webkitRequestFullscreen); // (an iPhone: the window is full already)
  document.addEventListener('fullscreenchange', syncKeyboardLock);
  $('#btnChat').addEventListener('click', () => toggleChat());
  $('#btnChatClose').addEventListener('click', () => toggleChat(false));
  $('#chatPop').addEventListener('click', () => toggleChat(true));
  // open from the start on a wide screen (unless closed last time); below the picture on a narrow one
  toggleChat(store.get('ss-chat-open', null) ?? window.matchMedia('(min-width: 1100px)').matches, false);
  $('#soundInfo').addEventListener('click', () => toast(`${$('#soundInfo').textContent}. ${$('#soundInfo').title}`, 'warn', 9000));
  $('#btnUnmute').addEventListener('click', () => {
    viewer.muted = false;
    if (viewer.volume === 0) viewer.volume = 1;
    $('#btnUnmute').hidden = true;
    viewer.direct?.audio?.ctx.resume().catch(() => {});
    syncMuteUi();
  });

  const viewerKeys = {
    f: toggleFullscreen,
    m: toggleMute,
    h: toggleSpatial,
    s: toggleStats,
    c: () => toggleChat(),
    k: () => { if (!$('#btnControl').hidden) setControl(!viewer.control.want); },
  };
  document.addEventListener('keydown', (e) => {
    if ($('#view-viewer').hidden || e.ctrlKey || e.metaKey || e.altKey || viewer.control.ctl || document.querySelector('dialog[open]')) return;
    if (e.target instanceof Element && e.target.closest('input:not([type=range]), textarea, select')) return;
    const k = e.key.toLowerCase();
    if (k === 'escape' && $('#watch').classList.contains('pseudo-full')) { $('#watch').classList.remove('pseudo-full'); syncFullscreenExit(); }
    else if (!Object.hasOwn(viewerKeys, k)) return;
    else if (!e.repeat) viewerKeys[k](); // (held down: once)
    e.preventDefault();
  });
  document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'visible' && hasPicture()) requestWakeLock(); });
}

/* ===================== DIRECT MODE: the viewer ===================== */
// Every frame is decoded and drawn the moment it arrives, on a low-latency canvas; the sound plays
// and waits only as long as the network makes it (direct-audio.js).

function onViewerDirectSession(msg) {
  if (!DIRECT) return;
  clearTimeout(viewer.offerTimer);
  closeDirectView();
  viewer.direct = {
    udp: msg.session,
    state: 'starting',
    ready: DIRECT.add('viewer', 'host', { session: msg.session, secret: msg.secret, port: msg.port, turn: turnInfo(viewer.iceServers) }),
    negotiated: false,
    decoder: null,
    needKey: true,
    ctx: null,
    pending: new Map(),
    lat: [],
    frames: 0,
    fpsAt: performance.now(),
    drawn: false,
    // the sound (soundTold): connected since then, what the sharer says of its own, what was counted here, wrong since then
    since: 0,
    source: SOUND.sourceFrom(null),
    flow: soundFlow(),
    noSoundSince: 0,
    offset: null,
    rtt: null,
    path: null,
    report: null,
    audio: null,
    audioOpening: false,
  };
}

async function onDirectOffer(data) {
  // the server's session message normally comes first; wait a moment if not
  for (let i = 0; i < 40 && viewer.direct?.udp !== data.udp; i++) await sleep(50);
  viewer.session = data.session;
  const d = viewer.direct;
  if (!d || d.udp !== data.udp) {
    closeDirectView();
    sendToHost({ type: 'direct-fail', why: 'unavailable' });
    return;
  }
  const res = await d.ready;
  if (viewer.direct !== d) return;
  if (!res || res.error) {
    closeDirectView();
    sendToHost({ type: 'direct-fail', why: 'unavailable' });
    return;
  }
  // the sharer's format: one this browser listed (else it is told why – never another format instead)
  const profile = viewer.profiles.includes(data.profile) && strictMedia(data, data.profile) ? data.profile : null;
  if (!profile) return rejectViewProfile(data.profile === HEVC_PROFILE ? 'hevc' : 'profile');
  d.profile = profile;
  // the link's key: the sharer has to prove it holds it, else it is not the sharer (someone in between – the
  // server or whoever took its place); then it is in the keys, and this side proves it too
  let psk;
  let proof;
  if (viewer.key) {
    const ok = await e2eProofOk(viewer.key, 'host', data.session, data.pub, data.proof);
    if (viewer.direct !== d) return;
    if (!ok) {
      closeDirectView();
      sendToHost({ type: 'direct-fail', why: 'insecure' });
      setOverlay('A kapcsolat nem igazolta a szoba kulcsát – valaki közbeállhatott, ezért nem nézem. (Régi a megosztó appja? Frissítse.)', { spinner: false, actions: [{ label: 'Vissza a főoldalra', onClick: goHome }] });
      return;
    }
    psk = viewer.key;
    proof = await e2eProof(psk, 'viewer', data.session, res.pub);
    if (viewer.direct !== d) return;
  }
  // remote desktop / gaming: only a paired computer (its device key), or an approved one of the account
  let device = null;
  if (CONTROL_KINDS.has(viewer.kind)) {
    let c = null;
    try {
      c = await wasmCrypto();
      viewer.device ||= await REMOTE.getDevice(c);
      if (!(viewer.wantPair && viewer.refused)) device = await proveDevice(data, res.pub, psk || null); // (else the computer does not take what we have: asked to pair now)
    } catch { /* (no key of its own: it cannot be let in) */ }
    if (viewer.direct !== d) return;
    if (!device) {
      closeDirectView();
      // (the computer stops offering first: once its owner says yes it offers again – to the paired device)
      sendToHost({ type: 'direct-fail', why: 'device' });
      if (viewer.wantPair && viewer.key && viewer.device && REMOTE.isPub(data.device)) { sendPairRequest(c, data.device); return; }
      showPairing(waitingText());
      return;
    }
    psk = device.psk;
    d.deviceAuth = true;
    d.computer = device.name;
    d.passage = STARTS.beside(DIRECT, viewer.host = device.host);
    STARTS.watching(viewer.host);
  }
  d.negotiated = true;
  d.state = 'connecting';
  DIRECT.connect('host', { pub: data.pub, cands: data.cands, tcp: data.tcp === true, aead: data.aead, psk });
  sendToHost({ type: 'direct-answer', profile, codec: CODEC_OF[profile], pub: res.pub, cands: res.cands, tcp: res.tcp === true, aead: res.aead, ...(proof ? { proof } : {}), ...device?.answer });
  if (!hasPicture()) setOverlay('Kapcsolódás a megosztóhoz…');
}

/** A computer that lets in devices only offers a connection: what this browser proves itself with where it is one – paired with
 *  it, or both approved in the account (as the apps: engine.cpp). The two keys' secret goes into the connection's keys, beside
 *  the room's own where there is one. pub: this end's fresh key. null: not known to each other. */
async function proveDevice(offer, pub, roomKey = null) {
  const computer = offer.device;
  const known = REMOTE.isPub(computer) ? REMOTE.paired.get(computer) || await ACCOUNT.trusted(computer) : null;
  if (!known) return null;
  const c = await wasmCrypto();
  const mine = await REMOTE.getDevice(c);
  const secret = await mine.shared(computer);
  if (!secret) return null;
  const answer = { device: mine.pub, deviceProof: REMOTE.protocol.proof(c, secret, 'viewer', offer.session, pub) };
  const psk = REMOTE.protocol.psk(c, secret, roomKey, offer.session, offer.pub, pub);
  secret.fill(0);
  return { host: computer, name: known.name, psk, answer };
}

function closeDirectView() {
  const d = viewer.direct;
  if (!d) return;
  stopControl(); // (what is held is let go there first)
  viewer.direct = null;
  if (d.drawn) setLive(false); // (what is still seen, behind the words over it, is its last picture)
  d.passage?.close();
  d.codecWorker?.close();
  d.nextPicture = null;
  try { d.decoder?.close(); } catch { /* already closed */ }
  d.latest?.close();
  d.latest = null;
  closeDirectAudio(d);
  $('#soundInfo').hidden = true;
  DIRECT?.remove('host');
}

function onViewerDirectEvent(name, id, info, more) {
  const d = viewer.direct;
  if (!d || id !== 'host' || d.passage?.on(name, info, more) || !info) return;
  if (name === 'state') {
    Object.assign(d, { state: info.state, path: info.path, rtt: info.rtt ?? d.rtt, aead: info.aead ?? d.aead });
    if (info.state === 'connected') {
      d.since ||= performance.now();
      d.passage?.up();
    }
    if (info.state === 'connected' && viewer.control.want) askControl();
    syncControlUi();
    if (info.state === 'failed') {
      closeDirectView();
      const why = info.diag && !info.diag.server && !info.diag.turn && !info.diag.tcp ? 'udp-blocked' : 'udp';
      sendToHost({ type: 'direct-fail', why });
      setOverlay(`A kapcsolat nem jött létre: ${WHY_TEXT[why]}. Újrapróbálom…`);
    } else if (info.state === 'lost' || info.state === 'closed') {
      closeDirectView();
      if (!viewer.closed) {
        setOverlay('A kapcsolat megszakadt. Újracsatlakozás…');
        sendToHost({ type: 'recall' });
      }
    }
  } else if (name === 'control' && info.sound) {
    d.source = SOUND.sourceFrom(info.sound);
    showSound(d);
  } else if (name === 'control') {
    onControlAnswer(info);
  } else if (name === 'clock') {
    d.offset = info.offset;
    d.rtt = info.rtt;
  } else if (name === 'stats') {
    d.report = info;
  }
}

function rejectViewProfile(why = 'profile') {
  closeDirectView(); sendToHost({ type: 'direct-fail', why }); setLive(false);
  setOverlay(why === 'hevc' ? 'Ez az eszköz nem tud H.265 képet lejátszani. A megosztó a veszteségmentes képre válthat, vagy nyisd meg az asztali alkalmazásban.' : WHY_TEXT.profile, { spinner: false });
}

/* ===================== REMOTE CONTROL from the browser (paired devices only) ===================== */
// The apps' protocol (remote-control.js): pairing once – only over the room's link and with the owner's yes at
// the computer – then every connection proves this browser's device key. Control itself is the computer's to
// give (its owner allows it, or allowed it when pairing); a guest never gets it, a watching room never applies it.

const PAIR_TEXT = {
  closed: 'A másik gépen most nincs nyitva a párosítás. Ott válaszd az Eszköz párosítása lehetőséget, majd itt kérd újra a párosítást.',
  denied: 'A másik gépen nem engedélyezték a párosítást.',
  insecure: 'A párosítás nem igazolta a szoba kulcsát (valaki közbeállhatott), ezért nem párosítottam.',
  unsupported: 'Ez a gép nem fogad párosítást.',
};

/** The account's computer in this room, as its list has it. */
const roomComputer = () => ACCOUNT.state?.computers?.find((c) => c.rooms?.some((r) => r.code === viewer.code));

/** Why the account alone does not open its computer from here ('': a yes to this browser would not help). */
const waitingText = () => {
  const a = ACCOUNT.state;
  return a && roomComputer()?.own && ACCOUNT.words.someApproved(a) && !ACCOUNT.words.canApprove(a)
    ? 'Ez az eszköz még jóváhagyásra vár. Engedélyezd egy már jóváhagyott eszközödön (Profil, Eszközök), vagy párosítsd ezzel a géppel. ' : '';
};

/** The computer does not let this browser in: it is not paired, and the account's word is not enough there. */
function showRefused() {
  viewer.refused = true;
  showPairing(waitingText());
}

/** The account's lists are others (null: signed out). The computer that waited for this browser's approval is asked again. */
function onLists(state) {
  STARTS.account(state);
  if (!viewer.unapproved || !state || waitingText() || viewer.direct || viewer.closed || viewer.wantPair) return;
  viewer.unapproved = false;
  setOverlay('Kapcsolódás…');
  sendToHost({ type: 'recall' });
}

/** How the link that pairs with it is found on the other computer (as the apps say it: control_panel.h). */
const pairingHelp = (os) => 'Erre csak egyszer van szükség. '
  + (os === 'mac' ? 'A másik Macen kattints a menüsorban a Zeylu ikonjára, és válaszd az Eszköz párosítása… pontot: ez a linket is kimásolja. '
    : 'A másik gépen, a Zeylu megosztási ablakában nyomd meg az Eszköz párosítása, majd a Link másolása gombot. ')
  + 'A linket illeszd be ide, és ott hagyd jóvá a párosítást.';

/** Not paired with this computer: how to pair. Only its full link does it (the key in it proves the computer): the one
 *  this page was opened with, or one pasted here. */
function showPairing(text = '') {
  viewer.unapproved = Boolean(waitingText());
  if (viewer.key) {
    setOverlay(text || 'Ezt a gépet csak párosított eszköz irányíthatja. Kérj párosítást: a gépnél hagyják jóvá.', {
      spinner: false,
      actions: [{ label: 'Párosítás kérése', primary: true, onClick: requestPairing }, { label: 'Vissza a főoldalra', onClick: goHome }],
    });
    return;
  }
  const os = roomComputer()?.os;
  setOverlay(`${text || 'Ezt a gépet csak párosított eszköz irányíthatja. '}${pairingHelp(os)}`, { spinner: false });
  overlayForm({
    field: 'a szoba teljes linkje',
    ok: 'Párosítás',
    onSubmit(link, input) {
      const code = parseCode(link);
      const key = parseRoomKey(link);
      if (!key || code.length < 4) {
        toast('Ehhez a teljes link kell: a szobakód önmagában nem elég. Másold ki a másik gépen a teljes linket, és azt illeszd be.', 'warn', 8000);
        shake(input);
        return;
      }
      const room = `#${code}.${base32(key)}`;
      if (code !== viewer.code) { location.hash = room; return; } // (another room of that computer: it opens there)
      viewer.key = key;
      history.replaceState(null, '', room);
      requestPairing();
    },
  });
}

function requestPairing() {
  viewer.wantPair = true;
  setOverlay('Párosítás kérése…');
  sendToHost({ type: 'recall' }); // (the computer offers again: the request goes with it)
}

function sendPairRequest(c, hostDev) {
  const nonce = b64(crypto.getRandomValues(new Uint8Array(16)));
  const { pub, name } = viewer.device;
  viewer.pair = { host: hostDev, nonce, session: viewer.session };
  const mac = REMOTE.protocol.pairAsk(c, viewer.key, viewer.session, pub, nonce, name);
  sendToHost({ type: 'pair-request', pub, name, nonce, mac });
  const code = REMOTE.protocol.code(c, hostDev, pub, viewer.session);
  setOverlay(`Párosítás: hagyd jóvá a másik gépen. Mindkét képernyőn ugyanennek a kódnak kell állnia: ${code}`, {
    actions: [{ label: 'Mégse', onClick: () => { viewer.pair = null; viewer.wantPair = false; showPairing(); } }],
  });
}

async function onPairAnswer(data) {
  const p = viewer.pair;
  if (!p || data.session !== p.session) return;
  viewer.pair = null;
  viewer.wantPair = false;
  if (data.type !== 'pair-ok') {
    showPairing(PAIR_TEXT[data.why] || PAIR_TEXT.denied);
    return;
  }
  const c = await wasmCrypto();
  const name = typeof data.name === 'string' ? data.name : '';
  // the computer's answer: its key (the one it offered) and the room's key over both keys and our nonce
  const mac = REMOTE.protocol.pairAnswer(c, viewer.key, p.session, String(data.pub), viewer.device.pub, p.nonce, name);
  if (!REMOTE.protocol.equal(String(data.pub), p.host) || !REMOTE.protocol.equal(mac, String(data.mac))) {
    showPairing(PAIR_TEXT.insecure);
    return;
  }
  if (!REMOTE.paired.add(p.host, name)) {
    showPairing('A párosítást ez a böngésző nem tudta elmenteni (privát ablak?).');
    return;
  }
  viewer.refused = false;
  const code = REMOTE.protocol.code(c, p.host, viewer.device.pub, p.session);
  toast(`Párosítva: ${name.slice(0, 64) || 'a gép'} (kód: ${code}).`, 'info', 6000);
  setOverlay('Párosítva. Kapcsolódás…'); // (the computer connects again, now to the paired device)
}

const CONTROL_TEXT = {
  denied: 'A gép tulajdonosa nem engedélyezte az irányítást.',
  locked: 'A gép képernyője zárolva van: amíg zárolva van, nem irányítható.',
  session: 'Ez a szoba csak nézésre szól, irányítani nem lehet.',
  unsupported: 'Ez a gép nem tud bemenetet fogadni.',
  taken: 'A gép tulajdonosa visszavette az irányítást.',
  other: 'Egy másik eszköz vette át az irányítást.',
  permission: 'A Mac tulajdonosa még nem adott Kisegítő hozzáférést a Zeylu alkalmazásnak, addig nem lehet irányítani.',
  timeout: 'Az irányítási kérés lejárt. Próbáld újra.',
  busy: 'Erről az eszközről már van függőben lévő irányítási kérés.',
  disabled: 'Ez a gép most csak nézhető: a tulajdonosa kikapcsolta rajta az irányítást.',
  device: 'Ezt az eszközt kivették a gép engedélyezett eszközei közül, ezért az irányítás véget ért.',
};

/** The control button: only for a paired, connected computer. */
function syncControlUi() {
  const btn = $('#btnControl');
  if (!btn) return;
  const d = viewer.direct;
  btn.hidden = !(CONTROL_KINDS.has(viewer.kind) && d?.deviceAuth && d.state === 'connected');
  $('#watch').classList.toggle('control-room', CONTROL_KINDS.has(viewer.kind)); // (the page's controls: beside the picture)
  const st = viewer.control.state;
  btn.setAttribute('aria-pressed', String(st === 'granted'));
  btn.classList.toggle('asking', st === 'asked');
  btn.title = st === 'granted' ? 'Irányítás befejezése' : st === 'asked' ? 'Irányítás kérése…' : 'A gép irányítása (K)';
  btn.setAttribute('aria-label', btn.title);
  const { screens, screen } = viewer.control;
  $('#btnScreen').hidden = !(st === 'granted' && screens > 1);
  $('#btnScreen').textContent = `${screen + 1}/${screens}`;
  syncStartUi();
  viewer.touch?.sync();
}

/* ---- „Indítás és BIOS” (power-view.js) of the computer that is watched here */

const openStart = () => STARTS.open(viewer.host, viewer.direct?.computer || viewer.computer || '');

/** Once it is known that this computer has that; also while it is away. */
function syncStartUi() {
  $('#btnStart').hidden = $('#touchStart').hidden = !STARTS.startable(viewer.host);
}

/** The restart that was asked for from here has come further: said over the picture – or in its place, as long as there is none. */
function onStartTold(computer, was, way) {
  if (computer !== viewer.host) return;
  syncStartUi();
  if (was === (way?.state ?? '')) return;
  const waiting = Boolean(viewer.waits) && !$('#overlay').hidden;
  if (waiting) setOverlay(viewer.waits);
  const note = window.ScreenSharePowerWords.noteOf(was, way);
  if (note && !STARTS.shows(computer) && !(waiting && STARTS.overPicture(computer))) toast(`${note.title}. ${note.text}`, note.tone === 'bad' ? 'warn' : 'info', note.seconds * 1000, 'start');
}

function setControl(want) {
  const c = viewer.control;
  c.want = want;
  if (!want) {
    stopControl(false);
    askedControl(false);
    syncControlUi();
    return;
  }
  if (!CONTROL_KINDS.has(viewer.kind)) { c.want = false; toast(CONTROL_TEXT.session, 'warn'); return; }
  c.state = 'asked';
  askControl();
  syncControlUi();
}

const CONTROL_ASK_MS = 400;
const CONTROL_ANSWER_MS = 60000; // the owner's time to say yes (the apps': engine.h kControlAnswerMs)
const askedControl = (want) => DIRECT?.sendControl({ want, request: viewer.control.request });
function stopAsking() {
  const c = viewer.control;
  clearInterval(c.askTimer);
  clearTimeout(c.answerTimer);
  c.askTimer = c.answerTimer = 0;
}

/** Asked until the computer answers (a lost packet is asked again). While its owner is asked: less often – the answer can
 *  be lost too. Each question has its number: an answer to an older one is not taken for this one's. */
function askControl() {
  const c = viewer.control;
  stopAsking();
  if (!c.want || viewer.direct?.state !== 'connected') return;
  c.state = 'asked';
  c.request++;
  askedControl(true);
  let tries = 0;
  let ticks = 0;
  c.askTimer = setInterval(() => {
    if (c.state !== 'asked' || !c.want || viewer.direct?.state !== 'connected') { stopAsking(); return; }
    if (c.answerTimer && ++ticks % 6) return;
    if (++tries > 25) { if (!c.answerTimer) controlTimedOut(); return; }
    askedControl(true);
  }, CONTROL_ASK_MS);
}

function controlTimedOut() {
  stopAsking();
  viewer.control.want = false;
  viewer.control.state = 'off';
  askedControl(false);
  toast(CONTROL_TEXT.timeout, 'warn', 5000);
  syncControlUi();
}

const SCREEN_CHANGE_MS = 4000; // another screen was chosen: no longer than this are clicks held back
/** Another of the computer's screens, please: asked until it is there. What is clicked meanwhile is on the old picture. */
function nextScreen() {
  const c = viewer.control;
  if (!c.ctl || c.screens < 2) return;
  const wanted = (c.screen + 1) % c.screens;
  c.awaited = false;
  c.ctl.holdBack(SCREEN_CHANGE_MS);
  clearInterval(c.screenTimer);
  let tries = 0;
  const ask = () => {
    if (!c.ctl || c.screen === wanted || ++tries > 20) { clearInterval(c.screenTimer); return; }
    DIRECT.sendControl({ screen: wanted });
  };
  c.screenTimer = setInterval(ask, CONTROL_ASK_MS);
  ask();
}

/** The computer says how many screens it has and which one it shares. */
function onScreens(msg) {
  const c = viewer.control;
  const before = c.screen;
  c.screens = Math.max(1, Math.min(16, Math.trunc(msg.screens)));
  c.screen = Math.max(0, Math.min(c.screens - 1, Math.trunc(Number(msg.screen)) || 0));
  if (msg.granted === true || c.screen === before) return;
  c.awaited = true; // (its picture begins with a whole one: see drawDirectFrame)
  c.ctl?.holdBack(SCREEN_CHANGE_MS);
}

function onControlAnswer(msg) {
  const c = viewer.control;
  if (Number.isFinite(msg.typed)) { c.ctl?.typed(msg.typed); return; }
  if (Number.isFinite(msg.screens)) {
    onScreens(msg);
    if (typeof msg.granted !== 'boolean') { syncControlUi(); return; }
  } else if (msg.granted === true) { c.screens = 1; c.screen = 0; }
  if (Number.isFinite(msg.request) && msg.request !== c.request) return;
  if (msg.pending === true) {
    if (c.askTimer && !c.answerTimer) c.answerTimer = setTimeout(controlTimedOut, CONTROL_ANSWER_MS);
    return;
  }
  if (typeof msg.granted !== 'boolean') return;
  stopAsking();
  if (msg.granted) {
    if (!c.want) { askedControl(false); return; }
    if (c.ctl) return; // (granted again: the same control)
    c.pads = Math.max(0, Math.min(4, Math.trunc(Number(msg.pads)) || 0));
    c.os = typeof msg.os === 'string' ? msg.os : '';
    c.doubleClickMs = msg.doubleClick >= 100 && msg.doubleClick <= 5000 ? msg.doubleClick : 0;
    c.awaited = false;
    const gaming = viewer.kind === 'gaming';
    c.ctl = REMOTE.createController({
      element: canvas(),
      send: (body) => DIRECT.sendInput(body),
      offset: () => viewer.direct?.offset ?? NaN,
      pads: c.pads,
      mode: gaming ? 'gaming' : 'remote',
      text: msg.text === true,
      onLock: () => syncControlUi(),
      onRelease: () => viewer.touch.released(),
      onTakeBack: () => {
        setControl(false);
        toast(`Az egér és a billentyűzet újra ezé a gépé. ${gaming ? 'Játékhoz' : 'Irányításhoz'} nyomd meg a K-t vagy a nyíl gombot.`, 'info', 5000);
      },
    });
    c.state = 'granted';
    syncKeyboardLock();
    viewer.touch.begin();
    fillWindow(viewer.touch.shown);
    toast(viewer.touch.shown
      ? (gaming ? 'Irányítod a gépet. Az ujjad az egeret mozgatja, egy érintés kattint.' : 'Irányítod a gépet. Egy érintés kattint, a hosszú a jobb gomb, két ujjal görgetsz.')
      : `Irányítod a gépet.${gaming ? ' Kattints a képre az egér befogásához, az Esc engedi el.' : ''} Vissza: ${TAKE_BACK}. Itt maradnak például: ${STAYS_HERE}.`, 'info', 6000);
  } else {
    stopControl(false);
    c.want = false;
    c.state = 'off';
    if (msg.why && msg.why !== 'released') toast(CONTROL_TEXT[msg.why] || 'Az irányítás véget ért.', 'warn', 5000);
  }
  syncControlUi();
}

// the way back with a keyboard, and what never leaves this computer: the page is not told of such keys – but in full screen,
// where the browser has a Keyboard Lock (Chromium), of most of them it is
const TAKE_BACK = IS_MAC ? 'bal Control + bal Option' : 'bal Ctrl + bal Alt';
const STAYS_HERE = IS_MAC ? 'Cmd+Tab, Cmd+Q, Cmd+W' : 'Alt+Tab, Ctrl+W, a Win gomb';

/** The way back is in sight as long as the mouse and the keyboard are the computer's. */
function syncControlHint() {
  const on = Boolean(viewer.control.ctl) && !viewer.touch?.shown;
  $('#watch').classList.toggle('controlling', on);
  const hint = $('#controlHint');
  hint.hidden = !on;
  hint.textContent = `Irányítod a gépet · vissza: ${TAKE_BACK}`;
  hint.title = `Ezen a gépen maradnak például: ${STAYS_HERE}.${navigator.keyboard?.lock ? ' Teljes képernyőn a legtöbbjük is átmegy.' : ''}`;
}

/** Control ends here: everything held is let go there (sent at once). keepWant: asked again on the next connection. */
function stopControl(keepWant = true) {
  const c = viewer.control;
  stopAsking();
  clearInterval(c.screenTimer);
  c.ctl?.stop();
  c.ctl = null;
  c.state = keepWant && c.want ? 'asked' : 'off';
  syncKeyboardLock();
  viewer.touch?.end();
  syncControlHint();
  if (c.state === 'off') fillWindow(false); // (else it comes back in a moment)
}

/** A phone that controls a computer: the picture and the tools have the whole window – and only for so long. */
function fillWindow(on) {
  const watch = $('#watch');
  if (on === viewer.ownFull) return;
  if (on && (watch.classList.contains('pseudo-full') || document.fullscreenElement || document.webkitFullscreenElement)) return;
  viewer.ownFull = on;
  watch.classList.toggle('pseudo-full', on);
  syncFullscreenExit();
}

/** In full screen while controlling: the keys the browser keeps for itself (Esc, Alt+Tab…) go to the computer too,
 *  where the browser allows it (Keyboard Lock: Chromium). */
function syncKeyboardLock() {
  const kb = navigator.keyboard;
  if (!kb?.lock) return;
  if (viewer.control.ctl && document.fullscreenElement) kb.lock().catch(() => {});
  else kb.unlock();
}

/** The lossless picture (SLP1): decoded by our C++ codec (WebAssembly, in a worker) into BGRA pixels. Only
 *  the newest frame waits; one that came while another was decoded replaces the one waiting. */
async function decodeLatestPicture(d, meta, data) {
  if (d.decodingPicture) {
    if (d.nextPicture) d.decodeDrops = (d.decodeDrops || 0) + 1;
    d.nextPicture = { meta, data };
    return;
  }
  d.decodingPicture = true;
  try {
    d.codecWorker ||= ScreenShareWasm.createPixelWorker();
    const { pixels, w, h } = await d.codecWorker.decode(data);
    if (viewer.direct !== d) return;
    const frame = new VideoFrame(pixels, {
      format: 'BGRA', codedWidth: w, codedHeight: h, timestamp: Math.round(meta.ts),
      colorSpace: { primaries: 'bt709', transfer: 'iec61966-2-1', matrix: 'rgb', fullRange: true },
    });
    d.decoded = (d.decoded || 0) + 1;
    d.pending.set(frame.timestamp, meta.capture);
    queueDirectFrame(d, frame);
  } catch (error) {
    // a damaged frame is only that one (each stands alone); a codec that never gave a picture cannot play it
    console.warn('SLP1 decode', error);
    d.decodeErrors = (d.decodeErrors || 0) + 1;
    if (viewer.direct === d && !d.decoded && d.decodeErrors >= 3) rejectViewProfile();
  } finally {
    d.decodingPicture = false;
    const next = d.nextPicture;
    d.nextPicture = null;
    if (next && viewer.direct === d) decodeLatestPicture(d, next.meta, next.data);
  }
}
// Inspect the SPS profile_idc (after NAL header and first SPS byte). No format fallback.
function hevcSpsProfile(data) {
  for (let i=0; i+6<data.length; ++i) {
    if (data[i] !== 0 || data[i+1] !== 0) continue;
    const at = data[i+2] === 1 ? i+3 : data[i+2] === 0 && data[i+3] === 1 ? i+4 : -1;
    if (at >= 0 && at+3<data.length && ((data[at]>>1)&63) === 33) return data[at+3]&31;
  }
  return null;
}
function decodeDirectVideo(d, meta, data) {
  if (d.profile === SLP1_PROFILE) return decodeLatestPicture(d, meta, data);
  if ((!viewer.hevcConfig && !viewer.hevcMain10Config) || !isHevcAnnexB(data)) return rejectViewProfile('hevc');
  try {
    if (meta.key) {
      const profile = hevcSpsProfile(data);
      if (profile !== null) {
        const config = profile === 2 ? viewer.hevcMain10Config : profile === 1 ? viewer.hevcConfig : null;
        if (!config) return rejectViewProfile('hevc');
        if (d.decoder && d.activeConfig !== config) {
          d.decoder.close(); d.decoder = null; d.pending.clear(); d.latest?.close(); d.latest = null;
        }
        d.activeConfig = config;
      }
    }
    const config = d.activeConfig || viewer.hevcConfig;
    if (!config) return rejectViewProfile('hevc');
    if (!d.decoder) {
      const decoder = new VideoDecoder({
        output(frame) { if (viewer.direct !== d || d.decoder !== decoder) frame.close(); else { d.decoded = (d.decoded || 0) + 1; queueDirectFrame(d, frame); } },
        error(error) {
          if (viewer.direct !== d || d.decoder !== decoder) return;
          console.warn('HEVC decoder', error);
          // a decoder that never gave a picture cannot play this stream: the viewer is told why. One that
          // did (a damaged frame, the GPU busy or reset) is made anew and goes on from the next keyframe.
          d.decodeErrors = (d.decodeErrors || 0) + 1;
          if (!d.decoded && d.decodeErrors >= 3) return rejectViewProfile('hevc');
          d.decoder = null; d.pending.clear(); d.needKey = true; DIRECT.keyframe();
        }
      });
      d.decoder = decoder; decoder.configure(config); d.needKey = true;
    }
    if (d.decoder.decodeQueueSize >= 4 || d.pending.size >= 16) {
      d.decoder.reset(); d.decoder.configure(config); d.pending.clear(); d.needKey = true;
      d.decodeDrops = (d.decodeDrops || 0) + 1; DIRECT.keyframe();
    }
    if (d.needKey && !meta.key) { DIRECT.keyframe(); return; }
    const timestamp = Math.round(meta.ts); d.pending.set(timestamp, meta.capture);
    d.decoder.decode(new EncodedVideoChunk({ type: meta.key ? 'key' : 'delta', timestamp, data })); d.needKey = false;
  } catch (error) {
    // (a decoder closed by an error its callback has not told yet: made anew there, not refused here)
    if (d.decoder?.state === 'closed') {
      d.decodeErrors = (d.decodeErrors || 0) + 1;
      if (!d.decoded && d.decodeErrors >= 3) return rejectViewProfile('hevc');
      d.decoder = null; d.pending.clear(); d.needKey = true; DIRECT.keyframe(); return;
    }
    console.warn('HEVC decode', error); rejectViewProfile('hevc');
  }
}

// Only the newest decoded frame is drawn: when drawing falls behind (a busy computer), older
// frames are dropped instead of waiting in line.
function queueDirectFrame(d, frame) {
  if (d.latest) {
    d.drawDrops = (d.drawDrops || 0) + 1;
    d.pending.delete(d.latest.timestamp);
    d.latest.close();
  }
  d.latest = frame;
  if (d.drawQueued) return;
  d.drawQueued = true;
  if (!d.drawPort) {
    const channel = new MessageChannel();
    channel.port1.onmessage = () => {
      d.drawQueued = false;
      const next = d.latest;
      d.latest = null;
      if (next) drawDirectFrame(d, next);
    };
    d.drawPort = channel.port2;
  }
  d.drawPort.postMessage(0);
}

// Drawn at once, outside the page's frame cycle: a low-latency ("desynchronized") canvas
// goes to the screen without waiting for the browser's compositor.
function drawDirectFrame(d, frame) {
  if (viewer.direct !== d) {
    frame.close();
    return;
  }
  const el = canvas();
  // Drawn at most at the screen's own pixels: at the picture's own size whenever the window has room
  // for it (pixel for pixel), else what the screen can show anyway – a 4K picture on a phone's screen
  // takes a quarter of the memory and the work (a 4K canvas made iPhones' Safari give up). Looked at
  // again each second (a resize) and when the picture's size changes; the frame itself stays exact.
  const now = performance.now();
  if (frame.displayWidth !== d.srcW || frame.displayHeight !== d.srcH || !(now - (d.fitAt || 0) < 1000)) {
    d.srcW = frame.displayWidth;
    d.srcH = frame.displayHeight;
    d.fitAt = now;
    const dpr = window.devicePixelRatio || 1;
    const box = el.clientWidth > 0 ? el : el.parentElement; // (the first frame: the canvas is still hidden – its place's size)
    const seen = dpr * (viewer.touch?.zoom || 1); // (a part of it made bigger here is drawn with more pixels)
    let fit = box.clientWidth > 0 && box.clientHeight > 0 ? Math.min(1, (box.clientWidth * seen) / d.srcW, (box.clientHeight * seen) / d.srcH) : 1;
    if (IS_IOS) fit = Math.min(fit, Math.max(Math.sqrt((2560 * 1440) / (d.srcW * d.srcH)), Math.min(1, (box.clientWidth * dpr) / d.srcW)));
    d.drawW = Math.max(2, Math.round(d.srcW * fit));
    d.drawH = Math.max(2, Math.round(d.srcH * fit));
  }
  const w = d.drawW;
  const h = d.drawH;
  const capture = d.pending.get(frame.timestamp);
  d.pending.delete(frame.timestamp);
  if (d.screenFrom !== undefined && frame.timestamp >= d.screenFrom) { // (the other screen's picture is here: clicks are meant for it)
    d.screenFrom = undefined;
    viewer.control.ctl?.holdBack(0);
  }
  try {
    let target = el;
    for (let tries = 0; tries < 2; tries++) {
      if (target.width !== w || target.height !== h) {
        target.width = w;
        target.height = h;
        viewer.touch?.fit();
      }
      const r = pictureRenderer(target, frame);
      try {
        if (!r) throw Error('A képkocka megjelenítéséhez nincs rajzfelület.');
        r.draw(frame, w, h);
        break;
      } catch (err) {
        if (r?.kind !== 'gl') throw err;
        console.warn('webgl picture', err);
        target = freshCanvas(target); // (and drawn again, in 2D)
        viewer.control.ctl?.attach(target);
      }
    }
  } catch (err) {
    d.drawDrops = (d.drawDrops || 0) + 1;
    setOverlay('A böngésző nem tudta megjeleníteni a teljes képméretet.', { spinner: false });
    d.drawn = false;
    return;
  } finally {
    frame.close(); // always: a frame not given back holds the decoder's memory (4K: 12 MB each)
  }
  d.frames++;
  if (capture && d.offset != null) {
    d.lat.push(clockNow() + d.offset - capture);
    if (d.lat.length > 60) d.lat.shift();
  }
  if (!d.drawn) {
    d.drawn = true;
    const shown = canvas(); // (a new one, if WebGL could not draw)
    shown.hidden = false;
    replay(shown, 'arrive'); // (the picture settles in)
    if (viewer.live) {
      hideOverlay();
      setLive(true);
    }
    d.passage?.picture();
    requestWakeLock();
  }
}

/* ---- the viewer's sound: lossless (FLAC – our decoder, WebAssembly) ---- */

/** What came of the sound and how far it got, from the first packet to what the output was given (SOUND.tell). */
const soundFlow = () => ({ received: 0, refused: 0, decoded: 0, dry: 0, receivedAt: 0, decodedAt: 0, askedAt: 0, audibleAt: 0, heardAt: 0 });

async function openDirectAudio(d, channels, rate) {
  closeDirectAudio(d);
  // at the sound's own rate: the browser converts it to the speakers' (before, speakers at any other – 44.1 kHz
  // headphones, 96 kHz – stayed silent); fewer speakers than channels get a downmix (direct-audio.js)
  const ctx = new AudioContext({ sampleRate: rate, latencyHint: 'interactive' });
  const max = ctx.destination.maxChannelCount || ctx.destination.channelCount;
  try {
    await ctx.audioWorklet.addModule('/direct-audio.js');
  } catch (err) {
    ctx.close().catch(() => {});
    throw err;
  }
  // our WebAssembly: the lossless sound (FLAC)
  const wasm = await globalThis.ScreenShareWasm?.load().catch(() => null) ?? null;
  if (viewer.direct !== d || !wasm) {
    ctx.close().catch(() => {});
    return null;
  }
  const out = Math.min(max, Math.max(Math.min(2, max), channels));
  ctx.destination.channelCount = out;
  ctx.destination.channelInterpretation = 'discrete';
  const node = new AudioWorkletNode(ctx, 'direct-audio', { numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [out], processorOptions: { channels, rate } });
  const gain = ctx.createGain();
  gain.channelInterpretation = 'discrete';
  node.connect(gain).connect(ctx.destination);
  d.audio = { ctx, node, gain, channels, rate, out, wasm, flow: d.flow, missing: 0, skipped: 0, wait: 0 };
  node.port.addEventListener('message', ({ data }) => {
    if (d.audio?.ctx !== ctx || !('missing' in data)) return;
    d.audio.missing = data.missing;
    d.audio.skipped = data.skipped;
    d.audio.wait = data.wait;
    d.flow.dry = data.dry;
    d.flow.askedAt = performance.now();
    if (data.out * gain.gain.value >= SOUND.AUDIBLE) d.flow.heardAt = d.flow.askedAt;
  });
  node.port.start();
  sendSpatial(d.audio);
  syncDirectVolume();
  ctx.resume().catch(() => {});
  // a browser opened from a link (no click yet) keeps the sound off: one click turns it on
  setTimeout(() => { if (ctx.state === 'suspended' && d.audio?.ctx === ctx && !viewer.muted) $('#btnUnmute').hidden = false; }, 400);
  return d.audio;
}

function closeDirectAudio(d) {
  const a = d.audio;
  if (!a) return;
  d.audio = null;
  a.ctx.close().catch(() => {});
}

function syncDirectVolume() {
  const a = viewer.direct?.audio;
  if (a) a.gain.gain.value = viewer.muted ? 0 : viewer.volume;
}

/** A lossless packet: the frame before it again first (a lost packet's sound, at its own time), then this
 *  one – planes to the player (it places them by their time: what it has already is the same). */
function playLossless(a, pair, meta, data) {
  if (!a.wasm || data.length < 2) return;
  const flow = a.flow;
  const header=data[0]|data[1]<<8,len=header&0x3fff;
  if(!len||len>data.length-2){flow.refused++;return;}
  const play=(packet,raw,previous)=>{
    let pcm,ch,frames;
    const pc = Math.min(2, a.channels - pair * 2);
    if(raw){
      ch = pc;
      if(ch<1||!packet.length||packet.length%(ch*4)||packet.length/(ch*4)>512){flow.refused++;return;}
      frames=packet.length/(ch*4);pcm=new Float32Array(frames*ch);
      const v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength);
      const words = new Uint32Array(pcm.buffer);
      for (let i = 0; i < words.length; ++i) words[i] = v.getUint32(i * 4, true);
    }else{const decoded=a.wasm.flac.decode(packet);if(!decoded || a.rate !== 48000 || decoded.channels !== pc){flow.refused++;return;}pcm=decoded.pcm;ch=decoded.channels;frames=pcm.length/ch;}
    if (!previous) {
      flow.decoded += frames;
      flow.decodedAt = performance.now();
      if (pcm.some((x) => Math.abs(x) >= SOUND.AUDIBLE)) flow.audibleAt = flow.decodedAt;
    }
    const words = new Uint32Array(pcm.buffer, pcm.byteOffset, pcm.length);
    const planes = Array.from({ length: ch }, (_, c) => {
      const out = new Uint32Array(frames);
      for (let i = 0; i < frames; ++i) out[i] = words[i * ch + c];
      return new Float32Array(out.buffer);
    });
    a.node.port.postMessage({pair,ts:meta.ts-(previous?frames*1e6/a.rate:0),frames,planes},planes.map(p=>p.buffer));
  };
  if(data.length>2+len)play(data.subarray(2+len),Boolean(header&0x4000),true);
  play(data.subarray(2,2+len),Boolean(header&0x8000),false);
}

async function playDirectAudio(d, meta, data) {
  if (!canDirect.audio) return; // this browser has no way to play it
  const channels = meta.sub >> 4, pair = meta.sub & 3;
  if (!(meta.sub & LOSSLESS) || channels < 1 || channels > 8 || pair * 2 >= channels || data.length > 1100) return;
  let rate = 48000;
  if (meta.sub & 4) {
    if (data.length < 6) return;
    rate = new DataView(data.buffer, data.byteOffset, data.byteLength).getUint32(0, true);
    if (!supportedAudioRate(rate)) return;
    data = data.subarray(4);
  }
  let a = d.audio;
  if (!a || a.channels !== channels || a.rate !== rate) {
    const key = `${rate}/${channels}/${viewer.spatial}`;
    if (d.audioOpening || (d.audioErrorKey === key && performance.now() < d.audioRetry)) return;
    d.audioOpening = true;
    try {
      a = await openDirectAudio(d, channels, rate);
      d.audioError = d.audioFault = '';
    } catch (err) {
      if (!d.audioError || d.audioErrorKey !== key) toast(err.message, 'warn', 6000);
      d.audioError = err.message;
      d.audioFault = err.name;
      d.audioErrorKey = key;
      d.audioRetry = performance.now() + 5000;
      return;
    } finally { d.audioOpening = false; }
    if (!a) return;
  }
  playLossless(a, pair, meta, data);
}

function onDirectMedia(meta, data) {
  const d = viewer.direct;
  if (!d?.negotiated || host.code || !meta) return;
  if (meta.stream === 0) {
    // (another of the computer's screens was asked for: its picture begins with a whole one)
    if (viewer.control.awaited && (meta.key || d.profile === SLP1_PROFILE)) { viewer.control.awaited = false; d.screenFrom = Math.round(meta.ts); }
    decodeDirectVideo(d, meta, data);
  } else if (meta.stream === 1 && (meta.sub & 8) && (meta.sub >> 4) >= 1 && (meta.sub >> 4) <= 8 && (meta.sub & 3) < Math.ceil((meta.sub >> 4) / 2)) {
    d.flow.received++;
    d.flow.receivedAt = performance.now();
    playDirectAudio(d, meta, data);
  } else rejectViewProfile();
}

/** What the viewer is told of the sound right now: heard, or which step of its way it does not get past. */
function soundTold(d) {
  const ctx = d.audio?.ctx;
  const step = !canDirect.audio ? 'browser' : d.audioError ? 'open' : !ctx || ctx.state === 'running' ? '' : ctx.state === 'closed' ? 'gone' : 'click';
  return SOUND.tell({
    since: d.since, muted: viewer.muted || viewer.volume <= 0, source: d.source, flow: d.flow,
    output: { step, code: step === 'open' ? d.audioFault : '' },
  }, performance.now());
}

/** … next to the picture's numbers once it has been wrong for a moment (a click says why). */
function showSound(d) {
  const told = soundTold(d);
  if (!SOUND.wrong(told)) d.noSoundSince = 0;
  else d.noSoundSince ||= performance.now();
  const el = $('#soundInfo');
  el.hidden = !(d.noSoundSince && performance.now() - d.noSoundSince >= 1500 && $('#btnUnmute').hidden); // (that button says it itself)
  if (!el.hidden && el.textContent !== told.text) el.textContent = told.text;
  el.title = told.detail;
  return told;
}

function onDirectEvent(name, id, info, more) {
  if (host.code) onHostDirectEvent(name, id, info);
  else onViewerDirectEvent(name, id, info, more);
}

function renderStatsRows(rows) {
  const dl = document.createElement('dl');
  for (const [k, val, warn] of rows) {
    const dt = document.createElement('dt');
    dt.textContent = k;
    const dd = document.createElement('dd');
    dd.textContent = val;
    if (warn) dd.className = 'warn';
    dl.append(dt, dd);
  }
  $('#stats').replaceChildren(dl);
}

function directStatsTick() {
  const d = viewer.direct;
  if (!d) {
    $('#viewerInfo').textContent = '';
    return;
  }
  const now = performance.now();
  const fps = (d.frames * 1000) / Math.max(1, now - d.fpsAt);
  d.frames = 0;
  d.fpsAt = now;
  const lat = median(d.lat);
  const r = d.report;
  const res = d.drawn ? `${d.srcW}×${d.srcH}` : '–'; // (the picture's own size – drawn at most at the screen's)
  if (viewer.tick++ % 2 === 0 && lat != null) sendToHost({ type: 'stats', lat: Math.round(lat), fps: Math.round(fps), loss: r?.loss ?? 0, measured: true });
  $('#viewerInfo').textContent = d.drawn ? `${res} · ${Math.round(fps)} FPS${lat != null ? ` · ${Math.round(lat)} ms` : ''}` : '';
  const sound = showSound(d);
  if ($('#stats').hidden) return;
  const a = d.audio;
  const own = 'saját C++ kód (WebAssembly)';
  renderStatsRows([
    ['Átvitel', 'saját protokoll, végig titkosítva (WebRTC nélkül)'],
    ['Titkosítás', `saját: X25519 + ${d.aead === 'aes-128-gcm' ? 'AES-128-GCM' : 'ChaCha20-Poly1305'} (az alkalmazások C++ kódja, WebAssembly)`],
    ['Felbontás', res],
    ['FPS', d.drawn ? String(Math.round(fps)) : '–'],
    ['Bitráta', fmtKbps(r?.kbps ?? null)],
    ['Kodek', viewer.direct?.profile === SLP1_PROFILE ? 'SLP1 (veszteségmentes RGB)' : 'HEVC'],
    ['Küldő kódolója', senderEncoderText(viewer.hostStats), viewer.hostStats?.hw === false],
    ['Késés (mért)', lat != null ? `${Math.round(lat)} ms` : '–', lat > 100],
    ['RTT', fmtMs(d.rtt)],
    ['Kihagyott képek', String(r?.skips ?? 0), (r?.skips ?? 0) > 0],
    ['Kirajzoláskor kihagyott képek', String(d.drawDrops || 0), Boolean(d.drawDrops)],
    ['Dekódoláskor kihagyott képek', String(d.decodeDrops || 0), Boolean(d.decodeDrops)],
    ['Kapcsolat', PATH_LABEL[d.path] || '–'],
    ['Hang', [sound.text, sound.detail].filter(Boolean).join(': '), SOUND.wrong(sound)],
    ['Hangcsomagok', a ? `FLAC / PCM · ${a.rate} Hz · ${a.channels} csatorna · várakozás: ${Math.round(a.wait)} ms · hiányzó minta: ${a.missing} · átugrott keret: ${a.skipped} · kifogyott: ${d.flow.dry}` : `${d.flow.received} jött${d.audioError ? ` · ${d.audioError}` : ''}`, Boolean(d.audioError)],
  ]);
}

/* ============================== the room's chat ============================== */
// Everyone in the room – the sharer and every viewer – writes to everyone. The server passes it on
// with the sender's name (the one given here, or its own: Megosztó / Néző N) and keeps the last 50
// for those who come later. The sharer's chat is a box next to the preview; the viewer's a panel
// next to the picture (in full screen too), with a count of what came while it was closed.

const CHAT_KEEP = 200; // messages kept on the page
const chatClock = new Intl.DateTimeFormat('hu-HU', { hour: '2-digit', minute: '2-digit' });
const chatName = () => store.get('ss-name', '') || undefined;

/** A colour of its own for each writer (the sharer has the accent colour); the apps use the same. */
function chatHue(from) {
  let h = 0;
  for (const ch of String(from)) h = (Math.imul(h, 31) + ch.codePointAt(0)) >>> 0;
  return Math.floor(((Math.imul(h, 2654435761) >>> 0) / 4294967296) * 360); // (the golden angle apart: v7 and v8 far apart)
}

function chatTooFast() {
  toast('Lassabban – túl sok üzenet egyszerre. Pár másodperc múlva mehet.', 'warn');
}

/** One chat on the page: its list, the box to write in, the name. `send` gives a message to the server. */
function createChat({ list, empty, form, input, nameInput, send, onMessage }) {
  let me = null;
  const add = (m) => {
    const li = document.createElement('li');
    li.className = `chat-msg${m.from === me ? ' mine' : ''}${m.from === 'host' ? ' from-host' : ''}`;
    const meta = document.createElement('div');
    meta.className = 'chat-meta';
    const name = document.createElement('b');
    name.textContent = String(m.name || '');
    if (m.from !== 'host') name.style.color = `hsl(${chatHue(m.from)} 80% 74%)`;
    const time = document.createElement('time');
    time.textContent = Number.isFinite(m.at) ? chatClock.format(new Date(m.at)) : '';
    meta.append(name, time);
    const text = document.createElement('p');
    text.textContent = String(m.text || ''); // (as text: never HTML)
    li.append(meta, text);
    const atEnd = list.scrollHeight - list.scrollTop - list.clientHeight < 48;
    list.append(li);
    while (list.children.length > CHAT_KEEP) list.firstElementChild.remove();
    empty.hidden = true;
    if (atEnd || m.from === me) list.scrollTop = list.scrollHeight;
  };
  const chat = {
    /** In the room (again): who we are there, what was said so far, the name the server gave us. */
    joined(res, id) {
      me = id;
      list.replaceChildren();
      empty.hidden = false;
      for (const m of Array.isArray(res.chat) ? res.chat : []) add(m);
      list.scrollTop = list.scrollHeight;
      if (typeof res.name === 'string') nameInput.placeholder = res.name;
    },
    message(m, id) {
      me = id;
      add(m);
      onMessage?.(m, m.from === me);
    },
  };
  form.addEventListener('submit', (e) => {
    e.preventDefault();
    const text = input.value.trim();
    if (!text) return;
    if (send({ t: 'chat', text })) input.value = '';
    else toast('Nincs kapcsolat a szerverrel – az üzenet nem ment el.', 'warn');
  });
  input.addEventListener('keydown', (e) => { if (e.key === 'Escape') input.blur(); });
  nameInput.value = store.get('ss-name', '');
  nameInput.addEventListener('change', () => {
    const name = nameInput.value.trim().slice(0, 24);
    nameInput.value = name;
    store.set('ss-name', name);
    if (name) send({ t: 'name', name });
  });
  nameInput.addEventListener('keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); nameInput.blur(); } });
  return chat;
}

let hostChatBox = null;
function hostChat() {
  hostChatBox ??= createChat({
    list: $('#hostChatList'),
    empty: $('#hostChatEmpty'),
    form: $('#hostChatForm'),
    input: $('#hostChatInput'),
    nameInput: $('#hostChatName'),
    send: (m) => Boolean(host.code && host.signal?.send(m)),
    onMessage: (m, mine) => { if (!mine && document.visibilityState === 'hidden') toast(`${m.name}: ${m.text}`, 'info', 6000); },
  });
  return hostChatBox;
}

let viewerChatBox = null;
function viewerChat() {
  viewerChatBox ??= createChat({
    list: $('#viewerChatList'),
    empty: $('#viewerChatEmpty'),
    form: $('#viewerChatForm'),
    input: $('#viewerChatInput'),
    nameInput: $('#viewerChatName'),
    send: (m) => Boolean(viewer.id && viewer.signal?.send(m)),
    onMessage: (m, mine) => {
      if (mine || !$('#viewerChat').hidden) return;
      viewer.unread = (viewer.unread || 0) + 1;
      renderChatBadge();
      popChat(m);
    },
  });
  return viewerChatBox;
}

function renderChatBadge() {
  const badge = $('#chatBadge');
  $('#touchChat').classList.toggle('unread', viewer.unread > 0);
  badge.hidden = !viewer.unread;
  badge.textContent = viewer.unread > 99 ? '99+' : String(viewer.unread || '');
}

/** The viewer's chat panel on (true) or off (false), or the other way (no argument). */
function toggleChat(open = $('#viewerChat').hidden, remember = true) {
  const panel = $('#viewerChat');
  panel.hidden = !open;
  $('#btnChat').setAttribute('aria-pressed', String(open));
  if (remember) store.set('ss-chat-open', open);
  if (!open) return;
  viewer.unread = 0;
  renderChatBadge();
  $('#chatPop').replaceChildren();
  const list = $('#viewerChatList');
  list.scrollTop = list.scrollHeight;
  // ready to type – not on a touch screen, where that would push the keyboard up
  if (remember && window.matchMedia('(hover: hover)').matches) $('#viewerChatInput').focus({ preventScroll: true });
}

/** With the panel closed, a new message shows over the picture for a few seconds (in full screen too). */
function popChat(m) {
  const pop = $('#chatPop');
  const line = document.createElement('div');
  const name = document.createElement('b');
  name.textContent = `${m.name}: `;
  if (m.from !== 'host') name.style.color = `hsl(${chatHue(m.from)} 80% 74%)`;
  line.append(name, document.createTextNode(m.text));
  pop.append(line);
  while (pop.children.length > 3) pop.firstElementChild.remove();
  setTimeout(() => line.remove(), 7000);
}

/* ============================ the account ============================ */

const GATE_NOTE = 'ss-gate-note'; // why the gate is shown: said there once, also after a reload
const HOME_NOTE = 'ss-home-note'; // … and why this tab came back to the home page by itself

/** Signed in (or the server knows the kept sign-in again): on to the room of the link, else the home page – not while
 *  something runs here already. */
function onSignedIn() {
  if (host.active || viewer.code) return;
  const code = parseCode(location.hash);
  if (code) startViewing(code, parseRoomKey(location.hash));
  else {
    showView('view-home', () => showTab(store.get(TAB, HOME_TABS[0], 'session')));
    const note = store.get(HOME_NOTE, '', 'session');
    if (note) toast(note, 'warn', 8000);
    store.remove(HOME_NOTE, 'session');
  }
}

/* ---- home: the three tabs, and the profile */

const TAB = 'ss-tab'; // the one shown (in this browser tab: signing in starts at the first)
const HOME_TABS = ['computers', 'rooms', 'share'];

function showTab(name) {
  const known = [...HOME_TABS, 'profile'].includes(name) ? name : HOME_TABS[0];
  for (const tab of HOME_TABS) {
    const on = tab === known;
    $(`#tab-${tab}`).setAttribute('aria-selected', String(on));
    $(`#tab-${tab}`).tabIndex = on || (known === 'profile' && tab === HOME_TABS[0]) ? 0 : -1;
    $(`#pane-${tab}`).hidden = !on;
  }
  $('#pane-profile').hidden = known !== 'profile';
  $('#deviceNotice').classList.toggle('elsewhere', known === 'rooms' || known === 'share');
  $('#profileButton').setAttribute('aria-pressed', String(known === 'profile'));
  store.set(TAB, known, 'session');
  if (known === 'share') shareStep('choices');
}

/** Sharing step by step: what for – a game: who plays –, then the picture and the start. What a browser cannot do is said. */
function shareStep(step) {
  const app = {
    remote: ['Távoli asztal', 'Böngészőből nem megy: a böngésző nem engedi, hogy más eszköz irányítsa a gépet. Telepítsd a Zeylu alkalmazást arra a gépre, amelyiket irányítani szeretnéd, lépj be rajta ebbe a fiókba, és kapcsold be az állandó elérést.'],
    remoteGame: ['Távoli játék', 'Böngészőből nem megy. Telepítsd a Zeylu alkalmazást arra a Windowsos gépre, amelyiken a játék fut, és ott indítsd el a Távoli játékot.'],
  }[step];
  const setup = {
    screen: ['Képernyőmegosztás', 'Te használod a gépet, a többiek nézik.'],
    localGame: ['Helyi játék – csak nézés', 'Te játszol ezen a gépen. A nézők látják és hallják, de az egeret és a kontrollert nem vehetik át.'],
  }[step];
  $('#shareChoices').hidden = step !== 'choices';
  $('#shareGames').hidden = step !== 'game';
  $('#shareNeedsApp').hidden = !app;
  $('#shareSetup').hidden = !setup;
  $('#shareBack').hidden = step === 'choices';
  $('#shareBack').onclick = () => shareStep(/Game$/.test(step) ? 'game' : 'choices');
  if (app) [$('#needsAppTitle').textContent, $('#needsAppText').textContent] = app;
  if (setup) [$('#shareTitle').textContent, $('#shareWho').textContent] = setup;
}

function initHome() {
  for (const [i, tab] of HOME_TABS.entries()) {
    const el = $(`#tab-${tab}`);
    el.addEventListener('click', () => showTab(tab));
    el.addEventListener('keydown', (e) => { // (as tabs work everywhere: the arrows go from one to the next)
      const to = { ArrowRight: i + 1, ArrowLeft: i - 1, Home: 0, End: HOME_TABS.length - 1 }[e.key];
      if (to === undefined) return;
      e.preventDefault();
      const next = HOME_TABS[(to + HOME_TABS.length) % HOME_TABS.length];
      showTab(next);
      $(`#tab-${next}`).focus();
    });
  }
  $('#profileButton').addEventListener('click', () => showTab($('#pane-profile').hidden ? 'profile' : HOME_TABS[0]));
  for (const id of ['#getApp', '#needsAppGet']) $(id).addEventListener('click', () => { showTab('profile'); $('#downloads').scrollIntoView({ block: 'center' }); });
  const steps = { shareScreen: 'screen', shareRemote: 'remote', shareGame: 'game', shareRemoteGame: 'remoteGame', shareLocalGame: 'localGame' };
  for (const [id, step] of Object.entries(steps)) $(`#${id}`).addEventListener('click', () => shareStep(step));
}

/** Signed out – here, in another tab, on another device, or the sign-in ran out: what the account opened ends. */
function onSignedOut(text) {
  store.remove(TAB, 'session'); // (whoever signs in next starts at their computers)
  if (host.active) {
    if (host.leaving) return; // (each of the page's connections hears it)
    host.leaving = true;
    closeRoom(text || 'Kijelentkeztél a fiókból, ezért a megosztás véget ért.');
  } else if (!viewer.code) showView('view-gate', () => ACCOUNT.open(text));
  else { // (watching: the server ends it – on a connection of its own, so either may come first –, here is why)
    viewer.signedOut = text;
    if (viewer.closed && text) $('#overlayText').textContent = text;
  }
}

/** The server does not take the kept sign-in any more: the gate, then back here (a fresh page: nothing of this one stays). */
function signInAgain() {
  ACCOUNT.forget();
  store.set(GATE_NOTE, 'A belépésed lejárt vagy visszavonták. Lépj be újra.', 'session');
  location.reload();
}

function watchAsGuest(e) {
  e.preventDefault();
  const link = $('#guestLink').value;
  const code = parseCode(link);
  const invite = parseInvite(link);
  const wrong = code.length < 4 ? 'Írd be a kódot, vagy illeszd be a teljes linket, amit a megosztótól kaptál.'
    : !invite && !isPass(code) ? 'Ez nem ideiglenes meghívó. Szobakóddal vagy sima linkkel csak fiókkal lehet nézni.' : '';
  $('#guestError').textContent = wrong;
  $('#guestError').hidden = !wrong;
  if (wrong) {
    shake($('#guestForm'));
    $('#guestLink').focus();
    return;
  }
  startViewing(code, parseRoomKey(link), invite);
}

/* ============================== boot ============================== */

function init() {
  if (IS_IOS) document.documentElement.classList.add('is-ios'); // no volume control: iOS keeps media at full volume
  if (window.ScreenShareWebDirect) {
    directReady = window.ScreenShareWebDirect.supported().then((s) => {
      canDirect = s;
      if (!s.ok) return;
      DIRECT = window.ScreenShareWebDirect.create({ tcpUrl: TCP_URL });
      DIRECT.onEvent(onDirectEvent);
      DIRECT.onMedia(onDirectMedia);
    }).catch(() => {});
  }
  const openRoom = (name, room, control) => startViewing(room.code, null, null, name, control);
  STARTS.init({
    ready: directReady, onOpen: openRoom, onTold: onStartTold,
    env: { // (the connections it needs beside the page's own: exchange.js, quietly)
      createSignal,
      signIn: (signal) => ACCOUNT.signIn(signal),
      direct: () => (canDirect.ok ? window.ScreenShareWebDirect.create({ tcpUrl: TCP_URL }) : null),
      media: (offer) => (strictMedia(offer, offer.profile) ? { profile: offer.profile, codec: CODEC_OF[offer.profile] } : null),
      prove: (offer, pub) => proveDevice(offer, pub),
      pub: () => wasmCrypto().then(REMOTE.getDevice).then((mine) => mine.pub, () => { throw Object.assign(new Error('storage'), { code: 'storage' }); }),
      caps: { direct: true, profile: SLP1_PROFILE, profiles: [HEVC_PROFILE, SLP1_PROFILE] }, // (no picture is played: whichever it has)
      name: chatName,
    },
  });
  initHostUi();
  initViewerUi();
  initHome();
  glassLight();

  // the room's field keeps what was typed in it (in this browser: after a reload, a restart too)
  $('#joinCode').value = store.get('ss-join-code', '');
  const joinError = (text) => {
    $('#joinError').textContent = text;
    $('#joinError').hidden = !text;
  };
  $('#joinCode').addEventListener('input', () => { store.set('ss-join-code', $('#joinCode').value); joinError(''); });
  store.remove('ss-join-access'); // (its password field, of an earlier version)
  $('#joinForm').addEventListener('submit', (e) => {
    e.preventDefault();
    const code = parseCode($('#joinCode').value);
    if (code.length < 4) {
      joinError(code ? 'Ez a kód túl rövid. Másold be újra a teljes kódot vagy linket.' : 'Írd be a szobakódot, vagy illeszd be a linket.');
      shake($('#joinCode'));
      $('#joinCode').focus();
      return;
    }
    startViewing(code, parseRoomKey($('#joinCode').value), parseInvite($('#joinCode').value));
  });
  $('#guestForm').addEventListener('submit', watchAsGuest);

  window.addEventListener('hashchange', () => { if (!host.active) location.reload(); });

  // nothing shows before there is an account: the gate (a kept sign-in opens it by itself). A room's link goes straight
  // there when signed in; a temporary viewing link needs no account
  ACCOUNT.init({
    onSignedIn, onSignedOut, onOpen: openRoom,
    onStart: (id) => STARTS.open(id), onLists,
    onDevices: () => { showTab('profile'); $('#deviceBox').scrollIntoView({ block: 'center' }); },
  });
  const code = parseCode(location.hash);
  const invite = parseInvite(location.hash);
  const note = store.get(GATE_NOTE, '', 'session');
  store.remove(GATE_NOTE, 'session');
  if (code && (invite || isPass(code) || ACCOUNT.known)) startViewing(code, parseRoomKey(location.hash), invite);
  else showView('view-gate', () => ACCOUNT.open(note, Boolean(code)));
}

if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', init);
else init();
