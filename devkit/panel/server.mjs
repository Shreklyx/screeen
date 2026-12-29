// The panel: a page for this Mac's own browser. It listens on 127.0.0.1 only and answers only to whoever has the
// one-time key it was opened with – another page or another user of this Mac gets nothing.
import fs from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import crypto from 'node:crypto';
import { execFile, spawn } from 'node:child_process';
import { promisify } from 'node:util';
import { fileURLToPath } from 'node:url';
import { Auto } from '../lib/auto.mjs';
import { explain } from '../lib/decisions.mjs';
import * as setup from '../lib/setup.mjs';
import { Refusal } from '../runner/wire.mjs';
import { RUN_ID } from '../runner/jobs.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const FILES = { '/': ['index.html', 'text/html'], '/panel.js': ['panel.js', 'text/javascript'], '/panel.css': ['panel.css', 'text/css'] };
const run = promisify(execFile);

export async function startPanel(controller, { port = 0, open = true, at = '', tools = {} } = {}) {
  const { config } = controller;
  const ticket = crypto.randomBytes(24).toString('base64url'), session = crypto.randomBytes(24).toString('base64url');
  let unused = true;
  const auto = new Auto(controller);
  let status = null, asking = null;

  // (the computer is asked at most every few seconds, however many windows look)
  const look = (fresh = false) => {
    if (asking) return asking;
    if (!fresh && status && Date.now() - status.at < 4000) return Promise.resolve(status.value);
    asking = controller.status({ ...api.at, fresh }).catch((e) => ({ connected: false, problem: { code: e.code ?? 'error', message: e.message } })).then((value) => { status = { at: Date.now(), value }; asking = null; return value; });
    return asking;
  };

  const api = {
    at: {},
    async 'GET state'(q) {
      const c = config.read();
      const s = c.enabled && c.machines.length && c.projects.length ? await look(q.fresh === '1') : null;
      let jobs = [];
      if (s?.connected) jobs = (await controller.list({ ...api.at, limit: 30 })).jobs;
      const mac = await controller.list({ machine: 'ez-a-mac', project: api.at.project, limit: 10 }).then((r) => r.jobs).catch(() => []);
      return {
        enabled: c.enabled, mode: auto.mode, chosen: api.at, machines: c.machines.map(({ id, name, kind, link }) => ({ id, name, kind, way: link.type, address: link.address ?? null })), projects: c.projects.map(({ id, name, root }) => ({ id, name, root })),
        status: s, jobs: [...jobs, ...mac].filter((j) => j.kind !== 'peer').sort((a, b) => (a.createdAt < b.createdAt ? 1 : -1)), events: auto.events.slice(-20), key: setup.publicKey(), register: setup.registration(), approvals: config.approvals().commands.map(({ sha256, shell, text, machine, approvedAt }) => ({ sha256, shell, text, machine, approvedAt })),
      };
    },
    'POST choose': ({ machine, project }) => { api.at = { ...(machine ? { machine } : {}), ...(project ? { project } : {}) }; status = null; return {}; },
    'POST enabled': ({ on }) => { if (!on) auto.stop(); config.change((c) => { c.enabled = on === true; }); return {}; },
    'POST mode': ({ mode }) => { auto.start(mode, api.at); return {}; },
    async 'POST sync'({ variant }) { const r = await controller.sync({ ...api.at, onConflict: variant ? 'variant' : 'stop' }); status = null; return { state: r.unchanged ? 'unchanged' : r.conflict ? 'conflict' : r.job.state, summary: r.job?.summary ?? null, conflicts: r.plan.conflicts, sourceId: r.snapshot.manifest.sourceId }; },
    async 'GET preview'() { const { snapshot: s, plan, problems } = await controller.preview(api.at); return { sourceId: s.manifest.sourceId, label: s.manifest.label, files: s.manifest.files.length, changes: plan?.changes ?? [], conflicts: plan?.conflicts ?? [], problems, excluded: s.excluded }; },
    async 'POST run'({ kind, params = {} }) { const r = await (['bench', 'session'].includes(kind) ? controller.pair({ ...api.at, kind, params }) : controller.start({ ...api.at, kind, params })); return { runId: r.job.runId, state: r.job.state }; },
    async 'GET job'({ runId, wait = '0' }) { const { job, lastLine } = await controller.job(runId, { waitMs: Math.min(Number(wait) || 0, 20000) }); return { job, lastLine, dir: controller.resultDir(runId) }; },
    'GET log': ({ runId, from = '1', limit = '500', level, stream, contains }) => controller.log_(runId, { from: Number(from), limit: Number(limit), ...(level ? { level } : {}), ...(stream ? { stream } : {}), ...(contains ? { contains } : {}) }),
    async 'GET decision'({ runId }) { const r = await controller.job(runId); if (r.job.state !== 'needs_decision') return { over: true }; const { token, title, text, command, files, kind } = await explain(controller, r); return { token, title, text, command, files, kind }; },
    async 'POST decide'({ runId, approve, always, token }) { const job = await controller.decide({ runId, approve: approve === true, always: always === true, by: 'a panelen', token }); return { state: job.state }; },
    'POST forget': ({ sha256 }) => { config.forget(sha256); return {}; },
    async 'POST cancel'({ runId }) { const job = await controller.cancel(runId, 'a panelen'); return { state: job.state, summary: job.summary }; },
    'POST stop': () => controller.stopAll(api.at),
    async 'POST compare'({ before, after }) { const { before: a, after: b, ...r } = await controller.compare(before, after); return r; },
    async 'POST fetch'({ runId, name }) { const f = await controller.fetch(runId, name); setup.reveal(f.path); return { path: f.path, sha256: f.sha256 }; },
    'POST show': ({ runId }) => { if (!RUN_ID.test(runId)) throw new Refusal('bad-run', 'Hibás futásazonosító.'); setup.reveal(path.join(controller.resultDir(runId), 'osszefoglalo.md')); return {}; },
    'POST report': ({ runId }) => report(controller, runId),
    /* the wizard */
    async 'POST key'() { return setup.makeKey(); },
    async 'POST package'() { const p = await setup.makePackage(config); setup.reveal(p.zip); return p; },
    'POST hostkey': ({ address, port }) => setup.askHostKey({ address, port: Number(port || 22) }),
    async 'POST machine'(m) { const r = await setup.addMachine(config, m); status = null; return r; },
    async 'POST simulation'() { const m = await setup.addSimulation(config, { tools }); status = null; return m; },
    'POST project': ({ root, name }) => { const p = setup.addProject(config, { root, name }); status = null; return p; },
    'POST remove': ({ machine, project }) => { if (machine) setup.removeMachine(config, machine); if (project) setup.removeProject(config, project); api.at = {}; status = null; return {}; },
    async 'POST pickfolder'() {
      // (the system's own chooser: what is chosen there is what the user approves)
      try { const { stdout } = await run('/usr/bin/osascript', ['-e', 'POSIX path of (choose folder with prompt "Melyik projektet fordítsa a tesztgép?")'], { timeout: 180000 }); return { root: stdout.trim() }; } catch { return { root: null }; }
    },
  };

  const server = http.createServer(async (req, res) => {
    const own = `127.0.0.1:${server.address().port}`;
    const headers = { 'Content-Security-Policy': "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'", 'X-Content-Type-Options': 'nosniff', 'Referrer-Policy': 'no-referrer', 'Cache-Control': 'no-store', 'Cross-Origin-Resource-Policy': 'same-origin' };
    const send = (code, body, type = 'application/json') => { res.writeHead(code, { ...headers, 'Content-Type': `${type}; charset=utf-8` }); res.end(typeof body === 'string' || Buffer.isBuffer(body) ? body : JSON.stringify(body)); };
    // (a name that leads here from elsewhere is not this page)
    if (req.headers.host !== own) return send(421, { error: 'host' });
    const url = new URL(req.url, `http://${own}`);
    if (req.method === 'GET' && FILES[url.pathname]) { const [name, type] = FILES[url.pathname]; return send(200, fs.readFileSync(path.join(HERE, name)), type); }
    if (!url.pathname.startsWith('/api/')) return send(404, { error: 'nincs ilyen' });
    if (req.headers.origin && req.headers.origin !== `http://${own}`) return send(403, { error: 'origin' });
    let body = {};
    if (req.method === 'POST') {
      if (!/^application\/json/.test(req.headers['content-type'] ?? '')) return send(415, { error: 'json' });
      const chunks = []; let size = 0;
      for await (const d of req) { size += d.length; if (size > 200000) return send(413, { error: 'túl nagy' }); chunks.push(d); }
      try { body = JSON.parse(Buffer.concat(chunks).toString() || '{}'); } catch { return send(400, { error: 'json' }); }
    }
    const same = (a, b) => { const x = Buffer.from(String(a ?? '')), y = Buffer.from(b); return x.length === y.length && crypto.timingSafeEqual(x, y); };
    if (url.pathname === '/api/enter' && req.method === 'POST') {
      if (!unused || !same(body.ticket, ticket)) return send(403, { error: 'Ez a hivatkozás már nem érvényes. Nyisd meg újra a panelt.' });
      unused = false;
      return send(200, { session });
    }
    if (!same(req.headers['x-zeylu-session'], session)) return send(403, { error: 'Ez a lap már nem érvényes. Nyisd meg újra a panelt.' });
    const op = api[`${req.method} ${url.pathname.slice(5)}`];
    if (!op) return send(404, { error: 'nincs ilyen' });
    try { return send(200, (await op(req.method === 'POST' ? body : Object.fromEntries(url.searchParams))) ?? {}); } catch (e) {
      return send(typeof e.code === 'string' ? 409 : 500, { error: `${e.message}${e.data?.said ? ` (${e.data.said})` : ''}`, code: e.code ?? null });
    }
  });
  await new Promise((resolve, reject) => { server.once('error', reject); server.listen(port, '127.0.0.1', resolve); });
  const url = `http://127.0.0.1:${server.address().port}/#${ticket}${at.replace('#', '.')}`;
  if (open) spawn('/usr/bin/open', [url], { stdio: 'ignore' }).on('error', () => {});
  const ended = new Promise((resolve) => { const end = () => { auto.stop(); server.close(); server.closeAllConnections(); resolve(); }; process.once('SIGINT', end).once('SIGTERM', end); });
  return { url, ended, close: () => { auto.stop(); server.close(); server.closeAllConnections(); } };
}

/** One file with what a bug report needs: the summary, the numbers, the log – all written without secrets already. */
async function report(controller, runId) {
  const { job } = await controller.job(runId);
  if (!job.over) throw new Refusal('not-over', 'Ez a futás még nem ért véget.');
  const dir = controller.resultDir(runId), out = controller.config.path('jelentesek', `zeylu-${runId}.zip`);
  fs.mkdirSync(path.dirname(out), { recursive: true });
  fs.rmSync(out, { force: true });
  await run('/usr/bin/zip', ['-q', '-j', out, ...['osszefoglalo.md', 'eredmeny.json', 'naplo.txt'].map((n) => path.join(dir, n))]);
  setup.reveal(out);
  return { path: out };
}
