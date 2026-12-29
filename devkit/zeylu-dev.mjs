#!/usr/bin/env node
// Zeylu's developer mode on the command line. The same computers, projects, runs and approvals as in the panel and in
// Claude Code.   node devkit/zeylu-dev.mjs sugo
import fs from 'node:fs';
import readline from 'node:readline/promises';
import { parseArgs } from 'node:util';
import { Controller } from './lib/controller.mjs';
import { Auto } from './lib/auto.mjs';
import { explain, ANSWERS } from './lib/decisions.mjs';
import { addProject, removeProject, removeMachine, addSimulation, makePackage, registration } from './lib/setup.mjs';
import { MODES } from './lib/config.mjs';
import { duration } from './lib/report.mjs';
import { STATES } from './runner/jobs.mjs';
import { startPanel } from './panel/server.mjs';

const HELP = `Zeylu fejlesztői mód

  varazslo                      első beállítás a böngészőben, lépésenként
  panel                         vezérlőpanel a böngészőben
  allapot [--friss]             kapcsolat, gép, eszközök, hiányzó előfeltételek
  elonezet                      mit küldene a következő szinkron
  szinkron [--valtozat]         a forrás átküldése (--valtozat: a tesztgépi kézi módosítás külön megmarad)
  forditas [--config Debug|RelWithDebInfo|Release] [--tiszta] [--csomag]
  teszt [kornyezet|gyors|teljes] [--szuro REGEX]
  gpu | hang | bemenet [portable|desktop|driver|lab]
  meres [--jatek|--asztal]      a titkosított átvitel mérése a tesztgép és ez a Mac között
  elokep                        élő próba-munkamenet a böngészőben
  powershell "PARANCS" | cmd "PARANCS"
  futasok | naplo FUTÁS | osszevetes FUTÁS FUTÁS | leallitas [FUTÁS]
  jovahagyas                    a döntésre váró kérések (csak embernek, terminálban)
  figyel [mentes|teljes]        automatikus mód, Ctrl+C-ig
  be | ki                       a fejlesztői mód kapcsolója ezen a Macen
  projekt MAPPA | szimulacio    projekt vagy helyi szimuláció felvétele
  torles gep|projekt AZONOSÍTÓ  engedély visszavonása ezen a Macen
  csomag                        a tesztgépre viendő telepítő elkészítése
  mcp                           hogyan kell bekötni Claude Code-ba

Közös kapcsolók: --gep AZONOSÍTÓ  --projekt AZONOSÍTÓ  --json`;

const { values: o, positionals: [what = 'sugo', ...rest] } = parseArgs({ allowPositionals: true, options: {
  gep: { type: 'string' }, projekt: { type: 'string' }, json: { type: 'boolean' }, friss: { type: 'boolean' }, valtozat: { type: 'boolean' }, config: { type: 'string' }, tiszta: { type: 'boolean' }, csomag: { type: 'boolean' },
  szuro: { type: 'string' }, jatek: { type: 'boolean' }, asztal: { type: 'boolean' }, masodperc: { type: 'string' }, ismetles: { type: 'string' }, port: { type: 'string' }, 'ne-nyisd': { type: 'boolean' },
} });
const controller = new Controller({ name: 'Zeylu fejlesztői mód' });
const { config } = controller;
const target = { machine: o.gep, project: o.projekt };
const say = (...t) => console.log(...t);
const show = (value, text) => say(o.json ? JSON.stringify(value, null, 2) : text());

/** Follows a run: its lines as they come, then what became of it. */
async function follow({ job, machine }) {
  say(`${job.runId}  ${job.title}  (${machine.name}, forrás: ${job.sourceId ?? '–'})`);
  let from = 1;
  const pump = async () => {
    for (;;) {
      const page = await controller.log_(job.runId, { from, limit: 500 });
      for (const l of page.lines) if (!o.json) say(process.stdout.isTTY && l.l && l.l !== 'info' ? `${l.l === 'error' ? '\u001b[31m' : '\u001b[33m'}${l.m}\u001b[0m` : l.m);
      if (page.next === null) { from = page.last + 1; return; }
      from = page.next;
    }
  };
  process.once('SIGINT', async () => { say('\nMegszakítás…'); await controller.cancel(job.runId).catch(() => {}); });
  while (!job.over) {
    ({ job } = await controller.job(job.runId, { waitMs: 1000 }));
    await pump();
    if (job.state === 'needs_decision' && !await decide({ job, machine, project: { id: job.project, name: job.project } })) break;
  }
  await pump();
  show(job, () => `\n${STATES[job.state].toUpperCase()}  ${job.summary ?? ''}\n${job.tests ? `${job.tests.passed} sikeres, ${job.tests.failed} hibás, ${job.tests.skipped} kihagyott teszt\n` : ''}${duration(job.durationMs)}  ${controller.resultDir(job.runId)}`);
  process.exitCode ||= job.state === 'succeeded' ? 0 : 1;
  return job;
}

