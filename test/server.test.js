import { test, before, after } from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import WebSocket from 'ws';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { signalingBackend } from './signaling-backend.js';
import { turnCredentials } from '../server/server.js';

let app;
let base;

before(async () => {
  app = await signalingBackend({ port: 0, hostPassword: 'titok123', turnSecret: 's3cret', turnHost: 'example.test', turnPort: 3478, trustProxy: false });
  base = app.address;
});

after(() => app.close());

/** Opens a signaling socket and collects messages. */
async function client(headers = {}, at = base) {
  const ws = new WebSocket(`ws://${at}/ws`, { headers: { Origin: `http://${at}`, ...headers } });
  const inbox = [];
  const waiters = [];
  ws.on('message', (raw) => {
    const msg = JSON.parse(raw.toString());
    const i = waiters.findIndex((w) => w.pred(msg));
    if (i >= 0) waiters.splice(i, 1)[0].resolve(msg);
    else inbox.push(msg);
  });
  await new Promise((resolve, reject) => {
    ws.once('open', resolve);
    ws.once('error', reject);
  });
  return {
    ws,
    send: (m) => ws.send(JSON.stringify(m)),
    next(pred = () => true, ms = 2000) {
      const i = inbox.findIndex(pred);
      if (i >= 0) return Promise.resolve(inbox.splice(i, 1)[0]);
      return new Promise((resolve, reject) => {
        const w = { pred, resolve };
        waiters.push(w);
        setTimeout(() => {
          const k = waiters.indexOf(w);
          if (k >= 0) {
            waiters.splice(k, 1);
            reject(new Error('timeout waiting for message'));
          }
        }, ms);
      });
    },
    nothing(pred = () => true, ms = 300) {
      return new Promise((resolve, reject) => {
        const w = { pred, resolve: (m) => reject(new Error(`unexpected ${JSON.stringify(m)}`)) };
        waiters.push(w);
        setTimeout(() => {
          waiters.splice(waiters.indexOf(w), 1);
          resolve();
        }, ms);
      });
    },
    close: () => ws.close(),
  };
}

const profile = 'slp1-flac-f32-v1';
const negotiated = { profile, codec: 'SLP1', session: 'picture1' };

const is = (t) => (m) => m.t === t;

test('serves the page with security headers', async () => {
  const res = await fetch(`http://${base}/`);
  assert.equal(res.status, 200);
  assert.match(res.headers.get('content-type'), /text\/html/);
  assert.match(res.headers.get('content-security-policy'), /script-src 'self' 'wasm-unsafe-eval'/); // ss-web.wasm
  assert.match(res.headers.get('permissions-policy'), /display-capture=\(self\)/);
  assert.match(res.headers.get('permissions-policy'), /microphone=\(self\)/); // audio source picker
  assert.equal((await fetch(`http://${base}/app.js`)).status, 200);
  for (const f of ['/account.js', '/direct-web.js', '/direct-audio.js', '/capture-audio.js', '/room-key.js', '/remote-control.js', '/ss-web.js']) assert.equal((await fetch(`http://${base}${f}`)).status, 200, f);
  // every script the page loads is served
  const page = await (await fetch(`http://${base}/`)).text();
  for (const [, src] of page.matchAll(/<script src="([^"]+)"/g)) assert.equal((await fetch(`http://${base}/${src}`)).status, 200, src);
  const wasm = await fetch(`http://${base}/ss-web.wasm`);
  assert.equal(wasm.headers.get('content-type'), 'application/wasm');
  assert.ok(WebAssembly.validate(new Uint8Array(await wasm.arrayBuffer())));
  assert.equal((await fetch(`http://${base}/../server/server.js`)).status, 404);
  assert.equal((await fetch(`http://${base}/server/server.js`)).status, 404);
  assert.equal((await fetch(`http://${base}/healthz`)).status, 200);
});

test('serves the home-screen app manifest and icons', async () => {
  const manifest = await fetch(`http://${base}/manifest.webmanifest`);
  assert.equal(manifest.status, 200);
  assert.match(manifest.headers.get('content-type'), /application\/manifest\+json/);
  const m = await manifest.json();
  assert.equal(m.display, 'standalone');
  for (const icon of m.icons) {
    const res = await fetch(`http://${base}${icon.src}`);
    assert.equal(res.status, 200, icon.src);
    assert.equal(res.headers.get('content-type'), 'image/png');
  }
  const apple = await fetch(`http://${base}/apple-touch-icon.png`);
  assert.equal(apple.status, 200);
  assert.deepEqual([...new Uint8Array(await apple.arrayBuffer()).slice(1, 4)], [0x50, 0x4e, 0x47]); // "PNG"
});

test('odd request lines do not crash the server', async () => {
  const net = await import('node:net');
  const [host, port] = base.split(':');
  const reply = await new Promise((resolve, reject) => {
    const sock = net.connect(Number(port), host, () => sock.write('GET // HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n'));
    let data = '';
    sock.on('data', (d) => { data += d; });
    sock.on('end', () => resolve(data));
    sock.on('error', reject);
  });
  assert.match(reply, /^HTTP\/1\.1 (400|404)/);
  assert.equal((await fetch(`http://${base}/healthz`)).status, 200);
});

test('relay only forwards the expected message types – no WebRTC ones', async () => {
  const h = await client();
  h.send({ t: 'host', password: 'titok123' });
  const { code } = await h.next(is('hosted'));
  const v = await client();
  v.send({ t: 'join', code });
  const { id } = await v.next(is('joined'));
  await h.next(is('viewer'));
  v.send({ t: 'signal', to: 'host', data: { type: 'offer', sdp: 'x' } });
  v.send({ t: 'signal', to: 'host', data: { type: 'direct-answer', pub: 'y'.repeat(40 * 1024) } });
  v.send({ t: 'signal', to: 'host', data: { type: 'answer', sdp: 'y' } });
  v.send({ t: 'signal', to: 'host', data: { type: 'candidate', candidate: {} } });
  h.send({ t: 'signal', to: id, data: { type: 'offer', sdp: 'z' } });
  h.send({ t: 'signal', to: id, data: { type: 'candidate', candidate: {} } });
  h.send({ t: 'signal', to: id, data: { type: 'direct-answer', pub: 'z' } });
  await h.nothing((m) => m.t === 'signal');
  await v.nothing((m) => m.t === 'signal');
  v.send({ t: 'signal', to: 'host', data: { type: 'recall' } });
  assert.deepEqual((await h.next(is('signal'))).data, { type: 'recall' });
  h.send({ t: 'close' });
  h.close();
  v.close();
});

test('rejects WebSocket connections from other sites, accepts the apps (they send no Origin)', async () => {
  await assert.rejects(client({ Origin: 'https://evil.example' }));
  await assert.rejects(client({ Origin: 'app://screenshare' })); // (the old Electron app's – gone)
  const app = await client();
  app.close();
});

test('hosting needs the password', async () => {
  const c = await client();
  c.send({ t: 'host', password: 'rossz' });
  assert.deepEqual(await c.next(), { t: 'error', code: 'auth' });
  c.send({ t: 'host' });
  assert.deepEqual(await c.next(), { t: 'error', code: 'auth' });
  c.close();
});

test('full host/viewer flow with relay, state and close', async () => {
  const h = await client();
  h.send({ t: 'host', password: 'titok123' });
  const hosted = await h.next(is('hosted'));
  assert.match(hosted.code, /^[a-z0-9]{6}$/);
  assert.ok(hosted.token.length > 20);
  const turn = hosted.iceServers.find((s) => s.username);
  assert.ok(turn.urls.some((u) => u.startsWith('turn:example.test:3478')));

  const v = await client();
  v.send({ t: 'join', code: hosted.code.toUpperCase(), caps: { H264: { supported: true, hw: true }, junk: 1, surround: true, direct: true, profile } });
  const joined = await v.next(is('joined'));
  assert.equal(joined.hostPresent, true);
  const announced = await h.next(is('viewer'));
  assert.equal(announced.id, joined.id);
  assert.deepEqual(announced.caps, { surround: true, direct: true, profile });
  assert.equal((await v.next(is('count'))).n, 1);

  h.send({ t: 'direct', to: joined.id, profile, session: negotiated.session });
  const granted = await h.next(is('direct'));
  await v.next(is('direct'));
  const offer = { type: 'direct-offer', ...negotiated, pub: 'x', udp: granted.session };
  const answer = { type: 'direct-answer', ...negotiated, pub: 'y' };
  h.send({ t: 'signal', to: joined.id, data: offer });
  assert.deepEqual(await v.next(is('signal')), { t: 'signal', from: 'host', data: offer });
  v.send({ t: 'signal', to: 'host', data: answer });
  assert.deepEqual(await h.next(is('signal')), { t: 'signal', from: joined.id, data: answer });

  h.send({ t: 'state', live: true });
  assert.deepEqual(await v.next(is('state')), { t: 'state', live: true });

  // a second viewer cannot talk to the first one, and viewers cannot change state
  const v2 = await client();
  v2.send({ t: 'join', code: hosted.code, caps: { surround: 'yes' } });
  const joined2 = await v2.next(is('joined'));
  assert.deepEqual((await h.next(is('viewer'))).caps, {});
  v2.send({ t: 'signal', to: joined.id, data: { type: 'direct-offer', pub: 'evil' } });
  v2.send({ t: 'state', live: false });
  await v.nothing((m) => m.t === 'signal' || m.t === 'state');

  v2.close();
  assert.equal((await h.next((m) => m.t === 'viewer-left')).id, joined2.id);

  h.send({ t: 'close' });
  assert.equal((await v.next(is('closed'))).reason, 'closed');
  v.send({ t: 'join', code: hosted.code });
  assert.deepEqual(await v.next(is('error')), { t: 'error', code: 'notfound' });
  h.close();
  v.close();
});

