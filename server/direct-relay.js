// Direct mode (desktop app ↔ desktop app, no WebRTC): the server's UDP port.
//
//  - Registration: an app sends 'R' + session + HMAC (the session secret came over the
//    WebSocket); the answer tells it the public address the server saw – the address the
//    other app can try to reach it on.
//  - Relay: when the two apps cannot reach each other directly, their (end-to-end
//    encrypted) packets come here and are forwarded between the two registered addresses.
//    Nothing is ever sent to an address that has not registered with the session secret.
//  - WebSocket path (acceptTcp): browsers (which cannot send UDP), and apps when no UDP gets
//    through at all (strict firewalls), send the same encrypted packets in a WebSocket
//    (wss://…/direct) and this passes them on.

import dgram from 'node:dgram';
import crypto from 'node:crypto'; // (the system's random numbers – the HMAC is ours: own-crypto.js)
import * as own from './own-crypto.js';

const REG = 0x52;
const REG_ACK = 0x41;
const PEER = 0x53;
const ROLES = [1, 2]; // sharer, viewer
const MAX_SESSIONS = 500;
const END_TTL_MS = 90 * 1000; // a registration (or relayed packet) keeps an end alive this long

const hmac16 = (secret, data) => own.hmacSha256(secret, data).subarray(0, 16);

// The WebSocket path. Every message is small: a frame bigger than 64 KiB comes in parts (64 KiB of it each,
// sealed on its own) and each part is passed on as it arrives – the server never holds a whole frame, so it
// adds no wait of its own. The first message (the session proof, a short JSON text) has the same limit.
// (server-cpp: the same.)
export const TCP_MESSAGE_MAX = 64 * 1024 + 256;
// A frame is passed on, or dropped, as a whole: its first message decides, the parts after it follow. It is
// dropped when what is already queued towards the other end has waited longer than this, or is this big – a
// viewer whose line is slower than the picture. (The sharer itself stops at 50 ms of queue, 300 ms behind a
// keyframe – this is the backstop; any lower and the frames right after a big keyframe would be lost.)
export const TCP_MAX_WAIT_MS = 300;
const TCP_QUEUE_MAX = 8 << 20;
// The most that may wait towards one end (memory): beyond it nothing more is queued.
const TCP_HARD_MAX = 32 << 20;
// Sound, confirmations and control messages are small: always passed on (they are not what queues).
const TCP_SMALL = 1500;
// A frame's first part (a whole part: 64 KiB + its header) – what the parts after it follow.
const TCP_FIRST_PART = 64 * 1024;
const PART = 12; // a frame's later parts (the sealed packet's type: in its header, not encrypted)

/** Sends a packet and notes when it was queued (what queuedFor reads). */
function sendTimed(ws, packet) {
  ws.send(packet, { binary: true });
  const q = (ws.ssQueue ||= { sent: 0, marks: [], head: 0 });
  if (!ws.bufferedAmount) {
    q.sent = q.head = q.marks.length = 0;
    return;
  }
  // (bufferedAmount counts the frame header too: 2, 4 or 10 bytes from the server)
  q.sent += packet.length + (packet.length < 126 ? 2 : packet.length < 65536 ? 4 : 10);
  const at = Date.now(), last = q.marks.at(-1);
  if (last?.at === at) last.end = q.sent;
  else q.marks.push({ end: q.sent, at });
}

/** How long the oldest packet still in the queue towards `ws` has waited (ms; 0: none waits). */
export function queuedFor(ws, now, buffered = ws.bufferedAmount) {
  const q = ws.ssQueue;
  if (!q || !q.marks.length) return 0;
  const left = q.sent - buffered;
  let head = q.head || 0;
  while (head < q.marks.length && q.marks[head].end <= left) head++;
  if (head === q.marks.length) {
    q.sent = q.head = q.marks.length = 0;
    return 0;
  }
  // Amortize compaction when the peer is slow but the queue keeps moving.
  if (head >= 64 && head * 2 >= q.marks.length) {
    q.marks.splice(0, head);
    head = 0;
  }
  q.head = head;
  return now - q.marks[head].at;
}

/** Whether a packet from `from` goes on to `to` (see the limits above). Late frames are worth nothing: a frame
 *  that would wait behind too much is dropped whole (the viewer asks for a keyframe, the sharer sends less). */
export function passes(from, to, packet, now = Date.now()) {
  const queued = to.bufferedAmount;
  // The return path can consist entirely of small ACKs. Retire completed
  // writes for every packet, even when the time limit does not apply.
  const wait = queuedFor(to, now, queued);
  if (packet.length >= 2 && packet[0] === PEER && packet[1] === PART) {
    // a later part: as its frame went (and a frame cut short is not finished)
    if (from.ssFramePassing && queued > TCP_HARD_MAX) from.ssFramePassing = false;
    return from.ssFramePassing === true;
  }
  if (packet.length <= TCP_SMALL) return queued <= TCP_HARD_MAX;
  const pass = queued <= TCP_QUEUE_MAX && wait <= TCP_MAX_WAIT_MS;
  if (packet.length >= TCP_FIRST_PART) from.ssFramePassing = pass;
  return pass;
}

