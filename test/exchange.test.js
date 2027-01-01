// What the page has to do with one of the account's computers beside its picture (public/exchange.js): whether there is a channel,
// who gets what comes on it – and the connection that is for nothing else. Against made-up transports and a made-up server; the
// channel itself: test/direct-bulk.test.js, the real engine at the other end: test/browser/start_native.py.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

vm.runInThisContext(fs.readFileSync(new URL('../public/exchange.js', import.meta.url), 'utf8'), { filename: 'exchange.js' });
const { Exchange, quietly } = globalThis.ScreenShareExchange;

const settle = async () => { for (let i = 0; i < 4; i++) await new Promise((r) => setImmediate(r)); };
const clock = (t) => t.mock.timers.enable({ apis: ['setTimeout', 'setInterval', 'Date'], now: Date.UTC(2027, 0, 1) });
const after = async (t, ms) => { for (let at = 0; at < ms; at += 50) { t.mock.timers.tick(Math.min(50, ms - at)); await settle(); } };
const copy = (x) => JSON.parse(JSON.stringify(x));

/** direct-web.js' create(), made up: what was asked of it, and events when the test says so. */
function transport({ bulk = true, mine = { pub: 'PUB', cands: [{ ip: '192.168.7.2', port: 1 }], tcp: false, aead: ['aes'] } } = {}) {
  const d = {
    controls: [], written: [], released: 0, log: [], event: null,
    sendControl(m) { d.controls.push(copy(m)); },
    openBulk(id) { d.log.push(`open ${id}`); return bulk; },
    closeBulk(id) { d.log.push(`close ${id}`); },
    writeBulk(id, stream, bytes) { d.written.push({ id, stream, message: JSON.parse(new TextDecoder().decode(bytes)) }); return true; },
    releaseBulk(id, n) { d.released += n; },
    async add(role, id, info) { d.log.push(`add ${role} ${id} ${info.session}`); return mine; },
    connect(id, offer) { d.log.push(`connect ${id}`); d.offer = offer; },
    remove(id) { d.log.push(`remove ${id}`); },
    stop() { d.log.push('stop'); },
    onEvent(cb) { d.event = cb; },
  };
  return d;
}
/** One of those who get what comes: everything it was told. */
function part({ picture = false } = {}) {
  const p = { told: [], say: null };
  for (const name of ['opened', 'said', 'closed', 'noPassage', ...(picture ? ['picture'] : [])]) {
    p[name] = (...a) => { if (name === 'opened') p.say = a.pop(); p.told.push([name, ...a]); };
  }
  return p;
}
const bytes = (x) => new TextEncoder().encode(typeof x === 'string' ? x : JSON.stringify(x));
const ASKED = { files: 1 };

test('whether there is a channel: asked until it is answered, and an app from before this never answers', async (t) => {
  clock(t);
  const d = transport(), a = part(), b = part();
  const p = new Exchange({ power: a, clip: b }).beside(d, 'pc');
  assert.equal(d.controls.length, 0);
  p.up();
  assert.deepEqual(d.controls, [ASKED]); // (at once)
  p.up(); // (told twice that it is up: one question)
  await after(t, 499);
  assert.equal(d.controls.length, 1);
  await after(t, 1);
  assert.equal(d.controls.length, 2);
  await after(t, 9500);
  assert.equal(d.controls.length, 21);
  assert.deepEqual([a.told, b.told], [[], []]);
  await after(t, 500);
  assert.deepEqual([a.told, b.told], [[['noPassage', 'pc', 'old']], [['noPassage', 'pc', 'old']]]);
  await after(t, 5000);
  p.on('control', { files: { v: 1 } }); // (so late that it is no answer any more)
  assert.ok(d.controls.length === 21 && a.told.length === 1 && d.log.length === 0);
  p.close();
  assert.equal(a.told.length, 1, 'what was never there cannot end');
});

test('the computer knows this, but nobody has switched on there that it can always be reached', async (t) => {
  clock(t);
  for (const v of [0, '1', null, undefined, NaN]) {
    const d = transport(), a = part();
    const p = new Exchange({ power: a }).beside(d, 'pc');
    p.up();
    assert.ok(p.on('control', { files: { v } }));
    assert.deepEqual(a.told, v === '1' ? [['opened', 1, 'pc']] : [['noPassage', 'pc', 'service']], String(v));
    await after(t, 11000);
    assert.ok(d.controls.length === 1 && a.told.length === 1, 'asked on');
  }
});