test('session types: a watching room has no pairing or control path; a control room lets in only devices', async () => {
  const dev = () => crypto.randomBytes(32).toString('base64');
  // a watching room (the default): guests watch; pairing messages go nowhere
  const h = await client();
  h.send({ t: 'host', password: 'titok123' });
  const hosted = await h.next(is('hosted'));
  assert.equal(hosted.kind, 'screen');
  const guest = await client();
  guest.send({ t: 'join', code: hosted.code, device: dev() });
  const g = await guest.next(is('joined'));
  assert.equal(g.kind, 'screen');
  await h.next(is('viewer'));
  guest.send({ t: 'signal', to: 'host', data: { type: 'pair-request', pub: dev() } });
  await h.nothing(is('signal'));
  h.send({ t: 'signal', to: g.id, data: { type: 'pair-ok' } });
  await guest.nothing(is('signal'));

  // the sharer makes it a remote desktop room: those in it without a device go
  const plain = await client();
  plain.send({ t: 'join', code: hosted.code });
  await plain.next(is('joined'));
  await h.next(is('viewer'));
  const h2 = await client();
  h2.send({ t: 'host', resume: { code: hosted.code, token: hosted.token }, kind: 'remote' });
  assert.equal((await h2.next(is('hosted'))).kind, 'remote');
  assert.equal((await plain.next(is('closed'))).reason, 'kind');

  // a guest's code without a device, or with a malformed one: refused
  const late = await client();
  late.send({ t: 'join', code: hosted.code });
  assert.deepEqual(await late.next(is('error')), { t: 'error', code: 'device' });
  late.send({ t: 'join', code: hosted.code, device: 'not-a-key' });
  assert.deepEqual(await late.next(is('error')), { t: 'error', code: 'device' });

  // a device comes in; pairing messages pass both ways, only here
  const phoneKey = dev();
  const phone = await client();
  phone.send({ t: 'join', code: hosted.code, device: phoneKey });
  const p = await phone.next(is('joined'));
  assert.equal(p.kind, 'remote');
  await h2.next((m) => m.t === 'viewer' && m.id === p.id);
  phone.send({ t: 'signal', to: 'host', data: { type: 'pair-request', pub: phoneKey } });
  assert.equal((await h2.next(is('signal'))).data.type, 'pair-request');
  h2.send({ t: 'signal', to: p.id, data: { type: 'pair-no' } });
  assert.equal((await phone.next(is('signal'))).data.type, 'pair-no');
  // a viewer cannot send the sharer's answer
  phone.send({ t: 'signal', to: 'host', data: { type: 'pair-ok' } });
  await h2.nothing(is('signal'));
  for (const c of [h, h2, guest, plain, late, phone]) c.close();
});

test('host can resume the room with its token after a reconnect', async () => {
  const h = await client();
  h.send({ t: 'host', password: 'titok123' });
  const hosted = await h.next(is('hosted'));
  const v = await client();
  v.send({ t: 'join', code: hosted.code });
  const joined = await v.next(is('joined'));

  h.close();
  await v.next(is('host-away'));

  const h2 = await client();
  h2.send({ t: 'host', resume: { code: hosted.code, token: 'wrong' }, password: 'nope' });
  assert.deepEqual(await h2.next(is('error')), { t: 'error', code: 'auth' });
  h2.send({ t: 'host', resume: { code: hosted.code, token: hosted.token } });
  const resumed = await h2.next(is('hosted'));
  assert.equal(resumed.code, hosted.code);
  assert.deepEqual(resumed.viewers.map((x) => x.id), [joined.id]);
  await v.next(is('host-back'));
  h2.send({ t: 'close' });
  await v.next(is('closed'));
  h2.close();
  v.close();
});

test('unknown room and malformed messages', async () => {
  const c = await client();
  c.send({ t: 'join', code: 'zzzzzz' });
  assert.deepEqual(await c.next(), { t: 'error', code: 'notfound' });
  c.ws.send('not json');
  c.send({ t: 'constructor' });
  c.send({ t: '__proto__' });
  c.send({ t: 'signal', to: 'host', data: 'x' });
  await c.nothing();
  c.close();
});

test('turn credentials follow the TURN REST API scheme', () => {
  const { username, credential } = turnCredentials('secret', 60, 1_000_000, 'abc');
  assert.equal(username, '1060:abc');
  assert.notEqual(turnCredentials('secret').username, turnCredentials('secret').username);
  assert.equal(credential, crypto.createHmac('sha1', 'secret').update(username).digest('base64'));
});

test('password guessing is rate limited per IP', async () => {
  const c = await client();
  let last;
  for (let i = 0; i < 12; i++) {
    c.send({ t: 'host', password: `guess${i}` });
    last = await c.next();
  }
  assert.deepEqual(last, { t: 'error', code: 'rate' });
  c.send({ t: 'host', password: 'titok123' });
  assert.deepEqual(await c.next(), { t: 'error', code: 'rate' });
  c.close();
});

test('direct mode: the host gets a UDP session for an app viewer; it ends when the viewer leaves', async () => {
  // a free UDP port for the relay
  const { default: dgram } = await import('node:dgram');
  const probe = dgram.createSocket('udp4');
  await new Promise((r) => probe.bind(0, '127.0.0.1', r));
  const directPort = probe.address().port;
  probe.close();
  const app2 = await signalingBackend({ port: 0, host: '127.0.0.1', hostPassword: 'titok123', turnSecret: '', directPort });
  assert.equal(app2.relayPort, directPort);
  const saved = base;
  base = app2.address;
  try {
    const h = await client();
    h.send({ t: 'host', password: 'titok123' });
    const { code, codecs } = await h.next(is('hosted'));
    // the sharer learns which pictures this server negotiates (an older one: none listed – H.265 needs an update)
    assert.deepEqual(codecs, ['HEVC', 'SLP1', 'SLP2']);
    const browser = await client();
    browser.send({ t: 'join', code, caps: { direct: 'yes' } });
    const b = await browser.next(is('joined'));
    assert.deepEqual((await h.next(is('viewer'))).caps, {});
    h.send({ t: 'direct', to: b.id });
    assert.equal((await browser.next(is('signal'))).data.why, 'profile');
    assert.equal((await h.next(is('signal'))).data.why, 'profile');
    assert.equal(await app2.sessions(), 0);
    await browser.nothing(is('direct'));
    await h.nothing(is('direct'));

    const v = await client();
    v.send({ t: 'join', code, caps: { direct: true, profile } });
    const { id } = await v.next(is('joined'));
    assert.deepEqual((await h.next(is('viewer'))).caps, { direct: true, profile });
    v.send({ t: 'direct', to: id }); // only the host may ask
    await v.nothing(is('direct'));
    h.send({ t: 'direct', to: id, profile, session: negotiated.session });
    const forHost = await h.next(is('direct'));
    const forViewer = await v.next(is('direct'));
    assert.equal(forHost.viewer, id);
    assert.equal(forHost.session, forViewer.session);
    assert.equal(forHost.secret, forViewer.secret);
    assert.equal(forViewer.port, directPort);
    assert.equal(Buffer.from(forViewer.secret, 'base64').length, 16);
    assert.equal(await app2.sessions(), 1);
    // asking again replaces the session
    h.send({ t: 'direct', to: id, profile, session: negotiated.session });
    const fresh = await h.next(is('direct'));
    await v.next(is('direct'));
    assert.equal(await app2.sessions(), 1);
    const offer = { type: 'direct-offer', pub: 'x', udp: fresh.session, ...negotiated };
    const answer = { type: 'direct-answer', pub: 'y', ...negotiated };
    h.send({ t: 'signal', to: id, data: { ...offer, codec: 'H264' } });
    assert.equal((await v.next(is('signal'))).data.type, 'unsupported');
    assert.equal((await h.next(is('signal'))).data.why, 'profile');
    h.send({ t: 'signal', to: id, data: offer });
    assert.equal((await v.next(is('signal'))).data.type, 'direct-offer');
    v.send({ t: 'signal', to: 'host', data: { ...answer, session: 'stale' } });
    await h.nothing(is('signal'));
    v.send({ t: 'signal', to: 'host', data: { ...answer, profile: null } });
    assert.equal((await h.next(is('signal'))).data.type, 'direct-fail');
    assert.equal((await v.next(is('signal'))).data.type, 'unsupported');
    h.send({ t: 'signal', to: id, data: offer });
    await v.next(is('signal'));
    v.send({ t: 'signal', to: 'host', data: answer });
    assert.equal((await h.next(is('signal'))).data.type, 'direct-answer');
    v.send({ t: 'signal', to: 'host', data: { type: 'direct-fail' } });
    assert.equal((await h.next(is('signal'))).data.type, 'direct-fail');

    // H.265: a viewer lists every profile it plays (unknown ones dropped, at most four); the sharer picks one
    // for the session, and the offer and the answer have to say that one
    const hevc = { profile: 'hevc-flac-f32-v1', codec: 'HEVC', session: 'picture2' };
    const v2 = await client();
    v2.send({ t: 'join', code, caps: { direct: true, profile, profiles: ['hevc-flac-f32-v1', 'h264-x', profile, 'hevc-flac-f32-v1', 7] } });
    const { id: id2 } = await v2.next(is('joined'));
    assert.deepEqual((await h.next(is('viewer'))).caps, { direct: true, profile, profiles: ['hevc-flac-f32-v1', profile] });
    h.send({ t: 'direct', to: id2, profile: hevc.profile, session: hevc.session });
    const hevcSession = await h.next(is('direct'));
    await v2.next(is('direct'));
    const hevcOffer = { type: 'direct-offer', pub: 'x', udp: hevcSession.session, ...hevc };
    h.send({ t: 'signal', to: id2, data: { ...hevcOffer, profile, codec: 'SLP1' } }); // not the session's profile
    assert.equal((await v2.next(is('signal'))).data.type, 'unsupported');
    assert.equal((await h.next(is('signal'))).data.why, 'profile');
    h.send({ t: 'signal', to: id2, data: hevcOffer });
    assert.equal((await v2.next(is('signal'))).data.type, 'direct-offer');
    v2.send({ t: 'signal', to: 'host', data: { type: 'direct-answer', pub: 'y', ...hevc } });
    assert.equal((await h.next(is('signal'))).data.type, 'direct-answer');
    // a viewer that plays only the lossless profile (an older one) gets no H.265 session
    h.send({ t: 'direct', to: id, profile: hevc.profile, session: 'picture3' });
    assert.equal((await v.next(is('signal'))).data.why, 'profile');
    assert.equal((await h.next(is('signal'))).data.why, 'profile');
    await v.nothing(is('direct'));
    // Opus sound (the apps' gaming sessions): a viewer that lists it may get it; one that does not (v2) never
    const opus = { profile: 'hevc-opus-v1', codec: 'HEVC', session: 'picture4' };
    const v3 = await client();
    v3.send({ t: 'join', code, caps: { direct: true, profile, profiles: ['hevc-opus-v1', 'hevc-flac-f32-v1', 'opus-x', profile] } });
    const { id: id3 } = await v3.next(is('joined'));
    assert.deepEqual((await h.next(is('viewer'))).caps, { direct: true, profile, profiles: ['hevc-opus-v1', 'hevc-flac-f32-v1', profile] });
    h.send({ t: 'direct', to: id2, profile: opus.profile, session: 'picture5' });
    assert.equal((await v2.next(is('signal'))).data.why, 'profile');
    assert.equal((await h.next(is('signal'))).data.why, 'profile');
    h.send({ t: 'direct', to: id3, profile: opus.profile, session: opus.session });
    const opusSession = await h.next(is('direct'));
    await v3.next(is('direct'));
    const opusOffer = { type: 'direct-offer', pub: 'x', udp: opusSession.session, ...opus };
    h.send({ t: 'signal', to: id3, data: { ...opusOffer, profile: 'hevc-flac-f32-v1' } }); // FLAC instead: not the session's
    assert.equal((await v3.next(is('signal'))).data.type, 'unsupported');
    assert.equal((await h.next(is('signal'))).data.why, 'profile');
    h.send({ t: 'signal', to: id3, data: opusOffer });
    assert.equal((await v3.next(is('signal'))).data.type, 'direct-offer');
    v3.send({ t: 'signal', to: 'host', data: { type: 'direct-answer', pub: 'y', ...opus } });
    assert.equal((await h.next(is('signal'))).data.type, 'direct-answer');
    v3.close();
    await h.next(is('viewer-left'));
    v2.close();
    await h.next(is('viewer-left'));

    v.close();
    await h.next(is('viewer-left'));
    assert.equal(await app2.sessions(), 0);
    h.send({ t: 'close' });
    h.close();
    browser.close();
  } finally {
    base = saved;
    await app2.close();
  }
});

