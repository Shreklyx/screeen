// What a build's or a test's output says: the first real error with its place in the source, and how many tests ran.
import path from 'node:path';

const PATTERNS = [
  // MSVC: C:\…\a.cpp(12,5): error C2065: …   (and rc.exe, the MSBuild way with a trailing [project])
  { re: /^\s*(?:\d+>)?(.+?)\((\d+)(?:,(\d+))?\)\s*:\s*(?:fatal\s+)?error\s+([A-Z]+\d+)\s*:\s*(.*?)(?:\s+\[[^\]]+\])?$/i, at: [1, 2, 3, 4, 5] },
  // clang, gcc
  { re: /^(.+?):(\d+):(\d+):\s*(?:fatal\s+)?error:\s*(.*)$/, at: [1, 2, 3, null, 4] },
  // CMake
  { re: /^CMake Error at (.+?):(\d+)\s*\((.*)\):?$/, at: [1, 2, null, null, 3], more: true },
  // linkers
  { re: /^(?:(.+?)\s*:\s*)?(?:fatal\s+)?error\s+(LNK\d+)\s*:\s*(.*)$/i, at: [1, null, null, 2, 3] },
  { re: /^(.*?):?\s*(undefined reference to .*|Undefined symbols for architecture .*)$/, at: [1, null, null, null, 2] },
  // PowerShell: At C:\…\a.ps1:3 char:5 (the message is on the line before)
  { re: /^At (.+?):(\d+) char:(\d+)$/, at: [1, 2, 3, null, null], before: true },
  // Node
  { re: /^(?:file:\/\/)?(\/?.+?\.[cm]?js):(\d+)(?::(\d+))?$/, at: [1, 2, 3, null, null], more: true },
];

/** Watches lines go by and keeps the first real error. */
export class ErrorFinder {
  constructor(src) {
    this.src = src;
    this.first = null;
    this.previous = '';
    this.wantsMore = null;
  }

  /** @returns true when this line is an error */
  see(text) {
    const before = this.previous;
    if (text.trim()) this.previous = text.trim();
    if (this.wantsMore && text.trim()) {
      if (!this.wantsMore.message) this.wantsMore.message = text.trim().slice(0, 600);
      this.wantsMore = null;
    }
    for (const p of PATTERNS) {
      const m = text.match(p.re);
      if (!m) continue;
      const [file, line, column, code, message] = p.at.map((i) => (i === null ? null : m[i] ?? null));
      if (!this.first) {
        this.first = { file: this.#relative(file), line: line ? Number(line) : null, column: column ? Number(column) : null, code,
          message: (p.before ? before : message ?? '').slice(0, 600) };
        if (p.more) { this.first.message = ''; this.wantsMore = this.first; }
      }
      return true;
    }
    return /\b(?:fatal )?error\b[: ]/i.test(text) && !/\b0 errors?\b/i.test(text);
  }

  #relative(file) {
    if (!file) return null;
    const f = file.trim();
    for (const p of [path.posix, path.win32]) {
      const rel = p.relative(this.src, f);
      if (p.isAbsolute(f) && rel && !rel.startsWith('..') && !p.isAbsolute(rel)) return rel.replaceAll('\\', '/');
    }
    return f.replaceAll('\\', '/').slice(-400);
  }
}

const unescapeXml = (s) => s.replace(/&(lt|gt|quot|apos|amp|#\d+|#x[0-9a-f]+);/gi, (all, e) => {
  if (e[0] === '#') return String.fromCodePoint(e[1] === 'x' ? parseInt(e.slice(2), 16) : Number(e.slice(1)));
  return { lt: '<', gt: '>', quot: '"', apos: "'", amp: '&' }[e.toLowerCase()];
});
const attribute = (tag, name) => { const m = tag.match(new RegExp(`\\s${name}="([^"]*)"`)); return m ? unescapeXml(m[1]) : null; };

/** The results file both CTest and Node's test runner write. */
export function readJUnit(xml) {
  const cases = [];
  for (const m of xml.matchAll(/<testcase\b((?:[^>"]|"[^"]*")*?)(\/>|>([\s\S]*?)<\/testcase>)/g)) {
    const tag = m[1], inner = m[3] ?? '';
    const status = attribute(tag, 'status');
    const skipped = /<skipped\b/.test(inner) || status === 'notrun' || status === 'disabled';
    const failed = !skipped && (/<(failure|error)\b/.test(inner) || status === 'fail');
    const about = inner.match(/<failure\b((?:[^>"]|"[^"]*")*)>?([\s\S]*?)(?:<\/failure>|$)/);
    const output = inner.match(/<system-out>([\s\S]*?)<\/system-out>/);
    const text = unescapeXml((output?.[1] || about?.[2] || (about && attribute(about[1], 'message')) || '').replace(/<!\[CDATA\[|\]\]>/g, '')).trim();
    cases.push({ name: attribute(tag, 'name') ?? '?', seconds: Number(attribute(tag, 'time') ?? 0), state: skipped ? 'skipped' : failed ? 'failed' : 'passed',
      ...(failed ? { message: text.split('\n').slice(-12).join('\n').slice(-1500) } : {}) });
  }
  return cases;
}

export function tally(cases) {
  const n = (s) => cases.filter((c) => c.state === s).length;
  return { total: cases.length, passed: n('passed'), failed: n('failed'), skipped: n('skipped') };
}
