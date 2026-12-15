// Passkeys (WebAuthn Level 3, ES256 only): the server's side of creating one and signing in with one.
// Everything is checked here with our own code: the CBOR of the authenticator's answer, the COSE key, the
// DER signature and ECDSA P-256 itself (native/core/crypto_core.cpp through own-crypto.js).
//
// What is checked (§7.1, §7.2): the client data's type, its challenge (this connection's, used once, two
// minutes), its origin (the page this server served – the WebSocket's own Origin), the relying party's id hash
// (the page's host), the user present and user verified flags (the device's PIN, fingerprint or face: a passkey
// is a second factor by itself), the signature, and the counter (a cloned key shows as a counter that does not
// grow). The attestation statement (who made the authenticator) is not checked: the server asks for none and
// trusts no maker – the key it keeps is the one the owner's signed-in session added.
import * as own from './own-crypto.js';

export const PASSKEY = {
  challengeMs: 120_000,
  idMin: 16, // bytes of a credential id
  idMax: 256,
  clientDataMax: 4096,
  authDataMax: 2048,
};

const FLAG_UP = 0x01;
const FLAG_UV = 0x04;
const FLAG_AT = 0x40;

/* ---- CBOR (RFC 8949): what an authenticator sends – maps, arrays, integers, byte and text strings, simple
   values; definite lengths only (CTAP2's canonical form). Bounded depth and size. */
function cborDecode(buf, at = 0, depth = 0) {
  if (depth > 8) throw new Error('cbor: too deep');
  const need = (n) => {
    if (at + n > buf.length) throw new Error('cbor: short');
  };
  need(1);
  const head = buf[at++];
  const major = head >> 5;
  const info = head & 31;
  let len;
  if (info < 24) len = info;
  else if (info === 24) { need(1); len = buf[at]; at += 1; }
  else if (info === 25) { need(2); len = buf.readUInt16BE(at); at += 2; }
  else if (info === 26) { need(4); len = buf.readUInt32BE(at); at += 4; }
  else if (info === 27) {
    need(8);
    const big = buf.readBigUInt64BE(at);
    at += 8;
    if (big > BigInt(Number.MAX_SAFE_INTEGER)) throw new Error('cbor: too big');
    len = Number(big);
  } else throw new Error('cbor: indefinite or reserved');
  switch (major) {
    case 0: return { value: len, at };
    case 1: return { value: -1 - len, at };
    case 2: need(len); return { value: buf.subarray(at, at + len), at: at + len };
    case 3: need(len); return { value: new TextDecoder('utf-8', { fatal: true }).decode(buf.subarray(at, at + len)), at: at + len };
    case 4: {
      if (len > 64) throw new Error('cbor: long array');
      const out = [];
      for (let i = 0; i < len; i++) {
        const r = cborDecode(buf, at, depth + 1);
        out.push(r.value);
        at = r.at;
      }
      return { value: out, at };
    }
    case 5: {
      if (len > 64) throw new Error('cbor: big map');
      const out = new Map();
      for (let i = 0; i < len; i++) {
        const k = cborDecode(buf, at, depth + 1);
        if (out.has(k.value)) throw new Error('cbor: duplicate key');
        const v = cborDecode(buf, k.at, depth + 1);
        out.set(k.value, v.value);
        at = v.at;
      }
      return { value: out, at };
    }
    case 7:
      if (info === 20) return { value: false, at };
      if (info === 21) return { value: true, at };
      if (info === 22) return { value: null, at };
      throw new Error('cbor: unsupported simple value');
    default:
      throw new Error('cbor: tags are not used here');
  }
}

/** One CBOR item that fills the whole buffer (or, with rest, the item and where it ended). */
export function cbor(buf, rest = false) {
  const r = cborDecode(buf, 0, 0);
  if (!rest && r.at !== buf.length) throw new Error('cbor: trailing bytes');
  return rest ? r : r.value;
}

// a COSE_Key (RFC 9053): only EC2 on P-256 with ES256 – kty 2, alg -7, crv 1, x and y (32 bytes each)
function coseP256(key) {
  if (!(key instanceof Map) || key.get(1) !== 2 || key.get(3) !== -7 || key.get(-1) !== 1) return null;
  const x = key.get(-2), y = key.get(-3);
  if (!Buffer.isBuffer(x) || !Buffer.isBuffer(y) || x.length !== 32 || y.length !== 32) return null;
  if (!own.p256Valid(x, y)) return null;
  return { x, y };
}