/* ------------------------------------------------------------ the room's chat */

// each on a server of its own: the tests above used up this address's password and join limits
let chatApp = null;
async function chatServer() {
  chatApp = await signalingBackend({ port: 0, hostPassword: 'titok123', turnSecret: '', turnHost: '', trustProxy: false });
  base = chatApp.address;
}
const mainBase = () => app.address;
async function chatTest(name, fn) {
  test(name, async () => {
    await chatServer();
    try {
      await fn();
    } finally {
      base = mainBase();
      await chatApp.close();
    }
  });
}

/** A room: the sharer and `n` viewers (joined with the given names, if any). */
async function room(n, names = []) {
  const h = await client();
  h.send({ t: 'host', password: 'titok123' });
  const hosted = await h.next(is('hosted'));
  const viewers = [];
  for (let i = 0; i < n; i++) {
    const v = await client();
    v.send({ t: 'join', code: hosted.code, ...(names[i] !== undefined ? { name: names[i] } : {}) });
    v.joined = await v.next(is('joined'));
    await h.next(is('viewer'));
    viewers.push(v);
  }
  const close = () => {
    for (const v of viewers) v.close();
    h.send({ t: 'close' });
    h.close();
  };
  return { h, hosted, viewers, close };
}

chatTest('chat: everyone in the room gets every message, with the sender\'s name', async () => {
  const r = await room(2);
  const [a, b] = r.viewers;
  assert.equal(r.hosted.name, 'Megosztó');
  assert.equal(a.joined.name, 'Néző 1');
  assert.equal(b.joined.name, 'Néző 2');
  a.send({ t: 'chat', text: 'Szia!' });
  for (const c of [r.h, a, b]) {
    const m = await c.next(is('chat'));
    assert.equal(m.from, a.joined.id);
    assert.equal(m.name, 'Néző 1');
    assert.equal(m.text, 'Szia!');
    assert.ok(Math.abs(m.at - Date.now()) < 5000);
  }
  r.h.send({ t: 'chat', text: 'Indul a film' });
  for (const c of [r.h, a, b]) {
    const m = await c.next(is('chat'));
    assert.equal(m.from, 'host');
    assert.equal(m.name, 'Megosztó');
  }
  r.close();
});

chatTest('chat: names given at joining, changed later, cleaned', async () => {
  const r = await room(1, [' ‮Anna‬   K. ']);
  const [v] = r.viewers;
  assert.equal(v.joined.name, 'Anna K.');
  v.send({ t: 'name', name: 'Béla' });
  assert.deepEqual(await r.h.next(is('viewer-name')), { t: 'viewer-name', id: v.joined.id, name: 'Béla' });
  v.send({ t: 'chat', text: 'hali' });
  assert.equal((await v.next(is('chat'))).name, 'Béla');
  v.send({ t: 'name', name: 'x'.repeat(40) });
  assert.equal((await r.h.next(is('viewer-name'))).name, 'x'.repeat(24));
  v.send({ t: 'name', name: ' \n ' }); // nothing left: ignored
  await r.h.nothing(is('viewer-name'));
  r.h.send({ t: 'name', name: 'Tamás' });
  r.h.send({ t: 'chat', text: 'ok' });
  assert.equal((await v.next(is('chat'))).name, 'Tamás');
  r.close();
});

chatTest('chat: text cleaned and capped, empty ones dropped, only in a room', async () => {
  const r = await room(1);
  const [v] = r.viewers;
  v.send({ t: 'chat', text: 'egy\nkettő\t három\u0000' });
  assert.equal((await v.next(is('chat'))).text, 'egy kettő három');
  v.send({ t: 'chat', text: 'é'.repeat(600) });
  assert.equal((await v.next(is('chat'))).text, 'é'.repeat(500));
  v.send({ t: 'chat', text: '   ' });
  v.send({ t: 'chat', text: 42 });
  await v.nothing(is('chat'));
  const outsider = await client();
  outsider.send({ t: 'chat', text: 'kívülről' });
  await r.h.nothing(is('chat'));
  outsider.close();
  r.close();
});

chatTest('chat: too fast is refused, then it goes again', async () => {
  const r = await room(1);
  const [v] = r.viewers;
  for (let i = 0; i < 7; i++) v.send({ t: 'chat', text: `m${i}` });
  for (let i = 0; i < 5; i++) assert.equal((await r.h.next(is('chat'))).text, `m${i}`);
  await v.next(is('chat-limit'));
  await r.h.nothing(is('chat'));
  await new Promise((res) => setTimeout(res, 1100));
  v.send({ t: 'chat', text: 'újra' });
  assert.equal((await r.h.next(is('chat'))).text, 'újra');
  r.close();
});

chatTest('chat: those who come later get the last 50 messages; the sharer too, coming back', async () => {
  const r = await room(11);
  // eleven viewers, five each (each one's burst): 55 messages
  for (const [i, v] of r.viewers.entries()) for (let k = 0; k < 5; k++) v.send({ t: 'chat', text: `${i}-${k}` });
  for (let n = 0; n < 55; n++) await r.h.next(is('chat'));
  const late = await client();
  late.send({ t: 'join', code: r.hosted.code });
  const { chat } = await late.next(is('joined'));
  assert.equal(chat.length, 50);
  assert.deepEqual(chat.map((m) => m.id), Array.from({ length: 50 }, (_, i) => i + 6));
  assert.ok(chat.every((m) => typeof m.text === 'string' && m.name && m.from && !('t' in m)));
  // the sharer's connection drops and it takes the room back: the chat is there
  r.h.ws.terminate();
  const h2 = await client();
  h2.send({ t: 'host', password: 'titok123', resume: { code: r.hosted.code, token: r.hosted.token } });
  const back = await h2.next(is('hosted'));
  assert.equal(back.code, r.hosted.code);
  assert.equal(back.chat.length, 50);
  assert.equal(back.viewers.length, 12);
  assert.ok(back.viewers.every((v) => /^Néző \d+$/.test(v.name)));
  late.close();
  for (const v of r.viewers) v.close();
  h2.send({ t: 'close' });
  h2.close();
});

/* ---- rooms that last: across a restart, permanent ones with an entry password */

async function startServer(dataDir) {
  const a = await signalingBackend({ port: 0, hostPassword: 'titok123', turnSecret: 's3cret', turnHost: 'example.test', turnPort: 3478, trustProxy: false, dataDir });
  return { app: a, at: a.address };
}

// Each restart uses the same files but fresh connections. Clean up even on a failed assertion.
function roomStore(t) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'ss-rooms-'));
  const dir = path.join(root, 'data');
  fs.mkdirSync(dir);
  const sockets = [];
  let server;
  async function stop() {
    for (const c of sockets.splice(0)) c.close();
    if (server) await server.app.close();
    server = null;
  }
  t.after(async () => {
    try { await stop(); } finally { fs.rmSync(root, { recursive: true, force: true }); }
  });
  return {
    dir,
    file: path.join(dir, 'rooms.json'),
    stop,
    async start() { await stop(); server = await startServer(dir); },
    async connect() {
      const c = await client({}, server.at);
      sockets.push(c);
      return c;
    },
  };
}

async function expectError(c, msg, code) {
  c.send(msg);
  assert.deepEqual(await c.next(m => ['error', 'hosted', 'joined'].includes(m.t)), { t: 'error', code });
}

test('a room keeps its code when the server starts again: the sharer takes it back with its token', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', password: 'titok123', access: 'private' });
  const hosted = await h.next(is('hosted'));
  assert.equal(hosted.permanent, false);
  const { code, token } = hosted;

  await store.start();
  const v = await store.connect();
  await expectError(v, { t: 'join', code }, 'notfound'); // hidden until its sharer comes back
  const h2 = await store.connect();
  await expectError(h2, { t: 'host', resume: { code, token: 'wrong' } }, 'auth');
  h2.send({ t: 'host', resume: { code, token } });
  assert.equal((await h2.next(is('hosted'))).code, code);
  await expectError(v, { t: 'join', code }, 'access');
  v.send({ t: 'join', code, access: 'private' });
  await v.next(is('joined'));
  h2.send({ t: 'close' });
  await v.next(is('closed'));
  await store.start();
  await expectError(await store.connect(), { t: 'host', resume: { code, token } }, 'auth');
});

