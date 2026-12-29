// The test card (native/tests/testcard.h) read in a browser: which run and which frame a picture is, whether its
// colours and its moving square are right, and what came one after the other. Put into the page by the browser tests;
// zeyluCard.watch() looks at every picture the page draws.
(() => {
  const COLUMNS = 80, ROWS = 45, STRIP_X = 8, STRIP_Y = 1;
  const CHART = [0xff0000, 0x00ff00, 0x0000ff, 0x00ffff, 0xff00ff, 0xffff00, 0xffffff, 0x000000, 0xc08070, 0xe0b090, 0x604030, 0x408040,
    0x4060a0, 0x804080, 0xa06020, 0x208080, 0x101010, 0x303030, 0x505050, 0x707070, 0x909090, 0xb0b0b0, 0xd0d0d0, 0xf0f0f0];

  const runOf = (name) => {
    let h = 0xcbf29ce484222325n;
    for (const c of new TextEncoder().encode(name)) h = ((h ^ BigInt(c)) * 0x100000001b3n) & 0xffffffffffffffffn;
    return h.toString(16).padStart(16, '0');
  };
  const crc16 = (bytes) => {
    let r = 0xffff;
    for (const b of bytes) {
      r ^= b << 8;
      for (let i = 0; i < 8; i++) r = (r & 0x8000 ? (r << 1) ^ 0x1021 : r << 1) & 0xffff;
    }
    return r;
  };
  /** The mean of a part of a box (0.3…0.7 of it), a colour each. `img`: ImageData whose top left corner is the card's. */
  const mean = (img, x, y, w, h, from = 0.3, to = 0.7) => {
    const x0 = Math.floor(x + w * from), x1 = Math.max(x0 + 1, Math.floor(x + w * to)), y0 = Math.floor(y + h * from), y1 = Math.max(y0 + 1, Math.floor(y + h * to));
    if (x0 < 0 || y0 < 0 || x1 > img.width || y1 > img.height) return null;
    const sum = [0, 0, 0];
    for (let yy = y0; yy < y1; yy++) for (let xx = x0; xx < x1; xx++) for (let c = 0; c < 3; c++) sum[c] += img.data[(yy * img.width + xx) * 4 + c];
    return sum.map((s) => s / ((x1 - x0) * (y1 - y0)));
  };
  const luma = (m) => (m ? (m[0] * 54 + m[1] * 183 + m[2] * 19) / 256 : -1);

  /** @returns { run, frame, clicks } or null */
  const read = (img, unit) => {
    const box = (x, y, w, h) => luma(mean(img, x * unit, y * unit, w * unit, h * unit));
    const dark = box(2, 1, 4, 4), light = box(73, 1, 4, 4);
    if (dark < 0 || light - dark < 80) return null;
    const b = new Uint8Array(16);
    for (let i = 0; i < 128; i++) if (box(STRIP_X + (i % 64), STRIP_Y + 2 * (i >> 6), 1, 2) > (dark + light) / 2) b[i >> 3] |= 0x80 >> i % 8;
    if (b[0] !== 0xb2 || crc16(b.subarray(0, 14)) !== (b[14] << 8 | b[15])) return null;
    return { run: [...b.subarray(1, 9)].map((x) => x.toString(16).padStart(2, '0')).join(''), frame: (b[9] << 24 | b[10] << 16 | b[11] << 8 | b[12]) >>> 0, clicks: b[13] };
  };
  /** The largest distance of a chart patch from its colour, 0…255. */
  const chartError = (img, unit) => Math.max(...CHART.map((want, i) => {
    const m = mean(img, (1 + 4 * (i % 8)) * unit, (10 + 4 * (i >> 3)) * unit, 4 * unit, 4 * unit, 0.375, 0.625);
    return m ? Math.max(...m.map((v, c) => Math.abs(v - (want >> (16 - 8 * c) & 255)))) : 255;
  }));
  const squareAt = (frame) => { const way = COLUMNS - 8, t = (frame * 2) % (2 * way); return 1 + (t < way ? t : 2 * way - t); };
  /** The square is where this frame has it (else the picture is made of two). */
  const whole = (img, unit, frame) => {
    const orange = (column) => { const i = (Math.floor(39 * unit) * img.width + Math.floor((column + 0.5) * unit)) * 4; return img.data[i] > 160 && img.data[i + 2] < 100; };
    const at = squareAt(frame);
    return orange(at + 1) && orange(at + 4) && !(at > 2 && orange(at - 2)) && !(at + 7 < COLUMNS - 2 && orange(at + 7));
  };

  const grab = (canvas) => {
    const { width, height } = canvas;
    const g = grab.g ??= new OffscreenCanvas(1, 1).getContext('2d', { willReadFrequently: true });
    if (g.canvas.width !== width || g.canvas.height !== height) Object.assign(g.canvas, { width, height });
    g.drawImage(canvas, 0, 0);
    return g.getImageData(0, 0, width, height);
  };

  const quantile = (list, q) => { const s = [...list].sort((a, b) => a - b); return s.length ? Math.round(s[Math.min(s.length - 1, Math.max(0, Math.ceil(q * s.length) - 1))] * 100) / 100 : null; };

  /** Follows the page's own drawing (public/app.js: drawDirectFrame). result(): what came so far. */
  const watch = (name) => {
    const run = runOf(name), draw = window.drawDirectFrame;
    const s = { fresh: 0, again: 0, back: 0, missed: 0, foreign: 0, unreadable: 0, torn: 0, chartWorst: 0, longestMs: 0 };
    let last = null, lastAt = 0, firstAt = 0, waiting = null, answered = () => {};
    const clicks = [];
    const look = (canvas) => {
      const img = grab(canvas), unit = Math.min(canvas.width / COLUMNS, canvas.height / ROWS), now = performance.now();
      const id = read(img, unit);
      if (!id) { s.unreadable++; return; }
      if (id.run !== run) { s.foreign++; return; }
      if (!whole(img, unit, id.frame)) s.torn++;
      if (waiting && id.clicks === waiting.clicks) { clicks.push(now - waiting.at); waiting = null; answered(true); }
      if (last && id.frame === last.frame && id.clicks === last.clicks) { s.again++; return; }
      if (last && ((id.frame - last.frame) | 0) < 0) { s.back++; return; }
      if (last) { s.missed += Math.max(0, id.frame - last.frame - 1); s.longestMs = Math.max(s.longestMs, now - lastAt); } else firstAt = now;
      if (s.fresh % 30 === 0) s.chartWorst = Math.max(s.chartWorst, chartError(img, unit));
      last = id;
      lastAt = now;
      s.fresh++;
    };
    window.drawDirectFrame = (d, frame) => { const before = d.frames; draw(d, frame); if (d.frames !== before) look(document.querySelector('#directCanvas')); };
    addEventListener('pointerdown', () => { if (last) waiting = { clicks: (last.clicks + 1) & 255, at: performance.now() }; }, { capture: true });
    return {
      stop() { window.drawDirectFrame = draw; },
      /** After a click: true once a picture shows it, false after `ms`. */
      settled: (ms) => (waiting ? new Promise((r) => { answered = r; setTimeout(r, ms, false); }) : true),
      last: () => last,
      result: () => ({ ...s, longestMs: Math.round(s.longestMs), fps: s.fresh > 1 ? Math.round((s.fresh - 1) / (lastAt - firstAt) * 10000) / 10 : 0, clicks: { answered: clicks.length, p50: quantile(clicks, 0.5), p95: quantile(clicks, 0.95), max: quantile(clicks, 1) } }),
    };
  };
  globalThis.zeyluCard = { runOf, read, chartError, whole, squareAt, watch };
})();
