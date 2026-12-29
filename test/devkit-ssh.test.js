// The real way to a test computer – OpenSSH with a pinned host key and an account that can start one program – against
// a server of this test's own: on 127.0.0.1, with keys made for it, gone at the end.
import { describe, it } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import { lab, approved, finished, refusal, sleep } from './devkit-lab.js';
import { Controller } from '../devkit/lib/controller.mjs';
import { sshArguments, startLocalRunner } from '../devkit/lib/link.mjs';
import { addMachine, addProject, askHostKey, makeKey, removeMachine } from '../devkit/lib/setup.mjs';

const SSHD = '/usr/sbin/sshd', MAIN = path.join(import.meta.dirname, '..', 'devkit', 'runner', 'main.mjs');
const freePort = () => new Promise((resolve) => { const s = net.createServer().listen(0, '127.0.0.1', () => { const { port } = s.address(); s.close(() => resolve(port)); }); });

async function server(t, l) {
  const dir = path.join(l.dir, 'ssh');
  fs.mkdirSync(dir);
  const key = (name) => { execFileSync('/usr/bin/ssh-keygen', ['-q', '-t', 'ed25519', '-N', '', '-C', 'proba', '-f', path.join(dir, name)]); return fs.readFileSync(path.join(dir, `${name}.pub`), 'utf8').trim().split(' ').slice(0, 2).join(' '); };
  const hostKey = key('gep');
  const { publicKey } = await makeKey({ file: path.join(dir, 'mac'), keychain: false });
  key('idegen');
  fs.writeFileSync(path.join(dir, 'authorized_keys'), `${publicKey}\n`);
  const port = await freePort();
  fs.writeFileSync(path.join(dir, 'config'), [`Port ${port}`, 'ListenAddress 127.0.0.1', `HostKey "${dir}/gep"`, `AuthorizedKeysFile "${dir}/authorized_keys"`, `PidFile "${dir}/pid"`, 'StrictModes no', 'UsePAM no', 'PasswordAuthentication no', 'KbdInteractiveAuthentication no', 'PermitTTY no', 'DisableForwarding yes',
    `ForceCommand "${process.execPath}" "${MAIN}" bridge "${l.state}"`].join('\n') + '\n');
  const child = spawn(SSHD, ['-D', '-e', '-f', path.join(dir, 'config')], { stdio: 'ignore' });
  t.after(() => child.kill());
  for (let i = 0; i < 100; i++) { if (await new Promise((r) => { const s = net.connect(port, '127.0.0.1', () => { s.destroy(); r(true); }).on('error', () => r(false)); })) break; await sleep(30); }
  return { dir, port, hostKey, user: os.userInfo().username, identity: path.join(dir, 'mac'), stop: () => child.kill() };
}

describe('devkit over SSH', { concurrency: 3, skip: process.platform === 'darwin' && fs.existsSync(SSHD) ? false : 'a Mac OpenSSH-kiszolgálójával' }, () => {
  it('is set up from nothing: project, identity compared, computer added, checked, removed', async (t) => {
    const l = await lab(t, { files: { 'CMakeLists.txt': '# üres\n', 'a.txt': '1' } }), s = await server(t, l);
    await startLocalRunner(l.state);
    const c = new Controller({ home: path.join(l.dir, 'új profil') });
    t.after(() => c.close());
    await assert.rejects(c.status(), refusal('off'));
    c.config.change((x) => { x.enabled = true; });
    await assert.rejects(c.status(), refusal('no-project'));
    addProject(c.config, { root: l.project, name: 'Próba', id: 'p' });
    await assert.rejects(c.status(), refusal('no-machine'));
    const asked = await askHostKey({ address: '127.0.0.1', port: s.port });
    assert.equal(asked.fingerprint, execFileSync('/usr/bin/ssh-keygen', ['-lf', path.join(s.dir, 'gep.pub')], { encoding: 'utf8' }).split(' ')[1]);
    const added = await addMachine(c.config, { address: '127.0.0.1', port: s.port, user: s.user, hostKey: asked.hostKey, identity: s.identity });
    assert.equal(added.machine.id, 'szimulacio-teszt');
    const status = await c.status();
    assert.equal(status.connected, true, status.problem?.message);
    assert.match(status.machine.way, /OpenSSH/);
    assert.equal((await c.sync()).job.state, 'succeeded');
    assert.equal(fs.readFileSync(path.join(l.src, 'a.txt'), 'utf8'), '1');
    removeMachine(c.config, added.machine.id);
    await assert.rejects(c.status(), refusal('no-machine'));
    assert.deepEqual(fs.readdirSync(c.home).filter((n) => /key|ed25519/.test(n)), []); // (no key is kept in the settings)
  });

  const overSsh = async (t, change = {}) => {
    const l = await lab(t), s = await server(t, l);
    await startLocalRunner(l.state);
    const c = l.connect();
    const link = { type: 'ssh', address: '127.0.0.1', port: s.port, user: s.user, hostKey: s.hostKey, alias: 'zeylu-proba', identity: s.identity, ...change(s) };
    c.config.change((x) => { x.machines[0].link = link; });
    return { l, s, c, link };
  };

  it('does not talk to a computer with another key, nor lets another key in', async (t) => {
    const other = await overSsh(t, (s) => ({ hostKey: fs.readFileSync(path.join(s.dir, 'idegen.pub'), 'utf8').split(' ').slice(0, 2).join(' ') }));
    await assert.rejects(other.c.sync(), refusal('host-key'));
    assert.ok(!fs.readFileSync(path.join(other.l.state, 'runner.log'), 'utf8').includes('kapcsolat:'));
    const stranger = await overSsh(t, (s) => ({ identity: path.join(s.dir, 'idegen') }));
    await assert.rejects(stranger.c.sync(), refusal('ssh-auth'));
    const gone = await overSsh(t, () => ({}));
    gone.s.stop();
    await sleep(200);
    await assert.rejects(gone.c.sync(), refusal('ssh-refused'));
    assert.equal((await gone.c.status()).problem.code, 'ssh-refused');
  });

  it('starts nothing but the runner\'s way in, and mends a broken connection', async (t) => {
    const { l, c, link } = await overSsh(t, () => ({}));
    assert.equal((await c.sync()).job.state, 'succeeded');
    const known = path.join(c.home, 'known_hosts');
    spawnSync('/usr/bin/ssh', [...sshArguments(link, known), 'touch', path.join(l.dir, 'betort.txt')], { input: '', timeout: 8000 });
    assert.equal(fs.existsSync(path.join(l.dir, 'betort.txt')), false);
    const r = await approved(c, { command: 'for i in 1 2 3 4 5 6; do echo sor $i; sleep 0.15; done' });
    c.links.get(r.machine.id).child.kill('SIGKILL');
    const done = await finished(c, r);
    assert.equal(done.state, 'succeeded');
    const { lines } = await c.log_(r.job.runId, { stream: 'out' });
    assert.deepEqual(lines.map((x) => x.m), [1, 2, 3, 4, 5, 6].map((i) => `sor ${i}`));
  });
});
