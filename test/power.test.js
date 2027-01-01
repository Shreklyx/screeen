// What the page asks a computer about its start (public/power.js), against a made-up computer: what it says is told as it is, a
// restart is asked for once – whatever breaks meanwhile –, another computer does the waking, and nothing that comes from there is
// taken on trust. Then which connections that needs, and when. The cases are the apps' own (native/tests/power_test.cpp,
// start_links_test.cpp); against a real one: test/browser/start_native.py.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

for (const name of ['power.js', 'power-words.js']) vm.runInThisContext(fs.readFileSync(new URL(`../public/${name}`, import.meta.url), 'utf8'), { filename: name });
const { Power, Links } = globalThis.ScreenSharePower;
const words = globalThis.ScreenSharePowerWords;

const T0 = Date.UTC(2026, 11, 31, 12, 0, 0);
const settle = () => new Promise((r) => setImmediate(r)); // (what is told is told a moment later)
const copy = (x) => JSON.parse(JSON.stringify(x));

const net = (over = {}) => ({ name: 'Ethernet', mac: 'A4:BB:6D:01:02:03', kind: 'wire', up: true, can: true, armed: true, v4: ['192.168.7.0/24'], ...over });
const facts = (over = {}) => ({ at: T0 - 60e3, started: T0 - 9e6, maker: 'LENOVO', model: 'Gep 1', biosVersion: '1.2', boot: 'uefi', firmware: true, right: true, service: 'running',
  power: { s3: true, s4: true, hiber: true, s0ix: false, fast: false }, console: { amt: false, controller: false }, nets: [net()], ...over });
const rows = [['wake', 'new', 'armed'], ['poweron', 'new', 'off'], ['restart', 'yes', 'right'], ['firmware', 'yes', 'told'], ['bios', 'yes', 'smbios'], ['picture', 'no', 'console'], ['keys', 'no', 'console'], ['back', 'new', 'signin']]
  .map(([id, state, why]) => ({ id, state, why }));
const report = (over) => ({ facts: facts(over), trials: {}, rows });
const there = (over = {}) => ({ power: 'there', can: true, why: '', os: 'windows', name: 'PC', started: T0 - 9e6, locked: false, checking: false, report: report(), ...over });

/** The page's side with a clock of its own: what it told last of each computer, and what it keeps. */
function page(t, { storage = { known: null }, now = T0, ...limits } = {}) {
  if (!t.clock) {
    t.mock.timers.enable({ apis: ['setTimeout', 'Date'], now });
    t.clock = true;
  }
  const told = new Map();
  let channels = 0;
  const power = new Power({
    tell: (of) => { (told.get(of.host) || told.set(of.host, []).get(of.host)).push(of); },
    load: () => copy(storage.known), save: (known) => { storage.known = copy(known); },
    ways: { load: () => copy(storage.ways ?? null), save: (ways) => { storage.ways = copy(ways); } }, ...limits,
  });
  return {
    power, storage, told,
    last: (host = 'pc') => told.get(host)?.at(-1),
    way: (host = 'pc') => told.get(host)?.at(-1)?.way?.state || '',
    steps: (host = 'pc') => (told.get(host)?.at(-1)?.way?.times || []).map(([s]) => s).join(' '),
    wake: (host = 'pc') => told.get(host)?.at(-1)?.wake,
    async ask(r, host = 'pc') { power.ask({ host, ...r }); await settle(); },
    /** A connection with one: what was said to it, and its words. */
    async open(host = 'pc', first = there()) {
      const channel = ++channels, out = [];
      power.opened(channel, host, (m) => out.push(copy(m)));
      const s = {
        channel, out,
        said: (what) => out.filter((m) => m.power === what),
        async say(m) { power.said(channel, copy(m)); await settle(); },
        async picture() { power.picture(channel); await settle(); },
        async cut() { power.closed(channel); await settle(); },
      };
      await settle();
      if (first) await s.say(first);
      return s;
    },
  };
}
const after = async (t, ms) => { t.mock.timers.tick(ms); await settle(); };