/** Only a person at a terminal can say yes here. */
async function decide(r) {
  const q = await explain(controller, r);
  say(`\n── ${q.title} ──\n${q.text}\n`);
  if (!process.stdin.isTTY || !process.stdout.isTTY) { say('Ezt csak ember hagyhatja jóvá, a panelen vagy egy terminálablakban.'); process.exitCode = 3; return false; }
  const rl = readline.createInterface({ input: process.stdin, output: process.stdout });
  const answer = (await rl.question(q.kind === 'command' ? `igen / mindig (${ANSWERS.always.toLowerCase()}) / nem: ` : 'igen / nem: ')).trim().toLowerCase();
  rl.close();
  const yes = answer === 'igen' || (q.kind === 'command' && answer === 'mindig');
  await controller.decide({ runId: r.job.runId, approve: yes, always: answer === 'mindig', by: 'terminálban', token: q.token });
  return yes;
}

const start = async (kind, params = {}) => follow(await controller.start({ ...target, kind, params }));
const COMMANDS = {
  sugo: () => say(HELP),
  async varazslo() { return this.panel('#varazslo'); },
  async panel(at = '') {
    const { url, ended } = await startPanel(controller, { port: Number(o.port ?? 0), open: !o['ne-nyisd'], at });
    say(`A panel itt nyílik meg: ${url.replace(/#.*/, '')}\nKilépés: Ctrl+C`);
    await ended;
  },
  async allapot() {
    const s = await controller.status({ ...target, fresh: o.friss });
    show(s, () => {
      if (!s.connected) { process.exitCode = 1; return `✗ ${s.machine.name}: ${s.problem.message}`; }
      const e = s.status.environment;
      return [`✓ ${s.machine.name} – ${s.machine.evidence}, ${s.machine.way}`, `  ${e.system.name} ${e.system.build}, ${e.system.architecture}, ${e.cpu}, ${e.memoryGB} GB`, `  ${s.status.access.text}`, `  ${s.status.desktop.text}`,
        `  Forrás: ${s.current?.sourceId ?? 'még nincs'}${s.current?.label ? ` (${s.current.label})` : ''}`, ...e.tools.map((t) => (t.found ? `  ✓ ${t.title} ${t.version ?? ''}` : `  – ${t.title} hiányzik (${t.neededFor.join(', ')}): ${t.howTo}`))].join('\n');
    });
  },
  async elonezet() {
    const { snapshot: s, plan, problems } = await controller.preview(target);
    show({ sourceId: s.manifest.sourceId, plan, problems, excluded: s.excluded }, () => [`${s.manifest.label} → ${s.manifest.sourceId}`, ...(plan?.changes ?? []).map((c) => `  ${{ added: '+', deleted: '−', modified: '~', renamed: '→' }[c.change]} ${c.path}`), ...(plan?.conflicts ?? []).map((c) => `  ! kézzel módosítva a tesztgépen: ${c.path}`), ...problems.map((p) => `  ! ${p.path}: ${p.problem}`), `${s.excluded.length} fájl itthon marad.`].join('\n'));
  },
  async szinkron() {
    const r = await controller.sync({ ...target, onConflict: o.valtozat ? 'variant' : 'stop' });
    if (r.conflict || (r.job && r.job.state !== 'succeeded')) process.exitCode = 1;
    show({ sourceId: r.snapshot.manifest.sourceId, unchanged: !!r.unchanged, conflict: !!r.conflict, job: r.job }, () => `${r.snapshot.manifest.sourceId}: ${r.unchanged ? 'nincs változás' : r.conflict ? `ütközés, semmit nem írtam felül:\n${r.plan.conflicts.map((c) => `  ${c.path}`).join('\n')}` : r.job.summary}`);
  },
  forditas: () => start('build', { ...(o.config ? { config: o.config } : {}), ...(o.tiszta ? { clean: true } : {}), ...(o.csomag ? { package: true } : {}) }),
  teszt() {
    const suite = { kornyezet: 'environment', gyors: 'quick', teljes: 'full' }[rest[0] ?? 'gyors'];
    if (!suite) throw new Error('A teszt lehet: kornyezet, gyors vagy teljes.');
    return suite === 'environment' ? start('check') : start('test', { suite: o.szuro ? 'target' : suite, ...(o.szuro ? { filter: o.szuro } : {}), ...(o.config ? { config: o.config } : {}) });
  },
  gpu: () => start('gpu'), hang: () => start('audio'), bemenet: () => start('hid', { part: rest[0] ?? 'portable' }),
  async meres() { return follow(await controller.pair({ ...target, kind: 'bench', params: { mode: o.asztal ? 'desktop' : 'game', seconds: Number(o.masodperc ?? 12), repeats: Number(o.ismetles ?? 3) }, onStep: say })); },
  async elokep() { return follow(await controller.pair({ ...target, kind: 'session', params: {}, onStep: say })); },
  powershell: () => start('powershell', { command: rest.join(' ') }), cmd: () => start('cmd', { command: rest.join(' ') }),
  async futasok() { const { jobs } = await controller.list(target); show(jobs, () => jobs.map((j) => `${j.runId}  ${STATES[j.state].padEnd(20)} ${j.title}  ${j.summary ?? ''}`).join('\n') || 'Még nem volt futás.'); },
  async naplo() { for (let from = 1; from !== null;) { const p = await controller.log_(rest[0], { from, limit: 1000 }); for (const l of p.lines) say(`${String(l.n).padStart(6)} ${l.m}`); from = p.next; } },
  async osszevetes() { const r = await controller.compare(rest[0], rest[1]); show(r, () => [r.summary, ...r.metrics.map((m) => `  ${m.regression ? '✗' : ' '} ${m.name}: ${m.before} → ${m.after} ${m.unit}${m.changePercent === null ? '' : ` (${m.changePercent > 0 ? '+' : ''}${m.changePercent}%)`}`)].join('\n')); },
  async leallitas() { if (rest[0]) { const j = await controller.cancel(rest[0]); say(`${j.stateText}: ${j.summary}`); } else { const r = await controller.stopAll(target); say(r.stopped.length ? `Leállítva: ${r.stopped.join(', ')}` : 'Nem futott semmi.'); } },
  async jovahagyas() {
    const { machine, project, jobs } = await controller.list({ ...target, limit: 100 });
    const waiting = jobs.filter((j) => j.state === 'needs_decision');
    if (!waiting.length) { say('Semmi nem vár döntésre.'); return; }
    for (const job of waiting) if (!await decide({ job, machine, project })) return;
  },
  async figyel() {
    const auto = new Auto(controller, { onEvent: (e) => say(`${new Date(e.at).toLocaleTimeString('hu-HU')}  ${e.text}`) });
    auto.start(rest[0] === 'teljes' ? 'full' : 'save', target);
    await new Promise((resolve) => process.once('SIGINT', resolve));
    auto.stop();
  },
  be() { config.change((c) => { c.enabled = true; }); say('A fejlesztői mód bekapcsolva ezen a Macen.'); },
  ki() { config.change((c) => { c.enabled = false; }); say('A fejlesztői mód kikapcsolva. Az MCP-eszközök sem érik el a tesztgépet.'); },
  projekt() { const p = addProject(config, { root: rest[0] ?? '.' }); say(`Projekt: ${p.name} (${p.id}), ${p.root}`); },
  async szimulacio() { const m = await addSimulation(config, { tools: toolsFromEnvironment() }); say(`${m.name} (${m.id}) – az eredményei szimulációként szerepelnek.`); },
  torles() { const [kind, id] = rest; if (kind === 'gep') removeMachine(config, id); else if (kind === 'projekt') removeProject(config, id); else throw new Error('torles gep|projekt AZONOSÍTÓ'); say('Az engedély ezen a Macen visszavonva. A tesztgépen az Eltavolitas.cmd törli a futtatót és a fiókot.'); },
  async csomag() { const p = await makePackage(config); say(`${p.zip}\nSHA-256: ${p.sha256}`); },
  mcp() {
    say(`Bekötés ebbe a projektbe (csak neked):\n\n  ${registration()}\n\nEllenőrzés:\n\n  claude mcp get zeylu-dev\n\nEltávolítás:\n\n  claude mcp remove zeylu-dev\n`);
  },
};
/** A Mac without CMake and Ninja in its path: where they are can be said in the environment. */
function toolsFromEnvironment() { return Object.fromEntries(Object.entries({ cmake: process.env.CMAKE, ninja: process.env.NINJA, opus: process.env.OPUS_SRC }).filter(([, v]) => v && fs.existsSync(v))); }

const command = COMMANDS[what];
if (!command) { say(`Ismeretlen parancs: ${what}\n\n${HELP}`); process.exit(2); }
if (Object.values(MODES).length && Object.keys(toolsFromEnvironment()).length) config.macPolicy(toolsFromEnvironment());
try { await command.call(COMMANDS); } catch (e) {
  if (typeof e.code !== 'string' && !(e instanceof Error)) throw e;
  console.error(o.json ? JSON.stringify({ error: { code: e.code ?? null, message: e.message } }) : `✗ ${e.message}${e.data?.said ? `\n  ${e.data.said}` : ''}`);
  process.exitCode ||= 1;
} finally { controller.close(); }
