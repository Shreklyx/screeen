// The first setup, step by step, each with a check and a way back: a key of its own for this one connection, the test
// computer's identity compared by eye, the project, and what the owner allowed there.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { execFile, spawn } from 'node:child_process';
import { promisify } from 'node:util';
import { fileURLToPath } from 'node:url';
import { Refusal } from '../runner/wire.mjs';
import { Link, startLocalRunner } from './link.mjs';
import { newMachineId } from './config.mjs';
import { HELPERS, makeHelpers } from './helpers.mjs';

const run = promisify(execFile);
export const DEVKIT = fileURLToPath(new URL('..', import.meta.url));
const NAME = /^[\p{L}\p{N}][\p{L}\p{N} ._()-]{0,59}$/u;

/* ---- the key: only for this, its passphrase in the Keychain ---- */

export const keyFile = () => path.join(process.env.ZEYLU_DEV_SSH ?? path.join(os.homedir(), '.ssh'), 'zeylu-dev_ed25519');

export function publicKey(file = keyFile()) {
  try { return fs.readFileSync(`${file}.pub`, 'utf8').trim(); } catch { return null; }
}

/** Made only when the user asks for it in the wizard. The random passphrase is known to the Keychain alone. */
export async function makeKey({ file = keyFile(), keychain = true } = {}) {
  if (fs.existsSync(file)) return { publicKey: publicKey(file), made: false };
  fs.mkdirSync(path.dirname(file), { recursive: true, mode: 0o700 });
  const phrase = keychain ? crypto.randomBytes(24).toString('base64url') : '';
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'zeylu-kulcs-'));
  try {
    // (the passphrase reaches both programs through a question they ask, never on a command line)
    const helper = path.join(dir, 'valasz.sh');
    fs.writeFileSync(helper, '#!/bin/sh\nprintf "%s\\n" "$ZEYLU_VALASZ"\n', { mode: 0o700 });
    const env = { ...process.env, ZEYLU_VALASZ: phrase, SSH_ASKPASS: helper, SSH_ASKPASS_REQUIRE: 'force', DISPLAY: ':0' };
    await run('/usr/bin/ssh-keygen', ['-q', '-t', 'ed25519', '-a', '64', '-C', 'zeylu-dev', '-f', file, ...(phrase ? [] : ['-N', ''])], { env, timeout: 20000 });
    if (phrase) {
      await run('/usr/bin/ssh-add', ['--apple-use-keychain', file], { env, timeout: 20000 });
      await run('/usr/bin/ssh-add', ['-d', file], { timeout: 10000 }).catch(() => {});
    }
  } catch (e) {
    fs.rmSync(file, { force: true });
    fs.rmSync(`${file}.pub`, { force: true });
    throw new Refusal('no-key', `A kulcs nem készült el: ${(e.stderr || e.message).trim().slice(0, 300)}`);
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
  return { publicKey: publicKey(file), made: true };
}

/* ---- the test computer ---- */

const ADDRESS = /^[A-Za-z0-9](?:[A-Za-z0-9.:_-]{0,251}[A-Za-z0-9])?$/;

/** What the computer at this address says its key is. Nobody has to believe it: its fingerprint is to be compared. */
export async function askHostKey({ address, port = 22 }) {
  if (!ADDRESS.test(address ?? '') || !(port > 0 && port < 65536)) throw new Refusal('bad-address', 'Hibás gépnév vagy cím.');
  let out = '';
  try { ({ stdout: out } = await run('/usr/bin/ssh-keyscan', ['-T', '6', '-t', 'ed25519', '-p', String(port), address], { timeout: 15000 })); } catch { /* told below */ }
  const line = out.split('\n').find((l) => l && !l.startsWith('#'));
  if (!line) throw new Refusal('unreachable', 'Ezen a címen nem válaszolt OpenSSH-kiszolgáló. Kapcsold be a tesztgépet, futtasd rajta a telepítőt, és nézd meg, hogy egy hálózaton vagytok-e.');
  const [, type, key] = line.split(' ');
  return { hostKey: `${type} ${key}`, fingerprint: fingerprint(key) };
}
export const fingerprint = (key) => `SHA256:${crypto.createHash('sha256').update(Buffer.from(key, 'base64')).digest('base64').replace(/=+$/, '')}`;