test('a permanent room keeps its password and survives host departure until explicitly forgotten', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', password: 'titok123', permanent: true, access: 'mozi-este' });
  const hosted = await h.next(is('hosted'));
  assert.equal(hosted.permanent, true);
  assert.equal(hosted.access, true);
  const { code, token } = hosted;
  const resume = { code, token };
  const saved = fs.readFileSync(store.file, 'utf8');
  assert.ok(!saved.includes('mozi-este'), 'only its hash is kept');
  assert.ok(!saved.includes(token), 'no bearer token in the room store');
  const v = await store.connect();
  await expectError(v, { t: 'join', code }, 'access');
  await expectError(v, { t: 'join', code, access: 'rossz' }, 'access');
  v.send({ t: 'join', code, access: 'mozi-este' });
  await v.next(is('joined'));
  // its sharer's line breaks: the viewer waits for it (that ends nothing)
  h.close();
  await v.next(is('host-away'));

  await store.start();
  const v2 = await store.connect();
  v2.send({ t: 'join', code, access: 'mozi-este' });
  assert.equal((await v2.next(is('joined'))).hostPresent, false);
  const h2 = await store.connect();
  h2.send({ t: 'host', resume });
  assert.equal((await h2.next(is('hosted'))).code, code);
  await v2.next(is('host-back'));
  const other = await store.connect();
  other.send({ t: 'host', password: 'titok123', permanent: true });
  const kept = await other.next(is('hosted'));
  assert.equal(hosted.closeAck, true);
  h2.send({ t: 'close', forget: true, ack: true });
  await h2.next(is('close-ok'));
  await v2.next(is('closed'));
  await expectError(v2, { t: 'host', resume }, 'auth');

  await store.start();
  const v3 = await store.connect();
  await expectError(v3, { t: 'join', code, access: 'mozi-este' }, 'notfound');
  await expectError(v3, { t: 'host', resume }, 'auth');
  v3.send({ t: 'host', resume: { code: kept.code, token: kept.token } });
  assert.equal((await v3.next(is('hosted'))).code, kept.code, 'other tokens still work');
});

test('a permanent room: a pause keeps its viewers; whoever was sent out does not see the next sharing by itself', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', password: 'titok123', permanent: true });
  const { code, token } = await h.next(is('hosted'));
  const v = await store.connect();
  const broken = await store.connect();
  v.send({ t: 'join', code });
  broken.send({ t: 'join', code });
  assert.equal((await v.next(is('joined'))).epoch, 0);
  const { epoch } = await broken.next(is('joined'));

  // paused: they stay, and see it go on
  for (const live of [true, false, true]) {
    h.send({ t: 'state', live });
    assert.equal((await v.next(is('state'))).live, live);
  }
  await v.nothing(is('closed'), 50);

  // everyone out (one viewer's line happens to be broken just then: its app would come back by itself)
  broken.close();
  await h.next(is('viewer-left'));
  h.send({ t: 'dismiss', ack: true });
  await h.next(is('dismiss-ok'));
  assert.equal((await v.next(is('closed'))).reason, 'dismissed');
  assert.equal((await h.next(m => m.t === 'count' && m.n === 0)).n, 0);
  h.send({ t: 'state', live: false });
  h.send({ t: 'state', live: true });
  await v.nothing(m => ['state', 'host-back', 'direct', 'signal'].includes(m.t), 100);
  await expectError(await store.connect(), { t: 'join', code, epoch }, 'dismissed');
  // whoever opens the room again is welcome (and no other error is hidden by it)
  v.send({ t: 'join', code });
  assert.equal((await v.next(is('joined'))).epoch, 1);
  await expectError(await store.connect(), { t: 'join', code: 'zzzzzz', epoch: 0 }, 'notfound');

  // the sharing ended (the permanent room stays): out too, and after a restart of the server as well
  h.send({ t: 'close', ack: true });
  await h.next(is('close-ok'));
  assert.equal((await v.next(is('closed'))).reason, 'closed');
  await store.start();
  const h2 = await store.connect();
  h2.send({ t: 'host', resume: { code, token } });
  assert.deepEqual((await h2.next(is('hosted'))).viewers, []);
  for (const old of [0, 1]) await expectError(await store.connect(), { t: 'join', code, epoch: old }, 'dismissed');
  const back = await store.connect();
  back.send({ t: 'join', code, epoch: 2 });
  assert.equal((await back.next(is('joined'))).epoch, 2);
  // (a viewer cannot send anyone out)
  back.send({ t: 'dismiss', ack: true });
  await back.nothing(is('dismiss-ok'), 50);
  await h2.nothing(is('viewer-left'), 50);
});

test('everyone sent out: also while the room cannot be saved (and it is saved later)', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  const v = await store.connect();
  h.send({ t: 'host', password: 'titok123', permanent: true });
  const { code } = await h.next(is('hosted'));
  v.send({ t: 'join', code });
  await v.next(is('joined'));
  const backup = store.dir + '.saved';
  fs.renameSync(store.dir, backup);
  fs.writeFileSync(store.dir, '');
  try {
    h.send({ t: 'dismiss', ack: true });
    await h.next(is('dismiss-ok'));
    assert.equal((await v.next(is('closed'))).reason, 'dismissed');
    await expectError(v, { t: 'join', code, epoch: 0 }, 'dismissed');
  } finally {
    fs.unlinkSync(store.dir);
    fs.renameSync(backup, store.dir);
  }
});

test('failed writes reject creation, password changes and deletion without changing the live room', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  const v = await store.connect();
  h.send({ t: 'host', password: 'titok123', permanent: true, access: 'old' });
  const { code, token } = await h.next(is('hosted'));
  const resume = { code, token };

  // A regular file blocks all writes, including when the test runs as root.
  const backup = store.dir + '.saved';
  fs.renameSync(store.dir, backup);
  fs.writeFileSync(store.dir, '');
  try {
    await expectError(v, { t: 'host', password: 'titok123', permanent: true }, 'storage');
    await expectError(h, { t: 'host', resume, access: 'new' }, 'storage');
    await expectError(h, { t: 'close', forget: true, ack: true }, 'storage');
    await h.nothing(is('close-ok'), 50);
    await expectError(v, { t: 'join', code, access: 'new' }, 'access');
    v.send({ t: 'join', code, access: 'old' });
    assert.equal((await v.next(is('joined'))).hostPresent, true);
  } finally {
    fs.unlinkSync(store.dir);
    fs.renameSync(backup, store.dir);
  }

  await store.start();
  const after = await store.connect();
  await expectError(after, { t: 'join', code, access: 'new' }, 'access');
  after.send({ t: 'join', code, access: 'old' });
  await after.next(is('joined'));
  // Retrying the same change must really write it, not mistake it for a no-op.
  const owner = await store.connect();
  owner.send({ t: 'host', resume, access: 'new' });
  await owner.next(is('hosted'));
  await store.start();
  const fresh = await store.connect();
  await expectError(fresh, { t: 'join', code, access: 'old' }, 'access');
  fresh.send({ t: 'join', code, access: 'new' });
  await fresh.next(is('joined'));
});

test('without a data directory the server refuses to promise a permanent room', async (t) => {
  const s = await startServer('');
  t.after(() => s.app.close());
  const c = await client({}, s.at);
  try {
    await expectError(c, { t: 'host', password: 'titok123', permanent: true }, 'storage');
  } finally { c.close(); }
});

test('legacy tokens work only for stored legacy rooms, including after a new room is saved', async (t) => {
  const store = roomStore(t);
  const key = crypto.randomBytes(32);
  const sign = text => crypto.createHmac('sha256', key).update(text).digest('base64url');
  fs.writeFileSync(path.join(store.dir, 'room-secret'), key, { mode: 0o600 });
  const code = 'abc234';
  const resume = { code, token: sign('room|' + code) };
  fs.writeFileSync(store.file, JSON.stringify({ rooms: [{ code, access: null }] }));
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', resume });
  assert.equal((await h.next(is('hosted'))).code, code);
  const other = await store.connect();
  other.send({ t: 'host', password: 'titok123', permanent: true });
  const fresh = await other.next(is('hosted'));
  const db = JSON.parse(fs.readFileSync(store.file, 'utf8'));
  assert.equal(db.version, 2);
  const { nonce } = db.rooms.find(r => r.code === fresh.code);
  assert.match(nonce, /^[0-9a-f]{32}$/);
  assert.equal(fresh.token, sign('room|' + fresh.code + '|' + nonce));
  await store.start();
  const c = await store.connect();
  await expectError(c, { t: 'host', resume: { code: fresh.code, token: sign('room|' + fresh.code) } }, 'auth');
  c.send({ t: 'host', resume });
  assert.equal((await c.next(is('hosted'))).code, code);
  const v = await store.connect();
  v.send({ t: 'join', code });
  await v.next(is('joined'));
  c.send({ t: 'close', forget: true });
  await v.next(is('closed'));
  await store.start();
  await expectError(await store.connect(), { t: 'host', resume }, 'auth');
});

test('corrupt room records cannot silently remove password protection or downgrade tokens', async (t) => {
  const store = roomStore(t);
  const code = 'abc234';
  fs.writeFileSync(path.join(store.dir, 'room-secret'), crypto.randomBytes(32), { mode: 0o600 });
  const entry = { code, access: null, nonce: 'a'.repeat(32) };
  const invite = { id: '0123456789abcdef', hash: crypto.randomBytes(32).toString('base64'),
    expires: Date.now() + 60e3, viewers: 1, access: null, label: '', guests: [] };
  for (const data of [
    '{',
    JSON.stringify({ rooms: [{ code }] }),
    JSON.stringify({ rooms: [{ code, access: { salt: 'bad', hash: 'bad' } }] }),
    JSON.stringify({ version: 2, rooms: [{ code, access: null }], temporary: [] }),
    JSON.stringify({ version: 2, rooms: [entry], temporary: [entry] }),
    JSON.stringify({ version: 99, rooms: [], temporary: [] }),
    JSON.stringify({ version: 2, rooms: [{ ...entry, invites: [{ id: 'x', hash: 'bad' }] }], temporary: [] }),
    JSON.stringify({ version: 2, rooms: [{ ...entry, invites: {} }], temporary: [] }),
    JSON.stringify({ version: 2, rooms: [{ ...entry, inviteOnly: 'yes' }], temporary: [] }),
    JSON.stringify({ version: 2, rooms: [{ ...entry, epoch: -1 }], temporary: [] }),
    JSON.stringify({ version: 2, rooms: [{ ...entry, epoch: '1' }], temporary: [] }),
    // Missing uses cannot mean unlimited. Remaining uses plus already admitted guests must fit the limit.
    JSON.stringify({ version: 2, rooms: [{ ...entry, invites: [invite] }], temporary: [] }),
    JSON.stringify({ version: 2, rooms: [{ ...entry, invites: [{ ...invite, uses: 1000, guests: [invite.hash] }] }], temporary: [] }),
    // a numeric invitation must keep its code's hash; it cannot lose it
    JSON.stringify({ version: 2, rooms: [{ ...entry, invites: [{ id: '0123456789abcdef', hash: crypto.randomBytes(32).toString('base64'),
      expires: Date.now() + 60e3, uses: 1, viewers: 1, access: null, label: '', guests: [], numeric: true }] }], temporary: [] }),
  ]) {
    fs.writeFileSync(store.file, data);
    await assert.rejects(store.start(), 'invalid room store must prevent startup');
    assert.equal(fs.readFileSync(store.file, 'utf8'), data, 'preserve the damaged file for recovery');
  }
});

