// What the browser's controller (public/remote-control.js: createController) sends for the events a browser gives –
// with a page made here (no browser needed): several mouse buttons at once, the black bars beside the picture,
// a cancelled pointer, the keys macOS never says the release of. What arrives is taken as the computer takes it:
// each block once (input.h's Receiver), so "pressed once, released once" is what is counted.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const SOURCE = fs.readFileSync(new URL('../public/remote-control.js', import.meta.url), 'utf8');

/** An event target with the capture listeners the controller uses. */
class Target {
  constructor() { this.listeners = new Map(); }
  addEventListener(name, fn) { if (!this.listeners.has(name)) this.listeners.set(name, new Set()); this.listeners.get(name).add(fn); }
  removeEventListener(name, fn) { this.listeners.get(name)?.delete(fn); }
  emit(name, ev) { for (const fn of [...(this.listeners.get(name) || [])]) fn(ev); }
}

/** A page with a 1600×900 picture in an 1000×800 box: 118.75 px black above and below it – or another picture and box, on a
 *  display with `dots` pixels to a CSS one. */
function page({ ua = 'Mozilla/5.0 (Windows NT 10.0) Chrome/159.0', mode = 'remote', its = [1600, 900], box = [1000, 800], dots = 1 } = {}) {
  const doc = new Target();
  doc.visibilityState = 'visible';
  doc.box = null; // a box of the page's own (<dialog>) that is open
  doc.querySelector = (what) => (what === 'dialog[open]' ? doc.box : null);
  doc.pointerLockElement = null;
  doc.exitPointerLock = () => { doc.pointerLockElement = null; doc.emit('pointerlockchange', {}); };
  const win = new Target();
  const timers = new Set();
  const newPicture = () => Object.assign(new Target(), {
    width: its[0], height: its[1], style: {},
    getBoundingClientRect: () => ({ left: 0, top: 0, width: box[0], height: box[1] }),
    setPointerCapture() {},
    requestPointerLock() { doc.pointerLockElement = this; doc.emit('pointerlockchange', {}); return Promise.resolve(); },
  });
  const picture = newPicture();
  const context = {
    TextEncoder, Uint8Array, DataView, Math, Number, Promise, String, JSON, queueMicrotask, btoa, atob, devicePixelRatio: dots,
    document: doc, performance: { timeOrigin: 0, now: () => 1 }, navigator: { userAgent: ua, platform: /Mac/.test(ua) ? 'MacIntel' : 'Win32' },
    addEventListener: (n, f) => win.addEventListener(n, f), removeEventListener: (n, f) => win.removeEventListener(n, f),
    setInterval: (fn) => { timers.add(fn); return fn; }, clearInterval: (fn) => timers.delete(fn),
  };
  context.globalThis = context;
  vm.runInNewContext(SOURCE, context);
  const E = context.ScreenShareRemote.EV;

  // the computer: every block once, as input::Receiver – and what is held there now
  const got = { events: [], buttons: 0, keys: new Set(), last: 0 };
  const take = (body) => {
    const v = new DataView(body.buffer, body.byteOffset, body.byteLength);
    const blocks = [];
    for (let at = 0; at < body.length;) {
      const seq = v.getUint32(at);
      const n = body[at + 12];
      at += 13;
      const events = [];
      for (let i = 0; i < n; i++) {
        const type = body[at];
        const size = { 1: 5, 2: 5, 3: 3, 4: 5, 5: 4, 6: 34, 7: 14 }[type];
        if (type === E.button) events.push(['button', body[at + 1], body[at + 2]]);
        else if (type === E.key) events.push(['key', v.getUint16(at + 1), body[at + 3]]);
        else if (type === E.moveAbs) events.push(['abs', v.getUint16(at + 1), v.getUint16(at + 3)]);
        else if (type === E.moveRel) events.push(['rel', v.getInt16(at + 1), v.getInt16(at + 3)]);
        else if (type === E.wheel) events.push(['wheel', v.getInt16(at + 1), v.getInt16(at + 3)]);
        else if (type === E.state) events.push(['state', body[at + 1]]);
        at += size;
      }
      blocks.push({ seq, events });
    }
    for (const { seq, events } of blocks.reverse()) {
      if (seq <= got.last) continue;
      got.last = seq;
      for (const e of events) {
        got.events.push(e);
        if (e[0] === 'button') got.buttons = e[2] ? got.buttons | (1 << e[1]) : got.buttons & ~(1 << e[1]);
        if (e[0] === 'key') { if (e[2]) got.keys.add(e[1]); else got.keys.delete(e[1]); }
      }
    }
    return true;
  };
  const back = { times: 0 };
  const ctl = context.ScreenShareRemote.createController({ element: picture, send: take, offset: () => 0, mode, onTakeBack: () => { back.times++; ctl.stop(); } });
  const settle = () => new Promise((r) => { setImmediate(r); });
  let stamp = 0;
  const pointer = async (type, { x = 500, y = 400, button = -1, buttons = 0, target = picture, id = 1, ...more } = {}) => {
    const ev = { type, clientX: x, clientY: y, button, buttons, target, pointerId: id, pointerType: 'mouse', timeStamp: ++stamp, movementX: 0, movementY: 0, preventDefault() {}, ...more };
    doc.emit(type, ev);
    await settle();
  };
  const key = async (type, code, more = {}) => {
    win.emit(type, { type, code, repeat: false, metaKey: false, target: null, preventDefault() {}, stopImmediatePropagation() {}, ...more });
    await settle();
  };
  const wheel = async (deltaY, { x = 500, y = 400, target = picture } = {}) => {
    picture.emit('wheel', { type: 'wheel', deltaX: 0, deltaY, deltaMode: 0, clientX: x, clientY: y, target, preventDefault() {} });
    await settle();
  };
  const presses = (b) => got.events.filter((e) => e[0] === 'button' && e[1] === b).map((e) => e[2]);
  return { doc, win, picture, newPicture, timers, ctl, got, back, pointer, key, wheel, presses, settle };
}

