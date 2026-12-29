import { describe, it } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { execFileSync, spawnSync } from 'node:child_process';
import { lab, approved, finished, refusal, sleep, NOT_HERE } from './devkit-lab.js';

const WINDOWS = process.platform === 'win32';
const read = (...p) => fs.readFileSync(path.join(...p), 'utf8');
const until = async (what, ms = 10000) => { for (const end = Date.now() + ms; ;) { const v = await what(); if (v) return v; if (Date.now() > end) throw new Error('nem történt meg időben'); await sleep(25); } };
const all = async (c, runId) => { const out = []; for (let from = 1; from !== null;) { const p = await c.log_(runId, { from, limit: 1000 }); out.push(...p.lines); from = p.next; } return out; };

describe('devkit runner', { concurrency: 4, skip: NOT_HERE || WINDOWS }, () => {
  it('syncs what is on the disk now, tells an empty change, and keeps a hand-made one', async (t) => {
    const l = await lab(t), c = l.connect();
    const one = await c.sync();
    assert.equal(one.job.state, 'succeeded');
    assert.equal(read(l.src, 'mappa', 'árvíztűrő tükör.txt'), 'kettő\n');
    assert.equal((await c.sync()).unchanged, true);
    fs.rmSync(path.join(l.project, 'a.txt'));
    l.write('Új.txt', 'még nincs elmentve a gitben\r\n');
    l.write('.env', 'TITOK=1');
    const two = await c.sync();
    assert.deepEqual(two.plan.changes.map((x) => `${x.change} ${x.path}`).sort(), ['added Új.txt', 'deleted a.txt']);
    assert.equal(read(l.src, 'Új.txt'), 'még nincs elmentve a gitben\r\n');
    assert.ok(!fs.existsSync(path.join(l.src, 'a.txt')) && !fs.existsSync(path.join(l.src, '.env')));
    // somebody works on the test computer meanwhile
    fs.writeFileSync(path.join(l.src, 'Új.txt'), 'kézi javítás a tesztgépen');
    l.write('Új.txt', 'a Macen is változott');
    const three = await c.sync();
    assert.equal(three.conflict, true);
    assert.equal(read(l.src, 'Új.txt'), 'kézi javítás a tesztgépen');
    const four = await c.sync({ onConflict: 'variant' });
    assert.equal(four.job.state, 'succeeded', four.job.summary);
    assert.equal(read(l.src, 'Új.txt'), 'a Macen is változott');
    const kept = await c.fetch(four.job.runId, 'valtozat-Új.txt');
    assert.equal(read(kept.path), 'kézi javítás a tesztgépen');
  });

  it('sends one moment\'s source although files change while they are sent', async (t) => {
    const big = () => crypto.randomBytes(700000).toString('hex');
    const l = await lab(t, { files: Object.fromEntries(Array.from({ length: 8 }, (_, i) => [`adat${i}.txt`, big()])) }), c = l.connect();
    let changed = 0;
    const r = await c.sync({ onProgress: () => { if (changed < 2) { changed++; l.write('adat7.txt', big()); l.write('együtt.txt', String(changed)); } } });
    assert.equal(r.job.state, 'succeeded');
    assert.equal(changed, 2);
    for (const f of r.snapshot.manifest.files) assert.equal(crypto.createHash('sha256').update(fs.readFileSync(path.join(l.src, f.p))).digest('hex'), f.h);
    assert.equal((await c.sync()).unchanged, true); // (what is there is what is here now)
    assert.equal(read(l.src, 'együtt.txt'), '2');
  });

  it('runs a command only after a person\'s yes to that very command, and tells its exit code', async (t) => {
    const l = await lab(t), c = l.connect();
    await c.sync();
    const asked = await c.start({ kind: 'powershell', params: { command: 'echo árvíztűrő; echo baj >&2; exit 3' } });
    assert.equal(asked.job.state, 'needs_decision');
    assert.equal(asked.job.decision.text, 'echo árvíztűrő; echo baj >&2; exit 3');
    await assert.rejects(c.decide({ runId: asked.job.runId, approve: true, by: 'teszt', token: 'f'.repeat(64) }), refusal('other-question'));
    await c.decide({ runId: asked.job.runId, approve: true, by: 'teszt', token: asked.job.decision.sha256 });
    const done = await finished(c, asked);
    assert.deepEqual([done.state, done.exitCode], ['failed', 3]);
    const lines = await all(c, done.runId);
    assert.ok(lines.some((x) => x.s === 'out' && x.m === 'árvíztűrő') && lines.some((x) => x.s === 'err' && x.m === 'baj'));
    assert.match(read(c.resultDir(done.runId), 'osszefoglalo.md'), /szimuláció/i);
    // a no: nothing ran
    const no = await c.start({ kind: 'cmd', params: { command: 'touch nem-szabad.txt' } });
    await c.decide({ runId: no.job.runId, approve: false, by: 'teszt', token: no.job.decision.sha256 });
    assert.equal((await finished(c, no)).state, 'cancelled');
    assert.ok(!fs.existsSync(path.join(l.src, 'nem-szabad.txt')));
    // a lasting yes is for these very words, here
    const again = { kind: 'cmd', params: { command: 'true' } };
    const first = await c.start(again);
    await c.decide({ runId: first.job.runId, approve: true, always: true, by: 'teszt', token: first.job.decision.sha256 });
    await finished(c, first);
    assert.equal((await finished(c, await c.start(again))).state, 'succeeded');
    assert.equal((await c.start({ kind: 'cmd', params: { command: 'true ' } })).job.state, 'needs_decision');
    assert.equal((await c.start({ kind: 'cmd', params: { command: 'true', cwd: 'mappa' } })).job.state, 'needs_decision');
  });

  it('does the same request once, however often it is asked', async (t) => {
    const l = await lab(t), c = l.connect();
    await c.sync();
    const { machine } = c.config.target({}), key = crypto.randomUUID();
    const ask = () => c.ask(machine, 'job.start', { key, kind: 'cmd', project: 'p', params: { command: 'echo x >> szamlalo.txt; sleep 0.3' } });
    const [a, b] = await Promise.all([ask(), ask()]);
    assert.equal(a.job.runId, b.job.runId);
    await c.decide({ runId: a.job.runId, approve: true, by: 'teszt', token: a.job.decision.sha256 }).catch(() => c.ask(machine, 'job.decide', { runId: a.job.runId, approve: true, by: 'teszt', token: a.job.decision.sha256 }));
    const other = await c.start({ kind: 'cmd', params: { command: 'echo x >> szamlalo.txt; sleep 0.3' } });
    assert.deepEqual([other.reused, other.job.runId], ['same-work', a.job.runId]);
    await c.waitFor(machine, a.job.runId, 10000);
    assert.equal((await ask()).job.state, 'succeeded');
    assert.equal(read(l.src, 'szamlalo.txt'), 'x\n');
  });

  it('stops a run with everything it started; what was finished stays readable', async (t) => {
    const l = await lab(t), c = l.connect();
    await c.sync();
    const r = await approved(c, { command: 'sleep 60 & echo gyerek $!; sleep 60' });
    const child = await until(async () => (await all(c, r.job.runId)).map((x) => x.m.match(/^gyerek (\d+)$/)?.[1]).find(Boolean));
    const at = Date.now();
    const done = await c.cancel(r.job.runId);
    assert.equal(done.state, 'cancelled');
    assert.ok(Date.now() - at < 5000);
    await until(() => { try { process.kill(Number(child), 0); return false; } catch { return true; } });
    assert.ok((await all(c, r.job.runId)).some((x) => x.m === `gyerek ${child}`));
    // over time: ended the same way, and said so
    const slow = await approved(c, { command: 'echo kezd; sleep 30', timeoutMinutes: 0.01 });
    const late = await finished(c, slow);
    assert.equal(late.state, 'timed_out');
    assert.match(late.summary, /Nem fért bele/);
  });

  it('loses nothing and starts nothing twice when the line breaks', async (t) => {
    const l = await lab(t), c = l.connect();
    await c.sync();
    const r = await approved(c, { command: 'for i in 1 2 3 4 5 6 7 8 9 10 11 12; do echo sor $i; sleep 0.1; done' });
    for (let i = 0; i < 3; i++) { await sleep(150); c.links.get(r.machine.id).child?.kill('SIGKILL'); await c.job(r.job.runId); }
    const done = await finished(c, r);
    assert.equal(done.state, 'succeeded');
    assert.deepEqual((await all(c, r.job.runId)).filter((x) => x.s === 'out').map((x) => x.m), Array.from({ length: 12 }, (_, i) => `sor ${i + 1}`));
    assert.equal((await c.list({ kind: 'powershell' })).jobs.length, 1);
  });

  it('knows its runs after the runner itself was killed', async (t) => {
    const l = await lab(t), c = l.connect();
    await c.sync();
    const good = await approved(c, { command: 'echo megvan' });
    await finished(c, good);
    const r = await approved(c, { command: 'echo elkezdte; sleep 20' });
    await until(async () => (await all(c, r.job.runId)).some((x) => x.m === 'elkezdte'));
    process.kill(l.pid(), 'SIGKILL');
    c.close();
    const d = l.connect();
    const { job } = await d.job(r.job.runId);
    assert.equal(job.state, 'cancelled');
    assert.match(job.summary, /újraindult/);
    assert.ok((await all(d, r.job.runId)).some((x) => x.m === 'elkezdte'));
    assert.equal((await d.job(good.job.runId)).job.state, 'succeeded');
    spawnSync('/usr/bin/pkill', ['-f', 'echo elkezdte; sleep 20']); // (killed like that, it could not end what it had started)
  });

  it('keeps up with a long log, page by page', async (t) => {
    const l = await lab(t), c = l.connect();
    await c.sync();
    const r = await approved(c, { command: 'i=0; while [ $i -lt 20000 ]; do echo "sor $i"; i=$((i+1)); done; echo baj: error 7 >&2' });
    const done = await finished(c, r);
    assert.equal(done.state, 'succeeded');
    const lines = (await all(c, r.job.runId)).filter((x) => x.s === 'out');
    assert.equal(lines.length, 20000);
    assert.equal(lines.at(-1).m, 'sor 19999');
    const found = await c.log_(r.job.runId, { contains: 'sor 12345' });
    assert.deepEqual(found.lines.map((x) => x.m), ['sor 12345']);
  });

  it('obeys the switch on the test computer at once', async (t) => {
    const l = await lab(t), c = l.connect();
    await c.sync();
    const r = await approved(c, { command: 'sleep 30' });
    fs.writeFileSync(path.join(l.state, 'desk', 'off'), '');
    const done = await finished(c, r, 6000);
    assert.equal(done.state, 'cancelled');
    await assert.rejects(c.start({ kind: 'cmd', params: { command: 'true' } }), refusal('access-off'));
    await assert.rejects(c.sync(), refusal('access-off'));
    assert.equal((await c.status()).status.access.state, 'off');
    assert.equal((await c.job(r.job.runId)).job.state, 'cancelled'); // (reading back is no work)
    fs.rmSync(path.join(l.state, 'desk', 'off'));
    await until(async () => (await c.status()).status.access.state === 'on');
    const next = await approved(c, { command: 'echo ismét' });
    assert.equal((await finished(c, next)).state, 'succeeded');
    const busy = await approved(c, { command: 'sleep 31' });
    fs.writeFileSync(path.join(l.state, 'desk', 'stop'), '');
    assert.equal((await finished(c, busy, 6000)).state, 'cancelled');
    const shown = JSON.parse(read(l.state, 'desk', 'status.json'));
    assert.ok(shown.clients.length >= 1 && shown.access === 'on');
  });

  it('does only what the owner allowed, for that project, on that computer', async (t) => {
    const l = await lab(t, { allow: { powershell: false } }), c = l.connect();
    await c.sync();
    await assert.rejects(c.start({ kind: 'powershell', params: { command: 'true' } }), refusal('not-allowed'));
    const { machine } = c.config.target({});
    await assert.rejects(c.ask(machine, 'job.start', { key: crypto.randomUUID(), kind: 'cmd', project: 'másik', params: {} }), refusal('no-project'));
    await assert.rejects(c.ask(machine, 'rendszer.torles', {}), refusal('bad-op'));
    for (const cwd of ['../..', '/etc', 'mappa/../../..']) {
      const r = await c.start({ kind: 'cmd', params: { command: 'pwd', cwd } });
      await c.decide({ runId: r.job.runId, approve: true, by: 'teszt', token: r.job.decision.sha256 });
      const done = await finished(c, r);
      assert.equal(done.state, 'failed', cwd);
      assert.match(done.summary, /projekt mappáján belüli/);
    }
    // another computer in the approved one's place gets nothing
    c.config.change((x) => { x.machines[0].id = 'masik-gep-1'; x.projects[0].machines = ['masik-gep-1']; });
    await assert.rejects(l.connect().sync(), refusal('other-machine'));
    c.config.change((x) => { x.enabled = false; });
    await assert.rejects(l.connect().sync(), refusal('off'));
  });
});

