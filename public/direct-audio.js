'use strict';

// Direct mode (app → app) audio playback: the decoded packets are written into a ring by their timestamps
// (each channel pair arrives separately) and played as little late as the network lets them: how late the
// packets come is measured, and the sound waits just that long. What is in the ring beyond it is played past,
// so no delay stays – not after a hold-up, not from the two computers' clocks. Where nothing has to be
// skipped or mixed, every sample is played as it was sent. Same as native/common/audio_ring.cpp.
//
// The context runs at the sound's own rate (the browser converts it to the speakers'). Input channel order
// (7.1): L R C LFE BL BR SL SR. Output: as many channels as the speakers have (8, 6 or 2); fewer speakers
// get a downmix (centre and surrounds −3 dB, no LFE).

const RATE = 48000;
const START = 5; // ms: the wait to start with (more than what the first packet needs)
const MOST = 100; // ms: the longest wait
const SLACK = 2; // ms: so much more than needed is left alone …
const UNSURE = 50; // ms: … while little is known (the first half second)
const ALONE = 8; // ms: a hold-up so much longer than all others counts as one on its own
const KEPT = 3; // ms: what was played stays for so long
const FADE = 2; // ms: going on from another place is crossfaded
const WINDOW = 500; // ms: the packets' lateness is noted window by window …
const WINDOWS = 30; // … for so many of them
const HAIR = 16; // samples: never quite to the last one
// A packet's time is on the sharer's own clock, in µs: since that computer was started (a Mac), or since 1970 – every
// Windows sharer up to 2.2.155, 1.8e15 by now. It only has to be one that can be counted with: this is the year 2286.
// (The limit was 1e15 for a while, and nobody heard anything of a Windows computer.)
const LAST_TS = 1e16;
const K = Math.SQRT1_2;

const soft = (x) => (x > 0.9 ? 0.9 + 0.1 * Math.tanh((x - 0.9) / 0.1) : x < -0.9 ? -0.9 + 0.1 * Math.tanh((x + 0.9) / 0.1) : x);

/** How late packets came: the latest one and the earliest one (see clock). */
class Late {
  latest = -Infinity;
  earliest = Infinity;
  get none() { return this.latest === -Infinity; }
  add(latest, earliest = latest) {
    this.latest = Math.max(this.latest, latest);
    this.earliest = Math.min(this.earliest, earliest);
    return this;
  }
}

class DirectAudio extends AudioWorkletProcessor {
  constructor({ processorOptions }) {
    super();
    this.channels = Math.max(1, Math.min(8, processorOptions.channels | 0));
    this.rate = processorOptions.rate || RATE; // (one second of ring: as many samples)
    this.ring = Array.from({ length: this.channels }, () => new Float32Array(this.rate));
    this.present = new Uint8Array(this.rate); // the channels that are here, sample by sample
    this.read = null; // absolute sample index of the next one to play
    this.end = -Infinity; // one past the newest that has come
    this.start = 0; // the first one there was
    this.kept = 0; // what was played is kept a little: from here on
    this.missing = this.skipped = this.reportFrames = 0; // samples that never came, frames played past
    this.ranDry = 0; // how many times the speakers wanted more than there was
    this.loudest = 0; // … and the loudest sample they got since the last report (before the volume)
    this.behind = 0; // packets far too late in a row
    this.grid = null; // where the last packet begins, and how long it is (see onGrid)
    this.gridFrames = 0;
    // The wait: `clock` counts what the speakers have taken; a packet's lateness is how far that is past its end
    // – since they last asked (`now`), and in every half second of the last fifteen
    this.clock = 0;
    this.packet = 120; // frames a packet brings
    this.period = 0; // frames the speakers take at once
    this.forget();
    // going on from another place: what would have come (tail, silence after a gap) fades into what does
    this.fade = this.faded = 0;
    this.tail = this.ring.map(() => new Float32Array(this.ms(FADE)));
    this.dry = false; // the last period was cut short
    this.got = this.ring.map(() => new Float32Array(128));
    this.spatial = null; // spatial sound for headphones: our C++ head model (ss-web.wasm) – see setSpatial
    this.spatialOn = false;
    this.port.onmessage = (e) => {
      if (e.data.wasm || 'spatial' in e.data) this.setSpatial(e.data);
      else this.write(e.data);
    };
  }

  /** So many samples (of one channel) are this long. */
  ms(t) { return Math.trunc((t * this.rate) / 1000); }
  wrap(a) { return ((a % this.rate) + this.rate) % this.rate; }

