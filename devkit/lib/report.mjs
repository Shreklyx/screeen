// A run told to people, and two runs side by side.
export const EVIDENCE = { physical: 'fizikai eszköz', virtual: 'virtuális gép', simulation: 'helyi szimuláció' };
const RESULT = { succeeded: 'Sikeres', failed: 'Hibás', blocked: 'Blokkolt', cancelled: 'Megszakítva', timed_out: 'Időtúllépés', running: 'Fut', waiting: 'Várakozik', needs_decision: 'Emberi döntést kér' };

export const duration = (ms) => (ms < 1000 ? `${Math.round(ms)} ms` : ms < 90000 ? `${(ms / 1000).toFixed(1).replace('.', ',')} s` : `${Math.floor(ms / 60000)} perc ${Math.round((ms % 60000) / 1000)} s`);
const when = (iso) => (iso ? new Date(iso).toLocaleString('hu-HU', { dateStyle: 'short', timeStyle: 'medium' }) : '–');
export const amount = (v, unit) => (unit === 'bájt' ? (v >= 1e6 ? `${(v / 1e6).toFixed(1)} MB` : `${Math.round(v / 1e3)} kB`) : `${Number.isInteger(v) ? v : v.toFixed(2)}${unit ? ` ${unit}` : ''}`).replace('.', ',');

export function markdown(job) {
  const rows = [
    ['Eredmény', `**${RESULT[job.state]}**${job.stale ? ' (elavult: a forrás azóta változott)' : ''}`],
    ['Feladat', job.title],
    ['Gép', `${job.machine.name} (${job.machine.id})`],
    ['Bizonyíték', `${EVIDENCE[job.machine.kind]}, ${job.origin === 'auto' ? 'automatikus' : 'kézi'} indítás`],
    ['Forrásváltozat', job.sourceId ?? '–'],
    ['Futás', job.runId],
    ['Kezdés – befejezés', `${when(job.startedAt)} – ${when(job.finishedAt)} (${duration(job.durationMs)})`],
    ['Kilépési kód', job.exitCode ?? '–'],
    ...(job.tests ? [['Tesztek', `${job.tests.passed} sikeres, ${job.tests.failed} hibás, ${job.tests.skipped} kihagyott`]] : []),
  ];
  const out = [`# ${job.title} – ${RESULT[job.state]}`, '', '| | |', '|---|---|', ...rows.map(([a, b]) => `| ${a} | ${String(b).replaceAll('|', '\\|')} |`), ''];
  if (job.summary) out.push(job.summary, '');
  if (job.missing?.length) out.push(`Hiányzó előfeltétel: ${job.missing.join(', ')}`, '');
  if (job.firstError) out.push(`Első hiba: \`${[job.firstError.file, job.firstError.line].filter(Boolean).join(':')}\` ${job.firstError.code ?? ''} ${job.firstError.message}`, '');
  if (job.steps.length) out.push('## Lépések', '', ...job.steps.map((s) => `- ${RESULT[s.state] ?? s.state}: ${s.title}${s.finishedAt ? ` (${duration(Date.parse(s.finishedAt) - Date.parse(s.startedAt))})` : ''}`), '');
  if (job.failedTests?.length) out.push('## Hibás tesztek', '', ...job.failedTests.flatMap((t) => [`- **${t.name}**${t.flaky ? ' (ingadozó: az ismétlés átment)' : ''}`, ...(t.message ? ['', '```', t.message, '```', ''] : [])]), '');
  if (Object.keys(job.metrics).length) out.push('## Mérések', '', '| Mérés | Érték |', '|---|---|', ...Object.entries(job.metrics).map(([k, m]) => `| ${k} | ${amount(m.value, m.unit)} |`), '');
  if (job.artifacts.length) out.push('## Eredményfájlok', '', '| Fájl | Méret | SHA-256 |', '|---|---|---|', ...job.artifacts.map((a) => `| ${a.name} | ${amount(a.size, 'bájt')} | \`${a.sha256}\` |`), '');
  return out.join('\n');
}

/** What changed from run `a` to run `b`. A number that got worse by more than `threshold` percent is a regression. */
export function compare(a, b, { threshold = 10 } = {}) {
  const state = (job) => new Map((job.testCases ?? []).map((t) => [`${t.suite}: ${t.name}`, t]));
  const before = state(a), after = state(b);
  const tests = { newlyFailing: [], fixed: [], added: [], gone: [] };
  for (const [name, t] of after) {
    const was = before.get(name);
    if (!was) tests.added.push(name);
    else if (was.state !== 'failed' && t.state === 'failed') tests.newlyFailing.push(name);
    else if (was.state === 'failed' && t.state === 'passed') tests.fixed.push(name);
  }
  for (const name of before.keys()) if (!after.has(name)) tests.gone.push(name);
  const metrics = [];
  for (const [name, m] of Object.entries(b.metrics ?? {})) {
    const was = a.metrics?.[name];
    if (!was || was.unit !== m.unit) continue;
    const change = was.value === 0 ? null : ((m.value - was.value) / Math.abs(was.value)) * 100;
    const worse = change !== null && ((m.better === 'lower' && change > threshold) || (m.better === 'higher' && change < -threshold));
    metrics.push({ name, unit: m.unit ?? '', before: was.value, after: m.value, changePercent: change === null ? null : Math.round(change * 10) / 10, regression: worse });
  }
  const comparable = a.machine.id === b.machine.id && a.kind === b.kind && (a.params?.config ?? 'Release') === (b.params?.config ?? 'Release');
  const regressions = metrics.filter((m) => m.regression);
  const parts = [`${RESULT[a.state]} → ${RESULT[b.state]}`];
  if (tests.newlyFailing.length) parts.push(`${tests.newlyFailing.length} teszt elromlott`);
  if (tests.fixed.length) parts.push(`${tests.fixed.length} teszt megjavult`);
  if (regressions.length) parts.push(`romlott: ${regressions.map((m) => `${m.name} (${m.changePercent > 0 ? '+' : ''}${m.changePercent}%)`).join(', ')}`);
  if (!comparable) parts.push('a két futás gépe, feladata vagy beállítása eltér, a számok nem vethetők össze');
  return { comparable, sameSource: a.sourceId === b.sourceId, states: { before: a.state, after: b.state }, tests, metrics, regressions: regressions.map((m) => m.name), summary: parts.join('; ') + '.' };
}
