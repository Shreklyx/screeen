// The runner on the test computer: answers what an approved Mac asks through the owner's SSH connection. It listens on
// a pipe of this computer only, does only what the owner's policy.json allows, and stops when the owner says so.
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { Decoder, encode, PROTOCOL, Refusal } from './wire.mjs';
import { Jobs, STATES, isOver } from './jobs.mjs';
import { KINDS, controlState, CONFIGS } from './tasks.mjs';
import { Workspace, hashFile, readJson, writeJson } from './workspace.mjs';
import { probe, freeSpace, desktop } from './probe.mjs';
import { redact } from './redact.mjs';
import { pairKinds } from './pair.mjs';

export const VERSION = '1.0.0';
const MACHINE_KINDS = ['physical', 'virtual', 'simulation'];
// what each task needs of the owner's switches
const NEEDS = { sync: 'sync', check: 'build', configure: 'build', build: 'build', test: 'test', pipeline: 'test', powershell: 'powershell', cmd: 'cmd', gpu: 'desktop', audio: 'desktop', hid: 'test', peer: 'test', bench: 'test', session: 'test' };
// (a pair is led from the Mac: its half needs the way to the other computer, which only the Mac has)
const ALL_KINDS = { ...KINDS, ...pairKinds(() => import('../lib/controller.mjs')) };

/** What the owner allows. On the test computer the file is where only an administrator can change it, not in `state`. */
export function readPolicy(state, file = null) {
  const p = readJson(file ?? path.join(state, 'policy.json'));
  if (!p || p.version !== 1 || !/^[\w-]{4,60}$/.test(p.machineId ?? '') || !MACHINE_KINDS.includes(p.kind)) throw new Error('A policy.json hiányzik vagy hibás.');
  return { allow: {}, projects: [], limits: {}, tools: {}, ...p };
}

export class Service {
  constructor({ state, policy = null, log = () => {} }) {
    this.state = state;
    this.log = log;
    this.policy = readPolicy(state, policy);
    this.machine = { id: this.policy.machineId, name: this.policy.machineName, kind: this.policy.kind };
    this.workspaces = new Map(this.policy.projects.map((project) => [project.id, new Workspace({ dir: path.join(state, 'work', project.id), project })]));
    fs.mkdirSync(path.join(state, 'desk'), { recursive: true });
    this.clients = new Set();
    this.started = new Date().toISOString();
    this.jobs = new Jobs({ dir: path.join(state, 'runs'), machine: this.machine, kinds: ALL_KINDS, limits: this.policy.limits, workspaceOf: (id) => this.workspace(id),
      env: cleanEnvironment(), helper: this.policy.helper && fs.existsSync(this.policy.helper) ? this.policy.helper : null, onChange: () => this.#publish() });
    Object.assign(this.jobs, { tools: this.policy.tools, interpreters: this.policy.interpreters, policy: this.policy, stateDir: state });
    this.#watchOwner();
    this.#publish();
  }

  workspace(id) {
    const w = this.workspaces.get(id);
    if (!w) throw new Refusal('no-project', `Ez a gép nem kapott engedélyt erre a projektre: ${String(id).slice(0, 60)}`);
    return w;
  }

  /** On, or why not. The owner's switch is a file on this computer: no question about who may use it. */
  access() {
    if (fs.existsSync(path.join(this.state, 'desk', 'off'))) return { state: 'off', text: 'A tesztgépen kikapcsolták a fejlesztői hozzáférést.' };
    if (this.policy.until && Date.now() > Date.parse(this.policy.until)) return { state: 'expired', text: `A fejlesztői hozzáférés lejárt (${this.policy.until}).` };
    return { state: 'on', text: 'A fejlesztői hozzáférés be van kapcsolva.', until: this.policy.until ?? null };
  }

  #watchOwner() {
    this.was = this.access().state;
    if (this.was !== 'on') this.jobs.stopAll('a tesztgépen kikapcsolva');
    this.timer = setInterval(() => {
      const stop = path.join(this.state, 'desk', 'stop');
      if (fs.existsSync(stop)) {
        // "stop everything now": the running work ends, the access stays as it is
        fs.rmSync(stop, { force: true });
        for (const job of this.jobs.active()) this.jobs.cancel(job.runId, 'leállítva a tesztgépen');
        this.log('a tulajdonos leállította a futó feladatokat');
      }
      this.#switched();
    }, 400);
  }

  /** The switch as it is this moment, and what follows from it. */
  #switched() {
    const access = this.access();
    if (access.state === this.was) return access;
    this.was = access.state;
    if (access.state === 'on') this.jobs.open();
    else this.jobs.stopAll('a tesztgépen kikapcsolva');
    this.log(`hozzáférés: ${access.state}`);
    this.#publish();
    return access;
  }

