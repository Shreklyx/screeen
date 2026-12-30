// Direct mode audio playback worklet (public/direct-audio.js), run with a minimal AudioWorklet shim.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

function load() {
  const registered = {};
  const context = {
    AudioWorkletProcessor: class { constructor() { this.port = { sent: [], postMessage(m) { this.sent.push(m); } }; } },
    registerProcessor: (name, cls) => { registered[name] = cls; },
    Math,
    Float32Array,
    Array,
    WebAssembly,
  };
  vm.runInNewContext(fs.readFileSync(new URL('../public/direct-audio.js', import.meta.url), 'utf8'), context);
  return registered['direct-audio'];
}

const Processor = load();
const quantum = (channels) => [Array.from({ length: channels }, () => new Float32Array(128))];

/** n 5 ms packets of a constant value per channel, written pair by pair like the decoders do. */
function feed(p, channels, values, fromMs, n) {
  for (let k = 0; k < n; k++) {
    const ts = (fromMs + k * 5) * 1000;
    for (let pair = 0; pair * 2 < channels; pair++) {
      const planes = [];
      for (let c = 0; c < Math.min(2, channels - pair * 2); c++) planes.push(new Float32Array(240).fill(values[pair * 2 + c]));
      p.write({ pair, ts, frames: 240, planes });
    }
  }
}

/** A constant value per channel in real time for 200 ms; the last quantum that came out. */
function steady(channels, values, outs) {
  const p = new Processor({ processorOptions: { channels } });
  let out;
  for (let ms = 0; ms < 200; ms += 5) {
    feed(p, channels, values, ms, 1);
    for (p.owed = (p.owed ?? 0) + 240; p.owed >= 128; p.owed -= 128) p.process([], (out = quantum(outs)));
  }
  return out[0].map((ch) => ch[120]);
}

test('7.1 on 8 speakers: every channel in its place', () => {
  const values = [0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8];
  assert.deepEqual(steady(8, values, 8), values.map(Math.fround));
});

test('fewer speakers: centre and surrounds mixed in, LFE left out; stereo on one speaker', () => {
  const k = Math.SQRT1_2;
  const [left, right] = steady(8, [0, 0, 0.2, 0.9, 0.1, 0, 0.1, 0], 2); // C, LFE, BL, SL
  assert.ok(Math.abs(left - k * (0.2 + 0.1 + 0.1)) < 1e-6, `left ${left}`);
  assert.ok(Math.abs(right - k * 0.2) < 1e-6, `right ${right}`);
  assert.ok(Math.abs(steady(2, [0.2, 0.4], 1)[0] - 0.3) < 1e-6);
});

test('a lost packet of one pair stays silent there, the other pairs keep playing', () => {
  const p = new Processor({ processorOptions: { channels: 4 } });
  // packets arrive in real time, 20 ms ahead of playback; pair 1 loses packet 6 (30–35 ms)
  const seen = [];
  let next = 0;
  for (let q = 0; q < 30; q++) {
    while (next * 5 <= (q * 128) / 48 + 20) {
      const ts = next * 5000;
      p.write({ pair: 0, ts, frames: 240, planes: [new Float32Array(240).fill(0.5), new Float32Array(240).fill(0.5)] });
      if (next !== 6) p.write({ pair: 1, ts, frames: 240, planes: [new Float32Array(240).fill(0.25), new Float32Array(240).fill(0.25)] });
      next++;
    }
    const out = quantum(4);
    p.process([], out);
    seen.push(...Array.from(out[0][2], (x, i) => [p.read - 128 + i, x, out[0][0][i]]));
  }
  const at = (abs) => seen.find(([a]) => a === abs);
  assert.equal(at(1400)[1], 0.25, 'packet 5');
  assert.equal(at(1500)[1], 0, 'packet 6 lost: silent');
  assert.equal(at(1500)[2], 0.5, 'pair 0 plays on');
  assert.equal(at(1700)[1], 0.25, 'packet 7');
});

test('a packet long gone is dropped, not played out of time', () => {
  const p = new Processor({ processorOptions: { channels: 2 } });
  for (let ms = 0; ms < 200; ms += 5) {
    feed(p, 2, [0.3, 0.3], ms, 1);
    play(p, 5);
  }
  const { read } = p;
  feed(p, 2, [0.9, 0.9], 50, 1);
  assert.equal(p.read, read);
  assert.ok(!play(p, 30).includes(Math.fround(0.9)));
});

