// The channel for what must arrive whole (public/bulk.js) on the page's own connection (public/direct-web.js), through the real
// server's WebSocket: two pages, one sharing to the other. (Against the apps' engine: test/browser/start_native.py.)
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
import { createApp } from '../server/server.js';

globalThis.window ||= globalThis; // what the scripts hang their API on
const run = (name) => vm.runInThisContext(fs.readFileSync(new URL(`../public/${name}`, import.meta.url), 'utf8'), { filename: name });
run('ss-web.js');
{
  const instance = new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(new URL('../public/ss-web.wasm', import.meta.url))), {});
  const wasm = globalThis.ScreenShareWasm.wrap(instance.exports);
  globalThis.ScreenShareWasm.load = async () => wasm;
}
run('bulk.js');
run('direct-web.js');
const { TALK, DATA } = globalThis.ScreenShareBulk;

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const until = async (cond, what, ms = 8000) => {
  const end = Date.now() + ms;
  while (!cond()) {
    if (Date.now() > end) throw new Error(`timeout: ${what}`);
    await sleep(5);
  }
};
const bytes = (n, seed = 1) => Uint8Array.from({ length: n }, (_, i) => (Math.imul(i + 1, 40503) + Math.imul(seed, 2654435761)) >>> 11);
const equal = (a, b) => Buffer.compare(a, b) === 0;

/** Two connected pages: { host, viewer } with what each was told. */
async function pair() {
  const app = createApp({ port: 0, host: '127.0.0.1', hostPassword: 'x', turnSecret: '', directPort: 0 });
  await new Promise((r) => app.server.listen(0, '127.0.0.1', r));
  const info = app.relay.create({ room: 'r', viewer: 'v1' });
  const end = (role, id) => {
    const direct = globalThis.ScreenShareWebDirect.create({ tcpUrl: `ws://127.0.0.1:${app.server.address().port}/direct` });
    const e = { direct, id, role, got: [], told: [], media: 0, on: null };
    direct.onEvent((name, peer, ...rest) => {
      e.told.push([name, ...rest]);
      if (name === 'bulk') {
        e.got.push({ stream: rest[0], bytes: rest[1] });
        if (rest[0] === DATA) direct.releaseBulk(peer, rest[1].length);
      }
      e.on?.(name, ...rest);
    });
    direct.onMedia(() => e.media++);
    return e;
  };
  const host = end('host', 'v1'), viewer = end('viewer', 'host');
  const offer = await host.direct.add('host', 'v1', info), answer = await viewer.direct.add('viewer', 'host', info);
  host.direct.connect('v1', answer);
  viewer.direct.connect('host', offer);
  const up = (e) => e.told.some(([name, s]) => name === 'state' && s.state === 'connected');
  await until(() => up(host) && up(viewer), 'the two connect');
  return { host, viewer, async close() { host.direct.stop(); viewer.direct.stop(); await app.close(); } };
}

test('beside the picture: records arrive whole and in order, both ways at once', async () => {
  const { host, viewer, close } = await pair();
  try {
    for (const e of [host, viewer]) assert.ok(e.direct.openBulk(e.id));
    const sent = { host: [], viewer: [] };
    let n = 0;
    for (const size of [1, 300, 16384, 65536, 200000, 262208, 5]) {
      for (const [from, e] of [['host', host], ['viewer', viewer]]) {
        for (const stream of size > 65536 ? [DATA] : [DATA, TALK]) {
          const b = bytes(size, ++n);
          assert.ok(e.direct.writeBulk(e.id, stream, b));
          sent[from].push({ stream, bytes: b });
        }
      }
      host.direct.send({ stream: 0, key: true, ts: n, capture: n }, bytes(90000));
      await sleep(15); // (a picture is dropped, not queued, where many come at once)
    }
    await until(() => host.got.length === sent.viewer.length && viewer.got.length === sent.host.length, 'all of it');
    for (const [got, all] of [[host.got, sent.viewer], [viewer.got, sent.host]]) {
      for (const stream of [TALK, DATA]) {
        const a = got.filter((r) => r.stream === stream), b = all.filter((r) => r.stream === stream);
        assert.equal(a.length, b.length);
        assert.ok(a.every((r, i) => equal(r.bytes, b[i].bytes)), 'not the same arrived');
      }
    }
    await until(() => viewer.media === 7, 'the picture too');
    // (none of it counts as the picture's)
    await until(() => viewer.told.some(([name]) => name === 'stats'), 'a report');
    assert.ok(viewer.told.filter(([name]) => name === 'stats').every(([, s]) => s.kbps < (7 * 91000 * 8) / 500));
  } finally {
    await close();
  }
});