test('a channel: each message goes to the one it is for, and nothing else is believed', async (t) => {
  clock(t);
  const d = transport(), power = part({ picture: true }), clip = part();
  const exchange = new Exchange({ power, clip });
  const p = exchange.beside(d, 'pc');
  p.up();
  // (only what is the channel's is taken from the connection's events)
  assert.deepEqual([p.on('control', { screens: 2 }), p.on('control', null), p.on('control', { files: [1] }), p.on('control', { files: 1 }), p.on('state', { state: 'connected' }), p.on('stats', {}), p.on('bulk-room')],
    [false, false, false, false, false, false, true]);
  assert.ok(p.on('control', { files: { v: 2 } }), 'a later version has one too');
  assert.deepEqual([d.log, power.told, clip.told], [['open host'], [['opened', 1, 'pc']], [['opened', 1, 'pc']]]);
  await after(t, 11000);
  assert.equal(d.controls.length, 1);
  p.up(); // (there is one)
  p.on('control', { files: { v: 1 } }); // (the answer to a question that was asked twice)
  assert.ok(d.controls.length === 1 && d.log.length === 1 && power.told.length === 1);
  power.say({ power: 'hello' });
  clip.say({ clip: 'use', on: true, word: 'ő😀' });
  assert.deepEqual(d.written, [{ id: 'host', stream: 0, message: { power: 'hello' } }, { id: 'host', stream: 0, message: { clip: 'use', on: true, word: 'ő😀' } }]);
  p.on('bulk', 0, bytes({ power: 'there', can: true }));
  p.on('bulk', 0, bytes({ clip: 'here' }));
  for (const bad of ['', '{', '[1]', '"power"', '5', 'null', '{"más": 1}', '{"__proto__": {"power": 1}}', '{"toString": 1}']) p.on('bulk', 0, bytes(bad));
  p.on('bulk', 0, Uint8Array.of(0x7b, 0x22, 0xff, 0x22, 0x7d));
  assert.deepEqual(power.told.slice(1), [['said', 1, { power: 'there', can: true }]]);
  assert.deepEqual(clip.told.slice(1), [['said', 1, { clip: 'here' }]]);
  p.on('bulk', 1, new Uint8Array(1000)); // (contents nobody asked for: their place is given back)
  assert.equal(d.released, 1000);
  p.picture();
  assert.deepEqual(power.told.at(-1), ['picture', 1]);
  assert.equal(clip.told.length, 2);
  p.close();
  p.close();
  assert.deepEqual([d.log, power.told.at(-1), clip.told.at(-1)], [['open host', 'close host'], ['closed', 1], ['closed', 1]]);
  const were = power.told.length;
  p.on('bulk', 0, bytes({ power: 'there' }));
  p.on('bulk', 1, new Uint8Array(1000));
  p.picture();
  p.up();
  assert.ok(power.told.length === were && d.released === 1000 && d.controls.length === 1);
  // the next connection is another channel; its picture was faster than the answer to the question
  const q = exchange.beside(transport(), 'pc');
  q.up();
  q.picture();
  assert.equal(power.told.length, were);
  q.on('control', { files: { v: 1 } });
  assert.deepEqual(power.told.slice(were), [['opened', 2, 'pc'], ['picture', 2]]);
});

test('a channel that breaks, or cannot be opened here', async (t) => {
  clock(t);
  const d = transport(), a = part();
  const p = new Exchange({ power: a }).beside(d, 'pc');
  p.up();
  p.on('control', { files: { v: 1 } });
  assert.ok(p.on('bulk-broken'));
  assert.deepEqual(a.told, [['opened', 1, 'pc'], ['closed', 1]]);
  p.up();
  assert.equal(d.controls.length, 1, 'asked again on a channel that broke');
  const none = transport({ bulk: false }), b = part();
  const q = new Exchange({ power: b }).beside(none, 'pc');
  q.up();
  q.on('control', { files: { v: 1 } });
  q.close();
  await after(t, 11000);
  assert.ok(b.told.length === 0 && none.controls.length === 1 && !none.log.includes('close host'));
  // closed while it is being asked
  const r = new Exchange({ power: b }).beside(none, 'pc');
  r.up();
  r.close();
  await after(t, 11000);
  assert.ok(none.controls.length === 2 && b.told.length === 0);
});

