// What this computer is and what it has for building and testing: read from the computer itself, nothing assumed.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { ask } from './process.mjs';
import { readJson } from './workspace.mjs';

const WINDOWS = process.platform === 'win32';
const firstLine = (s) => s.split('\n').map((l) => l.trim()).find(Boolean) ?? '';
const version = (s) => s.match(/\d+(?:\.\d+)+/)?.[0] ?? null;
const exists = (p) => { try { fs.accessSync(p); return true; } catch { return false; } };

async function onPath(name) {
  const r = WINDOWS ? await ask('where.exe', [name]) : await ask('/usr/bin/which', [name]);
  return r.ok ? firstLine(r.out) : null;
}

async function tool({ name, title, file = null, args = ['--version'], also = [], neededFor, howTo, read = version }) {
  let at = file && exists(file) ? file : await onPath(name);
  if (!at) at = also.find(exists) ?? null;
  if (!at) return { id: name, title, found: false, version: null, path: null, neededFor, howTo };
  // (npm and the like are .cmd files on Windows: those go through cmd.exe)
  const r = /\.(cmd|bat)$/i.test(at) ? await ask(process.env.ComSpec || 'cmd.exe', [], { line: `/d /s /c ""${at}" ${args.join(' ')}"` }) : await ask(at, args);
  return { id: name, title, found: true, version: read(`${r.out}\n${r.err}`), path: at, neededFor, howTo: null };
}

async function registry(key, value) {
  const r = await ask('reg.exe', ['query', key, '/v', value]);
  return r.ok ? r.out.match(/REG_\w+\s+(.*)$/m)?.[1]?.trim() ?? null : null;
}

async function windowsSystem() {
  const nt = 'HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion';
  const [build, ubr, display, oem, ansi] = await Promise.all([registry(nt, 'CurrentBuildNumber'), registry(nt, 'UBR'), registry(nt, 'DisplayVersion'),
    registry('HKLM\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage', 'OEMCP'), registry('HKLM\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage', 'ACP')]);
  return {
    name: os.version(), display, build: build ? `${build}${ubr ? '.' + parseInt(ubr, 16) : ''}` : os.release(),
    architecture: { AMD64: 'x64', x86_64: 'x64', ARM64: 'arm64', arm64: 'arm64' }[os.machine()] ?? os.machine(),
    runnerArchitecture: process.arch, codePages: { oem: Number(oem) || 852, ansi: Number(ansi) || 1250 },
  };
}

async function macSystem() {
  const r = await ask('/usr/bin/sw_vers');
  const get = (k) => r.out.match(new RegExp(`${k}:\\s*(.*)`))?.[1] ?? null;
  return { name: get('ProductName') ?? os.version(), display: get('ProductVersion'), build: get('BuildVersion') ?? os.release(),
    architecture: os.machine() === 'x86_64' ? 'x64' : os.machine(), runnerArchitecture: process.arch, codePages: { oem: 65001, ansi: 65001 } };
}

const PF86 = process.env['ProgramFiles(x86)'] ?? 'C:\\Program Files (x86)';
const PF = process.env.ProgramFiles ?? 'C:\\Program Files';

