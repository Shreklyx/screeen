// Shared with server-cpp/rooms.cpp. Only registered rooms can be resumed.
// Never turn unreadable data or a malformed password record into an open room.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import * as own from './own-crypto.js';

function readOptional(file, limit) {
  try {
    const stat = fs.lstatSync(file);
    if (!stat.isFile() || stat.size > limit) throw new Error('Invalid room storage file');
    return fs.readFileSync(file);
  } catch (err) {
    if (err.code === 'ENOENT') return null;
    throw err;
  }
}

function syncDirectory(dir) {
  // The rename is already committed. Keep memory consistent with the visible file.
  try {
    const fd = fs.openSync(dir, 'r');
    try { fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
  } catch (err) {
    console.warn('[screenshare] Directory sync failed after commit:', err.code);
  }
}

function writeExclusive(file, data) {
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

function validBase64(value, size) {
  if (typeof value !== 'string') return false;
  const bytes = Buffer.from(value, 'base64');
  return bytes.length === size && bytes.toString('base64') === value;
}

function decode(raw, limit) {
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
          (access !== null && !(validBase64(access?.salt, 16) && validBase64(access?.hash, 32))) ||
          !['screen', 'cinema', 'remote', 'gaming'].includes(kind))
        throw new Error('Invalid persisted room or access hash');
      records.set(code, { code, nonce, permanent, access: access && { salt: access.salt, hash: access.hash }, kind });
    }
  }
  return records.values();
}

export function openRoomStore(config, limit) {
  const dir = config.dataDir;
  if (dir) fs.mkdirSync(dir, { recursive: true, mode: 0o700 });
  const file = dir && path.join(dir, 'rooms.json');
  const raw = file && readOptional(file, 1 << 20);
  const records = raw ? decode(raw, limit) : [];
  const key = signingKey(config, Boolean(raw));
  return {
    records,
    token(code, nonce) {
      // null preserves the token of an explicitly registered pre-v2 room.
      const input = nonce === null ? `room|${code}` : `room|${code}|${nonce}`;
      return own.hmacSha256(key, input).toString('base64url');
    },
    save(rooms) {
      const db = { version: 2, rooms: [], temporary: [] };
      for (const { code, nonce, access, permanent, kind } of rooms) {
        (permanent ? db.rooms : db.temporary).push(kind && kind !== 'screen' ? { code, nonce, access, kind } : { code, nonce, access });
      }
      if (!file) {
        if (db.rooms.length) throw new Error('Permanent rooms require DATA_DIR');
        return;
      }
      const tmp = `${file}.${crypto.randomBytes(12).toString('hex')}`;
      writeExclusive(tmp, JSON.stringify(db));
      try { fs.renameSync(tmp, file); } catch (err) {
        fs.unlinkSync(tmp);
        throw err;
      }
      syncDirectory(dir);
    },
  };
}