const LEFT = 1, RIGHT = 2, MIDDLE = 3;

test('two buttons at once: left down, right down, left up, right up – each pressed and released once', async () => {
  // as Chrome gives them: the second press and the first release come as moves (Pointer Events: chorded buttons)
  for (const raw of [true, false]) {
    const p = page();
    if (raw) await p.pointer('pointerrawupdate', { x: 480 });
    await p.pointer('pointerdown', { button: 0, buttons: 1 });
    if (raw) await p.pointer('pointerrawupdate', { button: 2, buttons: 3 });
    await p.pointer('pointermove', { button: 2, buttons: 3 });
    assert.equal(p.got.buttons, (1 << LEFT) | (1 << RIGHT), 'both held');
    if (raw) await p.pointer('pointerrawupdate', { button: 0, buttons: 2 });
    await p.pointer('pointermove', { button: 0, buttons: 2 });
    assert.equal(p.got.buttons, 1 << RIGHT, 'the left one let go, the right one held');
    await p.pointer('pointerup', { button: 2, buttons: 0 });
    assert.deepEqual(p.presses(LEFT), [1, 0]);
    assert.deepEqual(p.presses(RIGHT), [1, 0]);
    assert.equal(p.got.buttons, 0, 'nothing left held');
  }
});

test('three buttons, let go in any order: nothing left held', async () => {
  const p = page();
  await p.pointer('pointerdown', { button: 1, buttons: 4 });
  await p.pointer('pointermove', { button: 0, buttons: 5 });
  await p.pointer('pointermove', { button: 2, buttons: 7 });
  await p.pointer('pointermove', { button: 1, buttons: 3 });
  await p.pointer('pointermove', { button: 2, buttons: 1 });
  await p.pointer('pointerup', { button: 0, buttons: 0 });
  for (const b of [LEFT, RIGHT, MIDDLE]) assert.deepEqual(p.presses(b), [1, 0]);
  assert.equal(p.got.buttons, 0);
});

test('a cancelled pointer lets everything go (once)', async () => {
  const p = page();
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.pointer('pointermove', { button: 2, buttons: 3 });
  await p.pointer('pointercancel', { button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), [1, 0]);
  assert.deepEqual(p.presses(RIGHT), [1, 0]);
  assert.equal(p.got.buttons, 0);
  // even when the browser still lists the buttons with it
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.pointer('pointercancel', { button: 0, buttons: 1 });
  assert.deepEqual(p.presses(LEFT), [1, 0, 1, 0]);
});

