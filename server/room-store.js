// Shared with server-cpp/rooms.cpp. Only registered rooms can be resumed.
// Never turn unreadable data or a malformed password record into an open room.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import * as own from './own-crypto.js';

export function readOptional(file, limit) {
  try {
    const stat = fs.lstatSync(file);
    if (!stat.isFile() || stat.size > limit) throw new Error('Invalid room storage file');
    return fs.readFileSync(file);
  } catch (err) {
    if (err.code === 'ENOENT') return null;
    throw err;
  }
}

export function syncDirectory(dir) {
  // The rename is already committed. Keep memory consistent with the visible file.
  try {
    const fd = fs.openSync(dir, 'r');
    try { fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
  } catch (err) {
    console.warn('[screenshare] Directory sync failed after commit:', err.code);
  }
}

export function writeExclusive(file, data) {
  const fd = fs.openSync(file, 'wx', 0o600);
  try {
    try {
      fs.writeFileSync(fd, data);
      fs.fsyncSync(fd);
    } finally { fs.closeSync(fd); }
  } catch (err) {
    fs.unlinkSync(file);
    throw err;
  }
}

function signingKey(config, hasStore) {
  if (config.roomSecret) return own.hmacSha256(config.roomSecret, 'screenshare rooms');
  if (!config.dataDir) return crypto.randomBytes(32);
  const file = path.join(config.dataDir, 'room-secret');
  const key = readOptional(file, 64 << 10);
  if (key && key.length >= 32) return key;
  if (key || hasStore) throw new Error('Missing or invalid room key');
  const fresh = crypto.randomBytes(32);
  writeExclusive(file, fresh);
  syncDirectory(config.dataDir);
  return fresh;
}

export function validBase64(value, size) {
  if (typeof value !== 'string') return false;
  const bytes = Buffer.from(value, 'base64');
  return bytes.length === size && bytes.toString('base64') === value;
}

// Temporary read-only invitations (see server.js): only the token's hash is kept, never the token.
export const INVITE_LIMITS = { perRoom: 20, uses: 1000, label: 40, attempts: 5, codeDigits: 6 };
const ROOM_STORE_BYTES = 8 << 20;

function validAccess(access) {
  return access === null || (validBase64(access?.salt, 16) && validBase64(access?.hash, 32));
}

function decodeInvites(list, viewersLimit) {
  if (list === undefined) return [];
  if (!Array.isArray(list) || list.length > INVITE_LIMITS.perRoom) throw new Error('Invalid persisted invitation');
  const ids = new Set();
  return list.map((inv) => {
    const { id, hash, expires, uses, viewers, access, label, guests, numeric, pass } = inv || {};
    if (typeof id !== 'string' || !/^[0-9a-f]{16}$/.test(id) || ids.has(id) || !validBase64(hash, 32) ||
        !Number.isSafeInteger(expires) || expires <= 0 ||
        !(uses === null || (Number.isSafeInteger(uses) && uses >= 0 && uses <= INVITE_LIMITS.uses)) ||
        !(Number.isSafeInteger(viewers) && viewers >= 1 && viewers <= viewersLimit) || !validAccess(access) ||
        typeof label !== 'string' || [...label].length > INVITE_LIMITS.label ||
        !Array.isArray(guests) || guests.length > INVITE_LIMITS.uses - (uses ?? 0) ||
        !guests.every((g) => validBase64(g, 32)) || new Set(guests).size !== guests.length ||
        !(numeric === undefined || (numeric === true && access !== null)) || !(pass === undefined || validBase64(pass, 32)))
      throw new Error('Invalid persisted invitation');
    ids.add(id);
    return { id, hash, expires, uses, viewers, access: access && { salt: access.salt, hash: access.hash }, label,
      // Old stores kept hashes for unlimited invitations. They no longer need a history.
      guests: uses === null ? [] : guests, numeric: numeric === true, pass: pass || null };
  });
}

// (an invitation that lasts until its sharer ends the session – expires null – is never written: it cannot
// outlive the server either)
function encodeInvites(invites) {
  const list = invites instanceof Map ? [...invites.values()] : invites || [];
  return list.filter((inv) => inv.expires !== null).map(({ id, hash, expires, uses, viewers, access, label, guests, numeric, pass }) =>
    ({ id, hash, expires, uses, viewers, access, label, guests: [...guests], ...(numeric ? { numeric: true } : {}), ...(pass ? { pass } : {}) }));
}

function decode(raw, limit, viewersLimit = 20) {
  const db = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(raw));
  const legacy = db?.version === undefined;
  if (!Array.isArray(db?.rooms) || (legacy ? db.temporary !== undefined : db.version !== 2 || !Array.isArray(db.temporary)))
    throw new Error('Invalid or unsupported room store');
  const records = new Map();
  for (const [permanent, entries] of [[true, db.rooms], [false, db.temporary || []]]) {
    for (const entry of entries) {
      const { code, access } = entry || {};
      const kind = entry?.kind === undefined ? 'screen' : entry.kind; // (older stores: watching rooms)
      const nonce = legacy ? null : entry?.nonce;
      if (typeof code !== 'string' || !/^[a-z0-9]{4,12}$/.test(code) || records.has(code) || records.size >= limit ||
          (legacy && entry.nonce !== undefined) ||
          (nonce !== null && (typeof nonce !== 'string' || !/^[0-9a-f]{32}$/.test(nonce))) ||
          !validAccess(access) ||
          !['screen', 'cinema', 'remote', 'gaming'].includes(kind) ||
          (entry.inviteOnly !== undefined && typeof entry.inviteOnly !== 'boolean') ||
          (entry.epoch !== undefined && !(Number.isSafeInteger(entry.epoch) && entry.epoch >= 0)) ||
          (entry.owner !== undefined && (typeof entry.owner !== 'string' || !/^[a-z0-9._-]{3,32}$/.test(entry.owner))))
        throw new Error('Invalid persisted room or access hash');
      records.set(code, { code, nonce, permanent, access: access && { salt: access.salt, hash: access.hash }, kind,
        invites: decodeInvites(entry.invites, viewersLimit), inviteOnly: entry.inviteOnly === true, owner: entry.owner || null,
        epoch: entry.epoch || 0 });
    }
  }
  return records.values();
}

