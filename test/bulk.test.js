// What must arrive whole, as the page sends it (public/bulk.js), over a line that is only counted: its speed, its length, what
// waits on it, what it loses, turns round or brings twice – the same trials as the apps' one (native/tests/bulk_test.cpp).
// No real time goes by, no socket is opened; every run is the same one again (the "chance" is counted out too). That the two
// understand each other on a real connection: test/direct-bulk.test.js.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const context = { Uint8Array, DataView };
context.globalThis = context;
vm.runInNewContext(fs.readFileSync(new URL('../public/bulk.js', import.meta.url), 'utf8'), context);
const { Bulk, TALK, DATA, TALK_MAX, DATA_MAX } = context.ScreenShareBulk;

/** Chance, the same every time. */
function dice(seed) {
  let s = (seed * 2654435761) >>> 0 || 1;
  const next = () => {
    s ^= s << 13; s >>>= 0;
    s ^= s >>> 17;
    s ^= s << 5; s >>>= 0;
    return s;
  };
  return { next, part: () => next() / 2 ** 32, upTo: (n) => next() % n };
}

/** What happens next, by time (two at the same time: the one that was put in first). */
class Later {
  constructor() { this.heap = []; this.count = 0; }
  add(at, fn) {
    const h = this.heap, e = { at, n: this.count++, fn };
    let i = h.length;
    h.push(e);
    for (let up; i && Later.before(e, h[up = (i - 1) >> 1]); i = up) { h[i] = h[up]; h[up] = e; }
  }
  static before(a, b) { return a.at < b.at || (a.at === b.at && a.n < b.n); }
  get first() { return this.heap[0]; }
  take() {
    const h = this.heap, top = h[0], last = h.pop();
    if (h.length) {
      h[0] = last;
      for (let i = 0; ;) {
        let least = i;
        for (const k of [2 * i + 1, 2 * i + 2]) if (k < h.length && Later.before(h[k], h[least])) least = k;
        if (least === i) break;
        [h[i], h[least]] = [h[least], h[i]];
        i = least;
      }
    }
    return top;
  }
}

const LINE = { kbit: 100000, wayMs: 10, queue: 256 * 1024, lose: 0, turn: 0, twice: 0, jitterMs: 0 };

/** Two ends, two lines between them (there and back), one clock. */
class Net {
  constructor(line, limits = {}, { seed = 7, piece = 0, pieces = null } = {}) {
    this.there = { ...LINE, ...line };
    this.back = { ...LINE, ...line };
    this.busy = { there: 0, back: 0 };
    this.now = 1000;
    this.dice = dice(seed);
    this.cut = false;
    this.later = new Later();
    this.waited = [];
    this.others = this.othersLost = 0;
    this.pieces = pieces; // (the biggest piece is another one all the time: what is sent again begins and ends elsewhere)
    const end = () => ({ got: [[], []], gotBytes: 0, keep: true, release: true, broken: false, unreleased: 0, mostKept: 0, mostEarly: 0, timer: 0, more: null });
    this.a = end();
    this.b = end();
    this.make(this.a, this.b, 'there', limits);
    this.make(this.b, this.a, 'back', limits);
    if (piece) for (const e of [this.a, this.b]) e.bulk.setPiece(piece);
  }

  make(from, to, way, limits) {
    const carry = (d, ack) => {
      const line = this[way], start = Math.max(this.now, this.busy[way]);
      if (this.cut || ((start - this.now) * line.kbit) / 8 > line.queue || this.dice.part() < line.lose) return;
      this.busy[way] = start + ((d.length + 58) * 8) / line.kbit;
      const times = this.dice.part() < line.twice ? 2 : 1;
      for (let i = 0; i < times; i++) {
        let when = this.busy[way] + line.wayMs + this.dice.part() * line.jitterMs;
        if (this.dice.part() < line.turn) when += 0.2 + this.dice.part() * 5;
        this.later.add(when, () => {
          to.bulk[ack ? 'onAck' : 'onPacket'](d, this.now);
          this.touch(to);
        });
      }
    };
    from.bulk = new Bulk({
      send: (d) => carry(d, false),
      ack: (d) => carry(d, true),
      record: (s, r) => {
        if (s === DATA) {
          from.gotBytes += r.length;
          if (from.release) from.bulk.release(r.length);
          else from.unreleased += r.length;
        }
        if (from.keep) from.got[s].push(r);
      },
      broken: () => { from.broken = true; },
    }, limits);
  }

