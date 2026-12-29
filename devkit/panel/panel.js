const $ = (id) => document.getElementById(id);
const el = (tag, props = {}, ...kids) => { const e = Object.assign(document.createElement(tag), props); e.append(...kids.filter((k) => k !== null && k !== undefined)); return e; };
const [ticket, first] = location.hash.slice(1).split('.');
history.replaceState(null, '', '/');
let session = sessionStorage.getItem('zeylu-panel');
let state = null, chosen = null, from = 1, over = false, question = null, busy = false;

function notice(text, good = false) { $('notice').hidden = !text; $('notice').textContent = text ?? ''; $('notice').classList.toggle('good', good); }
async function call(method, op, data = {}) {
  const get = method === 'GET';
  const q = get && Object.keys(data).length ? `?${new URLSearchParams(Object.entries(data).filter(([, v]) => v !== '' && v !== undefined))}` : '';
  const r = await fetch(`/api/${op}${q}`, { method, headers: { 'X-Zeylu-Session': session ?? '', ...(get ? {} : { 'Content-Type': 'application/json' }) }, ...(get ? {} : { body: JSON.stringify(data) }) }).catch(() => null);
  if (!r) throw new Error('A panel kiszolgálója leállt. Indítsd újra: node devkit/zeylu-dev.mjs panel');
  const body = await r.json();
  if (!r.ok) throw Object.assign(new Error(body.error), { code: body.code });
  return body;
}
/** A button's work: one at a time, its trouble said on the page. */
async function act(button, work) {
  if (button) button.disabled = true;
  notice(null);
  try { return await work(); } catch (e) { notice(e.message); return null; } finally { if (button) button.disabled = false; await refresh(); }
}

const time = (iso) => (iso ? new Date(iso).toLocaleTimeString('hu-HU', { hour: '2-digit', minute: '2-digit' }) : '–');
const span = (ms) => (ms < 90000 ? `${(ms / 1000).toFixed(1).replace('.', ',')} s` : `${Math.floor(ms / 60000)} p ${Math.round((ms % 60000) / 1000)} s`);
const number = (v, unit) => (unit === 'bájt' ? `${(v / 1e6).toFixed(1).replace('.', ',')} MB` : `${String(Math.round(v * 100) / 100).replace('.', ',')} ${unit ?? ''}`);

function drawTop() {
  const s = state.status, ready = state.enabled && state.machines.length > 0 && state.projects.length > 0;
  $('enabled').checked = state.enabled;
  $('top').hidden = !ready;
  if (!ready) return;
  const m = s?.machine ?? state.machines[0];
  $('machine').textContent = m.name;
  $('evidence').textContent = s?.connected ? `${s.machine.evidence} · ${s.machine.way}` : s?.problem?.message ?? 'Kapcsolódás…';
  $('dot').className = `dot ${s?.connected ? 'on' : s ? 'off' : ''}`;
  $('machines').hidden = state.machines.length < 2;
  $('machines').replaceChildren(...state.machines.map((x) => el('option', { value: x.id, textContent: x.name, selected: x.id === m.id })));
  const on = s?.connected, built = on ? (s.current?.builds ?? []).filter((b) => !b.probe).sort((a, b) => (a.finishedAt < b.finishedAt ? 1 : -1))[0] : null;
  $('seat').textContent = on ? s.status.desktop.text : '–';
  $('project').textContent = s?.project?.name ?? '–';
  $('source').textContent = on ? s.current?.label ? `${s.current.sourceId} · ${s.current.label}` : 'Még nincs rajta forrás' : '–';
  $('built').textContent = built ? `${built.config}, ${new Date(built.finishedAt).toLocaleString('hu-HU')}${built.current ? '' : ' (régebbi forrásból)'}` : on ? 'Még nem volt' : '–';
  $('access').textContent = on ? s.status.access.text : '–';
  const missing = on ? s.status.environment.tools.filter((t) => !t.found) : [];
  $('missing').hidden = !missing.length;
  $('missing').textContent = missing.length ? `Hiányzik: ${missing.map((t) => `${t.title} (${t.neededFor.join(', ')})`).join('; ')}` : '';
  const off = !on || s.status.access.state !== 'on';
  for (const b of $('actions').children) if (!['stop', 'log'].includes(b.dataset.do)) b.disabled = off || busy;
  document.querySelector(`[name=mode][value=${state.mode}]`).checked = true;
  $('mode-text').textContent = { manual: 'Csak az fut, amit te indítasz.', save: 'Minden mentés átmegy, növekményesen lefordul, és lefutnak a gyors tesztek.', full: 'Minden mentés után tiszta fordítás, minden teszt, kétgépes próba és jelentés.' }[state.mode];
}