  /** { wasm: the website's WebAssembly module (once), spatial: on or off } – the renderer is made here,
   *  in the sound's own thread, from the same C++ as the apps' (native/common/spatial.cpp). */
  setSpatial({ wasm, spatial }) {
    if (wasm && !this.spatial) {
      try {
        // (a compiled module – or its bytes, where the browser could not send a module here)
        const module = wasm instanceof WebAssembly.Module ? wasm : new WebAssembly.Module(wasm);
        const x = new WebAssembly.Instance(module, {}).exports;
        x._initialize?.();
        const r = x.ss_spatial_create(this.channels);
        const input = x.ss_malloc(128 * 8 * 4);
        const output = x.ss_malloc(128 * 2 * 4);
        if (r && input && output) this.spatial = { x, r, input, output, frames: 128 };
      } catch {
        this.spatial = null; // (then the plain sound)
      }
    }
    if (typeof spatial === 'boolean') this.spatialOn = spatial;
    this.port.postMessage({ spatialReady: Boolean(this.spatial) }); // (the page knows whether it plays)
  }

  write({ pair, ts, frames, planes }) {
    if (!Number.isFinite(ts) || Math.abs(ts) >= LAST_TS || !Number.isInteger(frames) || frames < 1 || frames > 512 ||
        !Number.isInteger(pair) || pair < 0 || pair * 2 >= this.channels ||
        planes.length !== Math.min(2, this.channels - pair * 2) || planes.some((p) => p.length !== frames)) return;
    this.packet = frames;
    const at = this.onGrid(ts, frames);
    const end = at + frames;
    if (this.read == null) {
      this.restart(at, frames);
    } else if (end <= this.read) {
      // too late, already played – but many far behind in a row: the sharer's time went back (it
      // started again), so from these on (before, the sound stayed away until its time caught up)
      if (end > this.read - this.ms(MOST + 100) || ++this.behind < 20) return;
      this.restart(at, frames);
    } else if (at - this.read > this.rate - this.ms(43)) {
      this.restart(at, frames); // more than there is room for
      if (end <= this.read) return;
    }
    this.behind = 0;
    const bits = (planes.length === 2 ? 3 : 1) << (pair * 2);
    if ((this.present[this.wrap(end - 1)] & bits) !== bits) this.now.add(this.clock - end); // (not what the packet before has brought already)
    planes.forEach((plane, c) => {
      const ring = this.ring[pair * 2 + c];
      for (let i = Math.max(0, this.read - at); i < frames; i++) ring[this.wrap(at + i)] = plane[i];
    });
    for (let i = Math.max(0, this.read - at); i < frames; i++) this.present[this.wrap(at + i)] |= bits;
    if (end > this.end) this.end = end;
  }

  /** Where a packet begins, from its time. The packets of a sound follow each other without a step, but their times are
   *  rounded (since 1970 to a quarter of a µs, 0.05 samples at 192 kHz): near a half that would put one of them a sample
   *  off, over the one before it or after a hole. So a packet that is as good as in line with the last one is in line. */
  onGrid(ts, frames) {
    let at = Math.round((ts * this.rate) / 1e6);
    if (this.grid !== null && this.gridFrames === frames) {
      const near = Math.trunc(frames / 8);
      const off = ((((at - this.grid + near) % frames) + frames) % frames) - near;
      if (off <= near) at -= off;
    }
    this.grid = at;
    this.gridFrames = frames;
    return at;
  }

  /** What was measured says nothing any more. */
  forget() {
    this.now = new Late();
    this.late = Array.from({ length: WINDOWS }, () => new Late());
    this.window = this.windows = 0; // the one now, and how many there were
    this.windowFor = 0;
  }

  /** How late a packet comes that nothing held up: the middle one of the windows' earliest. (Not the earliest of
   *  all: while the speakers themselves stood still, everything seemed to come early.) */
  onTime() {
    const all = this.late.filter((l) => !l.none).map((l) => l.earliest).sort((a, b) => a - b);
    return all.length ? all[all.length >> 1] : Infinity;
  }

  /** Over all windows. */
  seen() { return this.late.reduce((all, l) => all.add(l.latest, l.earliest), new Late()); }

