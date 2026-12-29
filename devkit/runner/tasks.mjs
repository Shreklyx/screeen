// What may be done on the test computer. These are the approved tasks: they are part of this program (installed by the
// computer's owner), not of the source that is synced – the source cannot change what a task does or what it may.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { JobBlocked, JobFailure } from './jobs.mjs';
import { binaryInfo, channelOf } from './binary.mjs';
import { readJUnit } from './findings.mjs';
import { probe, msvcEnvironment, desktop } from './probe.mjs';
import { hashFile, readJson, writeJson } from './workspace.mjs';
import { windowsProblem } from './names.mjs';
import { deskTest } from './desk.mjs';

const WINDOWS = process.platform === 'win32';
export const CONFIGS = ['Debug', 'RelWithDebInfo', 'Release'];
const exe = (name) => (WINDOWS ? `${name}.exe` : name);
const sha = (text) => crypto.createHash('sha256').update(text).digest('hex');

/** How each kind of project is built. `cmake`: where its CMakeLists.txt is; `control`: what decides how it is built. */
export const RECIPES = {
  // the smallest one: says who compiled it, for what, from which source
  proba: { cmake: '.', long: [], control: [/^CMakeLists\.txt$/] },
  zeylu: {
    cmake: 'native',
    probe: 'devkit/probe',
    long: ['route_test', 'win_timers_test', 'crypto_portable_test'],
    app: 'windows/ScreenShare',
    control: [/(^|\/)CMakeLists\.txt$/, /\.cmake$/, /\.(ps1|cmd|bat|nsi|sh)$/, /(^|\/)package(-lock)?\.json$/, /^scripts\//, /^native\/windows\/(version\.h\.in|app\.rc|app\.manifest)$/],
  },
};
export const recipeOf = (workspace) => RECIPES[workspace.project.recipe] ?? RECIPES.proba;

/* ---- what decides how the program is built: a change of it needs a person's yes ---- */

const controlsFile = (workspace) => path.join(workspace.dir, 'approved-controls.json');

export function controlState(workspace) {
  const recipe = recipeOf(workspace);
  const approved = readJson(controlsFile(workspace), { files: {} }).files;
  const now = {};
  for (const f of workspace.state?.files ?? []) if (recipe.control.some((re) => re.test(f.p))) now[f.p] = f.h;
  const changed = [];
  for (const p of new Set([...Object.keys(approved), ...Object.keys(now)])) {
    if (approved[p] !== now[p]) changed.push({ path: p, change: !approved[p] ? 'added' : !now[p] ? 'deleted' : 'modified', before: approved[p] ?? null, after: now[p] ?? null });
  }
  changed.sort((a, b) => (a.path < b.path ? -1 : 1));
  // `state`: all of them as they are now – the same on another computer that has the same source
  return { changed, sha256: sha(JSON.stringify(changed)), state: sha(JSON.stringify(Object.entries(now).sort(([a], [b]) => (a < b ? -1 : 1)))), first: Object.keys(approved).length === 0, count: Object.keys(now).length, now };
}

export function controlDecision({ workspace }) {
  const { changed, sha256, state, first, count } = controlState(workspace);
  if (!changed.length) return null;
  return { kind: 'control', sha256, state, first, files: changed,
    text: first ? `Első jóváhagyás: ennek a projektnek a fordítását ${count} fájl vezérli.` : `Megváltozott ${changed.length} fájl, amely a fordítást vagy a futtatást vezérli.` };
}

export function approveControls({ workspace, decision }) {
  const state = controlState(workspace);
  if (state.sha256 !== decision.sha256) throw new JobFailure('A fordítás vezérlése közben ismét megváltozott, új jóváhagyás kell.');
  writeJson(controlsFile(workspace), { files: state.now, approvedAt: new Date().toISOString(), by: decision.by });
}

/* ---- building ---- */

export async function toolchain(ctx) {
  const found = await probe({ tools: ctx.jobs.tools });
  const get = (id) => found.tools.find((t) => t.id === id && t.found) ?? null;
  const missing = found.tools.filter((t) => !t.found && t.neededFor.includes('fordítás'));
  if (missing.length) throw new JobBlocked(`A fordításhoz hiányzik: ${missing.map((t) => t.title).join(', ')}.`, missing.map((t) => t.id));
  const env = WINDOWS ? { ...await msvcEnvironment(get('msvc'), ctx.jobs.env) } : { ...ctx.jobs.env };
  const cmake = get('cmake').path, ninja = get('ninja');
  const name = Object.keys(env).find((k) => k.toLowerCase() === 'path') ?? 'PATH';
  env[name] = [path.dirname(cmake), ...(ninja ? [path.dirname(ninja.path)] : []), ...(get('git') ? [path.dirname(get('git').path)] : []), env[name]].join(path.delimiter);
  return { cmake, ctest: path.join(path.dirname(cmake), exe('ctest')), ninja, env, get, found };
}

function needSource(ctx) {
  if (ctx.workspace.unfinished) throw new JobBlocked('A forrás kiírása félbemaradt, előbb újra kell szinkronizálni.', ['source']);
  if (!ctx.workspace.sourceId) throw new JobBlocked('Ezen a gépen még nincs szinkronizált forrás.', ['source']);
}

/** The folder must hold exactly the version it says: a hand-made change there would be built unnoticed. */
export async function checkSource(ctx) {
  needSource(ctx);
  const local = await ctx.workspace.localChanges();
  if (local.length) throw new JobFailure(`A forrás a tesztgépen kézzel módosult (${local.slice(0, 5).map((c) => c.path).join(', ')}${local.length > 5 ? ', …' : ''}). Szinkronizáld újra.`);
}

/** Two projects in one checkout (the program and the little probe) build side by side. */
const parts = (ctx) => {
  const recipe = recipeOf(ctx.workspace);
  const probeOnly = ctx.params.part === 'probe';
  const src = path.join(ctx.src, probeOnly && recipe.probe ? recipe.probe : recipe.cmake);
  const build = ctx.workspace.build(`${probeOnly && recipe.probe ? 'probe-' : ''}${ctx.params.config ?? 'Release'}`);
  return { recipe, src, build, stamp: path.join(build, 'zeylu-stamp.json') };
};

/** This source's Release programs: the ones that are there, or built now. */
export async function ensureBuilt(ctx, tc) {
  try { return await builtPrograms(ctx); } catch (e) { if (!(e instanceof JobBlocked)) throw e; }
  await configure(ctx, tc);
  await build(ctx, tc);
  return builtPrograms(ctx);
}

async function configure(ctx, tc) {
  const { src, build, recipe } = parts(ctx);
  if (!fs.existsSync(path.join(src, 'CMakeLists.txt'))) throw new JobBlocked(`Nincs CMakeLists.txt itt: ${path.relative(ctx.src, src) || '.'}`, ['CMakeLists.txt']);
  if (ctx.params.clean && fs.existsSync(build)) {
    ctx.log(`Tiszta fordítás: ${path.basename(build)} ürítése`);
    fs.rmSync(build, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
  }
  fs.mkdirSync(build, { recursive: true });
  const opus = ctx.jobs.tools?.opus;
  const args = ['-S', src, '-B', build, '-G', tc.ninja || !WINDOWS ? 'Ninja' : 'NMake Makefiles', `-DCMAKE_BUILD_TYPE=${ctx.params.config ?? 'Release'}`,
    ...(tc.ninja ? [`-DCMAKE_MAKE_PROGRAM=${tc.ninja.path}`] : []), ...(WINDOWS ? ['-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl'] : []),
    // (named after its source: a test build is never taken for a released one, and the public updater leaves it alone)
    `-DSS_SOURCE=${ctx.workspace.sourceId}`,
    ...(recipe === RECIPES.zeylu && ctx.params.part !== 'probe' ? ['-DSS_CHANNEL=teszt', `-DFETCHCONTENT_BASE_DIR=${path.join(ctx.workspace.dir, 'deps')}`, ...(opus ? [`-DFETCHCONTENT_SOURCE_DIR_OPUS=${opus}`] : [])] : [])];
  await ctx.must({ file: tc.cmake, args, env: tc.env, cwd: ctx.workspace.dir }, 'A fordítás előkészítése (CMake) nem sikerült.');
}

/** Every program the build made: what it is and its fingerprint. */
async function programs(build) {
  const out = [];
  const walk = (dir, depth) => {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
      const file = path.join(dir, e.name);
      if (e.isDirectory()) { if (depth < 4 && !/^(CMakeFiles|_deps|Testing)$|\.dSYM$/.test(e.name)) walk(file, depth + 1); continue; }
      if (!e.isFile() || (WINDOWS ? !/\.exe$/i.test(e.name) : path.extname(e.name) !== '' || !(fs.statSync(file).mode & 0o100))) continue;
      const info = binaryInfo(file);
      if (info.format) out.push({ file, ...info });
    }
  };
  walk(build, 0);
  return Promise.all(out.map(async ({ file, ...info }) => ({ path: path.relative(build, file).replaceAll('\\', '/'), size: fs.statSync(file).size, sha256: await hashFile(file), ...info })));
}

async function build(ctx, tc) {
  const { build: dir, stamp, recipe } = parts(ctx);
  // (from here on nothing of an earlier build counts)
  fs.rmSync(stamp, { force: true });
  const args = ['--build', dir, '--parallel', ...(ctx.params.targets?.length ? ['--target', ...ctx.params.targets] : [])];
  const r = await ctx.exec({ file: tc.cmake, args, env: tc.env, cwd: ctx.workspace.dir });
  if (r.code !== 0) throw new JobFailure('A fordítás hibás.', r.code);
  await checkSource(ctx); // (nobody touched it meanwhile)
  const list = await programs(dir);
  if (!list.length) throw new JobFailure('A fordítás nem hozott létre programot.');
  const wrong = WINDOWS ? list.filter((p) => p.arch !== 'x64') : [];
  if (wrong.length) throw new JobFailure(`Nem x64 program készült: ${wrong.map((p) => `${p.path} (${p.arch})`).join(', ')}`);
  if (recipe === RECIPES.zeylu && ctx.params.part !== 'probe') {
    // (the app must be a test build: the released one would go to the live server, and be replaced by the next update)
    const isApp = (p) => /(^|\/)ScreenShare\.exe$|\.app\/Contents\/MacOS\/(?!Zeylu$)[^/]+$/.test(p.path);
    const bad = list.find((p) => { p.channel = channelOf(path.join(dir, p.path)); return p.channel === 'kiadott' || (isApp(p) && p.channel !== 'teszt'); });
    if (bad) throw new JobFailure(`Nem tesztváltozat készült: ${bad.path}. A forrásnak ismernie kell a tesztcsatornát (native/core/channel.h, SS_CHANNEL).`);
  }
  const cache = fs.readFileSync(path.join(dir, 'CMakeCache.txt'), 'utf8');
  const compiler = fs.readdirSync(path.join(dir, 'CMakeFiles')).map((n) => path.join(dir, 'CMakeFiles', n, 'CMakeCXXCompiler.cmake')).find((f) => fs.existsSync(f));
  const about = compiler ? fs.readFileSync(compiler, 'utf8') : '';
  const get = (text, re) => text.match(re)?.[1] ?? null;
  const info = {
    sourceId: ctx.workspace.sourceId, runId: ctx.job.runId, config: ctx.params.config ?? 'Release', complete: !ctx.params.targets?.length, finishedAt: new Date().toISOString(),
    compiler: `${get(about, /CMAKE_CXX_COMPILER_ID "([^"]+)"/)} ${get(about, /CMAKE_CXX_COMPILER_VERSION "([^"]+)"/)}`, compilerPath: get(about, /CMAKE_CXX_COMPILER "([^"]+)"/),
    generator: get(cache, /^CMAKE_GENERATOR:INTERNAL=(.*)$/m), sdk: get(cache, /^CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION:.*=(.*)$/m) ?? tc.env.WindowsSDKVersion?.replace(/\\$/, '') ?? null,
    programs: list,
  };
  writeJson(stamp, info);
  await ctx.artifactText('programok.json', JSON.stringify(info, null, 2), 'report');
  const total = list.reduce((n, p) => n + p.size, 0);
  ctx.metric('programok mérete', total, 'bájt', 'lower');
  ctx.log(`${list.length} program, ${info.compiler}, ${[...new Set(list.map((p) => p.arch))].join(', ')}`);
  return info;
}

