// A run's log on disk: numbered lines in segments. A very long one keeps its beginning and its end – the middle goes,
// and what is missing is said –, so the last sensible line can always be read.
import fs from 'node:fs';
import path from 'node:path';

const SEGMENT = 2 << 20, HEAD = 2;

export const LEVELS = ['info', 'warning', 'error'];

export class RunLog {
  constructor(dir, { limitMB = 48 } = {}) {
    this.dir = dir;
    this.keep = Math.max(HEAD + 2, Math.ceil((limitMB << 20) / SEGMENT));
    fs.mkdirSync(dir, { recursive: true });
    this.segments = fs.readdirSync(dir).filter((n) => /^\d{9}\.ndjson$/.test(n)).sort().map((n) => ({ first: Number(n.slice(0, 9)), file: path.join(dir, n) }));
    this.last = 0;
    this.dropped = 0;
    this.fd = null;
    const end = this.segments.at(-1);
    if (end) {
      // (a computer that stopped in the middle of a line: that line is not one)
      const text = fs.readFileSync(end.file, 'utf8');
      const whole = text.slice(0, text.lastIndexOf('\n') + 1);
      if (whole.length !== text.length) fs.writeFileSync(end.file, whole);
      const lines = whole.trimEnd().split('\n');
      try { this.last = JSON.parse(lines.at(-1)).n; } catch { this.last = end.first - 1; }
      end.size = Buffer.byteLength(whole);
    }
  }

  /** @returns the line's number */
  add({ stream = 'info', step = null, level = 'info', text }) {
    const n = ++this.last;
    const line = JSON.stringify({ n, t: Date.now(), s: stream, ...(step ? { p: step } : {}), ...(level !== 'info' ? { l: level } : {}), m: text }) + '\n';
    let seg = this.segments.at(-1);
    if (!seg || seg.size >= SEGMENT || this.fd === null) {
      if (this.fd !== null) fs.closeSync(this.fd);
      if (!seg || seg.size >= SEGMENT) {
        seg = { first: n, file: path.join(this.dir, `${String(n).padStart(9, '0')}.ndjson`), size: 0 };
        this.segments.push(seg);
        while (this.segments.length > this.keep) {
          const [gone] = this.segments.splice(HEAD, 1);
          this.dropped += this.segments[HEAD].first - gone.first;
          fs.rmSync(gone.file, { force: true });
        }
      }
      this.fd = fs.openSync(seg.file, 'a');
    }
    fs.writeSync(this.fd, line);
    seg.size += Buffer.byteLength(line);
    return n;
  }

  close() {
    if (this.fd !== null) fs.closeSync(this.fd);
    this.fd = null;
  }

  /** Lines from `from` on that fit the filter. `next`: where to go on; null at the end of what there is now. */
  read({ from = 1, limit = 200, stream = null, level = null, contains = null, step = null, maxBytes = 400000 } = {}) {
    const lines = [];
    const least = level ? LEVELS.indexOf(level) : 0;
    const needle = contains ? contains.toLowerCase() : null;
    let bytes = 0, expected = from, next = null, gap = null;
    outer: for (let i = 0; i < this.segments.length; i++) {
      const after = this.segments[i + 1];
      if (after && after.first <= from) continue;
      for (const raw of fs.readFileSync(this.segments[i].file, 'utf8').split('\n')) {
        if (!raw) continue;
        let e;
        try { e = JSON.parse(raw); } catch { continue; }
        if (e.n < from) continue;
        if (e.n > expected && !gap) gap = { from: expected, to: e.n - 1 };
        expected = e.n + 1;
        if (stream && e.s !== stream) continue;
        if (step && e.p !== step) continue;
        if (least && LEVELS.indexOf(e.l || 'info') < least) continue;
        if (needle && !e.m.toLowerCase().includes(needle)) continue;
        if (lines.length >= limit || bytes > maxBytes) { next = e.n; break outer; }
        lines.push(e);
        bytes += raw.length;
      }
    }
    return { lines, next, last: this.last, gap };
  }

  /** The last lines, for a short look. */
  tail(count = 20) {
    const out = [];
    for (let i = this.segments.length - 1; i >= 0 && out.length < count; i--) {
      const lines = fs.readFileSync(this.segments[i].file, 'utf8').trimEnd().split('\n');
      for (let j = lines.length - 1; j >= 0 && out.length < count; j--) try { out.unshift(JSON.parse(lines[j])); } catch { /* cut short */ }
    }
    return out;
  }
}
