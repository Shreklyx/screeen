// The account's own devices (which of them reach its computers without pairing with each), what its computers say of
// themselves, the rooms it opened, and invitations with a code of their own. Against either server:
// SCREEEN_SERVER_BINARY runs the C++ one.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import WebSocket from 'ws';
import { signalingBackend } from './signaling-backend.js';
import { softAuthenticator } from './soft-authenticator.js';
import { totpCode } from '../server/server.js';

const PASSWORD = 'hosszu-jelszo-1';
const DAY = 24 * 3600 * 1000;
const is = (t) => (m) => m.t === t;
const answer = (m) => ['account', 'error'].includes(m.t);
const newKey = () => crypto.randomBytes(32).toString('base64');
/** A device: its own X25519 key (Node's, not ours – so the servers are checked against another implementation). */
function device(name, os = 'web') {
  const { publicKey, privateKey } = crypto.generateKeyPairSync('x25519');
  return { id: Buffer.from(publicKey.export({ format: 'jwk' }).x, 'base64url').toString('base64'), name, os, privateKey };
}
/** What it says of itself in a sign-in: with the proof of its key, for this connection. */
function introduce({ id, name, os, privateKey }, hello) {
  const theirs = crypto.createPublicKey({ format: 'jwk', key: { kty: 'OKP', crv: 'X25519', x: Buffer.from(hello, 'base64').toString('base64url') } });
  const secret = crypto.diffieHellman({ privateKey, publicKey: theirs });
  const proof = crypto.createHmac('sha256', secret).update(`ss-device-v1|account|${hello}|${id}`).digest().subarray(0, 16).toString('base64');
  return { id, name, os, proof };
}
const names = (list) => list.map((d) => `${d.name}${d.approved ? '' : ' (vár)'}`).sort();

/** A server with its files in a folder of its own; start() again: the same files, new connections. */
function lab(t, extra = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'zeylu-devices-'));
  const sockets = [];
  let app = null;
  async function stop() {
    for (const ws of sockets.splice(0)) ws.close();
    if (app) await app.close();
    app = null;
  }
  t.after(async () => {
    try { await stop(); } finally { fs.rmSync(dir, { recursive: true, force: true }); }
  });
  const self = {
    file: (name) => path.join(dir, name),
    stop,
    async start({ node = false } = {}) { // (node: the Node server, whichever is tested)
      await stop();
      const binary = process.env.SCREEEN_SERVER_BINARY;
      if (node) delete process.env.SCREEEN_SERVER_BINARY;
      try { app = await signalingBackend({ port: 0, requireAccount: true, turnSecret: '', turnHost: '', trustProxy: false, dataDir: dir, ...extra }); }
      finally { if (binary) process.env.SCREEEN_SERVER_BINARY = binary; }
    },
    get origin() { return `http://${app.address}`; },
    async connect({ page = false } = {}) { // (page: with the origin of a page this server served)
      const ws = new WebSocket(`ws://${app.address}/ws`, page ? { headers: { Origin: self.origin } } : {});
      sockets.push(ws);
      const inbox = [];
      const waiting = [];
      ws.on('message', (raw) => {
        const msg = JSON.parse(raw);
        const i = waiting.findIndex((w) => w.pred(msg));
        if (i >= 0) waiting.splice(i, 1)[0].done(msg);
        else inbox.push(msg);
      });
      await new Promise((resolve, reject) => { ws.once('open', resolve); ws.once('error', reject); });
      const c = {
        next(pred = () => true, ms = 3000) {
          const i = inbox.findIndex(pred);
          if (i >= 0) return Promise.resolve(inbox.splice(i, 1)[0]);
          return new Promise((resolve, reject) => {
            const w = { pred, done: (m) => { clearTimeout(timer); resolve(m); } };
            const timer = setTimeout(() => { waiting.splice(waiting.indexOf(w), 1); reject(new Error('nem jött üzenet')); }, ms);
            waiting.push(w);
          });
        },
        async none(pred, ms = 250) {
          assert.equal(inbox.find(pred), undefined);
          const got = await c.next(pred, ms).catch(() => null);
          assert.equal(got, null);
        },
        send: (m) => ws.send(JSON.stringify(m)),
        ask(m, pred = answer) { inbox.length = 0; c.send(m); return c.next(pred); },
        close: () => ws.close(),
      };
      return c;
    },
    /** A new connection with a sign-in on this device: [connection, the account's answer]. */
    async signedIn(msg, on) {
      const c = await self.connect();
      return [c, await signIn(c, msg, on)];
    },
  };
  return self;
}
/** A sign-in, then the device it is on: the account as that device sees it (with the sign-in's token). */
async function signIn(c, msg, on) {
  const a = await c.ask(msg);
  return on && a.t === 'account' && a.user ? { ...await onDevice(c, on), token: a.token } : a;
}
async function onDevice(c, on) {
  const { key } = await c.ask({ t: 'device-hello' }, is('device-hello'));
  return c.ask({ t: 'account-device', ...introduce(on, key) });
}
const login = (user, more = {}) => ({ t: 'account-login', user, password: PASSWORD, ...more });
const register = (user) => ({ t: 'account-register', user, password: PASSWORD });