/** Plays `ms` (on average: whole quanta, as the device asks); returns what came out of channel 0. */
function play(p, ms) {
  const got = [];
  p.owed = (p.owed ?? 0) + ms * 48;
  for (; p.owed >= 128; p.owed -= 128) {
    const out = quantum(2);
    p.process([], out);
    got.push(...out[0][0]);
  }
  return got;
}

/** 1.25 ms packets over a network (`late`: how long the one made at t s takes, ms), speakers that take `batch`
 *  quanta at a time by a clock `ppm` faster than the sharer's – none while `stopped`, and if they `catchUp`, at once
 *  then what they did not –; nothing is sent while `quiet`. Every sample says when it was made: how old the sound was at most from `from` on, and how often it was
 *  broken – and the wait it says it has, at the end. (The same as the apps' test, native/tests/audio_ring_test.cpp.) */
function listen(seconds, from, late, { ppm = 0, batch = 1, stopped = () => false, catchUp = false, quiet = () => false } = {}) {
  const p = new Processor({ processorOptions: { channels: 2 } });
  const heard = { oldest: 0, gaps: 0 };
  let sent = 0;
  let arrives = 0;
  let before = 0;
  let silent = 0;
  let owed = 0;
  const due = () => Math.max(arrives, ((sent + 60) / 48 + late((sent + 60) / 48000)) / 1000);
  for (let clock = 0; ; clock += 128 * batch) {
    const t = clock / (48000 * (1 + ppm * 1e-6));
    if (t >= seconds) return { ...heard, shown: p.port.sent.at(-1)?.wait };
    for (; due() <= t; sent += 60) {
      arrives = due(); // (in order)
      if (quiet(sent / 48000)) continue;
      const plane = Float32Array.from({ length: 60 }, (_, i) => (((sent + i) % (1 << 20)) + 1) / (1 << 21));
      p.write({ pair: 0, ts: (sent * 1e6) / 48000, frames: 60, planes: [plane, plane] });
    }
    if (stopped(t)) { owed += catchUp ? batch : 0; continue; }
    for (; owed; owed--) p.process([], quantum(2));
    for (let q = 0; q < batch; q++) {
      const out = quantum(2);
      p.process([], out);
      out[0][0].forEach((v, i) => {
        const x = v * (1 << 21);
        const sure = x === before + 1 && Number.isInteger(x); // (not in a crossfade)
        before = x;
        if (x === 0) return void silent++;
        if (silent > 8 && t >= from) heard.gaps++;
        silent = 0;
        if (!sure) return;
        const old = t * 48000 + q * 128 + i - (x - 1);
        if (t >= from) heard.oldest = Math.max(heard.oldest, (old - Math.floor(old / (1 << 20)) * (1 << 20)) / 48);
      });
    }
  }
}

test('the sound is as late as the network makes it, and no delay stays', () => {
  const calm = () => 1;
  const near = (h, ms, gaps, what) => assert.ok(h.oldest < ms && h.gaps === gaps, `${what}: ${h.oldest.toFixed(1)} ms late, ${h.gaps} gaps`);
  near(listen(3, 1, calm), 7, 0, 'on a cable');
  near(listen(3, 1, calm, { batch: 4 }), 15, 0, 'speakers that take 10.7 ms at a time');
  near(listen(3, 1.9, (t) => (t >= 2 && t < 2.15 ? 1 + (2.15 - t) * 1000 : 1)), 12, 1, 'after one hold-up of 150 ms');
  near(listen(12, 4, (t) => (t % 1 < 0.03 ? 1 + (0.03 - (t % 1)) * 1000 : 1)), 40, 0, '30 ms every second');
  near(listen(6, 2.5, (t) => (t >= 2 ? 51 : 1)), 60, 0, 'a way 50 ms longer');
  near(listen(9, 6, (t) => (t >= 2 && t < 3.5 ? 1 + (3.5 - t) * 1000 : 1)), 12, 0, 'after 1.5 s without network');
  for (const ppm of [-200, 200]) near(listen(20, 1, calm, { ppm }), 12, 0, `a clock ${ppm} ppm off`);
  near(listen(4, 2.35, calm, { stopped: (t) => t >= 2 && t < 2.3 }), 12, 0, 'after the speakers stopped for 0.3 s');
  // … were held up for 50 ms and catch up: nothing is late then – and it says so
  const held = { stopped: (t) => t >= 2 && t < 2.05, catchUp: true };
  near(listen(5, 3, calm, held), 12, 0, 'after the speakers were held up');
  for (const how of [{}, { stopped: (t) => t >= 2 && t < 2.3 }, held]) {
    const { shown } = listen(5, 3, calm, how);
    assert.ok(shown >= 1 && shown < 12, `it says ${shown} ms`);
  }
  // nothing plays at the sharer (Windows sends nothing then): the sound after it is not later
  for (const pause of [0.4, 3]) near(listen(6, 2.05 + pause, calm, { quiet: (t) => t >= 2 && t < 2 + pause }), 12, 0, `after ${pause} s of silence`);
});