/** Connects with the approved key first; the computer is written down under the identity it proves. */
export async function addMachine(config, { address, port = 22, user = 'zeylu-dev', hostKey, identity = keyFile() }) {
  if (!ADDRESS.test(address ?? '')) throw new Refusal('bad-address', 'Hibás gépnév vagy cím.');
  if (!/^ssh-ed25519 [A-Za-z0-9+/=]{60,120}$/.test(hostKey ?? '')) throw new Refusal('host-key', 'Előbb kérd le és hasonlítsd össze a gép azonosító kulcsát.');
  if (!/^[a-z0-9][a-z0-9._-]{0,30}$/i.test(user)) throw new Refusal('bad-user', 'Hibás fióknév.');
  const link = { type: 'ssh', address, port: Number(port), user, hostKey, alias: `zeylu-${crypto.createHash('sha256').update(hostKey).digest('hex').slice(0, 12)}`, identity };
  const hello = await look({ link }, config.home);
  const machine = { ...hello.machine, link };
  config.change((c) => { c.machines = [...c.machines.filter((m) => m.id !== machine.id), machine]; for (const p of c.projects) if (hello.projects.some((x) => x.id === p.id)) p.machines = [...new Set([...(p.machines ?? []), machine.id])]; });
  return { machine, allow: hello.allow, projects: hello.projects, access: hello.access };
}

/** Who answers there? (Asked before the identity is known.) */
async function look(machine, home) {
  fs.mkdirSync(home, { recursive: true, mode: 0o700 });
  const probe = { id: null, ...machine };
  const line = new Link(probe, { home, name: 'varázsló' });
  try { return await line.connect(); } catch (e) {
    if (e.code !== 'other-machine') throw e;
    return e.data;
  } finally { line.close(); }
}

/** The runner on this Mac in the test computer's place: for trying the way itself. Every result says so. */
export async function addSimulation(config, { tools = {} } = {}) {
  const state = config.path('szimulacio');
  const file = path.join(state, 'policy.json');
  fs.mkdirSync(state, { recursive: true, mode: 0o700 });
  const c = config.read();
  const known = fs.existsSync(file) ? JSON.parse(fs.readFileSync(file, 'utf8')) : { machineId: `szimulacio-${newMachineId().slice(4)}` };
  const policy = { version: 1, machineId: known.machineId, machineName: 'Szimuláció (ez a Mac)', kind: 'simulation',
    allow: { sync: true, build: true, test: true, powershell: true, cmd: true, desktop: false, driverLab: false }, projects: c.projects.map(({ id, name, recipe }) => ({ id, name, recipe })),
    limits: { jobMinutes: 60, logMB: 48, runsGB: 2, freeGB: 4 }, tools, interpreters: { powershell: ['/bin/sh', '-c'], cmd: ['/bin/sh', '-c'] } };
  fs.writeFileSync(file, JSON.stringify(policy, null, 2) + '\n', { mode: 0o600 });
  const machine = { id: policy.machineId, name: policy.machineName, kind: 'simulation', link: { type: 'local', state } };
  const line = new Link(machine, { home: config.home });
  try { await line.request('stop.runner', {}, { tries: 1, timeoutMs: 5000 }); await new Promise((r) => setTimeout(r, 500)); } catch { /* it was not running */ } finally { line.close(); }
  await startLocalRunner(state);
  config.change((x) => { x.machines = [...x.machines.filter((m) => m.id !== machine.id), machine]; for (const p of x.projects) p.machines = [...new Set([...(p.machines ?? []), machine.id])]; });
  return machine;
}

export function removeMachine(config, id) {
  config.change((c) => { c.machines = c.machines.filter((m) => m.id !== id); for (const p of c.projects) p.machines = (p.machines ?? []).filter((x) => x !== id); });
}

/* ---- the project ---- */