test('what the computer says of itself: told, asked for again only once at a time, and kept when it is gone', async (t) => {
  const p = page(t);
  const s = await p.open('pc', null);
  assert.deepEqual(s.out, [{ power: 'hello' }]);
  assert.ok(p.last().open && !p.last().can && p.last().why === '' && !p.last().checking && !p.last().report);
  await s.say(there());
  const e = p.last();
  assert.ok(e.can && e.os === 'windows' && e.name === 'PC' && !e.checking && e.report.rows.length === 8);
  assert.deepEqual(e.report.facts, facts());
  await p.ask({ check: true });
  assert.ok(p.last().checking, 'it does not say that it is being looked at');
  await s.say(there({ checking: true }));
  await p.ask({ check: true });
  assert.equal(s.said('check').length, 1);
  await s.say(there({ report: report({ biosVersion: '1.3' }) }));
  assert.ok(!p.last().checking && p.last().report.facts.biosVersion === '1.3');
  await p.ask({ online: false }); // (the account's list is behind: the connection is there)
  assert.ok(p.last().open && p.last().can);
  await p.ask({ check: true });
  await s.cut();
  const gone = p.last();
  assert.ok(!gone.open && !gone.can && !gone.checking && gone.why === 'offline' && gone.report.facts.biosVersion === '1.3');
  await p.ask({ check: true });
  assert.equal(s.said('check').length, 2, 'asked without a connection');
  p.power.picture(99);
  p.power.closed(99);
  p.power.said(99, there());
});

test('what was found out outlives the page, goes with the computer – and with the account', async (t) => {
  const storage = { known: null };
  const first = page(t, { storage });
  await first.open();
  await first.open('masik', there({ name: 'Masik' }));
  let p = page(t, { storage });
  assert.ok(p.power.of('pc').report && p.power.of('ismeretlen') === null);
  await p.ask({}, '');
  assert.ok(p.last().report.facts.model === 'Gep 1' && p.last().name === 'PC' && !p.last().open && p.last().why === 'offline');
  await p.ask({ forget: true });
  p = page(t, { storage });
  await p.ask({}, '');
  assert.ok(!p.last() && p.last('masik').report);
  p.power.ask({ forget: true });
  assert.ok(!p.power.of('masik'));
  assert.deepEqual(storage.known, { hosts: {} });
  p = page(t, { storage });
  await p.ask({}, '');
  assert.equal(p.told.size, 0);
});

test('two tabs: neither takes back what the other has found out', async (t) => {
  const storage = { known: null };
  const a = page(t, { storage }), b = page(t, { storage });
  await a.open('egyik');
  await after(t, 10);
  await b.open('egyik', there({ report: report({ biosVersion: '1.3' }) }));
  await after(t, 10);
  await a.open('masik', there({ report: report({ model: 'Gep 2' }) })); // (the first one writes: what it has of the other computer is older)
  assert.equal(storage.known.hosts.egyik.report.facts.biosVersion, '1.3');
  assert.equal(storage.known.hosts.masik.report.facts.model, 'Gep 2');
  await a.ask({}, '');
  assert.equal(a.last('egyik').report.facts.biosVersion, '1.3');
  await b.open('harmadik');
  await a.ask({ forget: true }, 'egyik');
  assert.deepEqual(Object.keys(storage.known.hosts).sort(), ['harmadik', 'masik']);
});

for (const how of ['windows', 'firmware']) {
  test(`the whole way of a restart (${how})`, async (t) => {
    const p = page(t), near = how === 'firmware';
    let s = await p.open();
    await s.picture();
    await p.ask({ restart: how, near });
    const [m] = s.said('restart');
    assert.match(m.x, /^[0-9a-f]{16}$/);
    assert.deepEqual(m, { power: 'restart', x: m.x, how, ...(near ? { near: true } : {}) });
    assert.equal(p.way(), 'sent');
    await s.say({ power: 'restart', x: m.x, stage: 'going' });
    await p.ask({ restart: how, near }); // (pressed again)
    await after(t, 8000);
    await s.say({ power: 'restart', x: m.x, stage: 'waits' });
    await s.say({ power: 'restart', x: m.x, stage: 'waits' });
    await s.say({ power: 'restart', x: m.x, stage: 'going' }); // (an old word: it does not go back)
    assert.equal(p.way(), 'waits');
    assert.equal(s.said('restart').length, 1, 'asked twice');
    await after(t, 5000);
    await s.cut();
    await after(t, 60000);
    assert.equal(p.way(), 'gone', 'it went on by itself');
    s = await p.open('pc', there({ locked: true, started: T0 + 40000, back: { x: m.x, how } }));
    assert.equal(p.way(), 'back');
    await s.picture(); // (the lock screen's, or none: it is not the desktop)
    assert.equal(p.way(), 'back');
    assert.equal(s.said('seen').length, 0);
    await s.say(there({ started: T0 + 40000, back: { x: m.x, how } }));
    assert.equal(p.way(), 'seen');
    assert.equal(p.steps(), 'sent going waits gone back desk seen');
    assert.deepEqual(s.said('seen'), [{ power: 'seen', x: m.x }]);
    assert.equal(s.said('restart').length, 0, 'asked once more after it came back');
    await s.say(there({ started: T0 + 40000, report: { ...report(), trials: { [near ? 'firmware' : 'restart']: { asked: T0, back: T0 + 80000 } } } }));
    assert.equal(p.way(), 'seen');
    const view = words.page(p.last(), 'PC', true, Date.now());
    assert.ok(view.way.length === 7 && view.wayOver);
    await p.ask({ done: true });
    assert.equal(p.way(), '');
  });
}