  touch(e) { // (as the page does after anything happened)
    e.more?.();
    if (this.pieces) e.bulk.setPiece(this.pieces[this.dice.upTo(this.pieces.length)]);
    const wait = e.bulk.pump(this.now);
    e.mostKept = Math.max(e.mostKept, e.bulk.kept(DATA));
    e.mostEarly = Math.max(e.mostEarly, e.bulk.stats.early);
    const mine = ++e.timer;
    if (wait >= 0) this.later.add(this.now + Math.max(wait, 0.05), () => { if (e.timer === mine) this.touch(e); });
  }

  /** So many ms go by, or less when `done` says so. */
  run(ms, done = null) {
    const end = this.now + ms;
    while (this.later.first && this.later.first.at <= end) {
      if (done?.()) return true;
      const next = this.later.take();
      this.now = Math.max(this.now, next.at);
      next.fn();
    }
    if (done?.()) return true;
    this.now = end;
    return false;
  }

  /** A packet of something else goes the same way (the picture). */
  other(bytes) {
    const l = this.there, start = Math.max(this.now, this.busy.there);
    this.others++;
    if (((start - this.now) * l.kbit) / 8 > l.queue) { this.othersLost++; return; }
    this.waited.push(start - this.now);
    this.busy.there = start + (bytes * 8) / l.kbit;
  }
}

/** A record whose every byte is known from its number and the place in it. */
function record(n, size) {
  const b = new Uint8Array(size);
  for (let i = 0; i < size; i++) b[i] = (Math.imul(n, 2654435761) + Math.imul(i, 40503)) >>> 13;
  return b;
}
const same = (got, sent) => got.length === sent.length && got.every((r, i) => Buffer.compare(r, sent[i]) === 0);
const p95 = (v) => (v.length ? [...v].sort((x, y) => x - y)[Math.floor((v.length * 95) / 100)] : 0);

/* ------------------------------------------------ everything arrives, once, whole and in order */

