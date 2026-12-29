// The project's own folder on the test computer. A source version arrives file by file into a store named by content
// (objects/), and only a complete, checked version is written out, in one go, while nothing is being built. Only files
// this wrote are ever changed or removed; what somebody changed by hand on this computer is noticed and never lost.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import zlib from 'node:zlib';
import { Refusal } from './wire.mjs';
import { checkManifest, foldKey, isPlainPath } from './names.mjs';

const HASH = /^[0-9a-f]{64}$/;
// what tools make in the folder: not ours, not looked at
export const LOCAL_DIRS = new Set(['node_modules', '.git', 'build', '.vs', '.cache', '__pycache__']);

export const hashFile = (file) => new Promise((resolve, reject) => {
  const h = crypto.createHash('sha256');
  fs.createReadStream(file, { highWaterMark: 1 << 20 }).on('error', reject).on('data', (d) => h.update(d)).on('end', () => resolve(h.digest('hex')));
});

export function writeJson(file, value, replacer = null) {
  const temp = `${file}.${process.pid}.tmp`;
  fs.writeFileSync(temp, JSON.stringify(value, replacer));
  for (let i = 0; ; i++) {
    // (Windows: somebody may have it open for reading at this very moment)
    try { fs.renameSync(temp, file); return; } catch (e) { if (!BUSY.has(e.code) || i >= 30) throw e; Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 10); }
  }
}