async function visualStudio() {
  const vswhere = path.join(PF86, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe');
  const missing = { id: 'msvc', title: 'Visual Studio Build Tools, MSVC x64', found: false, version: null, path: null, neededFor: ['fordítás'],
    howTo: 'Visual Studio Build Tools telepítése a „C++ asztali fejlesztés” összetevővel.' };
  if (!exists(vswhere)) return missing;
  const r = await ask(vswhere, ['-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-format', 'json', '-utf8']);
  let vs = null;
  try { [vs] = JSON.parse(r.out); } catch { /* none */ }
  if (!vs) return missing;
  let msvc = null;
  try { msvc = fs.readFileSync(path.join(vs.installationPath, 'VC', 'Auxiliary', 'Build', 'Microsoft.VCToolsVersion.default.txt'), 'utf8').trim(); } catch { /* unusual install */ }
  return { ...missing, found: true, version: msvc ?? vs.installationVersion, path: vs.installationPath, howTo: null, product: vs.displayName };
}

function windowsKits() {
  const root = path.join(PF86, 'Windows Kits', '10', 'Include');
  let list = [];
  try { list = fs.readdirSync(root).filter((n) => /^10\./.test(n)).sort((a, b) => a.localeCompare(b, 'en', { numeric: true })); } catch { /* no SDK */ }
  const sdk = list.filter((v) => exists(path.join(root, v, 'um', 'windows.h'))).at(-1) ?? null;
  const wdk = list.filter((v) => exists(path.join(root, v, 'km', 'ntddk.h'))).at(-1) ?? null;
  return [
    { id: 'sdk', title: 'Windows SDK', found: !!sdk, version: sdk, path: sdk ? path.join(root, sdk) : null, neededFor: ['fordítás'], howTo: sdk ? null : 'A Visual Studio Build Tools telepítőjében: Windows 11 SDK.' },
    { id: 'wdk', title: 'Windows Driver Kit (WDK)', found: !!wdk, version: wdk, path: wdk ? path.join(root, wdk) : null, neededFor: ['illesztőprogram fordítása'],
      howTo: wdk ? null : 'Csak az illesztőprogram-feladatokhoz kell. A Microsoft WDK-telepítője, a licenc elfogadásával.' },
  ];
}

async function graphics() {
  if (!WINDOWS) {
    const r = await ask('/usr/sbin/system_profiler', ['SPDisplaysDataType', '-json', '-detailLevel', 'mini'], { timeoutMs: 20000 });
    try {
      return JSON.parse(r.out).SPDisplaysDataType.map((g) => ({ name: g.sppci_model ?? g._name, driver: null, virtual: false }));
    } catch { return []; }
  }
  const script = 'Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion,PNPDeviceID,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentRefreshRate | ConvertTo-Json -Compress';
  const r = await ask('powershell.exe', ['-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script], { timeoutMs: 20000 });
  try {
    return [].concat(JSON.parse(r.out)).map((g) => ({ name: g.Name, driver: g.DriverVersion,
      virtual: !/^PCI\\/i.test(g.PNPDeviceID ?? ''), mode: g.CurrentHorizontalResolution ? `${g.CurrentHorizontalResolution}×${g.CurrentVerticalResolution}@${g.CurrentRefreshRate}` : null }));
  } catch { return []; }
}

/** The logged-in desktop, as our own little program on it says (devkit/windows/desk.cpp). Old word is no word. */
export function desktop(state, now = Date.now()) {
  const beat = readJson(path.join(state, 'desk', 'heartbeat.json'));
  if (!beat || now - Date.parse(beat.at) > 15000) return { state: 'none', text: 'Nincs bejelentkezett asztali segéd: a képet és hangot igénylő próbák várnak.' };
  return { state: beat.locked ? 'locked' : beat.interactive ? 'ready' : 'off', session: beat.session ?? null, monitors: beat.monitors ?? [],
    text: beat.locked ? 'Az asztal zárolva van.' : beat.interactive ? 'Az asztal használható a próbákhoz.' : 'Az asztali próbákat a gépen kikapcsolták.' };
}

let last = null;

/** @param tools paths the owner set (policy.tools), before what is found by itself */
export async function probe({ tools = {}, fresh = false } = {}) {
  if (last && !fresh && Date.now() - last.at < 10 * 60000) return last.value;
  const [system, gpus] = await Promise.all([WINDOWS ? windowsSystem() : macSystem(), graphics()]);
  const found = [];
  if (WINDOWS) {
    const vs = await visualStudio();
    const bundled = vs.path ? path.join(vs.path, 'Common7', 'IDE', 'CommonExtensions', 'Microsoft', 'CMake') : null;
    found.push(vs, ...windowsKits(), ...await Promise.all([
      tool({ name: 'cmake', title: 'CMake', file: tools.cmake, also: [...(bundled ? [path.join(bundled, 'CMake', 'bin', 'cmake.exe')] : []), path.join(PF, 'CMake', 'bin', 'cmake.exe')], neededFor: ['fordítás'], howTo: 'winget install Kitware.CMake' }),
      tool({ name: 'ninja', title: 'Ninja', file: tools.ninja, also: bundled ? [path.join(bundled, 'Ninja', 'ninja.exe')] : [], neededFor: ['gyorsabb fordítás'], howTo: 'winget install Ninja-build.Ninja (nélküle NMake fordít)' }),
      tool({ name: 'git', title: 'Git', file: tools.git, also: [path.join(PF, 'Git', 'cmd', 'git.exe')], neededFor: ['fordítás (az Opus forrása)'], howTo: 'winget install Git.Git' }),
      tool({ name: 'node', title: 'Node.js', file: tools.node ?? process.execPath, neededFor: ['futtató', 'szerverpróbák'], howTo: 'winget install OpenJS.NodeJS.LTS' }),
      tool({ name: 'npm', title: 'npm', file: path.join(path.dirname(process.execPath), 'npm.cmd'), neededFor: ['szerverpróbák'], howTo: 'A Node.js része.' }),
      tool({ name: 'makensis', title: 'NSIS', file: tools.makensis, args: ['/VERSION'], also: [path.join(PF86, 'NSIS', 'makensis.exe')], neededFor: ['telepítő készítése'], howTo: 'winget install NSIS.NSIS' }),
      tool({ name: 'python', title: 'Python', file: tools.python, neededFor: ['böngészős próbák'], howTo: 'winget install Python.Python.3.13' }),
    ]));
  } else {
    found.push(...await Promise.all([
      tool({ name: 'clang++', title: 'C++ fordító', neededFor: ['fordítás'], howTo: 'xcode-select --install' }),
      tool({ name: 'cmake', title: 'CMake', file: tools.cmake, neededFor: ['fordítás'], howTo: 'CMake telepítése' }),
      tool({ name: 'ninja', title: 'Ninja', file: tools.ninja, neededFor: ['fordítás'], howTo: 'Ninja telepítése' }),
      tool({ name: 'git', title: 'Git', neededFor: ['fordítás (az Opus forrása)'], howTo: 'xcode-select --install' }),
      tool({ name: 'node', title: 'Node.js', file: process.execPath, neededFor: ['futtató', 'szerverpróbák'], howTo: 'Node.js telepítése' }),
      tool({ name: 'npm', title: 'npm', neededFor: ['szerverpróbák'], howTo: 'A Node.js része.' }),
    ]));
  }
  const python = found.find((t) => t.id === 'python' && t.found);
  if (python) {
    const r = await ask(python.path, ['-c', 'import importlib.metadata as m; print(m.version("playwright"))']);
    found.push({ id: 'playwright', title: 'Playwright', found: r.ok, version: r.ok ? firstLine(r.out) : null, path: null, neededFor: ['böngészős próbák'], howTo: r.ok ? null : 'python -m pip install playwright' });
  }
  const value = { system, cpu: os.cpus()[0]?.model?.trim() ?? null, cores: os.cpus().length, memoryGB: Math.round(os.totalmem() / (1 << 30)), gpus, tools: found, measuredAt: new Date().toISOString() };
  last = { at: Date.now(), value };
  return value;
}

export function freeSpace(dir) {
  try { const s = fs.statfsSync(dir); return { freeGB: Math.round((s.bavail * s.bsize) / 1e8) / 10, totalGB: Math.round((s.blocks * s.bsize) / 1e8) / 10 }; } catch { return null; }
}

/** The environment vcvars64.bat makes, once for each Visual Studio. */
const environments = new Map();
export async function msvcEnvironment(vs, base) {
  const known = environments.get(vs.path + vs.version);
  if (known) return known;
  const bat = path.join(vs.path, 'VC', 'Auxiliary', 'Build', 'vcvars64.bat');
  const r = await ask(process.env.ComSpec || 'cmd.exe', [], { env: base, timeoutMs: 60000, line: `/d /s /c ""${bat}" >nul && chcp 65001 >nul && set"` });
  if (!r.ok) throw new Error('A vcvars64.bat nem futott le.');
  const env = {};
  for (const line of r.out.split('\n')) { const i = line.indexOf('=', 1); if (i > 0) env[line.slice(0, i)] = line.slice(i + 1); }
  env.VSLANG = '1033'; // (the compiler's errors in the form we read)
  environments.set(vs.path + vs.version, env);
  return env;
}
