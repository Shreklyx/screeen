// The two programs the test computer needs, made here on the Mac from the kit's own source with mingw-w64.
import fs from 'node:fs';
import path from 'node:path';
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { fileURLToPath } from 'node:url';
import { Refusal } from '../runner/wire.mjs';

const run = promisify(execFile);
const SOURCE = fileURLToPath(new URL('../windows', import.meta.url));
export const HELPERS = ['ZeyluFejlesztoi.exe', 'zeylu-job.exe'];

const compilerAt = (name) => ['/opt/homebrew/bin', '/usr/local/bin', '/usr/bin'].map((d) => path.join(d, name)).find((p) => fs.existsSync(p)) ?? null;

/** Compiles both into `out`. */
export async function makeHelpers(out) {
  const [cxx, rc] = ['x86_64-w64-mingw32-g++', 'x86_64-w64-mingw32-windres'].map(compilerAt);
  if (!cxx || !rc) throw new Refusal('no-helper', 'A tesztgép segédprogramjához a Macen a mingw-w64 fordító kell: brew install mingw-w64');
  fs.mkdirSync(out, { recursive: true });
  const at = (name) => path.join(out, name), src = (name) => path.join(SOURCE, name);
  const flags = ['-std=c++17', '-O2', '-s', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-static'];
  try {
    await run(rc, ['-c', '65001', '-I', '.', 'app.rc', '-O', 'coff', '-o', at('app.o')], { cwd: SOURCE, timeout: 60000 });
    await Promise.all([
      run(cxx, [...flags, '-municode', '-mwindows', '-o', at(HELPERS[0]), src('desk.cpp'), src('rules.cpp'), path.join(SOURCE, '..', '..', 'native', 'core', 'json.cpp'), at('app.o'), '-lbcrypt', '-lwtsapi32', '-lshcore', '-lcomctl32'], { timeout: 120000 }),
      run(cxx, [...flags, '-o', at(HELPERS[1]), src('job.cpp')], { timeout: 120000 }),
    ]);
  } catch (e) {
    throw new Refusal('no-helper', `A tesztgép segédprogramja nem fordult le: ${String(e.stderr || e.message).trim().split('\n').slice(0, 3).join(' ').slice(0, 400)}`);
  } finally { fs.rmSync(at('app.o'), { force: true }); }
  return HELPERS.map(at);
}
