// The runs on the test computer: started once however often they are asked for, one at a time where they would get in
// each other's way, written down as they go – so that whoever comes back finds the same run, its log and its result.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { Refusal } from './wire.mjs';
import { RunLog } from './runlog.mjs';
import { ErrorFinder, tally } from './findings.mjs';
import { redact } from './redact.mjs';
import { hashFile, readJson, writeJson } from './workspace.mjs';
import * as program from './process.mjs';

export const STATES = {
  waiting: 'várakozik',
  running: 'fut',
  needs_decision: 'emberi döntést kér',
  succeeded: 'sikeres',
  failed: 'hibás',
  blocked: 'blokkolt',
  cancelled: 'megszakítva',
  timed_out: 'időtúllépés',
};
export const isOver = (state) => !['waiting', 'running', 'needs_decision'].includes(state);
export const RUN_ID = /^run-\d{8}-\d{6}-[0-9a-f]{6}$/;

/** The run ended badly, for a reason we can say. */
export class JobFailure extends Error { constructor(message, exitCode = null) { super(message); this.exitCode = exitCode; } }
/** Something this computer needs for it is not there. */
export class JobBlocked extends Error { constructor(message, missing = []) { super(message); this.missing = missing; } }
class Stopped extends Error { constructor(why) { super(why); this.why = why; } }

const pad = (n, w = 2) => String(n).padStart(w, '0');
function newRunId(d = new Date()) {
  return `run-${d.getFullYear()}${pad(d.getMonth() + 1)}${pad(d.getDate())}-${pad(d.getHours())}${pad(d.getMinutes())}${pad(d.getSeconds())}-${crypto.randomBytes(3).toString('hex')}`;
}
const iso = (t = Date.now()) => new Date(t).toISOString();
// (a sync's list of files is long, and it is written down in the workspace: the run keeps only its name)
const brief = (key, value) => (key === 'manifest' && value?.files ? { ...value, files: undefined, count: value.files.length } : value);

/** What a run may use while it goes. */
class Context {
  constructor(jobs, job, kind) {
    Object.assign(this, { jobs, job, kind, params: job.params, active: new Set(), stopped: null });
    this.workspace = jobs.workspaceOf(job.project);
    this.machine = jobs.machine;
    this.artifacts = path.join(jobs.dirOf(job.runId), 'artifacts');
    this.finder = new ErrorFinder(this.workspace?.src ?? '/');
  }

  get src() { return this.workspace.src; }
  check() { if (this.stopped) throw new Stopped(this.stopped); }

  log(text, { level = 'info', stream = 'info' } = {}) {
    for (const line of String(text).split('\n')) this.jobs.logOf(this.job.runId).add({ stream, level, step: this.current?.name, text: redact(line) });
  }

  /** One part of the run: what was finished before an end is known by these. */
  async step(name, title, work) {
    this.check();
    const step = { name, title, state: 'running', startedAt: iso(), finishedAt: null, exitCode: null };
    this.job.steps.push(step);
    this.current = step;
    this.jobs.changed(this.job);
    this.log(`▸ ${title}`);
    try {
      const value = await work(step);
      this.check();
      step.state = 'succeeded';
      return value;
    } catch (e) {
      step.state = e instanceof Stopped ? (e.why === 'timeout' ? 'timed_out' : 'cancelled') : e instanceof JobBlocked ? 'blocked' : 'failed';
      throw e;
    } finally {
      step.finishedAt = iso();
      this.job.progress = null;
      this.current = null;
      this.jobs.changed(this.job);
    }
  }

  progress(done, of, text = '') {
    this.job.progress = { done, of, percent: of ? Math.min(100, Math.round((done / of) * 100)) : null, text: redact(text).slice(0, 200) };
    this.jobs.changed(this.job, true);
  }

