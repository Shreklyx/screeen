'use strict';

// Remote control from the browser: the same paired-device protocol and the same input as the apps
// (native/core/engine.cpp "Device keys", native/common/input.h) – so a browser controls a computer exactly as
// the desktop app does, and nothing less safe.
//
//  - The device key: this browser's own long-term X25519 key. Where the browser has X25519 in WebCrypto it is
//    made non-extractable and kept in IndexedDB (no script can read the private key, only use it); elsewhere
//    it is our own X25519 (ss-web.wasm, the apps' code) with the key in this site's local storage.
//  - Pairing (once, with the owner's yes at the computer, only over the room's link – its key proves both sides
//    against the server): the computer's public key is kept here ("ss-paired-computers").
//  - Every connection: this browser proves its device key (an HMAC with the two keys' shared secret over the
//    session and its fresh key), and both mix that secret into the connection's keys.
//  - Input: INPUT packets (input.h's format, built here byte for byte as input::Sender), sent the moment an
//    event happens – no buffering, smoothing or acceleration; each packet carries the last two blocks again
//    (a lost packet is rebuilt from the next), and what is held is sent every 100 ms (nothing stays stuck).
//
// window.ScreenShareRemote: { protocol, getDevice, paired, InputPacker, hidUsage, padState, createController }