test('whatever the line does, everything arrives once, whole and in order', () => {
  const cases = [
    ['a clean line', {}, 0],
    ['1% lost', { kbit: 50000, lose: 0.01 }, 0],
    ['20% lost', { kbit: 50000, wayMs: 5, lose: 0.2 }, 0],
    ['turned round, twice', { kbit: 50000, wayMs: 5, turn: 0.3, twice: 0.1, jitterMs: 3 }, 0],
    ['all of it at once', { kbit: 20000, wayMs: 30, queue: 64 * 1024, lose: 0.1, turn: 0.2, twice: 0.05, jitterMs: 8 }, 0],
    ['over the edge of 2 GiB', { kbit: 50000, wayMs: 5, lose: 0.05 }, 2 ** 31 - 100000],
    ['over the edge of 4 GiB', { kbit: 50000, wayMs: 5, lose: 0.05 }, 2 ** 32 - 100000],
    ['above 1 TiB', { kbit: 50000, wayMs: 5, lose: 0.05 }, 2 ** 40 + 12345],
    ['near 2^53', { kbit: 50000, wayMs: 5, lose: 0.05 }, 2 ** 53 - 64 * 2 ** 20],
    ['in big pieces', { lose: 0.01 }, 0, { piece: 16 * 1024 }],
    ['in pieces of every size', { lose: 0.1, turn: 0.3, twice: 0.1, jitterMs: 3 }, 0, { pieces: [1100, 1777, 5000, 16384, 61440] }],
  ];
  for (const [name, line, startAt, how] of cases) {
    const net = new Net(line, { startAt }, how);
    const toB = [[], []], toA = [[], []];
    let n = 0;
    for (const size of [1, 2, 3, 4, 5, 1099, 1100, 1101, 1145, 1146, 1147, 65535, 65536, 7, 1, 262144, 262208, 30000]) {
      for (const way of [toB, toA]) {
        way[DATA].push(record(++n, size));
        way[TALK].push(record(++n, Math.min(size, TALK_MAX)));
      }
    }
    for (const s of [TALK, DATA]) {
      for (const r of toB[s]) assert.ok(net.a.bulk.write(s, r));
      for (const r of toA[s]) assert.ok(net.b.bulk.write(s, r));
    }
    net.touch(net.a);
    net.touch(net.b);
    const all = () => [TALK, DATA].every((s) => net.b.got[s].length === toB[s].length && net.a.got[s].length === toA[s].length);
    assert.ok(net.run(60000, all), `${name}: not everything arrived`);
    for (const s of [TALK, DATA]) assert.ok(same(net.b.got[s], toB[s]) && same(net.a.got[s], toA[s]), `${name}: something else arrived`);
    net.run(5000);
    assert.ok(all(), `${name}: something came twice`);
    for (const e of [net.a, net.b]) {
      assert.equal(e.bulk.kept(DATA) + e.bulk.kept(TALK), 0, `${name}: something is still kept`);
      assert.ok(!e.broken && !e.bulk.broken && !e.bulk.stats.early, `${name}: broken`);
      assert.equal(e.bulk.stats.inFlight, 0, `${name}: something is on its way for ever`);
    }
  }
});

test('a place beyond what a number holds exactly is refused, never written somewhere else', () => {
  const net = new Net({}, { startAt: 2 ** 53 - 300000 });
  net.b.keep = false;
  for (let i = 0; i < 4; i++) net.a.bulk.write(DATA, record(i, 100000));
  net.touch(net.a);
  net.run(3000);
  assert.ok(net.a.broken || net.b.broken, 'it went on beyond 2^53');
  assert.ok(net.b.gotBytes < 300000);
});

/** A packet with a piece of a stream that is really so (the 4-byte lengths in it too). */
function pieceOf(whole, stream, number, at, n) {
  const b = new Uint8Array(24 + n), v = new DataView(b.buffer);
  b[0] = stream;
  v.setBigUint64(8, BigInt(number));
  v.setBigUint64(16, BigInt(at));
  b.set(whole.subarray(at, at + n), 24);
  return b;
}

test('pieces that overlap in every way, in any order, make the same stream', () => {
  const d = dice(5);
  for (let round = 0; round < 300; round++) {
    const sent = Array.from({ length: 1 + d.upTo(12) }, (_, i) => record(round * 100 + i, 1 + d.upTo(d.upTo(3) ? 40 : 900)));
    const whole = new Uint8Array(sent.reduce((n, r) => n + 4 + r.length, 0));
    sent.reduce((at, r) => { new DataView(whole.buffer).setUint32(at, r.length); whole.set(r, at + 4); return at + 4 + r.length; }, 0);
    const got = [];
    const b = new Bulk({ send() {}, ack() {}, record: (s, r) => got.push(r), broken() {} });
    const give = (number, at, n) => b.onPacket(pieceOf(whole, DATA, number, at, n), number);
    let number = 0;
    for (let i = 0; i < 60; i++) {
      const at = d.upTo(whole.length);
      give(++number, at, 1 + d.upTo(Math.min(whole.length - at, d.upTo(2) ? 30 : 400)));
    }
    assert.ok(!b.broken && got.every((r, i) => Buffer.compare(r, sent[i]) === 0), `round ${round}: something else arrived`);
    give(++number, 0, Math.min(whole.length, 700)); // (the first byte, if it was not there; then the rest)
    for (let at = 0; at < whole.length; at += 500) give(++number, at, Math.min(whole.length - at, 777));
    assert.ok(!b.broken && !b.stats.early && same(got, sent), `round ${round}: not the same arrived`);
  }
});

