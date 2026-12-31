// What the page says of the sound on its way (public/sound-state.js) – against the same examples as the apps'
// (native/common/sound_state.h, native/tests/sound_state_test.cpp).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
const { cases, failures } = JSON.parse(read('./fixtures/sound-words.json'));
const page = vm.createContext({ window: {} });
vm.runInContext(read('../public/sound-state.js'), page);
const SOUND = page.window.ScreenShareSound;
const plain = (x) => JSON.parse(JSON.stringify(x)); // (made in the page's own world)
const NOW = 5_000_000;

for (const c of cases) {
  test(`sound words: ${c.name}`, () => {
    const { since, muted = false, source, flow = {}, output = {} } = c.here;
    const at = (name) => (flow[`${name}Ago`] === undefined ? 0 : NOW - flow[`${name}Ago`]);
    const here = {
      since: since ? NOW - since : 0,
      muted,
      source: SOUND.sourceFrom(source),
      flow: { received: flow.received || 0, receivedAt: at('received'), decodedAt: at('decoded'), askedAt: at('asked'), audibleAt: at('audible'), heardAt: at('heard') },
      output,
    };
    assert.deepEqual(plain(SOUND.tell(here, NOW)), { state: c.state, text: c.text, detail: c.detail });
  });
}

test('sound words: every failure, at the sharer, at a viewer and as the viewer’s own', () => {
  for (const f of failures) {
    assert.equal(SOUND.sourceText(f, true), f.here);
    assert.equal(SOUND.sourceText(f, false), f.there);
    if (f.output !== undefined) assert.equal(SOUND.outputText(f), f.output);
  }
});

test('sound words: what is wrong, and what only starts or is quiet', () => {
  const said = (here) => SOUND.wrong(SOUND.tell({ since: NOW - 60_000, source: SOUND.sourceFrom({ state: 'on' }), ...here }, NOW));
  assert.equal(said({}), true); // (it says it sends, and nothing comes)
  assert.equal(said({ output: { step: 'click' } }), true);
  assert.equal(said({ since: NOW - 500 }), false);
  assert.equal(said({ since: 0 }), false);
  assert.equal(said({ muted: true }), false);
  for (const state of ['off', 'silent', 'starting']) assert.equal(said({ source: SOUND.sourceFrom({ state }) }), false);
});

test('a sharing browser: what its blocks of sound say', () => {
  const b = SOUND.blocks(1000);
  assert.equal(b.at(1000).state, 'starting');
  assert.equal(b.at(3400).state, 'starting');
  assert.equal(b.at(3600).state, 'listening'); // (none at all: not called silent)
  b.took(0, 4000);
  assert.equal(b.at(4000).state, 'silent');
  b.took(0.2, 5000);
  assert.equal(b.at(5000).state, 'on');
  b.took(0, 6900);
  assert.equal(b.at(6900).state, 'on'); // (music has its rests)
  b.took(0, 8100);
  assert.equal(b.at(8100).state, 'silent');
  assert.equal(b.at(10_200).state, 'listening');
  b.took(SOUND.AUDIBLE / 2, 11_000);
  assert.equal(b.at(11_000).state, 'silent');
});

test('… and what goes to the viewers is only that', () => {
  assert.deepEqual(plain(SOUND.toMessage(SOUND.sourceFrom({ state: 'on' }))), { state: 'on' });
  assert.deepEqual(plain(SOUND.toMessage(SOUND.sourceFrom({ state: 'failed', step: 'permission' }))), { state: 'failed', step: 'permission' });
  assert.deepEqual(plain(SOUND.toMessage(SOUND.sourceFrom({ state: 'failed', step: 'format', code: '7 Hz' }))), { state: 'failed', step: 'format', code: '7 Hz' });
  assert.deepEqual(plain(SOUND.toMessage(SOUND.sourceFrom({ state: 'silent', elsewhere: true }))), { state: 'silent', elsewhere: true });
});

test('sound words: what a sharer says is taken for no more than it is', () => {
  const none = { state: '', step: '', code: '', elsewhere: false };
  for (const x of [null, undefined, 7, 'on', {}, { state: 'ON' }, { state: 1 }, { state: ['on'] }, { state: 'playing' }]) assert.deepEqual(plain(SOUND.sourceFrom(x)), none);
  assert.deepEqual(plain(SOUND.sourceFrom({ state: 'on', step: 'busy', code: 'x', elsewhere: true })), { ...none, state: 'on' });
  const odd = SOUND.sourceFrom({ state: 'failed', step: 'x'.repeat(99), code: `a\n\u0000b\u007f${'9'.repeat(99)}`, elsewhere: true });
  assert.equal(odd.step.length, 16);
  assert.equal(odd.code, `ab${'9'.repeat(46)}`);
  assert.equal(odd.elsewhere, false);
  assert.equal(SOUND.sourceFrom({ state: 'failed', step: 5 }).step, 'start');
});
