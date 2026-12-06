import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const source = fs.readFileSync(new URL('../public/app.js', import.meta.url), 'utf8');
const start = source.indexOf('function hevcSpsProfile(');
const end = source.indexOf('function decodeDirectVideo(', start);
assert.ok(start >= 0 && end > start);
const profile = vm.runInNewContext(source.slice(start,end)+';hevcSpsProfile');
test('HEVC SPS Main vs Main10 detection', () => {
  assert.equal(profile(Uint8Array.from([0,0,0,1,66,1,1,1,128])), 1);
  assert.equal(profile(Uint8Array.from([0,0,1,64,1,128,0,0,1,66,1,1,2,128])), 2);
  assert.equal(profile(Uint8Array.from([0,0,1,38,1,128])), null);
  assert.equal(profile(Uint8Array.from([0,0,1,66,1])), null);
});
