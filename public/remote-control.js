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
//  - Text (what a phone's keyboard writes): in numbered pieces, each sent again until the computer says it has it –
//    neither lost nor doubled –, and what has to come after it (a key, a click) waits for it.
//
// window.ScreenShareRemote: { protocol, getDevice, paired, InputPacker, hidUsage, padState, createController,
//                             Typist, characters, typable }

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

  const EV = { moveRel: 1, moveAbs: 2, button: 3, wheel: 4, key: 5, state: 6, pad: 7, text: 8 };
  const SIZE = { 1: 5, 2: 5, 3: 3, 4: 5, 5: 4, 6: 34, 7: 14 };
  const MAX_PACKET = 1100;
  const REDUNDANT = 2;
  const MAX_EVENTS = 64;
  const MAX_TEXT = 240; // bytes of one piece of text
  const STATE_EVERY_MS = 100;
  const MAX_PADS = 4;
  const i16 = (v) => Math.max(-32768, Math.min(32767, Math.round(v)));

  /** One event's bytes (big-endian, as encodeEvent). */
  function encodeEvent(e) {
    if (e.type === EV.text) { // { n: which piece, bytes: its UTF-8 }
      const len = e.bytes?.length || 0;
      if (!len || len > MAX_TEXT) return null;
      const text = new Uint8Array(6 + len);
      text[0] = e.type;
      new DataView(text.buffer).setUint32(1, e.n >>> 0);
      text[5] = len;
      text.set(e.bytes, 6);
      return text;
    }
    if (!SIZE[e.type]) return null;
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

  /* ------------------------------------------------ typed text (input.h's kText) */

  const PICTOGRAPH = /\p{Extended_Pictographic}/u;
  const FLAG = /^[\u{1f1e6}-\u{1f1ff}]$/u; // (two of them make one flag)
  const PART = /^[\ufe0e\ufe0f\u20e3\u{1f3fb}-\u{1f3ff}\u{e0020}-\u{e007f}]$/u; // a variation, a keycap, a skin tone, a tag
  const MARK = /^\p{M}+$/u; // an accent of its own
  const JOINER = '\u200d';

  /** A text's characters as its writer counts them – what one Backspace takes away: an emoji is one, whatever it is put
   *  together from. (An accent of its own is one too.) */
  function characters(text) {
    const out = [];
    let flags = 0;
    let joined = false;
    for (const c of String(text)) {
      const last = out.length - 1;
      const flag = FLAG.test(c);
      const joins = c === JOINER && last >= 0 && PICTOGRAPH.test(out[last]);
      if (last >= 0 && (joined || joins || PART.test(c) || (flag && flags % 2))) out[last] += c;
      else out.push(c);
      flags = flag ? flags + 1 : 0;
      joined = joins;
    }
    return out;
  }

  /** What of a text can be typed: line ends as \n; no other control characters but \b and \t, nothing invisible that only
   *  marks a place, no half of a character; a letter and its accent as the one letter a keyboard writes. */
  function typable(text) {
    let out = '';
    for (const c of String(text).replace(/\r\n?|[\u2028\u2029]/g, '\n').normalize('NFC')) {
      const v = c.codePointAt(0);
      if (v < 32 ? v === 8 || v === 9 || v === 10 : v < 127 || (v >= 160 && (v < 0xd800 || v > 0xdfff) && v !== 0x200b && v !== 0xfeff)) out += c;
    }
    return out;
  }

  /** What goes to the computer in its order although packets get lost: text in pieces that carry their number – sent again
   *  until the computer says how many it has –, and between them the events that have to wait for the text before them. */
  class Typist {
    /** push(...events): sends them now; now(): ms. */
    constructor(push, now) {
      this.push = push;
      this.now = now;
      this.next = 0;     // the next piece's number
      this.sent = [];    // pieces the computer has not said it has: { event, at }
      this.waiting = []; // what comes after them: { parts, at } – a text – or { events }
    }

    /** Something is still on its way, or waits. */
    get busy() { return this.sent.length > 0 || this.waiting.length > 0; }

    write(text) {
      const parts = []; // (never cut: a character with its accents, an emoji)
      for (const c of characters(typable(text))) {
        if (parts.length && MARK.test(c) && enc.encode(parts[parts.length - 1] + c).length <= MAX_TEXT) parts[parts.length - 1] += c;
        else if (enc.encode(c).length <= MAX_TEXT) parts.push(c);
        else parts.push(...c); // (longer than a piece: nothing a keyboard writes)
      }
      if (!parts.length) return;
      this.waiting.push({ parts, at: 0 });
      this.go();
    }

    /** Events for after the text that is on its way – at once, when none is. */
    then(...events) {
      const last = this.waiting[this.waiting.length - 1];
      const move = (e) => e.type === EV.moveAbs;
      if (last?.events && events.length === 1 && move(events[0]) && last.events.every(move)) last.events = events; // (only where it is now)
      else this.waiting.push({ events });
      this.go();
    }

    go() {
      while (this.waiting.length) {
        const first = this.waiting[0];
        if (first.events) {
          if (this.sent.length) return;
          this.waiting.shift();
          this.push(...first.events);
          continue;
        }
        if (this.sent.length >= Typist.AHEAD) return;
        const bytes = [];
        while (first.at < first.parts.length) {
          const more = enc.encode(first.parts[first.at]);
          if (bytes.length + more.length > MAX_TEXT) break;
          bytes.push(...more);
          first.at++;
        }
        if (first.at >= first.parts.length) this.waiting.shift();
        const event = { type: EV.text, n: this.next++, bytes: Uint8Array.from(bytes) };
        this.sent.push({ event, at: this.now() });
        this.push(event);
      }
    }

    /** The computer has this many pieces. */
    typed(count) {
      while (this.sent.length && this.sent[0].event.n < count) this.sent.shift();
      this.go();
    }

    /** Asked now and then: what the computer has not said it has for a while goes again. */
    again() {
      const t = this.now();
      if (!this.sent.length || t - this.sent[0].at < Typist.AGAIN_MS) return;
      for (const s of this.sent) s.at = t;
      this.push(...this.sent.map((s) => s.event));
    }

    clear() { this.sent = []; this.waiting = []; }
  }
  Typist.AHEAD = 4;       // pieces on their way at once (they fit one packet, when they go again)
  Typist.AGAIN_MS = 250;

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

  const CTRL_LEFT = 224;
  const ALT_LEFT = 226;
  // ev.buttons' bits (left, right, middle, back, forward) → input.h's: the same order, from bit 1
  const heldBits = (ev) => (ev.buttons & 31) << 1;

  /**
   * element: the picture (a canvas, its intrinsic size the shared picture's); send(body) → bool: the INPUT packet
   * to the computer; offset() → the computer's clock minus ours (ms) or null; pads: how many virtual controllers
   * the computer has; mode: 'remote' (the pointer where it is on the picture) | 'gaming' (pointer lock: raw
   * relative motion, the OS's acceleration left out where the browser can); text: the computer takes typed text;
   * onRelease(): everything held was let go of (the page lost the focus); onTakeBack(): left Ctrl and left Alt (on a Mac
   * left Control and left Option) together, in either order: the mouse and the keyboard are this computer's again.
   * Fingers are not taken from the page here: they come as what they mean (touch-control.js) through press, move, wheel,
   * key and write.
   */
  function createController({ element, send, offset, pads = 0, mode = 'remote', text = false, onLock = () => {}, onRelease = () => {}, onTakeBack = () => {} }) {
    const doc = root.document;
    // (macOS tells no keyup of a key pressed with Cmd – see onKey)
    const mac = /Mac/.test(String(root.navigator?.platform || '')) || /Mac OS X/.test(String(root.navigator?.userAgent || ''));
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
    let noPressUntil = 0; // another of the computer's screens was asked for: a click on the old picture is not meant for it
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
        if (((e.type === EV.button && e.b) || e.type === EV.wheel) && now() < noPressUntil) continue;
        if (e.type === EV.key) { const bit = 1 << (e.a % 8); keys[e.a >> 3] = e.b ? keys[e.a >> 3] | bit : keys[e.a >> 3] & ~bit; }
        if (e.type === EV.button) buttons = e.b ? buttons | (1 << e.a) : buttons & ~(1 << e.a);
        queue.push(e);
      }
      if (!flushQueued) { flushQueued = true; queueMicrotask(flush); } // (what one event brings goes in one packet, at once)
    };
    const typist = new Typist(push, () => root.performance.now());
    const held = (u) => (keys[u >> 3] >> (u % 8)) & 1;
    const heartbeat = () => {
      typist.again();
      const events = [{ type: EV.state, buttons, keys: keys.slice() }];
      for (let i = 0; i < MAX_PADS; i++) if (used & (1 << i)) events.push({ type: EV.pad, a: i, pad: padNow[i] || NEUTRAL });
      push(...events);
    };
    const releaseAll = () => {
      const events = [];
      for (const p of pointers.values()) { p.skip |= p.down; p.down = 0; } // (still held here: a press again only after its release)
      for (let u = 4; u < 256; u++) if (held(u)) events.push({ type: EV.key, a: u, b: 0 });
      for (let b = 1; b <= 5; b++) if (buttons & (1 << b)) events.push({ type: EV.button, a: b, b: 0 });
      for (let i = 0; i < MAX_PADS; i++) if ((used & (1 << i)) && !samePad(padNow[i], NEUTRAL)) { padNow[i] = NEUTRAL; events.push({ type: EV.pad, a: i, pad: NEUTRAL }); }
      if (events.length) push(...events);
      onRelease();
    };

    const editable = (t) => t && (t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName));
    const locked = () => doc.pointerLockElement === element;

    // Which pixel of the shared picture (`its` wide, drawn `size` wide here) is under `at`, as it goes over (0…65535): one of
    // those that are drawn under that pixel of ours, and the first and the last one are reached at the edges (common/pointer.h).
    // Many browsers tell whole CSS pixels only; one that tells fractions points at each pixel of a finer display.
    let fine = false;
    const wire = (at, size, its) => {
      if (!(its > 1 && size > 0)) return 0;
      const dots = fine ? root.devicePixelRatio || 1 : 1;
      const n = size * dots;
      const i = Math.floor(at * dots + 1e-6);
      const px = Math.floor(its >= n ? i * (its - 1) / Math.max(n - 1, 1) + 1e-6 : (i + 0.5) * its / n);
      return Math.ceil(Math.max(0, Math.min(its - 1, px)) * 65535 / (its - 1)); // (dragging out of it: its edge)
    };

    // where on the shared picture: the canvas shows it whole, centred (object-fit: contain)
    function absolute(ev, clamp = false) {
      const r = element.getBoundingClientRect();
      const w = element.width || r.width;
      const h = element.height || r.height;
      const s = Math.min(r.width / w, r.height / h);
      const pw = w * s;
      const ph = h * s;
      const x = ev.clientX - r.left - (r.width - pw) / 2;
      const y = ev.clientY - r.top - (r.height - ph) / 2;
      if (!(x >= 0 && x <= pw && y >= 0 && y <= ph)) {
        if (!clamp || !Number.isFinite(x) || !Number.isFinite(y)) return null; // (beside the picture: nothing)
      }
      fine = fine || !Number.isInteger(ev.clientX) || !Number.isInteger(ev.clientY);
      return { type: EV.moveAbs, a: wire(x, pw, w), b: wire(y, ph, h) };
    }

    // What each pointer holds. Taken from ev.buttons, on every one of its events: while one button is down the
    // browser tells the others' presses and releases as moves, not as pointerdown / pointerup (Pointer Events:
    // chorded buttons). down: pressed on the computer too; skip: pressed where it does not count (the black bar
    // beside the picture, the click that captures the pointer, held through a lost focus) – until it is let go.
    const pointers = new Map(); // pointerId → { down, skip, at } (bits as input.h's state)
    function syncButtons(ev, cancelled = false) {
      let p = pointers.get(ev.pointerId);
      const now = cancelled ? 0 : heldBits(ev);
      if (!p) {
        if (!now) return false;
        pointers.set(ev.pointerId, p = { down: 0, skip: 0, at: 0 });
      }
      const moved = ev.type === 'pointermove' || ev.type === 'pointerrawupdate';
      if (moved && ev.timeStamp < p.at) return false; // (a move held back for the frame, older than what is known)
      if (Number.isFinite(ev.timeStamp)) p.at = ev.timeStamp;
      p.skip &= now;
      const fresh = now & ~(p.down | p.skip);
      let press = 0;
      if (fresh) {
        // (a move with a button down where none was: pressed outside this page and dragged in)
        const elsewhere = moved && !(p.down | p.skip);
        if (!elsewhere && (locked() || (mode !== 'gaming' && ev.target === element && absolute(ev)))) press = fresh;
        else p.skip |= fresh;
      }
      p.down = (p.down & now) | press;
      if (!now) pointers.delete(ev.pointerId);
      let want = 0;
      for (const q of pointers.values()) want |= q.down;
      if (want === buttons) return false;
      // where it happens first: a press always (the computer's own mouse may have moved the pointer since), a
      // release where the drag ended
      if (!locked() && mode !== 'gaming') moveTo(absolute(ev, true), press !== 0);
      if (press && !locked()) { try { element.setPointerCapture(ev.pointerId); } catch { /* (a pointer that is gone) */ } }
      const events = [];
      for (let b = 1; b <= 5; b++) if ((buttons & ~want) & (1 << b)) events.push({ type: EV.button, a: b, b: 0 });
      for (let b = 1; b <= 5; b++) if ((want & ~buttons) & (1 << b)) events.push({ type: EV.button, a: b, b: 1 });
      push(...events);
      return true;
    }

    let lastAbs = null;
    function moveTo(e, always = true) {
      if (!e || (!always && lastAbs && lastAbs.a === e.a && lastAbs.b === e.b)) return;
      lastAbs = e;
      push(e);
    }

    // the pointer's moves as they come from the device (pointerrawupdate: not held for the next frame, as
    // pointermove is); a browser without it – or before its first – pointermove
    let raw = false;
    const onMove = (ev) => {
      if (ev.pointerType === 'touch') return;
      const changed = syncButtons(ev); // (and its place is sent with it)
      if (changed) ev.preventDefault();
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
        // (the computer's own pointer is in its picture: one is enough there – beside it ours is seen)
        const cursor = buttons || absolute(ev) ? 'none' : '';
        if (element.style.cursor !== cursor) element.style.cursor = cursor;
        moveTo(absolute(ev, buttons !== 0), !changed);
      }
    };
    const onDown = (ev) => {
      if (ev.pointerType === 'touch') return;
      syncButtons(ev); // (gaming, not captured yet: this click only captures the pointer)
      if (!locked() && ev.target !== element) return;
      ev.preventDefault();
      if (mode === 'gaming' && !locked()) lock();
    };
    const onUp = (ev) => { if (ev.pointerType !== 'touch' && syncButtons(ev)) ev.preventDefault(); };
    const onCancel = (ev) => { if (ev.pointerType !== 'touch') syncButtons(ev, true); };
    const onWheel = (ev) => {
      if (!locked() && ev.target !== element) return;
      ev.preventDefault();
      const at = locked() ? null : absolute(ev);
      if (!locked() && !at) return; // (the black bar beside the picture)
      if (mode !== 'gaming') moveTo(at, false); // (what is under the pointer turns, though it has not moved since)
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
      if (doc.querySelector('dialog[open]')) { // (a box of this page is open: the keys are its – and what was held when it opened is let go)
        if (keys.some((byte) => byte)) releaseAll();
      } else if (!editable(ev.target)) key(ev);
    };
    /** A real keyboard's key: it goes as the key it is (true), and does nothing here. */
    function key(ev) {
      const u = hidUsage(ev.code);
      if (!u) return false;
      ev.preventDefault();
      ev.stopImmediatePropagation(); // (the page's own shortcuts do nothing while the computer is controlled)
      const down = ev.type === 'keydown';
      const modifier = u >= 224;
      // (left Ctrl and left Alt, no other two: AltGr is a left Ctrl and a right Alt. The second one is not sent.)
      if (down && ((u === CTRL_LEFT && held(ALT_LEFT)) || (u === ALT_LEFT && held(CTRL_LEFT)))) {
        onTakeBack();
        return true;
      }
      // With Cmd held macOS tells no keyup of the other keys: such a key is a tap (one more for each repeat), and
      // what was down when Cmd is let go is let go with it – else it would stay held on the computer.
      if (mac && down && ev.metaKey && !modifier) {
        push({ type: EV.key, a: u, b: 1 }, { type: EV.key, a: u, b: 0 });
        return true;
      }
      // (a repeat: the computer makes its own – and of a key that was down before control began, nothing until it is let go)
      if (held(u) === (down ? 1 : 0) || (down && ev.repeat)) return true;
      push({ type: EV.key, a: u, b: down ? 1 : 0 });
      if (mac && !down && (u === 227 || u === 231))
        for (let k = 4; k < 224; k++) if (held(k)) push({ type: EV.key, a: k, b: 0 });
      return true;
    }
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
      [doc, 'pointerrawupdate', onMove], [doc, 'pointermove', onMove], [doc, 'pointerdown', onDown], [doc, 'pointerup', onUp], [doc, 'pointercancel', onCancel],
      [root, 'keydown', onKey], [root, 'keyup', onKey], [doc, 'auxclick', onAux], [doc, 'mouseup', onMouseUp],
      [root, 'blur', onBlur], [doc, 'visibilitychange', onVisible], [doc, 'pointerlockchange', onLockChange],
    ];
    const pictureListeners = [['wheel', onWheel], ['contextmenu', onContext]];
    const listen = (on, list) => { for (const [t, n, f] of list) t[on ? 'addEventListener' : 'removeEventListener'](n, f, { capture: true, passive: false }); };
    const onPicture = (on) => {
      listen(on, pictureListeners.map(([n, f]) => [element, n, f]));
      element.style.cursor = on && mode === 'gaming' ? 'crosshair' : '';
      if (on && mode === 'gaming') element.style.touchAction = 'none';
    };
    listen(true, listeners);
    onPicture(true);
    const beat = root.setInterval(heartbeat, STATE_EVERY_MS);
    if (pads > 0 && root.navigator.getGamepads) padTimer = root.setInterval(pollPads, 4); // (the browser's own rate is the limit)

    // What a finger or a button of this page presses: held beside the mouse's own, let go of like it. It waits for the text
    // that is still on its way (a click elsewhere must not overtake it: the rest would be written there).
    const FINGERS = 'fingers';
    const press = (button, down) => {
      const p = pointers.get(FINGERS) || { down: 0, skip: 0, at: 0 };
      p.down = down ? p.down | (1 << button) : p.down & ~(1 << button);
      if (p.down) pointers.set(FINGERS, p);
      else pointers.delete(FINGERS);
      typist.then({ type: EV.button, a: button, b: down ? 1 : 0 });
    };
    const place = (x, y) => ({ type: EV.moveAbs, a: Math.round(Math.max(0, Math.min(1, x)) * 65535), b: Math.round(Math.max(0, Math.min(1, y)) * 65535) });

    return {
      lock,
      mode,
      text,
      get sent() { return sent; },
      get usedPads() { return padSlots.length; },
      /** Where on the shared picture a place of the page is ({ x, y }: 0…1 each way); null: beside it – clamp: its edge there. */
      at(clientX, clientY, clamp = false) {
        const e = absolute({ clientX, clientY }, clamp);
        return e && { x: e.a / 65535, y: e.b / 65535 };
      },
      /** Where the pointer was sent last (0…1); null: not yet. */
      get pointer() { return lastAbs && { x: lastAbs.a / 65535, y: lastAbs.b / 65535 }; },
      point(x, y) { typist.then(lastAbs = place(x, y)); },
      /** Relative, in the mouse's own counts (a game). */
      by(dx, dy) {
        for (; dx || dy; dx -= i16(dx), dy -= i16(dy)) {
          if (!i16(dx) && !i16(dy)) return;
          typist.then({ type: EV.moveRel, a: i16(dx), b: i16(dy) });
        }
      },
      press,
      click(button) { press(button, true); press(button, false); },
      /** In 1/120 of a notch: up and right positive. */
      wheel(up, right) { if (i16(up) || i16(right)) typist.then({ type: EV.wheel, a: i16(up), b: i16(right) }); },
      key(usage, down) { typist.then({ type: EV.key, a: usage, b: down ? 1 : 0 }); },
      /** A real keyboard's event from a field of the page that writes for the computer. */
      realKey: (ev) => key(ev),
      /** Typed as text, not as keys (\b, \t and \n are Backspace, Tab and Enter). false: this computer's app cannot yet. */
      write(what) { if (text) typist.write(what); return text; },
      typed(count) { typist.typed(count); },
      get writing() { return typist.busy; },
      /** Presses and the wheel do nothing for so long (ms) – 0: from now on they do again. */
      holdBack(ms) { noPressUntil = ms > 0 ? now() + ms : 0; },
      release: releaseAll,
      /** The picture is on another canvas now (the drawing context of the old one was lost): control goes on there. */
      attach(fresh) {
        if (stopped || fresh === element) return;
        releaseAll();
        onPicture(false);
        element = fresh;
        onPicture(true);
      },
      /** Everything let go (sent at once), the listeners gone. */
      stop() {
        if (stopped) return;
        typist.clear();
        releaseAll();
        heartbeat(); // (and what is held now: nothing)
        flush();
        stopped = true;
        listen(false, listeners);
        onPicture(false);
        root.clearInterval(beat);
        if (padTimer) root.clearInterval(padTimer);
        if (locked()) doc.exitPointerLock();
      },
    };
  }

  root.ScreenShareRemote = { protocol, getDevice, paired, InputPacker, encodeEvent, hidUsage, padState, createController, Typist, characters, typable, EV, isPub };
})(typeof window !== 'undefined' ? window : globalThis);