/* ------------------------------------------------ how fast, and what waits behind it */

/** A file that never ends, for so many seconds (the first two are not counted) – or, to compare, only the picture. */
function speed(line, seconds, { picture = 0, file = true, piece = 0 } = {}) {
  const net = new Net(line, {}, { piece });
  net.b.keep = false;
  const block = new Uint8Array(256 * 1024);
  if (file) net.a.more = () => { while (net.a.bulk.waiting(DATA) < 512 * 1024) net.a.bulk.write(DATA, block); };
  net.a.bulk.setBusy(picture > 0);
  net.touch(net.a);
  const frame = () => { // 60 pictures a second
    for (let left = (picture * 1e6) / 8 / 60; left > 0; left -= 1200) net.other(1228);
    net.later.add(net.now + 1000 / 60, frame);
  };
  if (picture) frame();
  net.run(2000);
  const from = net.b.gotBytes, queue = [];
  net.waited = [];
  const look = () => { // (what waits before the line, looked at every 2 ms)
    queue.push(Math.max(0, net.busy.there - net.now));
    net.later.add(net.now + 2, look);
  };
  look();
  net.run(seconds * 1000);
  assert.ok(!net.a.broken && !net.b.broken, 'broken');
  assert.ok(net.a.mostKept < 17 * 1024 * 1024, `more was kept than the window: ${net.a.mostKept}`);
  const { sent, again } = net.a.bulk.stats;
  return { mbit: ((net.b.gotBytes - from) * 8) / (seconds * 1e6), queue: p95(queue), waited: p95(net.waited), lost: (100 * net.othersLost) / Math.max(1, net.others), again: again / Math.max(1, sent) };
}

test('it fills the line, and no more waits before it than may', () => {
  // (of the line's own speed: a packet of 1146 bytes of a file costs 1228 on the wire)
  const cases = [
    ['500 Mbit/s, 10 ms', { kbit: 5e5, wayMs: 5, queue: 1 << 20 }, 0.75, 45, 1],
    ['100 Mbit/s, 20 ms', { queue: 512 * 1024 }, 0.8, 45, 4],
    ['100 Mbit/s, 20 ms, 0.5% lost (Wi-Fi)', { queue: 512 * 1024, lose: 0.005, turn: 0.01, jitterMs: 1 }, 0.75, 45, 4],
    ['20 Mbit/s, 40 ms', { kbit: 2e4, wayMs: 20 }, 0.8, 45, 8],
    ['2 Mbit/s, 60 ms', { kbit: 2e3, wayMs: 30, queue: 64 * 1024 }, 0.7, 70, 15],
    ['100 Mbit/s, 20 ms, a queue of 20 KiB', { queue: 20 * 1024 }, 0.35, 20, 4],
    ['100 Mbit/s, 20 ms, 5% lost', { queue: 512 * 1024, lose: 0.05 }, 0.05, 45, 4],
  ];
  for (const [name, line, least, most, seconds] of cases) {
    const s = speed(line, seconds), part = (s.mbit * 1000) / (({ ...LINE, ...line }.kbit * 1146) / 1228);
    assert.ok(part >= least, `${name}: slow, ${(part * 100).toFixed(0)}% of the line`);
    assert.ok(s.queue <= most, `${name}: a long queue, p95 ${s.queue.toFixed(1)} ms`);
    assert.ok(s.again <= 0.02 + 1.5 * (line.lose || 0), `${name}: much is sent again, ${(100 * s.again).toFixed(1)}%`);
  }
});

