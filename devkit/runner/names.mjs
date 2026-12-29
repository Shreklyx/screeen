// File names on their way from a Mac to Windows: what Windows cannot hold, what it cannot tell apart, and what would
// lead out of the project's folder.
import crypto from 'node:crypto';

const DEVICES = /^(con|prn|aux|nul|conin\$|conout\$|com[0-9¹²³]|lpt[0-9¹²³])(\.|$)/i;

/** Why Windows cannot hold this (project-relative, "/") path – or null. */
export function windowsProblem(p) {
  for (const part of p.split('/')) {
    // eslint-disable-next-line no-control-regex
    const bad = part.match(/[<>:"|?*\\\x00-\x1f]/);
    if (bad) return `a Windows nem enged ilyen jelet a névben: ${JSON.stringify(bad[0])}`;
    if (DEVICES.test(part)) return `a Windows foglalt eszközneve: ${part}`;
    if (/[. ]$/.test(part)) return 'a Windowson a név nem végződhet ponttal vagy szóközzel';
    if (part.length > 255) return 'túl hosszú fájlnév';
  }
  return null;
}

/** A project-relative path that stays in the project, in one spelling only. */
export function isPlainPath(p) {
  return typeof p === 'string' && p.length > 0 && p.length < 1024 && !p.startsWith('/') && !/[\\\0]/.test(p) && !/^[a-z]:/i.test(p)
    && p.split('/').every((part) => part !== '' && part !== '.' && part !== '..');
}

/** Two paths with the same key are one file for Windows (and for the Mac's usual disk). */
export const foldKey = (p) => p.normalize('NFC').toLowerCase();

const HASH = /^[0-9a-f]{64}$/;

/** What a source version is: its files, in one order, with what is in them. The id comes from these alone. */
export function manifestId(files) {
  const h = crypto.createHash('sha256');
  for (const f of [...files].sort((a, b) => (a.p < b.p ? -1 : a.p > b.p ? 1 : 0))) h.update(`${f.p}\0${f.s}\0${f.h}\0${f.x ? 1 : 0}\n`);
  return h.digest('hex');
}

/** @throws a plain sentence when the list is not one we may write out */
export function checkManifest(m) {
  if (!m || m.version !== 1 || !Array.isArray(m.files) || m.files.length > 100000) throw new Error('A forrásjegyzék alakja hibás.');
  const seen = new Map();
  for (const f of m.files) {
    if (!isPlainPath(f.p) || !Number.isSafeInteger(f.s) || f.s < 0 || !HASH.test(f.h)) throw new Error(`Hibás bejegyzés a forrásjegyzékben: ${String(f?.p).slice(0, 200)}`);
    const why = windowsProblem(f.p);
    if (why) throw new Error(`${f.p}: ${why}`);
    const other = seen.get(foldKey(f.p));
    if (other) throw new Error(`Két név, amelyet a Windows nem tud megkülönböztetni: ${other} és ${f.p}`);
    seen.set(foldKey(f.p), f.p);
  }
  for (const f of m.files) {
    // (a file where another path needs a folder)
    const parts = foldKey(f.p).split('/');
    for (let i = 1; i < parts.length; i++) if (seen.has(parts.slice(0, i).join('/'))) throw new Error(`Egy név egyszerre fájl és mappa: ${seen.get(parts.slice(0, i).join('/'))}`);
  }
  if (m.id !== manifestId(m.files)) throw new Error('A forrásjegyzék azonosítója nem egyezik a tartalmával.');
  return m;
}