test('the desktop is there, and its picture comes later – the one from before the start is not it', async (t) => {
  const p = page(t);
  const s = await p.open();
  await s.picture();
  await p.ask({ restart: 'windows' });
  const { x } = s.said('restart')[0];
  await s.say({ power: 'restart', x, stage: 'going' });
  await s.cut();
  await after(t, 50000);
  const quiet = await p.open('pc', there({ started: T0 + 30000 })); // (it does not say whose start it was: by its clock it has started since)
  assert.equal(p.way(), 'desk');
  await quiet.cut();
  assert.equal(p.way(), 'gone'); // (broken off once more)
  const again = await p.open('pc', there({ started: T0 + 30000, back: { x, how: 'windows' } }));
  assert.equal(p.way(), 'desk');
  await again.picture();
  assert.equal(p.way(), 'seen');
  await again.picture();
  assert.equal(again.said('seen').length, 1);
});

test('a computer that is locked, or has started again, without being asked to: that is no restart of ours', async (t) => {
  const p = page(t);
  await (await p.open('pc', there({ locked: true }))).cut();
  await p.open('pc', there({ started: T0, back: { x: '', how: 'windows' } }));
  assert.ok(p.way() === '' && p.last().can);
});

test('when it started is only compared with what it has said before', async (t) => {
  const p = page(t);
  let s = await p.open('pc', there({ started: undefined }));
  await p.ask({ restart: 'windows' });
  await s.cut();
  s = await p.open();
  assert.ok(p.way() === 'no' && p.last().way.why === 'stopped', 'the first word about it was taken for a start');
  await s.say(there({ started: 0 }));
  await p.ask({ restart: 'windows' });
  await s.cut();
  s = await p.open('pc', there({ started: T0 + 60000 }));
  assert.equal(p.way(), 'desk', 'a word without it made it forget');
});

test('going home loads the page anew: the restart that runs is followed on, and never asked for again', async (t) => {
  const storage = { known: null };
  let p = page(t, { storage });
  const s = await p.open();
  await p.ask({ restart: 'windows' });
  const [{ x }] = s.said('restart');
  await s.say({ power: 'restart', x, stage: 'going' });
  await after(t, 3000);
  p = page(t, { storage }); // (the same tab: that page is gone, and its connection)
  await p.ask({}, '');
  assert.equal(p.steps(), 'sent going gone');
  assert.deepEqual(p.last().way.times.map(([, at]) => at), [T0, T0, T0 + 3000]);
  await p.ask({ restart: 'windows' });
  assert.equal(p.steps(), 'sent going gone', 'another one was begun');
  let back = await p.open('pc', there({ started: T0 + 20000, back: { x, how: 'windows' } }));
  assert.ok(p.steps() === 'sent going gone desk' && !back.said('restart').length);
  await back.picture();
  assert.equal(p.steps(), 'sent going gone desk seen');
  // (what is over is shown until it is read)
  p = page(t, { storage });
  await p.ask({}, '');
  assert.equal(p.steps(), 'sent going gone desk seen');
  await p.ask({ done: true });
  assert.ok(p.way() === '' && Object.keys(storage.ways).length === 0);
  // the page went before the computer answered: nobody knows whether it was asked
  back = await p.open();
  await p.ask({ restart: 'firmware', near: true });
  p = page(t, { storage });
  await p.ask({}, '');
  assert.deepEqual([p.steps(), p.last().way.how], ['sent unsure', 'firmware']);
  // … forgotten with the computer, and with the account
  await p.ask({ forget: true });
  assert.deepEqual(storage.ways, {});
  back = await p.open();
  await p.ask({ restart: 'windows' });
  assert.equal(Object.keys(storage.ways).length, 1);
  p.power.ask({ forget: true });
  assert.deepEqual(storage.ways, {});
});

