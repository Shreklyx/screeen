// Runs that need two computers: this one (the Mac, next to its user) and the test computer. Here a server of the same
// source is started for this run alone – its own port, its own password, its own empty data folder –, one computer
// shares, the other watches, both with the programs built from this very source. The room's key goes from one to the
// other over the developers' connection and is never written down.
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import dgram from 'node:dgram';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawn } from 'node:child_process';
import { JobBlocked, JobFailure } from './jobs.mjs';
import { builtPrograms, checkSource, toolchain, nodeModules, ensureBuilt, controlDecision, approveControls } from './tasks.mjs';

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const FIXTURE = 'native/tests/data/test.h265';

/* ---- one half: ss-cli shares or watches ---- */

export const CIPHERS = ['aegis-128l', 'aes-128-gcm', 'chacha20-poly1305'];
const ROUTES = { auto: [], direct: ['--no-relay'], relay: ['--relay'], tcp: ['--tcp'] };

/** The measuring client's command line – from a fixed set of choices, nothing is passed through. */
export function peerArguments({ role, files, server, seconds, picture = 'hevc', fps = 60, kbps = 0, route = 'auto', cipher = 'auto', kind = 'remote', sound = 'none', guests = 0, fixture }, { password, code }) {
  if (!ROUTES[route]) throw new JobFailure(`Ismeretlen útvonal: ${route}`);
  if (cipher !== 'auto' && !CIPHERS.includes(cipher)) throw new JobFailure(`Ismeretlen titkosítási mód: ${cipher}`);
  const both = ['--device-key', files.key, '--trust-file', files.trusted, '--device-name', role === 'host' ? 'Próba-megosztó' : 'Próba-néző', '--server', server, '--seconds', String(seconds), '--kind', kind, ...ROUTES[route], ...(cipher === 'auto' ? [] : ['--aead', cipher])];
  if (role === 'host') {
    return ['host', ...both, '--password', password, '--fps', String(fps), '--log-viewers', ...(picture === 'hevc' ? ['--hevc', fixture, ...(kbps ? ['--kbps', String(kbps)] : [])] : ['--pattern', '--bars']),
      ...(sound === 'none' ? [] : ['--tone', '--audio', sound]), ...(guests ? ['--invite', `0:20:${guests}`] : [])];
  }
  return ['view', ...both, '--code', code, ...(picture === 'hevc' ? ['--verify-hevc', fixture] : ['--verify-pattern', '--bars']), ...(sound === 'none' ? [] : ['--verify-tone', ...(sound === 'opus' ? ['--opus'] : [])])];
}

const cliOf = (info) => {
  const p = info.programs.find((x) => /(^|\/)ss-cli(\.exe)?$/.test(x.path));
  if (!p) throw new JobBlocked('Ebben a fordításban nincs ss-cli.', ['ss-cli']);
  return path.join(info.dir, p.path);
};

