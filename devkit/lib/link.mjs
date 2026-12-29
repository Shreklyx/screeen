// The way to an approved test computer: the owner's own OpenSSH connection (its server's key pinned, its account able
// to start one program only), or – for trying things out – the same runner on this Mac. One connection serves many
// requests; a broken one is made again, and whatever was asked is asked again under the same name, so it happens once.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { Decoder, encode, PROTOCOL, Refusal } from '../runner/wire.mjs';

const RUNNER = fileURLToPath(new URL('../runner/main.mjs', import.meta.url));
export const expand = (p) => (p?.startsWith('~/') ? path.join(os.homedir(), p.slice(2)) : p);

/** Exactly what is run: shown in the wizard too, so that it can be tried by hand. */
export function sshArguments(link, knownHosts) {
  return ['-T', '-F', '/dev/null', '-p', String(link.port ?? 22), '-l', link.user, '-i', expand(link.identity),
    ...Object.entries({
      BatchMode: 'yes', IdentitiesOnly: 'yes', StrictHostKeyChecking: 'yes', UserKnownHostsFile: `"${knownHosts}"`, GlobalKnownHostsFile: '/dev/null', HostKeyAlias: link.alias,
      HostKeyAlgorithms: link.hostKey.split(' ')[0], PasswordAuthentication: 'no', KbdInteractiveAuthentication: 'no', ForwardAgent: 'no', ForwardX11: 'no', ClearAllForwardings: 'yes',
      PermitLocalCommand: 'no', ControlMaster: 'no', ControlPath: 'none', ConnectTimeout: '8', ServerAliveInterval: '5', ServerAliveCountMax: '3', UseKeychain: 'yes', AddKeysToAgent: 'no', LogLevel: 'ERROR',
    }).flatMap(([k, v]) => ['-o', `${k}=${v}`]), link.address];
}

const PROBLEMS = [
  [/host key verification failed|remote host identification has changed|no .* host key is known/i, 'host-key', 'A válaszoló gép azonosító kulcsa nem az, amelyet jóváhagytál. Nem kapcsolódtam. Ha újratelepítetted a gépet, a varázslóban hagyd jóvá az új kulcsot.'],
  [/permission denied/i, 'ssh-auth', 'A tesztgép nem fogadta el ennek a Macnek a kulcsát. A tesztgépen futtasd újra a telepítőt az itteni nyilvános kulccsal.'],
  [/connection refused/i, 'ssh-refused', 'A gép elérhető, de az OpenSSH-kiszolgáló nem fut rajta.'],
  [/could not resolve hostname/i, 'no-address', 'A gép neve nem oldható fel. Ha Tailscale-en éred el, kapcsold be a Tailscale-t ezen a Macen.'],
  [/timed out|no route to host|network is unreachable|host is down/i, 'unreachable', 'A tesztgép nem érhető el. Kapcsold be, és nézd meg, hogy egy hálózaton vannak-e.'],
  [/identity file .* not accessible|no such identity|load key/i, 'no-key', 'Az SSH-kulcs nem olvasható ezen a Macen.'],
];

export class Link {
  constructor(machine, { home, name = os.hostname().replace(/\.local$/, ''), log = () => {}, command = null } = {}) {
    Object.assign(this, { machine, home, name, log, command, child: null, ready: null, pending: new Map(), next: 1, closed: false });
  }