  /** Nothing before the packet at `at` is played: the first one, one after a long silence, or the sharer's time
   *  changed (it started again). */
  restart(at, frames) {
    // (after a silence the packets are as late as before it – not when it is another clock that tells their time)
    const late = this.clock - at - frames;
    const known = this.seen().add(this.now.latest, this.now.earliest);
    let same = !known.none && late > known.earliest - this.ms(MOST) && late < known.latest + this.ms(MOST);
    let from = same ? this.clock - this.wait().needed - this.ms(0.5) : 0;
    // (speakers that stand still – a page that waits for a click – move no clock: what was measured with it leads nowhere near)
    if (same && (from > at + frames || from < at - 2 * this.ms(MOST) - this.period)) same = false;
    if (!same) {
      this.forget();
      from = at - Math.max(this.ms(START), this.period);
    }
    if (this.read != null) this.playedTo(this.end);
    this.present.fill(0);
    this.read = from;
    this.end = this.start = this.kept = at;
    this.behind = this.fade = this.faded = 0;
    this.dry = false;
  }

  /** How far behind the speakers' clock the sound has to stay to have its packets in time: as far as the latest
   *  one was, a packet and a hair. A hold-up much longer than any other does not count: its gap has been, and a
   *  wait for the next would only keep the sound late – until there is a next. */
  wait() {
    let top = 0;
    for (let i = 1; i < WINDOWS; i++) if (this.late[i].latest > this.late[top].latest) top = i;
    let late = this.late[top].latest;
    if (late === -Infinity) return { needed: this.packet + HAIR + this.period, spread: 0 };
    let other = -Infinity;
    let calmest = Infinity;
    for (let i = 0; i < WINDOWS; i++) {
      if (this.late[i].none) continue; // (nothing came then)
      const apart = Math.abs(i - top);
      if (Math.min(apart, WINDOWS - apart) > 1) other = Math.max(other, this.late[i].latest); // (one can be in two windows)
      calmest = Math.min(calmest, this.late[i].latest);
    }
    if (other !== -Infinity && late - other > this.ms(ALONE) + (other - calmest)) late = other;
    late = Math.min(late, this.seen().earliest + this.ms(MOST));
    // (a packet can come right after the speakers asked: until that has been seen, a period more – and one packet
    // more where every period takes the same number of packets, so they always come at the same time in it)
    const hair = this.period % this.packet ? HAIR : this.packet;
    return { needed: late + this.packet + hair + (this.windows ? 0 : this.period), spread: Math.max(0, late - calmest) };
  }

  /** Goes on `by` samples further (or back), crossfaded: no click. */
  jump(by) {
    this.fade = this.ms(FADE);
    this.faded = 0;
    for (let i = 0; i < this.fade; i++) {
      const idx = this.wrap(this.read + i);
      for (let c = 0; c < this.channels; c++) this.tail[c][i] = (this.present[idx] >> c) & 1 ? this.ring[c][idx] : 0;
    }
    if (by > 0) this.playedTo(this.read + by);
    this.read += by;
  }

  /** Up to here nothing is played any more: no sample twice, but for the little it can go back. What was not
   *  played yet is counted. */
  playedTo(at) {
    // (there is one second of it, however far apart the two are)
    for (let a = Math.max(this.read, at - this.rate); a < at; a++) this.skipped += this.present[this.wrap(a)] ? 1 : 0;
    const gone = at - this.ms(KEPT);
    for (this.kept = Math.max(this.kept, gone - this.rate); this.kept < gone; this.kept++) this.present[this.wrap(this.kept)] = 0;
  }

  /** The next n samples of every channel (into `got`; silence where there is none). */
  take(n) {
    this.period = n;
    if (!this.now.none) {
      // so much earlier than any before: the speakers had stopped for a while (another output was chosen, the
      // computer slept), or the sharer's clock was set – what was measured until then is over
      const known = this.seen();
      const late = this.now.earliest;
      if (!known.none && late < known.earliest - this.ms(20)) {
        this.forget();
        this.now.add(late);
      }
      this.late[this.window].add(this.now.latest, this.now.earliest);
      this.now = new Late();
    }
    const counted = (this.windowFor += n) >= this.ms(WINDOW);
    if (counted) { // the next window
      this.window = (this.window + 1) % WINDOWS;
      this.late[this.window] = new Late();
      this.windowFor = 0;
      this.windows++;
    }
    const behind = this.clock - this.read;
    const { needed, spread } = this.wait();
    if (behind > needed + this.ms(this.windows ? SLACK : UNSURE) + (spread >> 1) && this.clock + n - this.end <= needed) {
      this.jump(behind - needed - this.ms(0.5) - (spread >> 2)); // more than it needs, and the packets are on time: past it
    } else if (behind < needed && this.end - this.read >= n && (counted || this.dry)) {
      this.jump(-Math.min(needed - behind + this.ms(1.5), this.ms(KEPT))); // less (after a gap; or the clocks drift): a little back
    }
    // what there is – when that is less than asked for, it fades out, and what comes next fades in
    const have = Math.max(0, Math.min(n, this.end - this.read));
    this.dry = have < n;
    const last = Math.min(have, this.ms(FADE));
    const fading = Math.min(have, this.fade - this.faded);
    for (let c = 0; c < this.channels; c++) {
      const to = this.got[c];
      const ring = this.ring[c];
      for (let i = 0; i < have; i++) {
        const idx = this.wrap(this.read + i);
        const here = (this.present[idx] >> c) & 1;
        to[i] = here ? ring[idx] : 0;
        if (!here && this.read + i >= this.start) this.missing++;
      }
      for (let i = 0; i < fading; i++) {
        const w = (this.faded + i + 0.5) / this.fade;
        to[i] = this.tail[c][this.faded + i] * (1 - w) + to[i] * w;
      }
      if (this.dry) for (let i = have - last; i < have; i++) to[i] *= (have - i - 0.5) / last;
      to.fill(0, have, n);
    }
    this.faded += Math.max(0, fading);
    if (this.dry) {
      this.fade = this.ms(FADE);
      this.faded = 0;
      for (const t of this.tail) t.fill(0);
    }
    this.read += have;
    this.playedTo(this.read);
    this.clock += n;
    return have;
  }