test('the device that made the account is approved; one with only the password waits for its yes', async (t) => {
  const s = lab(t);
  await s.start();
  const mac = device('MacBook', 'mac');
  const phone = device('Telefon');
  const [a, made] = await s.signedIn(register('anna'), mac);
  assert.equal(made.device, mac.id);
  assert.deepEqual(names(made.devices), ['MacBook']);
  assert.deepEqual(Object.keys(made.devices[0]).sort(), ['added', 'approved', 'id', 'name', 'os', 'seen']);

  const [b, second] = await s.signedIn(login('anna'), phone);
  assert.deepEqual(names(second.devices), ['MacBook', 'Telefon (vár)']);
  assert.deepEqual(names((await a.next((m) => m.t === 'devices' && m.list.length === 2)).list), ['MacBook', 'Telefon (vár)'], 'the others hear of it at once');

  await b.next(is('devices')); // (its own sign-in told everyone, itself too)
  // it cannot say yes to itself, nor can anyone without the password
  assert.equal((await b.ask({ t: 'device-approve', id: phone.id, password: PASSWORD })).code, 'device');
  assert.equal((await a.ask({ t: 'device-approve', id: phone.id, password: 'nem-ez-az-1' })).code, 'account-auth');
  assert.equal((await a.ask({ t: 'device-approve', id: phone.id })).code, 'account-auth');
  assert.equal((await a.ask({ t: 'device-approve', id: newKey(), password: PASSWORD })).code, 'notfound');
  await b.none(is('devices'));
  assert.deepEqual(names((await a.ask({ t: 'device-approve', id: phone.id, password: PASSWORD })).devices), ['MacBook', 'Telefon']);
  assert.deepEqual(names((await b.next(is('devices'))).list), ['MacBook', 'Telefon']);

  // kept: after a restart, too; an app from before says nothing of its device, and is none
  await s.start();
  const [, again] = await s.signedIn({ t: 'account-resume', token: second.token }, phone);
  assert.equal(again.device, phone.id);
  assert.deepEqual(names(again.devices), ['MacBook', 'Telefon']);
  const [, older] = await s.signedIn(login('anna'));
  assert.equal(older.device, null);
  assert.equal(older.devices.length, 2);
  const out = await s.connect();
  assert.equal((await onDevice(out, mac)).code, 'account', 'nothing without a sign-in');
});

test('a device proves its key: nobody signs in as another\'s, whose id is in the list', async (t) => {
  const s = lab(t);
  await s.start();
  const mac = device('MacBook', 'mac');
  await s.signedIn(register('anna'), mac);
  const thief = device('Tolvaj');
  // (the password is right: it is signed in – on no device; nothing in the list has changed)
  for (const make of [
    () => ({ id: mac.id, name: 'MacBook', os: 'mac' }), // no proof
    (key) => ({ ...introduce(thief, key), id: mac.id }), // its own proof with the other's id
    (key) => introduce({ ...thief, id: mac.id }, key), // … made for the other's id
    () => introduce(mac, device('Más kapcsolat').id), // a proof made for another connection
    () => ({ id: Buffer.alloc(32).toString('base64'), name: 'Nulla', os: 'web', proof: Buffer.alloc(16).toString('base64') }), // a key of low order
    () => ({ id: 'nem-kulcs', name: 'x', os: 'web', proof: 'x' }),
  ]) {
    const [c, a] = await s.signedIn(login('anna'));
    assert.equal((await c.ask({ t: 'account-device', ...introduce(mac, newKey()) })).code, 'device', 'nothing to prove with before the connection has its key');
    const { key } = await c.ask({ t: 'device-hello' }, is('device-hello'));
    assert.equal((await c.ask({ t: 'account-device', ...make(key) })).code, 'device');
    assert.equal(a.user, 'anna');
    assert.equal(a.device, null);
    assert.deepEqual(names(a.devices), ['MacBook']);
    assert.equal((await c.ask({ t: 'device-approve', id: mac.id, password: PASSWORD })).code, 'device');
    // … nor is it that computer
    assert.equal((await c.ask({ t: 'computer', id: mac.id, name: 'MacBook', os: 'mac' })).code, 'account-bad');
  }
  // a connection is on one device
  const [c] = await s.signedIn(login('anna'), thief);
  assert.equal((await onDevice(c, device('Másik'))).code, 'device');
  assert.equal((await onDevice(c, thief)).device, thief.id);
});

