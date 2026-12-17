// Remote control from the browser (public/remote-control.js): the device protocol's values computed apart
// (Node's own OpenSSL: HMAC, HKDF, SHA-256, X25519), and the input packets byte for byte as native/common/input.h
// lays them out. (That the apps' engine takes them – pairing, proofs, every event – is the browser test
// test/browser/control_native.py, against the real C++ sharer.)
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
import nodeCrypto from 'node:crypto';

const storage = new Map();
const context = {
  crypto: globalThis.crypto, TextEncoder, TextDecoder, Uint8Array, String, btoa, atob, WebAssembly, fetch, Math, JSON, Number, Promise,
  localStorage: { getItem: (k) => (storage.has(k) ? storage.get(k) : null), setItem: (k, v) => storage.set(k, String(v)) },
  navigator: { userAgent: 'Mozilla/5.0 (Windows NT 10.0) Chrome/134.0' },
};
context.globalThis = context;
vm.runInNewContext(fs.readFileSync(new URL('../public/ss-web.js', import.meta.url), 'utf8'), context);
const ourWasm = context.ScreenShareWasm.wrap(new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(new URL('../public/ss-web.wasm', import.meta.url))), {}).exports);
vm.runInNewContext(fs.readFileSync(new URL('../public/remote-control.js', import.meta.url), 'utf8'), context);
const R = context.ScreenShareRemote;
const c = ourWasm.crypto;

const b64 = (b) => Buffer.from(b).toString('base64');
const secret = Uint8Array.from({ length: 32 }, (_, i) => i * 7 + 1);
const roomKey = Uint8Array.from({ length: 16 }, (_, i) => 200 - i);
const hostPub = b64(Uint8Array.from({ length: 32 }, (_, i) => i + 3));
const viewerPub = b64(Uint8Array.from({ length: 32 }, (_, i) => 90 - i));
const session = '0123456789abcdef';
const hmac = (k, m) => nodeCrypto.createHmac('sha256', k).update(m).digest();

test('the device protocol: proofs, the connection key, the pairing code and MACs – as OpenSSL computes them', () => {
  assert.equal(R.protocol.proof(c, secret, 'viewer', session, 'EPHEMERAL'), b64(hmac(secret, `ss-device-v1|viewer|${session}|EPHEMERAL`).subarray(0, 16)));
  // with the room's key (the link) and without (the code only: an empty salt)
  for (const key of [roomKey, null]) {
    const want = Buffer.from(nodeCrypto.hkdfSync('sha256', secret, key || Buffer.alloc(0), `ss-device-psk-v1|${session}|H|V`, 16));
    assert.equal(b64(R.protocol.psk(c, secret, key, session, 'H', 'V')), b64(want));
  }
  const h = nodeCrypto.createHash('sha256').update(`ss-pair-code-v1|${hostPub}|${viewerPub}|${session}`).digest();
  assert.equal(R.protocol.code(c, hostPub, viewerPub, session), String(h.readUInt32BE(0) % 1000000).padStart(6, '0'));
  assert.match(R.protocol.code(c, hostPub, viewerPub, session), /^\d{6}$/);
  assert.equal(R.protocol.pairAsk(c, roomKey, session, viewerPub, 'NONCE', 'Chrome (Windows)'),
    b64(hmac(roomKey, `ss-pair-v1|viewer|${session}|${viewerPub}|NONCE|Chrome (Windows)`).subarray(0, 16)));
  assert.equal(R.protocol.pairAnswer(c, roomKey, session, hostPub, viewerPub, 'NONCE', 'Gamer PC'),
    b64(hmac(roomKey, `ss-pair-v1|host|${session}|${hostPub}|${viewerPub}|NONCE|Gamer PC`).subarray(0, 16)));
  assert.ok(R.protocol.equal('abc', 'abc'));
  assert.ok(!R.protocol.equal('abc', 'abd'));
  assert.ok(!R.protocol.equal('abc', 'abcd'));
});

test('the device key (our own X25519 where WebCrypto has none to keep): the same shared secret as OpenSSL; kept', async () => {
  const scalar = nodeCrypto.randomBytes(32);
  storage.set('ss-device-key', JSON.stringify(b64(scalar)));
  const dev = await R.getDevice(c);
  assert.equal(dev.kind, 'wasm', '(no IndexedDB here: and a key this browser already has stays)');
  // the same key pair in Node: its public key and the secret with another one
  const der = Buffer.concat([Buffer.from('302e020100300506032b656e04220420', 'hex'), scalar]);
  const mine = nodeCrypto.createPrivateKey({ key: der, format: 'der', type: 'pkcs8' });
  const pubOf = (k) => Buffer.from(nodeCrypto.createPublicKey(k).export({ format: 'jwk' }).x, 'base64url');
  assert.equal(dev.pub, b64(pubOf(mine)));
  assert.ok(R.isPub(dev.pub));
  const other = nodeCrypto.generateKeyPairSync('x25519');
  const otherPub = b64(Buffer.from(other.publicKey.export({ format: 'jwk' }).x, 'base64url'));
  const want = nodeCrypto.diffieHellman({ privateKey: other.privateKey, publicKey: nodeCrypto.createPublicKey(mine) });
  assert.equal(b64(await dev.shared(otherPub)), b64(want));
  assert.equal(await dev.shared(b64(new Uint8Array(32))), null, 'a low-order key: refused');
  assert.equal(await dev.shared('not a key'), null);
  assert.equal(dev.name, 'Chrome (Windows)');
});