/* ---------------------------------------------------------------- the connection that is for nothing else */

/** The page's side of one, with a made-up server and computer. join: what the server answers to each joining, in turn. */
function quiet(t, { join = [{ live: true, hostPresent: true, epoch: 3 }], name = 'Telefon', direct = transport(), media = { profile: 'p', codec: 'c' }, prove = { host: 'PC', psk: 'PSK', answer: { device: 'D', deviceProof: 'DP' } } } = {}) {
  if (!t.clock) { clock(t); t.clock = true; }
  const s = { said: [], sent: [], joins: [], left: 0, direct, power: part() };
  let on = null, n = 0;
  const env = {
    createSignal(hooks) {
      on = hooks;
      return {
        send: (m) => { s.sent.push(copy(m)); },
        async request(m, types) {
          s.joins.push(copy(m));
          assert.deepEqual(types, ['joined']);
          const r = join[Math.min(n++, join.length - 1)];
          if (typeof r === 'string') throw Object.assign(new Error(r), { code: r });
          return r;
        },
        close() { s.left++; },
      };
    },
    signIn: async () => { s.signed = (s.signed || 0) + 1; }, direct: () => direct, media: () => media, prove: async (offer, pub) => { s.proven = [offer.session, pub]; return prove; },
    pub: async () => 'DEVICE', caps: { direct: true }, name: () => name,
  };
  s.close = quietly(env, new Exchange({ power: s.power }), 'ABC-DEF', (why) => s.said.push(why));
  s.atOnce = [...s.said];
  s.open = async () => { on.onOpen(); await settle(); };
  s.hear = async (m) => { on.onMessage(copy(m)); await settle(); };
  s.line = (up) => (up ? on.onOpen() : on.onClose());
  s.state = async (state) => { direct.event('state', 'host', { state }); await settle(); };
  /** The computer calls, and this page answers. */
  s.call = async (k = 1) => {
    await s.hear({ t: 'direct', session: `udp${k}`, secret: 'S' });
    await s.hear({ t: 'signal', from: 'host', data: { type: 'direct-offer', udp: `udp${k}`, session: `s${k}`, pub: 'HP', cands: [], tcp: true, aead: 'aes' } });
  };
  s.signals = () => s.sent.filter((m) => m.t === 'signal').map((m) => m.data);
  return s;
}

test('a connection without a picture: joins, answers that it wants none, and asks whether there is a channel', async (t) => {
  const s = quiet(t);
  assert.deepEqual(s.atOnce, [], 'told at once, before the one that asked for it has it');
  await settle();
  assert.deepEqual(s.said, ['Kapcsolódás a géphez…']);
  await s.open();
  assert.deepEqual(s.joins, [{ t: 'join', code: 'ABC-DEF', caps: { direct: true }, device: 'DEVICE', name: 'Telefon' }]);
  assert.equal(s.signed, 1);
  await s.call();
  assert.deepEqual(s.signals(), [{ type: 'direct-answer', profile: 'p', codec: 'c', pub: 'PUB', cands: [{ ip: '192.168.7.2', port: 1 }], tcp: false, aead: ['aes'], device: 'D', deviceProof: 'DP', quiet: true, session: 's1' }]);
  assert.deepEqual(s.direct.offer, { pub: 'HP', cands: [], tcp: true, aead: 'aes', psk: 'PSK' });
  assert.deepEqual(s.proven, ['s1', 'PUB']);
  assert.equal(s.said.at(-1), 'Közvetlen kapcsolat…');
  assert.equal(s.direct.controls.length, 0);
  await s.state('connected');
  assert.ok(s.said.at(-1) === '' && s.direct.controls.length === 1);
  s.direct.event('control', 'host', { files: { v: 1 } });
  assert.deepEqual(s.power.told, [['opened', 1, 'PC']]); // (the computer's own name for itself: its key, not the room)
  s.direct.event('bulk', 'host', 0, bytes({ power: 'there' }));
  s.direct.event('bulk', 'other', 0, bytes({ power: 'there' }));
  assert.equal(s.power.told.length, 2);
  // what the server tells of the room meanwhile is no news
  await s.hear({ t: 'host-away' });
  await s.hear({ t: 'state', live: false });
  s.line(false);
  assert.equal(s.said.at(-1), '');
  s.close();
  s.close();
  assert.ok(s.left === 1 && s.sent.at(-1).t === 'leave' && s.direct.log.at(-1) === 'stop' && s.power.told.at(-1)[0] === 'closed');
  const were = s.said.length;
  await s.hear({ t: 'host-away' });
  await s.open();
  await s.state('lost');
  await after(t, 60000);
  assert.ok(s.said.length === were && s.joins.length === 1);
});

