#!/usr/bin/env node
// On the test computer:  node main.mjs daemon STATE_DIR [POLICY]   the runner itself (a service there)
//                        node main.mjs bridge STATE_DIR            what the owner's SSH connection starts – nothing else
//                        node main.mjs hello STATE_DIR             does it answer? (the setup asks)
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';
import { Decoder, encode, PROTOCOL } from './wire.mjs';
import { Service, listen, bridge, pipeName, VERSION } from './service.mjs';

const [mode, state, policy = null] = process.argv.slice(2);
if (!state || !['daemon', 'bridge', 'hello'].includes(mode)) {
  console.error('Használat: node main.mjs daemon|bridge|hello MAPPA [ENGEDÉLYEK]');
  process.exit(2);
}
if (mode === 'hello') {
  const socket = net.connect(pipeName(state));
  const end = (code, text) => { console.log(text); process.exit(code); };
  setTimeout(() => end(1, 'A futtató nem válaszolt.'), 5000).unref();
  const decoder = new Decoder();
  socket.on('error', () => end(1, 'A futtató nem fut.'));
  socket.on('connect', () => socket.write(encode({ secret: fs.readFileSync(path.join(state, 'link', 'secret'), 'utf8') }) + encode({ id: 1, op: 'hello', params: { protocol: PROTOCOL, name: 'telepítő' } })));
  socket.on('data', (d) => { for (const m of decoder.push(d)) end(m.ok ? 0 : 1, m.ok ? JSON.stringify(m.result) : m.error.message); });
  await new Promise(() => {});
}
if (mode === 'bridge') process.exit(await bridge(path.resolve(state)));

const file = path.join(state, 'runner.log');
const log = (text) => {
  try {
    if (fs.existsSync(file) && fs.statSync(file).size > 4 << 20) fs.renameSync(file, `${file}.1`);
    fs.appendFileSync(file, `${new Date().toISOString()} ${text}\n`);
  } catch { /* the disk may be full: the work goes on */ }
};
process.on('uncaughtException', (e) => { log(`váratlan hiba: ${e.stack}`); process.exit(1); });

// one runner for one folder: whoever starts a second one at the same moment gets the first
const pidFile = path.join(state, 'pid');
const answers = () => new Promise((resolve) => { const s = net.connect(pipeName(state)); s.once('connect', () => { s.destroy(); resolve(true); }).once('error', () => resolve(false)); });
for (;;) {
  try { fs.writeFileSync(pidFile, String(process.pid), { flag: 'wx' }); break; } catch (e) {
    if (e.code !== 'EEXIST') throw e;
    if (await answers()) { console.log('READY'); process.exit(0); }
    let age = Infinity;
    try { age = Date.now() - fs.statSync(pidFile).mtimeMs; process.kill(Number(fs.readFileSync(pidFile, 'utf8')), 0); } catch { age = Infinity; }
    if (age < 5000) await new Promise((r) => setTimeout(r, 100)); // (it is just starting)
    else fs.rmSync(pidFile, { force: true });
  }
}
process.on('exit', () => { try { if (fs.readFileSync(pidFile, 'utf8') === String(process.pid)) fs.rmSync(pidFile); } catch { /* gone */ } });
const service = new Service({ state: path.resolve(state), policy, log });
const server = await listen(service);
log(`a futtató elindult (${VERSION}, ${service.machine.name})`);
console.log('READY');
let ending = false;
const end = () => {
  if (ending) return;
  ending = true;
  service.close();
  server.close();
  log('a futtató leáll');
  setTimeout(() => process.exit(0), 4000).unref();
  const wait = setInterval(() => { if (!service.jobs.contexts.size) { clearInterval(wait); process.exit(0); } }, 50);
};
process.on('SIGTERM', end).on('SIGINT', end);
// (as a Windows service it is told to stop by its input closing)
if (process.env.ZEYLU_SERVICE) process.stdin.on('end', end).resume();