export function createRelay({ port = 0, host } = {}) {
  const sessions = new Map(); // id → { secret, room, viewer, ends: { 1: end, 2: end } }
  const socket = dgram.createSocket({ type: 'udp4' });
  let sweepTimer = null;

  function create({ room, viewer }) {
    if (sessions.size >= MAX_SESSIONS) {
      // the oldest one goes (a viewer that never connected)
      sessions.delete(sessions.keys().next().value);
    }
    let id;
    do id = crypto.randomBytes(4).readUInt32BE(0); while (!id || sessions.has(id));
    const secret = crypto.randomBytes(16);
    sessions.set(id, { secret, room, viewer, ends: {}, created: Date.now(), relayed: 0 });
    return { session: id, secret: secret.toString('base64') };
  }

  function removeWhere(match) {
    for (const [id, s] of sessions) {
      if (!match(s)) continue;
      sessions.delete(id);
      for (const ws of Object.values(s.tcp || {})) ws.close();
    }
  }

  /** A WebSocket from an app: the first (text) message proves the session, then binary packets pass through. */
  function acceptTcp(ws) {
    const timer = setTimeout(() => ws.terminate(), 10000);
    ws.once('message', (data, isBinary) => {
      clearTimeout(timer);
      let m;
      try {
        m = isBinary ? null : JSON.parse(data.toString());
      } catch {
        m = null;
      }
      const id = m && Number(m.session);
      const s = sessions.get(id);
      const role = m && Number(m.role);
      const mac = s && ROLES.includes(role) && typeof m.nonce === 'string' && typeof m.mac === 'string'
        ? Buffer.from(m.mac, 'base64') : null;
      if (!mac || mac.length !== 16 || !own.equal(hmac16(s.secret, Buffer.from(`tcp:${Number(m.session)}:${role}:${m.nonce}`)), mac)) {
        ws.close(1008, 'auth');
        return;
      }
      s.tcp ||= {};
      if (s.tcp[role] && s.tcp[role] !== ws) s.tcp[role].close();
      s.tcp[role] = ws;
      ws.on('message', (packet, binary) => {
        const other = s.tcp?.[role === 1 ? 2 : 1];
        if (!binary || !other || other.readyState !== other.OPEN) return;
        // A replaced socket or a packet for a different session must never reach this peer.
        if (sessions.get(id) !== s || s.tcp[role] !== ws || packet.length < 30 ||
            packet[0] !== PEER || packet.readUInt32BE(2) !== id) return;
        if (!passes(ws, other, packet)) return;
        s.relayed += packet.length;
        sendTimed(other, packet);
      });
      ws.on('close', () => { if (s.tcp?.[role] === ws) delete s.tcp[role]; });
      ws.send('ok');
    });
    ws.on('error', () => {});
  }

  function onRegister(msg, rinfo) {
    if (msg.length < 30 || !ROLES.includes(msg[1])) return;
    const s = sessions.get(msg.readUInt32BE(2));
    if (!s || !own.equal(hmac16(s.secret, msg.subarray(0, 14)), msg.subarray(14, 30))) return;
    s.ends[msg[1]] = { address: rinfo.address, port: rinfo.port, seen: Date.now() };
    const ip = rinfo.address.split('.').map(Number);
    if (ip.length !== 4) return;
    const ack = Buffer.alloc(37);
    ack[0] = REG_ACK;
    ack[1] = msg[1];
    msg.copy(ack, 2, 2, 14); // session + the client's nonce
    ack[14] = 4;
    ip.forEach((b, i) => { ack[15 + i] = b; });
    ack.writeUInt16BE(rinfo.port, 19);
    hmac16(s.secret, ack.subarray(0, 21)).copy(ack, 21);
    socket.send(ack, rinfo.port, rinfo.address);
  }

  function onPeerPacket(msg, rinfo) {
    if (msg.length < 30) return;
    const s = sessions.get(msg.readUInt32BE(2));
    if (!s) return;
    const now = Date.now();
    for (const role of ROLES) {
      const from = s.ends[role];
      if (!from || from.address !== rinfo.address || from.port !== rinfo.port) continue;
      const to = s.ends[role === 1 ? 2 : 1];
      from.seen = now;
      if (!to || now - to.seen > END_TTL_MS) return;
      s.relayed += msg.length;
      socket.send(msg, to.port, to.address);
      return;
    }
  }

  socket.on('message', (msg, rinfo) => {
    try {
      if (msg[0] === REG) onRegister(msg, rinfo);
      else if (msg[0] === PEER) onPeerPacket(msg, rinfo);
    } catch (err) {
      console.error('[screenshare] relay error', err);
    }
  });
  socket.on('error', (err) => console.error('[screenshare] relay socket', err.message));

  return {
    sessions,
    create,
    removeWhere,
    acceptTcp,
    listen() {
      return new Promise((resolve, reject) => {
        socket.once('error', reject);
        socket.bind(port, host, () => {
          socket.off('error', reject);
          // 4K bursts from several sharers at once
          try { socket.setRecvBufferSize(8 << 20); } catch { /* system limit */ }
          try { socket.setSendBufferSize(8 << 20); } catch { /* system limit */ }
          sweepTimer = setInterval(() => {
            const now = Date.now();
            for (const [id, s] of sessions) {
              for (const role of ROLES) if (s.ends[role] && now - s.ends[role].seen > END_TTL_MS) delete s.ends[role];
              if (now - s.created > 24 * 3600 * 1000) sessions.delete(id);
            }
          }, 30000);
          sweepTimer.unref();
          resolve(socket.address().port);
        });
      });
    },
    close() {
      clearInterval(sweepTimer);
      try { socket.close(); } catch { /* not bound */ }
    },
  };
}