  /** Runs a program; its lines go into the log. A stop or the time limit throws. */
  async exec({ onLine = null, quiet = false, findErrors = true, title = null, ...options }) {
    this.check();
    const shown = title ?? [options.file, ...(options.args ?? []), ...(options.line ? [options.line] : [])].join(' ');
    this.log(`$ ${shown}`);
    const running = program.start({
      pages: this.jobs.pages, helper: this.jobs.helper, env: this.jobs.env, cwd: this.workspace?.src, ...options,
      onLine: (stream, text) => {
        const bad = findErrors && this.finder.see(text);
        if (this.finder.first && !this.job.firstError) this.job.firstError = this.finder.first;
        const n = text.match(/^\[(\d+)\/(\d+)\]/);
        if (n) this.progress(Number(n[1]), Number(n[2]), text.slice(n[0].length).trim());
        if (!quiet && (text || stream === 'err')) this.log(text, { stream, level: bad ? 'error' : /\bwarning\b/i.test(text) ? 'warning' : 'info' });
        onLine?.(text, stream);
      },
    });
    this.active.add(running);
    const r = await running.done;
    this.active.delete(running);
    if (this.current) this.current.exitCode = r.code;
    if (this.stopped) throw new Stopped(this.stopped);
    if (r.error) throw r.error.code === 'ENOENT' ? new JobBlocked(`Ez a program nincs a gépen: ${options.file}`, [path.basename(options.file)]) : new JobFailure(`A program nem indult el: ${r.error.message}`);
    if (r.stopped === 'timeout') throw new JobFailure(`A program nem végzett a megadott időn belül: ${path.basename(options.file)}`);
    this.log(`(kilépési kód: ${r.code ?? r.signal})`);
    return r;
  }

  /** A program that goes on beside the work (a test server, the other half of a pair); it ends with the run. */
  background(options, onLine = () => {}) {
    this.check();
    this.log(`$ ${options.title ?? [options.file, ...(options.args ?? [])].join(' ')} &`);
    const running = program.start({ pages: this.jobs.pages, helper: this.jobs.helper, env: this.jobs.env, cwd: this.workspace?.src, ...options, onLine: (stream, text) => onLine(text, stream) });
    this.active.add(running);
    const done = running.done.then((r) => { this.active.delete(running); return r; });
    return { done, stop: async () => { running.stop('done'); return done; } };
  }

  /** What only the other half of a pair may know (a test room's key): kept in memory, never written down. */
  get secret() { return this.jobs.secrets.get(this.job.runId)?.given ?? {}; }
  tell(what) {
    const s = this.jobs.secrets.get(this.job.runId) ?? {};
    this.jobs.secrets.set(this.job.runId, { ...s, told: { ...s.told, ...what } });
    this.jobs.changed(this.job);
  }

  async must(options, message) {
    const r = await this.exec(options);
    if (r.code !== 0) throw new JobFailure(message, r.code);
    return r;
  }

  /** Keeps a file as the run's evidence. */
  async artifact(file, { name = path.basename(file), kind = 'file' } = {}) {
    const safe = name.replace(/[^\p{L}\p{N}._ +-]/gu, '_').replace(/^\.+/, '_').slice(0, 150);
    fs.mkdirSync(this.artifacts, { recursive: true });
    const to = path.join(this.artifacts, safe);
    if (path.resolve(file) !== to) fs.copyFileSync(file, to);
    const entry = { name: safe, kind, size: fs.statSync(to).size, sha256: await hashFile(to) };
    this.job.artifacts = [...this.job.artifacts.filter((a) => a.name !== safe), entry];
    this.jobs.changed(this.job);
    return entry;
  }

  async artifactText(name, text, kind = 'report') {
    fs.mkdirSync(this.artifacts, { recursive: true });
    const file = path.join(this.artifacts, name);
    fs.writeFileSync(file, text);
    return this.artifact(file, { name, kind });
  }

  /** Test results add up over the run's steps. None at all is no success. */
  tests(cases, suite) {
    const t = tally(cases);
    const all = this.job.tests ?? { total: 0, passed: 0, failed: 0, skipped: 0 };
    for (const k of Object.keys(all)) all[k] += t[k];
    this.job.tests = all;
    this.job.testCases.push(...cases.map((c) => ({ suite, ...c, ...(c.message ? { message: redact(c.message) } : {}) })));
    if (!t.total) throw new JobFailure(`Egyetlen teszt sem futott le (${suite}).`);
    return t;
  }

  metric(name, value, unit, better = null) {
    if (typeof value === 'number' && Number.isFinite(value)) this.job.metrics[name] = { value, unit, ...(better ? { better } : {}) };
  }
}