function drawRuns() {
  const list = $('run-list');
  list.replaceChildren(...state.jobs.map((j) => {
    const b = el('button', { onclick: () => open(j.runId) }, el('span', { className: `state ${j.state}` }), el('span', { textContent: `${j.title}${j.stale ? ' (elavult)' : ''}` }), el('span', { className: 'soft', textContent: time(j.createdAt) }));
    b.setAttribute('aria-current', String(j.runId === chosen));
    b.title = j.stateText;
    return el('li', {}, b);
  }));
  if (!state.jobs.length) list.append(el('li', { className: 'soft', textContent: 'Még nem volt futás.' }));
}

async function open(runId) { chosen = runId; from = 1; over = false; $('log').replaceChildren(); $('filters').hidden = false; tab('runs'); await pull(); drawRuns(); }

let pulling = false;
async function pull() {
  if (!chosen || pulling) return;
  pulling = true;
  const id = chosen;
  try {
    const { job } = await call('GET', 'job', { runId: id });
    if (id !== chosen) return;
    drawJob(job);
    for (;;) {
      const page = await call('GET', 'log', { runId: id, from, limit: 1000, level: $('level').value, stream: $('stream').value, contains: $('contains').value });
      if (id !== chosen) return;
      const log = $('log');
      if (page.gap) log.append(el('span', { className: 'l-info-line', textContent: `… a ${page.gap.from}–${page.gap.to}. sor a méretkorlát miatt nincs meg …\n` }));
      log.append(...page.lines.map((l) => el('span', { className: l.l === 'error' ? 'l-error' : l.l === 'warning' ? 'l-warning' : l.s === 'info' ? 'l-info-line' : '', textContent: `${l.m}\n` })));
      while (log.childElementCount > 6000) log.firstElementChild.remove();
      if (page.lines.length && $('follow').checked) log.scrollTop = log.scrollHeight;
      if (page.next === null) { from = page.last + 1; break; }
      from = page.next;
    }
    over = job.over;
  } catch (e) { notice(e.message); } finally { pulling = false; }
}

function drawJob(j) {
  const line = (a, b) => el('tr', {}, el('th', { textContent: a }), el('td', { textContent: b }));
  const e = j.firstError;
  $('run-head').replaceChildren(
    el('div', { className: 'who' }, el('span', { className: `state ${j.state}` }), el('div', {}, el('h2', { textContent: `${j.title} – ${j.stateText}` }), el('p', { className: 'soft', textContent: `${j.machine.name} · ${j.sourceId ?? 'forrás nélkül'}${j.stale ? ' · elavult, a forrás azóta változott' : ''} · ${span(j.durationMs)}` })),
      ...(j.over ? [] : [el('button', { className: 'danger', textContent: 'Leállítás', onclick: (x) => act(x.target, () => call('POST', 'cancel', { runId: j.runId })) })])),
    ...(j.summary ? [el('p', { textContent: j.summary })] : []),
    ...(j.progress ? [el('p', { className: 'soft', textContent: `${j.progress.percent ?? 0}% · ${j.progress.text}` })] : []),
    ...(e && j.state !== 'succeeded' ? [el('p', { className: 'bad', textContent: `Első hiba: ${e.file ? `${e.file}${e.line ? `:${e.line}` : ''} – ` : ''}${e.code ? `${e.code} ` : ''}${e.message}` })] : []));
  if (!j.over) { $('run-more').replaceChildren(); return; }
  if ($('run-more').dataset.of === j.runId && $('run-more').childElementCount) return;
  $('run-more').dataset.of = j.runId;
  const same = state.jobs.filter((o) => o.kind === j.kind && o.runId !== j.runId && o.over);
  const pick = el('select', {}, ...same.map((o) => el('option', { value: o.runId, textContent: `${time(o.createdAt)} ${o.stateText}` })));
  $('run-more').replaceChildren(
    ...(j.failedTests.length ? [el('h2', { textContent: 'Hibás tesztek' }), ...j.failedTests.map((t) => el('details', {}, el('summary', { textContent: `${t.name}${t.flaky ? ' (ingadozó)' : ''}` }), el('pre', { textContent: t.message ?? '' })))] : []),
    ...(Object.keys(j.metrics).length ? [el('table', {}, el('tbody', {}, ...Object.entries(j.metrics).map(([k, m]) => line(k, number(m.value, m.unit)))))] : []),
    el('div', { className: 'row' }, el('button', { textContent: 'Eredménymappa', onclick: (x) => act(x.target, () => call('POST', 'show', { runId: j.runId })) }), el('button', { textContent: 'Hibajelentés készítése', onclick: (x) => act(x.target, async () => { const r = await call('POST', 'report', { runId: j.runId }); notice(`A jelentés elkészült, jelszavak és kulcsok nélkül: ${r.path}`, true); }) }),
      ...j.artifacts.map((a) => el('button', { textContent: `Letöltés: ${a.name}`, onclick: (x) => act(x.target, () => call('POST', 'fetch', { runId: j.runId, name: a.name })) }))),
    ...(same.length ? [el('div', { className: 'row' }, el('span', { className: 'soft', textContent: 'Összevetés ezzel:' }), pick, el('button', { textContent: 'Összevetés', onclick: (x) => act(x.target, async () => { const r = await call('POST', 'compare', { before: pick.value, after: j.runId }); $('compared').textContent = [r.summary, ...r.metrics.map((m) => `${m.regression ? '✗' : ' '} ${m.name}: ${number(m.before, m.unit)} → ${number(m.after, m.unit)}`)].join('\n'); $('compared').hidden = false; }) })), el('pre', { id: 'compared', hidden: true })] : []));
}

