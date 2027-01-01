// Zeylu – static site + WebSocket signaling + the direct mode's relay.
//
// No WebRTC: the picture and the sound go with our own protocol ("direct mode", see
// direct-relay.js), encrypted end to end. The apps send to each other directly over UDP – the
// server's UDP port tells them their public address and relays if needed (or the TURN server);
// browsers send through the /direct WebSocket, which the server passes on.

import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto'; // (the system's random numbers – the rest is ours: own-crypto.js)
import { fileURLToPath } from 'node:url';
import { WebSocketServer } from 'ws';
import { createRelay, TCP_MESSAGE_MAX } from './direct-relay.js';
import * as own from './own-crypto.js';
import { openRoomStore, INVITE_LIMITS } from './room-store.js';
import { openAccountStore, ACCOUNT_LIMITS } from './account-store.js';
import { verifyRegistration, verifyAssertion, PASSKEY } from './webauthn.js';

const PUBLIC_DIR = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', 'public');
const STATIC_FILES = {
  '/': ['index.html', 'text/html; charset=utf-8'],
  '/index.html': ['index.html', 'text/html; charset=utf-8'],
  '/app.js': ['app.js', 'text/javascript; charset=utf-8'],
  '/account.js': ['account.js', 'text/javascript; charset=utf-8'], // the account: sign-in, passkeys, My Computers
  '/pixel-worker.js': ['pixel-worker.js', 'text/javascript; charset=utf-8'],
  '/pixel-lossless.js': ['pixel-lossless.js', 'text/javascript; charset=utf-8'],
  '/zeylu.svg': ['zeylu.svg', 'image/svg+xml'],
  '/favicon.svg': ['favicon.svg', 'image/svg+xml'],
  '/style.css': ['style.css', 'text/css; charset=utf-8'],
  '/direct-audio.js': ['direct-audio.js', 'text/javascript; charset=utf-8'], // direct mode: audio playback worklet
  '/direct-web.js': ['direct-web.js', 'text/javascript; charset=utf-8'], // direct mode in the browser (WebSocket)
  '/bulk.js': ['bulk.js', 'text/javascript; charset=utf-8'], // ... the sure channel beside the picture
  '/power-words.js': ['power-words.js', 'text/javascript; charset=utf-8'], // another computer's start and BIOS, in words
  '/power.js': ['power.js', 'text/javascript; charset=utf-8'], // … asked for, and followed
  '/exchange.js': ['exchange.js', 'text/javascript; charset=utf-8'], // ... who gets what comes on the sure channel; a connection for nothing else
  '/power-view.js': ['power-view.js', 'text/javascript; charset=utf-8'], // „Indítás és BIOS”: the box over the page
  '/sound-state.js': ['sound-state.js', 'text/javascript; charset=utf-8'], // where the sound is on its way, in words
  '/capture-audio.js': ['capture-audio.js', 'text/javascript; charset=utf-8'], // sharing sound without MediaStreamTrackProcessor
  '/room-key.js': ['room-key.js', 'text/javascript; charset=utf-8'], // the room's own key in the link (end to end)
  '/remote-control.js': ['remote-control.js', 'text/javascript; charset=utf-8'], // remote control: device key, pairing, input
  '/touch-control.js': ['touch-control.js', 'text/javascript; charset=utf-8'], // ... with fingers: a phone as mouse and keyboard
  // our C/C++ code as WebAssembly: X25519, an Opus decoder (native/web)
  '/ss-web.js': ['ss-web.js', 'text/javascript; charset=utf-8'],
  '/ss-web.wasm': ['ss-web.wasm', 'application/wasm'],
  // home-screen app (iPhone / iPad / Android)
  '/manifest.webmanifest': ['manifest.webmanifest', 'application/manifest+json; charset=utf-8'],
  '/apple-touch-icon.png': ['apple-touch-icon.png', 'image/png'],
  '/apple-touch-icon-precomposed.png': ['apple-touch-icon.png', 'image/png'],
  '/icon-192.png': ['icon-192.png', 'image/png'],
  '/icon-512.png': ['icon-512.png', 'image/png'],
  '/icon-maskable-512.png': ['icon-maskable-512.png', 'image/png'],
};

const CODE_ALPHABET = 'abcdefghjkmnpqrstuvwxyz23456789';
const ROOM_CODE = 6; // letters in a room's code …
const PASS_CODE = 10; // … in a temporary invitation's own code: longer (it opens the room by itself), never mistaken for one
const LINK_KEY = 26; // … and in the room's key, which a link carries after the code (it is not for the server)
// what the two ends may tell each other (no WebRTC offers / answers / ICE candidates any more): the media
// profiles – the picture's codec and the sound's format. A viewer lists the ones it can play (an older one
// gives only one), the sharer picks one for each viewer's session, and the offer and the answer must say it.
const HEVC_PROFILE = 'hevc-flac-f32-v1'; // H.265 (the default)
const HEVC_OPUS_PROFILE = 'hevc-opus-v1'; // H.265 with Opus sound (lossy, low delay: the apps' gaming sessions)
const SLP1_PROFILE = 'slp1-flac-f32-v1'; // lossless (the sharer's choice)
const MAX_PROFILES = 4;
function codecFor(profile) {
  if (profile === HEVC_PROFILE || profile === HEVC_OPUS_PROFILE) return 'HEVC';
  if (profile === SLP1_PROFILE) return 'SLP1';
  return typeof profile === 'string' && /^slp2-flac-f32-v1-[0-9a-f]{76}$/.test(profile) ? 'SLP2' : null;
}
function strictMedia(data, profile) {
  return typeof profile === 'string' && typeof data.codec === 'string' && data.profile === profile && data.codec === codecFor(profile);
}
/** Whether a viewer can play this profile: one it listed, or its only one (an older viewer lists none). */
function plays(caps, profile) {
  return Boolean(codecFor(profile)) && (caps?.profile === profile || (Array.isArray(caps?.profiles) && caps.profiles.includes(profile)));
}
const HOST_SIGNALS = new Set(['stats', 'direct-offer', 'unsupported']);
const VIEWER_SIGNALS = new Set(['recall', 'stats', 'direct-answer', 'direct-fail']);
// What a room is for (the sharer says when it opens or takes it back). Watching rooms (screen, cinema): anyone
// with the code or link watches, and no remote control exists there. Control rooms (remote, gaming): only devices
// that say which device they are come in at all (the sharer then checks each one's proof – paired devices only),
// and only there do the pairing messages pass.
const KINDS = new Set(['screen', 'cinema', 'remote', 'gaming']);
const CONTROL_KINDS = new Set(['remote', 'gaming']);
const HOST_PAIR_SIGNALS = new Set(['pair-ok', 'pair-no']);
const VIEWER_PAIR_SIGNALS = new Set(['pair-request']);
const DEVICE_KEY = /^[A-Za-z0-9+/]{43}=$/; // an X25519 public key, base64

const LIMITS = {
  rooms: 100,
  viewersPerRoom: 20,
  hostGraceMs: 10 * 60 * 1000, // the room waits this long for its sharer (a reload, a restart, the computer's) – the apps go back into it
  authFailures: 10, // wrong passwords per IP …
  authWindowMs: 15 * 60 * 1000, // … per 15 minutes
  joins: 30, // join attempts per IP …
  joinWindowMs: 60 * 1000, // … per minute
  registrations: 5, // new accounts per IP …
  registerWindowMs: 60 * 60 * 1000, // … per hour
  hostBurst: 600, // messages a host may send in a burst (every viewer's connection set up at once)
  hostPerSec: 120,
  viewerBurst: 100, // everyone else (viewers, sockets that have not joined yet)
  viewerPerSec: 20,
  maxPayload: 64 * 1024,
  maxSignal: 32 * 1024, // one signal (keys, addresses, statistics)
  maxBuffered: 1 << 20, // skip sending to a socket that does not keep up
  pings: 20, // WebSocket pings a connection may send … (each is answered: limitPings)
  pingWindowMs: 10 * 1000, // … per 10 seconds
  turnTtlSec: 24 * 3600,
  // the room's chat
  chatText: 500, // characters in a message
  chatName: 24, // characters in a name
  chatHistory: 50, // messages a room keeps for those who come later
  chatBurst: 5, // messages one person may send at once …
  chatPerSec: 1, // … and then this many a second
  // temporary invitations (watching rooms only): how long one may live
  // an invitation lasts 5 min, 15 min, 30 min, 1 hour or 24 hours (the apps' choices), any other number of
  // seconds from 5 minutes to 7 days, or (ttl 0) until its sharer ends the session
  inviteTtlMin: 300,
  inviteTtlMax: 7 * 24 * 3600,
  inviteTtlDefault: 3600,
};

// Every WebSocket ping is answered (ws does it; the Mac app's WebSocket learns from that answer that it
// is open). One that keeps pinging without ever reading the answers would have the server hold them
// without end – a stranger, before any proof or password: a gigabyte within seconds. A few pings are
// plenty; a connection that sends more is closed.
function limitPings(ws) {
  let since = 0;
  let count = 0;
  ws.on('ping', () => {
    const now = Date.now();
    if (now - since > LIMITS.pingWindowMs) {
      since = now;
      count = 0;
    }
    if (++count > LIMITS.pings) ws.terminate();
  });
}

export function loadConfig(env = process.env) {
  return {
    port: Number(env.PORT) || 8080,
    host: env.HOST || undefined,
    // only signed-in accounts open rooms and watch them; without one, a temporary invitation is the way in
    requireAccount: /^(1|true|yes)$/i.test(env.REQUIRE_ACCOUNT || ''),
    // who may make an account there: anyone, or (closed) nobody new
    registration: env.REGISTRATION === 'closed' ? 'closed' : 'open',
    // the sharing password from before the accounts: with REQUIRE_ACCOUNT only older apps still send it
    hostPassword: env.HOST_PASSWORD || '',
    turnSecret: env.TURN_SECRET || '',
    turnHost: env.TURN_HOST || env.DOMAIN || '',
    turnPort: Number(env.TURN_PORT) || 3478,
    trustProxy: /^(1|true|yes)$/i.test(env.TRUST_PROXY || ''),
    // direct mode (app ↔ app): UDP port for address discovery and relaying; 0 = off
    directPort: Number(env.DIRECT_PORT) || 0,
    // where registered rooms are kept (and the key that signs rooms' tokens, if ROOM_SECRET is not set)
    dataDir: env.DATA_DIR || '',
    roomSecret: env.ROOM_SECRET || '',
  };
}

/* ------------------------------------------------------------ helpers */

const passwordMatches = (given, expected) => own.equal(own.sha256(String(given)), own.sha256(String(expected)));