test('temporary invitations: read-only guests, single use, own password and viewer limit, invite-only, revocation', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', password: 'titok123', access: 'szoba-jelszo' });
  const hosted = await h.next(is('hosted'));
  assert.deepEqual(hosted.invites, []);
  assert.equal(hosted.inviteOnly, false);
  const { code } = hosted;

  // a single-use invitation for one viewer
  h.send({ t: 'invite', ttl: 600, uses: 1, viewers: 1, label: 'Anna' });
  const inv = await h.next(is('invite'));
  assert.match(inv.token, /^[A-Za-z0-9_-]{22}$/);
  assert.equal(inv.uses, 1);
  assert.equal(inv.viewers, 1);
  assert.equal(inv.label, 'Anna');
  assert.equal(inv.access, false);
  assert.ok(inv.expires > Date.now() + 590e3 && inv.expires <= Date.now() + 600e3);
  assert.equal((await h.next(is('invites'))).list.length, 1);
  assert.ok(!fs.readFileSync(store.file, 'utf8').includes(inv.token), 'only the token\'s hash is kept');

  // the invitation stands in for the room's password; the guest only watches
  const g = await store.connect();
  g.send({ t: 'join', code, invite: inv.token });
  const joined = await g.next(is('joined'));
  assert.match(joined.guest, /^[A-Za-z0-9_-]{22}$/);
  assert.equal(joined.inviteExpires, inv.expires);
  const seen = await h.next(is('viewer'));
  assert.equal(seen.guest, true);
  assert.equal(seen.invite, inv.id);
  const after = (await h.next(is('invites'))).list[0];
  assert.equal(after.uses, 0);
  assert.equal(after.watching, 1);
  g.send({ t: 'signal', to: 'host', data: { type: 'pair-request', pub: crypto.randomBytes(32).toString('base64') } });
  await h.nothing(is('signal'));
  g.send({ t: 'invite', ttl: 600 }); // a viewer cannot make invitations
  g.send({ t: 'invite-only', on: true });
  await g.nothing(is('invite'));

  // used up: nobody else comes in with it; a wrong or malformed token neither
  const other = await store.connect();
  await expectError(other, { t: 'join', code, invite: inv.token }, 'invite');
  await expectError(other, { t: 'join', code, invite: 'A'.repeat(22) }, 'invite');
  await expectError(other, { t: 'join', code, invite: 'nope' }, 'invite');
  await expectError(other, { t: 'join', code, invite: inv.token, guest: 'B'.repeat(22) }, 'invite');

  // the same guest comes back (a reload) without using it again
  g.close();
  await h.next(is('viewer-left'));
  const g2 = await store.connect();
  g2.send({ t: 'join', code, invite: inv.token, guest: joined.guest });
  assert.equal((await g2.next(is('joined'))).guest, joined.guest);
  // … but its one viewer is there now
  const g3 = await store.connect();
  await expectError(g3, { t: 'join', code, invite: inv.token, guest: joined.guest }, 'full');

  // an invitation with its own password, any number of guests, two at a time
  h.send({ t: 'invite', ttl: 3600, uses: 0, viewers: 2, access: 'meghivo' });
  const open = await h.next(is('invite'));
  assert.equal(open.uses, null);
  assert.equal(open.access, true);
  await expectError(other, { t: 'join', code, invite: open.token }, 'invite-access');
  await expectError(other, { t: 'join', code, invite: open.token, inviteAccess: 'rossz' }, 'invite-access');
  other.send({ t: 'join', code, invite: open.token, inviteAccess: 'meghivo' });
  await other.next(is('joined'));
  g3.send({ t: 'join', code, invite: open.token, inviteAccess: 'meghivo' });
  await g3.next(is('joined'));
  const fourth = await store.connect();
  await expectError(fourth, { t: 'join', code, invite: open.token, inviteAccess: 'meghivo' }, 'full');

  // invite-only: those who came in with the room's password go, and no one new comes in that way
  const plain = await store.connect();
  plain.send({ t: 'join', code, access: 'szoba-jelszo' });
  await plain.next(is('joined'));
  h.send({ t: 'invite-only', on: true });
  assert.equal((await plain.next(is('closed'))).reason, 'invite-only');
  await expectError(fourth, { t: 'join', code, access: 'szoba-jelszo' }, 'invite');
  await g2.nothing(is('closed'));

  // revoking closes its guests at once and the token stops working
  h.send({ t: 'revoke', id: open.id });
  assert.equal((await other.next(is('closed'))).reason, 'revoked');
  assert.equal((await g3.next(is('closed'))).reason, 'revoked');
  await g2.nothing(is('closed'));
  await expectError(fourth, { t: 'join', code, invite: open.token, inviteAccess: 'meghivo' }, 'invite');
  const left = await h.next((m) => m.t === 'invites' && m.only && m.list.length === 1);
  assert.equal(left.list[0].id, inv.id);

  // bad parameters
  for (const bad of [{ ttl: 10 }, { ttl: 299 }, { ttl: -1 }, { ttl: 8 * 24 * 3600 }, { ttl: 'x' }, { uses: -1 }, { viewers: 0 }, { viewers: 21 }, { access: 5 },
    { numeric: 'yes' }, { numeric: true, access: 'pw' }]) {
    h.send({ t: 'invite', ...bad });
    assert.deepEqual(await h.next((m) => m.t === 'error' || m.t === 'invite'), { t: 'error', code: 'invite-bad' }, JSON.stringify(bad));
  }

  // a control room has no invitations: it drops them, and its guests go
  const h2 = await store.connect();
  h2.send({ t: 'host', resume: { code, token: hosted.token }, kind: 'remote' });
  const remote = await h2.next(is('hosted'));
  assert.deepEqual(remote.invites, []);
  assert.equal(remote.inviteOnly, false);
  assert.equal((await g2.next(is('closed'))).reason, 'kind');
  h2.send({ t: 'invite', ttl: 600 });
  assert.deepEqual(await h2.next((m) => m.t === 'error' || m.t === 'invite'), { t: 'error', code: 'kind' });
  await expectError(fourth, { t: 'join', code, invite: inv.token, guest: joined.guest, device: crypto.randomBytes(32).toString('base64') }, 'invite');
});

test('invitations beyond 50 guests: unlimited history stays empty, limited returns survive a restart', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', password: 'titok123', permanent: true });
  const { code, token } = await h.next(is('hosted'));
  h.send({ t: 'invite', uses: 0, viewers: 1 });
  const unlimited = await h.next(is('invite'));
  h.send({ t: 'invite', uses: 51, viewers: 1 });
  const limited = await h.next(is('invite'));
  await store.stop();

  // A v2 store as written by the old server after 50 guests have come and gone.
  const db = JSON.parse(fs.readFileSync(store.file, 'utf8'));
  for (const inv of db.rooms[0].invites) {
    inv.guests = Array.from({ length: 50 }, () => crypto.randomBytes(32).toString('base64'));
    if (inv.id === limited.id) inv.uses = 1;
  }
  fs.writeFileSync(store.file, JSON.stringify(db));
  await store.start();
  const host = await store.connect();
  host.send({ t: 'host', resume: { code, token } });
  await host.next(is('hosted'));
  const a = await store.connect(), b = await store.connect();
  const open = { t: 'join', code, invite: unlimited.token };
  a.send(open);
  assert.match((await a.next(is('joined'))).guest, /^[A-Za-z0-9_-]{22}$/);
  await expectError(b, open, 'full');
  a.send({ t: 'leave' });
  await host.next(is('viewer-left'));
  b.send(open);
  await b.next(is('joined'));

  const last = { t: 'join', code, invite: limited.token };
  a.send(last);
  const { guest } = await a.next(is('joined'));
  const saved = JSON.parse(fs.readFileSync(store.file, 'utf8')).rooms[0].invites;
  assert.deepEqual(saved.find(i => i.id === unlimited.id).guests, []);
  const exhausted = saved.find(i => i.id === limited.id);
  assert.equal(exhausted.uses, 0);
  assert.equal(exhausted.guests.length, 51);
  await store.start();
  const returning = await store.connect();
  await expectError(returning, last, 'invite');
  returning.send({ ...last, guest });
  assert.equal((await returning.next(is('joined'))).guest, guest);
});

