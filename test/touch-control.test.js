// A phone as the computer's mouse and keyboard (public/touch-control.js, and the text's way in public/remote-control.js),
// without a phone: fingers at given places and times, a keyboard's changes to its field, packets that get lost.
// (In a browser, against the real native sharer: test/browser/phone_session.py.)
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const context = { TextEncoder, TextDecoder, Uint8Array, DataView, Math, Number, String, JSON, Map, Set, Array, btoa, atob };
context.globalThis = context;
for (const f of ['remote-control.js', 'touch-control.js']) vm.runInNewContext(fs.readFileSync(new URL(`../public/${f}`, import.meta.url), 'utf8'), context);
const R = context.ScreenShareRemote;
const { Gestures, View, change } = context.ScreenShareTouch;
const plain = (v) => JSON.parse(JSON.stringify(v));

/* ------------------------------------------------ fingers */

/** What came of the fingers, in short words. */
function hand() {
  const said = [];
  const r = Math.round;
  const g = new Gestures({
    tap: (x, y, n) => said.push(`tap ${r(x)},${r(y)}${n > 1 ? ` x${n}` : ''}`),
    long: (x, y) => said.push(`long ${r(x)},${r(y)}`),
    glide: (x, y) => said.push(`glide ${r(x)},${r(y)}`),
    grab: (x, y) => said.push(`grab ${r(x)},${r(y)}`),
    drag: (x, y) => said.push(`drag ${r(x)},${r(y)}`),
    drop: () => said.push('drop'),
    scroll: (x, y, dx, dy, first) => said.push(first ? 'scroll' : `by ${r(dx)},${r(dy)}`),
    pinch: (x, y, k) => said.push(`pinch ${k.toFixed(2)}`),
  });
  return { g, said, take: () => said.splice(0) };
}

test('one touch: a click where the finger came down; trembling is not a move', () => {
  const { g, take } = hand();
  g.down(1, 100, 200, 0);
  g.move(1, 104, 203, 40);
  g.up(1, 104, 203, 90);
  assert.deepEqual(take(), ['tap 100,200']);
});

test('two touches soon after each other: the second click is at the first one\'s place (the computer counts it as a double click)', () => {
  const { g, take } = hand();
  g.down(1, 100, 200, 0); g.up(1, 100, 200, 60);
  assert.deepEqual(take(), ['tap 100,200'], 'the first one does not wait');
  g.down(2, 118, 190, 200); g.up(2, 118, 190, 260);
  assert.deepEqual(take(), ['tap 100,200 x2']);
  g.down(3, 105, 195, 400); g.up(3, 105, 195, 450);
  assert.deepEqual(take(), ['tap 100,200 x3']);
  // later, or elsewhere: a click of its own
  g.down(4, 100, 200, 900); g.up(4, 100, 200, 950);
  g.down(5, 300, 200, 1050); g.up(5, 300, 200, 1100);
  assert.deepEqual(take(), ['tap 100,200', 'tap 300,200']);
});

test('a long touch: a right click when its time is up, and nothing more from that finger', () => {
  const { g, take } = hand();
  g.down(1, 50, 60, 0);
  assert.equal(g.deadline, 500);
  g.tick(499);
  assert.deepEqual(take(), []);
  g.tick(500);
  assert.deepEqual(take(), ['long 50,60']);
  g.move(1, 150, 160, 600); g.up(1, 150, 160, 700);
  assert.deepEqual(take(), []);
  // a timer that is late: the finger's next event says it
  g.down(2, 50, 60, 2000); g.up(2, 50, 60, 2600);
  assert.deepEqual(take(), ['long 50,60']);
});