test('a click in the black bar beside the picture does not reach the computer; one that starts on the picture is let go outside too', async () => {
  const p = page();
  // the bar above the picture: no press, no release, nothing when dragged onto the picture
  await p.pointer('pointerdown', { y: 20, button: 0, buttons: 1 });
  await p.pointer('pointermove', { y: 300, buttons: 1 });
  await p.pointer('pointerup', { y: 300, button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), []);
  // the wheel there: nothing either; on the picture: one notch
  await p.wheel(-100, { y: 20 });
  assert.equal(p.got.events.filter((e) => e[0] === 'wheel').length, 0);
  await p.wheel(-100);
  assert.deepEqual(p.got.events.filter((e) => e[0] === 'wheel'), [['wheel', 120, 0]]);
  // started on the picture, let go in the bar: the release arrives, at the picture's edge
  await p.pointer('pointerdown', { y: 300, button: 0, buttons: 1 });
  await p.pointer('pointermove', { y: 20, buttons: 1 });
  // (another button pressed out there while dragging: that click started in the bar)
  await p.pointer('pointermove', { y: 20, button: 2, buttons: 3 });
  await p.pointer('pointermove', { y: 20, button: 2, buttons: 1 });
  await p.pointer('pointerup', { y: 20, button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), [1, 0]);
  assert.deepEqual(p.presses(RIGHT), []);
  assert.equal(p.got.events.filter((e) => e[0] === 'abs').at(-1)[2], 0, 'dragged out at the top: the top edge');
  assert.equal(p.got.buttons, 0);
});

/** The pixel of a screen `size` wide that a place sent there means, as a sharer takes it (common/pointer.h: fromWire). */
const pixel = (wire, size) => Math.floor((wire * (size - 1) + 32767) / 65535);

test('a click means the pixel that is seen under it, and both edges of the picture can be reached', async () => {
  for (const [its, box, dots] of [[[1920, 1080], [1920, 1080], 1], [[3840, 2160], [1920, 1080], 1], [[2560, 1440], [987, 555], 1], [[1366, 768], [1920, 1080], 1], [[3840, 2160], [1920, 1080], 2], [[2560, 1440], [1280, 720], 2]]) {
    const p = page({ its, box, dots });
    const s = Math.min(box[0] / its[0], box[1] / its[1]);
    const shown = its.map((v) => v * s); // (as it is drawn, in CSS pixels; what is left of the box is black)
    const last = shown.map((v) => Math.ceil(v) - 1);
    const at = async (x, y) => {
      await p.pointer('pointerdown', { x: x + (box[0] - shown[0]) / 2, y: y + (box[1] - shown[1]) / 2, button: 0, buttons: 1 });
      await p.pointer('pointerup', { x: x + (box[0] - shown[0]) / 2, y: y + (box[1] - shown[1]) / 2, button: 0, buttons: 0 });
      const [, a, b] = p.got.events.filter((e) => e[0] === 'abs').at(-1);
      return [pixel(a, its[0]), pixel(b, its[1])];
    };
    const what = `${its.join('×')} in ${box.join('×')}, ${dots} to a CSS pixel`;
    assert.deepEqual(await at(0, 0), [0, 0], `${what}: the first corner`);
    if (Number.isInteger(shown[0]) && Number.isInteger(shown[1])) assert.deepEqual(await at(last[0], last[1]), its.map((v) => v - 1), `${what}: the last corner, told in whole pixels`);
    for (let i = 1; i < 40; i++) {
      const x = Math.floor(last[0] * i / 40);
      const [px] = await at(x, Math.floor(last[1] / 2));
      assert.ok(px + 1 > x / s - 1e-6 && px < (x + 1) / s + 1e-6, `${what}: at ${x} the pixel ${px}`);
      if (s === 1) assert.equal(px, x, what);
    }
    if (dots === 1) continue;
    // a browser that tells fractions, on a fine display: each of its pixels is one of the other computer's here
    for (const x of [0.5, 100.5, 101, 733.5, last[0], last[0] + 0.5]) assert.equal((await at(x, 10.5))[0], x * dots, `${what}: at ${x}`);
    assert.deepEqual(await at(last[0] + 0.5, last[1] + 0.5), its.map((v) => v - 1), `${what}: the last corner`);
  }
});