  /** What the owner's window on this computer shows: who is connected and what runs. */
  #publish() {
    if (!this.jobs) return;
    try {
      writeJson(path.join(this.state, 'desk', 'status.json'), { at: new Date().toISOString(), version: VERSION, access: this.access().state,
        clients: [...this.clients].map((c) => ({ name: c.name, since: c.since })), running: this.jobs.active().map((j) => ({ runId: j.runId, title: j.title, state: j.state, since: j.startedAt ?? j.createdAt })) });
    } catch { /* shown a moment later */ }
  }

  close() {
    clearInterval(this.timer);
    for (const job of this.jobs.active()) this.jobs.cancel(job.runId, 'a futtató leáll');
  }

  /** One authenticated connection. */
  attach(socket, { name = 'ismeretlen' } = {}) {
    const client = { name, since: new Date().toISOString() };
    this.clients.add(client);
    this.#publish();
    const decoder = new Decoder();
    const send = (m) => { if (!socket.destroyed) socket.write(encode(m)); };
    socket.on('data', (chunk) => {
      let list;
      try { list = decoder.push(chunk); } catch { socket.destroy(); return; }
      for (const m of list) this.#answer(m, client).then((result) => send({ id: m.id, ok: true, result }), (e) => {
        const known = e instanceof Refusal;
        if (!known) this.log(`${m.op}: ${redact(e.stack ?? String(e))}`);
        send({ id: m.id, ok: false, error: { code: known ? e.code : 'internal', message: known ? e.message : `A tesztgépen hiba történt: ${redact(e.message)}`, ...(known && e.data ? { data: e.data } : {}) } });
      });
    });
    const gone = () => { if (this.clients.delete(client)) this.#publish(); };
    socket.on('close', gone).on('error', gone);
  }

  async #answer(m, client) {
    const op = OPS[m.op];
    if (!op) throw new Refusal('bad-op', 'Ismeretlen kérés. A Mac és a tesztgép fejlesztői összetevője eltérő verziójú lehet.');
    const access = this.#switched();
    // (what already happened can be read back; nothing new starts)
    if (access.state !== 'on' && !op.reads) throw new Refusal('access-off', access.text);
    return op.run.call(this, m.params ?? {}, client);
  }

  allowed(what) {
    if (this.policy.allow[what] !== true) throw new Refusal('not-allowed', `Ezt a tesztgép tulajdonosa nem engedélyezte: ${what}.`, { permission: what });
  }
}

function cleanEnvironment() {
  const env = {};
  for (const [k, v] of Object.entries(process.env)) if (!/token|secret|password|passwd|api_?key|^ssh_|^claude|^anthropic|^aws_|^github_|^npm_config_.*auth/i.test(k)) env[k] = v;
  return env;
}

/** A run as it is told: without what only this program needs. */
function told(job, workspace, { full = false } = {}) {
  const { key, about, params, testCases = [], decision, ...rest } = job;
  const { manifest, ...shown } = params;
  return {
    ...rest, stateText: STATES[job.state], over: isOver(job.state), params: shown,
    durationMs: job.startedAt ? Date.parse(job.finishedAt ?? new Date().toISOString()) - Date.parse(job.startedAt) : 0,
    stale: !!workspace && job.kind !== 'sync' && !!job.sourceId && workspace.sourceId !== job.sourceId,
    decision, failedTests: testCases.filter((c) => c.state === 'failed').slice(0, 30), ...(full ? { testCases } : {}),
  };
}