async function drawQuestion() {
  const waiting = state.jobs.find((j) => j.state === 'needs_decision');
  if (!waiting) { question = null; $('ask').hidden = true; return; }
  if (question?.runId === waiting.runId) return;
  const q = await call('GET', 'decision', { runId: waiting.runId });
  if (q.over) return;
  question = { ...q, runId: waiting.runId };
  $('ask').hidden = false;
  $('ask-title').textContent = q.title;
  $('ask-text').textContent = q.text;
  $('ask-always').hidden = q.kind !== 'command';
  $('ask-more').hidden = !q.files.length;
  $('ask-files').replaceChildren(...q.files.map((f) => el('details', {}, el('summary', { textContent: `${f.path} (${f.change})` }), el('pre', { textContent: f.diff }))));
}
const answer = (approve, always = false) => act(null, async () => { const q = question; question = null; $('ask').hidden = true; await call('POST', 'decide', { runId: q.runId, approve, always, token: q.token }); await open(q.runId); });
$('ask-yes').onclick = () => answer(true);
$('ask-always').onclick = () => answer(true, true);
$('ask-no').onclick = () => answer(false);

let refreshing = null;
function refresh(fresh = false) {
  refreshing ??= (async () => {
    try { state = await call('GET', 'state', fresh ? { fresh: 1 } : {}); drawTop(); drawRuns(); drawWizard(); await drawQuestion(); } catch (e) { notice(e.message); } finally { refreshing = null; }
  })();
  return refreshing;
}

const RUNS = { build: ['build'], quick: ['test', { suite: 'quick' }], full: ['test', { suite: 'full' }], bench: ['bench', { seconds: 10, repeats: 3 }], session: ['session'] };
$('actions').onclick = async (e) => {
  const b = e.target.closest('button');
  if (!b) return;
  const what = b.dataset.do;
  if (what === 'log') { tab('runs'); if (state.jobs[0]) await open(state.jobs[0].runId); $('log').focus(); return; }
  if (what === 'stop') { await act(b, async () => { const r = await call('POST', 'stop'); notice(r.stopped.length ? 'A futó feladatok leálltak.' : 'Nem futott semmi.', true); }); return; }
  busy = true;
  await act(b, async () => {
    if (what === 'sync') {
      const r = await call('POST', 'sync');
      if (r.state === 'conflict') { notice(`A tesztgépen kézzel módosítottak ${r.conflicts.length} fájlt (${r.conflicts.slice(0, 3).map((c) => c.path).join(', ')}). Nem írtam felül semmit. A „Mi menne át?” lapon dönthetsz.`); tab('preview'); } else notice(r.state === 'unchanged' ? 'Nincs változás, a tesztgépen már ez a forrás van.' : r.summary, r.state !== 'failed');
      return;
    }
    const all = what === 'gpu' ? [['gpu'], ['audio']] : what === 'hid' ? [['hid', { part: 'portable' }], ['hid', { part: 'driver' }]] : [RUNS[what]];
    let last = null;
    for (const [kind, params] of all) last = await call('POST', 'run', { kind, params });
    await open(last.runId);
  });
  busy = false;
  drawTop();
};
for (const r of document.querySelectorAll('[name=mode]')) r.onchange = () => act(null, () => call('POST', 'mode', { mode: r.value }));
$('enabled').onchange = (e) => act(null, () => call('POST', 'enabled', { on: e.target.checked }));
$('refresh').onclick = (e) => { e.target.disabled = true; refresh(true).finally(() => { e.target.disabled = false; }); };
$('machines').onchange = (e) => act(null, () => call('POST', 'choose', { machine: e.target.value }));
for (const id of ['level', 'stream', 'contains']) $(id).oninput = () => { from = 1; $('log').replaceChildren(); pull(); };