test('the sharer\'s time going back (it started again): the sound comes back at once, not when its time catches up', () => {
  const p = new Processor({ processorOptions: { channels: 2 } });
  // real time: packets as they are played
  let ms = 10000;
  for (let i = 0; i < 40; i++, ms += 5) {
    feed(p, 2, [0.3, 0.3], ms, 1);
    play(p, 5);
  }
  // the sharer again, its clock 10 s earlier
  const got = [];
  for (let i = 0, t = 0; i < 60; i++, t += 5) {
    feed(p, 2, [0.75, 0.75], t, 1);
    got.push(...play(p, 5));
  }
  const first = got.indexOf(0.75);
  assert.ok(first >= 0, 'plays again');
  assert.ok(first < 48 * 150, `within 150 ms (${(first / 48).toFixed(0)} ms)`);
});

test('playing past is crossfaded: no sample jumps', () => {
  const p = new Processor({ processorOptions: { channels: 2 } });
  // a slow sine, 60 ms ahead of what is needed, then in real time
  const sine = (ms, i) => Math.sin(((ms * 48 + i) / 48000) * 2 * Math.PI * 50);
  const write = (ms) => p.write({ pair: 0, ts: ms * 1000, frames: 240, planes: [0, 1].map(() => Float32Array.from({ length: 240 }, (_, i) => sine(ms, i))) });
  for (let ms = 0; ms < 70; ms += 5) write(ms);
  const got = [];
  for (let i = 0, ms = 70; i < 200; i++, ms += 5) {
    write(ms);
    got.push(...play(p, 5));
  }
  let worst = 0;
  for (let i = 1; i < got.length; i++) if (got[i - 1] !== 0 && got[i] !== 0) worst = Math.max(worst, Math.abs(got[i] - got[i - 1]));
  assert.ok(worst < 0.05, `largest step ${worst.toFixed(3)}`);
});

test('spatial sound (our C++ head model from ss-web.wasm): the left channel is heard by both ears, the left one louder', () => {
  const p = new Processor({ processorOptions: { channels: 2 } });
  p.port.onmessage({ data: { wasm: new WebAssembly.Module(fs.readFileSync(new URL('../public/ss-web.wasm', import.meta.url))), spatial: true } });
  let left = 0;
  let right = 0;
  for (let k = 0; k < 40; k++) {
    const planes = [new Float32Array(240), new Float32Array(240)];
    for (let i = 0; i < 240; i++) planes[0][i] = 0.4 * Math.sin(((k * 240 + i) * 2 * Math.PI * 3000) / 48000);
    p.write({ pair: 0, ts: k * 5000, frames: 240, planes });
  }
  for (let q = 0; q < 40; q++) {
    const out = quantum(2);
    p.process([], out);
    for (let i = 0; i < 128; i++) {
      left += out[0][0][i] ** 2;
      right += out[0][1][i] ** 2;
    }
  }
  assert.ok(left > 0 && right > 0 && left > right * 2, `left ${left}, right ${right}`);
  assert.equal(p.port.sent.at(-1)?.spatialReady, true); // (the page is told it plays)
  // off again: the plain sound (nothing in the right ear)
  p.port.onmessage({ data: { spatial: false } });
});

test('spatial sound from the module\'s bytes (a browser that cannot send a compiled module to the sound\'s thread)', () => {
  const p = new Processor({ processorOptions: { channels: 2 } });
  const bytes = fs.readFileSync(new URL('../public/ss-web.wasm', import.meta.url));
  p.port.onmessage({ data: { wasm: bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength), spatial: true } });
  assert.equal(p.port.sent.at(-1)?.spatialReady, true);
  // and what cannot become one: said (the page tells the viewer), the plain sound plays on
  const q = new Processor({ processorOptions: { channels: 2 } });
  q.port.onmessage({ data: { wasm: new ArrayBuffer(8), spatial: true } });
  assert.equal(q.port.sent.at(-1)?.spatialReady, false);
});

