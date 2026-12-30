// The home screen's words on the page (public/account.js: `words`) – what a computer, a room and a device say, what
// Nézés and Irányítás open – against the same examples as the apps' (native/common/computers.h).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
const { cases } = JSON.parse(read('./fixtures/home-words.json'));
// (a page's script: it wants a window, and says nothing until something is opened)
const page = vm.createContext({ window: {}, navigator: {}, console });
vm.runInContext(read('../public/account.js'), page);
const { words } = page.window.ScreenShareAccount;
// (made in the page's own world: plain values, to be compared here)
const plain = (x) => JSON.parse(JSON.stringify(x));

for (const c of cases) {
  test(`home words: ${c.name}`, () => {
    const paired = (id) => (c.paired || []).includes(id);
    const cards = c.account.computers.map((x) => words.computer(x, c.account, paired));
    assert.deepEqual(plain(cards.map((x) => [x.state, x.help, x.watch?.code ?? '', x.control?.code ?? ''])), c.computers);
    assert.deepEqual(plain(words.rooms(c.account).map((r) => [r.code, r.title, r.state, r.own, r.sharing, r.permanent])), c.rooms);
    assert.deepEqual(plain(words.devices(c.account).map((d) => [d.name, d.state, d.here, d.approved])), c.devices);
    assert.equal(words.notice(c.account), c.notice);
  });
}