/** The programs of this very source, unchanged since they were built – or a plain no. */
export async function builtPrograms(ctx) {
  const { stamp, build: dir } = parts(ctx);
  const info = readJson(stamp);
  if (!info) throw new JobBlocked('Ehhez a forráshoz és beállításhoz nincs sikeres fordítás. Korábbi programmal nem tesztelek.', ['build']);
  if (info.sourceId !== ctx.workspace.sourceId) throw new JobBlocked(`A lefordított program egy másik forrásváltozatból való (${info.sourceId}), előbb fordítani kell.`, ['build']);
  for (const p of info.programs) {
    const file = path.join(dir, p.path);
    if (!fs.existsSync(file) || await hashFile(file) !== p.sha256) throw new JobFailure(`A lefordított program megváltozott a fordítás óta: ${p.path}`);
  }
  return { ...info, dir };
}

/* ---- tests ---- */

async function ctest(ctx, tc, { suite, filter = null, quick = false }) {
  const { build: dir, recipe } = parts(ctx);
  const results = path.join(ctx.jobs.dirOf(ctx.job.runId), 'ctest.xml');
  const args = ['--test-dir', dir, '--output-on-failure', '--no-tests=error', '--output-junit', results, '-j', String(quick ? 4 : 2), '--timeout', '900',
    ...(filter ? ['-R', filter] : []), ...(quick && recipe.long.length ? ['-E', `^(${recipe.long.join('|')})$`] : [])];
  fs.rmSync(results, { force: true });
  const r = await ctx.exec({ file: tc.ctest, args, env: { ...tc.env, ZEYLU_SOURCE_ID: ctx.workspace.sourceId, ZEYLU_RUN_ID: ctx.job.runId }, cwd: dir, findErrors: false });
  if (!fs.existsSync(results)) throw new JobFailure('A tesztek nem adtak eredményt.', r.code);
  const cases = readJUnit(fs.readFileSync(results, 'utf8'));
  let t = ctx.tests(cases, suite);
  ctx.log(`${suite}: ${t.passed} sikeres, ${t.failed} hibás, ${t.skipped} kihagyott`);
  // a test that fails now and passes the next time is not good: it is kept, with its first failure
  const failed = cases.filter((c) => c.state === 'failed');
  if (failed.length && ctx.params.repeatFailed) {
    const again = new Set(failed.map((c) => c.name));
    for (let i = 1; i <= ctx.params.repeatFailed && again.size; i++) {
      ctx.log(`Ismétlés ${i}/${ctx.params.repeatFailed}: ${[...again].join(', ')}`);
      fs.rmSync(results, { force: true });
      await ctx.exec({ file: tc.ctest, args: ['--test-dir', dir, '--output-on-failure', '--output-junit', results, '-R', `^(${[...again].map((n) => n.replace(/[^\w-]/g, '.')).join('|')})$`], env: tc.env, cwd: dir, findErrors: false });
      for (const c of fs.existsSync(results) ? readJUnit(fs.readFileSync(results, 'utf8')) : []) {
        if (c.state !== 'passed' || !again.delete(c.name)) continue;
        const first = ctx.job.testCases.find((x) => x.suite === suite && x.name === c.name);
        if (first) first.flaky = true;
      }
    }
  }
  return { failed: failed.length, exitCode: r.code };
}