test('a touch and one that stays: a drag – and its press waits until the computer would not count it as a double click', () => {
  const { g, take } = hand();
  g.down(1, 100, 100, 0); g.up(1, 100, 100, 50); take();
  g.down(2, 102, 101, 200);
  g.tick(380); // (stays: it is a drag)
  assert.deepEqual(take(), []);
  g.move(2, 150, 140, 450);
  assert.deepEqual(take(), [], 'the first click was 400 ms ago: a press now would open what is to be taken hold of');
  assert.equal(g.deadline, 570);
  g.tick(570);
  assert.deepEqual(take(), ['grab 102,101', 'drag 150,140']);
  g.move(2, 160, 150, 600); g.up(2, 160, 150, 650);
  assert.deepEqual(take(), ['drag 160,150', 'drop']);
  // a quick one: let go before the press could go – the whole of it is done when it can
  g.down(3, 10, 10, 5000); g.up(3, 10, 10, 5050); take();
  g.down(4, 10, 10, 5150); g.move(4, 60, 10, 5200); g.up(4, 90, 10, 5250);
  assert.deepEqual(take(), []);
  g.tick(g.deadline);
  assert.deepEqual(take(), ['grab 10,10', 'drag 90,10', 'drop']);
  // … or when the next touch comes, before it
  g.down(5, 10, 10, 8000); g.up(5, 10, 10, 8050); take();
  g.down(6, 10, 10, 8150); g.move(6, 60, 10, 8200); g.up(6, 60, 10, 8250);
  g.down(7, 200, 200, 8300);
  assert.deepEqual(take(), ['grab 10,10', 'drag 60,10', 'drop']);
  g.up(7, 200, 200, 8350);
  assert.deepEqual(take(), ['tap 200,200']);
  // the computer's own double-click time, when it said it
  g.doubleClickMs = 200;
  g.down(8, 10, 10, 9000); g.up(8, 10, 10, 9050); take();
  g.down(9, 10, 10, 9150); g.move(9, 60, 10, 9280);
  assert.deepEqual(take(), ['grab 10,10', 'drag 60,10']);
});

test('one finger that moves: a glide – no click at its end; with the "drag" button on: a drag', () => {
  const { g, take } = hand();
  g.down(1, 100, 100, 0); g.move(1, 130, 100, 30); g.move(1, 140, 110, 60); g.up(1, 140, 110, 90);
  assert.deepEqual(take(), ['glide 130,100', 'glide 140,110']);
  g.grabAtOnce = true;
  g.down(2, 100, 100, 1000); g.move(2, 130, 100, 1030); g.up(2, 130, 100, 1090);
  assert.deepEqual(take(), ['grab 100,100', 'drag 130,100', 'drop']);
  g.down(3, 100, 100, 3000); g.up(3, 100, 100, 3050);
  assert.deepEqual(take(), ['tap 100,100'], 'a touch that does not move is a click still');
});

test('two fingers: along is the wheel, apart makes the picture bigger – and no click ever comes of them', () => {
  const { g, take } = hand();
  g.down(1, 100, 300, 0); g.down(2, 200, 300, 20);
  for (let i = 1; i <= 5; i++) { g.move(1, 100, 300 - i * 10, 20 + i * 16); g.move(2, 200, 300 - i * 10, 24 + i * 16); }
  g.up(1, 100, 250, 150);
  g.move(2, 230, 250, 160); g.up(2, 230, 250, 170);
  const scrolled = take();
  assert.equal(scrolled[0], 'scroll');
  assert.ok(scrolled.length > 5 && scrolled.slice(1).every((s) => /^by 0,-\d$/.test(s)), scrolled.join(' | '));
  assert.ok(scrolled.every((s) => !/tap|long|grab|glide/.test(s)));

  g.down(3, 150, 300, 1000); g.down(4, 170, 300, 1010);
  for (let i = 1; i <= 6; i++) { g.move(3, 150 - i * 10, 300, 1010 + i * 16); g.move(4, 170 + i * 10, 300, 1014 + i * 16); }
  g.up(4, 230, 300, 1200); g.up(3, 90, 300, 1210);
  const pinched = take();
  assert.ok(pinched.length >= 3 && pinched.every((s) => /^pinch 1\.\d+$/.test(s)), pinched.join(' | '));

  // one finger stays, the other goes away from it: that is a pinch too
  g.down(5, 100, 300, 2000); g.down(6, 140, 300, 2010);
  for (let i = 1; i <= 6; i++) g.move(6, 140 + i * 9, 300, 2010 + i * 16);
  g.up(6, 194, 300, 2200); g.up(5, 100, 300, 2210);
  assert.ok(take().every((s) => /^pinch/.test(s)));

  // two fingers that only touch, for however long: nothing; a touch after it is the first one again
  g.down(7, 100, 300, 3000); g.down(8, 200, 300, 3010); g.tick(4000); g.up(7, 100, 300, 4100); g.up(8, 200, 300, 4120);
  assert.deepEqual(take(), []);
  g.down(9, 200, 300, 4200); g.up(9, 200, 300, 4250);
  assert.deepEqual(take(), ['tap 200,300']);
  // three: nothing
  g.down(1, 1, 1, 6000); g.down(2, 90, 1, 6005); g.down(3, 180, 1, 6010);
  g.move(1, 60, 60, 6050); g.up(1, 60, 60, 6100); g.up(2, 90, 1, 6110); g.up(3, 180, 1, 6120);
  assert.deepEqual(take(), []);
});

