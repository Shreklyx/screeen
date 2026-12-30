import nodeTest from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { decodeText, LineSplitter } from '../devkit/runner/text.mjs';
import { quoteWindows, start } from '../devkit/runner/process.mjs';
import { windowsProblem, isPlainPath, manifestId, checkManifest } from '../devkit/runner/names.mjs';
import { ErrorFinder, readJUnit } from '../devkit/runner/findings.mjs';
import { redact } from '../devkit/runner/redact.mjs';
import { RunLog } from '../devkit/runner/runlog.mjs';
import { Workspace } from '../devkit/runner/workspace.mjs';
import { Source, keptHome } from '../devkit/lib/source.mjs';
import { check, audit } from '../devkit/lib/schema.mjs';
import { compare } from '../devkit/lib/report.mjs';
import { judge, readings, peerArguments } from '../devkit/runner/pair.mjs';
import { NOT_HERE } from './devkit-lab.js';

const test = NOT_HERE ? (name) => nodeTest(name, { skip: NOT_HERE }, () => {}) : nodeTest;

const folder = (t) => { const d = fs.mkdtempSync(path.join(os.tmpdir(), 'zeylu-parts-')); t.after(() => fs.rmSync(d, { recursive: true, force: true })); return d; };
const sha = (b) => crypto.createHash('sha256').update(b).digest('hex');

test('devkit: a Windows program\'s output is read in the code page it was written in', () => {
  const text = 'árvíztűrő tükörfúrógép ÁRVÍZTŰRŐ';
  assert.equal(decodeText(Buffer.from(text)), text);
  // cp852 (the Hungarian console) and windows-1250 (its programs)
  assert.equal(decodeText(Buffer.from([0xa0, 0x72, 0x76, 0xa1, 0x7a, 0x74, 0xfb, 0x72, 0x8b]), { oem: 852, ansi: 1250 }), 'árvíztűrő');
  assert.equal(decodeText(Buffer.from([0xe1, 0x72, 0x76, 0xed, 0x7a, 0x74, 0xfb, 0x72, 0xf5]), { oem: 852, ansi: 1250 }), 'árvíztűrő');
  assert.equal(decodeText(Buffer.concat([Buffer.from([0xff, 0xfe]), Buffer.from(text, 'utf16le')])), text);
  const lines = [];
  const s = new LineSplitter((l) => lines.push(l));
  const bytes = Buffer.from('egy\r\n10%\r55%\r100%\n\u001b[31mpiros\u001b[0m\nűűű');
  for (const b of bytes) s.push(Buffer.from([b])); // (a letter cut in two by the pipe)
  s.end();
  assert.deepEqual(lines, ['egy', '100%', 'piros', 'űűű']);
});

test('devkit: arguments reach a Windows program as they were given', () => {
  assert.equal(quoteWindows('egyszerű'), 'egyszerű');
  assert.equal(quoteWindows('C:\\Program Files\\x'), '"C:\\Program Files\\x"');
  assert.equal(quoteWindows('C:\\a b\\'), '"C:\\a b\\\\"');
  assert.equal(quoteWindows('mond "szia"'), '"mond \\"szia\\""');
  assert.equal(quoteWindows(''), '""');
});

test('devkit: a stopped program takes everything it started with it', { skip: process.platform === 'win32' }, async () => {
  const lines = [];
  const p = start({ file: '/bin/sh', args: ['-c', 'sleep 60 & echo $!; echo kész; wait'], onLine: (s, l) => lines.push(l) });
  while (lines.length < 2) await new Promise((r) => setTimeout(r, 20));
  p.stop('cancelled');
  const r = await p.done;
  assert.equal(r.stopped, 'cancelled');
  // (what it left behind is ended with it; the system clears it away a moment later – on a busy computer a longer one)
  const there = () => { try { return process.kill(Number(lines[0]), 0); } catch (e) { assert.equal(e.code, 'ESRCH'); return false; } };
  for (const end = Date.now() + 3000; there() && Date.now() < end;) await new Promise((r) => setTimeout(r, 20));
  assert.equal(there(), false);
});

test('devkit: names Windows cannot hold, and paths that lead out, are told', () => {
  for (const bad of ['a/con.txt', 'aux', 'x/kérdés?.txt', 'pont.', 'szóköz ', 'a:b', 'LPT1.log']) assert.ok(windowsProblem(bad), bad);
  for (const good of ['árvíztűrő tükör.txt', '.gitignore', 'console.log', 'a/b/c.d.e']) assert.equal(windowsProblem(good), null, good);
  for (const out of ['../x', 'a/../../x', '/etc/passwd', 'C:/x', 'a\\b', 'a//b', './a', '']) assert.equal(isPlainPath(out), false, out);
  const files = [{ p: 'A.txt', s: 0, h: sha('') }, { p: 'a.txt', s: 0, h: sha('') }];
  assert.throws(() => checkManifest({ version: 1, id: manifestId(files), files }), /nem tud megkülönböztetni/);
  assert.throws(() => checkManifest({ version: 1, id: 'más', files: [] }), /nem egyezik/);
});

