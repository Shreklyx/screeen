// The project on this Mac as one source version: what Git knows, what was changed since, and new files Git does not
// ignore – never keys, passwords, Git's own data, or what tools make. The list is the state of one moment: a file that
// changes while the others are read is read again.
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import crypto from 'node:crypto';
import { execFile } from 'node:child_process';
import { foldKey, manifestId, windowsProblem } from '../runner/names.mjs';
import { Refusal } from '../runner/wire.mjs';

const TOOL_DIRS = new Set(['.git', 'node_modules', 'build', 'dist', '.cache', '__pycache__', '.vs', '.idea', '.claude', 'futasok', 'test-results']);
const PRIVATE = [
  [/^\.env(?!\.(example|sample|minta)$)(\..*)?$/i, 'helyi beállítás, jelszavakkal'],
  [/\.(pem|key|p8|p12|pfx|jks|keystore|kdbx|keychain(-db)?|mobileprovision|ppk)$/i, 'kulcs vagy tanúsítvány'],
  [/^(id_(rsa|dsa|ecdsa|ed25519)(_.*)?|known_hosts|authorized_keys|\.netrc|\.npmrc|\.git-credentials)$/i, 'belépési adat'],
  [/^(credentials?|secrets?|service-account)[\w-]*\.(json|ya?ml|txt)$/i, 'belépési adat'],
  [/^(accounts\.json|room-secret|rooms\.json)$/i, 'szerveradat'],
  [/\.(log|dmp|mdmp|core)$/i, 'napló vagy hibakép'],
  [/^\.DS_Store$|^Thumbs\.db$|~$|\.swp$|\.zeylu-tmp$/i, 'rendszer- vagy ideiglenes fájl'],
  [/\.pyc$/i, 'fordítási maradék'],
];
const KEY_INSIDE = /-----BEGIN [A-Z ]*PRIVATE KEY-----\r?\n[A-Za-z0-9+/=\r\n]{40,}/;
const BIG = 256 << 20;

const git = (root, ...args) => new Promise((resolve) => {
  execFile('git', ['-C', root, ...args], { maxBuffer: 256 << 20, encoding: 'buffer', env: { ...process.env, GIT_OPTIONAL_LOCKS: '0' } }, (e, out) => resolve(e ? null : out));
});
const names = (buffer) => buffer.toString('utf8').split('\0').filter(Boolean);

const glob = (pattern) => new RegExp('^' + pattern.split('**').map((p) => p.split('*').map((s) => s.replace(/[.+?^${}()|[\]\\]/g, '\\$&')).join('[^/]*')).join('.*') + '$', 'i');

/** Why this file stays here – or null. */
export function keptHome(p, exclude = []) {
  const parts = p.split('/');
  const dir = parts.slice(0, -1).find((d) => TOOL_DIRS.has(d));
  if (dir) return `eszközök mappája (${dir})`;
  const why = PRIVATE.find(([re]) => re.test(parts.at(-1)));
  if (why) return why[1];
  if (exclude.some((g) => glob(g).test(p))) return 'a projekt beállítása kihagyja';
  return null;
}

async function listed(root) {
  const known = await git(root, 'ls-files', '-z');
  if (known) {
    const fresh = names(await git(root, 'ls-files', '-o', '--exclude-standard', '-z') ?? Buffer.alloc(0));
    const commit = (await git(root, 'rev-parse', 'HEAD'))?.toString().trim() ?? null;
    const branch = (await git(root, 'symbolic-ref', '--short', '-q', 'HEAD'))?.toString().trim() || null;
    const dirty = names(await git(root, 'diff', '--name-only', '-z', 'HEAD') ?? Buffer.alloc(0));
    return { files: [...new Set([...names(known), ...fresh])], fresh: new Set(fresh), base: { commit, branch }, changed: dirty };
  }
  const files = [];
  const walk = (dir, rel) => {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
      const p = rel ? `${rel}/${e.name}` : e.name;
      if (e.isDirectory()) { if (!TOOL_DIRS.has(e.name)) walk(path.join(dir, e.name), p); } else files.push(p);
    }
  };
  walk(root, '');
  return { files, fresh: new Set(), base: { commit: null, branch: null }, changed: [] };
}

function readWhole(file) {
  const bytes = fs.readFileSync(file);
  return { bytes, h: crypto.createHash('sha256').update(bytes).digest('hex') };
}

const mark = (s) => `${s.mtimeMs}/${s.size}/${s.ino}/${s.mode & 0o100}`;

export class Source {
  constructor({ root, exclude = [], cacheFile = null }) {
    Object.assign(this, { root: path.resolve(root), exclude, cacheFile });
    this.cache = new Map();
    if (cacheFile) try { this.cache = new Map(Object.entries(JSON.parse(fs.readFileSync(cacheFile, 'utf8')))); } catch { /* none yet */ }
  }