export function openRoomStore(config, limit, viewersLimit = 20) {
  const dir = config.dataDir;
  if (dir) fs.mkdirSync(dir, { recursive: true, mode: 0o700 });
  const file = dir && path.join(dir, 'rooms.json');
  const raw = file && readOptional(file, ROOM_STORE_BYTES);
  const records = raw ? decode(raw, limit, viewersLimit) : [];
  const key = signingKey(config, Boolean(raw));
  return {
    records,
    token(code, nonce) {
      // null preserves the token of an explicitly registered pre-v2 room.
      const input = nonce === null ? `room|${code}` : `room|${code}|${nonce}`;
      return own.hmacSha256(key, input).toString('base64url');
    },
    // an invitation's own code, as it is kept (short enough to type, so not a bare hash: that could be searched through)
    pass: (code) => own.hmacSha256(key, `invite-code|${code}`).toString('base64'),
    save(rooms) {
      const db = { version: 2, rooms: [], temporary: [] };
      for (const { code, nonce, access, permanent, kind, invites, inviteOnly, owner, epoch } of rooms) {
        const entry = kind && kind !== 'screen' ? { code, nonce, access, kind } : { code, nonce, access };
        if (owner) entry.owner = owner; // (the account whose computer shares it)
        const list = encodeInvites(invites);
        if (list.length) entry.invites = list;
        if (inviteOnly) entry.inviteOnly = true;
        if (epoch) entry.epoch = epoch; // (how many times everyone was sent out)
        (permanent ? db.rooms : db.temporary).push(entry);
      }
      if (!file) {
        if (db.rooms.length) throw new Error('Permanent rooms require DATA_DIR');
        return;
      }
      // Never commit a store that could not be loaded on the next restart.
      const data = JSON.stringify(db);
      if (Buffer.byteLength(data) > ROOM_STORE_BYTES) throw new Error('Room store too large');
      const tmp = `${file}.${crypto.randomBytes(12).toString('hex')}`;
      writeExclusive(tmp, data);
      try { fs.renameSync(tmp, file); } catch (err) {
        fs.unlinkSync(tmp);
        throw err;
      }
      syncDirectory(dir);
    },
  };
}