test('devkit: the first real error of a build is found with its place', () => {
  const first = (src, ...lines) => { const f = new ErrorFinder(src); for (const l of lines) f.see(l); return f.first; };
  assert.deepEqual(first('C:\\ZeyluDev\\src', '  Build started', 'C:\\ZeyluDev\\src\\native\\a.cpp(12,5): error C2065: \'x\': undeclared identifier', 'b.cpp(1): error C1: másik'), { file: 'native/a.cpp', line: 12, column: 5, code: 'C2065', message: '\'x\': undeclared identifier' });
  assert.deepEqual(first('/w', '/w/core/b.cpp:7:3: error: no member named \'y\''), { file: 'core/b.cpp', line: 7, column: 3, code: null, message: 'no member named \'y\'' });
  assert.equal(first('/w', 'main.obj : error LNK2019: unresolved external symbol foo').code, 'LNK2019');
  assert.equal(first('/w', '0 errors, 3 warnings', 'warning: error handling is old'), null);
  const xml = '<testsuite><testcase name="jó" time="0.1" status="run"/><testcase name="rossz &amp; más" status="fail"><failure message="1 &lt; 2"/><system-out>sor\nHIBA: 3</system-out></testcase><testcase name="kihagyott"><skipped/></testcase></testsuite>';
  assert.deepEqual(readJUnit(xml).map((c) => [c.name, c.state]), [['jó', 'passed'], ['rossz & más', 'failed'], ['kihagyott', 'skipped']]);
});

test('devkit: secrets do not get into a log, what is needed stays', () => {
  for (const [line, secret] of [
    ['http://localhost/#abc123.Kx7aaBBccDDeeFFgg~meghivo-token-1', 'Kx7aaBBccDDeeFFgg'], ['--password titok123 --fps 60', 'titok123'], ['TOKEN 0123456789abcdef', '0123456789abcdef'], ['"api_key": "sk-abcdefghijklmnopqrstuv"', 'abcdefghijklmnop'],
    ['Authorization: Bearer abc.def.ghi', 'abc.def.ghi'], ['jelszó=Alma12', 'Alma12'], ['valaki@pelda.hu', 'valaki'], ['pin: 4821', '4821'],
  ]) assert.ok(!redact(line).includes(secret), redact(line));
  for (const line of ['pinned: 5', 'native/core/engine.cpp(12): error C2065', '9ab16c7-09deccc07e81', '100.5 kép/s, 33.25 ms']) assert.equal(redact(line), line);
});

test('devkit: a very long log keeps its beginning and its end, and says what is missing', (t) => {
  const log = new RunLog(folder(t), { limitMB: 8 });
  const text = 'x'.repeat(2000);
  for (let i = 0; i < 12000; i++) log.add({ stream: 'out', text });
  log.add({ stream: 'info', level: 'error', text: 'az utolsó sor' });
  log.close();
  const again = new RunLog(log.dir, { limitMB: 8 });
  assert.equal(again.last, 12001);
  assert.equal(again.read({ from: 1, limit: 1 }).lines[0].n, 1);
  assert.equal(again.tail(1)[0].m, 'az utolsó sor');
  assert.deepEqual(again.read({ level: 'error' }).lines.map((l) => l.n), [12001]);
  let from = 1, gap = null, seen = 0;
  while (from !== null) { const p = again.read({ from, limit: 1000 }); gap ??= p.gap; seen += p.lines.length; from = p.next; }
  assert.ok(gap && gap.from > 1 && gap.to < 12001 && seen === 12001 - (gap.to - gap.from + 1), JSON.stringify(gap));
});

const manifestOf = (files) => { const list = Object.entries(files).map(([p, b]) => ({ p, s: Buffer.byteLength(b), h: sha(b) })).sort((a, b) => (a.p < b.p ? -1 : 1)); const id = manifestId(list); return { version: 1, id, sourceId: `teszt-${id.slice(0, 12)}`, files: list }; };
async function give(w, files) { for (const b of Object.values(files)) await w.put({ h: sha(b), s: Buffer.byteLength(b), d: Buffer.from(b).toString('base64') }); return manifestOf(files); }