test('invitations are kept (hashed) across a restart and expire on time, closing their guests', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', password: 'titok123', permanent: true });
  const hosted = await h.next(is('hosted'));
  h.send({ t: 'invite', ttl: 3600, uses: 2 });
  const inv = await h.next(is('invite'));
  await store.start();
  const g = await store.connect();
  g.send({ t: 'join', code: hosted.code, invite: inv.token });
  assert.equal((await g.next(is('joined'))).hostPresent, false);
  const h2 = await store.connect();
  h2.send({ t: 'host', resume: { code: hosted.code, token: hosted.token } });
  const back = await h2.next(is('hosted'));
  assert.equal(back.invites.length, 1);
  assert.equal(back.invites[0].uses, 1);
  assert.equal(back.viewers[0].guest, true);

  // an invitation that runs out while its guest watches (written as the server would have kept it)
  const db = JSON.parse(fs.readFileSync(store.file, 'utf8'));
  const token = crypto.randomBytes(16).toString('base64url');
  db.rooms[0].invites = [{ id: '0123456789abcdef', hash: crypto.createHash('sha256').update(`invite|${token}`).digest('base64'),
    expires: Date.now() + 1500, uses: null, viewers: 3, access: null, label: '', guests: [] },
  { id: 'fedcba9876543210', hash: crypto.randomBytes(32).toString('base64'), expires: Date.now() - 1000, uses: 1, viewers: 1, access: null, label: 'old', guests: [] }];
  fs.writeFileSync(store.file, JSON.stringify(db));
  await store.start();
  const h3 = await store.connect();
  h3.send({ t: 'host', resume: { code: hosted.code, token: hosted.token } });
  assert.deepEqual((await h3.next(is('hosted'))).invites.map((i) => i.id), ['0123456789abcdef'], 'an expired one is gone');
  const late = await store.connect();
  late.send({ t: 'join', code: hosted.code, invite: token });
  await late.next(is('joined'));
  assert.equal((await late.next(is('closed'), 4000)).reason, 'expired');
  await expectError(late, { t: 'join', code: hosted.code, invite: token }, 'invite');
  assert.deepEqual((await h3.next((m) => m.t === 'invites' && m.list.length === 0)).list, []);
  await store.start();
  assert.ok(!JSON.parse(fs.readFileSync(store.file, 'utf8')).rooms[0].invites, 'nothing expired is kept');
});

test('invitation lifetimes: 5 minutes to 24 hours and custom, or until the sharer ends the session; numeric access codes', async (t) => {
  const store = roomStore(t);
  await store.start();
  const h = await store.connect();
  h.send({ t: 'host', password: 'titok123', permanent: true });
  const hosted = await h.next(is('hosted'));
  const { code } = hosted;

  // the apps' choices (5, 15, 30 minutes, 1 and 24 hours) and a custom one all go
  for (const ttl of [300, 900, 1800, 3600, 86400, 4321]) {
    h.send({ t: 'invite', ttl });
    const made = await h.next(is('invite'));
    assert.equal(made.session, false);
    assert.ok(made.expires > Date.now() + (ttl - 10) * 1000 && made.expires <= Date.now() + ttl * 1000, String(ttl));
    h.send({ t: 'revoke', id: made.id });
  }
  await h.next((m) => m.t === 'invites' && m.list.length === 0);

  // until the sharer ends the session: no expiry, never on disk
  h.send({ t: 'invite', ttl: 0, uses: 0, viewers: 2 });
  const session = await h.next(is('invite'));
  assert.equal(session.session, true);
  assert.equal(session.expires, null);
  assert.equal(JSON.parse(fs.readFileSync(store.file, 'utf8')).rooms[0].invites, undefined, 'a session invitation is not kept');

  // a numeric access code: six digits, shown to the sharer once, typed by the guest
  h.send({ t: 'invite', ttl: 900, numeric: true });
  const numeric = await h.next(is('invite'));
  assert.match(numeric.code, /^[0-9]{6}$/);
  assert.equal(numeric.access, true);
  assert.equal(numeric.numeric, true);
  assert.ok(!fs.readFileSync(store.file, 'utf8').includes(`"${numeric.code}"`), 'the code is kept hashed');
  const n1 = await store.connect();
  await expectError(n1, { t: 'join', code, invite: numeric.token }, 'invite-access');
  n1.send({ t: 'join', code, invite: numeric.token, inviteAccess: numeric.code });
  assert.equal((await n1.next(is('joined'))).inviteExpires, numeric.expires);
  // (single use: the code alone lets nobody else in)
  const n2 = await store.connect();
  await expectError(n2, { t: 'join', code, invite: numeric.token, inviteAccess: numeric.code }, 'invite');

  // five wrong codes, and the invitation is gone (with its guest)
  h.send({ t: 'invite', ttl: 900, uses: 0, viewers: 3, numeric: true });
  const guarded = await h.next(is('invite'));
  const w = await store.connect();
  w.send({ t: 'join', code, invite: guarded.token, inviteAccess: guarded.code });
  await w.next(is('joined'));
  const bad = guarded.code === '000000' ? '000001' : '000000';
  for (let i = 0; i < 4; i++) await expectError(n2, { t: 'join', code, invite: guarded.token, inviteAccess: bad }, 'invite-access');
  await expectError(n2, { t: 'join', code, invite: guarded.token, inviteAccess: bad }, 'invite');
  assert.equal((await w.next(is('closed'))).reason, 'attempts');
  await expectError(n2, { t: 'join', code, invite: guarded.token, inviteAccess: guarded.code }, 'invite');

  // the session invitation's guests watch until the sharer goes; then it and they are gone
  const s1 = await store.connect();
  s1.send({ t: 'join', code, invite: session.token });
  assert.equal((await s1.next(is('joined'))).inviteExpires, null);
  h.close();
  assert.equal((await s1.next(is('closed'))).reason, 'ended');
  assert.equal((await n1.next(is('host-away'))).t, 'host-away', 'the numeric guest stays, its invitation has a time');
  const h2 = await store.connect();
  h2.send({ t: 'host', resume: { code, token: hosted.token } });
  const back = await h2.next(is('hosted'));
  assert.deepEqual(back.invites.map((i) => i.id), [numeric.id]);
  const s2 = await store.connect();
  await expectError(s2, { t: 'join', code, invite: session.token }, 'invite');

  // and a session invitation does not survive a restart
  h2.send({ t: 'invite', ttl: 0 });
  const again = await h2.next(is('invite'));
  await store.start();
  const h3 = await store.connect();
  h3.send({ t: 'host', resume: { code, token: hosted.token } });
  assert.deepEqual((await h3.next(is('hosted'))).invites.map((i) => i.id), [numeric.id]);
  const s3 = await store.connect();
  await expectError(s3, { t: 'join', code, invite: again.token }, 'invite');
});

test('authenticator codes follow RFC 6238 (SHA-1, 6 digits)', async () => {
  const { totpCode } = await import('../server/server.js');
  const secret = 'GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ'; // "12345678901234567890"
  assert.equal(totpCode(secret, Math.floor(59 / 30)), '287082');
  assert.equal(totpCode(secret, Math.floor(1111111109 / 30)), '081804');
  assert.equal(totpCode(secret, Math.floor(1234567890 / 30)), '005924');
  assert.equal(totpCode(secret, Math.floor(2000000000 / 30)), '279037');
});

test('logout ends every connection sharing a sign-in, only after saving, and preserves independent sign-ins', async (t) => {
  const store = roomStore(t);
  await store.start();
  const a = await store.connect(), tab = await store.connect(), other = await store.connect();
  const credentials = { user: 'anna', password: 'hosszu-jelszo-1' };
  a.send({ t: 'account-register', ...credentials, hostPassword: 'titok123' });
  const { token } = await a.next(is('account'));
  tab.send({ t: 'account-resume', token });
  assert.equal((await tab.next(is('account'))).user, credentials.user);
  other.send({ t: 'account-login', ...credentials });
  const independent = await other.next(is('account'));
  assert.notEqual(independent.token, token);

  const backup = store.dir + '.saved';
  fs.renameSync(store.dir, backup);
  fs.writeFileSync(store.dir, '');
  try {
    await expectAccountError(a, { t: 'account-logout' }, 'storage');
    tab.send({ t: 'account-totp' });
    assert.equal((await tab.next(m => ['account', 'account-totp', 'error'].includes(m.t))).t, 'account-totp');
  } finally {
    fs.unlinkSync(store.dir);
    fs.renameSync(backup, store.dir);
  }

  a.send({ t: 'account-logout' });
  for (const c of [a, tab]) {
    assert.deepEqual(await c.next(is('account')), { t: 'account', user: null });
    await expectAccountError(c, { t: 'account-totp' }, 'account');
  }
  other.send({ t: 'account-totp' });
  assert.equal((await other.next(m => ['account', 'account-totp', 'error'].includes(m.t))).t, 'account-totp');
  await store.start();
  const fresh = await store.connect();
  await expectAccountError(fresh, { t: 'account-resume', token }, 'account-auth');
  fresh.send({ t: 'account-resume', token: independent.token });
  assert.equal((await fresh.next(is('account'))).user, credentials.user);
});