test('paired computers: kept by key, only well-formed keys', () => {
  assert.ok(R.paired.add(hostPub, 'Gamer PC'));
  assert.ok(!R.paired.add('nope', 'x'));
  assert.equal(R.paired.get(hostPub).name, 'Gamer PC');
  assert.ok(R.paired.add(hostPub, 'Renamed'));
  assert.equal(R.paired.list().length, 1);
  assert.equal(R.paired.get(viewerPub), null);
  R.paired.remove(hostPub);
  assert.equal(R.paired.get(hostPub), null);
});

test('input packets: input.h byte for byte – the newest block, then the last two again; every event type', () => {
  const p = new R.InputPacker();
  const E = R.EV;
  const first = p.packet([{ type: E.key, a: 4, b: 1 }, { type: E.moveRel, a: -3, b: 70000 }], 1234.5);
  const v = new DataView(first.buffer);
  assert.equal(v.getUint32(0), 1, 'seq');
  assert.equal(v.getFloat64(4), 1234.5, 'sent (big-endian double)');
  assert.equal(first[12], 2, 'count');
  assert.deepEqual([...first.subarray(13)], [5, 0, 4, 1, 1, 0xff, 0xfd, 0x7f, 0xff], '(16-bit fields clamp)');
  const second = p.packet([{ type: E.button, a: 1, b: 1 }], NaN);
  assert.equal(second.length, 13 + 3 + first.length, 'carries the block before it');
  assert.deepEqual([...second.subarray(16)], [...first]);
  assert.ok(Number.isNaN(new DataView(second.buffer).getFloat64(4)));
  p.packet([{ type: E.wheel, a: 120, b: -240 }], 1);
  const fourth = p.packet([{ type: E.moveAbs, a: 65535, b: 0 }], 2);
  assert.equal(new DataView(fourth.buffer).getUint32(13 + 5), 3, 'two older blocks, newest first');
  assert.equal(new DataView(fourth.buffer).getUint32(13 + 5 + 18), 2);
  assert.equal(fourth.length, 18 + 18 + 16, '(no more than two)');
  const keys = new Uint8Array(32);
  keys[0] = 0x10; // (usage 4)
  const state = R.encodeEvent({ type: E.state, buttons: 0b10, keys });
  assert.equal(state.length, 34);
  assert.deepEqual([...state.subarray(0, 3)], [6, 2, 0x10]);
  const pad = R.encodeEvent({ type: E.pad, a: 1, pad: { buttons: 0x1001, lt: 255, rt: 7, lx: -32768, ly: 32767, rx: 1, ry: -1 } });
  assert.deepEqual([...pad], [7, 1, 0x10, 0x01, 255, 7, 0x80, 0x00, 0x7f, 0xff, 0x00, 0x01, 0xff, 0xff]);
  // a full packet stays within one UDP packet: 64 events at most to a block, the older ones dropped to fit
  const many = Array.from({ length: 100 }, () => ({ type: E.state, buttons: 0, keys }));
  const big = new R.InputPacker();
  const one = big.packet(many, 0);
  assert.equal(big.taken, 31, '(as many as fit: 32 states would be 1101 bytes)');
  assert.equal(one[12], 31);
  assert.ok(one.length <= 1100);
  const next = big.packet(many, 0);
  assert.ok(next.length <= 1100 && next[12] <= 64, `${next.length} bytes, ${next[12]} events`);
});

test('keys: KeyboardEvent.code → HID usage (the physical key, any layout)', () => {
  const want = { KeyA: 4, KeyZ: 29, Digit1: 30, Digit0: 39, Enter: 40, Escape: 41, Space: 44, Backquote: 53, IntlBackslash: 100,
    F1: 58, F12: 69, F13: 104, F24: 115, ArrowUp: 82, Numpad0: 98, Numpad9: 97, NumpadEnter: 88, ControlLeft: 224, MetaRight: 231, AltRight: 230 };
  for (const [code, usage] of Object.entries(want)) assert.equal(R.hidUsage(code), usage, code);
  assert.equal(R.hidUsage('Unidentified'), 0);
});

test('game controllers: the standard layout as XInput – sticks up positive, triggers 0…255; others not taken', () => {
  const btn = (pressed, value = pressed ? 1 : 0) => ({ pressed, value });
  const buttons = Array.from({ length: 17 }, () => btn(false));
  buttons[0] = btn(true); // A
  buttons[12] = btn(true); // up
  buttons[6] = btn(false, 0.5); // LT half
  buttons[16] = btn(true); // guide
  const st = R.padState({ mapping: 'standard', buttons, axes: [-1, -1, 1, 0.5] });
  assert.equal(st.buttons, 0x1000 | 0x0001 | 0x0400);
  assert.equal(st.lt, 128);
  assert.equal(st.lx, -32768);
  assert.equal(st.ly, 32767, '(pushed up: XInput positive)');
  assert.equal(st.rx, 32767);
  assert.equal(st.ry, -16384);
  assert.equal(R.padState({ mapping: '', buttons, axes: [0, 0, 0, 0] }), null);
});