const cmake = process.env.CMAKE ?? (() => { try { return execFileSync('/usr/bin/which', ['cmake'], { encoding: 'utf8' }).trim(); } catch { return null; } })();
describe('devkit builds', { concurrency: 3, skip: NOT_HERE || (WINDOWS || !cmake ? 'nincs CMake' : false) }, () => {
  const probe = path.join(import.meta.dirname, '..', 'devkit', 'probe');
  const files = () => Object.fromEntries(fs.readdirSync(probe).map((n) => [n, read(probe, n)]));
  const tools = { cmake, ...(process.env.NINJA ? { ninja: process.env.NINJA } : {}) };
  const yes = async (c, r) => { if (r.job.state === 'needs_decision') await c.decide({ runId: r.job.runId, approve: true, by: 'teszt', token: r.job.decision.sha256 }); return finished(c, r, 90000); };

  it('compiles the source it was sent, and finds the test that fails', async (t) => {
    const l = await lab(t, { files: files(), tools }), c = l.connect();
    const { snapshot } = await c.sync();
    const r = await c.start({ kind: 'check' });
    assert.equal(r.job.state, 'needs_decision'); // (what builds it is new here)
    assert.equal(r.job.decision.kind, 'control');
    const done = await yes(c, r);
    assert.equal(done.state, 'succeeded', done.summary);
    const said = JSON.parse(read((await c.fetch(done.runId, 'proba.json')).path));
    assert.equal(said.source, snapshot.manifest.sourceId);
    const good = await yes(c, await c.start({ kind: 'test', params: { suite: 'quick' } }));
    assert.equal(good.state, 'succeeded', good.summary);
    // a new mark, and a wrong number in it
    l.write('probe_id.h', files()['probe_id.h'].replace(/"zeylu-proba-1"/, '"zeylu-proba-77"'));
    l.write('probe_sum.h', files()['probe_sum.h'].replace('a + b', 'a + b + 1'));
    const changed = await c.sync();
    const early = await yes(c, await c.start({ kind: 'test', params: { suite: 'quick' } }));
    assert.equal(early.state, 'blocked'); // (never with the program of the earlier source)
    const built = await yes(c, await c.start({ kind: 'build' }));
    assert.equal(built.state, 'succeeded', built.summary);
    assert.equal(built.sourceId, changed.snapshot.manifest.sourceId);
    const bad = await yes(c, await c.start({ kind: 'test', params: { suite: 'quick' } }));
    assert.equal(bad.state, 'failed');
    assert.deepEqual(bad.failedTests.map((x) => x.name), ['proba_szamitas']);
    const diff = await c.compare(good.runId, bad.runId);
    assert.deepEqual(diff.tests.newlyFailing, ['natív: proba_szamitas']);
    assert.equal((await c.job(good.runId)).job.stale, true);
  });

  it('does not take an earlier program for this one, and asks when the way of building changed', async (t) => {
    const l = await lab(t, { files: files(), tools }), c = l.connect();
    await c.sync();
    assert.equal((await yes(c, await c.start({ kind: 'build' }))).state, 'succeeded');
    l.write('probe.cpp', `${files()['probe.cpp']}\nint baj = nincs_ilyen;\n`);
    await c.sync();
    const broken = await yes(c, await c.start({ kind: 'build' }));
    assert.equal(broken.state, 'failed');
    assert.equal(broken.firstError.file, 'probe.cpp');
    assert.ok(broken.firstError.line > 10 && /nincs_ilyen/.test(broken.firstError.message));
    assert.equal((await yes(c, await c.start({ kind: 'test' }))).state, 'blocked');
    l.write('probe.cpp', files()['probe.cpp']);
    l.write('CMakeLists.txt', `${files()['CMakeLists.txt']}\n# más\n`);
    await c.sync();
    const asks = await c.start({ kind: 'build' });
    assert.equal(asks.job.state, 'needs_decision');
    assert.deepEqual(asks.job.decision.files.map((f) => `${f.change} ${f.path}`), ['modified CMakeLists.txt']);
    assert.equal((await yes(c, asks)).state, 'succeeded');
  });

  it('follows the saves by itself, and a newer save ends the check of an older one', async (t) => {
    const { Auto } = await import('../devkit/lib/auto.mjs');
    const l = await lab(t, { files: files(), tools }), c = l.connect();
    await c.sync();
    await yes(c, await c.start({ kind: 'build' }));
    const events = [];
    const auto = new Auto(c, { quietMs: 200, onEvent: (e) => events.push(e) });
    t.after(() => auto.stop());
    auto.start('save');
    await until(() => events.some((e) => /^sikeres/.test(e.text)), 60000);
    assert.throws(() => new Auto(l.connect()).start('hibás'), refusal('bad-mode'));
    assert.throws(() => new Auto(l.connect()).start('save'), refusal('watching'));
    l.write('probe_sum.h', files()['probe_sum.h'].replace('a + b', 'a + b + 1'));
    const bad = await until(() => events.find((e) => /^hibás/.test(e.text)), 60000);
    assert.match(bad.text, /proba_szamitas/);
    const before = events.length;
    l.write('probe_id.h', files()['probe_id.h'].replace('zeylu-proba-1', 'zeylu-proba-2'));
    await until(() => events.slice(before).some((e) => /Mentés utáni ellenőrzés/.test(e.text)), 30000);
    l.write('probe_sum.h', files()['probe_sum.h']);
    l.write('probe_id.h', files()['probe_id.h'].replace('zeylu-proba-1', 'zeylu-proba-3'));
    // (the check of the second save may have ended by itself or been ended: what counts is that the last save's is good)
    const { manifest } = await c.source(c.config.target({}).project).snapshot();
    await until(async () => { const [last] = (await c.list({ kind: 'pipeline' })).jobs; return last.over && last.state === 'succeeded' && last.sourceId === manifest.sourceId; }, 60000);
    assert.ok((await c.list({ kind: 'pipeline' })).jobs.every((j) => j.over));
  });
});
