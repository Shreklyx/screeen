// The browser's reader of the test card (test/browser/card.js) against a picture painted here the way testcard.h does it
// – the strip, the chart, the square –, and the values both sides must agree on.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
import path from 'node:path';

const ctx = vm.createContext({ TextEncoder });
vm.runInContext(fs.readFileSync(path.join(import.meta.dirname, 'browser', 'card.js'), 'utf8'), ctx);
const { zeyluCard: card } = ctx;
const header = fs.readFileSync(path.join(import.meta.dirname, '..', 'native', 'tests', 'testcard.h'), 'utf8');

/** A card of these bytes in the strip. */
function paint(unit, bytes, frame, { chart = true } = {}) {
  const width = 80 * unit, height = 45 * unit, data = new Uint8ClampedArray(width * height * 4).fill(255);
  const fill = (x, y, w, h, rgb) => { for (let yy = y * unit; yy < (y + h) * unit; yy++) for (let xx = x * unit; xx < (x + w) * unit; xx++) data.set([rgb >> 16, rgb >> 8 & 255, rgb & 255], (yy * width + xx) * 4); };
  fill(2, 1, 4, 4, 0);
  for (let i = 0; i < 128; i++) fill(8 + (i % 64), 1 + 2 * (i >> 6), 1, 2, bytes[i >> 3] >> (7 - (i % 8)) & 1 ? 0xffffff : 0);
  const colours = [...header.match(/kChart\[24\] = \{[^\n]*\n([\s\S]*?)\};/)[1].matchAll(/0x([0-9a-f]{6})/g)].map((m) => parseInt(m[1], 16));
  assert.equal(colours.length, 24);
  if (chart) colours.forEach((c, i) => fill(1 + 4 * (i % 8), 10 + 4 * (i >> 3), 4, 4, c));
  fill(1, 35, 78, 9, 0x203060);
  fill(card.squareAt(frame), 36, 6, 6, 0xff8000);
  return { width, height, data };
}

// (written by testcard_test for run-20261229-212020-ab12cd, frame 4242, 5 clicks: the strip's sixteen bytes)
const RUN = 'run-20261229-212020-ab12cd';
const strip = (frame, clicks) => {
  const b = [0xb2, ...card.runOf(RUN).match(/../g).map((x) => parseInt(x, 16)), frame >>> 24, frame >> 16 & 255, frame >> 8 & 255, frame & 255, clicks];
  let r = 0xffff;
  for (const x of b) { r ^= x << 8; for (let i = 0; i < 8; i++) r = (r & 0x8000 ? (r << 1) ^ 0x1021 : r << 1) & 0xffff; }
  return [...b, r >> 8, r & 255];
};

test('the run\'s name gives the same number on both sides', () => {
  assert.equal(card.runOf(''), 'cbf29ce484222325');
  assert.equal(card.runOf('a'), 'af63dc4c8601ec8c'); // (FNV-1a's published value)
});

test('a painted card is read back; a damaged one is not', () => {
  for (const [unit, frame, clicks] of [[8, 0, 0], [16, 4242, 5], [24, 0xfffffffe, 255]]) {
    const img = paint(unit, strip(frame, clicks), frame);
    assert.deepEqual({ ...card.read(img, unit) }, { run: card.runOf(RUN), frame, clicks });
    assert.equal(card.chartError(img, unit), 0);
    assert.ok(card.whole(img, unit, frame) && !card.whole(img, unit, frame + 3));
  }
  const wrong = strip(7, 1);
  wrong[5] ^= 4;
  assert.equal(card.read(paint(16, wrong, 7), 16), null);
  assert.equal(card.read({ width: 1280, height: 720, data: new Uint8ClampedArray(1280 * 720 * 4) }, 16), null);
  assert.equal(card.chartError(paint(16, strip(7, 1), 7, { chart: false }), 16), 255);
});
