import { test } from 'node:test';
import assert from 'node:assert/strict';
import { once } from 'node:events';
import crypto from 'node:crypto';
import dgram from 'node:dgram';
import net from 'node:net';
import WebSocket from 'ws';
import ref from './direct-reference.cjs';
import { signalingBackend } from './signaling-backend.js';

const wire = ref._test;
const profile = 'slp1-flac-f32-v1';

test('Node relay retires small ACKs even when no video travels in that direction', async () => {
  const { passes, queuedFor, TCP_MAX_WAIT_MS } = await import('../server/direct-relay.js');
  const from = {}, q = { sent: 0, marks: [] };
  const to = { bufferedAmount: 0, ssQueue: q };
  const ack = Buffer.alloc(34);
  // Model a moving backlog of two 36-byte WebSocket messages.
  for (let i = 1; i <= 10000; i++) {
    assert.ok(passes(from, to, ack, i));
    q.sent += 36;
    q.marks.push({ end: q.sent, at: i });
    to.bufferedAmount = Math.min(q.sent, 72);
    assert.ok(q.marks.length < 100);
  }
  assert.equal(queuedFor(to, 10001), 2);
  assert.ok(!passes(from, to, Buffer.alloc(2048), 10001 + TCP_MAX_WAIT_MS));
  to.bufferedAmount = 0;
  assert.ok(passes(from, to, ack, 11000));
  assert.equal(q.marks.length, 0);
  assert.ok(passes(from, to, Buffer.alloc(2048), 11000));
});

// Every signaling message kept from the moment the socket exists: messages arriving together (one
// read, emitted back to back) must not slip past while a waiter is being set up again.
const inboxes = new WeakMap();
function inbox(ws) {
  let box = inboxes.get(ws);
  if (!box) {
    box = { messages: [], wake: null };
    ws.on('message', bytes => { box.messages.push(JSON.parse(bytes)); box.wake?.(); });
    inboxes.set(ws, box);
  }
  return box;
}
async function next(ws, type) {
  const box = inbox(ws), deadline = performance.now() + 3000;
  for (;;) {
    const at = box.messages.findIndex(m => m.t === type);
    if (at >= 0) return box.messages.splice(at, 1)[0];
    const left = deadline - performance.now();
    if (left <= 0) throw new Error('no ' + type + ' message within 3 s');
    await new Promise(resolve => {
      const timer = setTimeout(resolve, left);
      box.wake = () => { clearTimeout(timer); box.wake = null; resolve(); };
    });
  }
}
async function request(ws, message, type) {
  const reply = next(ws, type);
  ws.send(JSON.stringify(message));
  return reply;
}
test('signaled UDP and WebSocket relays forward authenticated protocol packets exactly', {timeout: 20000}, async t => {
  const clients = [], sockets = [];
  const reserve = dgram.createSocket('udp4');
  reserve.bind(0, '127.0.0.1');
  await once(reserve, 'listening');
  const port = reserve.address().port;
  await new Promise(resolve => reserve.close(resolve));
  const app = await signalingBackend({directPort: port, host: '127.0.0.1', hostPassword: 'local'});
  async function connect(route) {
    const ws = new WebSocket('ws://' + app.address + route);
    clients.push(ws);
    if (route === '/ws') inbox(ws); // (JSON signaling; /direct carries the binary packets)
    await once(ws, 'open', {signal: AbortSignal.timeout(3000)});
    return ws;
  }
  try {
    const h = await connect('/ws'), v = await connect('/ws');
    const {code} = await request(h, {t: 'host', password: 'local'}, 'hosted');
    const {id} = await request(v, {t: 'join', code, caps: {direct:true, profile}}, 'joined');
    const {session, secret} = await request(h, {t:'direct', to:id, profile, session:'fixture-1'}, 'direct');
    const key = Buffer.from(secret, 'base64');
    const mediaKey = crypto.randomBytes(16);
    const raw = crypto.randomBytes(1200);
    const packet = wire.seal(mediaKey, 1, wire.T.MEDIA, session, 1n, raw);
    for (const role of ['host', 'viewer']) {
      const sock = dgram.createSocket('udp4');
      sockets.push(sock);
      sock.bind(0, '127.0.0.1');
      await once(sock, 'listening');
      const ack = once(sock, 'message', {signal:AbortSignal.timeout(1000)});
      sock.send(wire.registration(role, session, key), port, '127.0.0.1');
      assert.deepEqual(wire.parseRegistrationAck((await ack)[0], () => key),
        {session, address: '127.0.0.1', port: sock.address().port});
    }
    const udp = once(sockets[1], 'message', {signal:AbortSignal.timeout(1000)});
    sockets[0].send(packet,port,'127.0.0.1');
    assert.deepEqual((await udp)[0],packet);
    const ends = [];
    for (const role of [1,2]) {
      const ws = await connect('/direct');
      const nonce = crypto.randomBytes(12).toString('base64');
      const mac = crypto.createHmac('sha256',key).update('tcp:'+session+':'+role+':'+nonce).digest().subarray(0,16).toString('base64');
      const ready = once(ws,'message',{signal:AbortSignal.timeout(2000)});
      ws.send(JSON.stringify({role, session, nonce, mac}));
      assert.equal((await ready)[0].toString(),'ok');
      ends.push(ws);
    }
    const payload = crypto.randomBytes(65536);
    const latencies = [];
    const start = performance.now();
    for (let i=0;i<100;i++) {
      const encrypted = wire.seal(mediaKey,1,wire.T.MEDIA,session,BigInt(i+2),payload);
      const reply = once(ends[1],'message',{signal:AbortSignal.timeout(2000)});
      const sent = performance.now();
      ends[0].send(encrypted);
      const [arrived, binary] = await reply;
      latencies.push(performance.now()-sent);
      assert.equal(binary,true);
      assert.deepEqual(arrived,encrypted);
      assert.deepEqual(wire.unseal(mediaKey,1,arrived),payload);
    }
    const duration = performance.now()-start;
    latencies.sort((a,b)=>a-b);
    t.diagnostic('localhost 100 × 64 KiB WS send→receive ms, p50 '+latencies[49].toFixed(3)+
      ' p95 '+latencies[94].toFixed(3)+' p99 '+latencies[98].toFixed(3)+
      ', sequential verified payload MiB/s '+(6.25e3/duration).toFixed(1));
  } finally {
    for (const sock of sockets) sock.close();
    for (const ws of clients) ws.terminate();
    await app.close();
  }
});