test('the picture beside it does not wait for it', () => {
  const cases = [
    ['40 of 1000 Mbit/s, 0.3 ms', { kbit: 1e6, wayMs: 0.15, queue: 512 * 1024 }, 40, 3, 600, 1],
    ['30 of 100 Mbit/s, 20 ms', { queue: 512 * 1024 }, 30, 8, 45, 4],
    ['10 of 25 Mbit/s, 30 ms', { kbit: 2.5e4, wayMs: 15 }, 10, 12, 8, 6],
  ];
  for (const [name, line, picture, most, least, seconds] of cases) {
    const s = speed(line, seconds, { picture }), alone = speed(line, seconds, { picture, file: false });
    assert.ok(s.waited - alone.waited <= most, `${name}: the picture waits ${(s.waited - alone.waited).toFixed(1)} ms more`);
    assert.ok(s.lost - alone.lost <= 0.2, `${name}: some of the picture is lost: ${s.lost.toFixed(2)}%`);
    assert.ok(s.mbit >= least, `${name}: the file hardly goes: ${s.mbit.toFixed(1)} Mbit/s`);
  }
});

test('what is asked and answered does not wait behind the contents', () => {
  const net = new Net({ kbit: 5e4, queue: 512 * 1024 });
  const block = new Uint8Array(256 * 1024);
  net.a.more = () => { while (net.a.bulk.waiting(DATA) < 4 * 1024 * 1024) net.a.bulk.write(DATA, block); };
  net.touch(net.a);
  net.run(3000);
  const took = [];
  for (let i = 0; i < 50; i++) {
    const before = net.b.got[TALK].length, from = net.now;
    net.a.bulk.write(TALK, record(i, 300));
    net.touch(net.a);
    assert.ok(net.run(2000, () => net.b.got[TALK].length > before), 'the question did not arrive');
    took.push(net.now - from);
    net.b.got[DATA] = [];
    net.run(37);
  }
  took.sort((x, y) => x - y);
  assert.ok(took[25] < 60 && took[49] < 120, `a question waited behind the file: ${took[49].toFixed(1)} ms`);
});

/* ------------------------------------------------ what goes wrong on the way */

test('a line that was cut is hardly used, and afterwards it goes on; another way loses nothing', () => {
  const net = new Net({ kbit: 5e4 });
  const sent = Array.from({ length: 200 }, (_, i) => record(i, 100000));
  let next = 0;
  net.a.more = () => { while (next < sent.length && net.a.bulk.waiting(DATA) < 512 * 1024) net.a.bulk.write(DATA, sent[next++]); };
  net.touch(net.a);
  net.run(800);
  const before = net.b.got[DATA].length;
  net.cut = true;
  net.run(8000);
  const asked = net.a.bulk.stats.sent;
  net.run(20000);
  assert.ok(net.a.bulk.stats.sent - asked < 30, 'much was sent to a line that is cut');
  net.cut = false;
  assert.ok(net.run(3000, () => net.b.got[DATA].length > before + 3), 'it does not go on after the line is back');
  assert.ok(net.run(60000, () => net.b.got[DATA].length === sent.length) && same(net.b.got[DATA], sent));
  for (let i = 0; i < 100; i++) sent.push(record(1000 + i, 100000));
  net.touch(net.a);
  net.run(200);
  net.there = net.back = { ...LINE, kbit: 2e4, wayMs: 60, lose: 0.02 };
  net.a.bulk.moved();
  net.b.bulk.moved();
  assert.ok(net.run(60000, () => net.b.got[DATA].length === sent.length) && same(net.b.got[DATA], sent), 'another way: something else arrived');
});

test('where there is no room, no more is sent than fits – and it goes on by itself when there is', () => {
  const net = new Net({ wayMs: 5, lose: 0.02 }, { dataWindow: 1 << 20 });
  net.b.release = net.b.keep = false;
  let n = 0;
  net.a.more = () => { while (n < 200 && net.a.bulk.waiting(DATA) < 512 * 1024) net.a.bulk.write(DATA, record(n++, 100000)); };
  net.touch(net.a);
  net.run(10000);
  assert.ok(net.b.unreleased >= 900000 && net.b.unreleased <= 1 << 20, `not to the end of the window: ${net.b.unreleased}`);
  const sent = net.a.bulk.stats.sent;
  net.run(20000);
  assert.ok(net.a.bulk.stats.sent - sent < 20, 'it went on sending to a disk that stands still');
  net.cut = true; // (the word that there is room again is lost: it is asked for)
  net.b.bulk.release(net.b.unreleased);
  net.b.release = true;
  net.touch(net.b);
  net.run(100);
  net.cut = false;
  assert.ok(net.run(60000, () => net.b.gotBytes === 200 * 100000), `it did not go on: ${net.b.gotBytes}`);
});

