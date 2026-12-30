// Accounts and their computers ("Saját gépek"), kept in DATA_DIR/accounts.json (shared format with
// server-cpp/accounts.cpp). Only slow salted password hashes (scrypt) and the hashes of sign-in tokens are
// kept; a sign-in token itself is never written. An authenticator app's secret (TOTP, RFC 6238) has to be
// kept as it is – the code is computed from it. Without DATA_DIR the accounts live in memory only.
// Unreadable or malformed data stops the server: it must never turn into an open or a lost account.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { readOptional, writeExclusive, syncDirectory, validBase64 } from './room-store.js';

export const ACCOUNT_LIMITS = {
  accounts: 500,
  sessions: 20, // signed-in devices per account (the oldest goes)
  computers: 20,
  devices: 20, // the devices it signed in on (the one waiting the longest for a yes goes)
  passkeys: 10,
  sessionMs: 30 * 24 * 3600 * 1000,
  user: /^[a-z0-9._-]{3,32}$/,
  passwordMin: 10,
  passwordMax: 128,
  computerName: 40,
  os: /^(windows|mac|linux|web)$/,
};
const DEVICE_KEY = /^[A-Za-z0-9+/]{43}=$/; // an X25519 public key, base64 (the computer's own key)
const BASE32 = /^[A-Z2-7]{32}$/; // a TOTP secret: 20 bytes

const bad = () => {
  throw new Error('Invalid persisted account');
};

function decodeAccount(a, users) {
  const { user, password, totp, totpLast, sessions, computers } = a || {};
  const passkeys = a?.passkeys === undefined ? [] : a.passkeys;
  const devices = a?.devices === undefined ? [] : a.devices; // (from before them: none is approved)
  if (typeof user !== 'string' || !ACCOUNT_LIMITS.user.test(user) || users.has(user)) bad();
  if (!validBase64(password?.salt, 16) || !validBase64(password?.hash, 32)) bad();
  if (!(totp === null || (typeof totp === 'string' && BASE32.test(totp)))) bad();
  if (!(Number.isSafeInteger(totpLast) && totpLast >= 0)) bad();
  if (!Array.isArray(sessions) || sessions.length > ACCOUNT_LIMITS.sessions) bad();
  if (!Array.isArray(computers) || computers.length > ACCOUNT_LIMITS.computers) bad();
  if (!Array.isArray(passkeys) || passkeys.length > ACCOUNT_LIMITS.passkeys) bad();
  if (!Array.isArray(devices) || devices.length > ACCOUNT_LIMITS.devices) bad();
  const seen = new Set();
  const seenDevices = new Set();
  const seenKeys = new Set();
  const out = {
    user,
    password: { salt: password.salt, hash: password.hash },
    totp,
    totpLast,
    sessions: sessions.map((s) => {
      if (!validBase64(s?.hash, 32) || !Number.isSafeInteger(s.expires) || s.expires <= 0 ||
          typeof s.label !== 'string' || [...s.label].length > ACCOUNT_LIMITS.computerName ||
          !(s.device === undefined || (typeof s.device === 'string' && DEVICE_KEY.test(s.device)))) bad();
      return { hash: s.hash, expires: s.expires, label: s.label, device: s.device || null };
    }),
    // the devices the account is signed in on, each by its own key (X25519). Approved: it reaches the account's
    // computers without pairing with each (see server.js)
    devices: devices.map((d) => {
      if (typeof d?.id !== 'string' || !DEVICE_KEY.test(d.id) || seenDevices.has(d.id) || typeof d.name !== 'string' ||
          [...d.name].length > ACCOUNT_LIMITS.computerName || !ACCOUNT_LIMITS.os.test(d.os) || typeof d.approved !== 'boolean' ||
          !Number.isSafeInteger(d.added) || d.added <= 0 || !Number.isSafeInteger(d.seen) || d.seen <= 0) bad();
      seenDevices.add(d.id);
      return { id: d.id, name: d.name, os: d.os, added: d.added, seen: d.seen, approved: d.approved };
    }),
    computers: computers.map((c) => {
      if (typeof c?.id !== 'string' || !DEVICE_KEY.test(c.id) || seen.has(c.id) || typeof c.name !== 'string' ||
          [...c.name].length > ACCOUNT_LIMITS.computerName || !ACCOUNT_LIMITS.os.test(c.os) ||
          !Number.isSafeInteger(c.added) || c.added <= 0) bad();
      seen.add(c.id);
      return { id: c.id, name: c.name, os: c.os, added: c.added };
    }),
    // passkeys (WebAuthn, ES256: a P-256 public key): the credential's id, its key, its signature counter
    passkeys: passkeys.map((k) => {
      if (typeof k?.id !== 'string' || !/^[A-Za-z0-9_-]{16,342}$/.test(k.id) || seenKeys.has(k.id) ||
          !validBase64(k.x, 32) || !validBase64(k.y, 32) || !Number.isSafeInteger(k.count) || k.count < 0 ||
          typeof k.name !== 'string' || [...k.name].length > ACCOUNT_LIMITS.computerName ||
          !Number.isSafeInteger(k.added) || k.added <= 0) bad();
      seenKeys.add(k.id);
      return { id: k.id, x: k.x, y: k.y, count: k.count, name: k.name, added: k.added };
    }),
  };
  users.add(user);
  return out;
}

export function decodeAccounts(raw) {
  const db = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(raw));
  if (db?.version !== 1 || !Array.isArray(db.accounts) || db.accounts.length > ACCOUNT_LIMITS.accounts) bad();
  const users = new Set();
  return db.accounts.map((a) => decodeAccount(a, users));
}

const encode = (accounts) => JSON.stringify({
  version: 1,
  accounts: [...accounts].map(({ user, password, totp, totpLast, sessions, computers, passkeys = [], devices = [] }) => ({
    user, password, totp, totpLast,
    sessions: sessions.map(({ hash, expires, label, device }) => ({ hash, expires, label, ...(device ? { device } : {}) })),
    computers: computers.map(({ id, name, os, added }) => ({ id, name, os, added })),
    ...(devices.length ? { devices: devices.map(({ id, name, os, added, seen, approved }) => ({ id, name, os, added, seen, approved })) } : {}),
    passkeys: passkeys.map(({ id, x, y, count, name, added }) => ({ id, x, y, count, name, added })),
  })),
});

export function openAccountStore(config) {
  const dir = config.dataDir;
  const file = dir && path.join(dir, 'accounts.json');
  if (dir) fs.mkdirSync(dir, { recursive: true, mode: 0o700 });
  const raw = file && readOptional(file, 16 << 20);
  return {
    accounts: raw ? decodeAccounts(raw) : [],
    persistent: Boolean(file),
    save(accounts) {
      if (!file) return;
      const tmp = `${file}.${crypto.randomBytes(12).toString('hex')}`;
      writeExclusive(tmp, encode(accounts));
      try { fs.renameSync(tmp, file); } catch (err) {
        fs.unlinkSync(tmp);
        throw err;
      }
      syncDirectory(dir);
    },
  };
}