// A room's entry password: kept only as a slow salted hash (scrypt).
function hashAccess(password) {
  const salt = crypto.randomBytes(16);
  return { salt: salt.toString('base64'), hash: own.scrypt(password, salt).toString('base64') };
}

function accessMatches(password, access) {
  if (typeof password !== 'string' || !password || password.length > 128) return false;
  try {
    const want = Buffer.from(access.hash, 'base64');
    return own.equal(own.scrypt(password, Buffer.from(access.salt, 'base64')), want);
  } catch {
    return false;
  }
}

function randomCode(n = ROOM_CODE) {
  const bytes = crypto.randomBytes(n);
  return Array.from(bytes, (b) => CODE_ALPHABET[b % CODE_ALPHABET.length]).join('');
}

/** Sliding-window counter per key (IP). */
class RateLimiter {
  constructor(max, windowMs) {
    this.max = max;
    this.windowMs = windowMs;
    this.hits = new Map();
  }
  count(key, now = Date.now()) {
    const list = (this.hits.get(key) || []).filter((t) => now - t < this.windowMs);
    this.hits.set(key, list);
    return list.length;
  }
  limited(key) {
    return this.count(key) >= this.max;
  }
  hit(key) {
    this.count(key);
    this.hits.get(key).push(Date.now());
  }
  sweep() {
    const now = Date.now();
    for (const [key, list] of this.hits) {
      if (!list.some((t) => now - t < this.windowMs)) this.hits.delete(key);
    }
  }
}

// TURN REST API style short-lived credentials (coturn --use-auth-secret).
// A unique name per client keeps coturn's per-user allocation quota per client.
export function turnCredentials(secret, ttlSec = LIMITS.turnTtlSec, now = Date.now(), name = crypto.randomBytes(6).toString('hex')) {
  const username = `${Math.floor(now / 1000) + ttlSec}:${name}`;
  const credential = own.hmacSha1(secret, username).toString('base64');
  return { username, credential };
}

function iceServers(config) {
  const list = [];
  if (config.turnSecret && config.turnHost) {
    const { username, credential } = turnCredentials(config.turnSecret);
    const hostPort = `${config.turnHost}:${config.turnPort}`;
    list.push({ urls: [`stun:${hostPort}`] });
    list.push({ urls: [`turn:${hostPort}?transport=udp`, `turn:${hostPort}?transport=tcp`], username, credential });
    list.push({ urls: ['stun:stun.l.google.com:19302'] });
  } else {
    list.push({ urls: ['stun:stun.l.google.com:19302', 'stun:stun.cloudflare.com:3478'] });
  }
  return list;
}

function clientIp(req, trustProxy) {
  if (trustProxy) {
    const xff = String(req.headers['x-forwarded-for'] || '')
      .split(',')
      .map((s) => s.trim())
      .filter(Boolean);
    if (xff.length) return xff[xff.length - 1];
  }
  return req.socket.remoteAddress || 'unknown';
}

/** What people type (a chat message, a name): no control characters or bidi overrides (text that
 *  turns itself around), single spaces, at most `max` characters. */
export function cleanText(value, max) {
  if (typeof value !== 'string') return '';
  const s = value.normalize('NFC').replace(/[\p{Cc}\u200E\u200F\u202A-\u202E\u2066-\u2069]/gu, ' ').replace(/\s+/g, ' ').trim();
  return [...s].slice(0, max).join('').trim();
}

function sanitizeCaps(caps) {
  if (!caps || typeof caps !== 'object') return null;
  const out = {};
  if (codecFor(caps.profile)) out.profile = caps.profile;
  if (Array.isArray(caps.profiles)) {
    const list = [...new Set(caps.profiles.filter((p) => codecFor(p)))].slice(0, MAX_PROFILES);
    if (list.length) out.profiles = list;
  }
  if (caps.surround === true) out.surround = true; // 5.1/7.1 speakers
  if (caps.direct === true) out.direct = true; // speaks our protocol: an app, or a browser with WebCodecs
  return out;
}

/* ------------------------------------------------------------ static files */

function securityHeaders(req) {
  const host = String(req.headers.host || '').replace(/[^a-zA-Z0-9.:[\]-]/g, '');
  return {
    'Content-Security-Policy': [
      "default-src 'self'",
      "script-src 'self' 'wasm-unsafe-eval'", // our WebAssembly (ss-web.wasm)
      "style-src 'self'",
      "img-src 'self' data:",
      `connect-src 'self' wss://${host} ws://${host}`,
      "media-src 'self' blob:",
      "base-uri 'none'",
      "form-action 'self'",
      "frame-ancestors 'none'",
    ].join('; '),
    'X-Content-Type-Options': 'nosniff',
    'Referrer-Policy': 'no-referrer',
    'X-Frame-Options': 'DENY',
    // microphone: an audio input can be the shared sound source (e.g. BlackHole on a Mac)
    'Permissions-Policy': 'display-capture=(self), microphone=(self), camera=(), geolocation=()',
  };
}

// The few page files are small: keep them in memory, re-read only when they change on disk.
const fileCache = new Map();
function loadFile(name) {
  const file = path.join(PUBLIC_DIR, name);
  const stat = fs.statSync(file);
  const cached = fileCache.get(name);
  if (cached && cached.mtimeMs === stat.mtimeMs && cached.size === stat.size) return cached;
  const body = fs.readFileSync(file);
  const entry = {
    body,
    mtimeMs: stat.mtimeMs,
    size: stat.size,
    etag: `"${own.sha1(body).toString('base64url').slice(0, 16)}"`,
  };
  fileCache.set(name, entry);
  return entry;
}

function serveStatic(req, res) {
  try {
    handleStatic(req, res);
  } catch (err) {
    console.error('[screenshare] request error', err);
    if (!res.headersSent) res.writeHead(500, { 'Content-Type': 'text/plain' });
    res.end();
  }
}

function handleStatic(req, res) {
  let url;
  try {
    url = new URL(req.url, 'http://x');
  } catch {
    res.writeHead(400, { 'Content-Type': 'text/plain' });
    res.end('Bad request');
    return;
  }
  if (url.pathname === '/healthz') {
    res.writeHead(200, { 'Content-Type': 'text/plain', 'Cache-Control': 'no-store' });
    res.end('ok');
    return;
  }
  const entry = STATIC_FILES[url.pathname];
  if (!entry || (req.method !== 'GET' && req.method !== 'HEAD')) {
    res.writeHead(entry ? 405 : 404, { 'Content-Type': 'text/plain; charset=utf-8', ...securityHeaders(req) });
    res.end(entry ? 'Method not allowed' : 'Nincs ilyen oldal');
    return;
  }
  const file = loadFile(entry[0]);
  const headers = { 'Content-Type': entry[1], 'Cache-Control': 'no-cache', ETag: file.etag, ...securityHeaders(req) };
  if (req.headers['if-none-match'] === file.etag) {
    res.writeHead(304, headers);
    res.end();
    return;
  }
  res.writeHead(200, { ...headers, 'Content-Length': file.body.length });
  res.end(req.method === 'HEAD' ? undefined : file.body);
}

/* ------------------------------------------------------------ invitations */

// A temporary invitation lets someone watch a watching room (screen, cinema) – never more: guests get
// no remote control (control rooms take devices only, and refuse invitations outright), and the server
// gives them no other message the room's viewers do not have. Its token travels only in the link the
// sharer hands out; the server keeps the token's SHA-256 and checks expiry, uses, its own viewer limit
// and its own optional password. Revoking it (or its expiry) closes the guests who came in with it.
const inviteHash = (token) => own.sha256(`invite|${token}`).toString('base64');
const INVITE_TOKEN = /^[A-Za-z0-9_-]{22}$/; // 16 random bytes, base64url
const GUEST_TOKEN = /^[A-Za-z0-9_-]{22}$/;
const INVITE_CODE = new RegExp(`^[${CODE_ALPHABET}]{${PASS_CODE}}$`);

function inviteInfo(inv, room) {
  let guests = 0;
  for (const v of room.viewers.values()) if (v.invite === inv.id) guests++;
  return { id: inv.id, expires: inv.expires, session: inv.expires === null, uses: inv.uses, viewers: inv.viewers,
    access: Boolean(inv.access), numeric: Boolean(inv.numeric), short: Boolean(inv.pass), label: inv.label, watching: guests,
    admitted: inv.uses === null ? null : inv.guests.size };
}

/* ------------------------------------------------------------ accounts: helpers */

// An account's sign-in token: 32 random bytes; the server keeps only its SHA-256.
const sessionHash = (token) => own.sha256(`account|${token}`).toString('base64');
// a device's proof of its own key at a sign-in (the apps' proof between two devices, native/core/engine.cpp: device)
export const deviceProof = (secret, hello, id) => own.hmacSha256(secret, `ss-device-v1|account|${hello}|${id}`).subarray(0, 16).toString('base64');
const SESSION_TOKEN = /^[A-Za-z0-9_-]{43}$/;
const B32 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';

function base32(bytes) {
  let bits = 0;
  let value = 0;
  let out = '';
  for (const b of bytes) {
    value = ((value << 8) | b) & 0xffff;
    bits += 8;
    while (bits >= 5) {
      out += B32[(value >>> (bits - 5)) & 31];
      bits -= 5;
    }
  }
  if (bits > 0) out += B32[(value << (5 - bits)) & 31];
  return out;
}

function unbase32(text) {
  const out = [];
  let bits = 0;
  let value = 0;
  for (const ch of text) {
    value = ((value << 5) | B32.indexOf(ch)) & 0xffff;
    bits += 5;
    if (bits >= 8) {
      out.push((value >>> (bits - 8)) & 255);
      bits -= 8;
    }
  }
  return Buffer.from(out);
}

/** An authenticator app's code (RFC 6238: HMAC-SHA1, 30-second steps, 6 digits) for one step. */
export function totpCode(secret, step) {
  const msg = Buffer.alloc(8);
  msg.writeBigUInt64BE(BigInt(step));
  const h = own.hmacSha1(unbase32(secret), msg);
  const o = h[19] & 15;
  return String((h.readUInt32BE(o) & 0x7fffffff) % 1e6).padStart(6, '0');
}

/** The step a code is good for (the one before, now or the next: clocks drift), above `last` (a code
 *  works once); 0 when it is none. */
function totpCheck(secret, code, last) {
  if (typeof code !== 'string' || !/^[0-9]{6}$/.test(code)) return 0;
  const now = Math.floor(Date.now() / 30000);
  let good = 0;
  for (const step of [now - 1, now, now + 1])
    if (step > last && own.equal(Buffer.from(totpCode(secret, step)), Buffer.from(code))) good = step;
  return good;
}