/** Runs the client; what it reports about itself comes back. The room's code goes to `tell`, not into the log. */
async function client(ctx, info, params, secret, tell = () => {}) {
  const seen = { result: null, viewers: null, stats: null, sent: null };
  const say = (text) => {
    if (text.startsWith('CODE ')) { tell({ code: text.slice(5).trim() }); ctx.log('CODE •••'); return; }
    if (text.startsWith('INVITE ')) { tell({ invite: text.split(' ')[1] }); ctx.log('INVITE •••'); return; }
    if (text.startsWith('RESULT ')) seen.result = JSON.parse(text.slice(7));
    else if (text.startsWith('SENT ')) seen.sent = text;
    else if (text.startsWith('EVENT {')) {
      let e;
      try { e = JSON.parse(text.slice(6)); } catch { return; }
      if (e.type === 'viewers') { const [v] = e.list ?? e.viewers ?? []; if (v) seen.viewers = { ...seen.viewers, ...v }; return; }
      if (e.type === 'view-stats') { seen.stats = e; return; }
    }
    ctx.log(text, { stream: 'out' });
  };
  // (two devices that know each other: made for this run, gone with it)
  const dir = path.join(ctx.jobs.dirOf(ctx.job.runId), 'kulcs');
  fs.mkdirSync(dir, { recursive: true, mode: 0o700 });
  const files = { key: path.join(dir, 'eszkoz'), trusted: path.join(dir, 'ismert') };
  try {
    fs.writeFileSync(files.key, Buffer.from(secret.device, 'base64'), { mode: 0o600 });
    fs.writeFileSync(files.trusted, `${secret.other} a pár\n`, { mode: 0o600 });
    const args = peerArguments({ ...params, files, fixture: path.join(ctx.src, FIXTURE) }, secret);
    const r = await ctx.exec({ file: cliOf(info), args, title: `ss-cli ${args.join(' ').replace(/(--(?:password|code) )\S+/g, '$1•••')}`, onLine: say, quiet: true, findErrors: false });
    return { ...seen, exitCode: r.code };
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
}

/** Two device identities that trust each other. @returns [the sharer's secret part, the viewer's] */
export function identities() {
  const make = () => {
    const { privateKey, publicKey } = crypto.generateKeyPairSync('x25519');
    return { device: Buffer.from(privateKey.export({ format: 'jwk' }).d, 'base64url').toString('base64'), pub: Buffer.from(publicKey.export({ format: 'jwk' }).x, 'base64url').toString('base64') };
  };
  const a = make(), b = make();
  return [{ device: a.device, other: b.pub }, { device: b.device, other: a.pub }];
}

const PEER = {
  title: (p) => (p.role === 'host' ? 'Páros próba: megosztó' : 'Páros próba: néző'), uses: { src: 'read' }, minutes: 45,
  async run(ctx) {
    await ctx.step('binaries', 'A programok azonosítása', () => checkSource(ctx));
    const info = await builtPrograms(ctx);
    return ctx.step('client', ctx.params.role === 'host' ? 'Megosztás' : 'Nézés', async () => {
      const r = await client(ctx, info, ctx.params, ctx.secret, (what) => ctx.tell(what));
      ctx.tell({ result: r });
      if (r.exitCode !== 0) throw new JobFailure(`A próbaprogram ${r.exitCode} kóddal ért véget.`, r.exitCode);
      return 'A párja szerint haladt.';
    });
  },
};

/* ---- both halves, from the Mac ---- */

async function freePort(host, udp = false) {
  if (udp) {
    const s = dgram.createSocket('udp4');
    await new Promise((resolve, reject) => { s.once('error', reject); s.bind(0, host, resolve); });
    const { port } = s.address();
    await new Promise((r) => s.close(r));
    return port;
  }
  const s = net.createServer();
  await new Promise((resolve, reject) => { s.once('error', reject); s.listen(0, host, resolve); });
  const { port } = s.address();
  await new Promise((r) => s.close(r));
  return port;
}

/** This computer's address as the other one sees it: the one its packets would leave from. */
async function addressTowards(machine) {
  if (machine.link.type === 'local') return '127.0.0.1';
  const s = dgram.createSocket('udp4');
  try {
    await new Promise((resolve, reject) => { s.once('error', reject); s.connect(9, machine.link.address, resolve); });
    return s.address().address;
  } catch { throw new JobBlocked(`Nincs hálózati út a tesztgép felé (${machine.name}).`, ['network']); } finally { s.close(); }
}

export function describeInterface(address) {
  if (address === '127.0.0.1') return 'ugyanaz a gép';
  const [name] = Object.entries(os.networkInterfaces()).find(([, list]) => list.some((a) => a.address === address)) ?? [null];
  const [a, b] = address.split('.').map(Number);
  return `${name ?? '?'}${a === 100 && b >= 64 && b < 128 ? ' (Tailscale)' : ''}`;
}

/** Two computers prove what the weaker of them does: a pair with a simulation in it is one. */
const together = (a, b) => ({ id: `${a.id}+${b.id}`, name: `${a.name} és ${b.name}`, kind: ['simulation', 'virtual', 'physical'].find((k) => [a.kind, b.kind].includes(k)) });

export async function openPair(ctx, { Controller }) {
  const home = ctx.jobs.policy.peerHome;
  if (!home) throw new JobBlocked('Ez a futtató nem indíthat páros próbát: csak a Mac saját futtatója.', ['peer']);
  const controller = new Controller({ home, name: 'páros próba' });
  try {
    const { machine } = controller.config.target({ machine: ctx.params.peer, project: ctx.job.project });
    const status = await controller.status({ machine: machine.id, project: ctx.job.project });
    ctx.job.machine = together(machine, ctx.machine);
    if (!status.connected) throw new JobBlocked(status.problem.message, [status.problem.code]);
    if (status.current?.sourceId !== ctx.workspace.sourceId) throw new JobBlocked(`A két gépen nem ugyanaz a forrás van (${machine.name}: ${status.current?.sourceId ?? 'semmi'}, itt: ${ctx.workspace.sourceId}).`, ['source']);
    // both halves are built first (at the same time), the other one as a run of its own
    const theirs = status.current.builds.some((b) => b.config === 'Release' && !b.probe && b.current) ? null : await controller.start({ machine: machine.id, project: ctx.job.project, kind: 'build', params: {} });
    if (theirs?.job.state === 'needs_decision') throw new JobBlocked(`A fordítás jóváhagyásra vár itt: ${machine.name} (${theirs.job.runId}).`, ['approval']);
    const tc = await toolchain(ctx);
    const info = await ensureBuilt(ctx, tc);
    await nodeModules(ctx, tc);
    if (theirs) {
      ctx.log(`Fordítás itt: ${machine.name} (${theirs.job.runId})`);
      let job = theirs.job;
      while (!job.over) { ctx.check(); job = await controller.waitFor(machine, job.runId, 3000); }
      if (job.state !== 'succeeded') throw new JobFailure(`A fordítás nem sikerült itt: ${machine.name}. ${job.summary}`);
    }
    const host = await addressTowards(machine);
    const port = await freePort(host), direct = await freePort(host, true);
    const password = crypto.randomBytes(18).toString('base64url');
    const data = path.join(ctx.jobs.dirOf(ctx.job.runId), 'szerver');
    fs.mkdirSync(data, { recursive: true });
    const env = { ...ctx.jobs.env, HOST: host, PORT: String(port), DIRECT_PORT: String(direct), HOST_PASSWORD: password, ROOM_SECRET: crypto.randomBytes(32).toString('hex'), DATA_DIR: data, TRUST_PROXY: '0' };
    let up = null;
    const server = ctx.background({ file: process.execPath, args: ['server/server.js'], env, title: `a próba saját kiszolgálója (${host}:${port})` }, (text) => ctx.log(`[szerver] ${text}`));
    server.done.then((r) => { up = false; if (!r.stopped) ctx.log('A próba kiszolgálója leállt.', { level: 'error' }); });
    const url = `http://${host}:${port}`;
    for (let i = 0; i < 100 && up === null; i++) {
      try { if ((await fetch(`${url}/healthz`)).ok) up = true; } catch { await sleep(100); }
    }
    if (!up) throw new JobFailure('A próba kiszolgálója nem indult el.');
    const close = async () => { controller.close(); await server.stop(); fs.rmSync(data, { recursive: true, force: true }); };
    return { controller, machine, info, url, host, port, password, close };
  } catch (e) { controller.close(); throw e; }
}

/** Starts the other computer's half. @returns { code(), result(), stop() } */
async function otherHalf(ctx, pair, params, secret) {
  const { controller, machine } = pair;
  const { job } = await controller.ask(machine, 'job.start', { key: crypto.randomUUID(), kind: 'peer', project: ctx.job.project, params: { ...params, of: ctx.job.runId }, secret });
  const poll = async (want, ms) => {
    for (const end = Date.now() + ms; Date.now() < end;) {
      ctx.check();
      const r = await controller.ask(machine, 'job.private', { runId: job.runId, waitMs: 300 });
      if (r.told?.[want] !== undefined) return r.told[want];
      if (r.over) throw new JobFailure(`A másik gépen a próba véget ért: ${r.summary}`);
    }
    throw new JobFailure('A másik gép nem válaszolt a próba közben.');
  };
  return {
    runId: job.runId, code: () => poll('code', 30000), invite: () => poll('invite', 30000), result: (ms) => poll('result', ms),
    stop: () => controller.ask(machine, 'job.cancel', { runId: job.runId, by: 'a pár vége' }).catch(() => {}),
  };
}

/* ---- the measurement ---- */

const num = (v) => (typeof v === 'number' && Number.isFinite(v) ? Math.round(v * 100) / 100 : null);

/** What one try gave: only what was measured; nothing measured is null, never 0. */
export function readings({ view, host }, { seconds, fps }) {
  const r = view.result ?? {}, v = host.viewers ?? {};
  const frames = (r.hevcFrames || 0) + (r.frames || 0);
  return {
    ok: view.exitCode === 0 && host.exitCode === 0 && frames > 0, cipher: r.aead || null, path: view.stats?.path ?? v.path ?? null,
    frames, fps: num(frames / Math.max(1, seconds - (num(r.firstFrameMs) ?? 0) / 1000)), wanted: fps, firstFrameMs: num(r.firstFrameMs),
    latP50: num(r.latMedian), latP95: num(r.latP95), latP99: num(r.latP99), maxGap: num(r.maxGap), skips: num(r.skips),
    audioArrivalP95: num(r.audioArrivalP95), avArrivalAgeDifferenceP95: num(r.avArrivalAgeDifferenceP95), opusConcealed: r.opusPackets ? num(r.opusConcealed) : null,
    lossRaw: num(v.lossRaw), loss: num(v.loss), qdMax: num(v.qdMax), droppedVideo: num(v.droppedVideo), droppedAudio: num(v.droppedAudio), inputMs: num(v.inputMs), inputProcUs: num(v.inputProcUs?.p95 ?? v.inputProcUs),
    kbps: num(r.bytes && seconds ? (r.bytes * 8) / 1000 / seconds : null),
  };
}

const median = (list) => { const s = list.filter((x) => x !== null).sort((a, b) => a - b); return s.length ? s[Math.floor((s.length - 1) / 2)] : null; };

/** Several tries of each setting, side by side. Within the spread of the measurement nothing wins. */
export function judge(cases, by = 'latP95') {
  const rows = cases.map((c) => {
    const good = c.tries.filter((t) => t.ok), values = good.map((t) => t[by]).filter((x) => x !== null);
    const mid = Object.fromEntries(Object.keys(c.tries[0] ?? {}).filter((k) => typeof c.tries[0][k] === 'number' || good.some((t) => typeof t[k] === 'number')).map((k) => [k, median(good.map((t) => t[k] ?? null))]));
    return { ...c, good: good.length, of: c.tries.length, usable: good.length === c.tries.length && values.length > 0, value: median(values), spread: values.length ? Math.max(...values) - Math.min(...values) : null, median: mid, cipher: good[0]?.cipher ?? null, path: good[0]?.path ?? null };
  });
  const usable = rows.filter((r) => r.usable).sort((a, b) => a.value - b.value);
  const [best] = usable;
  const ties = best ? usable.filter((r) => r !== best && r.value - best.value <= Math.max(best.spread, r.spread)).map((r) => r.name) : [];
  return { rows, best: best?.name ?? null, ties, by };
}

const LABEL = { auto: 'automatikus', direct: 'közvetlen UDP', relay: 'UDP-relé', tcp: 'WebSocket/TCP' };

export function pairKinds(late) {
  return {
    peer: PEER,
    bench: {
      title: (p) => `Átvitel mérése (${p.mode === 'desktop' ? 'asztal' : 'játék'})`, uses: { src: 'read', build: true, desk: true }, minutes: 120, approval: controlDecision, approved: approveControls,
      async run(ctx) {
        const { mode = 'game', routes = ['auto', 'direct', 'relay', 'tcp'], ciphers = ['auto'], direction = 'to-mac', seconds = 12, repeats = 3, kbps = mode === 'game' ? 20000 : 30000, fps = 60 } = ctx.params;
        const pair = await ctx.step('pair', 'A két gép összekapcsolása', async () => { await checkSource(ctx); return openPair(ctx, await late()); });
        try {
          const names = { to: direction === 'to-mac' ? ctx.machine.name : pair.machine.name, from: direction === 'to-mac' ? pair.machine.name : ctx.machine.name };
          const network = describeInterface(pair.host);
          const cases = routes.flatMap((route) => ciphers.map((cipher) => ({ name: `${LABEL[route]}${cipher === 'auto' ? '' : `, ${cipher}`}`, route, cipher, tries: [] })));
          await ctx.step('measure', `${names.from} → ${names.to}, ${network}`, async () => {
            const total = cases.length * repeats;
            let n = 0;
            for (let i = 0; i < repeats; i++) {
              // (the order turns every round: what drifts meanwhile does not always hit the same one)
              for (const c of [...cases.slice(i % cases.length), ...cases.slice(0, i % cases.length)]) {
                ctx.progress(n++, total, c.name);
                const params = { server: pair.url, picture: 'hevc', fps, kbps, route: c.route, cipher: c.cipher, kind: mode === 'game' ? 'gaming' : 'remote', sound: mode === 'game' ? 'opus' : 'flac' };
                const t = await one(ctx, pair, params, direction, seconds);
                c.tries.push(t);
                ctx.log(`${c.name} ${i + 1}/${repeats}: ${t.ok ? '' : 'HIBÁS, '}p50 ${t.latP50 ?? '–'} ms, p95 ${t.latP95 ?? '–'} ms, p99 ${t.latP99 ?? '–'} ms, ${t.fps ?? '–'} kép/s, ${t.cipher ?? 'nincs titkosítási adat'}`, { level: t.ok ? 'info' : 'error' });
              }
            }
          });
          const verdict = judge(cases);
          await ctx.artifactText('meres.json', JSON.stringify({ machines: names, network, mode, direction, seconds, repeats, fps, kbps, where: 'a képkocka megérkezése a nézőhöz, dekódolás és kirajzolás előtt; a két gép órája közti eltérés becsült', ...verdict }, null, 2), 'measurement');
          for (const r of verdict.rows) for (const [k, unit, better] of [['latP95', 'ms', 'lower'], ['latP99', 'ms', 'lower'], ['fps', 'kép/s', 'higher'], ['maxGap', 'ms', 'lower'], ['audioArrivalP95', 'ms', 'lower']]) if (typeof r.median[k] === 'number') ctx.metric(`${r.name}: ${k}`, r.median[k], unit, better);
          ctx.tests(verdict.rows.map((r) => ({ name: r.name, seconds: seconds * repeats, state: r.usable ? 'passed' : 'failed', ...(r.usable ? {} : { message: `${r.good}/${r.of} próba sikerült` }) })), 'útvonalak');
          if (!verdict.best) throw new JobFailure('Egyik beállítás sem működött végig.');
          const best = verdict.rows.find((r) => r.name === verdict.best);
          return `Leggyorsabb a kipróbáltak közül ezen a géppáron (${names.from} → ${names.to}, ${network}): ${best.name}, p95 ${best.value} ms${best.cipher ? `, ${best.cipher}` : ''}.${verdict.ties.length ? ` A mérés szórásán belül döntetlen: ${verdict.ties.join(', ')}.` : ''}${pair.host === '127.0.0.1' ? ' Mindkét fél ugyanazon a gépen futott: ez a mérőláncot igazolja, két gép sebességét nem.' : ''}`;
        } finally { await pair.close(); }
      },
    },
    session: {
      title: () => 'Élő próba-munkamenet', uses: { src: 'read', build: true }, minutes: 90, approval: controlDecision, approved: approveControls,
      async run(ctx) {
        const { minutes = 30 } = ctx.params;
        const pair = await ctx.step('pair', 'A két gép összekapcsolása', async () => { await checkSource(ctx); return openPair(ctx, await late()); });
        let half = null, front = null;
        try {
          return await ctx.step('session', `Megosztás innen: ${pair.machine.name}`, async () => {
            const params = { role: 'host', server: pair.url, seconds: minutes * 60, picture: 'bars', fps: 60, kind: 'screen', sound: 'flac', guests: 2 }; // (a room to watch, by an invitation: the browser needs neither pairing nor an account)
            const [mine] = identities();
            half = await otherHalf(ctx, pair, params, { ...mine, password: pair.password });
            const invite = await half.invite();
            // (a page may use its keys only on https or on this very computer: a door on 127.0.0.1 to the same server)
            let port = pair.port;
            if (pair.host !== '127.0.0.1') {
              front = net.createServer((s) => { const to = net.connect(pair.port, pair.host); s.pipe(to).pipe(s); s.on('error', () => to.destroy()); to.on('error', () => s.destroy()); });
              await new Promise((resolve, reject) => { front.once('error', reject); front.listen(0, '127.0.0.1', resolve); });
              port = front.address().port;
            }
            const link = `http://localhost:${port}/#${invite}`;
            ctx.tell({ link });
            if (ctx.params.open !== false) spawn('/usr/bin/open', [link], { stdio: 'ignore' }).on('error', () => {});
            ctx.log('A próba-munkamenet megnyílt a böngészőben. A futás leállításával zárul.');
            ctx.progress(0, 1, 'nyitva');
            const end = Date.now() + minutes * 60000;
            while (Date.now() < end) { await sleep(500); ctx.check(); }
            return `${minutes} perc után lezárult.`;
          });
        } finally { front?.close(); await half?.stop(); await pair.close(); }
      },
    },
  };
}

async function one(ctx, pair, params, direction, seconds) {
  const [host, viewer] = identities();
  host.password = pair.password;
  if (direction === 'to-mac') {
    const half = await otherHalf(ctx, pair, { ...params, role: 'host', seconds: seconds + 4 }, host);
    try {
      const view = await client(ctx, pair.info, { ...params, role: 'view', seconds }, { ...viewer, code: await half.code() });
      return readings({ view, host: await half.result((seconds + 20) * 1000) }, { seconds, fps: params.fps });
    } finally { await half.stop(); }
  }
  let code = null;
  const mine = client(ctx, pair.info, { ...params, role: 'host', seconds: seconds + 6 }, host, (what) => { code ??= what.code ?? null; });
  while (code === null) { ctx.check(); await sleep(50); }
  const half = await otherHalf(ctx, pair, { ...params, role: 'view', seconds }, { ...viewer, code });
  try {
    const view = await half.result((seconds + 30) * 1000);
    return readings({ view, host: await mine }, { seconds, fps: params.fps });
  } finally { await half.stop(); await mine.catch(() => {}); }
}