test('records of a size that may not be are refused', () => {
  const { a } = new Net({});
  assert.equal(a.bulk.write(TALK, new Uint8Array(0)), false);
  assert.equal(a.bulk.write(TALK, new Uint8Array(TALK_MAX + 1)), false);
  assert.equal(a.bulk.write(DATA, new Uint8Array(DATA_MAX + 1)), false);
  assert.equal(a.bulk.waiting(), 0);
  assert.equal(a.bulk.pump(1), -1);
});

/* ------------------------------------------------ another end that does not keep to the rules */

const MOST = 2n ** 64n;
function packet(head, number, at, n) {
  const b = new Uint8Array(24 + n).fill(1), v = new DataView(b.buffer);
  v.setUint32(0, head);
  v.setUint32(4, 0);
  v.setBigUint64(8, BigInt(number));
  v.setBigUint64(16, BigInt(at));
  return b;
}
function answer(runs, newest, here, may, missing, count) {
  const b = new Uint8Array(52 + runs * 8), v = new DataView(b.buffer);
  b[0] = runs;
  v.setBigUint64(12, BigInt(newest));
  v.setBigUint64(28, 65536n); // (TALK's window)
  v.setBigUint64(36, BigInt(here));
  v.setBigUint64(44, BigInt(may));
  for (let i = 0; i < runs; i++) {
    v.setUint32(52 + i * 8, i ? 1 : missing);
    v.setUint32(56 + i * 8, count);
  }
  return b;
}

test('another end that does not keep to the rules is done with', () => {
  const breaks = (fn, written = 0) => {
    const told = { broken: 0, records: 0 };
    const b = new Bulk({ send() {}, ack() {}, record() { told.records++; }, broken() { told.broken++; } });
    if (written) { b.write(DATA, new Uint8Array(written)); b.pump(1); }
    fn(b);
    return told.broken === 1 && b.broken && b.pump(5) === -1 && !b.write(TALK, new Uint8Array(1)) && !told.records;
  };
  const takes = (p) => breaks((b) => b.onPacket(p, 1));
  const long = (n) => { const p = packet(0x01000000, 1, 0, 8); new DataView(p.buffer).setUint32(24, n); return p; };
  for (const [what, p] of Object.entries({
    'a cut one': new Uint8Array(23),
    'no such stream': packet(0x02000000, 1, 0, 5),
    'zeros that are none': packet(0x00000001, 1, 0, 5),
    'number 0': packet(0x01000000, 0, 0, 5),
    'an empty piece': packet(0x01000000, 1, 0, 0),
    'a question with something in it': packet(0x81000000, 1, 0, 5),
    'beyond the window': packet(0x01000000, 1, 17 * 2 ** 20, 5),
    'a place that goes round': packet(0x01000000, 1, MOST - 3n, 5),
    'a place beyond 2^53': packet(0x01000000, 1, 2n ** 53n, 5),
    'a number far ahead': packet(0x01000000, 2n ** 40n, 0, 5),
    'a number beyond 2^53': packet(0x01000000, 2n ** 60n, 0, 5),
    'a record too long': long(DATA_MAX + 1),
    'a record of nothing': long(0),
  })) assert.ok(takes(p), `taken: ${what}`);

  const hears = (p) => breaks((b) => b.onAck(p, 2), 100000);
  for (const [what, p] of Object.entries({
    'a cut one': new Uint8Array(3),
    'nothing at all': new Uint8Array(0),
    'a packet that was never sent': answer(1, 5000, 0, 65536, 0, 1),
    'bytes that were never sent': answer(1, 1, 99999999, 99999999, 0, 1),
    'a window that goes back': answer(1, 1, 100, 50, 0, 1),
    'a place beyond 2^53': answer(1, 1, 0, 2n ** 60n, 0, 1),
    'before the first one': answer(1, 1, 0, 65536, 0, 2),
    'a run of none': answer(1, 1, 0, 65536, 0, 0),
    'something missing before the newest': answer(1, 2, 0, 65536, 1, 1),
  })) assert.ok(hears(p), `taken: ${what}`);
  assert.ok(!hears(answer(1, 1, 0, 65536, 0, 1)), 'a right one was refused');

  // crumbs that wait for the first byte: no more is kept than the window's share, however many come
  const b = new Bulk({ send() {}, ack() {}, record() {}, broken() {} });
  for (let at = 1, n = 0; at < 200000; at += 2) {
    b.onPacket(packet(0x01000000, ++n, at, 1), 1);
    if (n % 1000 === 0) b.pump(n / 1000);
  }
  assert.ok(!b.broken && b.stats.early <= (16 << 20) / 512 + 65, `so many crumbs were kept: ${b.stats.early}`);
});