test('without a picture: it breaks, and comes back by itself', async (t) => {
  const s = quiet(t);
  await s.open();
  await s.call();
  await s.state('connected');
  s.direct.event('control', 'host', { files: { v: 1 } });
  await s.state('lost');
  assert.equal(s.said.at(-1), 'A kapcsolat megszakadt. Újracsatlakozás…');
  assert.deepEqual(s.signals().at(-1), { type: 'recall', session: 's1' });
  assert.deepEqual(s.power.told.at(-1), ['closed', 1]);
  await s.state('lost'); // (of the one that is gone)
  assert.equal(s.signals().length, 2);
  await s.call(2);
  assert.equal(s.signals().at(-1).session, 's2');
  await s.state('connected');
  s.direct.event('control', 'host', { files: { v: 1 } });
  assert.ok(s.said.at(-1) === '' && s.power.told.at(-1)[0] === 'opened' && s.power.told.at(-1)[1] === 2);
  // the computer makes a new one while this one is up: the old one ends first
  await s.call(3);
  assert.deepEqual(s.power.told.at(-1), ['closed', 2]);
  // … the way through is not found
  await s.state('failed');
  assert.equal(s.said.at(-1), 'A kapcsolat nem jött létre. Újrapróbálom…');
  assert.deepEqual(s.signals().at(-1), { type: 'direct-fail', why: 'udp', session: 's3' });
  // the line to the server breaks: the next joining says how far it was, and how many were sent out is not forgotten
  s.line(false);
  assert.equal(s.said.at(-1), 'Megszakadt a kapcsolat a szerverrel, újracsatlakozás…');
  await s.open();
  assert.equal(s.joins.at(-1).epoch, 3);
  assert.equal(s.said.at(-1), 'Kapcsolódás a géphez…');
  await s.hear({ t: 'host-away' });
  assert.equal(s.said.at(-1), 'A gép kapcsolata megszakadt. Várakozás…');
  await s.hear({ t: 'host-back', live: false });
  assert.equal(s.said.at(-1), 'A megosztás szünetel rajta.');
  await s.hear({ t: 'state', live: true });
  assert.equal(s.said.at(-1), 'Kapcsolódás a géphez…');
});