for (const [shell, name, hint] of [['powershell', 'PowerShell', 'Get-ComputerInfo | Select-Object OsName, OsVersion'], ['cmd', 'CMD', 'ver']]) {
  const box = el('textarea', { placeholder: hint, spellcheck: false });
  box.setAttribute('aria-label', `${name}-parancs`);
  const cwd = el('input', { placeholder: 'a projekt mappája' });
  const go = el('button', { className: 'main', textContent: 'Futtatás', onclick: () => act(go, async () => { const r = await call('POST', 'run', { kind: shell, params: { command: box.value, ...(cwd.value ? { cwd: cwd.value } : {}) } }); await open(r.runId); }) });
  $(shell).append(el('h2', { textContent: name }), el('p', { className: 'soft', textContent: 'A parancs a tesztgépen, a fejlesztői fiók jogával fut, nem rendszergazdaként. Indulás előtt még egyszer látod a pontos parancsot és a gépet.' }), box, el('div', { className: 'row form' }, el('label', {}, 'Munkakönyvtár a projekten belül', cwd), go));
}

function tab(name) {
  for (const b of document.querySelectorAll('[role=tab]')) { b.setAttribute('aria-selected', String(b.dataset.tab === name)); $(b.dataset.tab).hidden = b.dataset.tab !== name; }
  if (name === 'preview') drawPreview();
}
document.querySelector('.tabs').onclick = (e) => { if (e.target.dataset.tab) tab(e.target.dataset.tab); };

async function drawPreview() {
  const box = $('preview-body');
  box.textContent = 'Betöltés…';
  try {
    const p = await call('GET', 'preview');
    const word = { added: 'új', modified: 'módosult', deleted: 'törlődne', renamed: 'átnevezve' };
    const rows = (list, f) => el('table', {}, el('tbody', {}, ...list.slice(0, 300).map((x) => { const [a, b] = f(x); return el('tr', {}, el('td', { textContent: a }), el('td', { textContent: b })); })));
    box.replaceChildren(el('p', { textContent: `${p.label} – ${p.files} fájl, azonosítója ${p.sourceId}` }),
      ...(p.problems.length ? [el('h2', { textContent: 'Windowson nem használható nevek' }), rows(p.problems, (x) => [x.path, x.problem])] : []),
      ...(p.conflicts.length ? [el('h2', { textContent: 'Kézzel módosítva a tesztgépen' }), rows(p.conflicts, (x) => [x.path, word[x.change] ?? x.change]), el('button', { textContent: 'Szinkronizálás, a módosításaik külön megőrzésével', onclick: (e) => act(e.target, async () => { const r = await call('POST', 'sync', { variant: true }); notice(r.summary, true); drawPreview(); }) })] : []),
      p.changes.length ? rows(p.changes, (x) => [x.path, word[x.change]]) : el('p', { textContent: 'Nincs változás.' }), el('details', {}, el('summary', { textContent: `Itthon marad: ${p.excluded.length} fájl` }), rows(p.excluded, (x) => [x.path, x.reason])));
  } catch (e) { box.textContent = e.message; }
}