test('a finger the system takes (a call, its own gesture) clicks nothing, and lets go of what it held', () => {
  const { g, take } = hand();
  g.down(1, 100, 100, 0); g.cancel(1, 100); g.tick(1000);
  assert.deepEqual(take(), []);
  g.down(1, 100, 100, 2000); g.up(1, 100, 100, 2050); take();
  g.down(2, 100, 100, 2150); g.tick(2330); g.tick(2570); g.move(2, 150, 100, 2600);
  assert.deepEqual(take(), ['grab 100,100', 'drag 150,100']);
  g.cancel(2, 2700);
  assert.deepEqual(take(), ['drop']);
  g.reset();
  assert.deepEqual(take(), [], 'once');
  // a second finger during a drag changes nothing about it
  g.grabAtOnce = true;
  g.down(3, 10, 10, 5000); g.move(3, 50, 10, 5050); g.down(4, 200, 200, 5100); g.move(4, 260, 200, 5150); g.move(3, 70, 10, 5200);
  g.up(4, 260, 200, 5250); g.up(3, 70, 10, 5300);
  assert.deepEqual(take(), ['grab 10,10', 'drag 50,10', 'drag 70,10', 'drop']);
});

/* ------------------------------------------------ the picture here */

test('the picture made bigger: the point between the fingers stays under them, no needless black, and every click finds its place', () => {
  // portrait and sideways, a wide picture and an upright one
  for (const [w, h, pw, ph] of [[390, 640, 1920, 1080], [844, 340, 1920, 1080], [390, 640, 1080, 1920], [844, 340, 1080, 1920], [360, 360, 2560, 1080]]) {
    const v = new View();
    v.fit(w, h, pw, ph);
    assert.equal(v.css, '', 'as big as fits: the element is left alone');
    const cx = w * 0.6;
    const cy = h * 0.5;
    const before = v.picture(cx, cy);
    v.zoom(3, cx, cy);
    const after = v.picture(cx, cy);
    if (v.pw * 3 >= w) assert.ok(Math.abs(before.x - after.x) < 1e-9, `${w}x${h}`);
    if (v.ph * 3 >= h) assert.ok(Math.abs(before.y - after.y) < 1e-9, `${w}x${h}`);
    for (let i = 0; i < 50; i++) v.pan(Math.cos(i) * 400, Math.sin(i * 2) * 400);
    // the picture's edges: at the place's or outside it, or – where it is smaller – as much black on both sides
    const near = [v.x + ((w - v.pw) / 2) * v.z, v.y + ((h - v.ph) / 2) * v.z];
    [[near[0], v.pw * v.z, w], [near[1], v.ph * v.z, h]].forEach(([at, size, place]) => {
      if (size > place + 1e-6) assert.ok(at <= 1e-6 && at + size >= place - 1e-6, `${at} ${size} ${place}`);
      else assert.ok(Math.abs(at - (place - size) / 2) < 1e-6);
    });
    v.show(1, 1);
    const corner = v.picture(w, h);
    assert.ok(corner.x >= 1 - 1e-9 && corner.y >= 1 - 1e-9, 'its far corner can be seen');
    v.zoom(0.01, 0, 0);
    assert.equal(v.z, 1);
    assert.equal(v.css, '');
  }
});