test('devkit: a version is written out whole, byte for byte, and only managed files are removed', async (t) => {
  const w = new Workspace({ dir: folder(t), project: { id: 'p' } });
  const binary = Buffer.from([0, 13, 10, 255, 10, 0]).toString('latin1');
  await w.apply(await give(w, { 'a.txt': 'egy\r\nkettő\n', 'mappa/b.txt': 'b', 'régi név.txt': 'átnevezés' }));
  assert.equal(fs.readFileSync(path.join(w.src, 'a.txt'), 'utf8'), 'egy\r\nkettő\n');
  fs.writeFileSync(path.join(w.src, 'mappa', 'idegen.txt'), 'nem a szinkroné');
  const next = await give(w, { 'a.txt': 'egy\r\nkettő\n', 'Új Név.txt': 'átnevezés', 'c.bin': binary });
  assert.deepEqual((await w.plan(next)).changes.map((c) => `${c.change} ${c.path}`).sort(), ['added c.bin', 'added Új Név.txt', 'deleted mappa/b.txt', 'deleted régi név.txt']);
  await w.apply(next);
  assert.deepEqual(fs.readFileSync(path.join(w.src, 'c.bin')), Buffer.from(binary));
  assert.equal(fs.existsSync(path.join(w.src, 'mappa', 'b.txt')), false);
  assert.equal(fs.readFileSync(path.join(w.src, 'mappa', 'idegen.txt'), 'utf8'), 'nem a szinkroné');
  assert.deepEqual(w.extras(), ['mappa/idegen.txt']);
  // only the letters' case changed
  await w.apply(await give(w, { 'A.TXT': 'egy\r\nkettő\n', 'Új Név.txt': 'átnevezés', 'c.bin': binary }));
  assert.ok(fs.readdirSync(w.src).includes('A.TXT'));
});

test('devkit: a hand-made change on the test computer is never written over silently', async (t) => {
  const w = new Workspace({ dir: folder(t), project: { id: 'p' } });
  await w.apply(await give(w, { 'a.txt': 'egy', 'b.txt': 'b' }));
  fs.writeFileSync(path.join(w.src, 'a.txt'), 'kézi munka');
  fs.writeFileSync(path.join(w.src, 'c.txt'), 'kézi új fájl');
  const next = await give(w, { 'a.txt': 'kettő', 'b.txt': 'b', 'c.txt': 'a Macről' });
  await assert.rejects(w.apply(next), (e) => e.code === 'conflict' && e.data.conflicts.length === 2);
  assert.equal(fs.readFileSync(path.join(w.src, 'a.txt'), 'utf8'), 'kézi munka');
  const kept = {};
  await w.apply(next, { onConflict: 'variant', keep: async (p, file) => { kept[p] = fs.readFileSync(file, 'utf8'); } });
  assert.deepEqual(kept, { 'a.txt': 'kézi munka', 'c.txt': 'kézi új fájl' });
  assert.equal(fs.readFileSync(path.join(w.src, 'a.txt'), 'utf8'), 'kettő');
});

test('devkit: a write that cannot be finished leaves the earlier version, a link never leads out', { skip: process.platform === 'win32' || process.getuid?.() === 0 }, async (t) => {
  const dir = folder(t);
  const w = new Workspace({ dir, project: { id: 'p' } });
  const first = { 'a.txt': '1', 'zárt/b.txt': '1' };
  const one = await give(w, first);
  await w.apply(one);
  fs.chmodSync(path.join(w.src, 'zárt'), 0o555); // (nothing can be replaced in there: a locked file)
  await assert.rejects(w.apply(await give(w, { 'a.txt': '2', 'zárt/b.txt': '2' })), (e) => e.code === 'locked');
  fs.chmodSync(path.join(w.src, 'zárt'), 0o755);
  assert.equal(w.sourceId, one.sourceId);
  assert.equal(w.unfinished, false);
  assert.equal(fs.readFileSync(path.join(w.src, 'a.txt'), 'utf8'), '1');
  const outside = path.join(dir, 'kint');
  fs.mkdirSync(outside);
  fs.symlinkSync(outside, path.join(w.src, 'út'));
  await assert.rejects(w.apply(await give(w, { ...first, 'út/x.txt': 'ki' })), (e) => e.code === 'link');
  assert.deepEqual(fs.readdirSync(outside), []);
});

test('devkit: a file comes in pieces, and a damaged one is not kept', async (t) => {
  const w = new Workspace({ dir: folder(t), project: { id: 'p' } });
  const bytes = crypto.randomBytes(5000), h = sha(bytes);
  const piece = (o, n) => w.put({ h, s: 5000, o, d: bytes.subarray(o, o + n).toString('base64') });
  assert.deepEqual(await piece(0, 2000), { h, have: 2000, done: false });
  assert.deepEqual(await piece(4000, 1000), { h, have: 2000, done: false }); // (one in between was lost)
  assert.deepEqual(await piece(1000, 2000), { h, have: 3000, done: false }); // (sent twice in part)
  assert.deepEqual(await piece(3000, 2000), { h, have: 5000, done: true });
  await assert.rejects(w.put({ h: sha('más'), s: 3, d: Buffer.from('xyz').toString('base64') }), (e) => e.code === 'damaged');
});