async function probeProgram(ctx) {
  const info = await builtPrograms(ctx);
  const program = info.programs.find((p) => /(^|\/)zeylu_probe(\.exe)?$/.test(p.path));
  if (!program) throw new JobFailure('A próbaprogram nem készült el.');
  let line = null;
  const r = await ctx.exec({ file: path.join(info.dir, program.path), args: ['--json'], onLine: (text, stream) => { if (stream === 'out' && text.startsWith('{')) line = text; }, findErrors: false });
  let said = null;
  try { said = JSON.parse(line); } catch { /* not what it says */ }
  if (r.code !== 0 || !said) throw new JobFailure('A próbaprogram nem futott le rendesen.', r.code);
  await ctx.artifactText('proba.json', JSON.stringify({ ...said, program }, null, 2), 'report');
  if (said.source !== ctx.workspace.sourceId) throw new JobFailure(`A próbaprogram más forrást mond (${said.source}), mint ami itt van (${ctx.workspace.sourceId}).`);
  return said;
}

/** The server's own packages, exactly the locked ones, once for each lock file. */
export async function nodeModules(ctx, tc) {
  const lock = path.join(ctx.src, 'package-lock.json');
  const npm = tc.get('npm');
  if (!npm) throw new JobBlocked('Az npm nincs a gépen, a szerverpróbák nem futnak.', ['npm']);
  const mark = path.join(ctx.src, 'node_modules', '.zeylu-lock');
  const want = await hashFile(lock);
  if (!fs.existsSync(mark) || fs.readFileSync(mark, 'utf8') !== want) {
    await ctx.must(WINDOWS ? { file: process.env.ComSpec || 'cmd.exe', line: `/d /s /c ""${npm.path}" ci --no-audit --no-fund"`, env: tc.env } : { file: npm.path, args: ['ci', '--no-audit', '--no-fund'], env: tc.env }, 'A függőségek telepítése (npm ci) nem sikerült.');
    fs.writeFileSync(mark, want);
  }
}