test('the password alone does not make a trusted device: no passkey, no authenticator, no approval taken from others', async (t) => {
  const s = lab(t);
  await s.start();
  const mac = device('MacBook', 'mac');
  const pc = device('Gamer PC', 'windows');
  const [a] = await s.signedIn(register('anna'), mac);
  const [host] = await s.signedIn(login('anna'), pc);
  await a.ask({ t: 'device-approve', id: pc.id, password: PASSWORD });
  for (const on of [device('Tolvaj'), null]) {
    const [thief] = await s.signedIn(login('anna'), on);
    assert.equal((await thief.ask({ t: 'account-totp' }, (m) => ['account-totp', 'error'].includes(m.t))).code, 'device');
    assert.equal((await thief.ask({ t: 'account-totp-on', code: '123456', password: PASSWORD })).code, 'account');
    // the approved ones can be signed out (a lost phone, from a borrowed computer) – but they stay the approved ones
    const after = await thief.ask({ t: 'device-remove', id: mac.id, password: PASSWORD });
    assert.ok(names(after.devices).includes('MacBook') && names(after.devices).includes('Gamer PC'));
    assert.equal((await thief.ask({ t: 'device-approve', id: on?.id || mac.id, password: PASSWORD })).code, 'device');
  }
  assert.equal((await a.next((m) => m.t === 'account' && m.user === null)).reason, 'device-removed');
  // out everywhere, a new password: the same – whoever had an approval has it still, once signed in again
  const [thief] = await s.signedIn(login('anna'), device('Tolvaj 2'));
  await thief.ask({ t: 'account-password', password: PASSWORD, newPassword: 'uj-hosszu-jelszo-2' });
  const now = login('anna', { password: 'uj-hosszu-jelszo-2' });
  const [, again] = await s.signedIn(now, device('Tolvaj 3'));
  assert.deepEqual(names(again.devices), ['Gamer PC', 'MacBook', 'Tolvaj 2 (vár)', 'Tolvaj 3 (vár)']);
  await thief.ask({ t: 'account-revoke-sessions', password: 'uj-hosszu-jelszo-2' }, (m) => m.t === 'account' && m.user === null);
  const [b, back] = await s.signedIn(now, mac);
  assert.deepEqual(names(back.devices), ['Gamer PC', 'MacBook', 'Tolvaj 2 (vár)']);
  // … and an approved one sends every other away
  await b.ask({ t: 'account-revoke-sessions', password: 'uj-hosszu-jelszo-2' }, (m) => m.t === 'account' && m.user === null);
  const [, alone] = await s.signedIn(now, mac);
  assert.deepEqual(names(alone.devices), ['MacBook']);
  assert.equal((await host.next((m) => m.t === 'account' && m.user === null)).reason, 'signed-out');
});

test('an authenticator code with the password is a strong sign-in: the device is approved by itself', async (t) => {
  const s = lab(t);
  await s.start();
  const first = device('Régi gép', 'windows');
  // an account from before the devices: none is approved
  const [, made] = await s.signedIn(register('bela'));
  assert.deepEqual(made.devices, []);
  const [c, me] = await s.signedIn({ t: 'account-resume', token: made.token }, first);
  assert.deepEqual(names(me.devices), ['Régi gép (vár)']);
  assert.equal((await c.ask({ t: 'device-approve', id: first.id, password: PASSWORD })).code, 'device', 'not by itself');

  const { secret } = await c.ask({ t: 'account-totp' }, is('account-totp'));
  const step = Math.floor(Date.now() / 30000);
  // (without the password it is switched on, and nothing is approved; a wrong password changes nothing)
  assert.equal((await c.ask({ t: 'account-totp-on', code: totpCode(secret, step - 1), password: 'nem-ez-az-1' })).code, 'account-auth');
  const on = await c.ask({ t: 'account-totp-on', code: totpCode(secret, step - 1), password: PASSWORD });
  assert.equal(on.totp, true);
  assert.deepEqual(names(on.devices), ['Régi gép'], 'the first strong proof approves the device it is made on');

  assert.equal((await s.signedIn(login('bela'), device('X')))[1].code, 'account-code');
  const [, strong] = await s.signedIn(login('bela', { code: totpCode(secret, step) }), device('Telefon'));
  assert.deepEqual(names(strong.devices), ['Régi gép', 'Telefon']);
});