test('a restart kept in the tab is taken only as what it can be, and not for ever', async (t) => {
  const way = (over) => ({ x: 'a1', how: 'windows', state: 'gone', why: '', times: [['sent', T0 - 5000], ['gone', T0 - 4000]], ...over });
  const from = async (ways) => {
    const p = page(t, { storage: { known: null, ways } });
    await p.ask({}, '');
    return p;
  };
  for (const ways of [null, 5, [], [way()], 'x', { pc: null }, { pc: 5 }, { pc: way({ state: 'kész' }) }, { pc: way({ state: undefined }) }, { pc: way({ how: 'más' }) }, { pc: way({ times: 'x' }) },
    { pc: way({ times: [['sent']] }) }, { pc: way({ times: [['kész', T0]] }) }, { pc: way({ times: [['sent', -1], 7, null] }) },
    { pc: way({ times: [['gone', T0 - 13 * 3600e3]] }) }, { pc: way({ times: [['gone', T0 + 13 * 3600e3]] }) }]) {
    assert.ok(!(await from(ways)).last(), JSON.stringify(ways));
  }
  const p = await from({ pc: way({ times: [null, ['sent', T0 - 11 * 3600e3], ...Array(90).fill(['gone', T0 - 4000])], why: '\u202ex', x: 'a1' }) });
  assert.ok(p.last().way.times.length === 40 && p.last().way.why === 'x' && p.way() === 'gone');
  await p.open('pc', there({ asked: { x: 'a1', how: 'windows', stage: 'waits' } }));
  assert.equal(p.way(), 'waits');
  const many = await from(Object.fromEntries(Array.from({ length: 90 }, (_, i) => [`g${i}`, way()])));
  assert.equal(many.told.size, 64);
});

test('two connections with it: it is gone when both are', async (t) => {
  const p = page(t);
  const a = await p.open(), b = await p.open();
  await p.ask({ restart: 'windows' });
  assert.equal(a.said('restart').length + b.said('restart').length, 1);
  const { x } = [...a.said('restart'), ...b.said('restart')][0];
  await b.say({ power: 'restart', x, stage: 'going' });
  await a.cut();
  assert.ok(p.last().open && p.way() === 'going');
  await b.cut();
  assert.ok(!p.last().open && p.way() === 'gone');
});

test('a restart that does not come about says why, and the next one can be asked for', async (t) => {
  const p = page(t);
  const s = await p.open();
  const refused = async (r, why) => {
    await p.ask(r);
    await s.say({ power: 'restart', x: s.said('restart').at(-1).x, stage: 'no', why });
    assert.ok(p.way() === 'no' && p.last().way.why === why, JSON.stringify(p.last().way));
  };
  await refused({ restart: 'firmware' }, 'near');
  await refused({ restart: 'windows' }, 'noright');
  await p.ask({ restart: 'firmware', near: true });
  const { x } = s.said('restart').at(-1);
  await s.say({ power: 'restart', x, stage: 'going' });
  await s.say({ power: 'restart', x: '0'.repeat(16), stage: 'no', why: 'stopped' }); // (another one's)
  assert.equal(p.way(), 'going');
  await s.say({ power: 'restart', x, stage: 'no', why: 'stopped' });
  assert.ok(p.way() === 'no' && p.last().way.why === 'stopped');
  await s.say({ power: 'restart', x, stage: 'waits' });
  assert.equal(p.way(), 'no', 'what is over goes on');
  // the permission is taken away: nothing goes out any more
  await s.say(there({ can: false, why: 'control' }));
  assert.ok(!p.last().can && p.last().why === 'control' && p.last().report);
  const before = s.out.length;
  await p.ask({ restart: 'windows' });
  assert.ok(p.way() === 'no' && p.last().way.why === 'control');
  await p.ask({ check: true });
  assert.equal(s.out.length, before);
  await s.cut();
  await p.ask({ restart: 'windows' });
  assert.ok(p.way() === 'no' && p.last().way.why === 'offline');
  assert.equal(new Set(s.said('restart').map((m) => m.x)).size, s.said('restart').length, 'a number was used twice');
});

test('the line breaks before the answer: nobody asks again, and what became of it is found out', async (t) => {
  const p = page(t);
  let s = await p.open();
  const broken = async () => {
    await p.ask({ done: true });
    await p.ask({ restart: 'windows' });
    const { x } = s.said('restart').at(-1);
    await s.cut();
    assert.equal(p.way(), 'unsure');
    return x;
  };
  let x = await broken();
  s = await p.open(); // (it knows of none: it did not get there, or was stopped)
  assert.ok(p.way() === 'no' && p.last().way.why === 'stopped' && !s.said('restart').length);
  x = await broken();
  s = await p.open('pc', there({ asked: { x, how: 'windows', stage: 'going' } }));
  assert.ok(p.way() === 'going' && !s.said('restart').length);
  await s.cut();
  s = await p.open('pc', there({ asked: { x, how: 'windows', stage: 'waits' } }));
  assert.ok(p.way() === 'waits' && !s.said('restart').length);
  await s.say({ power: 'restart', x, stage: 'no', why: 'stopped' });
  x = await broken();
  s = await p.open('pc', there({ started: T0 - 9e6 + 15000 })); // (its clock was set right: no start)
  assert.equal(p.way(), 'no');
  x = await broken();
  s = await p.open('pc', there({ started: T0 + 60000, back: { x, how: 'windows' } }));
  assert.ok(p.way() === 'desk' && !s.said('restart').length);
});

