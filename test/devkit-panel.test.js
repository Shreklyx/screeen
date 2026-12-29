import { describe, it } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import { lab, sleep, NOT_HERE } from './devkit-lab.js';
import { startPanel } from '../devkit/panel/server.mjs';
import { Controller } from '../devkit/lib/controller.mjs';

const raw = (url, { method = 'GET', headers = {}, body = null } = {}) => new Promise((resolve, reject) => {
  const r = http.request(url, { method, headers }, (res) => { let text = ''; res.on('data', (d) => { text += d; }).on('end', () => resolve({ status: res.statusCode, headers: res.headers, text })); });
  r.on('error', reject);
  r.end(body);
});

async function opened(t, controller) {
  const panel = await startPanel(controller, { open: false });
  t.after(() => panel.close());
  const base = panel.url.replace(/#.*/, ''), ticket = panel.url.split('#')[1].split('.')[0];
  const enter = () => raw(`${base}api/enter`, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ ticket }) });
  const { session } = JSON.parse((await enter()).text);
  const call = async (method, op, data = {}, headers = {}) => {
    const q = method === 'GET' ? `?${new URLSearchParams(data)}` : '';
    const r = await raw(`${base}api/${op}${q}`, { method, headers: { 'X-Zeylu-Session': session, 'Content-Type': 'application/json', ...headers }, body: method === 'GET' ? null : JSON.stringify(data) });
    return { status: r.status, ...JSON.parse(r.text) };
  };
  return { base, enter, call, session };
}

describe('devkit panel', { concurrency: 3, skip: NOT_HERE || process.platform === 'win32' }, () => {
  it('opens only to the browser it was opened for', async (t) => {
    const l = await lab(t), p = await opened(t, l.connect());
    assert.equal((await p.enter()).status, 403); // (the key in the address works once)
    const page = await raw(p.base);
    assert.equal(page.status, 200);
    assert.match(page.headers['content-security-policy'], /default-src 'none'/);
    assert.equal((await raw(p.base, { headers: { Host: 'pelda.hu' } })).status, 421);
    assert.equal((await raw(`${p.base}api/state`)).status, 403);
    assert.equal((await p.call('GET', 'state', {}, { 'X-Zeylu-Session': 'x'.repeat(32) })).status, 403);
    assert.equal((await p.call('POST', 'stop', {}, { Origin: 'http://pelda.hu' })).status, 403);
    assert.equal((await p.call('POST', 'stop', {}, { 'Content-Type': 'text/plain' })).status, 415);
    assert.equal((await raw(`${p.base}../../package.json`)).status, 404);
  });

  it('shows the computer and the runs, asks before a command, and stops', async (t) => {
    const l = await lab(t), p = await opened(t, l.connect());
    const s = await p.call('GET', 'state');
    assert.deepEqual([s.status.connected ?? s.status, s.enabled], [true, true]);
    assert.equal((await p.call('POST', 'sync')).state, 'succeeded');
    const r = await p.call('POST', 'run', { kind: 'cmd', params: { command: 'echo a panelről; sleep 20' } });
    assert.equal(r.state, 'needs_decision');
    const q = await p.call('GET', 'decision', { runId: r.runId });
    assert.equal(q.command, 'echo a panelről; sleep 20');
    assert.equal((await p.call('POST', 'decide', { runId: r.runId, approve: true, token: 'más' })).status, 409);
    await p.call('POST', 'decide', { runId: r.runId, approve: true, token: q.token });
    let log = { lines: [] };
    for (let i = 0; i < 100 && !log.lines.some((x) => x.m === 'a panelről'); i++) { await sleep(50); log = await p.call('GET', 'log', { runId: r.runId }); }
    assert.ok(log.lines.some((x) => x.m === 'a panelről'));
    assert.deepEqual((await p.call('POST', 'stop')).stopped, [r.runId]);
    const { job } = await p.call('GET', 'job', { runId: r.runId, wait: 5000 });
    assert.equal(job.state, 'cancelled');
    const off = await p.call('POST', 'enabled', { on: false });
    assert.equal(off.status, 200);
    assert.equal((await p.call('POST', 'sync')).code, 'off');
  });

  it('leads through the first setup from an empty profile, and each step can be taken back', async (t) => {
    const l = await lab(t, { files: { 'CMakeLists.txt': '# üres\n', 'a.txt': '1' } });
    const c = new Controller({ home: path.join(l.dir, 'üres profil') });
    t.after(async () => { await c.ask(c.config.read().machines[0] ?? {}, 'stop.runner', {}, { tries: 1 }).catch(() => {}); c.close(); });
    const p = await opened(t, c);
    let s = await p.call('GET', 'state');
    assert.deepEqual([s.enabled, s.machines, s.projects], [false, [], []]);
    assert.equal((await p.call('POST', 'project', { root: process.env.HOME })).code, 'too-wide');
    assert.equal((await p.call('POST', 'project', { root: l.home })).code, 'no-recipe');
    assert.equal((await p.call('POST', 'project', { root: l.project })).status, 200);
    assert.equal((await p.call('POST', 'hostkey', { address: 'nem; jó', port: 22 })).code, 'bad-address');
    assert.equal((await p.call('POST', 'machine', { address: '127.0.0.1', hostKey: 'akármi' })).code, 'host-key');
    const m = await p.call('POST', 'simulation');
    assert.equal(m.kind, 'simulation');
    await p.call('POST', 'enabled', { on: true });
    s = await p.call('GET', 'state', { fresh: 1 });
    assert.equal(s.status.connected, true, JSON.stringify(s.status.problem));
    assert.equal(s.status.machine.evidence, 'helyi szimuláció');
    assert.equal((await p.call('POST', 'sync')).state, 'succeeded');
    await p.call('POST', 'remove', { project: s.projects[0].id });
    s = await p.call('GET', 'state');
    assert.deepEqual(s.projects, []);
    assert.ok(fs.existsSync(path.join(l.project, 'a.txt'))); // (the project itself is not touched)
  });
});
