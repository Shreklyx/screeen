// The passkey parsers on their own: what an authenticator may send, and what it may not
import { test } from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import { cbor, derSignature } from '../server/webauthn.js';

test('passkeys: DER signatures as OpenSSL makes them; a non-minimal, negative or long one is refused', () => {
  const { privateKey } = crypto.generateKeyPairSync('ec', { namedCurve: 'P-256' });
  for (let i = 0; i < 50; i++) {
    const msg = crypto.randomBytes(20);
    const der = crypto.sign('sha256', msg, privateKey);
    const parsed = derSignature(der);
    assert.ok(parsed);
    // the same signature as r || s: OpenSSL accepts it
    assert.ok(crypto.verify('sha256', msg, { key: crypto.createPublicKey(privateKey), dsaEncoding: 'ieee-p1363' }, Buffer.concat([parsed.r, parsed.s])));
  }
  const seq = (...ints) => { const body = Buffer.concat(ints); return Buffer.concat([Buffer.from([0x30, body.length]), body]); };
  const int = (bytes) => Buffer.concat([Buffer.from([0x02, bytes.length]), Buffer.from(bytes)]);
  const r = [...Array(32)].map((_, i) => i + 1);
  assert.ok(derSignature(seq(int(r), int(r))));
  assert.ok(derSignature(seq(int([0, 0x80, ...r.slice(1)]), int([5]))), 'a leading zero before a high bit');
  assert.equal(derSignature(seq(int([0, 1, ...r.slice(2)]), int([5]))), null, 'a needless leading zero');
  assert.equal(derSignature(seq(int([0x80, ...r.slice(1)]), int([5]))), null, 'negative');
  assert.equal(derSignature(seq(int([1, ...r]), int([5]))), null, '33 bytes without a zero');
  assert.equal(derSignature(Buffer.concat([seq(int(r), int(r)), Buffer.from([0])])), null, 'trailing bytes');
  assert.equal(derSignature(seq(int(r))), null, 'one integer');
});

test('passkeys: CBOR – definite items only, no trailing bytes, no duplicate keys, bounded depth', () => {
  assert.deepEqual(cbor(Buffer.from('a201020326', 'hex')), new Map([[1, 2], [3, -7]]));
  assert.equal(cbor(Buffer.from('6161', 'hex')), 'a');
  assert.throws(() => cbor(Buffer.from('9fff', 'hex')), /indefinite/);
  assert.throws(() => cbor(Buffer.from('0101', 'hex')), /trailing/);
  assert.throws(() => cbor(Buffer.from('a201020103', 'hex')), /duplicate/);
  assert.throws(() => cbor(Buffer.from('81'.repeat(12) + '01', 'hex')), /deep/);
  assert.throws(() => cbor(Buffer.from('5820', 'hex')), /short/);
  assert.throws(() => cbor(Buffer.from('c001', 'hex')), /tags/);
});