test('without a picture: what the server answers, in words – and only what can change is tried again', async (t) => {
  for (const [code, text] of [['device', 'Ez a gép csak a fiókod saját eszközeit engedi be. Jelentkezz be újra ezen az eszközön.'],
    ['owner', 'Ez a gép egy másik fiókhoz tartozik: csak annak a fióknak az eszközei csatlakozhatnak.'], ['invite', 'Ebbe a szobába csak meghívóval lehet belépni.'],
    ['access', 'Ebbe a szobába jelszóval lehet belépni.'], ['account', 'A gép most nem engedi be ezt az eszközt.'], ['account-auth', 'A gép most nem engedi be ezt az eszközt.'], ['dismissed', 'A gép most nem engedi be ezt az eszközt.']]) {
    const s = quiet(t, { join: [code] });
    await s.open();
    assert.equal(s.said.at(-1), text, code);
    await after(t, 31000);
    assert.ok(s.joins.length === 1 && s.left === 1 && s.direct.log.includes('stop'), code);
    s.close(); // (the one that asked for it does not know that it has ended)
    assert.equal(s.left, 1);
  }
  for (const [code, text, ms] of [['notfound', 'A gép most nem érhető el ezen a kapcsolaton. Újrapróbálom…', 5000], ['full', 'A gépnél már túl sok eszköz van bent. Újrapróbálom…', 5000],
    ['rate', 'Túl sok próbálkozás, várj egy kicsit. Újrapróbálom…', 30000], ['timeout', 'Nem sikerült csatlakozni. Újrapróbálom…', 5000], ['toString', 'Nem sikerült csatlakozni. Újrapróbálom…', 5000]]) {
    const s = quiet(t, { join: [code, { live: true, hostPresent: false }] });
    await s.open();
    assert.equal(s.said.at(-1), text, code);
    await after(t, ms - 50);
    assert.equal(s.joins.length, 1, code);
    await after(t, 50);
    assert.ok(s.joins.length === 2 && s.said.at(-1) === 'A gép kapcsolata megszakadt. Várakozás…', code);
    s.close();
  }
  // it was in, and the room is away for a moment (its computer starts again): sooner
  const s = quiet(t, { join: [{ live: true, hostPresent: true, epoch: 0 }, 'notfound', { live: false, hostPresent: true }], name: '' });
  await s.open();
  assert.ok(!('name' in s.joins[0]));
  await s.open();
  await after(t, 3000);
  assert.deepEqual([s.joins.length, s.joins[2].epoch, s.said.at(-1)], [3, 0, 'A megosztás szünetel rajta.']);
  s.close();
  // the line goes while it is being asked: the next line asks again, nothing is said of it
  const o = quiet(t, { join: ['offline', { live: true, hostPresent: true }] });
  await o.open();
  await after(t, 40000);
  assert.deepEqual([o.joins.length, o.said], [1, ['Kapcsolódás a géphez…']]);
  await o.open();
  assert.equal(o.joins.length, 2);
  // sent out of the room
  await o.hear({ t: 'closed' });
  assert.ok(o.said.at(-1) === 'A gép most nem engedi be ezt az eszközt.' && o.left === 1);
});

test('without a picture: what this page cannot, or may not', async (t) => {
  const old = quiet(t, { direct: null });
  assert.deepEqual(old.atOnce, []);
  await settle();
  assert.ok(old.said.at(-1) === 'Ez a böngésző ehhez túl régi. Frissítsd, vagy használd az alkalmazást.' && old.left === 1);
  const device = 'Ez a gép nem engedi be ezt az eszközt. Hagyd jóvá az eszközt a fiókodban (Eszközök), vagy párosítsd a géppel.';
  for (const [with_, why, text] of [[{ prove: null }, 'device', device], [{ media: null }, 'profile', 'A gépen a Zeylu más változata fut. Frissítsd mindkettőt.'],
    [{ direct: transport({ mine: { error: 'no socket' } }) }, 'unavailable', 'Az átvitel nem indult el. Újrapróbálom…']]) {
    const s = quiet(t, with_);
    await s.open();
    await s.call();
    assert.deepEqual([s.signals(), s.said.at(-1)], [[{ type: 'direct-fail', why, session: 's1' }], text]);
    assert.ok(!s.direct.log.includes('connect host') && s.direct.controls.length === 0);
    s.close();
  }
  const s = quiet(t);
  await s.open();
  for (const [data, text] of [[{ type: 'unsupported', why: 'device' }, device], [{ type: 'unsupported', why: 'profile' }, 'Ezzel a géppel innen most nem jön létre kapcsolat.'], [{ type: 'más' }, null], [null, null], ['x', null]]) {
    const was = s.said.at(-1);
    await s.hear({ t: 'signal', from: 'host', data });
    assert.equal(s.said.at(-1), text ?? was);
  }
  await s.hear({ t: 'signal', from: 'viewer7', data: { type: 'direct-offer', udp: 'x', session: 'y' } });
  // an offer whose session the server has not told yet: waited for, two seconds
  await s.hear({ t: 'signal', from: 'host', data: { type: 'direct-offer', udp: 'udp9', session: 's9', pub: 'HP' } });
  await after(t, 500);
  assert.equal(s.signals().length, 0);
  await s.hear({ t: 'direct', session: 'udp9', secret: 'S' });
  await after(t, 100);
  assert.equal(s.signals().at(-1)?.type, 'direct-answer');
  await s.hear({ t: 'signal', from: 'host', data: { type: 'direct-offer', udp: 'udp10', session: 's10', pub: 'HP' } });
  await after(t, 2100);
  assert.deepEqual(s.signals().at(-1), { type: 'direct-fail', why: 'unavailable', session: 's10' });
});