test('the /direct WebSocket takes small messages only: a big frame comes in parts, passed on in order', {timeout: 30000}, async () => {
  const clients = [];
  const app = await signalingBackend({directPort: 0, host: '127.0.0.1', hostPassword: 'local'});
  async function connect(route) {
    const ws = new WebSocket('ws://' + app.address + route);
    clients.push(ws);
    ws.on('error', () => {}); // (a refused stranger may see its socket reset while still sending)
    if (route === '/ws') inbox(ws);
    await once(ws, 'open', {signal: AbortSignal.timeout(3000)});
    return ws;
  }
  const MAX = (64 << 10) + 256; // a part: 64 KiB of a frame, its media header, the sealed packet's header and tag
  try {
    // a stranger: a first message bigger than any proof is refused before the server holds it
    for (const size of [MAX + 1, 8 << 20]) {
      const stranger = await connect('/direct');
      const closed = once(stranger, 'close', {signal: AbortSignal.timeout(5000)});
      stranger.send(crypto.randomBytes(size));
      // 1009: too big; 1006: the server closed the connection while the rest was still coming (server-cpp)
      // – not 1008 (auth), which comes only once the whole message has been taken
      const [why] = await closed;
      assert.ok(why === 1009 || why === 1006, size + ' bytes before the proof: closed with ' + why);
    }
    // the two ends of a session
    const h = await connect('/ws'), v = await connect('/ws');
    const {code} = await request(h, {t: 'host', password: 'local'}, 'hosted');
    const {id} = await request(v, {t: 'join', code, caps: {direct: true, profile}}, 'joined');
    const {session, secret} = await request(h, {t: 'direct', to: id, profile, session: 'fixture-2'}, 'direct');
    const key = Buffer.from(secret, 'base64');
    const ends = [];
    for (const role of [1, 2]) {
      const ws = await connect('/direct');
      const nonce = crypto.randomBytes(12).toString('base64');
      const mac = crypto.createHmac('sha256', key).update('tcp:' + session + ':' + role + ':' + nonce).digest().subarray(0, 16).toString('base64');
      const ready = once(ws, 'message', {signal: AbortSignal.timeout(2000)});
      ws.send(JSON.stringify({role, session, nonce, mac}));
      assert.equal((await ready)[0].toString(), 'ok');
      ends.push(ws);
    }
    // a frame in parts (sealed packets: 'S', the type – MEDIA (3) first, PART (12) after it): each arrives as
    // it was sent, in order, the sound between them too
    const mediaKey = crypto.randomBytes(16);
    let counter = 0n;
    const sealed = (type, size, id = session, dir = 1) =>
      wire.seal(mediaKey, dir, type, id, ++counter, crypto.randomBytes(size - 30));
    const sent = [sealed(3, (64 << 10) + 62), sealed(12, (64 << 10) + 62), sealed(3, 700), sealed(12, (64 << 10) + 62), sealed(12, 5000)];
    const got = [];
    const all = new Promise(resolve => ends[1].on('message', bytes => { got.push(bytes); if (got.length === sent.length) resolve(); }));
    // A validly framed packet for another session must be discarded. If forwarded,
    // it will precede the expected packets on the same ordered WebSocket.
    ends[0].send(sealed(3, 700, (session + 1) >>> 0));
    for (const b of sent) ends[0].send(b);
    await Promise.race([all, new Promise((_, reject) => setTimeout(() => reject(new Error(got.length + ' of ' + sent.length + ' arrived')), 5000))]);
    assert.ok(sent.every((b, i) => Buffer.compare(got[i], b) === 0), 'the parts arrived changed or out of order');
    // a part with no frame start before it (on a new connection, say) is not passed on: the viewer would drop it
    // – here: the largest message passes both ways, one byte more closes the connection (either end)
    const largest = sealed(3, MAX, session, 2);
    const back = once(ends[0], 'message', {signal: AbortSignal.timeout(5000)});
    ends[1].send(largest);
    assert.ok(Buffer.compare((await back)[0], largest) === 0, 'a part-sized packet from the viewer passes');
    for (const end of ends) {
      const closed = once(end, 'close', {signal: AbortSignal.timeout(5000)});
      end.send(crypto.randomBytes(MAX + 1));
      const [why] = await closed;
      assert.ok(why === 1009 || why === 1006, 'a message of ' + (MAX + 1) + ' bytes: closed with ' + why);
    }
  } finally {
    for (const ws of clients) ws.terminate();
    await app.close();
  }
});