test('waking: another computer of the account does it, or nobody can', async (t) => {
  const p = page(t);
  const system = there({ can: false, why: 'system', os: 'mac', name: 'Otthoni', report: undefined });
  await p.ask({ wake: true }, 'ismeretlen');
  assert.deepEqual([p.wake('ismeretlen').state, p.wake('ismeretlen').why], ['no', 'unknown']);
  let pc = await p.open('pc', there({ report: report({ nets: [net(), net({ name: 'Wi-Fi', mac: 'A4:BB:6D:01:02:04', can: false }), net({ mac: '' }), net({ mac: 'A4:BB:6D:01:02:05', can: undefined, v4: undefined })] }) }));
  await p.ask({ wake: true });
  assert.ok(!pc.said('wake').length && p.wake().state === 'no', 'it was asked to wake itself');
  await pc.cut();
  await p.ask({ wake: true });
  assert.deepEqual([p.wake().state, p.wake().why, p.wake().asked], ['no', 'browser', 0]);
  const helper = await p.open('otthoni', system);
  assert.ok(p.last('otthoni').open && p.last('otthoni').why === 'system');
  const answer = (h, a) => h.say({ power: 'wake', x: h.said('wake').at(-1).x, ...a });
  await p.ask({ wake: true });
  assert.deepEqual([p.wake().state, p.wake().asked], ['asked', 1]);
  assert.deepEqual(helper.said('wake')[0], { power: 'wake', x: helper.said('wake')[0].x, nets: [{ mac: 'A4:BB:6D:01:02:03', v4: ['192.168.7.0/24'] }, { mac: 'A4:BB:6D:01:02:05', v4: [] }] });
  await p.ask({ wake: true }); // (pressed again)
  assert.equal(helper.said('wake').length, 1);
  await answer(helper, { sent: ['192.168.7.0/24'] });
  assert.deepEqual([p.wake().state, p.wake().by, p.wake().nets, p.wake().here, p.wake().why], ['sent', 'Otthoni', ['192.168.7.0/24'], 0, '']);
  await after(t, 60000);
  assert.ok(p.wake().state === 'sent' && p.wake().here === 0 && helper.said('wake').length === 1, 'it went on by itself, or asked again');
  // the account says that it is there; then it does, and hears how long ago that was asked for
  await p.ask({ online: true });
  assert.deepEqual([p.wake().state, p.wake().here], ['sent', T0 + 60000]);
  await after(t, 4000);
  await p.ask({ online: true });
  pc = await p.open();
  assert.deepEqual([p.wake().state, p.wake().here], ['here', T0 + 60000]);
  assert.deepEqual(pc.said('woken'), [{ power: 'woken', ago: 64000 }]);
  await pc.say(there());
  assert.equal(pc.said('woken').length, 1);
  await pc.cut();
  // (nobody but itself tells that it is there)
  await p.ask({ wake: true });
  await answer(helper, { sent: ['192.168.7.0/24'] });
  await after(t, 5000);
  await (await p.open()).cut();
  assert.deepEqual([p.wake().state, p.wake().here], ['here', T0 + 69000]);
  // why not
  for (const [no, why] of [['control', 'control'], ['refused', 'refusedthere'], ['elsewhere', 'browser']]) {
    await p.ask({ wake: true });
    await answer(helper, { no });
    assert.deepEqual([p.wake().state, p.wake().why], ['no', why]);
  }
  // two of them: the one that is not on its network is not the last word – in whichever order they answer
  const far = await p.open('irodai', { ...system, name: 'Irodai' });
  for (const order of [[helper, far], [far, helper]]) {
    await p.ask({ wake: true });
    assert.equal(p.wake().asked, 2);
    for (const h of order) await answer(h, h === far ? { no: 'elsewhere' } : { sent: ['192.168.7.0/24'] });
    assert.deepEqual([p.wake().state, p.wake().by], ['sent', 'Otthoni']);
  }
  await p.ask({ wake: true });
  await answer(far, { no: 'refused' });
  assert.equal(p.wake().state, 'asked');
  await answer(helper, { no: 'control' });
  assert.deepEqual([p.wake().state, p.wake().why], ['no', 'refusedthere']);
  // one goes without a word, the other has never been asked that
  await p.ask({ wake: true });
  await far.cut();
  assert.equal(p.wake().state, 'asked');
  await helper.say({ power: 'wake', x: '', sent: ['x'] });
  await helper.say({ power: 'wake', sent: ['x'] });
  assert.equal(p.wake().state, 'asked');
  await helper.cut();
  assert.equal(p.wake().state, 'no');
  await p.ask({ done: true });
  assert.equal(p.wake(), undefined);
});

