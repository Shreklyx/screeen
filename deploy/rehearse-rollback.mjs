// Run in the release root after npm ci. Supply the previous Node release root
// and optionally the candidate native executable. Only private scratch data is used.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { mkdtemp, mkdir, cp, rm, readFile } from 'node:fs/promises';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { randomBytes } from 'node:crypto';
import { setTimeout as delay } from 'node:timers/promises';
import WebSocket from 'ws';

const root = path.dirname(path.dirname(fileURLToPath(import.meta.url)));
const previous = path.resolve(process.argv[2] || root);
const candidate = process.argv[3] && path.resolve(process.argv[3]);
const password = randomBytes(24).toString('hex');
const access = randomBytes(16).toString('hex');
const scratch = await mkdtemp(path.join(tmpdir(), 'screeen-rehearsal-'));

async function serve(release, dataDir, binary, test) {
  const reserve = createServer();
  reserve.listen(0, '127.0.0.1');
  await once(reserve, 'listening');
  const port = reserve.address().port;
  await new Promise(resolve => reserve.close(resolve));
  const child = spawn(binary || process.execPath, binary ? [] : ['server/server.js'], {
    cwd: release, stdio: 'ignore',
    env: { PATH: process.env.PATH, HOST: '127.0.0.1', PORT: String(port), DIRECT_PORT: '0',
      HOST_PASSWORD: password, DATA_DIR: dataDir, PUBLIC_DIR: path.join(release, 'public') }
  });
  const done = once(child, 'close');
  // A missing executable emits "error" before "close". Observe the promise immediately.
  done.catch(() => {});
  try {
    let ready = false;
    for (let tries = 0; tries < 60 && child.exitCode === null; ++tries) {
      try {
        ready = (await fetch('http://127.0.0.1:' + port + '/healthz', { signal: AbortSignal.timeout(500) })).ok;
      } catch { /* listener starting */ }
      if (ready) break;
      await delay(50);
    }
    assert.ok(ready && child.pid && child.exitCode === null, 'stage health check failed');
    await test('ws://127.0.0.1:' + port + '/ws');
  } finally {
    child.kill('SIGTERM');
    const timer = setTimeout(() => child.kill('SIGKILL'), 3000);
    try { await done; } finally { clearTimeout(timer); }
  }
}

async function request(url, message, wanted) {
  const ws = new WebSocket(url);
  try {
    return await new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error('stage signaling timeout')), 3500);
      ws.on('open', () => ws.send(JSON.stringify(message)));
      ws.on('message', raw => {
        const m = JSON.parse(raw);
        if (m.t === wanted) { clearTimeout(timer); resolve(m); }
        else if (m.t === 'error') { clearTimeout(timer); reject(new Error('stage signaling error ' + m.code)); }
      });
      ws.on('error', err => { clearTimeout(timer); reject(err); });
    });
  } finally { ws.terminate(); }
}

try {
  const original = path.join(scratch, 'original');
  const backup = path.join(scratch, 'backup');
  const staged = path.join(scratch, 'candidate');
  const restored = path.join(scratch, 'restored');
  await mkdir(original, { mode: 0o700 });
  let hosted;
  await serve(previous, original, null, async url => {
    hosted = await request(url, { t: 'host', permanent: true, password, access }, 'hosted');
    assert.equal(hosted.permanent, true);
  });
  // Snapshot a stopped, single-writer service. Run candidate and rollback on distinct copies.
  await cp(original, backup, { recursive: true, errorOnExist: true, force: false });
  await cp(backup, staged, { recursive: true });
  const check = async url => {
    const bad = await request(url, { t: 'join', code: hosted.code }, 'error');
    assert.equal(bad.code, 'access');
    const joined = await request(url, { t: 'join', code: hosted.code, access }, 'joined');
    assert.equal(joined.code, hosted.code);
    const resumed = await request(url, { t: 'host', resume: { code: hosted.code, token: hosted.token } }, 'hosted');
    assert.equal(resumed.code, hosted.code);
  };
  await serve(root, staged, candidate, check);
  await cp(backup, restored, { recursive: true });
  for (const file of ['room-secret', 'rooms.json'])
    assert.ok((await readFile(path.join(original, file))).equals(await readFile(path.join(restored, file))), 'restored state mismatch');
  await serve(previous, restored, null, check);
  console.log('Rehearsal passed: health, protected permanent room, token resume, snapshot restore and previous release.');
} finally {
  await rm(scratch, { recursive: true, force: true });
}
