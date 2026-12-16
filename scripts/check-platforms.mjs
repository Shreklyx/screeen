import { existsSync, readFileSync } from 'node:fs';
import { platform, arch, release } from 'node:os';
import { spawnSync } from 'node:child_process';
import { resolve } from 'node:path';
import { chdir } from 'node:process';
// Resolve relative to the project, even when launched from another directory.
chdir(resolve(import.meta.dirname, '..'));
const required = ['native/windows/inject.cpp','native/windows/main.cpp','native/mac/inject_mac.mm','native/mac/capture_mac.mm','native/windows/CMakeLists.txt','native/mac/CMakeLists.txt','native/common/input.h'];
let bad = 0;
for (const path of required) { const ok = existsSync(path); console.log(`${ok ? 'OK' : 'MISSING'} ${path}`); if (!ok) bad++; }
const win = readFileSync('native/windows/inject.cpp','utf8');
const mac = readFileSync('native/mac/inject_mac.mm','utf8');
for (const [label, ok] of [['Windows SendInput backend',win.includes('SendInput(')],['macOS Quartz input backend',mac.includes('CGEventPost(')]]) { console.log(`${ok?'OK':'MISSING'} ${label}`); if (!ok) bad++; }
console.log(`Host: ${platform()} ${arch()} ${release()}`);
for (const command of ['cmake','node']) { const p = spawnSync(command,['--version'],{encoding:'utf8'}); console.log(`${p.status === 0?'OK':'UNAVAILABLE'} ${command}${p.status===0 ? ': '+p.stdout.split('\n')[0] : ''}`); }
console.log('NOTE: Source checks are NOT native builds or two-computer gaming tests.');
console.log('NOTE: Physical mouse device identity cannot be reused by SendInput or Raw Input.');
process.exitCode = bad ? 1 : 0;