test('the wheel turns what is under the pointer, though nothing has moved since', async () => {
  const p = page();
  await p.wheel(-100, { x: 700, y: 300 });
  await p.wheel(-100, { x: 700, y: 300 });
  assert.deepEqual(p.got.events.map((e) => e[0]), ['abs', 'wheel', 'wheel']);
  const game = page({ mode: 'gaming' });
  await game.wheel(-100);
  assert.deepEqual(game.got.events, [['wheel', 120, 0]]);
});

test('a button pressed outside the page and dragged onto the picture is not a click there', async () => {
  const p = page();
  await p.pointer('pointermove', { x: 480, buttons: 1 });
  await p.pointer('pointermove', { x: 490, buttons: 1 });
  await p.pointer('pointerup', { button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), []);
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.pointer('pointerup', { button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), [1, 0]);
});

test('losing the focus lets everything go, and a button still held does not press again until it is let go', async () => {
  const p = page();
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.key('keydown', 'KeyA');
  p.win.emit('blur', {});
  await p.settle();
  assert.equal(p.got.buttons, 0);
  assert.equal(p.got.keys.size, 0);
  await p.pointer('pointermove', { x: 510, buttons: 1 });
  assert.deepEqual(p.presses(LEFT), [1, 0]);
  await p.pointer('pointerup', { button: 0, buttons: 0 });
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.pointer('pointerup', { button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), [1, 0, 1, 0]);
});

test('a release that never came (let go outside the window): the next move says so', async () => {
  const p = page();
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.pointer('pointermove', { buttons: 0 });
  assert.deepEqual(p.presses(LEFT), [1, 0]);
  assert.equal(p.got.buttons, 0);
});

test('gaming: the click that captures the pointer is not the game\'s; chorded buttons are', async () => {
  const p = page({ mode: 'gaming' });
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.pointer('pointermove', { buttons: 1 });
  await p.pointer('pointerup', { button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), []);
  await p.pointer('pointerdown', { button: 2, buttons: 2 });
  await p.pointer('pointermove', { button: 0, buttons: 3 });
  await p.pointer('pointermove', { button: 2, buttons: 1 });
  await p.pointer('pointerup', { button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), [1, 0]);
  assert.deepEqual(p.presses(RIGHT), [1, 0]);
});