async function nodeTests(ctx, tc) {
  await nodeModules(ctx, tc);
  const results = path.join(ctx.jobs.dirOf(ctx.job.runId), 'node.xml');
  const files = fs.readdirSync(path.join(ctx.src, 'test')).filter((n) => n.endsWith('.test.js')).sort().map((n) => path.join('test', n));
  await ctx.exec({ file: process.execPath, args: ['--test', '--test-reporter=spec', '--test-reporter-destination=stdout', '--test-reporter=junit', `--test-reporter-destination=${results}`, ...files], env: tc.env, findErrors: false });
  if (!fs.existsSync(results)) throw new JobFailure('A szerverpróbák nem adtak eredményt.');
  const t = ctx.tests(readJUnit(fs.readFileSync(results, 'utf8')), 'szerver');
  ctx.log(`szerver: ${t.passed} sikeres, ${t.failed} hibás, ${t.skipped} kihagyott`);
  return t;
}

function judgeTests(ctx) {
  const t = ctx.job.tests;
  const flaky = ctx.job.testCases.filter((c) => c.flaky);
  if (!t || !t.total) throw new JobFailure('Egyetlen teszt sem futott le.');
  const summary = `${t.passed} sikeres, ${t.failed} hibás, ${t.skipped} kihagyott teszt.`;
  if (!t.failed) return summary;
  const first = ctx.job.testCases.find((c) => c.state === 'failed');
  const steady = t.failed - flaky.length;
  throw new JobFailure(`${summary}${flaky.length ? ` Ebből ${flaky.length} ingadozó (az ismétlés átment, de az első hiba megmaradt): ${flaky.map((c) => c.name).join(', ')}.` : ''}`
    + ` ${steady ? 'Első hibás teszt' : 'Első hiba'}: ${first.name}${first.message ? ` – ${first.message.split('\n').filter(Boolean).slice(-3).join(' | ')}` : ''}`, 1);
}

