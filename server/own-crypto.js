// The server's cryptography – our own: the apps' C++ code (native/core/crypto_core.cpp), in the very
// WebAssembly the website runs (public/ss-web.wasm, through public/ss-web.js): SHA-256, SHA-1, HMAC and
// scrypt, the same bytes as any standard implementation gives (test/ss-web.test.js checks them against
// OpenSSL). Random numbers come from the system, as in the apps (node:crypto's randomBytes).
import fs from 'node:fs';
import vm from 'node:vm';

const read = (name) => fs.readFileSync(new URL(`../public/${name}`, import.meta.url));
const context = { TextEncoder, Uint8Array, WebAssembly };
context.globalThis = context;
vm.runInNewContext(read('ss-web.js').toString('utf8'), context);
const own = context.ScreenShareWasm.wrap(new WebAssembly.Instance(new WebAssembly.Module(read('ss-web.wasm')), {}).exports).crypto;

/** (data, key: a Buffer, a Uint8Array or a string – its UTF-8) */
export const sha256 = (data) => Buffer.from(own.sha256(data));
export const sha1 = (data) => Buffer.from(own.sha1(data));
export const hmacSha256 = (key, data) => Buffer.from(own.hmacSha256(key, data));
export const hmacSha1 = (key, data) => Buffer.from(own.hmacSha1(key, data));
/** scrypt (RFC 7914) with N = 16384, r = 8, p = 1 – what node:crypto's scryptSync makes with its defaults. */
export const scrypt = (password, salt, length = 32) => Buffer.from(own.scrypt(password, salt, { N: 16384, r: 8, p: 1 }, length));
/** ECDSA P-256 over a 32-byte hash (WebAuthn's ES256): key x, y and r, s – 32 bytes each. */
export const p256Verify = (x, y, hash, r, s) => own.p256Verify(x, y, hash, r, s);
/** Whether (x, y) is a point on P-256. */
export const p256Valid = (x, y) => own.p256Valid(x, y);
/** X25519 (RFC 7748): scalar · point, 32 bytes each – without a point: the base point (the scalar's public key). null for
 * a point of low order. */
const BASE_POINT = Uint8Array.from({ length: 32 }, (_, i) => (i ? 0 : 9));
export function x25519(scalar, point = BASE_POINT) {
  const out = own.x25519(scalar, point);
  return out && Buffer.from(out);
}

/** Two byte strings compared in a time that does not tell where they differ (false when the lengths do). */
export function equal(a, b) {
  if (a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a[i] ^ b[i];
  return diff === 0;
}