export class Jobs {
  constructor({ dir, machine, kinds, workspaceOf, limits = {}, pages = {}, helper = null, env = process.env, onChange = () => {} }) {
    Object.assign(this, { dir, machine, kinds, workspaceOf, limits, pages, helper, env, onChange });
    this.runs = new Map();
    this.keys = new Map();
    this.logs = new Map();
    this.contexts = new Map();
    this.waiters = new Map();
    this.secrets = new Map();
    this.closed = false; // the local owner's stop: nothing starts
    fs.mkdirSync(dir, { recursive: true });
    this.#load();
  }

  dirOf(runId) {
    if (!RUN_ID.test(runId)) throw new Refusal('bad-run', 'Ismeretlen futásazonosító.');
    return path.join(this.dir, runId);
  }

  #load() {
    for (const name of fs.readdirSync(this.dir)) {
      if (!RUN_ID.test(name)) continue;
      const job = readJson(path.join(this.dir, name, 'run.json'));
      if (!job) continue;
      if (job.state === 'running' || job.state === 'waiting') {
        // (this program or the computer stopped meanwhile: what was finished stays known, the rest did not happen)
        const was = job.state;
        job.state = 'cancelled';
        job.finishedAt = iso();
        for (const s of job.steps) if (s.state === 'running') Object.assign(s, { state: 'cancelled', finishedAt: job.finishedAt });
        job.summary = was === 'running' ? 'A futtató vagy a gép közben újraindult, a futás félbeszakadt.' : 'A futtató újraindult, mielőtt a futás elkezdődött.';
        writeJson(path.join(this.dir, name, 'run.json'), job);
      }
      this.runs.set(name, job);
      if (job.key) this.keys.set(job.key, name);
    }
  }

  logOf(runId) {
    let log = this.logs.get(runId);
    if (!log) this.logs.set(runId, (log = new RunLog(path.join(this.dirOf(runId), 'log'), { limitMB: this.limits.logMB ?? 48 })));
    return log;
  }

  get(runId) {
    const job = this.runs.get(runId);
    if (!job) throw new Refusal('no-run', `Ezen a gépen nincs ilyen futás: ${String(runId).slice(0, 60)}`);
    return job;
  }

  list({ project = null, kind = null, limit = 20 } = {}) {
    return [...this.runs.values()].filter((j) => (!project || j.project === project) && (!kind || j.kind === kind))
      .sort((a, b) => (a.createdAt < b.createdAt ? 1 : -1)).slice(0, limit);
  }

  active(project = null) { return [...this.runs.values()].filter((j) => !isOver(j.state) && (!project || j.project === project)); }

  changed(job, soft = false) {
    if (soft && Date.now() - (job.savedAt ?? 0) < 1000) return;
    Object.defineProperty(job, 'savedAt', { value: Date.now(), writable: true, enumerable: false, configurable: true });
    writeJson(path.join(this.dirOf(job.runId), 'run.json'), job, brief);
    if (!soft) {
      for (const wake of this.waiters.get(job.runId) ?? []) wake();
      this.waiters.delete(job.runId);
    }
    this.onChange(job);
  }

  /** Waits (a while) until something other than the progress changes. */
  async wait(runId, ms) {
    const job = this.get(runId);
    const end = Date.now() + Math.min(ms, 60000);
    while (!isOver(job.state) && job.state !== 'needs_decision' && Date.now() < end) {
      await new Promise((resolve) => {
        const list = this.waiters.get(runId) ?? [];
        const timer = setTimeout(resolve, end - Date.now());
        list.push(() => { clearTimeout(timer); resolve(); });
        this.waiters.set(runId, list);
      });
    }
    return job;
  }

  /**
   * Starts a run – or gives back the one that this very request (its key) or the same work has already started:
   * a broken line and a second click must not do it twice.
   */
  start({ key, kind, project, params = {}, secret = null, origin = 'manual', by = null }) {
    if (this.closed) throw new Refusal('stopped', 'A tesztgépen leállították a fejlesztői hozzáférést.');
    const k = this.kinds[kind];
    if (!k) throw new Refusal('bad-kind', `Ismeretlen feladat: ${String(kind).slice(0, 40)}`);
    if (typeof key !== 'string' || !/^[\w:.-]{8,120}$/.test(key)) throw new Refusal('bad-key', 'Hibás kérésazonosító.');
    const known = this.keys.get(key);
    if (known) return { job: this.get(known), reused: 'request' };
    const workspace = this.workspaceOf(project);
    const about = JSON.stringify([kind, project, kind === 'sync' ? [params.manifest?.id, params.onConflict] : params, kind === 'sync' ? null : workspace.sourceId]);
    const same = this.active(project).find((j) => j.about === about);
    if (same) { this.keys.set(key, same.runId); return { job: same, reused: 'same-work' }; }
    const job = {
      runId: newRunId(), key, about, kind, title: k.title(params), project, params, origin, by,
      state: 'waiting', createdAt: iso(), startedAt: null, finishedAt: null,
      machine: { id: this.machine.id, name: this.machine.name, kind: this.machine.kind },
      sourceId: kind === 'sync' ? params.manifest?.sourceId ?? null : workspace.sourceId,
      steps: [], progress: null, exitCode: null, tests: null, testCases: [], firstError: null, summary: null,
      metrics: {}, artifacts: [], decision: null, waitsFor: null,
    };
    fs.mkdirSync(this.dirOf(job.runId), { recursive: true });
    this.runs.set(job.runId, job);
    this.keys.set(key, job.runId);
    if (secret) this.secrets.set(job.runId, { given: secret });
    this.#ask(job, k);
    this.changed(job);
    this.#next();
    return { job, reused: null };
  }

  /** A person has to say yes first: to this very command, or to what changed in how the program is built. */
  #ask(job, k) {
    const decision = k.approval?.({ job, params: job.params, workspace: this.workspaceOf(job.project) }) ?? null;
    job.decision = decision ? { ...decision, askedAt: iso(), answer: null } : null;
    job.state = decision ? 'needs_decision' : 'waiting';
    return decision;
  }

  decide(runId, { approve, by, note = null, token }) {
    const job = this.get(runId);
    if (job.state !== 'needs_decision') return job;
    if (token !== job.decision.sha256) throw new Refusal('other-question', 'A jóváhagyás nem erre a parancsra vagy változatra szól.');
    Object.assign(job.decision, { answer: approve ? 'approved' : 'refused', answeredAt: iso(), by: String(by ?? '').slice(0, 60), note });
    if (!approve) {
      this.#end(job, 'cancelled', 'A kérést elutasították, nem futott le semmi.');
      return job;
    }
    this.kinds[job.kind].approved?.({ job, params: job.params, workspace: this.workspaceOf(job.project), decision: job.decision });
    job.state = 'waiting';
    this.changed(job);
    this.#next();
    return job;
  }

  /** Whose turn it is: a sync writes the source, a build reads it and writes its own folder, the desktop is one. */
  #next() {
    if (this.closed) return;
    const all = [...this.runs.values()].sort((a, b) => (a.runId < b.runId ? -1 : 1));
    const busy = all.filter((j) => j.state === 'running');
    const ahead = [];
    for (const job of all) {
      if (job.state !== 'waiting') continue;
      const uses = this.kinds[job.kind].uses;
      const against = [...busy, ...ahead].find((o) => {
        if (o.project !== job.project && !(uses.desk && this.kinds[o.kind].uses.desk)) return false;
        const other = this.kinds[o.kind].uses;
        return (uses.src === 'write' && other.src) || (other.src === 'write' && uses.src) || (uses.build && other.build) || (uses.desk && other.desk) || (uses.command && other.command);
      });
      if (against) {
        ahead.push(job);
        if (job.waitsFor !== against.runId) { job.waitsFor = against.runId; this.changed(job); }
        continue;
      }
      job.waitsFor = null;
      busy.push(job);
      this.#run(job);
    }
  }

  async #run(job) {
    const k = this.kinds[job.kind];
    job.state = 'running';
    job.startedAt = iso();
    if (job.kind !== 'sync') job.sourceId = this.workspaceOf(job.project).sourceId;
    const ctx = new Context(this, job, k);
    this.contexts.set(job.runId, ctx);
    this.changed(job);
    const minutes = Math.min(job.params.timeoutMinutes ?? k.minutes ?? 30, this.limits.jobMinutes ?? 180);
    const timer = setTimeout(() => this.#stop(ctx, 'timeout'), minutes * 60000);
    let state = 'succeeded', summary = null;
    try {
      // (what is built may have changed while the run waited for its turn)
      if (job.decision?.answer !== 'approved' && this.#ask(job, k)) {
        clearTimeout(timer);
        this.contexts.delete(job.runId);
        this.changed(job);
        this.#next();
        return;
      }
      job.state = 'running';
      summary = await k.run(ctx);
      ctx.check();
      job.exitCode ??= 0;
    } catch (e) {
      if (e instanceof Stopped) {
        state = e.why === 'timeout' ? 'timed_out' : 'cancelled';
        const done = job.steps.filter((s) => s.state === 'succeeded').map((s) => s.title);
        summary = (state === 'timed_out' ? `Nem fért bele ${minutes} percbe.` : `Megszakítva${job.cancelledBy ? ` (${job.cancelledBy})` : ''}.`)
          + (done.length ? ` Előtte befejeződött: ${done.join(', ')}.` : ' Előtte egy lépés sem fejeződött be.');
      } else if (e instanceof JobBlocked) {
        state = 'blocked';
        summary = e.message;
        job.missing = e.missing;
      } else {
        state = 'failed';
        job.exitCode = e.exitCode ?? job.exitCode;
        summary = e.message;
        if (!(e instanceof JobFailure) && !(e instanceof Refusal)) ctx.log(e.stack ?? String(e), { level: 'error' });
        if (e.data?.conflicts) job.conflicts = e.data.conflicts;
      }
      ctx.log(summary, { level: 'error' });
    }
    clearTimeout(timer);
    this.contexts.delete(job.runId);
    if (state === 'failed' && job.firstError?.message && !summary.includes(job.firstError.message)) {
      const { file, line, code, message } = job.firstError;
      summary += ` Első hiba: ${file ? `${file}${line ? `:${line}` : ''}: ` : ''}${code ? `${code} ` : ''}${message}`;
    }
    this.#end(job, state, summary);
  }

  #end(job, state, summary) {
    job.state = state;
    job.finishedAt = iso();
    job.progress = null;
    job.summary = summary ? redact(String(summary)).slice(0, 2000) : null;
    this.logOf(job.runId).add({ text: `■ ${STATES[state]}${summary ? ` – ${redact(String(summary))}` : ''}`, level: state === 'succeeded' ? 'info' : 'error' });
    job.logLines = this.logOf(job.runId).last;
    this.logOf(job.runId).close();
    setTimeout(() => this.secrets.delete(job.runId), 60000).unref(); // (whoever leads the pair may still ask for it)
    if (job.params.manifest) job.params = { ...job.params, manifest: brief('manifest', job.params.manifest) };
    this.changed(job);
    this.#prune();
    this.#next();
  }

  #stop(ctx, why) {
    if (ctx.stopped) return;
    ctx.stopped = why;
    for (const p of ctx.active) p.stop(why);
    ctx.onStop?.(why);
  }

  cancel(runId, by = null) {
    const job = this.get(runId);
    if (isOver(job.state)) return job;
    job.cancelledBy = by;
    const ctx = this.contexts.get(runId);
    if (ctx) this.#stop(ctx, 'cancelled');
    else this.#end(job, 'cancelled', `Megszakítva${by ? ` (${by})` : ''}, mielőtt elindult.`);
    return job;
  }

  /** The owner at the test computer (or the end of the access) stops everything at once. */
  stopAll(by) {
    this.closed = true;
    for (const job of this.active()) this.cancel(job.runId, by);
  }
  open() { this.closed = false; this.#next(); }

  /** Old results make room – never one that still goes, and always the last few stay. */
  #prune() {
    const limit = (this.limits.runsGB ?? 10) * (1 << 30);
    const size = (dir) => fs.readdirSync(dir, { withFileTypes: true, recursive: true }).reduce((n, e) => {
      try { return n + (e.isFile() ? fs.statSync(path.join(e.parentPath, e.name)).size : 0); } catch { return n; }
    }, 0);
    const over = [...this.runs.values()].filter((j) => isOver(j.state)).sort((a, b) => (a.finishedAt < b.finishedAt ? 1 : -1));
    let used = 0;
    over.forEach((job, i) => {
      used += size(this.dirOf(job.runId));
      if (i < 10 || (used <= limit && i < 500) || job.pinned) return;
      fs.rmSync(this.dirOf(job.runId), { recursive: true, force: true });
      this.runs.delete(job.runId);
      this.logs.delete(job.runId);
    });
  }
}