test('waking through a computer that is only being connected to', async (t) => {
  const p = page(t);
  await (await p.open()).cut();
  const system = there({ can: false, why: 'system', os: 'mac', name: 'Otthoni', report: undefined });
  await p.ask({ wake: true, help: 1 });
  assert.deepEqual([p.wake().state, p.wake().asked], ['asked', 0]);
  await after(t, 3000);
  const late = await p.open('otthoni', null);
  assert.equal(late.said('wake').length, 0, 'asked before it said anything');
  await late.say(system);
  assert.deepEqual([p.wake().state, p.wake().asked], ['asked', 1]);
  await late.say({ power: 'wake', x: late.said('wake')[0].x, sent: ['192.168.7.0/24'] });
  assert.equal(p.wake().state, 'sent');
  await after(t, 60000);
  assert.equal(p.wake().state, 'sent', 'its time ran out although it was sent');
  await late.cut();
  // one that never comes …
  await p.ask({ wake: true, help: 1 });
  await after(t, 19999);
  assert.equal(p.wake().state, 'asked');
  await after(t, 2);
  assert.deepEqual([p.wake().state, p.wake().why], ['no', 'browser']);
  // … one that is there and is on another network: the others are still waited for, as many as there are
  await p.ask({ wake: true, help: 2 });
  const other = await p.open('masik', { ...system, name: 'Masik' });
  await other.say({ power: 'wake', x: other.said('wake')[0].x, no: 'elsewhere' });
  assert.equal(p.wake().state, 'asked');
  const third = await p.open('harmadik', { ...system, name: 'Harmadik' });
  await third.say({ power: 'wake', x: third.said('wake')[0].x, no: 'elsewhere' });
  assert.equal(p.wake().state, 'no');
  // … one that was asked, and says nothing
  await third.cut();
  await p.ask({ wake: true });
  assert.deepEqual([p.wake().state, p.wake().asked], ['asked', 1]);
  await after(t, 20001);
  assert.equal(p.wake().state, 'no');
  await other.cut();
  // … one that has an app from before all this, and one that is not always reachable
  await p.ask({ wake: true, help: 2 });
  p.power.noPassage('regi', 'old');
  await settle();
  assert.equal(p.wake().state, 'asked');
  p.power.noPassage('kezi', 'service');
  await settle();
  assert.equal(p.wake().state, 'no');
  // … and one that does not answer
  await p.ask({ wake: true, help: 1 });
  const mute = await p.open('nema', null);
  await after(t, 6001);
  assert.deepEqual([p.wake().state, p.last('nema').why], ['no', 'old']);
  await p.ask({ wake: true });
  assert.ok(p.wake().state === 'no' && !mute.said('wake').length, 'one was asked that has not said what it can');
});

test('a computer that does not answer has an app from before all this', async (t) => {
  const p = page(t);
  const s = await p.open('pc', null);
  await after(t, 5999);
  assert.equal(p.last().why, '');
  await after(t, 2);
  assert.ok(p.last().open && !p.last().can && p.last().why === 'old');
  await p.ask({ restart: 'windows' });
  assert.ok(p.way() === 'no' && p.last().way.why === 'old' && !s.said('restart').length);
  await s.say(there()); // (only slow: it answers in the end)
  assert.ok(p.last().can && p.last().why === '');
  await s.cut();
  assert.equal(p.last().why, 'offline');
  const quick = await p.open('pc', null);
  await quick.cut();
  await after(t, 10000); // (and its clock does not come after it is gone)
  assert.equal(p.last().why, 'offline');
  p.power.noPassage('regi', 'old');
  await p.ask({ online: true }, 'regi');
  assert.ok(p.last('regi').open && p.last('regi').why === 'old');
  await p.ask({ online: false }, 'regi');
  assert.ok(!p.last('regi').open && !p.last('regi').can && p.last('regi').why === 'offline');
});