(function (root) {
  const enc = new TextEncoder();
  const b64 = (bytes) => btoa(String.fromCharCode(...bytes));
  const unb64 = (s) => {
    try { return Uint8Array.from(atob(String(s)), (c) => c.charCodeAt(0)); } catch { return null; }
  };
  const isPub = (s) => typeof s === 'string' && /^[A-Za-z0-9+/]{43}=$/.test(s);

  /* ------------------------------------------------ the protocol (engine.cpp's namespace device) */

  /** c: ss-web.wasm's crypto ({ hmacSha256, hkdfSha256, sha256 }). Every value as the apps compute it. */
  const protocol = {
    /** The viewer's proof of its device key in one connection. */
    proof(c, secret, role, session, ephemeral) {
      return b64(c.hmacSha256(secret, `ss-device-v1|${role}|${session}|${ephemeral}`).subarray(0, 16));
    },
    /** The connection's extra key: both device keys' secret, the room's key (when known), the session and both
     *  fresh keys. */
    psk(c, secret, roomKey, session, hostEph, viewerEph) {
      return c.hkdfSha256(roomKey || new Uint8Array(0), secret, `ss-device-psk-v1|${session}|${hostEph}|${viewerEph}`, 16);
    },
    /** What both owners compare when pairing (6 digits). */
    code(c, hostPub, viewerPub, session) {
      const h = c.sha256(`ss-pair-code-v1|${hostPub}|${viewerPub}|${session}`);
      const v = ((h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3]) >>> 0;
      return String(v % 1000000).padStart(6, '0');
    },
    /** The pairing messages' MAC with the room's key (the link): the viewer's ask, the computer's answer. */
    pairAsk(c, roomKey, session, viewerPub, nonce, name) {
      return b64(c.hmacSha256(roomKey, `ss-pair-v1|viewer|${session}|${viewerPub}|${nonce}|${name}`).subarray(0, 16));
    },
    pairAnswer(c, roomKey, session, hostPub, viewerPub, nonce, hostName) {
      return b64(c.hmacSha256(roomKey, `ss-pair-v1|host|${session}|${hostPub}|${viewerPub}|${nonce}|${hostName}`).subarray(0, 16));
    },
    /** Constant-time equality of two strings (proofs, MACs, keys). */
    equal(a, b) {
      if (typeof a !== 'string' || typeof b !== 'string' || a.length !== b.length) return false;
      let d = 0;
      for (let i = 0; i < a.length; i++) d |= a.charCodeAt(i) ^ b.charCodeAt(i);
      return d === 0;
    },
  };

  /* ------------------------------------------------ this browser's device key */

  const NAME_KEY = 'ss-device-name';
  const LOCAL_KEY = 'ss-device-key'; // (only where WebCrypto has no X25519: our own, the scalar here)
  const PAIRED_KEY = 'ss-paired-computers';
  const BASE_POINT = new Uint8Array(32);
  BASE_POINT[0] = 9;

  const local = {
    get(k, d) { try { const v = root.localStorage.getItem(k); return v == null ? d : JSON.parse(v); } catch { return d; } },
    set(k, v) { try { root.localStorage.setItem(k, JSON.stringify(v)); return true; } catch { return false; } },
  };

  function defaultName() {
    const ua = String(root.navigator?.userAgent || '');
    const browser = /Edg\//.test(ua) ? 'Edge' : /OPR\//.test(ua) ? 'Opera' : /Firefox\//.test(ua) ? 'Firefox' : /Chrome\//.test(ua) ? 'Chrome' : /Safari\//.test(ua) ? 'Safari' : 'böngésző';
    const os = /Windows/.test(ua) ? 'Windows' : /iPhone|iPad/.test(ua) ? 'iOS' : /Mac OS X/.test(ua) ? 'Mac' : /Android/.test(ua) ? 'Android' : /Linux/.test(ua) ? 'Linux' : '';
    return `${browser}${os ? ` (${os})` : ''}`;
  }

  const IDB = { name: 'screeen-device', store: 'keys', id: 'device' };
  function idb(mode, fn) {
    return new Promise((resolve, reject) => {
      if (!root.indexedDB) { reject(new Error('no IndexedDB')); return; }
      const open = root.indexedDB.open(IDB.name, 1);
      open.onupgradeneeded = () => open.result.createObjectStore(IDB.store);
      open.onerror = () => reject(open.error);
      open.onsuccess = () => {
        const db = open.result;
        const tx = db.transaction(IDB.store, mode);
        const req = fn(tx.objectStore(IDB.store));
        tx.oncomplete = () => { db.close(); resolve(req?.result); };
        tx.onerror = tx.onabort = () => { db.close(); reject(tx.error); };
      };
    });
  }

  async function webCryptoDevice() {
    const subtle = root.crypto?.subtle;
    if (!subtle) return null;
    let rec = await idb('readonly', (s) => s.get(IDB.id)).catch(() => null);
    if (!rec) {
      if (local.get(LOCAL_KEY, null)) return null; // (this browser already has our own kind of key: that one stays)
      let pair;
      try {
        pair = await subtle.generateKey({ name: 'X25519' }, false, ['deriveBits']);
      } catch {
        return null; // no X25519 in this browser's WebCrypto
      }
      const pub = b64(new Uint8Array(await subtle.exportKey('raw', pair.publicKey)));
      rec = { priv: pair.privateKey, pub };
      await idb('readwrite', (s) => s.put(rec, IDB.id));
      const back = await idb('readonly', (s) => s.get(IDB.id)); // (kept for good – else no key that changes on every visit)
      if (!back || back.pub !== pub) return null;
    }
    const { priv, pub } = rec;
    return {
      pub,
      kind: 'webcrypto',
      async shared(otherPub) {
        const raw = unb64(otherPub);
        if (!raw || raw.length !== 32) return null;
        try {
          const key = await subtle.importKey('raw', raw, { name: 'X25519' }, false, []);
          const bits = new Uint8Array(await subtle.deriveBits({ name: 'X25519', public: key }, priv, 256));
          return bits.some((b) => b) ? bits : null;
        } catch {
          return null; // a low-order key: refused
        }
      },
    };
  }

  function wasmDevice(c) {
    let scalar = unb64(local.get(LOCAL_KEY, ''));
    if (!scalar || scalar.length !== 32) {
      scalar = root.crypto.getRandomValues(new Uint8Array(32));
      if (!local.set(LOCAL_KEY, b64(scalar))) throw new Error('storage');
    }
    return {
      pub: b64(c.x25519(scalar, BASE_POINT)),
      kind: 'wasm',
      async shared(otherPub) {
        const raw = unb64(otherPub);
        return raw && raw.length === 32 ? c.x25519(scalar, raw) : null;
      },
    };
  }

  let device = null;
  /** This browser's device: { pub (base64), name, kind, shared(otherPub) → Promise<32 bytes | null> }. */
  function getDevice(c) {
    device ||= (async () => {
      const d = (await webCryptoDevice().catch(() => null)) || wasmDevice(c);
      d.name = String(local.get(NAME_KEY, '') || defaultName()).slice(0, 64);
      return d;
    })().catch((err) => { device = null; throw err; });
    return device;
  }

  /** The computers this browser is paired with: [{ pub, name, added }]. */
  const paired = {
    list() {
      const l = local.get(PAIRED_KEY, []);
      return Array.isArray(l) ? l.filter((x) => x && isPub(x.pub)) : [];
    },
    get(pub) { return paired.list().find((x) => protocol.equal(x.pub, pub)) || null; },
    add(pub, name) {
      if (!isPub(pub)) return false;
      const l = paired.list().filter((x) => x.pub !== pub);
      l.push({ pub, name: String(name || 'Számítógép').slice(0, 64), added: Date.now() });
      return local.set(PAIRED_KEY, l.slice(-64));
    },
    remove(pub) { return local.set(PAIRED_KEY, paired.list().filter((x) => x.pub !== pub)); },
  };

  /* ------------------------------------------------ input packets (input.h) */

  const EV = { moveRel: 1, moveAbs: 2, button: 3, wheel: 4, key: 5, state: 6, pad: 7 };
  const SIZE = { 1: 5, 2: 5, 3: 3, 4: 5, 5: 4, 6: 34, 7: 14 };
  const MAX_PACKET = 1100;
  const REDUNDANT = 2;
  const MAX_EVENTS = 64;
  const STATE_EVERY_MS = 100;
  const MAX_PADS = 4;
  const i16 = (v) => Math.max(-32768, Math.min(32767, Math.round(v)));

  /** One event's bytes (big-endian, as encodeEvent). */
  function encodeEvent(e) {
    const out = new Uint8Array(SIZE[e.type]);
    const v = new DataView(out.buffer);
    out[0] = e.type;
    switch (e.type) {
      case EV.moveRel: case EV.wheel: v.setInt16(1, i16(e.a)); v.setInt16(3, i16(e.b)); break;
      case EV.moveAbs: v.setUint16(1, e.a & 0xffff); v.setUint16(3, e.b & 0xffff); break;
      case EV.button: out[1] = e.a; out[2] = e.b ? 1 : 0; break;
      case EV.key: v.setUint16(1, e.a & 0xffff); out[3] = e.b ? 1 : 0; break;
      case EV.state: out[1] = e.buttons; out.set(e.keys, 2); break;
      case EV.pad:
        out[1] = e.a;
        v.setUint16(2, e.pad.buttons & 0xffff);
        out[4] = e.pad.lt; out[5] = e.pad.rt;
        v.setInt16(6, i16(e.pad.lx)); v.setInt16(8, i16(e.pad.ly)); v.setInt16(10, i16(e.pad.rx)); v.setInt16(12, i16(e.pad.ry));
        break;
      default: return null;
    }
    return out;
  }

  /** input::Sender: one packet with these events, then the last two blocks again. */
  class InputPacker {
    constructor() { this.seq = 0; this.recent = []; }
    packet(events, nowMs) {
      const parts = [];
      let size = 13;
      this.taken = 0; // how many of the events went in (the rest: the next packet – one block fits one UDP packet)
      for (const e of events) {
        if (parts.length >= MAX_EVENTS) break;
        const b = encodeEvent(e);
        if (b && size + b.length > MAX_PACKET) break;
        this.taken++;
        if (!b) continue;
        parts.push(b);
        size += b.length;
      }
      const block = new Uint8Array(size);
      const v = new DataView(block.buffer);
      this.seq = (this.seq + 1) >>> 0;
      v.setUint32(0, this.seq);
      v.setFloat64(4, nowMs); // (NaN: the sharer's clock is not known yet)
      block[12] = parts.length;
      let at = 13;
      for (const b of parts) { block.set(b, at); at += b.length; }
      let total = block.length;
      const carried = [];
      for (const old of this.recent) {
        if (total + old.length > MAX_PACKET) break;
        carried.push(old);
        total += old.length;
      }
      const out = new Uint8Array(total);
      out.set(block, 0);
      at = block.length;
      for (const old of carried) { out.set(old, at); at += old.length; }
      this.recent.unshift(block);
      this.recent.length = Math.min(this.recent.length, REDUNDANT);
      return out;
    }
    reset() { this.recent = []; }
  }

  /** KeyboardEvent.code → USB HID keyboard usage (page 7): the physical key, the same on every layout. */
  const HID = (() => {
    const m = {};
    for (let i = 0; i < 26; i++) m[`Key${String.fromCharCode(65 + i)}`] = 4 + i;
    for (let i = 1; i <= 9; i++) m[`Digit${i}`] = 29 + i;
    m.Digit0 = 39;
    Object.assign(m, {
      Enter: 40, Escape: 41, Backspace: 42, Tab: 43, Space: 44, Minus: 45, Equal: 46, BracketLeft: 47, BracketRight: 48,
      Backslash: 49, Semicolon: 51, Quote: 52, Backquote: 53, Comma: 54, Period: 55, Slash: 56, CapsLock: 57,
      PrintScreen: 70, ScrollLock: 71, Pause: 72, Insert: 73, Home: 74, PageUp: 75, Delete: 76, End: 77, PageDown: 78,
      ArrowRight: 79, ArrowLeft: 80, ArrowDown: 81, ArrowUp: 82, NumLock: 83, NumpadDivide: 84, NumpadMultiply: 85,
      NumpadSubtract: 86, NumpadAdd: 87, NumpadEnter: 88, NumpadDecimal: 99, IntlBackslash: 100, ContextMenu: 101,
      Power: 102, NumpadEqual: 103, AudioVolumeMute: 127, AudioVolumeUp: 128, AudioVolumeDown: 129, NumpadComma: 133,
      IntlRo: 135, KanaMode: 136, IntlYen: 137, Convert: 138, NonConvert: 139, Lang1: 144, Lang2: 145,
      ControlLeft: 224, ShiftLeft: 225, AltLeft: 226, MetaLeft: 227, ControlRight: 228, ShiftRight: 229, AltRight: 230, MetaRight: 231,
      OSLeft: 227, OSRight: 231, // (older Firefox)
    });
    for (let i = 1; i <= 12; i++) m[`F${i}`] = 57 + i;
    for (let i = 13; i <= 24; i++) m[`F${i}`] = 91 + i;
    for (let i = 1; i <= 9; i++) m[`Numpad${i}`] = 88 + i;
    m.Numpad0 = 98;
    return m;
  })();
  const hidUsage = (code) => HID[code] || 0;

  /** A standard-mapping Gamepad as an XInput state (input.h's kPad): null when its layout is not the standard one. */
  const PAD_BITS = [0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0, 0, 0x0020, 0x0010, 0x0040, 0x0080, 0x0001, 0x0002, 0x0004, 0x0008, 0x0400];
  function padState(gp) {
    if (!gp || gp.mapping !== 'standard') return null;
    let buttons = 0;
    PAD_BITS.forEach((bit, i) => { if (bit && gp.buttons[i]?.pressed) buttons |= bit; });
    const trig = (i) => Math.max(0, Math.min(255, Math.round((gp.buttons[i]?.value || 0) * 255)));
    const axis = (i, flip) => { // (−1…1 → −32768…32767; XInput's Y is up positive, the Gamepad API's down)
      const a = Math.max(-1, Math.min(1, (flip ? -1 : 1) * (Number(gp.axes[i]) || 0)));
      return i16(a * (a < 0 ? 32768 : 32767));
    };
    // (the sticks as the controller reports them – no dead zone or curve added: the game has its own)
    return { buttons, lt: trig(6), rt: trig(7), lx: axis(0, false), ly: axis(1, true), rx: axis(2, false), ry: axis(3, true) };
  }
  const samePad = (a, b) => a && b && a.buttons === b.buttons && a.lt === b.lt && a.rt === b.rt && a.lx === b.lx && a.ly === b.ly && a.rx === b.rx && a.ry === b.ry;
  const NEUTRAL = { buttons: 0, lt: 0, rt: 0, lx: 0, ly: 0, rx: 0, ry: 0 };

  /* ------------------------------------------------ the controller (one page, while control is given) */

  // pointer buttons → input.h: 1 left, 2 right, 3 middle, 4 back, 5 forward
  const BUTTON = { 0: 1, 1: 3, 2: 2, 3: 4, 4: 5 };

  /**
   * element: the picture (a canvas, its intrinsic size the shared picture's); send(body) → bool: the INPUT packet
   * to the computer; offset() → the computer's clock minus ours (ms) or null; pads: how many virtual controllers
   * the computer has; mode: 'remote' (the pointer where it is on the picture) | 'gaming' (pointer lock: raw
   * relative motion, the OS's acceleration left out where the browser can).
   */
  function createController({ element, send, offset, pads = 0, mode = 'remote', onLock = () => {} }) {
    const doc = root.document;
    const packer = new InputPacker();
    const keys = new Uint8Array(32);
    let buttons = 0;
    const padSlots = []; // gamepad index for each slot
    const padNow = [];
    let used = 0; // controllers used in this control (their state goes with every heartbeat)
    let queue = [];
    let flushQueued = false;
    let stopped = false;
    let wheelY = 0;
    let wheelX = 0;
    let padTimer = 0;
    let sent = 0;
    const now = () => root.performance.timeOrigin + root.performance.now();

    const flush = () => {
      flushQueued = false;
      if (!queue.length || stopped) { queue = []; return; }
      const off = offset();
      while (queue.length) {
        const body = packer.packet(queue, Number.isFinite(off) ? now() + off : NaN);
        const n = Math.max(1, packer.taken);
        if (send(body)) sent += n;
        queue.splice(0, n);
      }
    };
    const push = (...events) => {
      for (const e of events) {
        if (e.type === EV.key) { const bit = 1 << (e.a % 8); keys[e.a >> 3] = e.b ? keys[e.a >> 3] | bit : keys[e.a >> 3] & ~bit; }
        if (e.type === EV.button) buttons = e.b ? buttons | (1 << e.a) : buttons & ~(1 << e.a);
        queue.push(e);
      }
      if (!flushQueued) { flushQueued = true; queueMicrotask(flush); } // (what one event brings goes in one packet, at once)
    };
    const held = (u) => (keys[u >> 3] >> (u % 8)) & 1;
    const heartbeat = () => {
      const events = [{ type: EV.state, buttons, keys: keys.slice() }];
      for (let i = 0; i < MAX_PADS; i++) if (used & (1 << i)) events.push({ type: EV.pad, a: i, pad: padNow[i] || NEUTRAL });
      push(...events);
    };
    const releaseAll = () => {
      const events = [];
      for (let u = 4; u < 256; u++) if (held(u)) events.push({ type: EV.key, a: u, b: 0 });
      for (let b = 1; b <= 5; b++) if (buttons & (1 << b)) events.push({ type: EV.button, a: b, b: 0 });
      for (let i = 0; i < MAX_PADS; i++) if ((used & (1 << i)) && !samePad(padNow[i], NEUTRAL)) { padNow[i] = NEUTRAL; events.push({ type: EV.pad, a: i, pad: NEUTRAL }); }
      if (events.length) push(...events);
    };

    const editable = (t) => t && (t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName));
    const locked = () => doc.pointerLockElement === element;

    // where on the shared picture (0…65535 each way): the canvas shows it whole, centred (object-fit: contain)
    function absolute(ev, clamp = false) {
      const r = element.getBoundingClientRect();
      const w = element.width || r.width;
      const h = element.height || r.height;
      const s = Math.min(r.width / w, r.height / h);
      const pw = w * s;
      const ph = h * s;
      const x = (ev.clientX - r.left - (r.width - pw) / 2) / pw;
      const y = (ev.clientY - r.top - (r.height - ph) / 2) / ph;
      if (!(x >= 0 && x <= 1 && y >= 0 && y <= 1)) {
        if (!clamp || !Number.isFinite(x) || !Number.isFinite(y)) return null; // (beside the picture: nothing)
      }
      const at = (v) => Math.round(Math.max(0, Math.min(1, v)) * 65535); // (dragging out of it: its edge)
      return { type: EV.moveAbs, a: at(x), b: at(y) };
    }

    // the pointer's moves as they come from the device (pointerrawupdate: not held for the next frame, as
    // pointermove is); a browser without it – or before its first – pointermove
    let raw = false;
    const onMove = (ev) => {
      if (ev.type === 'pointerrawupdate') raw = true;
      else if (raw) return;
      if (mode === 'gaming' && locked()) {
        let dx = ev.movementX || 0;
        let dy = ev.movementY || 0;
        const events = [];
        while (dx || dy) { // (a big move in steps of a 16-bit field: every count arrives)
          const sx = Math.max(-32767, Math.min(32767, dx));
          const sy = Math.max(-32767, Math.min(32767, dy));
          events.push({ type: EV.moveRel, a: sx, b: sy });
          dx -= sx;
          dy -= sy;
        }
        if (events.length) push(...events);
      } else if (mode !== 'gaming' && ev.target === element) {
        const e = absolute(ev, buttons !== 0);
        if (e) push(e);
      }
    };
    const onDown = (ev) => {
      const b = BUTTON[ev.button];
      if (!b) return;
      if (mode === 'gaming' && !locked()) {
        if (ev.target !== element) return;
        ev.preventDefault();
        lock();
        return;
      }
      if (!locked() && ev.target !== element) return;
      ev.preventDefault();
      if (!locked()) {
        const e = absolute(ev);
        if (e) push(e);
        try { element.setPointerCapture(ev.pointerId); } catch { /* (a pointer that is gone) */ }
      }
      push({ type: EV.button, a: b, b: 1 });
    };
    const onUp = (ev) => {
      const b = BUTTON[ev.button];
      if (!b || !(buttons & (1 << b))) return;
      ev.preventDefault();
      push({ type: EV.button, a: b, b: 0 });
    };
    const onWheel = (ev) => {
      if (!locked() && ev.target !== element) return;
      ev.preventDefault();
      // in 1/120 of a notch, up positive (Windows' WHEEL_DELTA): a browser's pixels – 100 to a notch – or lines
      const k = ev.deltaMode === 1 ? 40 : ev.deltaMode === 2 ? 120 : 1.2;
      wheelY -= ev.deltaY * k;
      wheelX += ev.deltaX * k;
      const wy = Math.trunc(wheelY);
      const wx = Math.trunc(wheelX);
      wheelY -= wy;
      wheelX -= wx;
      if (wy || wx) push({ type: EV.wheel, a: wy, b: wx });
    };
    const onKey = (ev) => {
      if (editable(ev.target)) return;
      const u = hidUsage(ev.code);
      if (!u) return;
      ev.preventDefault();
      ev.stopImmediatePropagation(); // (the page's own shortcuts do nothing while the computer is controlled)
      const down = ev.type === 'keydown';
      if (down && ev.repeat) return; // (the computer makes its own repeats)
      if (held(u) === (down ? 1 : 0)) return;
      push({ type: EV.key, a: u, b: down ? 1 : 0 });
    };
    const onContext = (ev) => { if (ev.target === element || locked()) ev.preventDefault(); };
    const onAux = (ev) => { if (ev.target === element || locked()) ev.preventDefault(); }; // (back / forward: not the page's history)
    const onMouseUp = (ev) => { if (ev.button === 3 || ev.button === 4) ev.preventDefault(); };
    const onBlur = () => releaseAll(); // (the keys let go while the page was away never come)
    const onVisible = () => { if (doc.visibilityState !== 'visible') releaseAll(); };
    const onLockChange = () => { if (!locked()) releaseAll(); onLock(locked()); };

    function lock() {
      if (mode !== 'gaming' || locked()) return;
      // raw motion (no acceleration of the OS) where the browser has it; else its ordinary pointer lock
      const tried = element.requestPointerLock?.({ unadjustedMovement: true });
      if (tried?.catch) tried.catch(() => element.requestPointerLock?.()?.catch?.(() => {}));
    }

    const pollPads = () => {
      const list = root.navigator.getGamepads?.() || [];
      for (const gp of list) {
        if (!gp || gp.mapping !== 'standard' || padSlots.includes(gp.index)) continue;
        if (padSlots.length < pads) padSlots.push(gp.index);
      }
      for (let slot = 0; slot < padSlots.length; slot++) {
        const gp = [...list].find((g) => g && g.index === padSlots[slot]);
        const st = gp?.connected ? padState(gp) : NEUTRAL;
        if (!st || samePad(st, padNow[slot])) continue;
        if (!padNow[slot] && samePad(st, NEUTRAL)) continue; // (untouched: nothing plugged in there for it)
        padNow[slot] = st;
        used |= 1 << slot;
        push({ type: EV.pad, a: slot, pad: st });
      }
    };

    const listeners = [
      [doc, 'pointerrawupdate', onMove], [doc, 'pointermove', onMove], [doc, 'pointerdown', onDown], [doc, 'pointerup', onUp], [element, 'wheel', onWheel],
      [root, 'keydown', onKey], [root, 'keyup', onKey], [element, 'contextmenu', onContext], [doc, 'auxclick', onAux], [doc, 'mouseup', onMouseUp],
      [root, 'blur', onBlur], [doc, 'visibilitychange', onVisible], [doc, 'pointerlockchange', onLockChange],
    ];
    for (const [t, n, f] of listeners) t.addEventListener(n, f, { capture: true, passive: false });
    const beat = root.setInterval(heartbeat, STATE_EVERY_MS);
    if (pads > 0 && root.navigator.getGamepads) padTimer = root.setInterval(pollPads, 4); // (the browser's own rate is the limit)
    element.style.cursor = mode === 'gaming' ? 'crosshair' : '';
    if (mode === 'gaming') element.style.touchAction = 'none';

    return {
      lock,
      get sent() { return sent; },
      get usedPads() { return padSlots.length; },
      /** Everything let go (sent at once), the listeners gone. */
      stop() {
        if (stopped) return;
        releaseAll();
        heartbeat(); // (and what is held now: nothing)
        flush();
        stopped = true;
        for (const [t, n, f] of listeners) t.removeEventListener(n, f, { capture: true });
        root.clearInterval(beat);
        if (padTimer) root.clearInterval(padTimer);
        if (locked()) doc.exitPointerLock();
        element.style.cursor = '';
      },
    };
  }

  root.ScreenShareRemote = { protocol, getDevice, paired, InputPacker, encodeEvent, hidUsage, padState, createController, EV, isPub };
})(typeof window !== 'undefined' ? window : globalThis);