test('a passkey: only a trusted device adds one, and a sign-in with it approves its device', async (t) => {
  const s = lab(t);
  await s.start();
  const ask = (c, msg) => c.ask(msg, (m) => ['passkey-options', 'account', 'error'].includes(m.t));
  const key = softAuthenticator();
  const mac = await s.connect({ page: true });
  await signIn(mac, register('anna'), device('MacBook', 'mac'));
  const waiting = await s.connect({ page: true });
  await signIn(waiting, login('anna'), device('Telefon'));
  assert.equal((await ask(waiting, { t: 'passkey-options', mode: 'register', password: PASSWORD })).code, 'device');
  const opt = await ask(mac, { t: 'passkey-options', mode: 'register', password: PASSWORD });
  assert.equal((await ask(mac, { t: 'passkey-register', ...key.create(opt, s.origin), name: 'iCloud' })).passkeys.length, 1);

  const next = await s.connect({ page: true });
  const login2 = await ask(next, { t: 'passkey-options', mode: 'login' });
  const ipad = device('iPad');
  assert.equal((await ask(next, { t: 'passkey-login', ...key.get(login2, s.origin) })).user, 'anna');
  const me = await onDevice(next, ipad);
  assert.equal(me.device, ipad.id);
  assert.deepEqual(names(me.devices), ['MacBook', 'Telefon (vár)', 'iPad']);

  // an account from before the devices: the first one that adds a passkey is approved with it
  const old = await s.connect({ page: true });
  const made = await old.ask(register('bela'));
  const first = await s.connect({ page: true });
  await signIn(first, { t: 'account-resume', token: made.token }, device('Régi gép', 'windows'));
  const own = softAuthenticator();
  const o = await ask(first, { t: 'passkey-options', mode: 'register', password: PASSWORD });
  assert.deepEqual(names((await ask(first, { t: 'passkey-register', ...own.create(o, s.origin), name: 'Kulcs' })).devices), ['Régi gép']);
});

test('a device taken off the account: out everywhere at once, and back only as a stranger', async (t) => {
  const s = lab(t);
  await s.start();
  const mac = device('MacBook', 'mac');
  const pc = device('Gamer PC', 'windows');
  const phone = device('Telefon');
  const [a] = await s.signedIn(register('anna'), mac);
  const [host, hostIn] = await s.signedIn(login('anna'), pc);
  const [v, phoneIn] = await s.signedIn(login('anna'), phone);
  for (const d of [pc, phone]) await a.ask({ t: 'device-approve', id: d.id, password: PASSWORD });
  // the computer shares its desktop, the phone is in it – and has another page open
  await host.ask({ t: 'computer', id: pc.id, name: pc.name, os: pc.os });
  const { code } = await host.ask({ t: 'host', kind: 'remote', permanent: true }, is('hosted'));
  // (a sign-in stays on its device: another key is refused)
  assert.equal((await v.ask({ t: 'join', code, device: newKey() }, (m) => ['joined', 'error'].includes(m.t))).code, 'device');
  await v.ask({ t: 'join', code, device: phone.id }, is('joined'));
  const [v2] = await s.signedIn({ t: 'account-resume', token: phoneIn.token }, phone);

  assert.equal((await a.ask({ t: 'device-remove', id: phone.id, password: 'rossz-jelszo' })).code, 'account-auth');
  await host.next(is('viewer'));
  host.send({ t: 'chat', text: 'jel' }); // (what came before this is not looked at)
  await host.next(is('chat'));
  const left = await a.ask({ t: 'device-remove', id: phone.id, password: PASSWORD });
  assert.deepEqual(names(left.devices), ['Gamer PC', 'MacBook']);
  assert.equal((await v.next(is('closed'))).reason, 'owner');
  for (const c of [v, v2]) assert.equal((await c.next((m) => m.t === 'account' && m.user === null)).reason, 'device-removed');
  await host.next(is('viewer-left'));
  assert.deepEqual(names((await host.next((m) => m.t === 'devices' && m.list.length === 2)).list), ['Gamer PC', 'MacBook'], 'the computer hears whom to send away');
  // its kept token is worth nothing, and the password alone makes it a new device that waits
  assert.equal((await signIn(v2, { t: 'account-resume', token: phoneIn.token }, phone)).code, 'account-auth');
  const [, back] = await s.signedIn(login('anna'), phone);
  assert.deepEqual(names(back.devices), ['Gamer PC', 'MacBook', 'Telefon (vár)']);

  // a computer taken off: no longer among the computers either
  await host.none(is('replaced'), 50);
  const gone = await a.ask({ t: 'device-remove', id: pc.id, password: PASSWORD });
  assert.deepEqual(gone.computers, []);
  assert.equal((await host.next((m) => m.t === 'account' && m.user === null)).reason, 'device-removed');
  assert.equal((await host.ask({ t: 'account-resume', token: hostIn.token })).code, 'account-auth');
});