const OPS = {
  hello: {
    reads: true,
    run(p, client) {
      if (p.protocol !== PROTOCOL) throw new Refusal('protocol', `Eltérő fejlesztői összetevő: a Mac ${p.protocol}., ez a gép ${PROTOCOL}. változatú kapcsolatot beszél. Frissítsd a régebbit.`);
      client.name = String(p.name ?? '').replace(/[^\p{L}\p{N} ._-]/gu, '').slice(0, 60) || 'Mac';
      this.log(`kapcsolat: ${client.name}`);
      return { protocol: PROTOCOL, runner: VERSION, machine: this.machine, access: this.access(), allow: this.policy.allow, projects: this.policy.projects.map(({ id, name }) => ({ id, name })) };
    },
  },
  status: {
    reads: true,
    async run({ fresh = false }) {
      const p = await probe({ tools: this.policy.tools, fresh });
      this.jobs.pages = p.system.codePages;
      return {
        runner: VERSION, startedAt: this.started, machine: this.machine, access: this.access(), allow: this.policy.allow, environment: p, desktop: desktop(this.state),
        disk: freeSpace(this.state), clients: [...this.clients].map((c) => c.name),
        projects: [...this.workspaces.values()].map((w) => ({ id: w.project.id, name: w.project.name, sourceId: w.sourceId, label: w.state?.label ?? null, syncedAt: w.state?.appliedAt ?? null, unfinished: w.unfinished,
          builds: CONFIGS.flatMap((config) => ['', 'probe-'].map((part) => ({ config, part, stamp: readJson(path.join(w.build(part + config), 'zeylu-stamp.json')) }))).filter((b) => b.stamp)
            .map(({ config, part, stamp }) => ({ config, probe: !!part, sourceId: stamp.sourceId, runId: stamp.runId, finishedAt: stamp.finishedAt, compiler: stamp.compiler, current: stamp.sourceId === w.sourceId })) })),
        running: this.jobs.active().map((j) => ({ runId: j.runId, title: j.title, state: j.state, stateText: STATES[j.state], project: j.project })),
      };
    },
  },
  'sync.plan': {
    async run({ project, manifest }) {
      this.allowed('sync');
      const w = this.workspace(project);
      return { ...await w.plan(manifest), extras: w.extras(50) };
    },
  },
  'sync.put': {
    async run({ project, items }) {
      this.allowed('sync');
      const w = this.workspace(project);
      if (!Array.isArray(items) || items.length > 2000) throw new Refusal('bad-request', 'Hibás fájldarabok.');
      const space = freeSpace(this.state);
      if (space && space.freeGB < (this.policy.limits.freeGB ?? 2)) throw new Refusal('disk-full', `A tesztgépen már csak ${space.freeGB} GB szabad hely van.`);
      const out = [];
      for (const item of items) out.push(await w.put(item));
      return { items: out };
    },
  },
  'job.start': {
    async run({ key, kind, project, params = {}, secret = null, origin }, client) {
      if (NEEDS[kind]) this.allowed(NEEDS[kind]);
      this.workspace(project);
      const { job, reused } = this.jobs.start({ key, kind, project, params, secret, origin: origin === 'auto' ? 'auto' : 'manual', by: client.name });
      return { job: told(job, this.workspace(project)), reused };
    },
  },
  'job.status': {
    reads: true,
    async run({ runId, waitMs = 0, full = false }) {
      const job = waitMs > 0 ? await this.jobs.wait(runId, waitMs) : this.jobs.get(runId);
      const log = this.jobs.logOf(runId);
      return { job: told(job, this.workspaces.get(job.project), { full }), lastLine: log.last, tail: log.tail(6).map((l) => l.m) };
    },
  },
  // what the other half of a pair told (a test room's key, its numbers): once, to whoever leads the pair
  'job.private': {
    reads: true,
    async run({ runId, waitMs = 0 }) {
      const job = this.jobs.get(runId);
      const told = () => this.jobs.secrets.get(runId)?.told ?? null;
      const before = JSON.stringify(told());
      for (const end = Date.now() + Math.min(waitMs, 5000); Date.now() < end && !isOver(job.state) && JSON.stringify(told()) === before;) await new Promise((r) => setTimeout(r, 50));
      return { told: told(), over: isOver(job.state), summary: job.summary };
    },
  },
  'job.list': { reads: true, run({ project = null, kind = null, limit = 20 }) { return { jobs: this.jobs.list({ project, kind, limit: Math.min(limit, 100) }).map((j) => told(j, this.workspaces.get(j.project))) }; } },
  'job.log': { reads: true, run({ runId, ...query }) { this.jobs.get(runId); return this.jobs.logOf(runId).read({ ...query, limit: Math.min(query.limit ?? 200, 1000) }); } },
  // (always possible: ending something needs no permission)
  'job.cancel': {
    reads: true,
    async run({ runId, by }, client) {
      this.jobs.cancel(runId, String(by ?? client.name).slice(0, 60));
      return { job: told(await this.jobs.wait(runId, 8000)) };
    },
  },
  'job.decide': { run({ runId, approve, by, note, token }) { return { job: told(this.jobs.decide(runId, { approve: approve === true, by, note, token })) }; } },
  'control.state': {
    reads: true,
    run({ project, contents = false }) {
      const w = this.workspace(project);
      const c = controlState(w);
      return { sha256: c.sha256, state: c.state, first: c.first, count: c.count, files: c.changed.map((f) => ({ ...f, ...(contents ? { beforeText: w.contentOf(f.before ?? ''), afterText: w.contentOf(f.after ?? '') } : {}) })) };
    },
  },
  'artifact.list': { reads: true, run({ runId }) { return { artifacts: this.jobs.get(runId).artifacts }; } },
  'artifact.read': {
    reads: true,
    async run({ runId, name, offset = 0, length = 1 << 20 }) {
      const entry = this.jobs.get(runId).artifacts.find((a) => a.name === name);
      if (!entry) throw new Refusal('no-artifact', 'Ennél a futásnál nincs ilyen eredményfájl.');
      const file = path.join(this.jobs.dirOf(runId), 'artifacts', entry.name);
      if (offset === 0 && await hashFile(file) !== entry.sha256) throw new Refusal('damaged', 'Az eredményfájl megváltozott a tesztgépen a futás óta.');
      const fd = fs.openSync(file, 'r');
      try {
        const buffer = Buffer.alloc(Math.min(length, 4 << 20, Math.max(0, entry.size - offset)));
        const n = buffer.length ? fs.readSync(fd, buffer, 0, buffer.length, offset) : 0;
        return { ...entry, offset, data: buffer.subarray(0, n).toString('base64'), end: offset + n >= entry.size };
      } finally { fs.closeSync(fd); }
    },
  },
  // a runner on the Mac itself ends when its settings changed, and is started again by whoever needs it (the one on
  // the test computer is a service: only its owner stops it)
  'stop.runner': { reads: true, run() { if (!this.policy.peerHome && this.policy.kind !== 'simulation') throw new Refusal('not-here', 'Ezt a futtatót csak a gép tulajdonosa állíthatja le.'); setTimeout(() => process.kill(process.pid, 'SIGTERM'), 100); return {}; } },
  // the Mac's own stop button: the running work ends
  'stop.all': { reads: true, run(p, client) { const list = this.jobs.active(); for (const j of list) this.jobs.cancel(j.runId, client.name); return { stopped: list.map((j) => j.runId) }; } },
};