test('devkit: the source is one moment\'s, without keys, and says what stayed home', async (t) => {
  const root = folder(t);
  const files = { 'a.txt': '1', '.env': 'TITOK=1', '.env.example': 'TITOK=', 'node_modules/x.js': '', 'kulcs.pem': 'x', 'src/jegyzet.txt': `-----BEGIN OPENSSH PRIVATE KEY-----\n${'QUJD'.repeat(20)}\n-----END`, 'accounts.json': '{}', 'futasok/run.json': '{}' };
  for (const [p, b] of Object.entries(files)) { fs.mkdirSync(path.dirname(path.join(root, p)), { recursive: true }); fs.writeFileSync(path.join(root, p), b); }
  const s = await new Source({ root }).snapshot();
  assert.deepEqual(s.manifest.files.map((f) => f.p), ['.env.example', 'a.txt']);
  assert.deepEqual(s.excluded.map((e) => e.path).sort(), ['.env', 'accounts.json', 'kulcs.pem', 'src/jegyzet.txt']);
  const again = await new Source({ root }).snapshot();
  assert.equal(again.manifest.id, s.manifest.id);
  fs.writeFileSync(path.join(root, 'a.txt'), '2');
  assert.notEqual((await new Source({ root }).snapshot()).manifest.id, s.manifest.id);
  assert.equal(keptHome('docs/titkos/terv.md', ['docs/titkos/**']), 'a projekt beállítása kihagyja');
});

test('devkit: schemas are strict in both directions', () => {
  const schema = { type: 'object', properties: { a: { type: 'integer', minimum: 1 }, b: { type: ['string', 'null'], enum: ['x', null] } }, required: ['a'], additionalProperties: false };
  assert.deepEqual(audit(schema), []);
  assert.deepEqual(check(schema, { a: 1, b: null }), []);
  for (const bad of [{}, { a: 0 }, { a: '1' }, { a: 1.5 }, { a: 1, c: 2 }, { a: 1, b: 'y' }, []]) assert.ok(check(schema, bad).length, JSON.stringify(bad));
  assert.ok(audit({ type: 'object', properties: {}, anyOf: [] }).length);
});

const runOf = (over) => ({ machine: { id: 'm' }, kind: 'test', params: {}, state: 'succeeded', sourceId: 's', testCases: [], metrics: {}, ...over });
test('devkit: two runs are compared: what broke, what was mended, what got slower', () => {
  const r = compare(runOf({ testCases: [{ suite: 'n', name: 'a', state: 'passed' }, { suite: 'n', name: 'b', state: 'failed' }], metrics: { késés: { value: 10, unit: 'ms', better: 'lower' }, kép: { value: 60, unit: 'fps', better: 'higher' } } }),
    runOf({ state: 'failed', sourceId: 't', testCases: [{ suite: 'n', name: 'a', state: 'failed' }, { suite: 'n', name: 'b', state: 'passed' }], metrics: { késés: { value: 15, unit: 'ms', better: 'lower' }, kép: { value: 59, unit: 'fps', better: 'higher' } } }));
  assert.deepEqual([r.tests.newlyFailing, r.tests.fixed, r.regressions, r.sameSource, r.comparable], [['n: a'], ['n: b'], ['késés'], false, true]);
  assert.equal(compare(runOf({}), runOf({ machine: { id: 'más' } })).comparable, false);
});

test('devkit: nothing wins within the spread of the measurement, nothing unmeasured is a number', () => {
  const tries = (...ms) => ms.map((latP95) => ({ ok: true, latP95, cipher: 'aegis-128l' }));
  assert.deepEqual([judge([{ name: 'a', tries: tries(10, 12, 11) }, { name: 'b', tries: tries(11, 12, 13) }]).ties, judge([{ name: 'a', tries: tries(10, 11, 10) }, { name: 'b', tries: tries(30, 31, 29) }]).ties], [['b'], []]);
  const broken = judge([{ name: 'a', tries: [...tries(1), { ok: false, latP95: null }] }, { name: 'b', tries: tries(50, 51) }]);
  assert.equal(broken.best, 'b'); // (faster, but not always there)
  const r = readings({ view: { exitCode: 0, result: { hevcFrames: 0 } }, host: { exitCode: 0 } }, { seconds: 5, fps: 60 });
  assert.deepEqual([r.ok, r.latP95, r.lossRaw], [false, null, null]);
  assert.throws(() => peerArguments({ role: 'host', files: {}, route: '; rm' }, {}), /Ismeretlen útvonal/);
});