test('whatever comes from there: only what is known of it is kept, and never without end', async (t) => {
  const storage = { known: null };
  const p = page(t, { storage });
  const s = await p.open();
  for (const bad of [null, 5, [], 'x', {}, { power: 5 }, { power: [1] }, { power: null }, { power: 'restart' }, { power: 'restart', x: '', stage: 'going' }, { power: 'wake', x: '', sent: ['x'] }, { power: 'x' }]) await s.say(bad);
  assert.ok(p.way() === '' && !p.wake(), 'it believed what it did not ask for');
  const values = ['abc', ['a', 'b'], null, ...Array.from({ length: 5000 }, () => ['x'.repeat(3000), '\u202efedcba\u0001\u0085\ud800', 'Lenovo WMI'])];
  await s.say({
    power: 'there', can: true, os: 'w'.repeat(5000), name: '\u200b\ud83dgép 😀\u2066', started: 1e300, locked: 'x', checking: 1, asked: [], back: 7,
    report: { facts: { ...facts(), values, titok: 'x', maker: 5, nets: [null, 5, ...Array.from({ length: 400 }, () => net({ v4: Array(50).fill('1') }))] }, trials: { restart: 'x', wake: { at: 'x', from: 5 }, more: {} },
      rows: [null, 'x', { id: 'picture', state: 'yes', why: 'proven', html: '<b>' }, ...Array(100).fill({ id: 'picture', state: 'maybe' }), ...Array(100).fill({ id: 'keys', state: 'no' })] },
  });
  const e = p.last(), f = e.report.facts;
  assert.equal(e.name, 'gép 😀');
  assert.equal(e.os.length, 160);
  assert.ok(!e.locked && !e.checking && JSON.stringify(e).length < 64 * 1024);
  assert.ok(!('titok' in f) && !('maker' in f) && f.values[0][1] === 'fedcba' && f.nets.length === 16 && f.nets[2].v4.length === 8);
  assert.ok(f.values.every((v) => v.length === 3) && JSON.stringify(f.values).length < 25 * 1024);
  assert.deepEqual(e.report.trials, { wake: {} });
  assert.ok(e.report.rows.length === 16 && !('html' in e.report.rows[0]));
  for (const r of [null, 5, [], {}, { facts: null }, { facts: [] }]) {
    await s.say(there({ report: r }));
    assert.equal(p.last().report.facts.biosVersion, '1.2', 'a report that is none took the good one’s place');
  }
  p.power.said(s.channel, JSON.parse('{"power":"there","can":true,"started":1e999,"report":{"facts":{"at":1e999,"started":-1e999},"rows":[{"state":"no","n":1e999}]}}')); // (endless numbers)
  await settle();
  assert.deepEqual(p.last().report, { facts: {}, trials: {}, rows: [{ state: 'no' }] });
  // a storage with something else in it
  for (const known of [5, [], 'x', { hosts: 5 }, { hosts: [] }, { hosts: { a: 5, b: { report: [] }, c: { report: { facts: {} }, told: 'x', os: 5 }, ['b'.repeat(300)]: { report: report() } } }]) {
    const odd = page(t, { storage: { known } });
    await odd.ask({}, '');
    assert.ok(!odd.last('a') && !odd.last('b') && !odd.last('b'.repeat(300)));
  }
  // and no more computers than there is room for
  for (let i = 0; i < 70; i++) {
    await after(t, 1);
    await (await p.open(`gep-${i}`)).cut();
  }
  assert.equal(Object.keys(storage.known.hosts).length, 64);
  assert.ok(storage.known.hosts['gep-69'] && !storage.known.hosts['gep-0']);
});

/* ---- the connections it needs */

const computer = (id, all, online = true) => ({ id, name: id, os: 'windows', online, rooms: all.map(([code, kind]) => ({ code, kind })) });
const account = (...computers) => ({ user: 'anna', computer: 'mac', computers });

/** The page around it: what is open, what was asked, whose words changed. */
function around() {
  const a = { open: [], asked: [], changed: [], says: {} };
  a.links = new Links({
    open(room, says) {
      a.open.push(room);
      a.says[room] = says;
      return () => a.open.splice(a.open.indexOf(room), 1);
    },
    ask: (r) => a.asked.push(r.host + ['online', 'forget', 'wake'].map((k) => (typeof r[k] === 'boolean' ? (r[k] ? '+' : '-') + k : '')).join('') + (r.help ?? '')),
    changed: (host) => a.changed.push(host),
    rooms: (c) => (c.online ? c.rooms : []),
  });
  a.took = () => a.asked.splice(0).join(' ');
  return a;
}
const waking = (host, state) => ({ host, wake: { state } });
const mac = computer('mac', []), pc = computer('pc', [['szoba1', 'remote'], ['film22', 'screen']]), off = computer('pc', [['szoba1', 'remote']], false);