  process(_inputs, outputs) {
    const out = outputs[0];
    const n = out[0].length;
    if (this.read != null) {
      if (n > this.got[0].length) this.got = this.ring.map(() => new Float32Array(n));
      const before = this.dry;
      const have = this.take(n);
      if (this.dry && !before) this.ranDry++;
      if (have) {
        this.mix(out, n);
        for (const plane of out) for (let i = 0; i < n; i++) this.loudest = Math.max(this.loudest, Math.abs(plane[i]));
      }
    }
    // (four times a second: that they come says the speakers go on asking)
    if ((this.reportFrames += n) >= this.rate / 4) {
      this.reportFrames = 0;
      const usual = this.onTime(); // (the wait: from a packet's coming – one that is not late – to its being heard)
      const wait = usual === Infinity || this.read == null ? 0 : ((this.clock - this.read - usual) * 1000) / this.rate;
      this.port.postMessage({ missing: this.missing, skipped: this.skipped, wait, dry: this.ranDry, out: this.loudest });
      this.loudest = 0;
    }
    return true;
  }

  /** `got` for as many speakers as there are. */
  mix(out, n) {
    const s = this.got;
    const ch = this.channels;
    const outs = out.length;
    // spatial: every channel to the head model, its two ears to the first two outputs
    const sp = this.spatialOn && this.rate === RATE && outs >= 2 && n <= 128 ? this.spatial : null;
    if (sp) {
      const input = new Float32Array(sp.x.memory.buffer, sp.input, n * ch);
      for (let i = 0; i < n; i++) for (let c = 0; c < ch; c++) input[i * ch + c] = s[c][i];
      sp.x.ss_spatial_process(sp.r, sp.input, n, sp.output);
      const ears = new Float32Array(sp.x.memory.buffer, sp.output, n * 2);
      for (let i = 0; i < n; i++) {
        out[0][i] = ears[i * 2];
        out[1][i] = ears[i * 2 + 1];
      }
      return;
    }
    if (ch === 1) {
      for (let o = 0; o < Math.min(outs, 2); o++) for (let i = 0; i < n; i++) out[o][i] = s[0][i];
    } else if (outs >= ch) {
      for (let c = 0; c < ch; c++) for (let i = 0; i < n; i++) out[c][i] = s[c][i];
    } else if (ch === 2) {
      for (let i = 0; i < n; i++) out[0][i] = (s[0][i] + s[1][i]) / 2;
    } else {
      const at = (c, i) => (c < ch ? s[c][i] : 0);
      for (let i = 0; i < n; i++) {
        if (outs >= 6) {
          // 7.1 → 5.1: sides folded into the surrounds
          for (let c = 0; c < 4; c++) out[c][i] = s[c][i];
          out[4][i] = soft(K * (at(4, i) + at(6, i)));
          out[5][i] = soft(K * (at(5, i) + at(7, i)));
          continue;
        }
        const left = soft(at(0, i) + K * at(2, i) + K * at(4, i) + K * at(6, i));
        const right = soft(at(1, i) + K * at(2, i) + K * at(5, i) + K * at(7, i));
        out[0][i] = outs > 1 ? left : (left + right) / 2;
        if (outs > 1) out[1][i] = right;
      }
    }
  }
}

registerProcessor('direct-audio', DirectAudio);