test('a big one: the page is told when there is room, and little is kept meanwhile', async () => {
  const { host, viewer, close } = await pair();
  try {
    for (const e of [host, viewer]) e.direct.openBulk(e.id);
    const block = bytes(256 * 1024), many = 120; // (30 MB)
    let next = 0, most = 0;
    const fill = () => {
      while (next < many && viewer.direct.bulkWaiting('host') < 1 << 20) {
        viewer.direct.writeBulk('host', DATA, block);
        next++;
      }
      most = Math.max(most, viewer.direct.bulkWaiting('host'));
      if (next < many) viewer.direct.askBulkRoom('host', 1 << 20);
    };
    viewer.on = (name) => { if (name === 'bulk-room') fill(); };
    const from = Date.now();
    fill();
    await until(() => host.got.length === many, 'all of it', 20000);
    assert.ok(host.got.every((r) => equal(r.bytes, block)));
    assert.ok(most <= (1 << 20) + block.length + 4, `so much waited: ${most}`);
    assert.ok(Date.now() - from < 15000);
    assert.ok(viewer.direct.bulkStats('host').rtt < 1000);
  } finally {
    await close();
  }
});

test('where only one end has opened it nothing comes of it; it goes on when the other one does', async () => {
  const { host, viewer, close } = await pair();
  try {
    assert.equal(viewer.direct.writeBulk('host', TALK, bytes(5)), false); // (not opened yet)
    viewer.direct.openBulk('host');
    assert.ok(viewer.direct.writeBulk('host', TALK, bytes(500)));
    await sleep(150);
    assert.equal(host.got.length, 0);
    host.direct.openBulk('v1');
    await until(() => host.got.length === 1, 'it is sent again');
    assert.ok(equal(host.got[0].bytes, bytes(500)));
    host.direct.closeBulk('v1');
    viewer.direct.writeBulk('host', TALK, bytes(6));
    await sleep(100);
    assert.equal(host.got.length, 1);
    assert.equal(host.direct.writeBulk('v1', TALK, bytes(5)), false);
  } finally {
    await close();
  }
});

test('whoever is told of a record may write, or close all of it, at once', async () => {
  const { host, viewer, close } = await pair();
  try {
    for (const e of [host, viewer]) e.direct.openBulk(e.id);
    const order = [];
    host.on = (name, stream, b) => {
      if (name !== 'bulk') return;
      order.push(`in ${b[0]}`);
      host.direct.writeBulk('v1', TALK, Uint8Array.of(b[0] + 100));
      order.push(`out ${b[0]}`);
      if (b[0] === 3) host.direct.closeBulk('v1');
    };
    for (let i = 1; i <= 6; i++) viewer.direct.writeBulk('host', TALK, Uint8Array.of(i));
    await until(() => viewer.got.length >= 2, 'the answers');
    await sleep(100);
    assert.deepEqual(order, ['in 1', 'out 1', 'in 2', 'out 2', 'in 3', 'out 3']); // (none in the middle of another, none after the end)
    viewer.direct.remove('host');
    assert.equal(viewer.direct.writeBulk('host', TALK, bytes(5)), false);
  } finally {
    await close();
  }
});

test('an end that does not keep to the rules loses the channel, not the connection', async () => {
  const { host, viewer, close } = await pair();
  try {
    for (const e of [host, viewer]) e.direct.openBulk(e.id);
    // (a page whose other end counts otherwise: bytes it never sent are confirmed)
    const { Bulk } = globalThis.ScreenShareBulk, real = Bulk.prototype.sendAck;
    Bulk.prototype.sendAck = function (t) {
      const ack = this.ev.ack;
      this.ev.ack = (b) => { const c = b.slice(); c[40] = 1; ack(c); };
      real.call(this, t);
      this.ev.ack = ack;
    };
    try {
      viewer.direct.writeBulk('host', DATA, bytes(1000));
      await until(() => viewer.told.some(([name]) => name === 'bulk-broken'), 'it is told');
    } finally {
      Bulk.prototype.sendAck = real;
    }
    assert.equal(viewer.direct.writeBulk('host', DATA, bytes(5)), false);
    assert.equal(viewer.told.filter(([name]) => name === 'bulk-broken').length, 1);
    host.direct.send({ stream: 0, key: true, ts: 1, capture: 1 }, bytes(1000));
    await until(() => viewer.media === 1, 'the picture goes on');
  } finally {
    await close();
  }
});