  #command() {
    if (this.command) return this.command(this.machine);
    const { link } = this.machine;
    if (link.type === 'local') return [process.execPath, [RUNNER, 'bridge', link.state]];
    const known = path.join(this.home, 'known_hosts');
    fs.writeFileSync(known, `${link.alias} ${link.hostKey}\n`, { mode: 0o600 });
    return ['/usr/bin/ssh', sshArguments(link, known)];
  }

  /** @returns what the runner said about itself – once it is sure that it is the approved computer */
  connect() {
    if (this.ready) return this.ready;
    this.ready = (async () => {
      const [file, args] = this.#command();
      const child = spawn(file, args, { stdio: ['pipe', 'pipe', 'pipe'] });
      this.child = child;
      let errors = '', reason = null;
      const decoder = new Decoder((line) => { errors += line + '\n'; });
      child.stderr.on('data', (d) => { errors = (errors + d).slice(-4000); });
      child.stdin.on('error', () => {});
      child.stdout.on('data', (d) => {
        let list;
        try { list = decoder.push(d); } catch { child.kill(); return; }
        for (const m of list) {
          if (m.event === 'bridge') { reason = new Refusal(m.code, m.message); continue; }
          const p = this.pending.get(m.id);
          if (!p || p.child !== child) continue;
          this.pending.delete(m.id);
          clearTimeout(p.timer);
          if (m.ok) p.resolve(m.result);
          else p.reject(new Refusal(m.error?.code ?? 'error', m.error?.message ?? 'Ismeretlen hiba.', m.error?.data));
        }
      });
      child.on('error', (e) => { reason = new Refusal('no-ssh', `A kapcsolat programja nem indult el: ${e.message}`); });
      child.on('close', () => {
        if (this.child === child) { this.child = null; this.ready = null; }
        if (!reason) {
          const known = PROBLEMS.find(([re]) => re.test(errors));
          reason = known ? new Refusal(known[1], known[2]) : new Refusal('line-lost', 'A kapcsolat a tesztgéppel megszakadt.');
          if (!known && errors.trim()) reason.data = { said: errors.trim().split('\n').slice(-3).join(' | ').slice(0, 300) };
        }
        for (const [id, p] of this.pending) {
          if (p.child !== child) continue;
          this.pending.delete(id);
          clearTimeout(p.timer);
          p.reject(reason);
        }
      });
      const hello = await this.#ask('hello', { protocol: PROTOCOL, name: this.name }, 15000);
      if (hello.machine.id !== this.machine.id) {
        child.kill();
        throw new Refusal('other-machine', `Nem az engedélyezett gép válaszolt (${hello.machine.name}). Nem küldtem neki semmit.`, hello);
      }
      return hello;
    })();
    this.ready.catch(() => { this.child?.kill(); this.child = null; this.ready = null; });
    return this.ready;
  }

  #ask(op, params, timeoutMs) {
    const child = this.child;
    return new Promise((resolve, reject) => {
      if (!child || child.stdin.destroyed) { reject(new Refusal('line-lost', 'A kapcsolat a tesztgéppel megszakadt.')); return; }
      const id = this.next++;
      const timer = setTimeout(() => { this.pending.delete(id); child.kill(); reject(new Refusal('line-lost', 'A tesztgép nem válaszolt időben.')); }, timeoutMs);
      this.pending.set(id, { resolve, reject, timer, child });
      child.stdin.write(encode({ id, op, params }));
    });
  }

  /** Every request may be asked twice (the runner knows a repeated one), so a broken line only makes it later. */
  async request(op, params = {}, { timeoutMs = 60000, tries = 4 } = {}) {
    for (let i = 1; ; i++) {
      try {
        if (this.closed) throw new Refusal('closed', 'A kapcsolat lezárva.');
        await this.connect();
        return await this.#ask(op, params, timeoutMs);
      } catch (e) {
        if (e.code !== 'line-lost' || i >= tries || this.closed) throw e;
        this.log(`a kapcsolat megszakadt, újra (${i}/${tries - 1})`);
        await new Promise((r) => setTimeout(r, 300 * 2 ** i));
      }
    }
  }

  close() {
    this.closed = true;
    this.child?.stdin.end();
    const child = this.child;
    if (child) setTimeout(() => child.kill(), 500).unref();
  }
}

/** The runner on this Mac, for trying things out: started when somebody needs it, stays after that. */
export async function startLocalRunner(state) {
  const child = spawn(process.execPath, [RUNNER, 'daemon', state], { detached: true, stdio: ['ignore', 'pipe', 'ignore'] });
  await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Refusal('no-runner', 'A helyi szimuláció nem indult el.')), 10000);
    child.stdout.on('data', (d) => { if (String(d).includes('READY')) { clearTimeout(timer); resolve(); } });
    child.on('close', (code) => { clearTimeout(timer); reject(new Refusal('no-runner', `A helyi szimuláció ${code} kóddal leállt.`)); });
  });
  child.stdout.destroy();
  child.unref();
  return child.pid;
}
