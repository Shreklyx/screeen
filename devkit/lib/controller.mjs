// Everything the MCP server, the panel and the command line do goes through here: one way to each approved computer,
// the same source versions, the same runs, the same approvals.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { Config, homeDir, MAC } from './config.mjs';
import { Link, startLocalRunner } from './link.mjs';
import { Source, send } from './source.mjs';
import { compare, markdown, EVIDENCE } from './report.mjs';
import { Refusal } from '../runner/wire.mjs';
import { RUN_ID } from '../runner/jobs.mjs';

const own = 'Zeylu fejlesztői mód';

export class Controller {
  constructor({ home = homeDir(), name = own, log = () => {}, linkOptions = {} } = {}) {
    this.config = new Config(home);
    this.home = home;
    this.name = name;
    this.log = log;
    this.linkOptions = linkOptions;
    this.links = new Map();
    this.sources = new Map();
    this.saved = new Set();
  }

  async link(machine) {
    let link = this.links.get(machine.id);
    if (link && JSON.stringify(link.machine) === JSON.stringify(machine)) return link;
    link?.close();
    link = new Link(machine, { home: this.home, name: this.name, log: this.log, ...this.linkOptions });
    this.links.set(machine.id, link);
    if (machine.link.type === 'local') {
      // (the simulation has nobody to start it)
      try { await link.connect(); } catch (e) { if (e.code !== 'no-runner') throw e; await startLocalRunner(machine.link.state); }
    }
    return link;
  }

  async ask(machine, op, params, options) { return (await this.link(machine)).request(op, params, options); }

  close() { for (const l of this.links.values()) l.close(); this.links.clear(); }

  /* ---- the computer ---- */

  async status({ machine: m, project: p, fresh = false } = {}) {
    const { config, machine, project } = this.config.target({ machine: m, project: p });
    const about = { id: machine.id, name: machine.name, kind: machine.kind, evidence: EVIDENCE[machine.kind], way: machine.link.type === 'ssh' ? 'OpenSSH, rögzített gépkulccsal' : 'helyi, ezen a Macen' };
    let s;
    try { s = await this.ask(machine, 'status', { fresh }, { timeoutMs: 90000, tries: 2 }); } catch (e) {
      if (!(e instanceof Refusal)) throw e;
      return { connected: false, machine: about, project: { id: project.id, name: project.name }, mode: config.mode, problem: { code: e.code, message: e.message } };
    }
    return { connected: true, machine: about, project: { id: project.id, name: project.name }, mode: config.mode, status: s, current: s.projects.find((x) => x.id === project.id) ?? null, problem: null };
  }

  /* ---- the source ---- */

  source(project) {
    const key = JSON.stringify([project.root, project.exclude]);
    let s = this.sources.get(key);
    if (!s) this.sources.set(key, (s = new Source({ root: project.root, exclude: project.exclude ?? [], cacheFile: this.config.path('cache', `${project.id}.json`) })));
    return s;
  }