test('every sample as it was sent, at four rates; what never came is counted', () => {
  for (const rate of [44100, 48000, 96000, 192000]) {
    const p = new Processor({ processorOptions: { channels: 3, rate } });
    const some = [-0, 2 ** -149, -1, 0.5736825466156006, 0.25];
    const samples = Float32Array.from({ length: 240 }, (_, i) => some[i % some.length]);
    const got = [[], [], []];
    for (let k = 0, taken = 0; k < 12; k++) {
      for (let pair = 0; pair < 2; ++pair) p.write({ pair, frames: 240, ts: (k * 240 * 1e6) / rate, planes: pair ? [samples] : [samples, samples] });
      for (; taken + 128 <= k * 240; taken += 128) {
        const out = quantum(3);
        p.process([], out);
        out[0].forEach((plane, c) => got[c].push(...plane));
      }
    }
    for (const plane of got) {
      const from = plane.findIndex((x) => x !== 0) - 1; // (the first one sent is a zero: -0)
      assert.ok(from > 0 && plane.length - from > 1500, `${rate} Hz: ${plane.length - from} samples`);
      for (let i = from; i < plane.length; i++) assert.ok(Object.is(plane[i], samples[(i - from) % 240]), `${rate} Hz, sample ${i - from}: ${plane[i]}`);
    }
    assert.equal(p.missing, 0);
  }
  const p = new Processor({ processorOptions: { channels: 2 } });
  for (let k = 0; k < 40; k++) {
    if (k !== 20) feed(p, 2, [0.3, 0.3], k * 5, 1);
    play(p, 5);
  }
  assert.equal(p.missing, 2 * 240);
});

// Where the sharers' clocks start: a Mac tells the time since it was started, a Windows computer with an app up to 2.2.155
// the one since 1970 – its sound was thrown away for four weeks, all of it (one limit was too small).
const CLOCKS = [0, 900e9, 1798663200696794, 4102444800e6];

test('every sample as it was sent, whatever the sharer\'s clock says', () => {
  for (const from of CLOCKS) {
    for (const rate of [44100, 48000, 96000, 192000]) {
      const p = new Processor({ processorOptions: { channels: 2, rate } });
      const got = [];
      let sent = 0;
      let played = 0;
      for (let k = 0; k < rate / 40; k++) { // 1.5 s in packets of 60 frames
        const planes = [new Float32Array(60), new Float32Array(60)];
        for (let i = 0; i < 60; i++) {
          planes[0][i] = ((sent + i) % 4096) / 8192 + 0.1;
          planes[1][i] = -planes[0][i];
        }
        p.write({ pair: 0, ts: from + (sent * 1e6) / rate, frames: 60, planes });
        sent += 60;
        for (; played + 128 <= sent - 240; played += 128) {
          const out = quantum(2);
          p.process([], out);
          got.push(...out[0][0]);
          assert.ok(out[0][0].every((x, i) => out[0][1][i] === -x || x === 0), 'the right channel is the left one\'s mirror');
        }
      }
      const first = got.findIndex((x) => x !== 0);
      assert.ok(first >= 0 && got.length - first > sent / 2, `a clock at ${from}, ${rate} Hz: ${first < 0 ? 'nothing' : got.length - first} of ${sent} samples heard`);
      let wrong = 0;
      for (let i = got.length - rate / 2; i < got.length; i++) { // (once it has found its place)
        const step = Math.round((got[i] - got[i - 1]) * 8192);
        if (step !== 1 && step !== -4095) wrong++;
      }
      assert.ok(wrong <= 2, `a clock at ${from}, ${rate} Hz: ${wrong} samples out of line`);
    }
  }
});

test('speakers that asked for nothing for a while: what came is let go at once, and then it plays', () => {
  // (a page whose sound waits for a click; it once counted every sample since the sharer's clock began, for hours)
  for (const from of CLOCKS) {
    const p = new Processor({ processorOptions: { channels: 2 } });
    let k = 0;
    const part = () => {
      const send = () => {
        p.write({ pair: 0, ts: from + k++ * 1250, frames: 60, planes: [new Float32Array(60).fill(0.25), new Float32Array(60).fill(0.25)] });
      };
      for (let i = 0; i < 3200; i++) send(); // 4 s, and nobody asks
      let heard = 0;
      for (let q = 0; q < 375; q++) { // … then a second is played
        while (k * 60 < 3200 * 60 * (part.n + 1) + 48000 * part.n + (q + 1) * 128) send();
        const out = quantum(2);
        p.process([], out);
        if (q >= 40 && out[0][0].every((x) => x === 0.25)) heard++;
      }
      part.n++;
      return heard;
    };
    part.n = 0;
    const context = vm.createContext({ part });
    for (let n = 0; n < 2; n++) {
      const heard = vm.runInContext('part()', context, { timeout: 3000 });
      assert.ok(heard >= 325, `a clock at ${from}: ${heard} of 335 periods heard after speakers that stood still`);
    }
  }
});