// authenticator data (§6.1): rpIdHash, flags, counter, then (AT) the new credential
function parseAuthData(buf, attested) {
  if (buf.length < 37 || buf.length > PASSKEY.authDataMax) return null;
  const out = { rpIdHash: buf.subarray(0, 32), flags: buf[32], count: buf.readUInt32BE(33) };
  if (!attested) return out;
  if (!(out.flags & FLAG_AT) || buf.length < 55) return null;
  const idLen = buf.readUInt16BE(53);
  if (idLen < PASSKEY.idMin || idLen > PASSKEY.idMax || 55 + idLen > buf.length) return null;
  out.id = buf.subarray(55, 55 + idLen);
  try {
    const { value, at } = cbor(buf.subarray(55 + idLen), true);
    if (55 + idLen + at !== buf.length) return null; // (no extensions asked for: nothing may follow)
    out.key = coseP256(value);
  } catch {
    return null;
  }
  return out.key ? out : null;
}

// an ECDSA signature in DER (SEQUENCE of two INTEGERs) → r, s as 32 bytes each
export function derSignature(buf) {
  if (buf.length < 8 || buf.length > 72 || buf[0] !== 0x30 || buf[1] !== buf.length - 2) return null;
  let at = 2;
  const int = () => {
    if (buf[at] !== 0x02) return null;
    const len = buf[at + 1];
    if (len < 1 || len > 33 || at + 2 + len > buf.length) return null;
    let v = buf.subarray(at + 2, at + 2 + len);
    if (v[0] & 0x80) return null; // negative
    if (len > 1 && v[0] === 0 && !(v[1] & 0x80)) return null; // not minimal
    at += 2 + len;
    if (v.length === 33) {
      if (v[0] !== 0) return null; // (above 2^256)
      v = v.subarray(1);
    }
    const out = Buffer.alloc(32);
    v.copy(out, 32 - v.length);
    return out;
  };
  const r = int();
  const s = r && int();
  if (!s || at !== buf.length) return null;
  return { r, s };
}

// the client data (§5.8.1): JSON, the type, our challenge, the page's origin, not across origins
function checkClientData(raw, type, expect) {
  if (!Buffer.isBuffer(raw) || raw.length > PASSKEY.clientDataMax) return false;
  let c;
  try {
    c = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(raw));
  } catch {
    return false;
  }
  return c?.type === type && typeof c.challenge === 'string' && own.equal(Buffer.from(c.challenge), Buffer.from(expect.challenge)) &&
    c.origin === expect.origin && c.crossOrigin !== true;
}

const flagsOk = (flags) => (flags & FLAG_UP) && (flags & FLAG_UV);

const b64url = (v) => (typeof v === 'string' && /^[A-Za-z0-9_-]*$/.test(v) && v.length <= 8192 ? Buffer.from(v, 'base64url') : null);

/**
 * A new passkey (navigator.credentials.create's answer, its parts base64url).
 * expect: { challenge (base64url), origin, rpId }. → { id (base64url), x, y (base64), count } or null.
 */
export function verifyRegistration(msg, expect) {
  const clientData = b64url(msg.clientDataJSON), attestation = b64url(msg.attestationObject), id = b64url(msg.id);
  if (!clientData || !attestation || !id) return null;
  if (!checkClientData(clientData, 'webauthn.create', expect)) return null;
  let att;
  try {
    att = cbor(attestation);
  } catch {
    return null;
  }
  if (!(att instanceof Map) || typeof att.get('fmt') !== 'string' || !(att.get('attStmt') instanceof Map) || !Buffer.isBuffer(att.get('authData'))) return null;
  const auth = parseAuthData(att.get('authData'), true);
  if (!auth || !flagsOk(auth.flags)) return null;
  if (!own.equal(auth.rpIdHash, own.sha256(expect.rpId))) return null;
  if (!own.equal(auth.id, id)) return null;
  return { id: auth.id.toString('base64url'), x: auth.key.x.toString('base64'), y: auth.key.y.toString('base64'), count: auth.count };
}

/**
 * A sign-in (navigator.credentials.get's answer, its parts base64url) with a kept passkey
 * { x, y (base64), count }. expect as above. → the new counter, or null.
 */
export function verifyAssertion(msg, key, expect) {
  const clientData = b64url(msg.clientDataJSON), authData = b64url(msg.authenticatorData), signature = b64url(msg.signature);
  if (!clientData || !authData || !signature) return null;
  if (!checkClientData(clientData, 'webauthn.get', expect)) return null;
  const auth = parseAuthData(authData, false);
  if (!auth || !flagsOk(auth.flags)) return null;
  if (!own.equal(auth.rpIdHash, own.sha256(expect.rpId))) return null;
  const sig = derSignature(signature);
  if (!sig) return null;
  const signed = own.sha256(Buffer.concat([authData, own.sha256(clientData)]));
  if (!own.p256Verify(Buffer.from(key.x, 'base64'), Buffer.from(key.y, 'base64'), signed, sig.r, sig.s)) return null;
  // the counter grows on every use, unless the authenticator keeps none (0 both times: synced passkeys)
  if ((auth.count !== 0 || key.count !== 0) && auth.count <= key.count) return null;
  return auth.count;
}