export function readJson(file, otherwise = null) {
  try { return JSON.parse(fs.readFileSync(file, 'utf8')); } catch { return otherwise; }
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const BUSY = new Set(['EBUSY', 'EPERM', 'EACCES', 'ENOTEMPTY']);

/** A virus scanner, an editor or a build that has just ended may hold a file for a moment. */
async function patiently(what, tries = 12) {
  for (let i = 0; ; i++) {
    try { return await what(); } catch (e) {
      if (!BUSY.has(e.code) || i >= tries) throw e;
      await sleep(40 + i * 40);
    }
  }
}

export class Workspace {
  constructor({ dir, project }) {
    Object.assign(this, { dir, project, objects: path.join(dir, 'objects') });
    this.src = path.join(dir, 'src');
    this.stateFile = path.join(dir, 'applied.json');
    this.journal = path.join(dir, 'applying.json');
    fs.mkdirSync(this.src, { recursive: true });
    fs.mkdirSync(path.join(this.objects, 'partial'), { recursive: true });
    this.state = readJson(this.stateFile);
  }

  /** The source version in the folder – null when none is, or when writing one out was cut short. */
  get sourceId() { return this.unfinished ? null : this.state?.sourceId ?? null; }
  get unfinished() { return fs.existsSync(this.journal); }
  build(config) { return path.join(this.dir, 'build', config); }

  #object(hash) { return path.join(this.objects, hash.slice(0, 2), hash); }
  #partial(hash) { return path.join(this.objects, 'partial', hash); }

  /** Part of a file's content. In any order of files, each file's bytes in order; asked again after a broken line. */
  async put({ h, s, o = 0, d, z = false }) {
    if (!HASH.test(h) || !Number.isSafeInteger(s) || s < 0 || !Number.isSafeInteger(o) || o < 0 || typeof d !== 'string') throw new Refusal('bad-request', 'Hibás fájldarab.');
    const whole = this.#object(h);
    if (fs.existsSync(whole)) return { h, have: s, done: true };
    const part = this.#partial(h);
    let have = 0;
    try { have = fs.statSync(part).size; } catch { /* none yet */ }
    if (o > have) return { h, have, done: false }; // (something in between was lost: go on from here)
    let bytes = Buffer.from(d, 'base64');
    if (z) bytes = zlib.inflateRawSync(bytes, { maxOutputLength: 16 << 20 });
    if (o + bytes.length > s) throw new Refusal('bad-request', 'Több adat jött, mint amekkora a fájl.');
    if (o + bytes.length > have) {
      const fd = fs.openSync(part, 'a');
      try { fs.writeSync(fd, bytes, have - o, bytes.length - (have - o)); } finally { fs.closeSync(fd); }
      have = o + bytes.length;
    } else if (s === 0 && !fs.existsSync(part)) fs.writeFileSync(part, '');
    if (have < s) return { h, have, done: false };
    if (await hashFile(part) !== h) {
      fs.rmSync(part, { force: true });
      throw new Refusal('damaged', 'A fájl tartalma útközben megsérült, újra kell küldeni.', { h });
    }
    fs.mkdirSync(path.dirname(whole), { recursive: true });
    await patiently(() => fs.renameSync(part, whole));
    return { h, have: s, done: true };
  }

  /** What the files here look like now against what was written out: somebody may have worked on this computer. */
  async localChanges() {
    const out = [];
    for (const f of this.state?.files ?? []) {
      const file = path.join(this.src, f.p);
      let stat;
      try { stat = fs.lstatSync(file); } catch { out.push({ path: f.p, change: 'deleted' }); continue; }
      if (!stat.isFile()) { out.push({ path: f.p, change: 'replaced' }); continue; }
      if (stat.size === f.s && stat.mtimeMs === f.m) continue;
      const h = await hashFile(file);
      if (h !== f.h) out.push({ path: f.p, change: 'modified', h, size: stat.size });
    }
    return out;
  }

  /** Files in the folder that no sync wrote. They stay as they are. */
  extras(limit = 200) {
    const known = new Set((this.state?.files ?? []).map((f) => foldKey(f.p)));
    const out = [];
    const walk = (dir, rel) => {
      for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        if (out.length >= limit) return;
        const p = rel ? `${rel}/${e.name}` : e.name;
        if (e.isDirectory()) { if (!LOCAL_DIRS.has(e.name)) walk(path.join(dir, e.name), p); } else if (!known.has(foldKey(p))) out.push(p);
      }
    };
    walk(this.src, '');
    return out;
  }

  /** What applying this version would do, and which contents are still missing here. */
  async plan(manifest) {
    try { checkManifest(manifest); } catch (e) { throw new Refusal('bad-manifest', e.message); }
    const old = new Map((this.state?.files ?? []).map((f) => [foldKey(f.p), f]));
    const now = new Set();
    const changes = [];
    const missing = new Map();
    for (const f of manifest.files) {
      const key = foldKey(f.p), was = old.get(key);
      now.add(key);
      if (!was) changes.push({ path: f.p, change: 'added', size: f.s });
      else if (was.p !== f.p) changes.push({ path: f.p, change: was.h === f.h ? 'renamed' : 'modified', from: was.p, size: f.s });
      else if (was.h !== f.h) changes.push({ path: f.p, change: 'modified', size: f.s });
      if (!missing.has(f.h) && !fs.existsSync(this.#object(f.h))) {
        let have = 0;
        try { have = fs.statSync(this.#partial(f.h)).size; } catch { /* nothing of it yet */ }
        missing.set(f.h, { h: f.h, s: f.s, have });
      }
    }
    for (const [key, f] of old) if (!now.has(key)) changes.push({ path: f.p, change: 'deleted', size: f.s });
    // a hand-made change matters where this version would write over it (or bring back what was removed)
    const wanted = new Map(manifest.files.map((f) => [foldKey(f.p), f]));
    const local = (await this.localChanges()).filter((c) => {
      const next = wanted.get(foldKey(c.path));
      return !(c.h && next?.h === c.h) && !(c.change === 'deleted' && !next);
    });
    for (const f of manifest.files) {
      if (old.has(foldKey(f.p))) continue;
      const file = path.join(this.src, f.p);
      let stat = null;
      try { stat = fs.lstatSync(file); } catch { continue; }
      if (!stat.isFile()) local.push({ path: f.p, change: 'replaced' });
      else if (stat.size !== f.s || await hashFile(file) !== f.h) local.push({ path: f.p, change: 'unmanaged', size: stat.size });
    }
    return { current: this.sourceId, unfinished: this.unfinished, sourceId: manifest.sourceId, changes, missing: [...missing.values()], conflicts: local.map(({ h, ...c }) => c) };
  }

  /** No folder on the way may be a link or a junction: it could lead anywhere on this computer. */
  #safeParent(p) {
    let at = this.src;
    const parts = p.split('/').slice(0, -1);
    for (const part of parts) {
      at = path.join(at, part);
      let stat;
      try { stat = fs.lstatSync(at); } catch { fs.mkdirSync(at); continue; }
      if (stat.isSymbolicLink()) throw new Refusal('link', `A célmappában egy hivatkozás van az útban: ${p}`);
      if (!stat.isDirectory()) throw new Refusal('in-the-way', `Egy fájl van a mappa helyén: ${p}`);
    }
    return at;
  }

  async #write(f) {
    const parent = this.#safeParent(f.p);
    const file = path.join(this.src, f.p);
    const temp = path.join(parent, `.${path.basename(f.p).slice(0, 80)}.zeylu-tmp`);
    const from = this.#object(f.h);
    fs.copyFileSync(from, temp);
    try {
      // (a new time of its own: the compiler must see that this one changed, whichever way it did)
      const now = new Date();
      fs.utimesSync(temp, now, now);
      if (process.platform !== 'win32') fs.chmodSync(temp, f.x ? 0o755 : 0o644);
      await patiently(() => fs.renameSync(temp, file));
    } finally { fs.rmSync(temp, { force: true }); }
    if (await hashFile(file) !== f.h) throw new Refusal('damaged', `A kiírt fájl tartalma nem egyezik: ${f.p}`);
    return fs.statSync(file).mtimeMs;
  }

  /** Back to what this file was. One that could not be written at all still is: it is not touched again. */
  async #restore(f) {
    const file = path.join(this.src, f.p);
    try {
      const stat = fs.lstatSync(file);
      if (stat.isFile() && stat.size === f.s && await hashFile(file) === f.h) return stat.mtimeMs;
    } catch { /* gone, or unreadable: written again */ }
    return this.#write(f);
  }

  async #remove(p) {
    const file = path.join(this.src, p);
    try { await patiently(() => fs.unlinkSync(file)); } catch (e) { if (e.code !== 'ENOENT') throw e; }
    // folders that held only our files go with the last one; one with anything else in it stays
    for (let dir = path.dirname(file); dir !== this.src && dir.startsWith(this.src); dir = path.dirname(dir)) {
      try { fs.rmdirSync(dir); } catch { break; }
    }
  }

  /**
   * Writes this version out. `keep(path, file)` gets every hand-made change before it is written over. Whatever goes
   * wrong on the way, the folder is put back to the version it had; a computer that stops meanwhile leaves the journal,
   * and nothing is built from a half-written folder.
   */
  async apply(manifest, { onConflict = 'stop', keep = async () => {}, log = () => {}, stopped = () => false } = {}) {
    const plan = await this.plan(manifest);
    if (plan.missing.length) throw new Refusal('incomplete', `Még ${plan.missing.length} fájl tartalma hiányzik, a forrás nem írható ki.`, { missing: plan.missing.length });
    if (plan.conflicts.length && onConflict !== 'variant') {
      throw new Refusal('conflict', `Ezen a gépen kézzel módosítottak ${plan.conflicts.length} fájlt. Nem írtam felül semmit.`, { conflicts: plan.conflicts });
    }
    for (const c of plan.conflicts) {
      const file = path.join(this.src, c.path);
      if (c.change !== 'deleted') await keep(c.path, file);
      log(`Félretéve külön változatként: ${c.path}`);
    }
    const old = new Map((this.state?.files ?? []).map((f) => [foldKey(f.p), f]));
    const touched = new Set(plan.conflicts.map((c) => foldKey(c.path)));
    const files = [];
    writeJson(this.journal, { to: manifest.sourceId, from: this.state?.sourceId ?? null, at: new Date().toISOString() });
    const undo = [];
    try {
      const now = new Set(manifest.files.map((f) => foldKey(f.p)));
      for (const [key, f] of old) {
        if (now.has(key)) continue;
        undo.push(f);
        await this.#remove(f.p);
        log(`Törölve: ${f.p}`);
      }
      for (const f of manifest.files) {
        if (stopped()) throw new Refusal('cancelled', 'A szinkron megszakítva, a korábbi forrás maradt.');
        const key = foldKey(f.p), was = old.get(key);
        if (was && was.p === f.p && was.h === f.h && !!was.x === !!f.x && !touched.has(key)) { files.push(was); continue; }
        if (was && was.p !== f.p) { undo.push(was); await this.#remove(was.p); } else undo.push(was ?? { p: f.p, gone: true });
        const m = await this.#write(f);
        files.push({ p: f.p, s: f.s, h: f.h, ...(f.x ? { x: true } : {}), m });
        log(`${was ? 'Frissítve' : 'Új'}: ${f.p}`);
      }
    } catch (e) {
      let whole = true;
      for (const f of undo.reverse()) {
        try { if (f.gone) await this.#remove(f.p); else f.m = await this.#restore(f); } catch { whole = false; }
      }
      if (whole) {
        if (this.state) writeJson(this.stateFile, this.state);
        fs.rmSync(this.journal, { force: true });
      }
      if (e instanceof Refusal) throw e;
      if (BUSY.has(e.code)) throw new Refusal('locked', `Egy fájlt más program fog: ${path.relative(this.src, e.dest || e.path || '')}. ${whole ? 'A korábbi forrás maradt.' : 'A mappa félkész, újra kell szinkronizálni.'}`);
      throw e;
    }
    this.state = { sourceId: manifest.sourceId, label: manifest.label ?? null, base: manifest.base ?? null, appliedAt: new Date().toISOString(), files };
    writeJson(this.stateFile, this.state);
    fs.rmSync(this.journal, { force: true });
    this.#remember(manifest);
    return { sourceId: manifest.sourceId, written: plan.changes.filter((c) => c.change !== 'deleted').length, deleted: plan.changes.filter((c) => c.change === 'deleted').length, conflicts: plan.conflicts };
  }

  /** The last few versions' contents stay (a way back); older ones make room. */
  #remember(manifest, keepLast = 8) {
    const dir = path.join(this.dir, 'versions');
    fs.mkdirSync(dir, { recursive: true });
    writeJson(path.join(dir, `${manifest.id}.json`), manifest);
    const list = fs.readdirSync(dir).filter((n) => n.endsWith('.json')).map((n) => ({ n, t: fs.statSync(path.join(dir, n)).mtimeMs })).sort((a, b) => b.t - a.t);
    if (list.length <= keepLast) return;
    for (const { n } of list.slice(keepLast)) fs.rmSync(path.join(dir, n));
    const used = new Set();
    for (const { n } of list.slice(0, keepLast)) for (const f of readJson(path.join(dir, n), { files: [] }).files) used.add(f.h);
    for (const f of this.state.files) used.add(f.h);
    for (const top of fs.readdirSync(this.objects)) {
      if (top.length !== 2) continue;
      for (const h of fs.readdirSync(path.join(this.objects, top))) if (!used.has(h)) fs.rmSync(path.join(this.objects, top, h), { force: true });
    }
  }

  /** The content of one file of the version in the folder, as it was sent (the approvals' comparison needs it). */
  contentOf(hash, limit = 1 << 20) {
    if (!HASH.test(hash)) return null;
    try {
      const file = this.#object(hash);
      return fs.statSync(file).size > limit ? null : fs.readFileSync(file, 'utf8');
    } catch { return null; }
  }

  resolve(p) {
    if (!isPlainPath(p)) throw new Refusal('bad-path', 'Csak a projekt mappáján belüli útvonal adható meg.');
    return path.join(this.src, p);
  }
}