/* ---- installer, symbols, checksums ---- */

async function pack(ctx, tc) {
  const recipe = recipeOf(ctx.workspace);
  const info = await builtPrograms(ctx);
  const main = info.programs.find((p) => p.path.replace(/\.exe$/i, '') === recipe.app);
  if (!main) throw new JobBlocked('Ennek a projektnek ezen a rendszeren nincs telepíthető programja.', ['app']);
  const label = ctx.workspace.sourceId.replace(/[^\w.-]/g, '-');
  const made = [await ctx.artifact(path.join(info.dir, main.path), { name: `Zeylu-teszt-${label}.exe`, kind: 'program' })];
  const pdb = path.join(info.dir, main.path.replace(/\.exe$/i, '.pdb'));
  if (fs.existsSync(pdb)) made.push(await ctx.artifact(pdb, { name: `Zeylu-teszt-${label}.pdb`, kind: 'symbols' }));
  const nsis = tc.get('makensis');
  if (nsis) {
    const out = path.join(ctx.artifacts, `Zeylu-teszt-telepito-${label}.exe`);
    fs.mkdirSync(ctx.artifacts, { recursive: true });
    await ctx.must({ file: nsis.path, args: ['/V2', '/INPUTCHARSET', 'UTF8', '/DVERSION=2.2.0', '/DCHANNEL=teszt', `/DEXE=${path.join(info.dir, main.path)}`, `/DOUT=${out}`, path.join(ctx.src, 'native', 'windows', 'installer.nsi')] }, 'A telepítő készítése nem sikerült.');
    made.push(await ctx.artifact(out, { kind: 'installer' }));
  } else ctx.log('Az NSIS nincs a gépen: telepítő most nem készül.', { level: 'warning' });
  await ctx.artifactText('SHA256SUMS.txt', made.map((m) => `${m.sha256}  ${m.name}`).join('\n') + '\n', 'checksums');
  return `${made.length} fájl a csomagban, ${nsis ? 'telepítővel' : 'telepítő nélkül (nincs NSIS)'}.`;
}