// Every ping is answered (the Mac app's WebSocket learns from the answer that it is open). A client that
// keeps pinging and never reads the answers must not make the server hold them: it is closed (Node), or
// no longer read (server-cpp: Beast answers one ping at a time, so its reading waits on the client).
test('a client that pings without reading cannot make the server hold the answers', {timeout: 60000}, async () => {
  const app = await signalingBackend({directPort: 0, host: '127.0.0.1', hostPassword: 'local'});
  const [address, port] = [app.address.slice(0, app.address.lastIndexOf(':')), Number(app.address.slice(app.address.lastIndexOf(':') + 1))];
  const ping = Buffer.alloc(2 + 4 + 125);
  ping[0] = 0x89; // FIN, ping
  ping[1] = 0x80 | 125; // masked (as from a client), 125 bytes: the most a ping may carry
  crypto.randomFillSync(ping, 2);
  const burst = Buffer.concat(Array.from({length: 512}, () => ping)); // 64 KiB: 512 pings
  const sleep = ms => new Promise(resolve => setTimeout(resolve, ms).unref());
  try {
    for (const route of ['/ws', '/direct']) {
      // a ping: answered
      const ws = new WebSocket('ws://' + app.address + route);
      ws.on('error', () => {});
      await once(ws, 'open', {signal: AbortSignal.timeout(3000)});
      const pong = once(ws, 'pong', {signal: AbortSignal.timeout(3000)});
      ws.ping(Buffer.from('open?'));
      assert.equal((await pong)[0].toString(), 'open?', route + ': the ping was not answered');
      ws.terminate();

      // pings without end, the answers never read
      const socket = net.connect(port, address);
      socket.on('error', () => {});
      await once(socket, 'connect', {signal: AbortSignal.timeout(3000)});
      socket.write('GET ' + route + ' HTTP/1.1\r\nHost: ' + app.address + '\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n' +
        'Sec-WebSocket-Key: ' + crypto.randomBytes(16).toString('base64') + '\r\nSec-WebSocket-Version: 13\r\n\r\n');
      const [answer] = await once(socket, 'data', {signal: AbortSignal.timeout(3000)});
      assert.match(answer.toString(), /^HTTP\/1\.1 101/, route + ': no WebSocket');
      socket.pause(); // never read again
      let closed = false, stopped = false, sent = 0;
      socket.on('close', () => { closed = true; });
      while (!closed && sent < 64 << 20) {
        if (!socket.write(burst)) {
          // our own sending backs up: the server reads no more – it has to stay so
          const drained = await Promise.race([once(socket, 'drain').then(() => true, () => true), sleep(1500).then(() => false)]);
          if (!drained && !closed) {
            stopped = true;
            break;
          }
        }
        sent += burst.length;
        await new Promise(setImmediate);
      }
      socket.destroy();
      assert.ok(closed || stopped, route + ': the server read ' + (sent >> 20) + ' MiB of pings (' + sent / ping.length + ') while its answers went unread, and neither closed nor paused');
    }
  } finally {
    await app.close();
  }
});