/* ---- the pipe on this computer, and the way in through SSH ---- */

export function pipeName(state) {
  const id = crypto.createHash('sha256').update(path.resolve(state).toLowerCase()).digest('hex').slice(0, 16);
  // (a socket's path may be 104 bytes long on a Mac: the user's own temporary folder is short enough)
  return process.platform === 'win32' ? `\\\\.\\pipe\\zeylu-dev-${id}` : path.join(os.tmpdir(), `zeylu-dev-${id}.sock`);
}

export async function listen(service) {
  const name = pipeName(service.state);
  // whoever may read this file (the owner set that: the SSH account and this service) may talk to the runner
  const secret = crypto.randomBytes(32).toString('hex');
  const link = path.join(service.state, 'link');
  fs.mkdirSync(link, { recursive: true, mode: 0o700 });
  if (process.platform !== 'win32') fs.rmSync(name, { force: true });
  const server = net.createServer((socket) => {
    const decoder = new Decoder();
    const timer = setTimeout(() => socket.destroy(), 5000);
    socket.once('data', (chunk) => {
      clearTimeout(timer);
      const end = chunk.indexOf(10);
      let hello = null;
      try { [hello] = decoder.push(chunk.subarray(0, end + 1)); } catch { /* not ours */ }
      const given = Buffer.from(String(hello?.secret ?? '')), want = Buffer.from(secret);
      if (given.length !== want.length || !crypto.timingSafeEqual(given, want)) { socket.destroy(); return; }
      socket.pause();
      const rest = chunk.subarray(end + 1);
      service.attach(socket);
      if (rest.length) socket.unshift(rest);
      socket.resume();
    });
    socket.on('error', () => socket.destroy());
  });
  await new Promise((resolve, reject) => { server.once('error', reject); server.listen({ path: name, ...(process.platform === 'win32' ? { readableAll: true, writableAll: true } : {}) }, resolve); });
  fs.writeFileSync(path.join(link, 'secret'), secret, { mode: 0o600 });
  return server;
}

/** The SSH connection's own program: its input and output are the runner's, nothing else can be started with it. */
export async function bridge(state, { input = process.stdin, output = process.stdout } = {}) {
  const say = (code, message) => { output.write(encode({ event: 'bridge', code, message })); return 3; };
  let secret;
  try { secret = fs.readFileSync(path.join(state, 'link', 'secret'), 'utf8'); } catch { return say('no-runner', 'A tesztgép futtatója még nem indult el.'); }
  const socket = net.connect(pipeName(state));
  return new Promise((resolve) => {
    socket.once('connect', () => { socket.write(encode({ secret })); input.pipe(socket); socket.pipe(output, { end: false }); });
    socket.once('error', () => resolve(say('no-runner', 'A tesztgép futtatója nem fut.')));
    socket.once('close', () => resolve(0));
    input.once('end', () => { socket.end(); });
  });
}