test('the phone turned while a part of the picture is shown: what was in the middle is there again', () => {
  const v = new View();
  v.fit(390, 640, 1920, 1080);
  v.zoom(4, 195, 320);
  v.show(0.3, 0.7, 0.5);
  const mid = v.picture(195, 320);
  v.fit(844, 300, 1920, 1080);
  const now = v.picture(422, 150);
  assert.ok(Math.abs(mid.x - now.x) < 0.01 && Math.abs(mid.y - now.y) < 0.01, JSON.stringify([mid, now]));
});

/* ------------------------------------------------ the keyboard's text */

test('what a keyboard did to its field: so many characters away, this written', () => {
  const of = (was, is) => plain(change(was, is));
  assert.deepEqual(of('abc', 'abcd'), { back: 0, text: 'd' });
  assert.deepEqual(of('abc', 'ab'), { back: 1, text: '' });
  assert.deepEqual(of('abc', 'abc'), { back: 0, text: '' });
  assert.deepEqual(of('xx tehn ', 'xx then '), { back: 4, text: 'hen ' }, 'corrected in the middle: from there on again');
  assert.deepEqual(of('arviz', 'árvíz'), { back: 5, text: 'árvíz' });
  assert.deepEqual(of('jo', 'jó'), { back: 1, text: 'ó' });
  // an emoji is one character, however long it is; put together from another one it is written anew
  assert.deepEqual(of('a👍', 'a'), { back: 1, text: '' });
  assert.deepEqual(of('👨‍👩‍👧‍👦', ''), { back: 1, text: '' });
  assert.deepEqual(of('👍', '👍🏽'), { back: 1, text: '👍🏽' });
  assert.deepEqual(of('🇭🇺', '🇭🇺🇪🇺'), { back: 0, text: '🇪🇺' });
  assert.deepEqual(of('😀', '😁'), { back: 1, text: '😁' }, 'never half of a character');
  // an accent of its own that comes to a letter
  assert.deepEqual(of('xo', 'xo\u0308'), { back: 1, text: 'o\u0308' });
});

test('any way of editing, replayed as Backspaces and text, gives the field\'s text', () => {
  const letters = ['a', 'á', 'ő', 'ű', ' ', 'z', '😀', '👍🏽', '🇭🇺', '👨‍👩‍👧', '\n', '€'];
  let seed = 7;
  const next = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; };
  let field = [];
  const there = []; // (the computer's text, as its characters)
  let was = '';
  for (let i = 0; i < 4000; i++) {
    const kind = next(10);
    if (kind < 6) field.push(letters[next(letters.length)]);
    else if (kind < 8) field = field.slice(0, Math.max(0, field.length - 1 - next(3)));
    else { const at = Math.max(0, field.length - 1 - next(6)); field = [...field.slice(0, at), letters[next(letters.length)], ...field.slice(at + 1)]; } // (a correction)
    const is = field.join('');
    const { back, text } = change(was, is);
    there.splice(there.length - back, back);
    there.push(...R.characters(text));
    was = is;
    assert.equal(there.join(''), is);
    if (field.length > 300) field = field.slice(0, 20);
  }
});

test('what can be typed: accents with their letters, line ends as Enter, nothing invisible', () => {
  assert.equal(R.typable('a\u0301rvi\u0301ztűrő'), 'árvíztűrő');
  assert.equal(R.typable('egy\r\nkettő\rhárom\u2028négy'), 'egy\nkettő\nhárom\nnégy');
  assert.equal(R.typable('\u0000\u0007\u001b\u007f\u0085a\u200b\ufeff\b\t'), 'a\b\t');
  assert.equal(R.typable('x\ud83dy\ude00z😀'), 'xyz😀', 'no half of a character');
});