test('a sign-in on another device, a new password, out everywhere: every other device has to be approved again', async (t) => {
  const s = lab(t);
  await s.start();
  const mac = device('MacBook', 'mac');
  const phone = device('Telefon');
  const [a, made] = await s.signedIn(register('anna'), mac);
  const [, phoneIn] = await s.signedIn(login('anna'), phone);
  await a.ask({ t: 'device-approve', id: phone.id, password: PASSWORD });
  // a kept token carried to another device: signed in, but that device is a new one
  const thief = device('Ismeretlen');
  const [, moved] = await s.signedIn({ t: 'account-resume', token: phoneIn.token }, thief);
  assert.equal(moved.device, thief.id);
  assert.deepEqual(names(moved.devices), ['Ismeretlen (vár)', 'MacBook', 'Telefon']);

  const changed = await a.ask({ t: 'account-password', password: PASSWORD, newPassword: 'uj-hosszu-jelszo-2', label: 'Mac' });
  assert.deepEqual(names(changed.devices), ['MacBook']);
  assert.equal(changed.device, mac.id);
  assert.notEqual(changed.token, made.token);
  await a.ask({ t: 'account-revoke-sessions', password: 'uj-hosszu-jelszo-2' }, (m) => m.t === 'account' && m.user === null);
  const [, fresh] = await s.signedIn(login('anna', { password: 'uj-hosszu-jelszo-2' }), mac);
  assert.deepEqual(names(fresh.devices), ['MacBook'], 'the one that asked for it stays approved: it has its key');
});

test('twenty devices: one that waits gives its place, an approved one never', async (t) => {
  const s = lab(t);
  await s.start();
  const mac = device('MacBook', 'mac');
  const [, { token }] = await s.signedIn(register('anna'), mac);
  await s.stop();
  const db = JSON.parse(fs.readFileSync(s.file('accounts.json'), 'utf8'));
  const now = Date.now();
  for (let i = 1; i < 20; i++) db.accounts[0].devices.push({ id: newKey(), name: `Eszköz ${i}`, os: 'web', added: now - i * DAY, seen: now - i * DAY, approved: i !== 7 });
  fs.writeFileSync(s.file('accounts.json'), JSON.stringify(db));
  await s.start();
  const [, first] = await s.signedIn(login('anna'), device('Új'));
  assert.equal(first.devices.length, 20);
  assert.ok(names(first.devices).includes('Új (vár)') && !names(first.devices).some((n) => n.startsWith('Eszköz 7')), 'the waiting one went');
  const [, second] = await s.signedIn(login('anna'), device('Még újabb'));
  assert.ok(names(second.devices).includes('Még újabb (vár)') && !names(second.devices).includes('Új (vár)'));
  await s.stop();
  const full = JSON.parse(fs.readFileSync(s.file('accounts.json'), 'utf8'));
  for (const d of full.accounts[0].devices) d.approved = true;
  fs.writeFileSync(s.file('accounts.json'), JSON.stringify(full));
  await s.start();
  const [, none] = await s.signedIn(login('anna'), device('Nem fér be'));
  assert.equal(none.device, null, 'signed in, but on no device the account knows');
  assert.equal(none.devices.length, 20);
  const [, still] = await s.signedIn({ t: 'account-resume', token }, mac);
  assert.equal(still.device, mac.id);
});

test('a device in use stays signed in: its sign-in is renewed; one left alone ends', async (t) => {
  const s = lab(t);
  await s.start();
  const pc = device('Gamer PC', 'windows');
  const [, used] = await s.signedIn(register('anna'), pc);
  const [, unused] = await s.signedIn(login('anna'), device('Régi telefon'));
  await s.stop();
  const file = s.file('accounts.json');
  const db = JSON.parse(fs.readFileSync(file, 'utf8'));
  const [one, two] = db.accounts[0].sessions;
  one.expires = Date.now() + 2 * DAY; // (last used four weeks ago)
  two.expires = Date.now() - 1000;
  fs.writeFileSync(file, JSON.stringify(db));
  await s.start();
  const [, ok] = await s.signedIn({ t: 'account-resume', token: used.token }, pc);
  assert.equal(ok.user, 'anna');
  assert.equal((await (await s.connect()).ask({ t: 'account-resume', token: unused.token })).code, 'account-auth');
  const now = JSON.parse(fs.readFileSync(file, 'utf8')).accounts[0].sessions.find((x) => x.hash === one.hash);
  assert.ok(now.expires > Date.now() + 29 * DAY, 'another thirty days');
});