  async #snapshot(project) {
    if (!fs.existsSync(project.root)) throw new Refusal('no-source', `A projekt mappája nincs meg: ${project.root}`);
    const s = await this.source(project).snapshot();
    if (!s.manifest.files.length) throw new Refusal('empty-source', `A projekt mappája üres: ${project.root}`);
    return s;
  }

  async preview({ machine: m, project: p } = {}) {
    const { machine, project } = this.config.target({ machine: m, project: p });
    const s = await this.#snapshot(project);
    const blocking = s.problems.filter((x) => !x.warning);
    const plan = blocking.length ? null : await this.ask(machine, 'sync.plan', { project: project.id, manifest: s.manifest }, { timeoutMs: 120000 });
    return { machine, project, snapshot: s, plan, problems: s.problems };
  }

  /** The source of this moment, complete and checked, on the test computer. Nothing to change: nothing happens. */
  async sync({ machine: m, project: p, onConflict = 'stop', origin = 'manual', onProgress } = {}) {
    const { machine, project } = this.config.target({ machine: m, project: p });
    const link = await this.link(machine);
    for (let i = 1; ; i++) {
      const s = await this.#snapshot(project);
      const blocking = s.problems.filter((x) => !x.warning);
      if (blocking.length) throw new Refusal('names', `A forrás nem vihető át Windowsra: ${blocking.slice(0, 5).map((x) => `${x.path} – ${x.problem}`).join('; ')}`, { problems: blocking });
      try {
        const plan = await link.request('sync.plan', { project: project.id, manifest: s.manifest }, { timeoutMs: 120000 });
        if (plan.conflicts.length && onConflict === 'stop') return { machine, project, snapshot: s, plan, job: null, conflict: true };
        if (plan.current === s.manifest.sourceId && !plan.conflicts.length && !plan.changes.length) return { machine, project, snapshot: s, plan, job: null, unchanged: true };
        const bytes = await send(link, project.id, s, plan.missing, { onProgress });
        const { job } = await link.request('job.start', { key: crypto.randomUUID(), kind: 'sync', project: project.id, origin, params: { manifest: s.manifest, onConflict } });
        const done = await this.waitFor(machine, job.runId, 120000);
        return { machine, project, snapshot: s, plan, job: done, bytes };
      } catch (e) {
        // (edited while it was being read or sent: once more, from what it is now)
        if (!['source-changed', 'line-lost', 'damaged'].includes(e.code) || i >= 4) throw e;
        this.log(`szinkron újra: ${e.message}`);
      }
    }
  }

  /* ---- runs ---- */

  /** Starts a run; a command that was approved for good goes on by itself, anything else waits for a person. */
  async start({ machine: m, project: p, kind, params = {}, origin = 'manual' }) {
    const { machine, project } = this.config.target({ machine: m, project: p });
    const { job, reused } = await this.ask(machine, 'job.start', { key: crypto.randomUUID(), kind, project: project.id, params, origin });
    this.#note(machine, project, job);
    if (job.state === 'needs_decision') {
      const d = job.decision;
      const known = d.kind === 'command' ? this.config.approved(machine.id, project.id, d.sha256) : this.config.approvedControls(project.id, d.state);
      if (known) return { machine, project, reused, job: await this.decide({ runId: job.runId, approve: true, by: `korábbi jóváhagyás (${known.approvedAt.slice(0, 10)})`, token: d.sha256 }) };
    }
    return { machine, project, job, reused };
  }

  /** The same source, built on both computers, then a run led from this Mac (`kind`: bench, session). */
  async pair({ machine: m, project: p, kind, params = {}, onStep = () => {} }) {
    const { machine, project } = this.config.target({ machine: m, project: p });
    if (this.config.macPolicy()) await this.#restart(this.config.mac());
    for (const id of [machine.id, MAC]) {
      onStep(id === MAC ? 'forrás ezen a Macen' : `forrás itt: ${machine.name}`);
      const s = await this.sync({ machine: id, project: project.id });
      if (s.conflict) throw new Refusal('conflict', `Kézzel módosított fájlok vannak itt: ${s.machine.name}. Előbb szinkronizálj (source_sync).`);
    }
    return this.start({ machine: MAC, project: project.id, kind, params: { ...params, peer: machine.id } });
  }

  // (a local runner reads its policy when it starts)
  async #restart(machine) {
    const link = this.links.get(machine.id);
    this.links.delete(machine.id);
    try { await (link ?? new Link(machine, { home: this.home })).request('stop.runner', {}, { tries: 1, timeoutMs: 8000 }); } catch { /* it was not running */ }
    link?.close();
    await new Promise((r) => setTimeout(r, 400));
  }

  /** A person's answer. `always`: this very command, on this computer, for this project need not be asked again. */
  async decide({ runId, approve, by, note = null, token, always = false }) {
    const { machine, project } = this.where(runId);
    const { job } = await this.ask(machine, 'job.decide', { runId, approve, by, note, token });
    if (approve && job.decision.kind === 'control') this.config.rememberControls({ project: project.id, state: job.decision.state, by });
    if (approve && always && job.decision.kind === 'command') this.config.remember({ machine: machine.id, project: project.id, sha256: token, shell: job.decision.shell, text: job.decision.text, cwd: job.decision.cwd, by });
    return job;
  }

  // which computer a run belongs to: kept on this Mac, so that an id alone is enough later
  #note(machine, project, job) {
    const file = this.config.path('runs.json');
    let known = {};
    try { known = JSON.parse(fs.readFileSync(file, 'utf8')); } catch { /* the first one */ }
    known[job.runId] = [machine.id, project.id];
    const keep = Object.fromEntries(Object.entries(known).sort(([a], [b]) => (a < b ? 1 : -1)).slice(0, 2000));
    fs.writeFileSync(`${file}.tmp`, JSON.stringify(keep));
    fs.renameSync(`${file}.tmp`, file);
  }

  where(runId) {
    if (!RUN_ID.test(runId ?? '')) throw new Refusal('bad-run', 'Hibás futásazonosító. Így néz ki: run-20261229-153000-a1b2c3');
    let known = {};
    try { known = JSON.parse(fs.readFileSync(this.config.path('runs.json'), 'utf8')); } catch { /* none */ }
    const [machine, project] = known[runId] ?? [];
    return this.config.target({ machine, project });
  }

  async job(runId, { waitMs = 0, full = false } = {}) {
    const { machine, project } = this.where(runId);
    const r = await this.ask(machine, 'job.status', { runId, waitMs, full }, { timeoutMs: 30000 + waitMs });
    this.#note(machine, project, r.job);
    if (r.job.over) await this.#keep(machine, r.job);
    return { ...r, machine, project };
  }

  async waitFor(machine, runId, ms) {
    const end = Date.now() + ms;
    for (;;) {
      const { job } = await this.ask(machine, 'job.status', { runId, waitMs: Math.max(0, Math.min(20000, end - Date.now())) });
      if (job.over || job.state === 'needs_decision' || Date.now() >= end) {
        this.#note(machine, { id: job.project }, job);
        if (job.over) await this.#keep(machine, job);
        return job;
      }
    }
  }

  async list({ machine: m, project: p, kind = null, limit = 20 } = {}) {
    const { machine, project } = this.config.target({ machine: m, project: p });
    const { jobs } = await this.ask(machine, 'job.list', { project: project.id, kind, limit });
    return { machine, project, jobs };
  }

  async log_(runId, query) { return this.ask(this.where(runId).machine, 'job.log', { runId, ...query }); }

  async cancel(runId, by = 'a Macről') {
    const { machine } = this.where(runId);
    const { job } = await this.ask(machine, 'job.cancel', { runId, by });
    if (job.over) await this.#keep(machine, job);
    return job;
  }

  async stopAll({ machine: m, project: p } = {}) { return this.ask(this.config.target({ machine: m, project: p }).machine, 'stop.all', {}); }

  /* ---- results on this Mac ---- */

  resultDir(runId) { return this.config.path('futasok', runId); }

  async #keep(machine, job) {
    if (this.saved.has(job.runId)) return;
    const { job: whole } = await this.ask(machine, 'job.status', { runId: job.runId, full: true });
    const dir = this.resultDir(job.runId);
    fs.mkdirSync(dir, { recursive: true });
    fs.writeFileSync(path.join(dir, 'eredmeny.json'), JSON.stringify(whole, null, 2) + '\n');
    fs.writeFileSync(path.join(dir, 'osszefoglalo.md'), markdown(whole));
    const lines = [];
    for (let from = 1; from !== null && lines.length < 200000;) {
      const page = await this.ask(machine, 'job.log', { runId: job.runId, from, limit: 1000 });
      if (page.gap) lines.push(`… a ${page.gap.from}–${page.gap.to}. sor a méretkorlát miatt nincs meg …`);
      for (const l of page.lines) lines.push(`${new Date(l.t).toISOString()} ${String(l.n).padStart(6)} ${(l.s === 'err' ? 'HIBAKIM' : l.s === 'out' ? 'KIMENET' : 'FUTTATÓ')} ${l.m}`);
      from = page.next;
    }
    fs.writeFileSync(path.join(dir, 'naplo.txt'), lines.join('\n') + '\n');
    this.saved.add(job.runId);
  }

  /** One result file of a run, brought here and checked. */
  async fetch(runId, name, { onProgress = () => {} } = {}) {
    const { machine } = this.where(runId);
    const dir = path.join(this.resultDir(runId), 'fajlok');
    fs.mkdirSync(dir, { recursive: true });
    if (name !== path.basename(name) || name.startsWith('.')) throw new Refusal('bad-path', 'Hibás fájlnév.');
    const file = path.join(dir, name), part = `${file}.part`;
    const { artifacts } = await this.ask(machine, 'artifact.list', { runId });
    const about = artifacts.find((a) => a.name === name);
    if (!about) throw new Refusal('no-artifact', `Ennél a futásnál nincs ilyen eredményfájl. Ami van: ${artifacts.map((a) => a.name).join(', ') || 'semmi'}.`);
    const hash = (f) => crypto.createHash('sha256').update(fs.readFileSync(f)).digest('hex');
    if (fs.existsSync(file) && hash(file) === about.sha256) return { ...about, path: file };
    let have = fs.existsSync(part) ? fs.statSync(part).size : 0;
    if (have > about.size) have = 0;
    const fd = fs.openSync(part, have ? 'r+' : 'w');
    try {
      while (have < about.size) {
        const r = await this.ask(machine, 'artifact.read', { runId, name, offset: have, length: 2 << 20 }, { timeoutMs: 120000 });
        const bytes = Buffer.from(r.data, 'base64');
        if (!bytes.length) break;
        fs.writeSync(fd, bytes, 0, bytes.length, have);
        have += bytes.length;
        onProgress(have, about.size);
      }
      fs.ftruncateSync(fd, have);
    } finally { fs.closeSync(fd); }
    if (hash(part) !== about.sha256) { fs.rmSync(part, { force: true }); throw new Refusal('damaged', 'A letöltött fájl ellenőrzőösszege nem egyezik, nem tartottam meg.'); }
    fs.renameSync(part, file);
    return { ...about, path: file };
  }

  async result(runId) {
    try { return JSON.parse(fs.readFileSync(path.join(this.resultDir(runId), 'eredmeny.json'), 'utf8')); } catch { /* not kept here yet */ }
    const { machine } = this.where(runId);
    const { job } = await this.ask(machine, 'job.status', { runId, full: true });
    return job;
  }

  async compare(before, after, options) {
    const [a, b] = await Promise.all([this.result(before), this.result(after)]);
    for (const j of [a, b]) if (!j.over) throw new Refusal('not-over', `Ez a futás még nem ért véget: ${j.runId}`);
    return { before: a, after: b, ...compare(a, b, options) };
  }
}