/** A computer that takes text as native/common/input.h's Receiver does, over a line that loses packets. */
function computer({ lose = () => false, roundMs = 40 } = {}) {
  const clock = { t: 0 };
  const line = [];
  const got = { text: '', other: [], pieces: 0, order: [] };
  const typist = new R.Typist((...events) => {
    if (!lose()) line.push({ at: clock.t + roundMs / 2, events });
  }, () => clock.t);
  const step = (ms) => {
    clock.t += ms;
    while (line.length && line[0].at <= clock.t) {
      const { events, typed } = line.shift();
      if (typed !== undefined) { typist.typed(typed); continue; }
      let heard = false;
      for (const e of events) {
        const bytes = R.encodeEvent(e);
        assert.ok(bytes, 'only what can be sent');
        if (e.type !== R.EV.text) { got.other.push(e); got.order.push(e.a); continue; }
        heard = true;
        const text = new TextDecoder('utf-8', { fatal: true }).decode(bytes.subarray(6));
        assert.ok(bytes[5] <= 240 && bytes.length === 6 + bytes[5]);
        if (e.n !== got.pieces) continue;
        got.pieces++;
        got.text += text;
        got.order.push(text);
      }
      if (heard && !lose()) line.push({ at: clock.t + roundMs / 2, typed: got.pieces });
      line.sort((a, b) => a.at - b.at);
    }
    typist.again();
  };
  const settle = (max = 60000) => { for (let t = 0; t < max && (typist.busy || line.length); t += 10) step(10); };
  return { typist, got, step, settle, clock };
}

test('text over a line that loses every third packet: all of it, once, in order; long text too', () => {
  let n = 0;
  const c = computer({ lose: () => ++n % 3 === 0 });
  const long = 'Árvíztűrő tükörfúrógép 👨‍👩‍👧 – '.repeat(300);
  c.typist.write('szia ');
  c.typist.write(long);
  c.typist.write('\b\bvége\n');
  c.settle();
  assert.equal(c.got.text, `szia ${long}\b\bvége\n`);
  assert.equal(c.typist.busy, false);
});

test('a key and a click wait for the text before them – whatever gets lost', () => {
  let seed = 3;
  const lose = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % 100 < 40; };
  // (only what carries text is lost here: a key's own loss is the held state's matter, sent every 100 ms)
  const c = computer({ lose });
  c.typist.write('első');
  c.typist.then({ type: R.EV.key, a: 0x28, b: 1 }, { type: R.EV.key, a: 0x28, b: 0 });
  c.typist.write('második');
  c.settle();
  const at = (x) => c.got.order.indexOf(x);
  assert.equal(c.got.text, 'elsőmásodik');
  if (at(0x28) >= 0) assert.ok(at('első') < at(0x28) && at(0x28) < at('második'), c.got.order.join(' '));
  // nothing waits: at once
  const quick = computer();
  quick.typist.then({ type: R.EV.key, a: 4, b: 1 });
  assert.equal(quick.typist.busy, false);
  // a pointer's moves behind a text: only the last one of them
  quick.typist.write('x');
  for (let i = 0; i < 50; i++) quick.typist.then({ type: R.EV.moveAbs, a: i, b: i });
  quick.settle();
  assert.deepEqual(quick.got.other.filter((e) => e.type === R.EV.moveAbs).map((e) => e.a), [49]);
});

test('a piece of text on the wire: type 8, its number, its length, its UTF-8 (native/common/input.h)', () => {
  const bytes = new TextEncoder().encode('ő\n');
  assert.deepEqual([...R.encodeEvent({ type: R.EV.text, n: 0x01020304, bytes })], [8, 1, 2, 3, 4, 3, 0xc5, 0x91, 0x0a]);
  assert.equal(R.encodeEvent({ type: R.EV.text, n: 0, bytes: new Uint8Array(241) }), null);
  assert.equal(R.encodeEvent({ type: R.EV.text, n: 0, bytes: new Uint8Array(0) }), null);
  assert.equal(R.encodeEvent({ type: 9 }), null);
  // four pieces that go again fit one packet
  const packer = new R.InputPacker();
  const four = [0, 1, 2, 3].map((n) => ({ type: R.EV.text, n, bytes: new Uint8Array(240).fill(97) }));
  assert.ok(packer.packet(four, 1).length <= 1100);
  assert.equal(packer.taken, 4);
});
