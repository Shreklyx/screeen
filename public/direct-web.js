'use strict';

// Direct mode in the browser: the apps' own protocol (native/core/direct.cpp) instead of
// WebRTC, so a browser can watch an app – or share to apps and browsers – the same way.
//
// A browser cannot send UDP, so its packets travel in a WebSocket to the server
// (wss://…/direct), which passes them to the other side (the app's "tcp" path). The packets
// are encrypted end to end like the app's (X25519 + HKDF → ChaCha20-Poly1305, or AES-128-GCM with an older
// app – our own code: the apps' C++ as WebAssembly, ss-web.js): the server pairs the two ends by session
// and HMAC, but cannot read the picture.
// Over the WebSocket large video frames use ordered 64 KiB parts; a frame that
// cannot be sent in time is dropped instead of waiting in a queue, and the viewer asks for a
// keyframe. The viewer confirms each frame (ACK): a queue anywhere on the way – the server, its
// proxy, the sockets – shows at the sharer, which drops frames before the delay grows. The viewer
// hands every frame to the page the moment it arrives.
//
// What must arrive whole (files, the clipboard, what is asked of the other computer) goes beside it in a channel of its
// own (bulk.js) – only where both ends opened it, and behind the picture, the mouse and the pings.
//
// window.ScreenShareWebDirect: { supported(): Promise<{ ok, keys, audio }>, create({ tcpUrl }) } – the
// object create() returns has the same calls as the apps' engine.