/* the first setup */
let asked = null;
function drawWizard() {
  const undo = (text, data) => el('button', { className: 'plain', textContent: text, onclick: (e) => act(e.target, () => call('POST', 'remove', data)) });
  $('w-projects').replaceChildren(...state.projects.map((p) => el('li', {}, el('span', {}, el('b', { textContent: p.name }), ` ${p.root}`), undo('Eltávolítás', { project: p.id }))));
  $('w-machines').replaceChildren(...state.machines.map((m) => el('li', {}, el('span', {}, el('b', { textContent: m.name }), ` ${m.address ?? 'ez a Mac'}`), undo('Engedély visszavonása', { machine: m.id }))));
  $('w-approvals').replaceChildren(...state.approvals.map((a) => el('li', {}, el('code', { textContent: `${a.shell}> ${a.text}` }), el('button', { className: 'plain', textContent: 'Visszavonás', onclick: (e) => act(e.target, () => call('POST', 'forget', { sha256: a.sha256 })) }))));
  if (!state.approvals.length) $('w-approvals').append(el('li', { className: 'soft', textContent: 'Nincs előre jóváhagyott parancs.' }));
  $('w-key').textContent = state.key ? `Kész: ${state.key.slice(0, 40)}…` : 'Még nincs.';
  $('w-mcp').textContent = state.register;
  $('w-make-key').hidden = !!state.key;
  $('w-package').disabled = !state.key || !state.projects.length;
}
$('w-pick').onclick = (e) => act(e.target, async () => { const { root } = await call('POST', 'pickfolder'); if (root) await call('POST', 'project', { root }); });
$('w-make-key').onclick = (e) => act(e.target, () => call('POST', 'key'));
$('w-package').onclick = (e) => act(e.target, async () => { const r = await call('POST', 'package'); $('w-package-out').textContent = `${r.zip} (SHA-256: ${r.sha256.slice(0, 16)}…)`; });
$('w-ask').onclick = (e) => act(e.target, async () => { const at = { address: $('w-address').value.trim(), port: $('w-port').value }; asked = { ...at, ...await call('POST', 'hostkey', at) }; $('w-fingerprint').textContent = asked.fingerprint; $('w-finger').hidden = false; });
$('w-other').onclick = () => { asked = null; $('w-finger').hidden = true; notice('Akkor ez nem az a gép. Ellenőrizd a címet, ne kapcsolódj hozzá.'); };
$('w-same').onclick = (e) => act(e.target, async () => { const r = await call('POST', 'machine', { address: asked.address, port: asked.port, hostKey: asked.hostKey }); $('w-finger').hidden = true; await call('POST', 'enabled', { on: true }); notice(`Felvéve: ${r.machine.name}`, true); });
$('w-sim').onclick = (e) => act(e.target, async () => { await call('POST', 'simulation'); await call('POST', 'enabled', { on: true }); notice('A helyi szimuláció elindult.', true); });
$('w-check').onclick = (e) => act(e.target, async () => {
  await refresh(true);
  const s = state.status;
  if (!s?.connected) { $('w-result').replaceChildren(el('p', { className: 'bad', textContent: s?.problem?.message ?? 'Előbb vegyél fel egy projektet és egy tesztgépet, és kapcsold be a fejlesztői módot.' })); return; }
  const env = s.status.environment, can = { sync: 'forrás szinkronizálása', build: 'fordítás', test: 'tesztek', powershell: 'jóváhagyott PowerShell-parancsok', cmd: 'jóváhagyott CMD-parancsok', desktop: 'asztali kép- és hangpróbák', driverLab: 'illesztőprogram-labor' };
  $('w-result').replaceChildren(el('p', { className: 'ok', textContent: `Kapcsolódva: ${s.machine.name}, ${env.system.name} ${env.system.build}, ${env.system.architecture}` }), el('p', { textContent: `Engedélyezve: ${Object.entries(s.status.allow).filter(([, v]) => v === true).map(([k]) => can[k] ?? k).join(', ')}` }),
    el('table', {}, el('tbody', {}, ...env.tools.map((t) => el('tr', {}, el('td', { className: t.found ? 'ok' : 'bad', textContent: t.found ? '✓' : '–' }), el('td', { textContent: t.title }), el('td', { textContent: t.found ? t.version ?? 'megvan' : `${t.howTo} (ehhez kell: ${t.neededFor.join(', ')})` }))))));
});

(async () => {
  try {
    if (ticket) { ({ session } = await call('POST', 'enter', { ticket })); sessionStorage.setItem('zeylu-panel', session); }
    await refresh();
    if (first === 'varazslo' || !state.projects.length || !state.machines.length) tab('varazslo');
    for (;;) { await new Promise((r) => setTimeout(r, document.hidden ? 5000 : 1200)); await refresh(); if (chosen && !over) await pull(); }
  } catch (e) { notice(e.message); }
})();
