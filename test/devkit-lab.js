// A test computer for the developer mode's tests: the real runner, on this machine, in a folder of its own – always
// marked as a simulation. Nothing outside the temporary folder is touched.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { Controller } from '../devkit/lib/controller.mjs';

export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
/** Why these tests do not run here: the kit leads from a Mac, and its runner works on Windows and on the Mac itself. */
export const NOT_HERE = ['darwin', 'win32'].includes(process.platform) ? false : 'a fejlesztői mód Macen és Windowson fut';
const SHELL = process.platform === 'win32' ? undefined : { powershell: ['/bin/sh', '-c'], cmd: ['/bin/sh', '-c'] };

export async function lab(t, { files = { 'a.txt': 'egy\n', 'mappa/árvíztűrő tükör.txt': 'kettő\n' }, recipe = 'proba', allow = {}, limits = {}, tools = {}, root = null } = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'zeylu lab ')); // (a space in every path)
  const project = root ?? path.join(dir, 'projekt');
  const state = path.join(dir, 'gép'), home = path.join(dir, 'home');
  for (const d of [state, home]) fs.mkdirSync(d, { recursive: true });
  for (const [name, text] of Object.entries(root ? {} : files)) write(project, name, text);
  const policy = { version: 1, machineId: 'szimulacio-teszt', machineName: 'Próbagép', kind: 'simulation', allow: { sync: true, build: true, test: true, powershell: true, cmd: true, desktop: true, ...allow },
    projects: [{ id: 'p', name: 'Próba', recipe }], limits: { jobMinutes: 5, logMB: 48, freeGB: 0.1, ...limits }, tools, interpreters: SHELL };
  fs.writeFileSync(path.join(state, 'policy.json'), JSON.stringify(policy));
  fs.writeFileSync(path.join(home, 'config.json'), JSON.stringify({ version: 1, enabled: true, machines: [{ id: policy.machineId, name: policy.machineName, kind: 'simulation', link: { type: 'local', state } }], projects: [{ id: 'p', name: 'Próba', root: project, recipe, machines: [policy.machineId] }] }));
  const opened = [];
  const connect = (options = {}) => { const c = new Controller({ home, ...options }); opened.push(c); return c; };
  const pid = () => { const m = fs.readFileSync(path.join(state, 'pid'), 'utf8'); return Number(m); };
  t.after(async () => {
    for (const c of opened) c.close();
    // (every runner that was started in this folder, also one that a test set up in a profile of its own)
    const pids = fs.readdirSync(dir, { recursive: true }).filter((f) => path.basename(f) === 'pid').map((f) => Number(fs.readFileSync(path.join(dir, f), 'utf8'))).filter((n) => n > 1);
    for (const p of pids) {
      try { process.kill(p, 'SIGTERM'); } catch { /* ended by the test */ }
      for (let i = 0; i < 100; i++) { try { process.kill(p, 0); await sleep(50); } catch { break; } }
    }
    fs.rmSync(dir, { recursive: true, force: true, maxRetries: 10, retryDelay: 100 });
  });
  return { dir, project, state, home, connect, pid, src: path.join(state, 'work', 'p', 'src'), write: (name, text) => write(project, name, text) };
}

function write(root, name, text) {
  const file = path.join(root, name);
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, text);
}

/** Runs a command the way a person who said yes to exactly this one would. */
export async function approved(c, params, shell = 'powershell') {
  const r = await c.start({ kind: shell, params });
  if (r.job.state === 'needs_decision') await c.decide({ runId: r.job.runId, approve: true, by: 'teszt', token: r.job.decision.sha256 });
  return r;
}
export const finished = async (c, r, ms = 30000) => c.waitFor(r.machine, r.job.runId, ms);
export const refusal = (code) => (e) => { if (e.code !== code) throw new Error(`„${code}” helyett: ${e.code} ${e.message}`); return true; };