(() => {
  const PEER = 0x53;
  const T = { PROBE: 1, PROBE_ACK: 2, MEDIA: 3, NACK: 4, PLI: 5, PING: 6, PONG: 7, REPORT: 8, BYE: 9, ACK: 11, PART: 12, INPUT: 13, CTRL: 14, BULK: 15, BULK_ACK: 16 };
  const ROLE = { host: 1, viewer: 2 };
  const HEADER = 14;
  const MEDIA_HEADER = 32;
  // the largest frame: a lossless SLP1 one (64 MiB of pixels and its header – as the apps); H.265 ones are smaller
  const PART_BYTES = 65536, PARTS = 16, MAX_FRAME = 64 * 1024 * 1024 + 13;
  const WHOLE = 4; // media flag: the whole frame in this one packet
  // what must arrive whole: its biggest piece, a packet's own head, how many go at once, and how much may wait in the
  // socket before it waits too
  const BULK_PIECE = 16 * 1024, BULK_HEAD = 24, BULK_PACKETS = 32, BULK_QUEUED = 4 * BULK_PIECE;
  // how long frames may queue on their way to a viewer that confirms them (a keyframe longer: it is big,
  // and what comes after it needs it) – beyond that they are dropped, not delayed. Only a line clearly
  // slower than the picture: every drop costs that viewer a keyframe.
  const QUEUE_MS = 50;
  const KEY_QUEUE_MS = 300;
  const INFO = new TextEncoder().encode('screenshare-direct-v1');
  const INFO2 = new TextEncoder().encode('screenshare-direct-v2'); // (the room's own key mixed in)
  // The cipher. A browser has no AES instructions for WebAssembly, and ChaCha20-Poly1305 (RFC 8439) is
  // several times faster in software – our own code too; the apps keep AES-128-GCM between themselves
  // (their CPUs' AES instructions). ChaCha20-Poly1305 when both sides have it and one prefers it; an older
  // app (no list): AES-128-GCM. Its keys: 32 bytes each way, from their own label.
  const AES = 'aes-128-gcm';
  const CHACHA = 'chacha20-poly1305';
  const AEADS = [CHACHA, AES];
  const INFO_CHACHA = new TextEncoder().encode('screenshare-direct-v1-chacha20');
  const INFO2_CHACHA = new TextEncoder().encode('screenshare-direct-v2-chacha20');
  const useChaCha = (theirs) => Array.isArray(theirs) && theirs.includes(CHACHA); // (ours lists it first)
  const now = () => performance.timeOrigin + performance.now();

  const b64 = (bytes) => btoa(String.fromCharCode(...bytes));
  const unb64 = (s) => Uint8Array.from(atob(String(s)), (c) => c.charCodeAt(0));
  const randomBytes = (n) => crypto.getRandomValues(new Uint8Array(n));
  const hex = (bytes) => [...bytes].map((b) => b.toString(16).padStart(2, '0')).join('');

  /* ------------------------------------------------ our own cryptography (ss-web.wasm: the apps' C++) */

  // our WebAssembly (ss-web.js): the cryptography and the lossless sound – null when it cannot be loaded
  let wasm;
  const loadWasm = async () => {
    if (wasm === undefined) wasm = await (globalThis.ScreenShareWasm?.load() ?? Promise.reject(new Error('no ss-web.js'))).catch(() => null);
    return wasm;
  };
  const BASE_POINT = new Uint8Array(32);
  BASE_POINT[0] = 9;

  /** A key pair for the exchange (X25519, RFC 7748): { pub, shared(theirPub) → 32 bytes, forget() }. */
  function newKeys(c) {
    const secret = randomBytes(32); // (the system's random numbers, as the apps')
    return {
      pub: c.x25519(secret, BASE_POINT),
      shared(theirs) {
        const s = c.x25519(secret, theirs);
        if (!s) throw new Error('a low-order public key');
        return s;
      },
      forget() {
        secret.fill(0);
      },
    };
  }

  let support = null;
  /** What this browser can do: { ok } – a WebSocket, VideoFrame and WebAssembly (our cryptography and the
   *  SLP1 picture codec), at least; audio: 'wasm' (the lossless sound: our FLAC decoder and an AudioWorklet) | null. */
  function supported() {
    support ||= (async () => {
      const no = { ok: false };
      if (typeof WebSocket !== 'function' || typeof VideoFrame !== 'function' || typeof WebAssembly !== 'object') return no;
      if (!(await loadWasm())) return no;
      const audio = typeof AudioWorkletNode === 'function' ? 'wasm' : null;
      return { ok: true, keys: 'ours', audio };
    })();
    return support;
  }

  /* ------------------------------------------------ one connection */

  class Peer {
    constructor(id, session, role) {
      this.id = id;
      this.session = session >>> 0;
      this.role = role;
      this.kx = null; // our key pair (see newKeys)
      this.hmacKey = null; // the session's secret (the server's HMAC key for this connection)
      this.sendKey = null; // one key each way (ss-web.js chacha() or gcm())
      this.recvKey = null;
      this.aead = null; // which: CHACHA or AES
      this.counter = 0n;
      this.state = 'new';
      this.path = null; // { kind: 'tcp', rtt }
      this.ws = null;
      this.ready = false;
      this.probes = new Map();
      this.probeUntil = 0;
      this.nextProbe = 0;
      this.lastRecv = 0;
      this.failTimer = null;
      // sending
      this.seq = 0;
      this.dropping = false;
      this.droppedVideo = 0;
      this.droppedAudio = 0;
      this.bps = 0;
      // a viewer that confirms its frames (ACK): those still on their way – a queue anywhere between
      // (the server, its proxy, the sockets) shows as frames confirmed late
      this.inFlight = []; // { id, at, key }
      this.acks = false;
      this.keyAsked = -Infinity; // when a keyframe was last asked for this viewer (while frames are dropped)
      this.ackMin = [Infinity, Infinity]; // the least time a frame took to be confirmed, in two 5 s windows
      this.ackWindowAt = 0;
      // receiving video
      this.next = null;
      this.parts = null;
      this.lastPli = 0;
      this.stats = { packets: 0, bytes: 0, frames: 0, skips: 0 };
      this.prevStats = null;
      this.clock = { rtt: null, offset: null, samples: [] };
      this.mediaAt = -Infinity; // when the picture, the sound or the mouse last used the line (either way)
      // what must arrive whole (openBulk): the channel, what came and is not handed on yet, what the page waits for
      this.bulk = null;
      this.bulkIn = [];
      this.bulkTelling = this.bulkBroken = false;
      this.bulkBelow = 0;
      this.bulkTimer = null;
    }

    get sendDir() { return this.role === 'host' ? 1 : 2; }
    get recvDir() { return this.role === 'host' ? 2 : 1; }

    /** Encrypts (our AES-GCM: at once, no promise to wait for) and sends. */
    send(type, payload) {
      if (!this.sendKey || !this.ready || this.ws?.readyState !== WebSocket.OPEN) return;
      this.counter += 1n;
      const packet = new Uint8Array(HEADER + payload.length + 16);
      const view = new DataView(packet.buffer);
      packet[0] = PEER;
      packet[1] = type;
      view.setUint32(2, this.session);
      view.setBigUint64(6, this.counter);
      const iv = new Uint8Array(12);
      iv[0] = this.sendDir;
      iv.set(packet.subarray(6, 14), 4);
      this.sendKey.seal(iv, packet.subarray(0, HEADER), payload, packet, HEADER);
      this.ws.send(packet);
    }
  }

  /* ------------------------------------------------ the endpoint (one per page) */

  class Endpoint {
    constructor({ role, tcpUrl, emit }) {
      this.role = role;
      this.tcpUrl = tcpUrl;
      this.emit = emit;
      this.peers = new Map();
      this.videoFrame = 0;
      this.audioSeq = 0;
      this.bps = 0;
      this.timer = setInterval(() => this.tick(), 20);
    }

    close() {
      for (const id of [...this.peers.keys()]) this.removePeer(id);
      clearInterval(this.timer);
    }

    async addPeer(id, { session, secret }) {
      this.removePeer(id);
      const peer = new Peer(id, Number(session), this.role);
      this.peers.set(id, peer);
      const w = await loadWasm();
      if (!w) throw new Error('no ss-web.wasm');
      if (this.peers.get(id) !== peer) throw new Error('closed');
      peer.kx = newKeys(w.crypto);
      peer.hmacKey = unb64(secret);
      this.openSocket(peer);
      // no UDP addresses: the other side uses the WebSocket path at once
      return { pub: b64(peer.kx.pub), cands: [], tcp: true, aead: AEADS };
    }

    /** The WebSocket to the server; the first message proves the session (HMAC of its secret). */
    openSocket(peer) {
      const ws = new WebSocket(this.tcpUrl);
      ws.binaryType = 'arraybuffer';
      peer.ws = ws;
      ws.onopen = () => {
        const role = ROLE[this.role];
        const nonce = hex(randomBytes(8));
        const mac = wasm.crypto.hmacSha256(peer.hmacKey, `tcp:${peer.session}:${role}:${nonce}`).subarray(0, 16);
        ws.send(JSON.stringify({ session: peer.session, role, nonce, mac: b64(mac) }));
      };
      ws.onmessage = (e) => {
        if (typeof e.data === 'string') {
          if (e.data === 'ok') peer.ready = true;
          return;
        }
        const packet = new Uint8Array(e.data);
        const body = this.open(peer, packet); // (at once, in the order they came)
        if (body) this.onPacket(peer, packet, body);
      };
      ws.onclose = () => {
        if (peer.ws !== ws) return;
        peer.ws = null;
        peer.ready = false;
        if (this.peers.get(peer.id) !== peer) return;
        if (peer.state === 'connected') {
          peer.path = null;
          this.setState(peer, 'lost');
        } else if (peer.state === 'connecting') {
          clearTimeout(peer.failTimer);
          this.setState(peer, 'failed', { server: false, turn: false, tcp: false, remote: 0 });
        }
      };
      ws.onerror = () => {};
    }

    /** The other side's answer: the keys, then probes until it answers. */
    async connectPeer(id, { pub, psk, aead }) {
      const peer = this.peers.get(id);
      if (!peer) return;
      try {
        const c = wasm.crypto;
        const shared = peer.kx.shared(unb64(pub));
        // the room's own key (when both sides proved they hold it) goes into the keys too
        const withKey = psk?.length === 16;
        const ikm = withKey ? new Uint8Array(48) : shared;
        if (withKey) {
          ikm.set(shared);
          ikm.set(psk, 32);
        }
        const salt = new Uint8Array(4);
        new DataView(salt.buffer).setUint32(0, peer.session);
        const chacha = useChaCha(aead);
        const n = chacha ? 32 : 16;
        const okm = c.hkdfSha256(salt, ikm, chacha ? (withKey ? INFO2_CHACHA : INFO_CHACHA) : withKey ? INFO2 : INFO, 2 * n);
        ikm.fill(0);
        shared.fill(0);
        const key = (raw) => (chacha ? c.chacha(raw) : c.gcm(raw));
        const toViewer = key(okm.subarray(0, n));
        const toHost = key(okm.subarray(n, 2 * n));
        okm.fill(0);
        peer.sendKey?.close();
        peer.recvKey?.close();
        peer.sendKey = this.role === 'host' ? toViewer : toHost;
        peer.recvKey = this.role === 'host' ? toHost : toViewer;
        peer.aead = chacha ? CHACHA : AES;
      } catch {
        this.setState(peer, 'failed', { server: false, turn: false, tcp: peer.ready, remote: 0 });
        return;
      }
      peer.state = 'connecting';
      peer.probeUntil = now() + 10000;
      peer.failTimer = setTimeout(() => {
        if (peer.state === 'connecting' && this.peers.get(id) === peer) this.setState(peer, 'failed', { server: false, turn: false, tcp: peer.ready, remote: 0 });
      }, 8000);
    }

    removePeer(id) {
      const peer = this.peers.get(id);
      if (!peer) return;
      if (peer.path) peer.send(T.BYE, new Uint8Array(1));
      clearTimeout(peer.failTimer);
      this.peers.delete(id);
      this.dropBulk(peer);
      const ws = peer.ws;
      peer.ws = null;
      try {
        ws?.close(); // (after the goodbye: what was sent goes first)
      } catch {
        // closed
      }
      peer.sendKey?.close(); // (the keys gone from memory)
      peer.recvKey?.close();
      peer.sendKey = peer.recvKey = null;
      peer.kx?.forget();
    }

    setState(peer, state, diag = null) {
      peer.state = state;
      this.emit('state', peer.id, { state, path: peer.path?.kind || null, rtt: peer.path?.rtt ?? null, aead: peer.aead, ...(diag ? { diag } : {}) });
    }

    /* ---- receiving */

    /** A packet's body, decrypted (our AES-GCM) – or null (not ours, or it does not open). */
    open(peer, packet) {
      if (packet.length < HEADER + 16 || packet[0] !== PEER || !peer.recvKey) return null;
      const view = new DataView(packet.buffer, packet.byteOffset, packet.byteLength);
      if (view.getUint32(2) !== peer.session) return null;
      // only a viewer takes packets bigger than 1200 bytes (the sharer's picture); a sharer drops a big one
      // before decrypting it. (And what must arrive whole: both ways, only where it was agreed on.)
      const bulk = packet[1] === T.BULK || packet[1] === T.BULK_ACK;
      if (bulk && !peer.bulk) return null;
      const limit = bulk ? BULK_PIECE + BULK_HEAD + HEADER + 16
        : (packet[1] === T.MEDIA || packet[1] === T.PART) && this.role === 'viewer' ? PART_BYTES + MEDIA_HEADER + HEADER + 16 : 1200;
      if (packet.byteLength > limit) return null;
      const iv = new Uint8Array(12);
      iv[0] = peer.recvDir;
      iv.set(packet.subarray(6, 14), 4);
      return peer.recvKey.open(iv, packet.subarray(0, HEADER), packet.subarray(HEADER));
    }

    onPacket(peer, packet, body) {
      if (this.peers.get(peer.id) !== peer) return;
      const t = now();
      peer.lastRecv = t;
      if (packet[1] !== T.BULK && packet[1] !== T.BULK_ACK) peer.stats.bytes += packet.length;
      if (packet[1] === T.MEDIA || packet[1] === T.PART || packet[1] === T.INPUT) peer.mediaAt = t;
      const bv = new DataView(body.buffer, body.byteOffset, body.byteLength);
      switch (packet[1]) {
        case T.PROBE:
          peer.send(T.PROBE_ACK, body.slice(0, 8));
          break;
        case T.PROBE_ACK: {
          const probe = peer.probes.get(hex(body.subarray(0, 8)));
          if (!probe) break;
          const rtt = t - probe;
          if (!peer.path) {
            peer.path = { kind: 'tcp', rtt };
            clearTimeout(peer.failTimer);
            this.setState(peer, 'connected');
          } else {
            peer.path.rtt = rtt;
          }
          break;
        }
        case T.MEDIA:
        case T.PART:
          if (this.role === 'viewer' && body.length >= MEDIA_HEADER && (packet[1] === T.PART ? (body[1] & PARTS) && bv.getUint16(12) > 0 : bv.getUint16(12) === 0)) this.onMedia(peer, body, bv, t);
          break;
        case T.PLI:
          if (this.role === 'host') this.emit('keyframe', peer.id);
          break;
        case T.ACK:
          if (this.role === 'host' && body.length >= 4) this.onAck(peer, bv.getUint32(0), t);
          break;
        case T.PING:
          if (body.length >= 8) {
            const pong = new Uint8Array(16);
            pong.set(body.subarray(0, 8));
            new DataView(pong.buffer).setFloat64(8, t);
            peer.send(T.PONG, pong);
          }
          break;
        case T.PONG:
          if (body.length >= 16) this.onPong(peer, bv.getFloat64(0), bv.getFloat64(8), t);
          break;
        case T.REPORT:
          try {
            this.emit('report', peer.id, { ...JSON.parse(new TextDecoder().decode(body)), droppedVideo: peer.droppedVideo, droppedAudio: peer.droppedAudio });
          } catch {
            // ignore
          }
          break;
        case T.CTRL: // remote control's answers, what the sharer's sound does (JSON, small): only the sharer's to a viewer
          if (this.role === 'viewer' && body.length <= 512) {
            try {
              const c = JSON.parse(new TextDecoder().decode(body));
              if (c && typeof c === 'object' && !Array.isArray(c)) this.emit('control', peer.id, c);
            } catch {
              // not ours
            }
          }
          break;
        case T.BULK:
          peer.bulk.onPacket(body, t);
          this.pumpBulk(peer);
          break;
        case T.BULK_ACK:
          peer.bulk.onAck(body, t);
          this.pumpBulk(peer);
          break;
        case T.BYE:
          peer.path = null;
          this.setState(peer, 'closed');
          break;
        default:
          break; // NACK: over the WebSocket nothing is lost on the way
      }
    }

    onPong(peer, t1, t2, t3) {
      const rtt = t3 - t1;
      if (!(rtt >= 0 && rtt < 10000)) return;
      const c = peer.clock;
      c.samples.push({ rtt, offset: t2 - (t1 + t3) / 2 });
      if (c.samples.length > 20) c.samples.shift();
      c.rtt = rtt;
      c.offset = c.samples.reduce((a, b) => (b.rtt < a.rtt ? b : a)).offset;
      if (peer.path) peer.path.rtt = rtt;
      this.emit('clock', peer.id, { rtt, offset: c.offset });
    }

    onMedia(peer, body, bv, t) {
      if (body.length < MEDIA_HEADER) return;
      const stream = body[0];
      const frameId = bv.getUint32(8);
      const index = bv.getUint16(12);
      const count = bv.getUint16(14);
      const capture = bv.getFloat64(16);
      const ts = bv.getFloat64(24);
      let data = body.subarray(MEDIA_HEADER);
      const flags = body[1], split = Boolean(flags & PARTS);
      if (!(flags & WHOLE) || stream > 1 || !count || index >= count || data.length > PART_BYTES ||
          (split ? stream !== 0 || count < 2 || count > Math.ceil(MAX_FRAME / PART_BYTES) || !data.length || (index < count - 1 && data.length !== PART_BYTES) : index !== 0 || count !== 1)) return;
      peer.stats.packets++;
      if (stream === 1) { this.emit('media', { stream: 1, sub: body[2], ts, capture, key: true }, data); return; }
      if (peer.parts && (!split || peer.parts.id !== frameId || peer.parts.next !== index)) {
        const ack = new Uint8Array(4); new DataView(ack.buffer).setUint32(0, peer.parts.id); peer.send(T.ACK, ack);
        peer.parts = null; this.requestKeyframe(peer, t);
      }
      if (split) {
        if (index === 0) peer.parts = { id: frameId, next: 0, count, flags, capture, ts, bytes: new Uint8Array(count * PART_BYTES), size: 0 };
        const f = peer.parts;
        if (!f || f.id !== frameId || f.next !== index || f.count !== count || f.flags !== flags || f.capture !== capture || f.ts !== ts) { peer.parts = null; this.requestKeyframe(peer, t); return; }
        f.bytes.set(data, f.size); f.size += data.length; f.next++;
        if (f.next !== count) return;
        data = f.bytes.subarray(0, f.size); peer.parts = null;
      }
      // the sharer learns how far the frames have come (see onAck)
      const ack = new Uint8Array(4);
      new DataView(ack.buffer).setUint32(0, frameId);
      peer.send(T.ACK, ack);
      if (peer.next != null && ((frameId - peer.next) | 0) < 0) return;
      const key = Boolean(body[1] & 1);
      const independent = Boolean(body[1] & 8);
      if (peer.next !== frameId && !key && !independent) {
        this.requestKeyframe(peer, t);
        return;
      }
      if (peer.next != null) peer.stats.skips += (frameId - peer.next) >>> 0;
      peer.next = (frameId + 1) >>> 0;
      peer.stats.frames++;
      this.emit('media', { stream: 0, key, independent, ts, capture, id: frameId }, data);
    }

    /** Host: the viewer has this frame – and every one before it. */
    onAck(peer, id, t) {
      peer.acks = true;
      while (peer.inFlight.length && ((peer.inFlight[0].id - id) | 0) <= 0) {
        const f = peer.inFlight.shift();
        if (f.id !== id) continue;
        if (t - peer.ackWindowAt > 5000) {
          peer.ackMin = [Infinity, peer.ackMin[0]];
          peer.ackWindowAt = t;
        }
        peer.ackMin[0] = Math.min(peer.ackMin[0], t - f.at);
      }
    }

    requestKeyframe(peer, t = now()) {
      if (!peer?.path || t - peer.lastPli < 150) return;
      peer.lastPli = t;
      peer.send(T.PLI, new Uint8Array(1));
    }

    /* ---- sending (host) */

    /** One encoded frame or sound packet (FLAC) to every connected viewer – whole, at once. */
    sendMedia(meta, data) {
      if (this.role !== 'host') return;
      const video = meta.stream === 0;
      // TCP is ordered/reliable: omit the previous FLAC frame copied into UDP repair packets.
      if (!video && (Number(meta.sub) & 8)) {
        const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
        const prefix = Number(meta.sub) & 4 ? 4 : 0;
        if (bytes.length >= prefix + 2) {
          const len = (bytes[prefix] | (bytes[prefix+1] << 8)) & 0x3fff;
          if (len && prefix + 2 + len <= bytes.length) data = bytes.subarray(0, prefix + 2 + len);
        }
      }
      const frameId = video ? this.videoFrame : this.audioSeq;
      if (video) this.videoFrame = (this.videoFrame + 1) >>> 0;
      else this.audioSeq = (this.audioSeq + 1) >>> 0;
      // what may wait in the socket: ~150 ms of video; more is only delay
      const limit = Math.min(16 * 1024 * 1024, Math.max(256 * 1024, (this.bps / 8) * 0.05));
      const t = now();
      for (const peer of this.peers.values()) {
        if (peer.state !== 'connected' || !peer.ws) continue;
        const queued = peer.ws.bufferedAmount;
        if (data.byteLength > MAX_FRAME || (!video && data.byteLength > PART_BYTES)) {
          if (video) peer.droppedVideo++;
          else peer.droppedAudio++;
          continue;
        }
        if (video) {
          // a viewer that confirms its frames: how long the oldest one still on its way has waited beyond
          // the path's own time – what queues between here and the viewer, where this socket does not see it
          // (frames never confirmed for 5 s are forgotten)
          while (peer.inFlight.length && t - peer.inFlight[0].at > 5000) peer.inFlight.shift();
          let late = false;
          if (peer.acks && peer.inFlight.length) {
            const base = Math.min(...peer.ackMin);
            const oldest = peer.inFlight[0];
            late = t - oldest.at - (Number.isFinite(base) ? base : 0) > (oldest.key ? KEY_QUEUE_MS : QUEUE_MS);
          }
          // (an empty socket always takes one frame, a big lossless one too; behind others at most 32 MiB in all)
          const full = queued > limit || (queued > 0 && queued + data.byteLength > 32 * 1024 * 1024) || late || (meta.independent && queued > 0);
          if (meta.independent && full) { peer.droppedVideo++; continue; }
          if (full || (peer.dropping && !meta.key)) {
            // dropped: the viewer's picture goes on only from a keyframe – asked for as the dropping starts,
            // and again once there is room (the one asked for may have come while there was none, and the
            // viewer, getting nothing, asks for nothing: the picture would stand still, the sound going on)
            if (!peer.dropping || (!full && t - peer.keyAsked > 300)) {
              peer.keyAsked = t;
              this.emit('keyframe', peer.id);
            }
            peer.droppedVideo++;
            peer.dropping = true;
            continue;
          }
          peer.dropping = false;
        } else if (queued > limit * 4) {
          peer.droppedAudio++;
          continue;
        }
        const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
        const count = Math.max(1, Math.ceil(bytes.length / PART_BYTES));
        for (let i = 0; i < count; i++) {
          const part = bytes.subarray(i * PART_BYTES, (i + 1) * PART_BYTES);
          const p = new Uint8Array(MEDIA_HEADER + part.length), v = new DataView(p.buffer);
          p[0] = video ? 0 : 1;
          p[1] = (meta.key ? 1 : 0) | WHOLE | (count > 1 ? PARTS : 0) | (meta.independent ? 8 : 0);
          p[2] = Number(meta.sub) & 0xff; v.setUint32(4, peer.seq); peer.seq = (peer.seq + 1) >>> 0;
          v.setUint32(8, frameId); v.setUint16(12, i); v.setUint16(14, count);
          v.setFloat64(16, Number(meta.capture) || 0); v.setFloat64(24, Number(meta.ts) || 0);
          p.set(part, MEDIA_HEADER); peer.send(i ? T.PART : T.MEDIA, p);
        }
        peer.mediaAt = t;
        if (video) {
          peer.inFlight.push({ id: frameId, at: t, key: Boolean(meta.key) });
          if (peer.inFlight.length > 600) peer.inFlight.shift(); // (a viewer that confirms nothing any more)
        }
      }
    }

    /* ---- what must arrive whole (bulk.js) */

    /** The channel beside the picture: both ends open it, when they have agreed on it. */
    openBulk(id) {
      const peer = this.peers.get(id), made = globalThis.ScreenShareBulk;
      if (!peer || !made) return false;
      if (peer.bulk) return true;
      peer.bulk = new made.Bulk({
        send: (body) => peer.send(T.BULK, body),
        ack: (body) => peer.send(T.BULK_ACK, body),
        // (handed on in tellBulk: whoever gets them may close the connection)
        record: (stream, bytes) => peer.bulkIn.push({ stream, bytes }),
        broken: () => { peer.bulkBroken = true; },
      });
      peer.bulk.setPiece(BULK_PIECE);
      return true;
    }

    dropBulk(peer) {
      clearTimeout(peer.bulkTimer);
      peer.bulk = peer.bulkTimer = null;
      peer.bulkIn = [];
      peer.bulkBroken = false;
      peer.bulkBelow = 0;
    }

    closeBulk(id) {
      const peer = this.peers.get(id);
      if (peer) this.dropBulk(peer);
    }

    /** One record, whole and once at the other end (not to be changed after this); false: no channel, or not such a size. */
    writeBulk(id, stream, bytes) {
      const peer = this.peers.get(id);
      if (!peer?.bulk?.write(stream, bytes)) return false;
      this.pumpBulk(peer);
      return true;
    }

    /** To be told (bulk-room) once less than this waits to be sent. */
    askBulkRoom(id, below) {
      const peer = this.peers.get(id);
      if (!peer?.bulk) return;
      peer.bulkBelow = below;
      clearTimeout(peer.bulkTimer);
      peer.bulkTimer = setTimeout(() => this.pumpBulk(peer), 0); // (not before this call is over)
    }

    releaseBulk(id, n) {
      const peer = this.peers.get(id);
      if (!peer?.bulk) return;
      peer.bulk.release(n);
      this.pumpBulk(peer);
    }

    /** Its turn: only while little waits in the socket (its answers go in any case). Then what came is handed on. */
    pumpBulk(peer) {
      clearTimeout(peer.bulkTimer);
      peer.bulkTimer = null;
      if (!peer.bulk || peer.state !== 'connected' || this.peers.get(peer.id) !== peer) return;
      const t = now(), behind = (peer.ws?.bufferedAmount ?? 0) > BULK_QUEUED;
      peer.bulk.setBusy(t - peer.mediaAt < 1000);
      const wait = peer.bulk.pump(t, behind ? 0 : BULK_PACKETS);
      // (nothing tells when the socket has sent what waits in it: looked at again soon)
      if (wait >= 0) peer.bulkTimer = setTimeout(() => this.pumpBulk(peer), behind ? Math.max(wait, 4) : wait);
      this.tellBulk(peer);
    }

    /** What came, in order – one at a time, also when the page writes, or closes all of it, meanwhile. */
    tellBulk(peer) {
      if (peer.bulkTelling) return;
      peer.bulkTelling = true;
      try {
        while (peer.bulk && peer.bulkIn.length) {
          const { stream, bytes } = peer.bulkIn.shift();
          this.emit('bulk', peer.id, stream, bytes);
        }
        if (peer.bulk && peer.bulkBroken) {
          this.dropBulk(peer);
          this.emit('bulk-broken', peer.id);
        } else if (peer.bulk && peer.bulkBelow && peer.bulk.waiting() < peer.bulkBelow) {
          peer.bulkBelow = 0;
          this.emit('bulk-room', peer.id);
        }
      } finally {
        peer.bulkTelling = false;
      }
    }

    /* ---- timers */

    tick() {
      const t = now();
      for (const peer of this.peers.values()) {
        if (peer.state === 'connecting' && peer.ready && peer.sendKey && t >= peer.nextProbe && t < peer.probeUntil) {
          peer.nextProbe = t + 100;
          const id = randomBytes(8);
          peer.probes.set(hex(id), t);
          if (peer.probes.size > 200) peer.probes.clear();
          peer.send(T.PROBE, id);
        }
        if (peer.state !== 'connected') continue;
        if (t - peer.lastRecv > 6000) {
          peer.path = null;
          this.setState(peer, 'lost');
          continue;
        }
        if (this.role === 'viewer') {
          if (t - (peer.lastPing || 0) >= 500) {
            peer.lastPing = t;
            const ping = new Uint8Array(8);
            new DataView(ping.buffer).setFloat64(0, t);
            peer.send(T.PING, ping);
          }
          if (t - (peer.lastReport || 0) >= 1000) this.report(peer, t);
        }
      }
    }

    report(peer, t) {
      const s = peer.stats;
      const prev = peer.prevStats || { packets: 0, bytes: 0, frames: 0, skips: 0, at: t - 1000 };
      const out = {
        loss: 0,
        kbps: Math.round(((s.bytes - prev.bytes) * 8) / Math.max(1, t - prev.at)),
        fps: Math.round(((s.frames - prev.frames) * 1000) / Math.max(1, t - prev.at)),
        skips: s.skips - prev.skips,
        rtt: peer.clock.rtt != null ? Math.round(peer.clock.rtt * 10) / 10 : null,
        path: 'tcp',
      };
      peer.prevStats = { ...s, at: t };
      peer.lastReport = t;
      peer.send(T.REPORT, new TextEncoder().encode(JSON.stringify(out)));
      this.emit('stats', peer.id, out);
    }
  }

  /* ------------------------------------------------ the page's side (as preload.js `direct`) */

  function create({ tcpUrl }) {
    let ep = null;
    let onEvent = () => {};
    let onMedia = () => {};
    const emit = (name, ...args) => {
      if (name === 'media') onMedia(...args);
      else onEvent(name, ...args);
    };
    const open = (role) => {
      if (ep?.role === role) return ep;
      ep?.close();
      ep = new Endpoint({ role, tcpUrl, emit });
      return ep;
    };
    return {
      web: true,
      add: (role, id, info) => open(role).addPeer(String(id), info).catch((err) => ({ error: err.message })),
      connect: (id, answer) => { ep?.connectPeer(String(id), answer || {}); },
      remove: (id) => ep?.removePeer(String(id)),
      send: (meta, data) => ep?.sendMedia(meta, data),
      keyframe: () => ep?.requestKeyframe(ep.peers.get('host')),
      // remote control (viewer → sharer): the input packet's body (remote-control.js), sent at once – nothing
      // of ours waits in front of it; and the asks (JSON, 512 bytes at most)
      sendInput: (body) => {
        const peer = ep?.role === 'viewer' ? ep.peers.get('host') : null;
        if (!peer || peer.state !== 'connected' || !(body instanceof Uint8Array) || body.length > 1100) return false;
        peer.mediaAt = now();
        peer.send(T.INPUT, body);
        return true;
      },
      sendControl: (msg) => {
        const peer = ep?.role === 'viewer' ? ep.peers.get('host') : null;
        const body = new TextEncoder().encode(JSON.stringify(msg));
        if (!peer || peer.state !== 'connected' || body.length > 512) return false;
        peer.send(T.CTRL, body);
        return true;
      },
      /** The sharer to one of its viewers (JSON, 512 bytes at most; one that got lost is not sent again). */
      tell: (id, msg) => {
        const peer = ep?.role === 'host' ? ep.peers.get(String(id)) : null;
        const body = new TextEncoder().encode(JSON.stringify(msg));
        if (!peer || peer.state !== 'connected' || body.length > 512) return false;
        peer.send(T.CTRL, body);
        return true;
      },
      // what must arrive whole: a channel beside the picture (bulk.js), both ways, once both ends have opened it. Events:
      // bulk(id, stream, bytes) – a record, whole and in order; bulk-room(id) – see askBulkRoom; bulk-broken(id) – the
      // other end does not keep to the rules: the channel is gone. It ends with the connection.
      openBulk: (id) => ep?.openBulk(String(id)) ?? false,
      closeBulk: (id) => ep?.closeBulk(String(id)),
      writeBulk: (id, stream, bytes) => ep?.writeBulk(String(id), stream, bytes) ?? false,
      bulkWaiting: (id) => ep?.peers.get(String(id))?.bulk?.waiting() ?? 0,
      askBulkRoom: (id, below) => ep?.askBulkRoom(String(id), below),
      releaseBulk: (id, n) => ep?.releaseBulk(String(id), n),
      bulkStats: (id) => ep?.peers.get(String(id))?.bulk?.stats ?? null,
      bitrate: (bps) => { if (ep) ep.bps = Number.isFinite(Number(bps)) ? Math.max(0, Math.min(3e9, Number(bps))) : 0; },
      stop: () => {
        ep?.close();
        ep = null;
      },
      onEvent: (cb) => { onEvent = cb; },
      onMedia: (cb) => { onMedia = cb; },
    };
  }

  window.ScreenShareWebDirect = { supported, create };
})();