// Mostly what an end would really get – packets and answers, out of order, some twice, most of them untouched – so that the
// changed ones come in the middle of something.
for (const spoil of [false, true]) {
  test(`anything at all${spoil ? ', some of it changed' : ', out of order and again'}: broken or not, and nothing else`, () => {
    const d = dice(99);
    let broke = 0;
    const rounds = spoil ? 400 : 150;
    for (let round = 0; round < rounds; round++) {
      const waiting = [[], []], ends = [];
      for (const e of [0, 1]) {
        ends.push(new Bulk({
          send: (p) => waiting[1 - e].push({ p, ack: false }),
          ack: (p) => waiting[1 - e].push({ p: p.slice(), ack: true }),
          record: (s, r) => { if (s === DATA) ends[e].release(r.length); },
          broken() {},
        }));
      }
      for (let i = 0, t = 1; i < 80 && !ends[0].broken && !ends[1].broken; i++) {
        t += d.part() * 10;
        for (const e of ends) {
          if (!d.upTo(3)) e.write(d.upTo(2) ? DATA : TALK, new Uint8Array(1 + d.upTo(d.upTo(2) ? 60000 : 50)));
          e.pump(t, 6);
        }
        for (const e of [0, 1]) {
          const inn = waiting[e];
          for (let k = Math.min(inn.length, d.upTo(12)); k--;) {
            const which = d.upTo(inn.length);
            let { p, ack } = inn[which];
            if (d.upTo(10)) inn.splice(which, 1); // (else it comes once more)
            if (spoil && !d.upTo(600)) {
              p = p.slice();
              for (let c = 1 + d.upTo(3); c--;) p[d.upTo(Math.min(p.length, 60))] = d.next() & 255;
            } else if (spoil && !d.upTo(2000)) {
              p = p.slice(0, d.upTo(p.length + 1));
            }
            ends[e][ack ? 'onAck' : 'onPacket'](p, t);
          }
        }
      }
      if (ends[0].broken || ends[1].broken) broke++;
    }
    assert.ok(spoil ? broke > rounds / 10 && broke < rounds * 0.97 : !broke, `so many broke: ${broke} of ${rounds}`);
  });
}

test('the work itself is small enough for a phone', () => {
  const net = new Net({ kbit: 1e7, wayMs: 0.1, queue: 4 << 20 }, {}, { piece: 16 * 1024 });
  net.b.keep = false;
  const block = new Uint8Array(256 * 1024);
  net.a.more = () => { while (net.a.bulk.waiting(DATA) < 2 << 20) net.a.bulk.write(DATA, block); };
  const from = process.cpuUsage();
  net.touch(net.a);
  net.run(300);
  const { user, system } = process.cpuUsage(from), mb = net.b.gotBytes / 1e6, took = (user + system) / 1e6;
  assert.ok(mb / took > 50, `slow: ${(mb / took).toFixed(0)} MB/s with the made-up line`);
});