test('a connection with the computer that is looked at: as long as somebody looks, and no other one is there', () => {
  const a = around();
  a.links.look('pc', true);
  assert.ok(!a.open.length && !a.links.online('pc'));
  a.links.account(account(mac, pc));
  assert.deepEqual(a.open, ['szoba1']);
  assert.ok(a.links.online('pc'));
  assert.equal(a.took(), 'mac+online pc+online');
  a.links.account(account(mac, pc));
  assert.ok(a.took() === '' && a.open.length === 1);
  a.says.szoba1('Kapcsolódás a géphez…');
  a.says.szoba1('Kapcsolódás a géphez…');
  assert.ok(a.links.says('pc') === 'Kapcsolódás a géphez…' && a.changed.join() === 'pc');
  // the page watches it: this one goes, and is back when that is over
  const old = a.says.szoba1;
  a.links.taken(['pc']);
  assert.ok(!a.open.length && a.links.says('pc') === '' && a.changed.length === 2);
  old('egy régi szó');
  assert.ok(a.links.says('pc') === '' && a.changed.length === 2);
  a.links.taken([]);
  assert.deepEqual(a.open, ['szoba1']);
  old('egy régi szó');
  assert.equal(a.links.says('pc'), '', 'the connection from before speaks for the new one');
  a.says.szoba1('Új');
  assert.equal(a.links.says('pc'), 'Új');
  // it goes, and is back – in another room
  a.links.account(account(mac, off));
  assert.ok(!a.open.length && a.took() === 'pc-online' && !a.links.online('pc'));
  a.links.account(account(mac, computer('pc', [['szoba9', 'gaming']])));
  assert.ok(a.open.join() === 'szoba9' && a.took() === 'pc+online');
  a.links.account(account(mac, computer('pc', [['film22', 'screen']])));
  assert.ok(!a.open.length, 'into a room that is only watched');
  a.links.account(account(mac, pc));
  a.links.look('pc', false);
  assert.ok(!a.open.length);
  a.links.look('pc', true);
  a.links.account(account(mac));
  assert.ok(!a.open.length && a.took() === 'pc+forget');
  a.links.account(null);
  assert.equal(a.took(), 'mac+forget');
  a.links.look('mac', true);
  a.links.account(account(computer('mac', [['sajat1', 'remote']])));
  assert.ok(!a.open.length, 'connected to itself');
});

test('not let in, and then approved by another device of the account: it is asked again by itself', () => {
  const a = around(), devices = (here) => ({ ...account(mac, pc), devices: [{ id: 'pc', approved: true }, { id: 'mac', approved: here }] });
  a.links.look('pc', true);
  a.links.account(devices(false));
  const first = a.says.szoba1;
  first('Ez a gép nem engedi be ezt az eszközt.');
  a.links.account(devices(false));
  assert.ok(a.says.szoba1 === first && a.open.length === 1, 'the same list: it waits');
  a.links.account(devices(true));
  assert.ok(a.says.szoba1 !== first && a.open.length === 1 && a.links.says('pc') === '' && a.changed.length === 2);
  first('egy régi szó');
  assert.equal(a.links.says('pc'), '');
  // … and one that is there is left alone
  const second = a.says.szoba1;
  second('');
  a.links.account(devices(false));
  assert.ok(a.says.szoba1 === second && a.open.length === 1);
});

test('waking: others are connected to for it, four at most, and no longer than that', () => {
  const home1 = computer('otthoni', [['otthon1', 'remote']]), home2 = computer('garazs', [['garazs1', 'remote']]), seen = computer('tv', [['tv1', 'screen']]);
  let a = around();
  a.links.account(account(mac, off, home1, home2, seen));
  a.links.look('pc', true);
  a.took();
  a.links.wake('pc');
  assert.ok(a.took() === 'pc+wake2' && !a.open.length);
  a.links.told(waking('pc', 'asked'));
  assert.deepEqual(a.open, ['otthon1', 'garazs1']);
  a.links.told(waking('pc', 'asked'));
  a.links.told(waking('masik', 'sent'));
  assert.equal(a.open.length, 2);
  a.links.told(waking('pc', 'sent'));
  assert.ok(!a.open.length, 'the helpers stayed');
  a.links.told(waking('pc', 'asked'));
  assert.ok(!a.open.length, 'connected without being asked');
  // those that are connected already are no helpers to wait for
  a = around();
  a.links.account(account(mac, off, home1, home2), ['otthoni']);
  a.links.look('garazs', true);
  a.took();
  a.links.wake('pc');
  assert.ok(a.took() === 'pc+wake0' && a.open.join() === 'garazs1');
  a.links.told(waking('pc', 'asked'));
  a.links.told(waking('pc', 'no'));
  assert.equal(a.open.join(), 'garazs1');
  a = around();
  a.links.account(account(mac, off, ...Array.from({ length: 9 }, (_, i) => computer(`gep${i}`, [[`gep${i}`, 'remote']]))));
  a.links.wake('pc');
  a.links.told(waking('pc', 'asked'));
  assert.ok(a.asked.at(-1) === 'pc+wake4' && a.open.length === 4);
});
