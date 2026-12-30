// What is typed or pasted into "Szobakód vagy meghívólink", on the page (public/room-key.js), against the same examples as
// in the apps (native/common/room_code.h).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
const { cases } = JSON.parse(read('./fixtures/room-codes.json'));
const page = vm.createContext({});
vm.runInContext(read('../public/room-key.js'), page);
const { base32, parseCode, parseRoomKey, parseInvite, isPass, passText } = page.RoomKey;

for (const c of cases) {
  test(`room codes: ${c.name}`, () => {
    const code = parseCode(c.typed), key = parseRoomKey(c.typed), invite = parseInvite(c.typed);
    assert.equal(code, c.code);
    assert.equal(key ? base32(key) : '', c.key && base32(page.RoomKey.unbase32(c.key)));
    assert.equal(invite ?? '', c.invite);
    assert.equal(!!invite || isPass(code), c.guest);
    assert.equal(isPass(code) ? passText(code) : code, c.shown);
  });
}