test('macOS never says the release of a key pressed with Cmd: it is a tap, and nothing stays held', async () => {
  const p = page({ ua: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) Chrome/159.0' });
  await p.key('keydown', 'MetaLeft', { metaKey: true });
  await p.key('keydown', 'KeyC', { metaKey: true }); // (no keyup for it on a Mac)
  assert.deepEqual([...p.got.keys], [227], 'only Cmd is held');
  await p.key('keydown', 'KeyZ', { metaKey: true });
  await p.key('keydown', 'KeyZ', { metaKey: true, repeat: true }); // (held down: one more each time)
  await p.key('keyup', 'MetaLeft');
  assert.equal(p.got.keys.size, 0);
  assert.deepEqual(p.got.events.filter((e) => e[0] === 'key' && e[1] === 6).map((e) => e[2]), [1, 0]);
  assert.deepEqual(p.got.events.filter((e) => e[0] === 'key' && e[1] === 29).map((e) => e[2]), [1, 0, 1, 0]);
  // a key that was down before Cmd, let go while it was held: gone with Cmd
  await p.key('keydown', 'KeyW');
  await p.key('keydown', 'MetaLeft', { metaKey: true });
  await p.key('keyup', 'MetaLeft');
  assert.equal(p.got.keys.size, 0);
  // elsewhere (Windows): a key with the Windows key is held as long as it is down
  const w = page();
  await w.key('keydown', 'MetaLeft', { metaKey: true });
  await w.key('keydown', 'KeyC', { metaKey: true });
  assert.deepEqual([...w.got.keys].sort((a, b) => a - b), [6, 227]);
});

test('left Ctrl + left Alt, in either order: this computer has the keyboard back; the second key is not sent, the first let go', async () => {
  for (const [first, second, sent] of [['ControlLeft', 'AltLeft', 224], ['AltLeft', 'ControlLeft', 226]]) {
    const p = page();
    await p.key('keydown', first);
    assert.equal(p.back.times, 0, `${first} alone is a key`);
    await p.key('keydown', second);
    assert.equal(p.back.times, 1);
    assert.deepEqual(p.got.events.filter((e) => e[0] === 'key'), [['key', sent, 1], ['key', sent, 0]]);
    await p.key('keydown', second, { repeat: true });
    assert.equal(p.back.times, 1, 'once');
  }
  // AltGr (Windows: a left Ctrl and a right Alt), the right ones, a mix of sides: keys like any other
  for (const pair of [['ControlLeft', 'AltRight'], ['ControlRight', 'AltRight'], ['ControlRight', 'AltLeft'], ['AltRight', 'ControlLeft']]) {
    const p = page();
    for (const code of pair) await p.key('keydown', code);
    assert.equal(p.back.times, 0, pair.join(' + '));
    assert.equal(p.got.keys.size, 2);
  }
});

test('a key held since before control began: its repeats are not typed at the computer', async () => {
  const p = page();
  await p.key('keydown', 'KeyK', { repeat: true });
  await p.key('keydown', 'KeyK', { repeat: true });
  await p.key('keyup', 'KeyK');
  assert.equal(p.got.events.length, 0);
  await p.key('keydown', 'KeyK');
  await p.key('keydown', 'KeyK', { repeat: true }); // (the computer repeats it itself)
  await p.key('keyup', 'KeyK');
  assert.deepEqual(p.got.events.map((e) => e[2]), [1, 0]);
});

test('a box of the page is open: the keys are its, and what was held when it opened is let go – on either side of it', async () => {
  const p = page();
  await p.key('keydown', 'ShiftLeft');
  await p.key('keydown', 'KeyA');
  assert.equal(p.got.keys.size, 2);
  p.doc.box = {};
  await p.key('keydown', 'KeyA', { repeat: true }); // (still held as the box opens)
  assert.equal(p.got.keys.size, 0);
  const before = p.got.events.length;
  for (const code of ['Tab', 'Enter', 'KeyR']) { await p.key('keydown', code); await p.key('keyup', code); }
  await p.key('keyup', 'KeyA');
  await p.key('keyup', 'ShiftLeft');
  assert.equal(p.got.events.length, before, 'nothing of what was pressed in the box has gone');
  assert.equal(p.back.times, 0);

  // Esc, or Enter on its button, closes it: that key is still down then
  await p.key('keydown', 'Escape');
  p.doc.box = null;
  await p.key('keydown', 'Escape', { repeat: true });
  await p.key('keyup', 'Escape');
  assert.equal(p.got.events.length, before);
  await p.key('keydown', 'KeyB');
  await p.key('keyup', 'KeyB');
  assert.equal(p.got.events.length, before + 2, 'the keyboard is the computer\'s again');
});

test('one pointer over the picture: the computer\'s own, which is in it; beside it this one\'s is seen', async () => {
  const p = page();
  await p.pointer('pointermove', { x: 500, y: 400 });
  assert.equal(p.picture.style.cursor, 'none');
  await p.pointer('pointermove', { x: 500, y: 20 }); // (the black bar above it)
  assert.equal(p.picture.style.cursor, '');
  await p.pointer('pointermove', { x: 500, y: 400 });
  p.ctl.stop();
  assert.equal(p.picture.style.cursor, '', 'back at once when control ends');
});

test('stop(): what is held is let go, the listeners are gone', async () => {
  const p = page();
  await p.pointer('pointerdown', { button: 0, buttons: 1 });
  await p.key('keydown', 'ShiftLeft');
  p.ctl.stop();
  assert.equal(p.got.buttons, 0);
  assert.equal(p.got.keys.size, 0);
  const n = p.got.events.length;
  await p.pointer('pointermove', { x: 300, buttons: 1 });
  await p.key('keydown', 'KeyA');
  assert.equal(p.got.events.length, n);
  assert.equal(p.timers.size, 0);
});

test('the picture\'s canvas replaced (a lost drawing context): control goes on with the new one', async () => {
  const p = page();
  const fresh = p.newPicture();
  p.ctl.attach(fresh);
  await p.pointer('pointerdown', { target: fresh, button: 0, buttons: 1 });
  await p.pointer('pointerup', { target: fresh, button: 0, buttons: 0 });
  assert.deepEqual(p.presses(LEFT), [1, 0]);
  assert.equal([...p.picture.listeners.values()].reduce((n, s) => n + s.size, 0), 0, 'nothing listens on the old one');
});