test('files from before: read as they are, and nothing new is written until there is something', async (t) => {
  const s = lab(t);
  await s.start();
  const [a, made] = await s.signedIn(register('anna'));
  await a.ask({ t: 'computer', id: newKey(), name: 'Régi PC', os: 'windows' });
  await s.stop();
  const file = s.file('accounts.json');
  const db = JSON.parse(fs.readFileSync(file, 'utf8'));
  assert.deepEqual(Object.keys(db.accounts[0]).sort(), ['computers', 'password', 'passkeys', 'sessions', 'totp', 'totpLast', 'user'].sort());
  assert.deepEqual(Object.keys(db.accounts[0].sessions[0]).sort(), ['expires', 'hash', 'label']);
  await s.start();
  const [, back] = await s.signedIn({ t: 'account-resume', token: made.token });
  assert.equal(back.computers[0].name, 'Régi PC');
  assert.equal(back.computers[0].approved, false);
  // a newer app proves the device; an older one put back on that machine resumes the same sign-in, and is it still
  const pc = device('Régi PC', 'windows');
  const [, proven] = await s.signedIn({ t: 'account-resume', token: made.token }, pc);
  assert.equal(proven.device, pc.id);
  const [older, plain] = await s.signedIn({ t: 'account-resume', token: made.token });
  assert.equal(plain.device, null);
  assert.equal((await older.ask({ t: 'computer', id: pc.id, name: 'Régi PC', os: 'windows' })).computer, pc.id);
  assert.equal((await older.ask({ t: 'computer', id: newKey(), name: 'Más', os: 'windows' })).code, 'account-bad');
  // spoiled devices never become an open account
  await s.stop();
  for (const bad of [{ devices: 'x' }, { devices: [{ id: 'x' }] }, { devices: [{ id: newKey(), name: 'X', os: 'web', added: 1, seen: 1, approved: 'igen' }] }]) {
    fs.writeFileSync(file, JSON.stringify({ version: 1, accounts: [{ ...db.accounts[0], ...bad }] }));
    await assert.rejects(s.start());
  }
  fs.writeFileSync(file, JSON.stringify(db));
});

test('a computer says how it is: always available, open to its owner\'s devices, locked, in use, waiting', async (t) => {
  const s = lab(t);
  await s.start();
  const mac = device('MacBook', 'mac');
  const pc = device('Gamer PC', 'windows');
  const [a] = await s.signedIn(register('anna'), mac);
  const [host] = await s.signedIn(login('anna'), pc);
  assert.equal((await host.ask({ t: 'computer', id: newKey(), name: 'Más', os: 'windows' })).code, 'account-bad', 'only as the device it signed in on');
  await host.ask({ t: 'computer', id: pc.id, name: pc.name, os: pc.os });
  const seen = async (check) => (await a.next((m) => m.t === 'computers' && m.list.some((c) => c.id === pc.id && check(c)))).list.find((c) => c.id === pc.id);
  const plain = await seen((c) => c.online);
  assert.deepEqual([plain.approved, plain.always, plain.own, plain.locked, plain.busy, plain.needs], [false, false, false, false, '', '']);
  await a.ask({ t: 'device-approve', id: pc.id, password: PASSWORD });
  await seen((c) => c.approved);
  host.send({ t: 'computer-state', always: true, own: true, locked: false, busy: 'MacBook\u202e', needs: '' });
  const busy = await seen((c) => c.always);
  assert.deepEqual([busy.own, busy.busy], [true, 'MacBook']);
  host.send({ t: 'computer-state', always: true, own: true, locked: true, busy: '', needs: 'format c:' });
  assert.equal((await seen((c) => c.locked)).needs, '', 'only what it can wait for');
  host.send({ t: 'computer-state', always: true, own: true, locked: true, needs: 'capture' });
  assert.equal((await seen((c) => c.needs)).needs, 'capture');
  // (the same again: nobody is told; one that is no computer of the account has nothing to say)
  await new Promise((r) => setTimeout(r, 100));
  a.send({ t: 'computer-state', always: true });
  host.send({ t: 'computer-state', always: true, own: true, locked: true, needs: 'capture' });
  await a.none((m) => m.t === 'computers' && m.list.some((c) => c.id === mac.id));
  host.close();
  const off = await seen((c) => !c.online);
  assert.deepEqual([off.always, off.locked, off.needs], [false, false, '']);
});