/* ---- commands a person approved word for word ---- */

function commandDecision(shell) {
  return ({ params, workspace }) => ({ kind: 'command', shell, text: params.command, cwd: params.cwd || '.', project: workspace.project.id, sha256: commandId(shell, params) });
}
export const commandId = (shell, params) => sha(JSON.stringify([shell, params.command, params.cwd || '.']));

async function runCommand(ctx, shell) {
  needSource(ctx);
  const cwd = ctx.params.cwd ? ctx.workspace.resolve(ctx.params.cwd) : ctx.src;
  if (!fs.existsSync(cwd)) throw new JobFailure('A megadott munkakönyvtár nem létezik.');
  const dir = ctx.jobs.dirOf(ctx.job.runId);
  const stand = ctx.jobs.interpreters?.[shell]; // (the simulation has neither of the two: it says what ran instead)
  let options;
  if (stand) {
    ctx.log(`Szimuláció: ${shell} helyett ${stand[0]} futtatja.`, { level: 'warning' });
    options = { file: stand[0], args: [...stand.slice(1), ctx.params.command] };
  } else if (!WINDOWS) throw new JobBlocked(`A(z) ${shell} csak Windowson futtatható.`, [shell]);
  else if (shell === 'cmd') {
    // (a file: more than one line, and none of the quoting surprises of a command line)
    const file = path.join(dir, 'parancs.cmd');
    fs.writeFileSync(file, `@echo off\r\nchcp 65001 >nul\r\n${ctx.params.command.replace(/\r?\n/g, '\r\n')}\r\nexit /b %errorlevel%\r\n`);
    options = { file: process.env.ComSpec || 'cmd.exe', line: `/d /s /c ""${file}""` };
  } else {
    const file = path.join(dir, 'parancs.ps1');
    fs.writeFileSync(file, `\ufeff[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)\r\n$OutputEncoding = [Console]::OutputEncoding\r\n${ctx.params.command.replace(/\r?\n/g, '\r\n')}\r\n$zeyluOk = $?\r\nif ($LASTEXITCODE) { exit $LASTEXITCODE }\r\nif (-not $zeyluOk) { exit 1 }\r\nexit 0\r\n`);
    options = { file: 'powershell.exe', args: ['-NoLogo', '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', file] };
  }
  const r = await ctx.exec({ ...options, cwd, title: `${shell}> ${ctx.params.command.split('\n')[0]}${ctx.params.command.includes('\n') ? ' …' : ''}`, findErrors: shell === 'powershell' });
  ctx.job.exitCode = r.code;
  if (r.code !== 0) throw new JobFailure(`A parancs ${r.code} kóddal tért vissza.`, r.code);
  return 'A parancs 0 kóddal lefutott.';
}

/* ---- the kinds of run ---- */

const configOf = (p) => p.config ?? 'Release';
const suites = { probe: 'próbaprogram', quick: 'gyors', full: 'teljes', target: 'célzott' };

