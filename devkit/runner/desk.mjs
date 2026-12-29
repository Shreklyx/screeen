// Tests that need the logged-in desktop (a real picture, sound, input) cannot run from a service. The owner's little
// program on that desktop (devkit/windows/desk.cpp) starts them there: it takes only a test of this list, only a
// program with the fingerprint named here, and only while its owner has the desktop tests switched on.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { JobBlocked, JobFailure } from './jobs.mjs';
import { readJson, writeJson } from './workspace.mjs';

export const DESK_TESTS = {
  gpu: { title: 'Kép: rögzítés, kódolás, dekódolás, megjelenítés', program: 'zeylu_gputest', minutes: 10 },
  audio: { title: 'Hang: rendszerhang, mikrofon, szinkron', program: 'zeylu_audiotest', minutes: 10 },
  hid: { title: 'Bemenet a tesztablakban', program: 'zeylu_gputest', minutes: 10 },
};

export async function deskTest(ctx, test, { builtPrograms, desktop }) {
  const about = DESK_TESTS[test];
  const state = ctx.jobs.stateDir;
  return ctx.step(test, about.title, async () => {
    const seat = desktop(state);
    if (seat.state !== 'ready') throw new JobBlocked(`${seat.text} A próba bejelentkezett, feloldott Windows-asztalt igényel, bekapcsolt asztali próbákkal.`, ['desktop']);
    const info = await builtPrograms(ctx);
    const program = info.programs.find((p) => p.path.split('/').at(-1).replace(/\.exe$/i, '') === about.program);
    if (!program) throw new JobBlocked(`Ebben a fordításban nincs ${about.program} tesztprogram.`, [about.program]);
    const dir = path.join(state, 'desk');
    const id = ctx.job.runId;
    const out = path.join(dir, 'out', id);
    fs.mkdirSync(path.join(dir, 'requests'), { recursive: true });
    fs.mkdirSync(out, { recursive: true });
    // (a random name nobody can prepare an answer for)
    const nonce = crypto.randomBytes(16).toString('hex');
    const request = path.join(dir, 'requests', `${id}.json`);
    writeJson(request, { runId: id, nonce, test, program: path.join(info.dir, program.path), sha256: program.sha256, args: ['--test', test, '--run', id, '--out', out, ...(ctx.params.args ?? [])], minutes: about.minutes });
    const log = path.join(out, 'log.txt'), done = path.join(out, 'done.json');
    let read = 0;
    const pump = () => {
      let text;
      try { text = fs.readFileSync(log, 'utf8'); } catch { return; }
      const end = text.lastIndexOf('\n') + 1;
      if (end > read) ctx.log(text.slice(read, end).trimEnd(), { stream: 'out' });
      read = Math.max(read, end);
    };
    ctx.onStop = () => fs.writeFileSync(path.join(out, 'stop'), '');
    try {
      const started = Date.now();
      for (;;) {
        await new Promise((r) => setTimeout(r, 200));
        pump();
        ctx.check();
        const r = readJson(done);
        if (r) {
          if (r.nonce !== nonce) throw new JobFailure('Az asztali próba válasza nem ehhez a kéréshez tartozik.');
          for (const n of fs.readdirSync(out)) if (/\.(json|csv|png|txt)$/i.test(n) && n !== 'done.json') await ctx.artifact(path.join(out, n), { name: `${test}-${n}`, kind: 'evidence' });
          const result = readJson(path.join(out, 'result.json'));
          for (const [name, m] of Object.entries(result?.metrics ?? {})) ctx.metric(name, m.value, m.unit, m.better);
          if (result?.cases?.length) ctx.tests(result.cases, about.title);
          if (r.refused) throw new JobBlocked(`A tesztgép asztali segédje nem indította el: ${r.refused}`, ['desktop']);
          if (r.exitCode !== 0) throw new JobFailure(result?.summary ?? `A próba ${r.exitCode} kóddal ért véget.`, r.exitCode);
          return result?.summary ?? 'A próba lefutott.';
        }
        if (desktop(state).state === 'none') throw new JobBlocked('Az asztali segéd közben leállt vagy a felhasználó kijelentkezett.', ['desktop']);
        if (Date.now() - started > (about.minutes + 1) * 60000) throw new JobFailure('Az asztali próba nem adott eredményt a megadott időn belül.');
      }
    } finally {
      ctx.onStop = null;
      fs.rmSync(request, { force: true });
    }
  });
}