test('the account\'s rooms: its permanent one waits in the list; given up, its code and invitations are gone', async (t) => {
  const s = lab(t);
  await s.start();
  const [a] = await s.signedIn(register('anna'), device('MacBook', 'mac'));
  const [b] = await s.signedIn(login('anna'), device('Chrome'));
  const [other] = await s.signedIn(register('bela'), device('Más'));
  const rooms = (pred) => a.next((m) => m.t === 'computers' && pred(m.rooms)).then((m) => m.rooms);
  // shared from a browser: it is no computer of the account, its room is the account's all the same
  const hosted = await b.ask({ t: 'host', permanent: true }, is('hosted'));
  assert.deepEqual(await rooms((r) => r.length === 1), [{ code: hosted.code, kind: 'screen', permanent: true, sharing: true, live: false, computer: null }]);
  const { token } = await b.ask({ t: 'invite', ttl: 3600, uses: 0, viewers: 2 }, is('invite'));
  b.close();
  assert.deepEqual((await rooms((r) => r.length === 1 && !r[0].sharing))[0], { code: hosted.code, kind: 'screen', permanent: true, sharing: false, live: false, computer: null });
  // (a room that is not permanent goes from the list with its sharer)
  const [c] = await s.signedIn(login('anna'), device('Firefox'));
  const brief = await c.ask({ t: 'host' }, is('hosted'));
  assert.equal((await rooms((r) => r.length === 2))[0].code, brief.code, 'what is shared now comes first');
  c.close();
  await rooms((r) => r.length === 1);

  assert.equal((await other.ask({ t: 'room-delete', code: hosted.code })).code, 'notfound');
  assert.equal((await other.ask({ t: 'room-delete', code: hosted.code, token: 'x' })).code, 'notfound');
  assert.equal((await a.ask({ t: 'room-delete', code: hosted.code }, (m) => m.t === 'room-deleted')).code, hosted.code);
  const guest = await s.connect();
  assert.equal((await guest.ask({ t: 'join', code: hosted.code, invite: token })).code, 'notfound');
  assert.equal((await a.ask({ t: 'host', resume: { code: hosted.code, token: hosted.token } }, (m) => ['hosted', 'error'].includes(m.t))).code === hosted.code, false, 'its sharer cannot take it back');

  // one that is shared now: who shares it is told, who watches it leaves; its token gives it up, too
  const [d] = await s.signedIn(login('anna'), device('Safari'));
  const live = await d.ask({ t: 'host', permanent: true }, is('hosted'));
  const v = await s.connect();
  const inv = await d.ask({ t: 'invite', ttl: 3600, uses: 1, viewers: 1 }, is('invite'));
  await v.ask({ t: 'join', code: live.code, invite: inv.token }, is('joined'));
  assert.equal((await other.ask({ t: 'room-delete', code: live.code, token: live.token }, (m) => m.t === 'room-deleted')).code, live.code);
  assert.equal((await d.next(is('closed'))).reason, 'deleted');
  assert.equal((await v.next(is('closed'))).reason, 'deleted');
  await s.start();
  const [, back] = await s.signedIn(login('anna'), device('MacBook', 'mac'));
  assert.deepEqual(back.rooms, []);
});

test('an account that is deleted takes its rooms with it', async (t) => {
  const s = lab(t);
  await s.start();
  const [a] = await s.signedIn(register('anna'), device('MacBook', 'mac'));
  const [b] = await s.signedIn(login('anna'), device('Chrome'));
  const { code, token } = await b.ask({ t: 'host', permanent: true }, is('hosted'));
  await a.ask({ t: 'account-delete', password: PASSWORD }, (m) => m.t === 'account' && m.user === null);
  assert.equal((await b.next(is('closed'))).reason, 'deleted');
  await s.start();
  const [c] = await s.signedIn(register('bela'));
  assert.equal((await c.ask({ t: 'host', resume: { code, token } }, (m) => ['hosted', 'error'].includes(m.t))).code === code, false);
  assert.equal((await c.ask({ t: 'join', code }, (m) => ['joined', 'error'].includes(m.t))).code, 'notfound');
});