export const KINDS = {
  sync: {
    title: () => 'Szinkronizálás', uses: { src: 'write' }, minutes: 15,
    async run(ctx) {
      const { manifest, onConflict } = ctx.params;
      return ctx.step('apply', 'Forrás kiírása és ellenőrzése', async () => {
        const saved = [];
        const r = await ctx.workspace.apply(manifest, { onConflict, log: (t) => ctx.log(t), stopped: () => !!ctx.stopped,
          keep: async (p, file) => { saved.push(p); await ctx.artifact(file, { name: `valtozat-${p.replaceAll('/', '+')}`, kind: 'variant' }); } });
        ctx.job.sourceId = r.sourceId;
        if (saved.length) await ctx.artifactText('valtozat.json', JSON.stringify({ kept: saved, before: ctx.job.replaced ?? null, sourceId: r.sourceId }, null, 2), 'variant');
        return `${r.written} fájl kiírva, ${r.deleted} törölve.${saved.length ? ` ${saved.length} kézzel módosított fájl külön változatként megmaradt.` : ''}`;
      });
    },
  },
  check: {
    title: () => 'Környezet ellenőrzése', uses: { src: 'read', build: true }, minutes: 15, approval: controlDecision, approved: approveControls,
    async run(ctx) {
      ctx.params.part = 'probe';
      const env = await ctx.step('environment', 'A gép és a fejlesztőeszközök felmérése', async () => {
        const p = await probe({ tools: ctx.jobs.tools, fresh: true });
        ctx.log(`${p.system.name} ${p.system.display ?? ''} (${p.system.build}), ${p.system.architecture}, ${p.cpu}`);
        for (const t of p.tools) ctx.log(t.found ? `✓ ${t.title} ${t.version ?? ''}` : `– hiányzik: ${t.title} (${t.neededFor.join(', ')})`, { level: t.found ? 'info' : 'warning' });
        await ctx.artifactText('kornyezet.json', JSON.stringify(p, null, 2), 'report');
        return p;
      });
      needSource(ctx);
      const tc = await toolchain(ctx);
      const said = await ctx.step('probe', 'Próbaprogram fordítása és futtatása', async () => { await checkSource(ctx); await configure(ctx, tc); await build(ctx, tc); return probeProgram(ctx); });
      ctx.tests([{ name: 'zeylu_probe', seconds: 0, state: 'passed' }], 'próbaprogram');
      return `${env.system.name} ${env.system.build}, ${said.architecture} program ${said.compiler} fordítóval, azonosítója: ${said.id}.`;
    },
  },
  configure: {
    title: (p) => `Beállítás (${configOf(p)})`, uses: { src: 'read', build: true }, minutes: 20, approval: controlDecision, approved: approveControls,
    async run(ctx) {
      const tc = await toolchain(ctx);
      await ctx.step('configure', `CMake, x64 ${configOf(ctx.params)}`, async () => { await checkSource(ctx); await configure(ctx, tc); });
      return 'A fordítókörnyezet beállítva.';
    },
  },
  build: {
    title: (p) => `Fordítás (${configOf(p)}${p.clean ? ', tiszta' : ''})`, uses: { src: 'read', build: true }, minutes: 60, approval: controlDecision, approved: approveControls,
    async run(ctx) {
      const tc = await toolchain(ctx);
      const started = Date.now();
      await ctx.step('configure', 'Beállítás', async () => { await checkSource(ctx); await configure(ctx, tc); });
      const info = await ctx.step('build', 'Fordítás', () => build(ctx, tc));
      ctx.metric('fordítási idő', (Date.now() - started) / 1000, 's', 'lower');
      const packed = ctx.params.package ? await ctx.step('package', 'Telepítő, szimbólumok, ellenőrzőösszegek', () => pack(ctx, tc)) : null;
      return `${info.programs.length} program, ${info.compiler}, ${[...new Set(info.programs.map((p) => p.arch))].join('/')} ${info.config}.${packed ? ` ${packed}` : ''}`;
    },
  },
  test: {
    title: (p) => `Teszt (${suites[p.suite ?? 'quick']}${p.filter ? `: ${p.filter}` : ''})`, uses: { src: 'read', build: true }, minutes: 60, approval: controlDecision, approved: approveControls,
    async run(ctx) {
      const { suite = 'quick', filter = null } = ctx.params;
      if (suite === 'probe') ctx.params.part = 'probe';
      const tc = await toolchain(ctx);
      await ctx.step('binaries', 'A programok azonosítása', async () => { await checkSource(ctx); await builtPrograms(ctx); });
      if (suite === 'probe') await ctx.step('probe', 'Próbaprogram', () => probeProgram(ctx));
      await ctx.step('ctest', 'Natív tesztek', () => ctest(ctx, tc, { suite: 'natív', filter, quick: suite === 'quick' }));
      if (suite === 'full' && recipeOf(ctx.workspace) === RECIPES.zeylu) await ctx.step('node', 'Szerver- és webes tesztek', () => nodeTests(ctx, tc));
      return judgeTests(ctx);
    },
  },
  // the automatic ways: "on save" builds what changed and runs the quick tests, "full" starts clean and runs everything
  pipeline: {
    title: (p) => (p.full ? 'Teljes ellenőrzés' : 'Mentés utáni ellenőrzés'), uses: { src: 'read', build: true }, minutes: 120, approval: controlDecision, approved: approveControls,
    async run(ctx) {
      const { full = false } = ctx.params;
      const tc = await toolchain(ctx);
      if (full) ctx.params.clean = true;
      await ctx.step('configure', 'Beállítás', async () => { await checkSource(ctx); await configure(ctx, tc); });
      const started = Date.now();
      await ctx.step('build', 'Fordítás', () => build(ctx, tc));
      ctx.metric('fordítási idő', (Date.now() - started) / 1000, 's', 'lower');
      await ctx.step('ctest', 'Natív tesztek', () => ctest(ctx, tc, { suite: 'natív', quick: !full }));
      if (full && recipeOf(ctx.workspace) === RECIPES.zeylu) {
        await ctx.step('node', 'Szerver- és webes tesztek', () => nodeTests(ctx, tc));
        if (WINDOWS) await ctx.step('package', 'Csomag', () => pack(ctx, tc));
      }
      return judgeTests(ctx);
    },
  },
  powershell: { title: () => 'PowerShell-parancs', uses: { src: 'read', command: true }, minutes: 30, approval: commandDecision('powershell'), run: (ctx) => ctx.step('command', 'PowerShell', () => runCommand(ctx, 'powershell')) },
  cmd: { title: () => 'CMD-parancs', uses: { src: 'read', command: true }, minutes: 30, approval: commandDecision('cmd'), run: (ctx) => ctx.step('command', 'CMD', () => runCommand(ctx, 'cmd')) },
  gpu: { title: () => 'GPU- és képpróba', uses: { src: 'read', desk: true }, minutes: 60, run: (ctx) => deskTest(ctx, 'gpu', { builtPrograms, desktop }) },
  audio: { title: () => 'Hangpróba', uses: { src: 'read', desk: true }, minutes: 60, run: (ctx) => deskTest(ctx, 'audio', { builtPrograms, desktop }) },
  hid: {
    title: (p) => ({ portable: 'Bemenet: hordozható tesztek', desktop: 'Bemenet: tesztablak', driver: 'Illesztőprogram fordítása', lab: 'Illesztőprogram-labor' }[p.part ?? 'portable']),
    uses: { src: 'read', build: true, desk: true }, minutes: 60, approval: controlDecision, approved: approveControls,
    async run(ctx) {
      const part = ctx.params.part ?? 'portable';
      if (part === 'portable') {
        const tc = await toolchain(ctx);
        await ctx.step('binaries', 'A programok azonosítása', async () => { await checkSource(ctx); await builtPrograms(ctx); });
        await ctx.step('ctest', 'HID-leíró, riport, billentyűkiosztás, egér, kontroller', () => ctest(ctx, tc, { suite: 'bemenet', filter: '^(hid_|input_|keys_|vinput_|local_mouse_)' }));
        return judgeTests(ctx);
      }
      if (part === 'desktop') return deskTest(ctx, 'hid', { builtPrograms, desktop });
      const found = await probe({ tools: ctx.jobs.tools, fresh: true });
      if (part === 'driver') {
        const wdk = found.tools.find((t) => t.id === 'wdk');
        if (!wdk?.found) throw new JobBlocked('Az illesztőprogram fordításához a Windows Driver Kit (WDK) kell, ez nincs a gépen. A többi feladatot nem érinti.', ['wdk']);
        const tc = await toolchain(ctx);
        const out = path.join(ctx.workspace.dir, 'build', 'vinput');
        await ctx.step('driver', 'Illesztőprogram fordítása és INF-ellenőrzés', () => ctx.must({ file: 'powershell.exe', args: ['-NoLogo', '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', path.join(ctx.src, 'native', 'windows', 'vinput', 'build.ps1'), '-Out', out], env: tc.env }, 'Az illesztőprogram fordítása hibás.'));
        for (const n of fs.readdirSync(out).filter((n) => /\.(sys|inf|cat|pdb)$/i.test(n))) await ctx.artifact(path.join(out, n), { kind: 'driver' });
        return 'Az illesztőprogram lefordult. Ez még nem igazolja, hogy telepíthető: az aláírás és a betöltés külön próba.';
      }
      if (ctx.jobs.policy?.allow?.driverLab !== true) throw new JobBlocked('Az illesztőprogram betöltéséhez a tulajdonos által kijelölt, visszaállítható laborgép kell. Ez a gép nem az.', ['driver-lab']);
      throw new JobBlocked('A laborpróbához megfelelően aláírt illesztőprogram kell; ilyen aláírás nincs beállítva.', ['driver-signature']);
    },
  },
};

/** Names the build itself would make that Windows cannot hold – told before the sync, not by a broken build. */
export const nameProblem = windowsProblem;