  /** @returns { manifest, places: hash → file, fresh, excluded, problems, changed } */
  async snapshot() {
    const { files, fresh, base, changed } = await listed(this.root);
    const excluded = [], problems = [], entries = new Map(), marks = new Map();
    const look = (p) => {
      const file = path.join(this.root, p);
      let stat;
      try { stat = fs.lstatSync(file); } catch { entries.delete(p); marks.delete(p); return; } // (deleted: known to Git, not there)
      if (stat.isSymbolicLink()) { excluded.push({ path: p, reason: 'hivatkozás' }); return; }
      if (!stat.isFile()) return;
      if (stat.size > BIG) { excluded.push({ path: p, reason: 'nagyobb 256 MB-nál' }); return; }
      const m = mark(stat);
      let c = this.cache.get(p);
      if (!c || c.m !== m) {
        const { bytes, h } = readWhole(file);
        c = { m, h, s: bytes.length, key: bytes.length < 1 << 20 && KEY_INSIDE.test(bytes.toString('latin1')) };
        this.cache.set(p, c);
      }
      if (c.key) { excluded.push({ path: p, reason: 'privát kulcs van benne' }); entries.delete(p); return; }
      entries.set(p, { p: p.normalize('NFC'), s: c.s, h: c.h, ...(stat.mode & 0o100 ? { x: true } : {}) });
      marks.set(p, m);
    };
    const wanted = [];
    for (const p of files) {
      const why = keptHome(p, this.exclude);
      if (why) excluded.push({ path: p, reason: why });
      else wanted.push(p);
    }
    for (const p of wanted) look(p);
    // all of it at one moment: whatever moved meanwhile is read again, until nothing does
    for (let i = 0; ; i++) {
      const moved = wanted.filter((p) => {
        let now = null;
        try { const s = fs.lstatSync(path.join(this.root, p)); if (s.isFile()) now = mark(s); } catch { /* gone */ }
        return (marks.get(p) ?? null) !== now && !excluded.some((e) => e.path === p);
      });
      if (!moved.length) break;
      if (i >= 8) throw new Refusal('source-moving', `A projekt fájljai folyamatosan változnak (${moved.slice(0, 3).join(', ')}), nem tudok egységes változatot készíteni. Próbáld újra, ha a mentés vagy a fordítás véget ért.`);
      if (i > 1) await new Promise((r) => setTimeout(r, 100 * i));
      for (const p of moved) { this.cache.delete(p); look(p); }
    }
    const list = [...entries.values()].sort((a, b) => (a.p < b.p ? -1 : 1));
    const seen = new Map();
    for (const f of list) {
      const why = windowsProblem(f.p);
      if (why) problems.push({ path: f.p, problem: why });
      const other = seen.get(foldKey(f.p));
      if (other) problems.push({ path: f.p, problem: `a Windows nem különbözteti meg ettől: ${other}` });
      seen.set(foldKey(f.p), f.p);
      if (f.p.length > 180) problems.push({ path: f.p, problem: 'nagyon hosszú útvonal, a fordítóprogramnak gondot okozhat', warning: true });
    }
    if (this.cacheFile) {
      fs.mkdirSync(path.dirname(this.cacheFile), { recursive: true });
      const keep = {};
      for (const p of wanted) if (this.cache.has(p)) keep[p] = this.cache.get(p);
      fs.writeFileSync(`${this.cacheFile}.tmp`, JSON.stringify(keep));
      fs.renameSync(`${this.cacheFile}.tmp`, this.cacheFile);
    }
    const id = manifestId(list);
    const sent = new Set(list.map((f) => f.p));
    const local = changed.filter((p) => sent.has(p) || !fs.existsSync(path.join(this.root, p)));
    const added = [...fresh].filter((p) => entries.has(p));
    const sourceId = `${base.commit?.slice(0, 7) ?? 'nincs-git'}-${id.slice(0, 12)}`;
    const label = `${base.branch ?? 'ág nélkül'} @ ${base.commit?.slice(0, 7) ?? '–'}${local.length || added.length ? ` + ${local.length + added.length} helyi módosítás` : ''}`;
    const places = new Map([...entries].map(([p, f]) => [f.h, path.join(this.root, p)]));
    return { manifest: { version: 1, id, sourceId, label, base, files: list }, places, fresh: added, changed: local, excluded, problems };
  }
}

/** The contents the other side lacks, in messages of a bearable size. Reading checks that they are still the same. */
export async function send(link, project, snapshot, missing, { onProgress = () => {} } = {}) {
  const CHUNK = 1 << 20;
  let items = [], size = 0, sent = 0;
  const total = missing.reduce((n, f) => n + f.s - (f.have ?? 0), 0);
  const flush = async () => {
    if (!items.length) return;
    const r = await link.request('sync.put', { project, items }, { timeoutMs: 120000 });
    items.forEach((item, i) => {
      // (the other side is somewhere else than we think: an earlier piece was lost)
      if (!r.items[i].done && r.items[i].have !== item.o + item.raw) throw new Refusal('line-lost', 'A fájl átvitele megszakadt.');
    });
    sent += size;
    onProgress(sent, total);
    items = [];
    size = 0;
  };
  for (const f of missing) {
    let bytes;
    try { bytes = readWhole(snapshot.places.get(f.h)); } catch { throw new Refusal('source-changed', 'A forrás közben megváltozott.'); }
    if (bytes.h !== f.h) throw new Refusal('source-changed', 'A forrás közben megváltozott.');
    for (let o = f.have ?? 0; o < f.s || (f.s === 0 && o === 0); o += CHUNK) {
      const part = bytes.bytes.subarray(o, o + CHUNK);
      const packed = part.length > 200 ? zlib.deflateRawSync(part, { level: 6 }) : null;
      const z = !!packed && packed.length < part.length * 0.9;
      items.push(Object.defineProperty({ h: f.h, s: f.s, o, d: (z ? packed : part).toString('base64'), ...(z ? { z: true } : {}) }, 'raw', { value: part.length, enumerable: false }));
      size += part.length;
      if (size >= CHUNK || items.length >= 200) await flush();
      if (f.s === 0) break;
    }
  }
  await flush();
  return total;
}