test('an invitation with a code of its own: typed alone it opens the room, for as long and as often as it was made for', async (t) => {
  const s = lab(t);
  await s.start();
  const [a] = await s.signedIn(register('anna'), device('MacBook', 'mac'));
  const { code: room } = await a.ask({ t: 'host', permanent: true }, is('hosted'));
  const join = (c, msg) => c.ask({ t: 'join', ...msg }, (m) => ['joined', 'error'].includes(m.t));
  const plain = await a.ask({ t: 'invite', ttl: 3600 }, is('invite'));
  assert.equal(plain.pass, undefined);
  assert.equal(plain.short, false);
  assert.equal((await a.ask({ t: 'invite', ttl: 3600, short: 'igen' })).code, 'invite-bad');

  const once = await a.ask({ t: 'invite', ttl: 3600, uses: 1, viewers: 1, short: true }, is('invite'));
  assert.match(once.pass, /^[a-hjkmnp-z2-9]{10}$/);
  assert.equal(once.short, true);
  const guest = await s.connect();
  const joined = await join(guest, { code: once.pass.toUpperCase() });
  assert.equal(joined.code, room);
  assert.equal(joined.inviteExpires, once.expires);
  const list = await a.next((m) => m.t === 'invites' && m.list.some((i) => i.id === once.id && i.watching === 1));
  assert.equal(list.list.find((i) => i.id === once.id).pass, undefined, 'the code is told once');
  // used: another guest does not come in – the first comes back with its own token, after a restart, too
  assert.equal((await join(await s.connect(), { code: once.pass })).code, 'invite');
  await s.start();
  const [a2] = await s.signedIn(login('anna'), device('MacBook', 'mac'));
  assert.equal((await join(await s.connect(), { code: once.pass, guest: joined.guest })).code, room);
  assert.equal(fs.readFileSync(s.file('rooms.json'), 'utf8').includes(once.pass), false, 'kept only so that it cannot be read back');

  // never taken for a room's code, or cut to one: the room is there, the longer code is not
  for (const wrong of [`${room}x`, `${room}abc`, room.slice(0, 5), `${room}${'a'.repeat(25)}`]) assert.equal((await join(a2, { code: wrong })).code, 'notfound', wrong);
  assert.equal((await join(a2, { code: `${room}${'a'.repeat(26)}` })).code, room, 'an older app sends the code and the key run together');

  // with an access code besides, and taken back
  const res = await a2.ask({ t: 'host', permanent: true }, is('hosted'));
  const pin = await a2.ask({ t: 'invite', ttl: 0, uses: 0, viewers: 3, short: true, numeric: true }, is('invite'));
  const g = await s.connect();
  assert.equal((await join(g, { code: pin.pass })).code, 'invite-access');
  assert.equal((await join(g, { code: pin.pass, inviteAccess: pin.code })).code, res.code);
  a2.send({ t: 'revoke', id: pin.id });
  assert.equal((await g.next(is('closed'))).reason, 'revoked');
  assert.equal((await join(g, { code: pin.pass, inviteAccess: pin.code })).code, 'invite');
  // guessing: a few wrong ones, and no more from there – not even with a good one
  const good = await a2.ask({ t: 'invite', ttl: 300, uses: 0, viewers: 3, short: true }, is('invite'));
  let last = '';
  for (let i = 0; i < 12 && last !== 'rate'; i++) last = (await join(g, { code: 'aaaaaaaaaa' })).code;
  assert.equal(last, 'rate');
  assert.equal((await join(g, { code: good.pass })).code, 'rate');
});

test('the two servers read each other\'s files: devices, sign-ins, rooms and codes', { skip: !process.env.SCREEEN_SERVER_BINARY }, async (t) => {
  for (const nodeFirst of [true, false]) {
    const s = lab(t);
    await s.start({ node: nodeFirst });
    const mac = device('MacBook', 'mac');
    const phone = device('Telefon – „új”');
    const [a, made] = await s.signedIn(register('anna'), mac);
    const [, second] = await s.signedIn(login('anna'), phone);
    await a.ask({ t: 'device-approve', id: phone.id, password: PASSWORD });
    await s.signedIn(login('anna'), device('Vár'));
    const { code } = await a.ask({ t: 'host', permanent: true }, is('hosted'));
    const inv = await a.ask({ t: 'invite', ttl: 3600, uses: 3, viewers: 2, short: true }, is('invite'));
    await s.start({ node: !nodeFirst });
    const [, one] = await s.signedIn({ t: 'account-resume', token: made.token }, mac);
    assert.deepEqual(names(one.devices), ['MacBook', 'Telefon – „új”', 'Vár (vár)']);
    assert.equal(one.device, mac.id);
    assert.deepEqual(one.rooms, [{ code, kind: 'screen', permanent: true, sharing: false, live: false, computer: null }]);
    const [, two] = await s.signedIn({ t: 'account-resume', token: second.token }, phone);
    assert.equal(two.device, phone.id);
    const guest = await s.connect();
    assert.equal((await guest.ask({ t: 'join', code: inv.pass }, (m) => ['joined', 'error'].includes(m.t))).code, code);
  }
});