test('accounts: register with the server password, sign in, resume, authenticator codes, sign out', async (t) => {
  const { totpCode } = await import('../server/server.js');
  const store = roomStore(t);
  await store.start();
  const a = await store.connect();
  await expectAccountError(a, { t: 'account-register', user: 'anna', password: 'hosszu-jelszo-1' }, 'auth');
  await expectAccountError(a, { t: 'account-register', user: 'An', password: 'hosszu-jelszo-1', hostPassword: 'titok123' }, 'account-bad');
  await expectAccountError(a, { t: 'account-register', user: 'anna', password: 'rovid', hostPassword: 'titok123' }, 'account-bad');
  a.send({ t: 'account-register', user: 'Anna', password: 'hosszu-jelszo-1', hostPassword: 'titok123', label: 'laptop' });
  const made = await a.next(is('account'));
  assert.equal(made.user, 'anna');
  assert.match(made.token, /^[A-Za-z0-9_-]{43}$/);
  assert.equal(made.totp, false);
  assert.deepEqual(made.computers, []);
  const file = path.join(store.dir, 'accounts.json');
  const saved = fs.readFileSync(file, 'utf8');
  assert.ok(!saved.includes(made.token) && !saved.includes('hosszu-jelszo-1'), 'only hashes are kept');
  await expectAccountError(await store.connect(), { t: 'account-register', user: 'anna', password: 'hosszu-jelszo-2', hostPassword: 'titok123' }, 'account-exists');

  // sign in elsewhere: a wrong password, an unknown user, the right one
  const b = await store.connect();
  await expectAccountError(b, { t: 'account-login', user: 'anna', password: 'nem-ez-a-jelszo' }, 'account-auth');
  await expectAccountError(b, { t: 'account-login', user: 'senki', password: 'hosszu-jelszo-1' }, 'account-auth');
  b.send({ t: 'account-login', user: 'anna', password: 'hosszu-jelszo-1' });
  const second = await b.next(is('account'));
  assert.notEqual(second.token, made.token);

  // an authenticator app: the secret now, on once one of its codes checks out
  a.send({ t: 'account-totp' });
  const setup = await a.next(is('account-totp'));
  assert.match(setup.secret, /^[A-Z2-7]{32}$/);
  assert.ok(setup.uri.startsWith('otpauth://totp/'));
  const step = Math.floor(Date.now() / 30000);
  await expectAccountError(a, { t: 'account-totp-on', code: totpCode(setup.secret, step + 5) }, 'account-code', true);
  a.send({ t: 'account-totp-on', code: totpCode(setup.secret, step) });
  assert.equal((await a.next(is('account'))).totp, true);
  assert.ok(!fs.readFileSync(file, 'utf8').includes(`"totp":null`));

  // now signing in takes a code too; a code works once
  const c = await store.connect();
  await expectAccountError(c, { t: 'account-login', user: 'anna', password: 'hosszu-jelszo-1' }, 'account-code');
  await expectAccountError(c, { t: 'account-login', user: 'anna', password: 'hosszu-jelszo-1', code: '000000' === totpCode(setup.secret, step + 1) ? '111111' : '000000' }, 'account-code', true);
  await expectAccountError(c, { t: 'account-login', user: 'anna', password: 'hosszu-jelszo-1', code: totpCode(setup.secret, step) }, 'account-code', true);
  c.send({ t: 'account-login', user: 'anna', password: 'hosszu-jelszo-1', code: totpCode(setup.secret, step + 1) });
  const third = await c.next(is('account'));
  assert.equal(third.totp, true);

  // a device comes back with its token (after a restart too); signing out ends that token only
  await store.start();
  const d = await store.connect();
  d.send({ t: 'account-resume', token: second.token });
  assert.equal((await d.next(is('account'))).user, 'anna');
  d.send({ t: 'account-logout' });
  assert.equal((await d.next(is('account'))).user, null);
  await expectAccountError(await store.connect(), { t: 'account-resume', token: second.token }, 'account-auth');
  const e = await store.connect();
  e.send({ t: 'account-resume', token: made.token });
  assert.equal((await e.next(is('account'))).user, 'anna');

  // a new password ends every other sign-in
  const f = await store.connect();
  f.send({ t: 'account-resume', token: third.token });
  await f.next(is('account'));
  e.send({ t: 'account-password', password: 'hosszu-jelszo-1', newPassword: 'masik-hosszu-jelszo' });
  const changed = await e.next((m) => m.t === 'account' && m.token);
  assert.equal((await f.next(is('account'))).user, null);
  await expectAccountError(await store.connect(), { t: 'account-resume', token: third.token }, 'account-auth');
  const g = await store.connect();
  g.send({ t: 'account-resume', token: changed.token });
  assert.equal((await g.next(is('account'))).user, 'anna');
});

test('My Computers: an account\'s computer is listed online with its room; its control room lets in only the account\'s devices', async (t) => {
  const store = roomStore(t);
  await store.start();
  const phone = await store.connect();
  phone.send({ t: 'account-register', user: 'bela', password: 'hosszu-jelszo-1', hostPassword: 'titok123' });
  const acc = await phone.next(is('account'));
  const pc = await store.connect();
  pc.send({ t: 'account-resume', token: acc.token });
  await pc.next(is('account'));
  const pcKey = crypto.randomBytes(32).toString('base64');
  await expectAccountError(pc, { t: 'computer', id: 'nope', name: 'Iroda', os: 'windows' }, 'account-bad');
  pc.send({ t: 'computer', id: pcKey, name: 'Irodai gép', os: 'windows' });
  const me = await pc.next(is('account'));
  assert.equal(me.computer, pcKey);
  const listed = await phone.next(is('computers'));
  assert.deepEqual(listed.list.map(({ name, online, room }) => ({ name, online, room })), [{ name: 'Irodai gép', online: true, room: null }]);

  // the computer shares for remote control: the room is its account's
  pc.send({ t: 'host', password: 'titok123', kind: 'remote', permanent: true });
  const hosted = await pc.next(is('hosted'));
  assert.equal(hosted.owner, 'bela');
  const withRoom = await phone.next((m) => m.t === 'computers' && m.list[0].room);
  assert.equal(withRoom.list[0].room, hosted.code);
  assert.equal(withRoom.list[0].kind, 'remote');
  assert.deepEqual(withRoom.list[0].rooms, [{ code: hosted.code, kind: 'remote' }]);

  // … and shares its screen beside that, from the app: both rooms are told, to watch or to control
  const app = await store.connect();
  app.send({ t: 'account-resume', token: acc.token });
  await app.next(is('account'));
  app.send({ t: 'computer', id: pcKey, name: 'Irodai gép', os: 'windows' });
  await app.next(is('account'));
  app.send({ t: 'host', kind: 'screen' });
  const shown = await app.next(is('hosted'));
  const both = await phone.next((m) => m.t === 'computers' && m.list[0].rooms.length === 2);
  assert.deepEqual(both.list[0].rooms, [{ code: hosted.code, kind: 'remote' }, { code: shown.code, kind: 'screen' }]);
  assert.equal(both.list[0].room, hosted.code);
  app.close();
  const one = await phone.next((m) => m.t === 'computers' && m.list[0].rooms.length === 1);
  assert.deepEqual([one.list[0].online, one.list[0].rooms], [true, [{ code: hosted.code, kind: 'remote' }]]);

  const device = () => crypto.randomBytes(32).toString('base64');
  const stranger = await store.connect();
  await expectError(stranger, { t: 'join', code: hosted.code, device: device() }, 'owner');
  const other = await store.connect();
  other.send({ t: 'account-register', user: 'cili', password: 'hosszu-jelszo-1', hostPassword: 'titok123' });
  await other.next(is('account'));
  await expectError(other, { t: 'join', code: hosted.code, device: device() }, 'owner');
  phone.send({ t: 'join', code: hosted.code, device: device() });
  await phone.next(is('joined'));
  // signing out on a device ends its control of the computer
  const tablet = await store.connect();
  tablet.send({ t: 'account-login', user: 'bela', password: 'hosszu-jelszo-1' });
  await tablet.next(is('account'));
  tablet.send({ t: 'join', code: hosted.code, device: device() });
  await tablet.next(is('joined'));
  tablet.send({ t: 'account-logout' });
  assert.equal((await tablet.next(is('closed'))).reason, 'owner');
  assert.equal((await tablet.next(is('account'))).user, null);

  // the owner is kept with the room (a restart, the computer back with the room's token)
  await store.start();
  const pc2 = await store.connect();
  pc2.send({ t: 'host', resume: { code: hosted.code, token: hosted.token } });
  assert.equal((await pc2.next(is('hosted'))).owner, 'bela');
  await expectError(await store.connect(), { t: 'join', code: hosted.code, device: device() }, 'owner');

  // offline once its connection goes; removed from the list
  const phone2 = await store.connect();
  phone2.send({ t: 'account-resume', token: acc.token });
  const back = await phone2.next(is('account'));
  assert.deepEqual(back.computers.map((c) => c.online), [false]);
  phone2.send({ t: 'computer-remove', id: pcKey });
  assert.deepEqual((await phone2.next(is('computers'))).list, []);

  // deleting the account signs it out everywhere
  phone2.send({ t: 'account-delete', password: 'hosszu-jelszo-1' });
  assert.equal((await phone2.next(is('account'))).user, null);
  await expectAccountError(await store.connect(), { t: 'account-resume', token: acc.token }, 'account-auth');
});

async function expectAccountError(c, msg, code, wrong) {
  c.send(msg);
  const got = await c.next((m) => ['error', 'account', 'account-totp'].includes(m.t));
  assert.deepEqual(got, wrong ? { t: 'error', code, wrong: true } : { t: 'error', code }, JSON.stringify(msg));
}

/* ---- passkeys: a software authenticator (WebAuthn's "none" attestation, ES256) made with Node's own crypto */
function cborEncode(v) {
  const head = (major, n) => {
    if (n < 24) return Buffer.from([(major << 5) | n]);
    if (n < 256) return Buffer.from([(major << 5) | 24, n]);
    if (n < 65536) { const b = Buffer.alloc(3); b[0] = (major << 5) | 25; b.writeUInt16BE(n, 1); return b; }
    const b = Buffer.alloc(5); b[0] = (major << 5) | 26; b.writeUInt32BE(n, 1); return b;
  };
  if (Number.isInteger(v)) return v >= 0 ? head(0, v) : head(1, -1 - v);
  if (Buffer.isBuffer(v)) return Buffer.concat([head(2, v.length), v]);
  if (typeof v === 'string') { const b = Buffer.from(v); return Buffer.concat([head(3, b.length), b]); }
  if (v instanceof Map) return Buffer.concat([head(5, v.size), ...[...v].flatMap(([k, x]) => [cborEncode(k), cborEncode(x)])]);
  throw new Error('cbor');
}

function softAuthenticator() {
  const { privateKey, publicKey } = crypto.generateKeyPairSync('ec', { namedCurve: 'P-256' });
  const jwk = publicKey.export({ format: 'jwk' });
  const id = crypto.randomBytes(32);
  let count = 0;
  const u32 = (n) => { const b = Buffer.alloc(4); b.writeUInt32BE(n); return b; };
  const clientData = (type, challenge, origin) => Buffer.from(JSON.stringify({ type, challenge, origin, crossOrigin: false }));
  return {
    id: id.toString('base64url'),
    create(options, origin, { flags = 0x45, rpId = options.rpId } = {}) {
      const cose = cborEncode(new Map([[1, 2], [3, -7], [-1, 1], [-2, Buffer.from(jwk.x, 'base64url')], [-3, Buffer.from(jwk.y, 'base64url')]]));
      const idLen = Buffer.alloc(2);
      idLen.writeUInt16BE(id.length);
      const authData = Buffer.concat([crypto.createHash('sha256').update(rpId).digest(), Buffer.from([flags]), u32(count), Buffer.alloc(16), idLen, id, cose]);
      return {
        id: id.toString('base64url'),
        clientDataJSON: clientData('webauthn.create', options.challenge, origin).toString('base64url'),
        attestationObject: cborEncode(new Map([['fmt', 'none'], ['attStmt', new Map()], ['authData', authData]])).toString('base64url'),
      };
    },
    get(options, origin, { flags = 0x05, rpId = options.rpId, at, spoil = false } = {}) {
      count = at ?? count + 1;
      const cd = clientData('webauthn.get', options.challenge, origin);
      const authData = Buffer.concat([crypto.createHash('sha256').update(rpId).digest(), Buffer.from([flags]), u32(count)]);
      const signature = crypto.sign('sha256', Buffer.concat([authData, crypto.createHash('sha256').update(cd).digest()]), privateKey); // (DER)
      if (spoil) signature[signature.length - 3] ^= 1;
      return { id: id.toString('base64url'), clientDataJSON: cd.toString('base64url'), authenticatorData: authData.toString('base64url'), signature: signature.toString('base64url') };
    },
  };
}