export function describeProject(root) {
  const dir = path.resolve(root.replace(/^~(?=\/)/, os.homedir()));
  if (!fs.existsSync(dir) || !fs.statSync(dir).isDirectory()) throw new Refusal('no-source', `Nincs ilyen mappa: ${dir}`);
  if ([os.homedir(), '/', path.join(os.homedir(), 'Documents'), path.join(os.homedir(), 'Desktop'), path.join(os.homedir(), 'Downloads')].includes(dir)) throw new Refusal('too-wide', 'Ez a mappa személyes fájlokat is tartalmaz. Magát a projekt mappáját válaszd.');
  const recipe = fs.existsSync(path.join(dir, 'native', 'CMakeLists.txt')) && fs.existsSync(path.join(dir, 'devkit', 'probe')) ? 'zeylu' : fs.existsSync(path.join(dir, 'CMakeLists.txt')) ? 'proba' : null;
  if (!recipe) throw new Refusal('no-recipe', 'Ebben a mappában nincs olyan CMake-projekt, amelyet le tudnék fordítani.');
  return { root: fs.realpathSync(dir), recipe, name: recipe === 'zeylu' ? 'Zeylu' : path.basename(dir) };
}

export function addProject(config, { root, name = null, id = null }) {
  const about = describeProject(root);
  const title = name ?? about.name;
  if (!NAME.test(title)) throw new Refusal('bad-name', 'Hibás projektnév.');
  const project = { id: id ?? (about.recipe === 'zeylu' ? 'zeylu' : title.toLowerCase().normalize('NFD').replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '') || 'projekt'), name: title, root: about.root, recipe: about.recipe, machines: [] };
  config.change((c) => {
    const was = c.projects.find((p) => p.id === project.id);
    project.machines = was?.machines ?? c.machines.filter((m) => m.link.type === 'local').map((m) => m.id);
    c.projects = [...c.projects.filter((p) => p.id !== project.id), project];
  });
  return project;
}

export function removeProject(config, id) { config.change((c) => { c.projects = c.projects.filter((p) => p.id !== id); }); }

/* ---- what the test computer's owner runs there ---- */

/** The folder to take over to the test computer: the runner, the setup, this Mac's public key. Nothing secret. */
export async function makePackage(config, { out = config.path('csomag'), helpers = null } = {}) {
  const pub = publicKey();
  if (!pub) throw new Refusal('no-key', 'Előbb készüljön el ennek a Macnek a kulcsa.');
  const name = 'Zeylu-fejlesztoi-tesztgep';
  const dir = path.join(out, name);
  fs.rmSync(dir, { recursive: true, force: true });
  fs.mkdirSync(path.join(dir, 'runner'), { recursive: true });
  for (const f of fs.readdirSync(path.join(DEVKIT, 'runner'))) if (f.endsWith('.mjs')) fs.copyFileSync(path.join(DEVKIT, 'runner', f), path.join(dir, 'runner', f));
  // (Windows' own line ends: cmd.exe and the Notepad of an older Windows want them)
  for (const f of ['Telepites.cmd', 'Telepites.ps1', 'Eltavolitas.cmd', 'OLVASSEL.txt']) fs.writeFileSync(path.join(dir, f), fs.readFileSync(path.join(DEVKIT, 'windows', f), 'utf8').replace(/\r?\n/g, '\r\n'));
  if (helpers) for (const f of HELPERS) fs.copyFileSync(path.join(helpers, f), path.join(dir, f));
  else await makeHelpers(dir);
  const c = config.read();
  fs.writeFileSync(path.join(dir, 'beallitas.json'), JSON.stringify({ version: 1, publicKey: pub, macName: os.hostname().replace(/\.local$/, ''), projects: c.projects.map(({ id, name: title, recipe }) => ({ id, name: title, recipe })) }, null, 2) + '\n');
  const zip = path.join(out, `${name}.zip`);
  fs.rmSync(zip, { force: true });
  await run('/usr/bin/ditto', ['-c', '-k', '--norsrc', '--keepParent', dir, zip], { timeout: 60000 });
  return { zip, sha256: crypto.createHash('sha256').update(fs.readFileSync(zip)).digest('hex'), folder: dir };
}

/** How Claude Code gets to know the server: run by the user, in the project's folder. */
export const registration = () => `claude mcp add zeylu-dev -- node "${path.join(DEVKIT, 'mcp', 'server.mjs')}"`;

export const reveal = (file) => spawn('/usr/bin/open', ['-R', file], { stdio: 'ignore' }).on('error', () => {});