/* ------------------------------------------------------------ signaling */

export function createApp(config = loadConfig()) {
  const rooms = new Map();
  let closing = false;
  const store = openRoomStore(config, LIMITS.rooms, LIMITS.viewersPerRoom);
  let dirty = false;
  const newRoom = (code, nonce = crypto.randomBytes(16).toString('hex')) => ({
    code, nonce, token: store.token(code, nonce),
    pending: false, // a restored temporary room waits for its host before accepting viewers
    host: null,
    viewers: new Map(),
    live: false,
    awayTimer: null,
    chat: [], // the last messages: {id, from: 'host' or a viewer's id, name, text, at}
    chatSeq: 0,
    viewerSeq: 0, // for the names of those who give none: Néző 1, Néző 2, …
    permanent: false, // kept on disk: it is there after a restart too, it does not close when its sharer is away
    access: null, // the entry password's hash (see hashAccess): viewers come in only with it
    kind: 'screen', // see KINDS
    invites: new Map(), // id → temporary invitation (see invitations)
    inviteOnly: false, // only invited guests come in (the code alone, or the code and password, do not)
    owner: null, // the account that opened it (it is in its list): in a control room only its signed-in devices come in
    epoch: 0, // how many times everyone was sent out (see dismissViewers)
  });

  for (const record of store.records) {
    const room = { ...newRoom(record.code, record.nonce), ...record, pending: !record.permanent, invites: new Map() };
    rooms.set(room.code, room);
    if (!CONTROL_KINDS.has(room.kind)) {
      for (const inv of record.invites) {
        if (inv.expires <= Date.now()) {
          dirty = true; // (gone from the file at the next save)
          continue;
        }
        room.invites.set(inv.id, { ...inv, guests: new Set(inv.guests), timer: null, fails: 0 });
      }
    } else if (record.invites.length) dirty = true;
    for (const inv of room.invites.values()) scheduleExpiry(room, inv);
    if (room.pending) waitForHost(room);
  }

  const roomRecord = (room, changes = {}) => ({
    code: room.code, nonce: room.nonce, permanent: room.permanent, access: room.access, kind: room.kind,
    invites: room.invites, inviteOnly: room.inviteOnly, owner: room.owner, epoch: room.epoch, ...changes,
  });

  // Save the rooms as they would be with `room` changed (nothing changes in memory unless that worked).
  function persistWith(room, changes) {
    const next = new Map(rooms);
    next.set(room.code, roomRecord(room, changes));
    return persist(next.values());
  }

  function scheduleExpiry(room, inv) {
    clearTimeout(inv.timer);
    if (inv.expires === null) return; // until the sharer ends the session (see leave)
    inv.timer = setTimeout(() => {
      if (rooms.get(room.code) !== room || room.invites.get(inv.id) !== inv) return;
      dropInvite(room, inv, 'expired', true);
    }, Math.max(0, inv.expires - Date.now()));
    inv.timer.unref();
  }

  // Revocation and expiry act in memory at once, even when the file cannot be written (it is retried).
  function dropInvite(room, inv, reason, force = false) {
    const invites = new Map(room.invites);
    invites.delete(inv.id);
    if (!persistWith(room, { invites })) {
      if (!force) return false;
      dirty = true;
    }
    clearTimeout(inv.timer);
    room.invites.delete(inv.id);
    for (const v of [...room.viewers.values()]) {
      if (v.invite !== inv.id) continue;
      leave(v);
      send(v, { t: 'closed', reason });
    }
    sendInvites(room);
    return true;
  }

  function sendInvites(room) {
    if (room.host) send(room.host, { t: 'invites', list: [...room.invites.values()].map((i) => inviteInfo(i, room)), only: room.inviteOnly });
  }

  // Stage a complete snapshot. Publish changes to live sessions only after the
  // atomic rename succeeds, including when changing or removing a password.
  function persist(snapshot) {
    try {
      store.save(snapshot);
      dirty = false;
      return true;
    } catch (err) {
      console.warn('[screenshare] A szobák mentése sikertelen.', err.code || err.message);
      return false;
    }
  }

  function registerHost(conn, room, msg) {
    const permanent = typeof msg.permanent === 'boolean' ? msg.permanent : room.permanent;
    let access = room.access;
    if (typeof msg.access === 'string') {
      const pw = msg.access.slice(0, 128);
      if (!pw) access = null;
      else if (!access || !accessMatches(pw, access)) access = hashAccess(pw);
    }
    const kind = KINDS.has(msg.kind) ? msg.kind : room.kind || 'screen';
    // an account shares for itself (a room keeps the owner it has: its token was given back)
    const owner = room.owner || (signedIn(conn) ? conn.account : null);
    if (!rooms.has(room.code) || permanent !== room.permanent || access !== room.access || kind !== room.kind || owner !== room.owner) {
      // a room that becomes a control room gives up its invitations (guests only ever watch)
      const control = CONTROL_KINDS.has(kind);
      const changes = { permanent, access, kind, owner, ...(control ? { invites: new Map(), inviteOnly: false } : {}) };
      if (!persistWith(room, changes)) return send(conn, { t: 'error', code: 'storage' });
      room.permanent = permanent;
      room.access = access;
      room.owner = owner;
      if (kind !== room.kind) {
        room.kind = kind;
        if (control) {
          for (const inv of room.invites.values()) clearTimeout(inv.timer);
          room.invites.clear();
          room.inviteOnly = false;
          // those in it without a device key go (they came in to watch), and those not of its account
          for (const v of [...room.viewers.values()]) {
            if (v.device && (!room.owner || v.account === room.owner)) continue;
            leave(v);
            send(v, { t: 'closed', reason: 'kind' });
          }
        }
      }
      rooms.set(room.code, room);
    }
    if (conn.room && (conn.room !== room || conn.role !== 'host')) leave(conn);
    conn.name = cleanText(msg.name, LIMITS.chatName) || room.host?.name || 'Megosztó';
    room.pending = false;
    attachHost(conn, room);
  }

  // direct mode sessions; the UDP port only when DIRECT_PORT is set (the TCP fallback always works)
  const relay = createRelay({ port: config.directPort, host: config.host });
  const relayReady = config.directPort ? relay.listen().catch((err) => {
    console.error(`[screenshare] direct mode UDP port ${config.directPort} unavailable: ${err.message}`);
    return null;
  }) : Promise.resolve(null);
  const authLimiter = new RateLimiter(LIMITS.authFailures, LIMITS.authWindowMs);
  const joinLimiter = new RateLimiter(LIMITS.joins, LIMITS.joinWindowMs);
  const registerLimiter = new RateLimiter(LIMITS.registrations, LIMITS.registerWindowMs);
  let nextId = 1;

  /* ---------------------------------------------------------- accounts and their computers */
  // An account signs in on any connection (account-register, account-login, account-resume) before it hosts or
  // joins. A computer of the account (its own X25519 key: the same key it pairs with) says so with `computer`;
  // a room it then hosts belongs to the account (`owner`): a control room of an account lets in only that
  // account's signed-in devices. The account's devices see its computers in `computers`: online or not, the room
  // each is in, and what it says of itself (`computer-state`); and in `rooms` the rooms the account opened.
  //
  // After a sign-in the app says which device it is on, and proves that device's own key (`account-device`). The sharer
  // lets in a device it is paired with – or, where its owner chose so, one the account has approved: the device made
  // the account, it signed in with more than a password (a passkey, or an authenticator code), or an approved one said
  // yes to it. Whoever knows the password alone gets no further than an unapproved device: on an account that has an
  // approved one, only such a one adds a passkey or an authenticator, says yes to others, or takes an approval away.
  // To the sharer this list is the server's word; that the device holds its key is proven to it once more, in the
  // connection itself.
  const accountStore = openAccountStore(config);
  const accounts = new Map(accountStore.accounts.map((a) => [a.user, a]));
  const accountConns = new Map(); // user → Set of connections signed in to it
  const signedIn = (conn) => Boolean(conn.account && accounts.has(conn.account));
  const DAY = 24 * 3600 * 1000;
  if (!accountStore.persistent) console.warn('[screenshare] DATA_DIR nincs beállítva – a fiókok csak a szerver futásáig élnek.');

  // Change one account: the whole set is written first; memory changes only when that worked.
  function commitAccount(user, account) {
    const next = new Map(accounts);
    if (account) next.set(user, account);
    else next.delete(user);
    try {
      accountStore.save(next.values());
    } catch (err) {
      console.warn('[screenshare] A fiókok mentése sikertelen.', err.code || err.message);
      return false;
    }
    if (account) accounts.set(user, account);
    else accounts.delete(user);
    return true;
  }

  function computerList(a) {
    const conns = [...(accountConns.get(a.user) || [])];
    return a.computers.map((c) => {
      // (an app can be the computer on more than one connection – its sign-in and the session it shares)
      const agents = conns.filter((x) => x.computer === c.id);
      // … and share in more than one room: its always-available one (first), and what its user shares beside it
      const rooms = agents.map((x) => (x.role === 'host' && x.room?.host === x ? { code: x.room.code, kind: x.room.kind } : null)).filter(Boolean)
        .sort((x, y) => CONTROL_KINDS.has(y.kind) - CONTROL_KINDS.has(x.kind) || (x.code < y.code ? -1 : 1));
      const told = agents.map((x) => x.computerState).filter(Boolean);
      // (room, kind: the first of them – what the apps before `rooms` know. An approved computer: its own sign-in is)
      return { id: c.id, name: c.name, os: c.os, added: c.added, online: agents.length > 0, room: rooms[0]?.code || null, kind: rooms[0]?.kind || null, rooms,
        approved: approved(a, c.id), always: told.some((x) => x.always), own: told.some((x) => x.own), locked: told.some((x) => x.locked),
        busy: told.map((x) => x.busy).find(Boolean) || '', needs: told.map((x) => x.needs).find(Boolean) || '' };
    });
  }

  // The rooms the account opened: those shared now, and the permanent ones waiting. (A computer's own background
  // connection is no room to show: that is the computer itself.)
  function roomList(user) {
    return [...rooms.values()].filter((r) => r.owner === user && !CONTROL_KINDS.has(r.kind) && (r.host || r.permanent))
      .map((r) => ({ code: r.code, kind: r.kind, permanent: r.permanent, sharing: Boolean(r.host), live: Boolean(r.host && r.live), computer: r.host?.computer || null }))
      .sort((x, y) => y.sharing - x.sharing || (x.code < y.code ? -1 : 1));
  }

  function sendComputers(user) {
    const a = user && accounts.get(user);
    if (!a) return;
    const msg = { t: 'computers', list: computerList(a), rooms: roomList(user) };
    for (const c of accountConns.get(user) || []) send(c, msg);
  }

  const approved = (a, id) => Boolean(id && a.devices.find((d) => d.id === id)?.approved);

  function sendDevices(user) {
    const a = accounts.get(user);
    if (a) for (const c of accountConns.get(user) || []) send(c, { t: 'devices', list: a.devices, device: c.deviceId });
  }

  function accountInfo(a, conn, token) {
    return { t: 'account', user: a.user, totp: Boolean(a.totp), computers: computerList(a), rooms: roomList(a.user), computer: conn.computer,
      devices: a.devices, device: conn.deviceId,
      passkeys: (a.passkeys || []).map(({ id, name, added }) => ({ id, name, added })), ...(token ? { token } : {}) };
  }

  /** The device in the message – its own key, its name and system –, if it proved that it holds the key: with the
   * secret its key and this connection's fresh one share. */
  function deviceOf(conn, d) {
    if (!conn.hello || typeof d.id !== 'string' || !DEVICE_KEY.test(d.id) || typeof d.proof !== 'string') return null;
    const secret = own.x25519(conn.hello.scalar, Buffer.from(d.id, 'base64'));
    if (!secret || !own.equal(Buffer.from(deviceProof(secret, conn.hello.pub, d.id)), Buffer.from(d.proof))) return null;
    return { id: d.id, name: cleanText(d.name, ACCOUNT_LIMITS.computerName) || 'Eszköz', os: typeof d.os === 'string' && ACCOUNT_LIMITS.os.test(d.os) ? d.os : 'web' };
  }

  // The account with this device in its list. `yes`: approved from now on (never taken back here).
  function withDevice(a, { id, name, os }, yes) {
    const now = Date.now();
    if (a.devices.some((d) => d.id === id))
      return { ...a, devices: a.devices.map((d) => (d.id === id ? { ...d, name, os, seen: now, approved: d.approved || yes } : d)) };
    let { devices } = a;
    if (devices.length >= ACCOUNT_LIMITS.devices) {
      // (one that waits for a yes gives its place; an approved one only when its owner takes it off)
      const [oldest] = devices.filter((d) => !d.approved).sort((x, y) => x.seen - y.seen);
      if (!oldest) return a;
      devices = devices.filter((d) => d !== oldest);
    }
    return { ...a, devices: [...devices, { id, name, os, added: now, seen: now, approved: yes }] };
  }

  // A new sign-in: its token (once, to this device), its hash kept; old and expired ones go.
  function newSession(a, label, device = null) {
    const token = crypto.randomBytes(32).toString('base64url');
    const now = Date.now();
    const sessions = a.sessions.filter((x) => x.expires > now).sort((x, y) => x.expires - y.expires);
    while (sessions.length >= ACCOUNT_LIMITS.sessions) sessions.shift();
    const hash = sessionHash(token);
    sessions.push({ hash, expires: now + ACCOUNT_LIMITS.sessionMs, label: cleanText(label, ACCOUNT_LIMITS.computerName), device });
    return { account: { ...a, sessions }, token, hash };
  }

  // `strong`: it proved more than a password, so the device it is on is approved (see account-device)
  function signIn(conn, user, hash, strong = false, device = null) {
    if (conn.account && conn.account !== user) signOut(conn);
    conn.account = user;
    conn.sessionHash = hash;
    conn.deviceId = device;
    conn.strong = strong;
    if (!accountConns.has(user)) accountConns.set(user, new Set());
    accountConns.get(user).add(conn);
  }

  function signOut(conn) {
    const user = conn.account;
    if (!user) return;
    // a device in a control room of this account leaves it: it came in as the account's own – and so does one
    // that watches, where only accounts (and invited guests) may
    if (conn.role === 'viewer' && conn.room) {
      const own = CONTROL_KINDS.has(conn.room.kind) && conn.room.owner === user;
      if (own || (config.requireAccount && !conn.invite)) {
        leave(conn);
        send(conn, { t: 'closed', reason: own ? 'owner' : 'account' });
      }
    }
    accountConns.get(user)?.delete(conn);
    if (!accountConns.get(user)?.size) accountConns.delete(user);
    conn.account = null;
    conn.sessionHash = null;
    conn.deviceId = null;
    conn.strong = false;
    const wasComputer = conn.computer;
    conn.computer = null;
    conn.computerState = null;
    conn.totpPending = null;
    conn.passkeyChallenge = null;
    if (wasComputer) sendComputers(user);
  }

  // (the account's sessions on this connection and others go when it is deleted or its password changes)
  function signOutAll(user, except = null, which = () => true, reason = 'signed-out') {
    for (const c of [...(accountConns.get(user) || [])]) {
      if (c === except || !which(c)) continue;
      signOut(c);
      send(c, { t: 'account', user: null, reason });
    }
  }

  // The account's password, asked for again before anything that matters: true, or the answer is sent.
  function confirmed(conn, a, password) {
    if (authLimiter.limited(conn.ip)) return void send(conn, { t: 'error', code: 'rate' });
    if (accessMatches(password, a.password)) return true;
    authLimiter.hit(conn.ip);
    send(conn, { t: 'error', code: 'account-auth' });
  }

  // What adds to who is trusted comes from an approved device – or from any, where the account has none yet.
  const trusted = (a, conn) => approved(a, conn.deviceId) || !a.devices.some((d) => d.approved);

  // The first strong proof on an account without an approved device: the one it was set up on is approved.
  const firstDevice = (a, conn) => (a.devices.some((d) => d.approved) ? a.devices
    : a.devices.map((d) => (d.id === conn.deviceId ? { ...d, approved: true } : d)));

  // The devices left when every sign-in ends: an approved one sends all the others away; one that is not leaves those
  // that are (signed out like the rest – but their approval is not its to take).
  const devicesLeft = (a, conn) => a.devices.filter((d) => d.id === conn.deviceId || (d.approved && !approved(a, conn.deviceId)));

  const validUser = (u) => typeof u === 'string' && ACCOUNT_LIMITS.user.test(u);
  const validPassword = (p) => typeof p === 'string' && p.length >= ACCOUNT_LIMITS.passwordMin && p.length <= ACCOUNT_LIMITS.passwordMax;
  // (a wrong user name costs the same scrypt as a wrong password: no telling which accounts exist)
  const DUMMY_PASSWORD = hashAccess(crypto.randomBytes(16).toString('hex'));

  const accountHandlers = {
    // this connection's fresh key, for the proof of the device's own (see deviceOf). Asked for with the sign-in, not
    // before it: a server from before the devices says nothing, and nobody waits for that.
    'device-hello'(conn) {
      if (!conn.hello) {
        const scalar = crypto.randomBytes(32);
        conn.hello = { scalar, pub: own.x25519(scalar).toString('base64') };
      }
      send(conn, { t: 'device-hello', key: conn.hello.pub });
    },

    // … and the device the sign-in is on: {id, name, os, proof}. The one that has just made the account, or signed in
    // with more than a password, is approved; a kept sign-in carried to another device makes that one a new device
    'account-device'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      const device = deviceOf(conn, msg);
      if (!device || (conn.deviceId && conn.deviceId !== device.id)) return send(conn, { t: 'error', code: 'device' });
      const known = a.devices.find((d) => d.id === device.id);
      const session = a.sessions.find((x) => x.hash === conn.sessionHash);
      // (written when something changed, and once a day)
      const changed = !known || known.name !== device.name || known.os !== device.os || Date.now() - known.seen > DAY ||
        (conn.strong && !known.approved) || session?.device !== device.id;
      if (changed) {
        const next = withDevice(a, device, conn.strong);
        const listed = next.devices.some((d) => d.id === device.id) ? device.id : null;
        const account = { ...next, sessions: next.sessions.map((x) => (x.hash === conn.sessionHash ? { ...x, device: listed } : x)) };
        if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
        conn.deviceId = listed;
      } else conn.deviceId = device.id;
      conn.strong = false;
      send(conn, accountInfo(accounts.get(a.user), conn));
      if (!changed) return;
      sendDevices(a.user);
      sendComputers(a.user); // (a computer's approval is its device's)
    },

    // a new account: where an account opens the rooms, anyone makes one (a few an hour from one address), unless
    // the owner closed it; elsewhere it takes the server's sharing password
    'account-register'(conn, msg) {
      if (config.registration === 'closed') return send(conn, { t: 'error', code: 'register-closed' });
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      if (!config.requireAccount && config.hostPassword && !passwordMatches(msg.hostPassword ?? '', config.hostPassword)) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'auth' });
      }
      const user = typeof msg.user === 'string' ? msg.user.trim().toLowerCase() : '';
      if (!validUser(user) || !validPassword(msg.password)) return send(conn, { t: 'error', code: 'account-bad' });
      if (accounts.has(user)) {
        if (config.requireAccount) authLimiter.hit(conn.ip); // (not a way to list who has an account)
        return send(conn, { t: 'error', code: 'account-exists' });
      }
      if (accounts.size >= ACCOUNT_LIMITS.accounts) return send(conn, { t: 'error', code: 'account-full' });
      if (config.requireAccount && registerLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      const { account, token, hash } = newSession({ user, password: hashAccess(msg.password), totp: null, totpLast: 0, sessions: [], computers: [], passkeys: [], devices: [] }, msg.label);
      if (!commitAccount(user, account)) return send(conn, { t: 'error', code: 'storage' });
      registerLimiter.hit(conn.ip);
      signIn(conn, user, hash, true);
      send(conn, accountInfo(account, conn, token));
    },

    'account-login'(conn, msg) {
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      const user = typeof msg.user === 'string' ? msg.user.trim().toLowerCase() : '';
      const a = validUser(user) ? accounts.get(user) : null;
      const okPassword = accessMatches(msg.password, a ? a.password : DUMMY_PASSWORD);
      if (!a || !okPassword) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'account-auth' });
      }
      let current = a;
      if (a.totp) {
        if (msg.code === undefined) return send(conn, { t: 'error', code: 'account-code' }); // (the password was right: now the code)
        const step = totpCheck(a.totp, msg.code, a.totpLast);
        if (!step) {
          authLimiter.hit(conn.ip);
          return send(conn, { t: 'error', code: 'account-code', wrong: true });
        }
        current = { ...a, totpLast: step };
      }
      const { account, token, hash } = newSession(current, msg.label);
      if (!commitAccount(user, account)) return send(conn, { t: 'error', code: 'storage' });
      signIn(conn, user, hash, Boolean(a.totp));
      send(conn, accountInfo(account, conn, token));
      sendComputers(user);
    },

    // a device signed in before (its token kept, encrypted where the platform can)
    'account-resume'(conn, msg) {
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      const token = typeof msg.token === 'string' && SESSION_TOKEN.test(msg.token) ? msg.token : null;
      const hash = token && Buffer.from(sessionHash(token), 'base64');
      const now = Date.now();
      let found = null;
      let foundHash = null;
      for (const a of accounts.values())
        for (const x of a.sessions) if (hash && x.expires > now && own.equal(Buffer.from(x.hash, 'base64'), hash)) {
          found = a;
          foundHash = x.hash;
        }
      if (!found) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'account-auth' });
      }
      // (a device in use stays signed in: another thirty days, written once a day)
      if (found.sessions.find((x) => x.hash === foundHash).expires - now < ACCOUNT_LIMITS.sessionMs - DAY) {
        const account = { ...found, sessions: found.sessions.map((x) => (x.hash === foundHash ? { ...x, expires: now + ACCOUNT_LIMITS.sessionMs } : x)) };
        if (commitAccount(found.user, account)) found = account; // (not written: it goes on as it was)
      }
      signIn(conn, found.user, foundHash);
      send(conn, accountInfo(found, conn));
    },

    'account-logout'(conn) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'account', user: null });
      // Multiple tabs can share this sign-in. Snapshot its hash before signOut clears it.
      const hash = conn.sessionHash;
      const sessions = a.sessions.filter((x) => x.hash !== hash);
      if (sessions.length !== a.sessions.length && !commitAccount(a.user, { ...a, sessions })) return send(conn, { t: 'error', code: 'storage' });
      for (const c of [...accountConns.get(a.user)]) {
        if (c.sessionHash !== hash) continue;
        signOut(c);
        send(c, { t: 'account', user: null });
      }
    },

    // the account's sign-ins everywhere end (a lost device): this one signs in again with the password
    'account-revoke-sessions'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      if (!accessMatches(msg.password, a.password)) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'account-auth' });
      }
      if (!commitAccount(a.user, { ...a, sessions: [], devices: devicesLeft(a, conn) })) return send(conn, { t: 'error', code: 'storage' });
      signOutAll(a.user);
    },

    'account-password'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      if (!accessMatches(msg.password, a.password)) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'account-auth' });
      }
      if (!validPassword(msg.newPassword)) return send(conn, { t: 'error', code: 'account-bad' });
      // every other sign-in ends (see devicesLeft); this device gets a new one
      const { account, token, hash } = newSession({ ...a, password: hashAccess(msg.newPassword), sessions: [], devices: devicesLeft(a, conn) }, msg.label, conn.deviceId);
      if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
      signOutAll(a.user, conn);
      signIn(conn, a.user, hash, false, conn.deviceId);
      send(conn, accountInfo(account, conn, token));
    },

    'account-delete'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      if (!accessMatches(msg.password, a.password)) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'account-auth' });
      }
      if (!commitAccount(a.user, null)) return send(conn, { t: 'error', code: 'storage' });
      for (const room of [...rooms.values()]) if (room.owner === a.user) deleteRoom(room, true); // (their codes with it)
      signOutAll(a.user);
    },

    // two-step sign-in with an authenticator app: a secret now (shown once), on once a code from it checks out
    'account-totp'(conn) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (a.totp) return send(conn, { t: 'error', code: 'account-bad' });
      if (!trusted(a, conn)) return send(conn, { t: 'error', code: 'device' });
      conn.totpPending = base32(crypto.randomBytes(20));
      const label = encodeURIComponent(`Zeylu:${a.user}`);
      send(conn, { t: 'account-totp', secret: conn.totpPending, uri: `otpauth://totp/${label}?secret=${conn.totpPending}&issuer=Zeylu&digits=6&period=30` });
    },

    'account-totp-on'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a || !conn.totpPending) return send(conn, { t: 'error', code: 'account' });
      if (!trusted(a, conn)) return send(conn, { t: 'error', code: 'device' });
      const step = totpCheck(conn.totpPending, msg.code, 0);
      if (!step) return send(conn, { t: 'error', code: 'account-code', wrong: true });
      // (with the password: also the first proof of who this device's user is)
      if (msg.password !== undefined && !confirmed(conn, a, msg.password)) return;
      const account = { ...a, totp: conn.totpPending, totpLast: step, devices: msg.password === undefined ? a.devices : firstDevice(a, conn) };
      if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
      conn.totpPending = null;
      send(conn, accountInfo(account, conn));
      sendDevices(a.user);
    },

    'account-totp-off'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a || !a.totp) return send(conn, { t: 'error', code: 'account' });
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      const step = totpCheck(a.totp, msg.code, a.totpLast);
      if (!step || !accessMatches(msg.password, a.password)) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: step ? 'account-auth' : 'account-code', wrong: true });
      }
      const account = { ...a, totp: null, totpLast: 0 };
      if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
      send(conn, accountInfo(account, conn));
    },

    // Passkeys (WebAuthn): only from a page this server served – its origin and host are the passkey's. A new one
    // needs the signed-in account's password again; signing in with one needs nothing else (the device checked
    // its owner: PIN, fingerprint or face), so it also stands in for the authenticator code.
    'passkey-options'(conn, msg) {
      if (!conn.origin) return send(conn, { t: 'error', code: 'passkey-origin' });
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      const challenge = crypto.randomBytes(32).toString('base64url');
      const rpId = new URL(conn.origin).hostname;
      if (msg.mode === 'register') {
        const a = conn.account && accounts.get(conn.account);
        if (!a) return send(conn, { t: 'error', code: 'account' });
        if (!accessMatches(msg.password, a.password)) {
          authLimiter.hit(conn.ip);
          return send(conn, { t: 'error', code: 'account-auth' });
        }
        if (!trusted(a, conn)) return send(conn, { t: 'error', code: 'device' });
        if (a.passkeys.length >= ACCOUNT_LIMITS.passkeys) return send(conn, { t: 'error', code: 'account-full' });
        conn.passkeyChallenge = { challenge, mode: 'register', user: a.user, expires: Date.now() + PASSKEY.challengeMs };
        // (the user handle: not the name itself – a hash of it, the same for every passkey of the account)
        const handle = own.sha256(`passkey-user|${a.user}`).subarray(0, 16).toString('base64url');
        return send(conn, { t: 'passkey-options', mode: 'register', challenge, rpId, user: { id: handle, name: a.user },
          exclude: a.passkeys.map((k) => k.id) });
      }
      if (msg.mode !== 'login') return send(conn, { t: 'error', code: 'account-bad' });
      conn.passkeyChallenge = { challenge, mode: 'login', expires: Date.now() + PASSKEY.challengeMs };
      send(conn, { t: 'passkey-options', mode: 'login', challenge, rpId });
    },

    'passkey-register'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      const pending = conn.passkeyChallenge;
      conn.passkeyChallenge = null; // (once)
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (!pending || pending.mode !== 'register' || pending.user !== a.user || pending.expires < Date.now() || !conn.origin)
        return send(conn, { t: 'error', code: 'passkey' });
      if (!trusted(a, conn)) return send(conn, { t: 'error', code: 'device' });
      const key = verifyRegistration(msg, { challenge: pending.challenge, origin: conn.origin, rpId: new URL(conn.origin).hostname });
      if (!key) return send(conn, { t: 'error', code: 'passkey' });
      for (const other of accounts.values()) if (other.passkeys.some((k) => k.id === key.id)) return send(conn, { t: 'error', code: 'passkey-exists' });
      if (a.passkeys.length >= ACCOUNT_LIMITS.passkeys) return send(conn, { t: 'error', code: 'account-full' });
      const name = cleanText(msg.name, ACCOUNT_LIMITS.computerName) || 'Passkey';
      const account = { ...a, passkeys: [...a.passkeys, { ...key, name, added: Date.now() }], devices: firstDevice(a, conn) };
      if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
      send(conn, accountInfo(account, conn));
      sendDevices(a.user);
    },

    'passkey-login'(conn, msg) {
      const pending = conn.passkeyChallenge;
      conn.passkeyChallenge = null;
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      const fail = () => {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'account-auth' });
      };
      if (!pending || pending.mode !== 'login' || pending.expires < Date.now() || !conn.origin || typeof msg.id !== 'string') return fail();
      let a = null, key = null;
      for (const x of accounts.values()) {
        const k = x.passkeys.find((p) => p.id === msg.id);
        if (k) [a, key] = [x, k];
      }
      if (!a) return fail();
      const count = verifyAssertion(msg, key, { challenge: pending.challenge, origin: conn.origin, rpId: new URL(conn.origin).hostname });
      if (count === null) return fail();
      const passkeys = a.passkeys.map((k) => (k.id === key.id ? { ...k, count } : k));
      const { account, token, hash } = newSession({ ...a, passkeys }, msg.label);
      if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
      signIn(conn, a.user, hash, true);
      send(conn, accountInfo(account, conn, token));
      sendComputers(a.user);
    },

    // a device that signed in with the password alone: an approved one says yes to it (with the account's password)
    'device-approve'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (!approved(a, conn.deviceId)) return send(conn, { t: 'error', code: 'device' });
      if (!confirmed(conn, a, msg.password)) return;
      if (!a.devices.some((d) => d.id === msg.id)) return send(conn, { t: 'error', code: 'notfound' });
      const account = { ...a, devices: a.devices.map((d) => (d.id === msg.id ? { ...d, approved: true } : d)) };
      if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
      send(conn, accountInfo(account, conn));
      sendDevices(a.user);
      sendComputers(a.user);
    },

    // a device off the account (lost, sold, not the owner's): its sign-ins end at once, everywhere it is, and so does
    // what it had open; it comes back only by signing in again, and waits for a yes as any new one. (Asked for on a
    // device that is not approved, an approved one is signed out, but keeps its approval: see trusted)
    'device-remove'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (!confirmed(conn, a, msg.password)) return;
      if (!a.devices.some((d) => d.id === msg.id)) return send(conn, { t: 'error', code: 'notfound' });
      const gone = new Set(a.sessions.filter((x) => x.device === msg.id).map((x) => x.hash));
      const stays = approved(a, msg.id) && !approved(a, conn.deviceId);
      const account = { ...a, sessions: a.sessions.filter((x) => !gone.has(x.hash)), devices: stays ? a.devices : a.devices.filter((d) => d.id !== msg.id),
        computers: a.computers.filter((c) => c.id !== msg.id) };
      if (!commitAccount(a.user, account)) return send(conn, { t: 'error', code: 'storage' });
      // (the computers hear of it first: they end what the device has open with them, whatever way it goes)
      sendDevices(a.user);
      signOutAll(a.user, null, (c) => gone.has(c.sessionHash) || c.deviceId === msg.id || c.computer === msg.id, 'device-removed');
      if (signedIn(conn)) send(conn, accountInfo(account, conn));
      sendComputers(a.user);
    },

    'passkey-remove'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      if (!accessMatches(msg.password, a.password)) {
        authLimiter.hit(conn.ip);
        return send(conn, { t: 'error', code: 'account-auth' });
      }
      const passkeys = a.passkeys.filter((k) => k.id !== msg.id);
      if (passkeys.length !== a.passkeys.length && !commitAccount(a.user, { ...a, passkeys })) return send(conn, { t: 'error', code: 'storage' });
      send(conn, accountInfo(accounts.get(a.user), conn));
    },

    // this connection is one of the account's computers (its own key; added the first time it says so)
    computer(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      const id = typeof msg.id === 'string' && DEVICE_KEY.test(msg.id) ? msg.id : null;
      const os = typeof msg.os === 'string' && ACCOUNT_LIMITS.os.test(msg.os) ? msg.os : null;
      const name = cleanText(msg.name, ACCOUNT_LIMITS.computerName) || 'Számítógép';
      // (it is the device it signed in on; and a listed device is no one else's to be)
      const on = conn.deviceId || a.sessions.find((x) => x.hash === conn.sessionHash)?.device;
      if (!id || !os || (on ? on !== id : a.devices.some((d) => d.id === id))) return send(conn, { t: 'error', code: 'account-bad' });
      const known = a.computers.find((c) => c.id === id);
      if (!known || known.name !== name || known.os !== os) {
        if (!known && a.computers.length >= ACCOUNT_LIMITS.computers) return send(conn, { t: 'error', code: 'account-full' });
        const computers = known ? a.computers.map((c) => (c.id === id ? { ...c, name, os } : c))
          : [...a.computers, { id, name, os, added: Date.now() }];
        if (!commitAccount(a.user, { ...a, computers })) return send(conn, { t: 'error', code: 'storage' });
      }
      conn.computer = id;
      send(conn, accountInfo(accounts.get(a.user), conn));
      sendComputers(a.user);
    },

    // what the computer says of itself: always available, its owner's approved devices come in without pairing, locked,
    // who controls it now, and what it still waits for at its owner
    'computer-state'(conn, msg) {
      if (!signedIn(conn) || !conn.computer) return;
      const state = { always: msg.always === true, own: msg.own === true, locked: msg.locked === true,
        busy: cleanText(msg.busy, ACCOUNT_LIMITS.computerName), needs: msg.needs === 'capture' || msg.needs === 'input' ? msg.needs : '' };
      if (JSON.stringify(state) === JSON.stringify(conn.computerState)) return;
      conn.computerState = state;
      sendComputers(conn.account);
    },

    // a room the account opened is given up: its code, its invitations, and whatever is shared in it now
    'room-delete'(conn, msg) {
      const room = typeof msg.code === 'string' && rooms.get(msg.code.toLowerCase());
      const mine = room && ((signedIn(conn) && room.owner === conn.account) || (typeof msg.token === 'string' && passwordMatches(msg.token, room.token)));
      if (!mine) return send(conn, { t: 'error', code: 'notfound' });
      if (!deleteRoom(room)) return send(conn, { t: 'error', code: 'storage' });
      send(conn, { t: 'room-deleted', code: room.code });
    },

    'computer-remove'(conn, msg) {
      const a = conn.account && accounts.get(conn.account);
      if (!a) return send(conn, { t: 'error', code: 'account' });
      if (!a.computers.some((c) => c.id === msg.id)) return sendComputers(a.user);
      if (!commitAccount(a.user, { ...a, computers: a.computers.filter((c) => c.id !== msg.id) })) return send(conn, { t: 'error', code: 'storage' });
      for (const c of accountConns.get(a.user) || []) if (c.computer === msg.id) {
        c.computer = null;
        send(c, accountInfo(accounts.get(a.user), c));
      }
      sendComputers(a.user);
    },
  };

  if (!config.requireAccount && !config.hostPassword) console.warn('[screenshare] Sem REQUIRE_ACCOUNT, sem HOST_PASSWORD nincs beállítva – bárki indíthat megosztást.');
  if (!config.turnSecret) console.warn('[screenshare] TURN_SECRET nincs beállítva – TURN relé nélkül fut.');

  const server = http.createServer(serveStatic);
  const wss = new WebSocketServer({
    noServer: true,
    maxPayload: LIMITS.maxPayload,
    verifyClient: ({ origin, req }) => {
      // Browsers always send Origin: only accept pages served from this host – and the desktop
      // app's built-in pages (a scheme no website can have).
      if (!origin) return true; // (the apps send none)
      try {
        return new URL(origin).host === req.headers.host;
      } catch {
        return false;
      }
    },
  });

  // direct mode over the HTTPS port: browsers, and apps without UDP (see direct-relay.js); every
  // message is small there – a big frame comes in 64 KiB parts, each passed on as it arrives
  const directWss = new WebSocketServer({ noServer: true, maxPayload: TCP_MESSAGE_MAX });
  server.on('upgrade', (req, socket, head) => {
    let pathname = '';
    try {
      pathname = new URL(req.url, 'http://x').pathname;
    } catch {
      // handled below
    }
    if (pathname === '/ws') wss.handleUpgrade(req, socket, head, (ws) => wss.emit('connection', ws, req));
    else if (pathname === '/direct') directWss.handleUpgrade(req, socket, head, (ws) => { limitPings(ws); relay.acceptTcp(ws); });
    else socket.destroy();
  });

  const send = (conn, msg) => {
    if (conn.ws.readyState === conn.ws.OPEN && conn.ws.bufferedAmount < LIMITS.maxBuffered) conn.ws.send(JSON.stringify(msg));
  };

  const broadcastCount = (room) => {
    const msg = { t: 'count', n: room.viewers.size };
    if (room.host) send(room.host, msg);
    for (const v of room.viewers.values()) send(v, msg);
  };

  function waitForHost(room) {
    room.awayTimer = setTimeout(() => closeRoom(room, 'timeout'), LIMITS.hostGraceMs);
    room.awayTimer.unref();
  }

  function closeRoom(room, reason = 'closed', force = reason === 'timeout') {
    const next = new Map(rooms);
    next.delete(room.code);
    if (!persist(next.values())) {
      if (!force) return false;
      // Expiry must still revoke access in memory. Retry on the next heartbeat.
      dirty = true;
    }
    clearTimeout(room.awayTimer);
    for (const inv of room.invites.values()) clearTimeout(inv.timer);
    rooms.delete(room.code);
    relay.removeWhere((s) => s.room === room.code);
    for (const v of room.viewers.values()) {
      v.room = null;
      v.role = null;
      send(v, { t: 'closed', reason });
    }
    room.viewers.clear();
    if (room.host) {
      room.host.room = null;
      room.host.role = null;
    }
    if (room.owner) sendComputers(room.owner);
    return true;
  }

  // … given up, whoever shares in it: they are told
  function deleteRoom(room, force = false) {
    const { host } = room;
    if (!closeRoom(room, 'deleted', force)) return false;
    if (host) send(host, { t: 'closed', reason: 'deleted' });
    return true;
  }

  // Everyone watching is sent out, and nobody's app brings them back by itself: each was told the room's epoch
  // when it came in and says it when it returns after a broken line (join) – an older one is turned away. Their
  // users may open the room again. In force at once, even when the file cannot be written (that is retried).
  function dismissViewers(room, reason) {
    const epoch = room.epoch + 1;
    if (!persistWith(room, { epoch })) dirty = true;
    room.epoch = epoch;
    for (const v of [...room.viewers.values()]) {
      leave(v);
      send(v, { t: 'closed', reason });
    }
  }

  function leave(conn) {
    const room = conn.room;
    if (!room) return;
    if (conn.role === 'viewer') {
      room.viewers.delete(conn.id);
      relay.removeWhere((s) => s.room === room.code && s.viewer === conn.id);
      if (room.host) send(room.host, { t: 'viewer-left', id: conn.id });
      broadcastCount(room);
      if (conn.invite) sendInvites(room);
    } else if (conn.role === 'host' && room.host === conn) {
      room.host = null;
      // the sharer's session is over: the invitations made to last as long as it go, and their guests with them
      for (const inv of [...room.invites.values()]) if (inv.expires === null) dropInvite(room, inv, 'ended', true);
      for (const v of room.viewers.values()) send(v, { t: 'host-away' });
      if (!closing && !room.permanent) waitForHost(room);
    }
    const wasHost = conn.role === 'host';
    conn.mediaSession = null;
    conn.room = null;
    conn.role = null;
    conn.invite = null;
    if (wasHost && conn.account) sendComputers(conn.account);
  }

  function rejectProfile(host, viewer, session) {
    send(viewer, { t: 'signal', from: 'host', data: { type: 'unsupported', why: 'profile' } });
    send(host, { t: 'signal', from: viewer.id, data: { type: 'direct-fail', session, why: 'profile' } });
  }

  const viewerInfo = (v) => (v.invite ? { id: v.id, caps: v.caps, name: v.name, guest: true, invite: v.invite }
    : { id: v.id, caps: v.caps, name: v.name });

  // The invitation with this code of its own, and its room (none: null).
  function invitedBy(pass) {
    const hash = Buffer.from(store.pass(pass), 'base64');
    let found = null;
    for (const room of rooms.values())
      for (const inv of room.invites.values()) if (inv.pass && own.equal(Buffer.from(inv.pass, 'base64'), hash)) found = { room, inv };
    return found;
  }

  // The invitation a join names – by the token in its link, or by its own code (`byCode`) –, if it is good for one more
  // guest (or for this guest again). Returns the invitation and the guest's token, or an error code.
  function checkInvite(conn, room, msg, byCode = null) {
    if (CONTROL_KINDS.has(room.kind)) return { error: 'invite' };
    if (authLimiter.limited(conn.ip)) return { error: 'rate' };
    const token = typeof msg.invite === 'string' && INVITE_TOKEN.test(msg.invite) ? msg.invite : null;
    const hash = token && inviteHash(token);
    let inv = byCode;
    if (!byCode) for (const i of room.invites.values()) if (hash && own.equal(Buffer.from(i.hash, 'base64'), Buffer.from(hash, 'base64'))) inv = i;
    if (!inv || (inv.expires !== null && inv.expires <= Date.now())) {
      authLimiter.hit(conn.ip);
      return { error: 'invite' };
    }
    if (inv.access && !accessMatches(msg.inviteAccess, inv.access)) {
      if (typeof msg.inviteAccess === 'string' && msg.inviteAccess) {
        authLimiter.hit(conn.ip);
        // a few wrong codes, from anywhere, and the invitation is gone (a 6-digit code is not guessed so)
        if (++inv.fails >= INVITE_LIMITS.attempts) {
          dropInvite(room, inv, 'attempts', true);
          return { error: 'invite' };
        }
      }
      return { error: 'invite-access' };
    }
    // Only limited invitations need a return token to avoid consuming another use.
    const guest = typeof msg.guest === 'string' && GUEST_TOKEN.test(msg.guest) ? msg.guest : null;
    const known = guest && (inv.uses === null || inv.guests.has(inviteHash(guest)));
    if (!known && inv.uses === 0) return { error: 'invite' };
    let watching = 0;
    for (const v of room.viewers.values()) if (v.invite === inv.id && v !== conn) watching++;
    if (watching >= inv.viewers) return { error: 'full' };
    return { inv, guest: known ? guest : null };
  }

  function attachHost(conn, room) {
    clearTimeout(room.awayTimer);
    const previous = room.host;
    room.host = conn;
    conn.room = room;
    conn.role = 'host';
    if (previous && previous !== conn) {
      previous.room = null;
      previous.role = null;
      send(previous, { t: 'replaced' });
    }
    send(conn, {
      t: 'hosted',
      code: room.code,
      token: room.token,
      closeAck: true,
      permanent: room.permanent,
      access: Boolean(room.access),
      kind: room.kind,
      iceServers: iceServers(config),
      live: room.live,
      viewers: [...room.viewers.values()].map(viewerInfo),
      invites: [...room.invites.values()].map((i) => inviteInfo(i, room)),
      inviteOnly: room.inviteOnly,
      owner: room.owner,
      direct: true, // this server sets up the direct mode
      codecs: ['HEVC', 'SLP1', 'SLP2'], // the pictures it negotiates (a viewer lists the ones it plays: caps.profiles)
      name: conn.name,
      chat: room.chat,
    });
    for (const v of room.viewers.values()) send(v, { t: 'host-back', live: room.live });
    broadcastCount(room);
    // (the account's devices see the room its computer is in)
    if (conn.account) sendComputers(conn.account);
    if (previous && previous !== conn && previous.account && previous.account !== conn.account) sendComputers(previous.account);
  }

  const handlers = {
    ...accountHandlers,
    host(conn, msg) {
      const resume = msg.resume;
      if (typeof resume?.code === 'string' && typeof resume.token === 'string') {
        const room = rooms.get(resume.code.toLowerCase());
        if (room && passwordMatches(resume.token, room.token)) return registerHost(conn, room, msg);
      }
      // a signed-in account opens rooms: its sign-in is the credential (without REQUIRE_ACCOUNT only its own
      // computers do so, as before). Older apps still send the sharing password, where the server has one.
      const allowed = signedIn(conn) && (config.requireAccount || conn.computer);
      if ((config.requireAccount || config.hostPassword) && !allowed) {
        if (config.requireAccount && (!config.hostPassword || msg.password === undefined)) return send(conn, { t: 'error', code: 'account' });
        if (typeof msg.password !== 'string' || !msg.password) return send(conn, { t: 'error', code: 'auth' });
        if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
        if (!passwordMatches(msg.password, config.hostPassword)) {
          authLimiter.hit(conn.ip);
          return send(conn, { t: 'error', code: 'auth' });
        }
      }
      if (rooms.size >= LIMITS.rooms) return send(conn, { t: 'error', code: 'full' });
      let code;
      do code = randomCode(); while (rooms.has(code));
      registerHost(conn, newRoom(code), msg);
    },

    join(conn, msg) {
      if (joinLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      joinLimiter.hit(conn.ip);
      let code = typeof msg.code === 'string' ? msg.code.toLowerCase() : '';
      // (an older app sends a new link's code and key run together: the code is its first letters – the key itself is
      // not looked at, nor kept. Any other code is taken as it is: a longer one is never cut to a room's)
      if (code.length === ROOM_CODE + LINK_KEY) code = code.slice(0, ROOM_CODE);
      // a temporary invitation's own code opens the room by itself
      const typed = msg.invite === undefined && INVITE_CODE.test(code) && !rooms.has(code);
      // (said before the room is looked up: a stranger does not learn which codes exist)
      if (config.requireAccount && msg.invite === undefined && !typed && !signedIn(conn)) return send(conn, { t: 'error', code: 'account' });
      if (typed && authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
      const byCode = typed ? invitedBy(code) : null;
      if (typed && !byCode) {
        authLimiter.hit(conn.ip); // (not a way to find one)
        return send(conn, { t: 'error', code: 'invite' });
      }
      const room = byCode ? byCode.room : rooms.get(code);
      if (!room || room.pending) return send(conn, { t: 'error', code: 'notfound' });
      if (Number.isSafeInteger(msg.epoch) && msg.epoch < room.epoch) return send(conn, { t: 'error', code: 'dismissed' });
      let invited = null;
      if (msg.invite !== undefined || byCode) {
        // an invitation stands in for the room's password; it is checked first, and alone
        invited = checkInvite(conn, room, msg, byCode?.inv);
        if (invited.error) return send(conn, { t: 'error', code: invited.error });
      } else if (room.inviteOnly) {
        return send(conn, { t: 'error', code: 'invite' });
      } else if (room.access) {
        // its entry password (wrong ones count as the sharers' wrong passwords do)
        if (authLimiter.limited(conn.ip)) return send(conn, { t: 'error', code: 'rate' });
        if (!accessMatches(msg.access, room.access)) {
          if (typeof msg.access === 'string' && msg.access) authLimiter.hit(conn.ip);
          return send(conn, { t: 'error', code: 'access' });
        }
      }
      const deviceKey = typeof msg.device === 'string' && DEVICE_KEY.test(msg.device) ? msg.device : null;
      // a control room: devices only (a guest's code or link opens nothing here)
      if (CONTROL_KINDS.has(room.kind) && !deviceKey) return send(conn, { t: 'error', code: 'device' });
      // (a sign-in stays on the device it was made on)
      if (CONTROL_KINDS.has(room.kind) && conn.deviceId && conn.deviceId !== deviceKey) return send(conn, { t: 'error', code: 'device' });
      // an account's computer: only the account's own signed-in devices control it
      if (CONTROL_KINDS.has(room.kind) && room.owner && conn.account !== room.owner) return send(conn, { t: 'error', code: 'owner' });
      if (room.viewers.size >= LIMITS.viewersPerRoom && !(conn.room === room && conn.role === 'viewer'))
        return send(conn, { t: 'error', code: 'full' });
      let guestToken = null;
      if (invited) {
        const { inv } = invited;
        guestToken = invited.guest;
        // Keep the wire format for unlimited invitations, without tracking guests or rewriting the store.
        if (!guestToken) guestToken = crypto.randomBytes(16).toString('base64url');
        if (!invited.guest && inv.uses !== null) {
          // A new guest consumes one use, saved before the guest is let in.
          const guests = new Set(inv.guests).add(inviteHash(guestToken));
          const uses = inv.uses - 1;
          const invites = new Map(room.invites).set(inv.id, { ...inv, guests, uses });
          if (!persistWith(room, { invites })) return send(conn, { t: 'error', code: 'storage' });
          inv.guests = guests;
          inv.uses = uses;
        }
      }
      if (conn.room) leave(conn);
      conn.device = CONTROL_KINDS.has(room.kind) ? deviceKey : null;
      conn.invite = invited ? invited.inv.id : null;
      conn.role = 'viewer';
      conn.room = room;
      conn.caps = sanitizeCaps(msg.caps);
      conn.name = cleanText(msg.name, LIMITS.chatName) || `Néző ${++room.viewerSeq}`;
      room.viewers.set(conn.id, conn);
      send(conn, {
        t: 'joined',
        id: conn.id,
        code: room.code,
        iceServers: iceServers(config),
        live: room.live,
        hostPresent: Boolean(room.host),
        kind: room.kind,
        epoch: room.epoch,
        name: conn.name,
        chat: room.chat,
        ...(invited ? { guest: guestToken, inviteExpires: invited.inv.expires } : {}),
      });
      if (room.host) send(room.host, { t: 'viewer', ...viewerInfo(conn) });
      broadcastCount(room);
      if (invited) sendInvites(room);
    },

    // the sharer makes a temporary invitation: {ttl seconds, uses (0 = no limit), viewers, access?, label?}. With
    // `short` it has a code of its own too: typed alone, it opens the room (without the link's key: the guest cannot
    // check that it is the sharer it reached)
    invite(conn, msg) {
      const room = conn.room;
      if (!room || conn.role !== 'host' || room.host !== conn) return;
      if (CONTROL_KINDS.has(room.kind)) return send(conn, { t: 'error', code: 'kind' });
      if (room.invites.size >= INVITE_LIMITS.perRoom) return send(conn, { t: 'error', code: 'invite-limit' });
      const int = (v, min, max, def) => (v === undefined ? def : Number.isSafeInteger(v) && v >= min && v <= max ? v : NaN);
      const ttl = msg.ttl === 0 ? 0 : int(msg.ttl, LIMITS.inviteTtlMin, LIMITS.inviteTtlMax, LIMITS.inviteTtlDefault);
      const uses = int(msg.uses, 0, INVITE_LIMITS.uses, 1);
      const viewers = int(msg.viewers, 1, LIMITS.viewersPerRoom, 1);
      if ([ttl, uses, viewers].some(Number.isNaN) || (msg.access !== undefined && typeof msg.access !== 'string') ||
          (msg.numeric !== undefined && typeof msg.numeric !== 'boolean') || (msg.numeric && msg.access) ||
          (msg.short !== undefined && typeof msg.short !== 'boolean'))
        return send(conn, { t: 'error', code: 'invite-bad' });
      // a numeric access code: the server draws it, the sharer sees it once (beside the link), and the guest types it
      const numeric = msg.numeric === true
        ? String(crypto.randomInt(10 ** INVITE_LIMITS.codeDigits)).padStart(INVITE_LIMITS.codeDigits, '0') : null;
      const pw = numeric || (typeof msg.access === 'string' ? msg.access.slice(0, 128) : '');
      const token = crypto.randomBytes(16).toString('base64url');
      let pass = null;
      if (msg.short) do pass = randomCode(PASS_CODE); while (rooms.has(pass) || invitedBy(pass));
      let id;
      do id = crypto.randomBytes(8).toString('hex'); while (room.invites.has(id));
      const inv = {
        id, hash: inviteHash(token), expires: ttl === 0 ? null : Date.now() + ttl * 1000, uses: uses === 0 ? null : uses,
        viewers, access: pw ? hashAccess(pw) : null, numeric: Boolean(numeric), label: cleanText(msg.label, INVITE_LIMITS.label),
        guests: new Set(), timer: null, fails: 0, pass: pass && store.pass(pass),
      };
      const invites = new Map(room.invites).set(id, inv);
      if (!persistWith(room, { invites })) return send(conn, { t: 'error', code: 'storage' });
      room.invites.set(id, inv);
      scheduleExpiry(room, inv);
      // the token goes to the sharer once, here; the server cannot show it again
      send(conn, { t: 'invite', ...inviteInfo(inv, room), token, ...(numeric ? { code: numeric } : {}), ...(pass ? { pass } : {}) });
      sendInvites(room);
    },

    revoke(conn, msg) {
      const room = conn.room;
      if (!room || conn.role !== 'host' || room.host !== conn) return;
      const inv = room.invites.get(msg.id);
      if (!inv) return sendInvites(room);
      if (!dropInvite(room, inv, 'revoked')) send(conn, { t: 'error', code: 'storage' });
    },

    'invite-only'(conn, msg) {
      const room = conn.room;
      if (!room || conn.role !== 'host' || room.host !== conn || typeof msg.on !== 'boolean') return;
      if (msg.on && CONTROL_KINDS.has(room.kind)) return send(conn, { t: 'error', code: 'kind' });
      if (msg.on !== room.inviteOnly) {
        if (!persistWith(room, { inviteOnly: msg.on })) return send(conn, { t: 'error', code: 'storage' });
        room.inviteOnly = msg.on;
        if (msg.on) {
          // those who came in without an invitation go
          for (const v of [...room.viewers.values()]) {
            if (v.invite) continue;
            leave(v);
            send(v, { t: 'closed', reason: 'invite-only' });
          }
        }
      }
      sendInvites(room);
    },

    signal(conn, msg, size) {
      const room = conn.room;
      const data = msg.data;
      if (!room || !data || typeof data !== 'object' || size > LIMITS.maxSignal) return;
      if (conn.role === 'host' && room.host === conn) {
        const target = room.viewers.get(msg.to);
        const control = CONTROL_KINDS.has(room.kind);
        if (!target || !(HOST_SIGNALS.has(data.type) || (control && HOST_PAIR_SIGNALS.has(data.type)))) return;
        if (data.type === 'direct-offer') {
          if (!target.mediaSession || target.mediaSession.id !== data.udp || target.mediaSession.tag !== data.session) return;
          // (the profile the sharer chose for this session – see direct)
          if (!strictMedia(data, target.mediaSession.profile)) return rejectProfile(conn, target, data.session);
          target.mediaSession.offered = true;
        }
        send(target, { t: 'signal', from: 'host', data });
      } else if (conn.role === 'viewer' && msg.to === 'host' && room.host &&
                 (VIEWER_SIGNALS.has(data.type) || (CONTROL_KINDS.has(room.kind) && VIEWER_PAIR_SIGNALS.has(data.type)))) {
        if (data.type === 'direct-answer') {
          if (!conn.mediaSession?.offered || conn.mediaSession.tag !== data.session) return;
          // a control room: the device that came in, with its proof (the sharer checks the proof itself)
          if (CONTROL_KINDS.has(room.kind) && (data.device !== conn.device || typeof data.deviceProof !== 'string')) return;
          if (!strictMedia(data, conn.mediaSession.profile)) return rejectProfile(room.host, conn, data.session);
          conn.mediaSession.offered = false;
        }
        send(room.host, { t: 'signal', from: conn.id, data });
      }
    },

    state(conn, msg) {
      const room = conn.room;
      if (!room || conn.role !== 'host' || room.host !== conn) return;
      room.live = Boolean(msg.live);
      for (const v of room.viewers.values()) send(v, { t: 'state', live: room.live });
    },

    close(conn, msg) {
      const room = conn.room;
      if (!room || conn.role !== 'host' || room.host !== conn) return;
      // a permanent room stays, empty (its sharer is away, as when it left) – unless it is given up
      if (room.permanent && msg.forget !== true) {
        dismissViewers(room, 'closed');
        leave(conn);
      } else if (!closeRoom(room)) return send(conn, { t: 'error', code: 'storage' });
      if (msg.ack === true) send(conn, { t: 'close-ok' });
    },

    // the sharer sends everyone out (a pause does not: see state)
    dismiss(conn, msg) {
      const room = conn.room;
      if (!room || conn.role !== 'host' || room.host !== conn) return;
      dismissViewers(room, 'dismissed');
      if (msg.ack === true) send(conn, { t: 'dismiss-ok' });
    },

    leave(conn) {
      if (conn.role === 'viewer') leave(conn);
    },

    // the room's chat: everyone in it – the sharer and every viewer – gets every message (the sender
    // too: that is the delivery), with the name the server knows the sender by
    chat(conn, msg) {
      const room = conn.room;
      if (!room || (conn.role === 'host' && room.host !== conn)) return;
      const text = cleanText(msg.text, LIMITS.chatText);
      if (!text) return;
      const now = Date.now();
      conn.chatTokens = Math.min(LIMITS.chatBurst, conn.chatTokens + ((now - conn.chatRefill) / 1000) * LIMITS.chatPerSec);
      conn.chatRefill = now;
      if (conn.chatTokens < 1) return send(conn, { t: 'chat-limit' });
      conn.chatTokens -= 1;
      const entry = { id: ++room.chatSeq, from: conn.role === 'host' ? 'host' : conn.id, name: conn.name, text, at: now };
      room.chat.push(entry);
      if (room.chat.length > LIMITS.chatHistory) room.chat.shift();
      const out = { t: 'chat', ...entry };
      if (room.host) send(room.host, out);
      for (const v of room.viewers.values()) send(v, out);
    },

    name(conn, msg) {
      const room = conn.room;
      const name = cleanText(msg.name, LIMITS.chatName);
      if (!room || !name || (conn.role === 'host' && room.host !== conn)) return;
      conn.name = name;
      if (conn.role === 'viewer' && room.host) send(room.host, { t: 'viewer-name', id: conn.id, name });
    },

    // direct mode for one viewer: a session (id + secret) for the UDP registration / relay
    direct(conn, msg) {
      const room = conn.room;
      if (!room || conn.role !== 'host' || room.host !== conn) return;
      const target = room.viewers.get(msg.to);
      if (!target) return;
      if (!target.caps?.direct || !plays(target.caps, msg.profile)) return rejectProfile(conn, target, msg.session);
      if (typeof msg.session !== 'string' || !msg.session || msg.session.length > 64) return;
      relay.removeWhere((s) => s.room === room.code && s.viewer === target.id);
      const { session, secret } = relay.create({ room: room.code, viewer: target.id });
      target.mediaSession = { id: session, tag: msg.session, offered: false, profile: msg.profile };
      const info = { t: 'direct', session, secret, port: config.directPort };
      send(conn, { ...info, viewer: target.id });
      send(target, info);
    },
  };

  wss.on('connection', (ws, req) => {
    limitPings(ws);
    const conn = {
      id: `v${nextId++}`,
      ws,
      ip: clientIp(req, config.trustProxy),
      room: null,
      role: null,
      caps: null,
      name: '',
      tokens: LIMITS.viewerBurst,
      lastRefill: Date.now(),
      chatTokens: LIMITS.chatBurst,
      chatRefill: Date.now(),
      invite: null,
      account: null, // the account signed in on this connection (its user name)
      sessionHash: null,
      hello: null, // this connection's fresh key pair, for a device's proof (see device-hello)
      deviceId: null, // … and the device it is signed in on (its key: proven here)
      strong: false, // … with more than a password: that device will be an approved one (see account-device)
      computer: null, // this connection is that computer of the account (its key)
      computerState: null, // … and what it says of itself (see computer-state)
      totpPending: null,
      passkeyChallenge: null,
      // a page's origin (checked: this host – see verifyClient); the apps send none
      origin: typeof req.headers.origin === 'string' ? req.headers.origin : null,
    };

    ws.isAlive = true;
    ws.on('pong', () => {
      ws.isAlive = true;
    });

    ws.on('message', (raw, isBinary) => {
      const now = Date.now();
      const [burst, perSec] = conn.role === 'host' ? [LIMITS.hostBurst, LIMITS.hostPerSec] : [LIMITS.viewerBurst, LIMITS.viewerPerSec];
      conn.tokens = Math.min(burst, conn.tokens + ((now - conn.lastRefill) / 1000) * perSec);
      conn.lastRefill = now;
      if (conn.tokens < 1) return; // flooding – drop
      conn.tokens -= 1;
      if (isBinary) return;
      let msg;
      try {
        msg = JSON.parse(raw.toString());
      } catch {
        return;
      }
      if (!msg || typeof msg !== 'object' || typeof msg.t !== 'string' || !Object.hasOwn(handlers, msg.t)) return;
      try {
        handlers[msg.t](conn, msg, raw.length);
      } catch (err) {
        console.error('[screenshare] handler error', err);
      }
    });

    ws.on('close', () => {
      leave(conn);
      signOut(conn);
    });
    ws.on('error', () => {});
  });

  // Drop dead connections (closed laptops, lost Wi-Fi) so rooms stay accurate.
  const heartbeat = setInterval(() => {
    for (const ws of wss.clients) {
      if (!ws.isAlive) {
        ws.terminate();
        continue;
      }
      ws.isAlive = false;
      ws.ping();
    }
    if (dirty) persist(rooms.values());
    authLimiter.sweep();
    joinLimiter.sweep();
    registerLimiter.sweep();
  }, 30000);
  heartbeat.unref();

  return {
    server,
    wss,
    rooms,
    relay,
    relayReady,
    close() {
      closing = true; // connections closing now must not start a room's grace timer
      clearInterval(heartbeat);
      relay.close();
      for (const ws of directWss.clients) ws.terminate();
      for (const room of rooms.values()) {
        clearTimeout(room.awayTimer);
        for (const inv of room.invites.values()) clearTimeout(inv.timer);
      }
      for (const ws of wss.clients) ws.terminate();
      wss.close();
      return new Promise((resolve) => server.close(() => resolve()));
    },
  };
}

/* ------------------------------------------------------------ main */

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const config = loadConfig();
  const app = createApp(config);
  app.server.listen(config.port, config.host, () => {
    console.log(`[screenshare] fut: http://localhost:${config.port}`);
  });
  const shutdown = () => app.close().then(() => process.exit(0));
  process.on('SIGTERM', shutdown);
  process.on('SIGINT', shutdown);
}
