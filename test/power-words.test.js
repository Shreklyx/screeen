// „Indítás és BIOS” in words on the page (public/power-words.js), held to the same examples as the apps' (native/common/
// power_words.h, test/fixtures/power-words.json): what a computer told last, the account's list, the moment; then the whole
// view and the question before each restart. (Cases about the app's own computer have no place on a page.)
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

process.env.TZ = 'UTC';
const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
const cases = JSON.parse(read('./fixtures/power-words.json'));
const context = vm.createContext({});
vm.runInContext(read('../public/power-words.js'), context);
const words = context.ScreenSharePowerWords;
const plain = (x) => JSON.parse(JSON.stringify(x));

function asInFixture(p) {
  const out = {
    name: p.name, line: p.line, checked: p.checked, verdict: p.verdict, verdictState: p.verdictState, there: p.there, valuesTitle: p.valuesTitle,
    buttons: p.buttons.map((b) => [b.id, b.title, b.on, b.why]),
    rows: p.rows.map((r) => [r.id, r.title, r.state, r.badge, r.why]),
    values: p.values.map((v) => [v.name, v.value, v.from]),
  };
  if (p.wayTitle) Object.assign(out, { way: p.way.map((s) => [s.time, s.text, s.kind]), wayTitle: p.wayTitle, wayNote: p.wayNote, wayOver: p.wayOver, wayOpen: p.wayOpen });
  if (p.wake) Object.assign(out, { wake: p.wake, wakeBad: p.wakeBad });
  for (const id of ['restart', 'firmware']) {
    const q = words.question(id, p);
    out[`ask-${id}`] = [q.title, q.text, q.tick, q.yes, q.no];
  }
  return out;
}

const here = cases.filter((c) => !c.of?.local);
test('the examples are there', () => assert.ok(here.length >= 60 && cases.length - here.length < 10));
for (const c of here) {
  test(`„Indítás és BIOS” ${c.title}`, () => {
    const now = asInFixture(words.page(c.of, c.name, c.online, c.now));
    if (c.of?.way) {
      now.over = words.overPicture(c.of.way);
      now.notes = {};
      for (const was of ['', 'sent', 'seen']) {
        const n = words.noteOf(was, c.of.way);
        if (n) now.notes[was] = [n.title, n.text, n.tone, n.seconds, n.steps];
      }
    }
    assert.deepEqual(plain(now), c.page);
  });
}

test('waking from a page: a browser sends nothing by itself', () => {
  const wake = (w) => words.wakeText({ why: 'browser', ...w }, 0);
  assert.equal(wake({ state: 'asked', asked: 0 }), 'Böngészőből nem küldhető ébresztés. Kapcsolódás egy másik gépedhez, amelyik felébresztheti…');
  assert.equal(wake({ state: 'asked', asked: 1 }), 'Egy másik géped kapta a kérést, hogy ébressze fel. Még nem válaszolt.');
  assert.equal(wake({ state: 'no' }), 'Böngészőből nem küldhető ébresztés. Egy bekapcsolt másik gépeden át lehet felébreszteni, amelyik a gép hálózatán van.');
});

test('a note comes after every state of a restart that runs, and after no other', () => {
  for (const was of ['sent', 'going', 'waits', 'gone', 'back', 'desk']) assert.ok(words.noteOf(was, { state: 'seen' }));
  for (const was of ['no', 'unsure', 'seen', '', 'x']) assert.equal(words.noteOf(was, { state: 'seen' }), null);
});

test('whatever a computer says, the view stands', () => {
  const odd = [null, 7, '', 'x', true, [], [[]], {}, { a: 1 }, [null, 7], Number.NaN, 1e300];
  for (const a of odd) for (const b of odd) {
    const of = { open: true, can: true, name: a, report: { facts: { at: b, power: a, nets: b, values: [a, [a, b, a]], maker: a, biosDate: b, boot: a }, rows: b }, way: { state: a, times: b, why: a }, wake: { state: 'sent', nets: a, at: b } };
    for (const some of [of, { ...of, report: a, way: b, wake: a }, { ...of, way: { state: 'seen', times: [a, [a, b], ['gone', a], ['seen', b]] }, report: { facts: a, rows: [a, { id: b }, { id: 'wake', why: a }, { id: 'toString', why: 'x' }, { id: 'wake', why: 'constructor' }] } }]) {
      const p = words.page(some, 'X', false, 1e12);
      assert.ok([p.line, p.checked, p.verdict, ...p.rows.flatMap((r) => [r.title, r.badge, r.why]), ...p.values.flatMap((v) => [v.name, v.value, v.from])].every((s) => typeof s === 'string'));
      words.overPicture(some.way);
      words.noteOf('sent', some.way);
    }
  }
});
