// What a person is asked before a run goes on: the exact command and where it runs, or what changed in the files that
// decide how the program is built. The whole difference is put into a file as well, to be read in peace.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { STATES } from '../runner/jobs.mjs';

const CHANGE = { added: 'új', modified: 'módosult', deleted: 'törölve' };
const SHELL = { powershell: 'PowerShell', cmd: 'CMD' };

function difference(file) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'zeylu-diff-'));
  try {
    const a = path.join(dir, 'a'), b = path.join(dir, 'b');
    fs.writeFileSync(a, file.beforeText ?? '');
    fs.writeFileSync(b, file.afterText ?? '');
    try { execFileSync('/usr/bin/diff', ['-u', '-L', `jóváhagyott/${file.path}`, '-L', `új/${file.path}`, a, b], { encoding: 'utf8', maxBuffer: 16 << 20 }); return ''; } catch (e) { return e.stdout ?? ''; }
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
}

export async function explain(controller, { machine, project, job }) {
  const d = job.decision;
  const where = `Gép: ${machine.name} (${machine.id})\nProjekt: ${project.name}`;
  if (d.kind === 'command') {
    return { kind: 'command', token: d.sha256, title: `${SHELL[d.shell]}-parancs futtatása`, text: `Futhat ez a ${SHELL[d.shell]}-parancs?\n${where}\nMunkakönyvtár: ${d.cwd === '.' ? 'a projekt mappája' : d.cwd}\n\n${d.text}`, command: d.text, files: [], file: null };
  }
  const { files } = await controller.ask(machine, 'control.state', { project: project.id, contents: true });
  const diffs = files.map((f) => ({ path: f.path, change: CHANGE[f.change], diff: difference(f) }));
  const file = controller.config.path('jovahagyas', `${job.runId}.diff`);
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, diffs.map((x) => x.diff || `(${x.change}: ${x.path})\n`).join('\n'));
  const list = diffs.map((x) => `• ${x.path} (${x.change})`);
  const lines = diffs.length <= 3 && !d.first ? '\n\n' + diffs.map((x) => x.diff).join('\n').split('\n').slice(0, 60).join('\n') : '';
  return { kind: 'control', token: d.sha256, title: d.first ? 'A fordítás vezérlésének első jóváhagyása' : 'Megváltozott a fordítás vezérlése',
    text: `${d.text}\n${where}\nForrásváltozat: ${job.sourceId}\n\n${list.slice(0, 40).join('\n')}${list.length > 40 ? `\n… és még ${list.length - 40}` : ''}${lines}\n\nA teljes eltérés: ${file}\n\nFuthat a(z) „${job.title}” ezekkel?`,
    command: null, files: diffs, file };
}

export const ANSWERS = { once: 'Igen, most', always: 'Igen, és ezt a parancsot máskor se kérdezd', no: 'Nem' };
export const waitingText = (job) => `${STATES.needs_decision}: ${job.decision?.text ?? ''}`;
