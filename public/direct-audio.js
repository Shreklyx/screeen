'use strict';

// Direct mode (app → app) audio playback: the decoded Opus packets are written into a ring by
// their timestamps (each channel pair arrives separately) and played with a small buffer that
// grows only when the network makes it run dry, and slowly shrinks again; what the buffer holds
// beyond that is played past, so no delay stays. Same as native/common/audio_ring.cpp.
//
// Input channel order (7.1): L R C LFE BL BR SL SR. Output: as many channels as the speakers
// have (8, 6 or 2); fewer speakers get a downmix (centre and surrounds −3 dB, no LFE).

const RATE = 48000;
const SIZE = RATE; // one second
const MIN_TARGET = 240; // 5 ms
const MAX_TARGET = 4800; // 100 ms
const FADE = 96; // 2 ms: playing past what is too much is crossfaded
const WINDOW = RATE / 2; // the buffer's lowest level is looked at every half second
const K = Math.SQRT1_2;

const soft = (x) => (x > 0.9 ? 0.9 + 0.1 * Math.tanh((x - 0.9) / 0.1) : x < -0.9 ? -0.9 + 0.1 * Math.tanh((x + 0.9) / 0.1) : x);

class DirectAudio extends AudioWorkletProcessor {
  constructor({ processorOptions }) {
    super();
    this.channels = Math.max(1, Math.min(8, processorOptions.channels | 0));
    this.ring = Array.from({ length: this.channels }, () => new Float32Array(SIZE));
    this.strict = processorOptions.strict === true;
    this.rate = processorOptions.rate || RATE;
    if (this.strict) {
      this.present = new Uint8Array(SIZE);
      this.words = this.ring.map(plane => new Uint32Array(plane.buffer));
      this.missing = this.skipped = this.reportFrames = 0;
      this.target = Math.floor(this.rate / 200);
    }
    this.read = null; // absolute sample index of the next output sample
    this.end = -Infinity; // one past the newest written sample
    this.target = this.strict ? Math.floor(this.rate / 200) : MIN_TARGET; // the least to start with: it grows only if the network makes it run dry
    this.calm = 0; // samples played since the last underrun
    this.since = -1; // samples since it ran dry (-1: long enough ago)
    this.dryLen = 0; // for how long it was dry
    this.dryEnd = 0; // where the sound ended then
    this.dryTarget = this.target; // the wait then
    this.behind = 0; // packets far too late in a row
    this.low = Infinity; // the lowest the buffer got in this window
    this.lowFor = 0;
    this.spatial = null; // spatial sound for headphones: our C++ head model (ss-web.wasm) – see setSpatial
    this.spatialOn = false;
    this.port.onmessage = (e) => {
      if (e.data.wasm || 'spatial' in e.data) this.setSpatial(e.data);
      else this.write(e.data);
    };
  }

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
    if (!Number.isFinite(ts) || Math.abs(ts) > 1e15 || !Number.isInteger(frames) || frames < 1 || frames > 512 ||
        !Number.isInteger(pair) || pair < 0 || pair * 2 >= this.channels ||
        planes.length !== Math.min(2, this.channels - pair * 2) || planes.some(p => p.length !== frames)) return;
    this.lastPacket = frames;
    const at = Math.round((ts * this.rate) / 1e6);
    if (this.read == null) { this.start = at; this.read = at - this.target; }
    if (at + frames <= this.read) {
      // too late, already played – but many far behind in a row: the sharer's time went back (it
      // started again), so from these on (before, the sound stayed away until its time caught up)
      if (at + frames > this.read - MAX_TARGET - RATE / 10 || ++this.behind < 20) return;
      this.restart(at);
      this.since = -1;
    }
    this.behind = 0;
    if (this.since >= 0) {
      // sound after it ran dry (while dry and a little after: a burst can come out of order) – how
      // late? One from inside the gap (the network held it back) is as late as it is into the gap: the
      // wait grows by that much (the one that waited longest counts). One from after the gap (nothing
      // was sent – the sharer had nothing to play – or it was lost) is not late: no reason to wait
      // longer (before, a pause made the wait 100 ms for minutes)
      const late = Math.min(this.since, this.dryEnd + this.since - at);
      if (late > 96) this.target = Math.max(this.target, Math.min(MAX_TARGET, this.dryTarget + late));
    }
    if (at - this.read > SIZE - 2048) this.restart(at); // far ahead (clock jump): start over
    planes.forEach((plane, c) => {
      const ring = this.ring[pair * 2 + c];
      if (!ring) return;
      const source = this.strict ? new Uint32Array(plane.buffer, plane.byteOffset, frames) : plane;
      for (let i = 0; i < frames; i++) {
        const a = at + i;
        if (a < this.read) continue;
        const idx = ((a % SIZE) + SIZE) % SIZE;
        if (this.strict) {
          this.words[pair * 2 + c][idx] = source[i];
          this.present[idx] |= 1 << (pair * 2 + c);
        } else ring[idx] = plane[i];
      }
    });
    if (at + frames > this.end) this.end = at + frames;
  }

  restart(at) {
    if (this.strict) {
      this.skipped += Math.max(0, this.end - Math.max(this.start, this.read));
      this.present.fill(0);
      this.start = at;
    }
    for (const r of this.ring) r.fill(0);
    this.read = at - this.target;
    this.end = at;
    this.low = Infinity;
    this.lowFor = 0;
  }

  pullExact(out, n) {
    const ch = this.channels;
    const spatial = this.spatialOn && this.rate === RATE && this.spatial && n <= 128 && out.length >= 2 ? this.spatial : null;
    if (!spatial && out.length < ch) return;
    const count = Math.min(n, Math.max(0, this.end - this.read));
    const spIn = spatial && new Float32Array(spatial.x.memory.buffer, spatial.input, n * ch);
    for (let c = 0; c < ch; ++c) {
      const dest = spatial ? null : new Uint32Array(out[c].buffer, out[c].byteOffset, n);
      for (let i = 0; i < count; ++i) {
        const idx = (((this.read + i) % SIZE) + SIZE) % SIZE;
        const valid = this.present[idx] & (1 << c);
        if (!valid && this.read + i >= this.start) ++this.missing;
        if (spatial) spIn[i * ch + c] = valid ? this.ring[c][idx] : 0;
        else dest[i] = valid ? this.words[c][idx] : 0;
        if (c === ch - 1) this.present[idx] = 0;
      }
    }
    if (spatial && count) {
      spatial.x.ss_spatial_process(spatial.r, spatial.input, count, spatial.output);
      const ears = new Float32Array(spatial.x.memory.buffer, spatial.output, count * 2);
      for (let i = 0; i < count; ++i) { out[0][i] = ears[2*i]; out[1][i] = ears[2*i+1]; }
    }
    this.read += count;
    if ((this.reportFrames += n) >= this.rate) {
      this.reportFrames = 0;
      this.port.postMessage({ missing: this.missing, skipped: this.skipped });
    }
  }

  process(_inputs, outputs) {
    const out = outputs[0];
    const n = out[0].length;
    if (this.read == null) return true;
    if (this.strict) { this.pullExact(out, n); return true; }
    // the least wait there can be: one render quantum and one packet (and a hair) – with less, the next
    // quantum would ask for sound whose packet is not here yet (as the apps' buffer, audio_ring.cpp)
    const floor = Math.min(MAX_TARGET, n + Math.max(48, this.lastPacket || 120) + 16);
    if (this.target < floor) this.target = floor;
    const buffered = this.end - this.read;
    if (buffered < n) {
      // ran dry: since when, and where the sound ended, is kept (the packets that come decide what it was)
      if (this.since < 0) {
        this.since = this.dryLen = 0;
        this.dryEnd = this.end;
        this.dryTarget = this.target;
      }
      this.since += n;
      this.dryLen += n;
      this.calm = 0;
      this.low = Infinity;
      this.lowFor = 0;
      if (buffered <= 0) this.read = this.end - this.target;
      return true; // silence
    }
    if (this.since >= 0 && (this.since += n) > this.dryLen + 2400) this.since = -1; // (50 ms on, what comes is not from the gap)
    // more than the wait needs – a burst after the network held packets back, the clocks' drift, a
    // wait that shrank – is played past: at once when much, else what the buffer never went below
    // in the last half second
    let skip = 0;
    this.low = Math.min(this.low, buffered);
    this.lowFor += n;
    if (buffered > this.target + 2400) skip = buffered - this.target;
    else if (this.lowFor >= WINDOW && this.low > this.target + 240) skip = this.low - this.target;
    if (skip > 0 || this.lowFor >= WINDOW) {
      // (a new window: what was before a skip says nothing now)
      this.low = Infinity;
      this.lowFor = 0;
    }
    skip = Math.max(0, Math.min(skip, buffered - n));
    this.calm += n;
    if (this.calm > RATE * 3 && this.target > floor) {
      this.target = Math.max(floor, this.target - 48);
      this.calm = 0;
    }
    const ch = this.channels;
    const outs = out.length;
    const ring = this.ring;
    const wrap = (a) => ((a % SIZE) + SIZE) % SIZE;
    // spatial: every channel to the head model, its two ears to the first two outputs
    const sp = this.spatialOn && outs >= 2 && n <= 128 ? this.spatial : null;
    const spIn = sp ? new Float32Array(sp.x.memory.buffer, sp.input, n * ch) : null;
    for (let i = 0; i < n; i++) {
      const idx = wrap(this.read + skip + i);
      let s = (c) => (c < ch ? ring[c][idx] : 0);
      if (skip && i < FADE) {
        // (from where it was to where it goes, without a click)
        const from = wrap(this.read + i);
        const w = (i + 0.5) / FADE;
        s = (c) => (c < ch ? ring[c][from] * (1 - w) + ring[c][idx] * w : 0);
      }
      if (sp) {
        for (let c = 0; c < ch; c++) spIn[i * ch + c] = s(c);
        continue;
      }
      if (ch === 1) {
        for (let o = 0; o < outs; o++) out[o][i] = o < 2 ? s(0) : 0;
      } else if (ch <= 2 || outs >= ch) {
        for (let o = 0; o < outs; o++) out[o][i] = s(o);
      } else if (outs >= 6) {
        // 7.1 → 5.1: sides folded into the surrounds
        out[0][i] = s(0);
        out[1][i] = s(1);
        out[2][i] = s(2);
        out[3][i] = s(3);
        out[4][i] = soft(K * (s(4) + s(6)));
        out[5][i] = soft(K * (s(5) + s(7)));
      } else {
        out[0][i] = soft(s(0) + K * s(2) + K * s(4) + K * s(6));
        out[1][i] = soft(s(1) + K * s(2) + K * s(5) + K * s(7));
      }
    }
    if (sp) {
      sp.x.ss_spatial_process(sp.r, sp.input, n, sp.output);
      const ears = new Float32Array(sp.x.memory.buffer, sp.output, n * 2);
      for (let i = 0; i < n; i++) {
        out[0][i] = ears[i * 2];
        out[1][i] = ears[i * 2 + 1];
      }
      for (let o = 2; o < outs; o++) out[o].fill(0);
    }
    // never play a sample twice (nor one played past)
    for (let a = this.read; a < this.read + skip + n; a++) {
      const idx = wrap(a);
      for (let c = 0; c < ch; c++) ring[c][idx] = 0;
    }
    this.read += skip + n;
    return true;
  }
}

registerProcessor('direct-audio', DirectAudio);
