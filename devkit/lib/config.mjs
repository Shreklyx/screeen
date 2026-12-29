// What the owner approved on this Mac: which computers, which projects, and the commands said yes to. No password, no
// key: the SSH key stays in the user's own .ssh folder with its passphrase in the Keychain; only its path is here.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { Refusal } from '../runner/wire.mjs';

export const MODES = { manual: 'Kézi', save: 'Mentéskor', full: 'Teljes ellenőrzés' };

export function homeDir() {
  return process.env.ZEYLU_DEV_HOME || path.join(os.homedir(), 'Library', 'Application Support', 'Zeylu Dev');
}

export const newMachineId = () => `gep-${crypto.randomBytes(6).toString('hex')}`;
export const MAC = 'ez-a-mac';

export class Config {
  constructor(home = homeDir()) {
    this.home = home;
    this.file = path.join(home, 'config.json');
    this.approvalsFile = path.join(home, 'approvals.json');
  }

  path(...parts) { return path.join(this.home, ...parts); }

  read() {
    let c = null;
    try { c = JSON.parse(fs.readFileSync(this.file, 'utf8')); } catch (e) {
      if (e.code !== 'ENOENT') throw new Refusal('bad-config', `A beállítás nem olvasható: ${this.file}`);
    }
    return { version: 1, enabled: false, machines: [], projects: [], mode: 'manual', ...c };
  }

  /** This Mac's own runner: builds and runs the Mac's half of what needs two computers. Same rules, own folder. */
  mac() { return { id: MAC, name: `${os.hostname().replace(/\.local$/, '')} (ez a Mac)`, kind: 'physical', link: { type: 'local', state: this.path('mac') } }; }

  macPolicy(tools = {}) {
    const c = this.read(), me = this.mac();
    const file = path.join(me.link.state, 'policy.json');
    let was = {};
    try { was = JSON.parse(fs.readFileSync(file, 'utf8')); } catch { /* the first time */ }
    const policy = { version: 1, machineId: me.id, machineName: me.name, kind: me.kind, allow: { sync: true, build: true, test: true }, limits: { jobMinutes: 180, logMB: 48, runsGB: 4, freeGB: 4 },
      ...was, projects: c.projects.map(({ id, name, recipe }) => ({ id, name, recipe: recipe ?? 'proba' })), tools: { ...was.tools, ...tools }, peerHome: this.home };
    const text = JSON.stringify(policy, null, 2) + '\n';
    if (JSON.stringify(was) !== JSON.stringify(policy)) { fs.mkdirSync(me.link.state, { recursive: true, mode: 0o700 }); fs.writeFileSync(file, text, { mode: 0o600 }); return true; }
    return false;
  }

  #write(file, value) {
    fs.mkdirSync(this.home, { recursive: true, mode: 0o700 });
    const temp = `${file}.${process.pid}.tmp`;
    fs.writeFileSync(temp, JSON.stringify(value, null, 2) + '\n', { mode: 0o600 });
    fs.renameSync(temp, file);
  }

  change(edit) {
    const c = this.read();
    edit(c);
    this.#write(this.file, c);
    return c;
  }

  /** The approved computer and project a request is about; with one of each it need not be named. */
  target({ machine = null, project = null } = {}) {
    const c = this.read();
    if (!c.enabled) throw new Refusal('off', 'A fejlesztői mód ki van kapcsolva ezen a Macen. Kapcsold be a varázslóban: node devkit/zeylu-dev.mjs varazslo');
    const pick = (list, id, what, none) => {
      if (id) {
        const one = list.find((x) => x.id === id);
        if (!one) throw new Refusal(`unknown-${what}`, `${what === 'machine' ? 'Ezt a gépet' : 'Ezt a projektet'} nem engedélyezted: ${String(id).slice(0, 60)}. ${list.length ? `Engedélyezett: ${list.map((x) => x.id).join(', ')}.` : none}`);
        return one;
      }
      if (!list.length) throw new Refusal(`no-${what}`, none);
      if (list.length > 1) throw new Refusal(`which-${what}`, `Több ${what === 'machine' ? 'gép' : 'projekt'} van engedélyezve, add meg, melyik: ${list.map((x) => `${x.id} (${x.name})`).join(', ')}.`);
      return list[0];
    };
    const p = pick(c.projects, project, 'project', 'Nincs engedélyezett projekt. A varázslóban választhatsz: node devkit/zeylu-dev.mjs varazslo');
    if (machine === MAC) return { config: c, machine: this.mac(), project: p };
    const m = pick(c.machines.filter((x) => machine || !p.machines || p.machines.includes(x.id)), machine, 'machine', 'Nincs engedélyezett Windows-tesztgép. Előbb a tesztgépen a telepítőt, majd itt a varázslót kell végigvinni: node devkit/zeylu-dev.mjs varazslo');
    if (p.machines && !p.machines.includes(m.id)) throw new Refusal('not-together', `A(z) ${p.name} projekt ezen a gépen nincs engedélyezve: ${m.name}.`);
    return { config: c, machine: m, project: p };
  }

  /* ---- commands approved word for word, for one computer and project ---- */

  approvals() {
    try { return { commands: [], ...JSON.parse(fs.readFileSync(this.approvalsFile, 'utf8')) }; } catch { return { version: 1, commands: [] }; }
  }

  approved(machine, project, sha256) { return this.approvals().commands.find((c) => c.machine === machine && c.project === project && c.sha256 === sha256) ?? null; }

  remember(entry) {
    const a = this.approvals();
    a.commands = [...a.commands.filter((c) => !(c.machine === entry.machine && c.project === entry.project && c.sha256 === entry.sha256)), { ...entry, approvedAt: new Date().toISOString() }];
    this.#write(this.approvalsFile, a);
  }

  /** How a project is built, approved once for its very content – on whichever approved computer it is built. */
  approvedControls(project, state) { return this.approvals().controls?.find((c) => c.project === project && c.state === state) ?? null; }
  rememberControls(entry) {
    const a = this.approvals();
    a.controls = [...(a.controls ?? []).filter((c) => !(c.project === entry.project && c.state === entry.state)), { ...entry, approvedAt: new Date().toISOString() }].slice(-50);
    this.#write(this.approvalsFile, a);
  }

  forget(sha256) {
    const a = this.approvals();
    a.commands = a.commands.filter((c) => c.sha256 !== sha256);
    this.#write(this.approvalsFile, a);
  }
}
