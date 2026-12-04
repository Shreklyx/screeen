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

test('the /direct WebSocket takes whole frames only after the session proof', {timeout: 30000}, async () => {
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
  try {
    // a stranger: a first message bigger than any proof is refused before the server holds it
    for (const size of [(64 << 10) + 1, 8 << 20]) {
      const stranger = await connect('/direct');
      const closed = once(stranger, 'close', {signal: AbortSignal.timeout(5000)});
      stranger.send(crypto.randomBytes(size));
      // 1009: too big; 1006: the server closed the connection while the rest was still coming (server-cpp)
      // – not 1008 (auth), which comes only once the whole message has been taken
      const [why] = await closed;
      assert.ok(why === 1009 || why === 1006, size + ' bytes before the proof: closed with ' + why);
    }
    // the two ends of a session: after the proof a message may be a whole 4K frame (here 34 MB)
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
    const frame = crypto.randomBytes(3840 * 2160 * 4 + 13 + 64);
    const arrived = once(ends[1], 'message', {signal: AbortSignal.timeout(10000)});
    ends[0].send(frame);
    const [bytes, binary] = await arrived;
    assert.equal(binary, true);
    assert.ok(Buffer.compare(bytes, frame) === 0, 'the frame arrived changed');
    // only the sharer (role 1) sends frames: the viewer's packets are small, and its connection keeps the
    // small limit – a proven viewer cannot make the server (or the sharer) take a frame-sized message
    const small = crypto.randomBytes(64 << 10);
    const back = once(ends[0], 'message', {signal: AbortSignal.timeout(5000)});
    ends[1].send(small);
    assert.ok(Buffer.compare((await back)[0], small) === 0, 'a 64 KiB packet from the viewer passes');
    const viewerClosed = once(ends[1], 'close', {signal: AbortSignal.timeout(5000)});
    ends[1].send(crypto.randomBytes((64 << 10) + 1));
    const [why] = await viewerClosed;
    assert.ok(why === 1009 || why === 1006, 'a viewer\'s 64 KiB + 1 message: closed with ' + why);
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