test('passkeys: added with the password from a signed-in page, then a sign-in by themselves; every check refuses a spoiled answer', async (t) => {
  const store = roomStore(t);
  await store.start();
  const a = await store.connect();
  a.send({ t: 'account-register', user: 'bela', password: 'hosszu-jelszo-1', hostPassword: 'titok123' });
  assert.deepEqual((await a.next(is('account'))).passkeys, []);
  let origin = `http://${a.ws.url.split('/')[2]}`;
  const key = softAuthenticator();
  const options = async (c, msg) => {
    c.send({ t: 'passkey-options', ...msg });
    return c.next((m) => ['passkey-options', 'error'].includes(m.t));
  };

  // a new passkey: the password again; the options name this host
  await expectAccountError(a, { t: 'passkey-options', mode: 'register', password: 'nem-ez' }, 'account-auth');
  let opt = await options(a, { mode: 'register', password: 'hosszu-jelszo-1' });
  assert.equal(opt.rpId, '127.0.0.1');
  assert.match(opt.challenge, /^[A-Za-z0-9_-]{43}$/);
  assert.equal(opt.user.name, 'bela');
  assert.deepEqual(opt.exclude, []);
  // spoiled: another page's origin; no user verification; another site's id; a challenge used already
  await expectAccountError(a, { t: 'passkey-register', ...key.create(opt, 'https://evil.example') }, 'passkey');
  await expectAccountError(a, { t: 'passkey-register', ...key.create(opt, origin) }, 'passkey'); // (that challenge is gone)
  opt = await options(a, { mode: 'register', password: 'hosszu-jelszo-1' });
  await expectAccountError(a, { t: 'passkey-register', ...key.create(opt, origin, { flags: 0x41 }) }, 'passkey');
  opt = await options(a, { mode: 'register', password: 'hosszu-jelszo-1' });
  await expectAccountError(a, { t: 'passkey-register', ...key.create(opt, origin, { rpId: 'evil.example' }) }, 'passkey');
  opt = await options(a, { mode: 'register', password: 'hosszu-jelszo-1' });
  a.send({ t: 'passkey-register', name: 'Telefon', ...key.create(opt, origin) });
  const added = await a.next(is('account'));
  assert.deepEqual(added.passkeys.map((k) => [k.id, k.name]), [[key.id, 'Telefon']]);
  opt = await options(a, { mode: 'register', password: 'hosszu-jelszo-1' });
  assert.deepEqual(opt.exclude, [key.id]);
  await expectAccountError(a, { t: 'passkey-register', ...key.create(opt, origin) }, 'passkey-exists');

  // signing in with it, after a restart too: no password, no code
  await store.start();
  const b = await store.connect();
  const oldOrigin = origin;
  origin = `http://${b.ws.url.split('/')[2]}`; // (a new port)
  opt = await options(b, { mode: 'login' });
  await expectAccountError(b, { t: 'passkey-login', ...key.get(opt, oldOrigin) }, 'account-auth'); // (another origin)
  opt = await options(b, { mode: 'login' });
  b.send({ t: 'passkey-login', label: 'tablet', ...key.get(opt, origin) });
  const signed = await b.next(is('account'));
  assert.equal(signed.user, 'bela');
  assert.match(signed.token, /^[A-Za-z0-9_-]{43}$/);

  // refused: a spoiled signature, a counter that did not grow (a copied key), another origin, no challenge, an unknown key
  const c = await store.connect();
  opt = await options(c, { mode: 'login' });
  await expectAccountError(c, { t: 'passkey-login', ...key.get(opt, origin, { spoil: true }) }, 'account-auth');
  opt = await options(c, { mode: 'login' });
  await expectAccountError(c, { t: 'passkey-login', ...key.get(opt, origin, { at: 1 }) /* (the sign-in above was 1) */ }, 'account-auth');
  opt = await options(c, { mode: 'login' });
  await expectAccountError(c, { t: 'passkey-login', ...key.get(opt, 'https://evil.example') }, 'account-auth');
  await expectAccountError(c, { t: 'passkey-login', ...key.get(opt, origin) }, 'account-auth');
  opt = await options(c, { mode: 'login' });
  await expectAccountError(c, { t: 'passkey-login', ...softAuthenticator().get(opt, origin) }, 'account-auth');
  opt = await options(c, { mode: 'login' });
  await expectAccountError(c, { t: 'passkey-login', ...key.get(opt, origin, { flags: 0x01 }) }, 'account-auth'); // (not verified)

  // an app (no page, no origin) cannot use passkeys here
  const app = new WebSocket(`ws://${b.ws.url.split('/')[2]}/ws`);
  await new Promise((resolve) => app.once('open', resolve));
  const got = new Promise((resolve) => app.once('message', (raw) => resolve(JSON.parse(raw.toString()))));
  app.send(JSON.stringify({ t: 'passkey-options', mode: 'login' }));
  assert.deepEqual(await got, { t: 'error', code: 'passkey-origin' });
  app.close();

  // removed (the password again): it no longer signs in
  await expectAccountError(b, { t: 'passkey-remove', id: key.id, password: 'nem-ez' }, 'account-auth');
  b.send({ t: 'passkey-remove', id: key.id, password: 'hosszu-jelszo-1' });
  assert.deepEqual((await b.next(is('account'))).passkeys, []);
  const d = await store.connect();
  opt = await options(d, { mode: 'login' });
  await expectAccountError(d, { t: 'passkey-login', ...key.get(opt, origin) }, 'account-auth');
});

/* ---- accounts required (REQUIRE_ACCOUNT): nothing without one, except a temporary invitation */

async function accountServer(t, extra = {}) {
  const app = await signalingBackend({ port: 0, requireAccount: true, turnSecret: '', turnHost: '', trustProxy: false, ...extra });
  const sockets = [];
  t.after(async () => {
    for (const c of sockets) c.close();
    await app.close();
  });
  return async () => {
    const c = await client({}, app.address);
    sockets.push(c);
    return c;
  };
}
const person = (user) => ({ user, password: 'hosszu-jelszo-1' });

test('accounts required: without one nobody shares or watches, and the codes are not told apart', async (t) => {
  const connect = await accountServer(t);
  const stranger = await connect();
  await expectError(stranger, { t: 'host' }, 'account');
  await expectError(stranger, { t: 'join', code: 'nincs1' }, 'account');

  // an account takes a name and a password of its own – no sharing password – and then it shares
  const h = await connect();
  h.send({ t: 'account-register', ...person('anna') });
  assert.equal((await h.next(is('account'))).user, 'anna');
  h.send({ t: 'host' });
  const { code } = await h.next(is('hosted'));
  await expectError(stranger, { t: 'join', code }, 'account');

  // another account watches with the code
  const v = await connect();
  v.send({ t: 'account-register', ...person('bela') });
  await v.next(is('account'));
  v.send({ t: 'join', code });
  assert.equal((await v.next(is('joined'))).code, code);

  // signed out, it watches no more and shares no more
  v.send({ t: 'account-logout' });
  assert.deepEqual(await v.next(is('closed')), { t: 'closed', reason: 'account' });
  await expectError(v, { t: 'join', code }, 'account');
  await expectError(v, { t: 'host' }, 'account');
});

test('accounts required: a temporary invitation lets a guest watch without an account, while it lasts', async (t) => {
  const connect = await accountServer(t);
  const h = await connect();
  h.send({ t: 'account-register', ...person('anna') });
  await h.next(is('account'));
  h.send({ t: 'host' });
  const { code } = await h.next(is('hosted'));
  h.send({ t: 'invite', ttl: 600, uses: 1, viewers: 1 });
  const inv = await h.next(is('invite'));

  const guest = await connect();
  await expectError(guest, { t: 'join', code, invite: 'A'.repeat(22) }, 'invite');
  guest.send({ t: 'join', code, invite: inv.token });
  const joined = await guest.next(is('joined'));
  assert.ok(joined.inviteExpires > Date.now() && joined.inviteExpires <= Date.now() + 600000);
  await expectError(guest, { t: 'host' }, 'account'); // (watching is all it gives)

  h.send({ t: 'revoke', id: inv.id });
  assert.equal((await guest.next(is('closed'))).reason, 'revoked');
  await expectError(guest, { t: 'join', code, invite: inv.token }, 'invite');
  await expectError(guest, { t: 'join', code }, 'account');
});

test('accounts required: an older app still shares with the sharing password, where the server kept one', async (t) => {
  const connect = await accountServer(t, { hostPassword: 'titok123' });
  const old = await connect();
  await expectError(old, { t: 'host', password: '' }, 'auth');
  await expectError(old, { t: 'host', password: 'nem-ez' }, 'auth');
  old.send({ t: 'host', password: 'titok123' });
  assert.match((await old.next(is('hosted'))).code, /^[a-z0-9]{6}$/);
  // a new account needs no sharing password there either
  const fresh = await connect();
  fresh.send({ t: 'account-register', ...person('anna') });
  assert.equal((await fresh.next(is('account'))).user, 'anna');
});

test('accounts required: a few new accounts an hour from one address, then no more; signing in still works', async (t) => {
  const connect = await accountServer(t);
  const c = await connect();
  for (const user of ['a-1', 'a-2', 'a-3', 'a-4', 'a-5']) {
    c.send({ t: 'account-register', ...person(user) });
    assert.equal((await c.next((m) => ['account', 'error'].includes(m.t) && m.user !== null)).user, user);
  }
  await expectAccountError(await connect(), { t: 'account-register', ...person('a-6') }, 'rate');
  const again = await connect();
  again.send({ t: 'account-login', ...person('a-1') });
  assert.equal((await again.next(is('account'))).user, 'a-1');
});

test('accounts required: with registration closed nobody new comes in', async (t) => {
  const connect = await accountServer(t, { registration: 'closed' });
  await expectAccountError(await connect(), { t: 'account-register', ...person('anna') }, 'register-closed');
});
