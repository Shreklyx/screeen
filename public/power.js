// A computer's own start, asked for from this page – the asking half of native/core/power.{h,cpp} once more, and of
// native/core/start_links.{h,cpp}: the same messages on the sure channel (bulk.js), the same steps, the same care. A restart is
// asked for once and never again by itself; what has become of it is told only from what the computer says, or from its silence.
//
// Otherwise than in the apps: a browser sends nothing into a network, so another of the account's computers does the waking,
// always; what was found out about a computer is kept in the browser's storage; and a restart is followed on the next page of
// the same tab too (going home loads the page anew).
//
// No page, no socket in here: messages are handed over, and what is known of a computer is told (exchange.js, power-view.js;
// the tests: test/power.test.js).
//
// globalThis.ScreenSharePower: { Power, Links }
(() => {
  'use strict';
  const CLOCK_MS = 5000; // two clocks, or one before and after a start, may differ by so much
  const MOST_TEXT = 160, MOST_VALUES = 200, MOST_NETS = 16, MOST_HOSTS = 64, MOST_ROWS = 16, MOST_STEPS = 40;
  const MOST_VALUE_BYTES = 24 * 1024; // (all of it goes in one message: 64 KiB)
  const OLD_WAY_MS = 12 * 3600e3; // (a tab that is opened again so much later: what ran there is over)

  const isObject = (x) => x !== null && typeof x === 'object' && !Array.isArray(x);
  const list = (x) => (Array.isArray(x) ? x : []);
  const str = (x) => (typeof x === 'string' ? x : '');
  const num = (x) => (typeof x === 'number' && Number.isFinite(x) ? x : 0);

  /* ---- what comes from another computer, or from the storage: what is known of it, and no more */

  // (none that turns a line around, none that is not seen; half a character is none)
  const HIDDEN = /[\u0000-\u001f\u007f-\u009f\u200b-\u200f\u2028-\u202e\u2030-\u203f\u2060-\u207f\ud800-\udfff]/;
  /** Text of another computer's: whole characters, none that turns a line around, not endless. */
  function tidy(s) {
    let out = '', n = 0;
    for (const c of str(s)) {
      if (n >= MOST_TEXT) break;
      if (c.length === 1 && HIDDEN.test(c)) continue;
      out += c;
      n++;
    }
    return out;
  }

  const KINDS = {
    string: (v) => (typeof v === 'string' ? tidy(v) : undefined),
    number: (v) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined),
    boolean: (v) => (typeof v === 'boolean' ? v : undefined),
  };
  function take(to, from, kind, ...keys) {
    for (const key of keys) {
      const v = isObject(from) && Object.hasOwn(from, key) ? KINDS[kind](from[key]) : undefined;
      if (v !== undefined) to[key] = v;
    }
    return to;
  }

  function tidyFacts(f) {
    if (!isObject(f)) return null;
    const out = take({}, f, 'number', 'at', 'started');
    take(out, f, 'string', 'maker', 'model', 'version', 'family', 'body', 'boardMaker', 'board', 'boardVersion', 'biosMaker', 'biosVersion', 'biosDate', 'biosRelease', 'boot', 'startedBy', 'service');
    take(out, f, 'boolean', 'secure', 'right', 'firmware');
    if (isObject(f.power)) out.power = take({}, f.power, 'boolean', 's3', 's4', 'hiber', 's0ix', 'fast');
    if (isObject(f.console)) out.console = take({}, f.console, 'boolean', 'amt', 'controller');
    if (isObject(f.woke)) out.woke = take(take({}, f.woke, 'number', 'at'), f.woke, 'string', 'by', 'from');
    if (Array.isArray(f.nets)) {
      out.nets = f.nets.slice(0, MOST_NETS).map((n) => {
        const one = take(take({}, n, 'string', 'name', 'mac', 'kind'), n, 'boolean', 'up', 'can', 'armed');
        one.v4 = list(n?.v4).filter((a) => typeof a === 'string').slice(0, 8).map(tidy);
        return one;
      });
    }
    if (Array.isArray(f.values)) {
      out.values = [];
      let bytes = 0;
      for (const v of f.values) {
        if (!Array.isArray(v) || v.length !== 3) continue;
        const one = v.map(tidy);
        bytes += JSON.stringify(one).length;
        if (bytes > MOST_VALUE_BYTES || out.values.length >= MOST_VALUES) break;
        out.values.push(one);
      }
    }
    return out;
  }

  function tidyTrials(t) {
    const out = {};
    for (const which of ['restart', 'firmware', 'wake', 'poweron']) {
      if (isObject(t) && isObject(t[which])) out[which] = take(take({}, t[which], 'number', 'asked', 'back', 'at'), t[which], 'string', 'from');
    }
    return out;
  }

  const tidyRows = (rows) => list(rows).filter((r) => isObject(r) && ['yes', 'set', 'no', 'new'].includes(r.state)).slice(0, MOST_ROWS)
    .map((r) => take(take({}, r, 'string', 'id', 'state', 'why'), r, 'number', 'at', 'n'));

  /** null: none. */
  function tidyReport(r) {
    const facts = isObject(r) ? tidyFacts(r.facts) : null;
    return facts && { facts, trials: tidyTrials(r.trials), rows: tidyRows(r.rows) };
  }

  /** A computer's adapters: those that can wake it; when it does not say, all of them. */
  const adapters = (facts) => list(facts?.nets).filter((n) => n.can !== false && n.mac).map((n) => ({ mac: n.mac, v4: list(n.v4) }));

  const newX = () => Array.from(crypto.getRandomValues(new Uint8Array(8)), (b) => b.toString(16).padStart(2, '0')).join('');

  /* ---- a restart, and being woken, as they are seen from here */

  const STEPS = ['sent', 'going', 'waits', 'gone', 'back', 'desk', 'seen', 'no', 'unsure'];
  const noWay = () => ({ x: '', how: '', state: '', why: '', times: [] }); // state: one of STEPS ('': none)
  /** One that the page before this one followed; null: none. */
  function tidyWay(w) {
    if (!isObject(w) || !STEPS.includes(w.state) || !['windows', 'firmware'].includes(w.how)) return null;
    const times = list(w.times).filter((t) => Array.isArray(t) && STEPS.includes(t[0]) && num(t[1]) > 0).slice(0, MOST_STEPS).map(([step, at]) => [step, at]);
    if (!times.length || Math.abs(Date.now() - times[times.length - 1][1]) > OLD_WAY_MS) return null;
    return { x: tidy(w.x), how: w.how, state: w.state, why: tidy(w.why), times };
  }
  const noWake = () => ({ // state: sent asked here · no
    x: '', state: '', why: '', by: '', at: 0, here: 0, nets: [],
    asked: 0, help: 0, waits: new Set(), timer: 0, // so many others were asked for it; so many are still to come, and these channels' answers
  });
  const newHost = () => ({
    report: null, told: 0, // … and when it came (by this device's clock: that computer's may have been set back)
    os: '', name: '', why: '', started: 0,
    open: false, can: false, locked: false, checking: false, asked: false, // (asked: a check that has not begun yet)
    way: noWay(), wake: noWake(),
  });

  class Power {
    /** tell(of): what is known of a computer has changed: { host, open, can, why, os, name, locked, checking, report, way, wake }
     *  – as the words take it (power-words.js) –, never at once. load(), save(known): what was found out, and outlives the page;
     *  ways.load(), ways.save(ways): the restarts that are followed, as long as the tab is there. silentMs: a computer that does
     *  not answer for so long has an app from before all this; helpMs: another of the owner's computers that is to wake one is
     *  waited for so long. */
    constructor({ tell, load = () => null, save = () => {}, ways = { load: () => null, save() {} }, silentMs = 6000, helpMs = 20000 }) {
      Object.assign(this, { out: tell, load, save, ways, silentMs, helpMs });
      this.peers = new Map(); // channel → { say, host, picture, told (it has said what it can), timer }
      this.hosts = new Map();
      this.recall();
      const kept = ways.load();
      for (const [host, way] of Object.entries(isObject(kept) ? kept : {}).slice(0, MOST_HOSTS)) {
        const w = tidyWay(way);
        if (w) this.cutOff(Object.assign(this.at(host), { way: w })); // (the connection went with the page)
      }
    }

    at(host) {
      let h = this.hosts.get(host);
      if (!h) this.hosts.set(host, h = newHost());
      return h;
    }
    peerOf(host) {
      for (const p of this.peers.values()) if (p.host === host) return p;
      return null;
    }
    /** Those that wait for another computer's help now, but for this one. */
    waiting(but) { return [...this.hosts].filter(([host, h]) => host !== but && h.wake.state === 'asked'); }

    /* ---- its connections */

    /** The sure channel with this computer is open. say(message): what goes out on it. */
    opened(channel, host, say) {
      const p = { say, host, picture: false, told: false, timer: 0 };
      this.peers.set(channel, p);
      Object.assign(this.at(host), { open: true, can: false, why: '', checking: false });
      say({ power: 'hello' });
      p.timer = setTimeout(() => {
        p.timer = 0;
        if (!p.told) this.noPassage(host, 'old');
      }, this.silentMs);
      this.tell(host);
    }

    /** There is a connection, and none of this on it. old: its app is from before all this; service: nobody has switched on that
     *  it can always be reached. */
    noPassage(host, why) {
      for (const [one, h] of this.waiting(host)) if (h.wake.help > 0) { h.wake.help--; this.wakeOver(one, h); }
      const h = this.at(host);
      if (h.can) return; // (another session with it has heard better)
      Object.assign(h, { open: true, why });
      this.tell(host);
    }

    closed(channel) {
      const p = this.peers.get(channel);
      if (!p) return;
      clearTimeout(p.timer);
      this.peers.delete(channel);
      for (const [host, h] of this.hosts) if (h.wake.waits.delete(channel)) this.wakeOver(host, h);
      if (this.peerOf(p.host)) return; // (another session with it)
      const h = this.at(p.host);
      Object.assign(h, { open: false, can: false, checking: false, asked: false, why: 'offline' });
      this.cutOff(h);
      this.tell(p.host);
    }
    /** No connection with it any more, while it is being started again. */
    cutOff(h) {
      if (h.way.state === 'sent') this.step(h, 'unsure'); // (nobody can say whether it got there: it is not asked again)
      else if (['going', 'waits', 'back', 'desk'].includes(h.way.state)) this.step(h, 'gone');
    }

    /** This session's first picture is here. */
    picture(channel) {
      const p = this.peers.get(channel);
      if (!p || p.picture) return;
      p.picture = true;
      const h = this.at(p.host), before = h.way.state;
      this.follow(p, h);
      if (h.way.state !== before) this.tell(p.host);
    }

    /** A message with "power" in it. */
    said(channel, m) {
      const p = this.peers.get(channel);
      if (!p || !isObject(m)) return;
      const h = this.at(p.host);
      if (m.power === 'there') this.there(p, h, m);
      else if (m.power === 'restart') {
        const { state } = h.way, { stage } = m;
        if (!h.way.x || m.x !== h.way.x || !['sent', 'going', 'waits'].includes(state)) return;
        if (stage === 'no') this.step(h, 'no', m.why);
        else if ((stage === 'going' && state === 'sent') || (stage === 'waits' && state !== 'waits')) this.step(h, stage);
        else return;
      } else if (m.power === 'wake') return this.woke(channel, h, m);
      else return;
      this.tell(p.host);
    }

    there(p, h, m) {
      const first = !p.told;
      p.told = true;
      clearTimeout(p.timer);
      p.timer = 0;
      h.can = m.can === true;
      h.why = h.can ? '' : m.why === 'control' ? 'control' : 'system';
      Object.assign(h, { os: tidy(m.os), name: tidy(m.name), locked: m.locked === true, checking: m.checking === true });
      if (h.checking || !h.can) h.asked = false;
      const report = tidyReport(m.report);
      if (report) Object.assign(h, { report, told: Date.now() });
      const before = h.started, now = num(m.started), { state, x } = h.way;
      if (now > 0) h.started = now;
      if (h.can && ['gone', 'unsure', 'sent', 'going', 'waits'].includes(state)) {
        const lost = state === 'gone' || state === 'unsure';
        if (str(m.back?.x) === x || (before > 0 && now > before + 4 * CLOCK_MS)) this.step(h, h.locked ? 'back' : 'desk'); // (it has started since)
        else if (str(m.asked?.x) === x) {
          if (lost) this.step(h, m.asked.stage === 'waits' ? 'waits' : 'going'); // (only the connection was gone)
        } else if (lost) this.step(h, 'no', 'stopped');
      } else if (state === 'back' && !h.locked) this.step(h, 'desk');
      else if (state === 'desk' && h.locked) this.step(h, 'back');
      if (h.can && (h.wake.state === 'sent' || h.wake.state === 'asked')) { // it is here: was it that? It can say
        h.wake.state = 'here';
        if (!(h.wake.here > 0)) h.wake.here = Date.now();
        p.say({ power: 'woken', ago: Math.max(0, Date.now() - h.wake.at) });
      }
      this.follow(p, h);
      if (report) this.keep();
      if (!first) return;
      for (const [host, other] of this.waiting(p.host)) {
        if (other.wake.help > 0) other.wake.help--;
        this.askOthers(host, other, p);
      }
    }

    step(h, state, why = '') {
      h.way.state = state;
      h.way.why = tidy(why);
      h.way.times.push([state, Date.now()]);
      if (h.way.times.length > MOST_STEPS) h.way.times.splice(1, 1); // (the first one stays: when it was asked for)
      this.keepWays();
    }
    keepWays() { this.ways.save(Object.fromEntries([...this.hosts].filter(([, h]) => h.way.state).map(([host, h]) => [host, h.way]))); }

    /** The first picture of a session that began after the start: that is what was waited for. */
    follow(p, h) {
      if (!p.picture || !p.told || h.way.state !== 'desk') return;
      this.step(h, 'seen');
      p.say({ power: 'seen', x: h.way.x });
    }

    /* ---- what the page asks for */

    /** {host, check: true}; {host, restart: 'windows' | 'firmware', near: true (somebody is at it)}; {host, wake: true, help: n
     *  (so many others of the owner's computers are being connected to, which may wake it)}; {host, online: true | false} (as the
     *  account has it); {host, done: true} (what became of the last request is read); {host, forget: true}; {forget: true}: all of
     *  them (signed out); {}: everything once more. */
    ask(r) {
      const host = str(r.host);
      if (!host) {
        if (r.forget === true) {
          for (const h of this.hosts.values()) this.putAway(h);
          this.hosts.clear();
          this.keepWays();
          return this.save({ hosts: {} });
        }
        this.recall();
        for (const one of this.hosts.keys()) this.tell(one);
        return;
      }
      if (r.forget === true) {
        this.recall(); // (what the others have found out stays)
        this.putAway(this.at(host));
        this.hosts.delete(host);
        this.keepWays();
        return this.store();
      }
      const h = this.at(host), p = this.peerOf(host);
      if (r.check === true) {
        if (p && h.can && !h.checking) {
          h.asked = true;
          p.say({ power: 'check' });
        }
      } else if (r.restart === 'windows' || r.restart === 'firmware') {
        if (['sent', 'going', 'waits', 'gone'].includes(h.way.state)) return this.tell(host); // (one at a time)
        h.way = noWay();
        h.way.how = r.restart;
        if (!p || !h.can) this.step(h, 'no', p ? h.why : 'offline');
        else {
          h.way.x = newX();
          this.step(h, 'sent');
          p.say({ power: 'restart', x: h.way.x, how: h.way.how, ...(r.near === true ? { near: true } : {}) });
        }
      } else if (r.wake === true) this.wakeUp(host, h, Math.min(20, Math.max(0, num(r.help))));
      else if (r.online === false) {
        if (p || !h.open) return;
        Object.assign(h, { open: false, can: false, why: 'offline' }); // (one with an app from before all this: nobody else tells that it has gone)
      } else if (r.online === true) {
        if (h.wake.state !== 'sent' || h.wake.here > 0) return;
        h.wake.here = Date.now(); // (the account says that it is there; what woke it, it says itself when there is a session)
      } else if (r.done === true) {
        if (['no', 'seen', 'unsure', 'desk', 'gone'].includes(h.way.state)) h.way = noWay();
        this.keepWays();
        if (h.wake.state !== 'asked') this.putAway(h);
      } else return;
      this.tell(host);
    }

    /* ---- waking: only ever through another computer of the same owner that is there, and on that one's network */

    putAway(h) {
      clearTimeout(h.wake.timer);
      h.wake = noWake();
    }

    wakeUp(host, h, help) {
      if (h.wake.state === 'asked') return;
      this.putAway(h);
      const w = h.wake;
      w.at = Date.now();
      if (!adapters(h.report?.facts).length) return Object.assign(w, { state: 'no', why: 'unknown' }); // (it was never looked at: nobody knows its adapter's address)
      // those with a session already, and those the page connects to now
      Object.assign(w, { x: newX(), state: 'asked', why: 'browser', help });
      w.timer = setTimeout(() => {
        Object.assign(w, { timer: 0, help: 0 });
        w.waits.clear();
        this.wakeOver(host, h);
      }, this.helpMs);
      this.askOthers(host, h);
    }

    /** one: only that one. */
    askOthers(host, h, one = null) {
      const nets = adapters(h.report?.facts);
      for (const [channel, p] of this.peers) {
        if (p.host === host || !p.told || (one && one !== p)) continue;
        h.wake.waits.add(channel);
        h.wake.asked++;
        p.say({ power: 'wake', x: h.wake.x, nets });
      }
      if (!h.wake.waits.size) return this.wakeOver(host, h);
      this.tell(host);
    }

    /** Another computer's answer: it has sent the packet, or why not. */
    woke(channel, helper, m) {
      for (const [host, h] of this.hosts) {
        const w = h.wake;
        if (w.state !== 'asked' || w.x !== m.x) continue;
        if (!w.waits.delete(channel)) return;
        w.nets = list(m.sent).slice(0, MOST_NETS).map(tidy);
        if (!w.nets.length) { // (another one may be on its network)
          if (m.no === 'refused' || (m.no === 'control' && w.why !== 'refusedthere')) w.why = m.no === 'refused' ? 'refusedthere' : 'control';
          return this.wakeOver(host, h);
        }
        clearTimeout(w.timer);
        Object.assign(w, { timer: 0, by: helper.name, why: '', state: 'sent' });
        return this.tell(host);
      }
    }

    /** Nobody is left that could wake it. */
    wakeOver(host, h) {
      const w = h.wake;
      if (w.state !== 'asked' || w.waits.size || w.help > 0) return;
      clearTimeout(w.timer);
      Object.assign(w, { timer: 0, state: 'no' });
      this.tell(host);
    }

    /* ---- what is known of it */

    of(host) {
      const h = this.hosts.get(host);
      if (!h) return null;
      const e = { host, open: h.open, can: h.can, why: h.open ? h.why : 'offline', os: h.os, name: h.name, locked: h.locked, checking: h.checking || h.asked };
      if (h.report) e.report = h.report;
      if (h.way.state) e.way = { how: h.way.how, state: h.way.state, why: h.way.why, times: h.way.times.map((t) => [...t]) };
      if (h.wake.state) {
        const { state, why, by, asked, at, here, nets } = h.wake;
        e.wake = { state, why, by, asked, at, here, nets: [...nets] };
      }
      return e;
    }
    tell(host) {
      const e = this.of(host); // (as it is now)
      if (e) queueMicrotask(() => this.out(e));
    }

    /** What the storage has of them: another tab may have found out more since. */
    recall() {
      const known = this.load();
      if (!isObject(known) || !isObject(known.hosts)) return;
      for (const [host, one] of Object.entries(known.hosts).slice(0, MOST_HOSTS)) {
        const report = isObject(one) && host.length <= 200 ? tidyReport(one.report) : null;
        if (!report) continue;
        const has = this.hosts.get(host), told = num(one.told);
        if (has?.report && has.told >= told) continue;
        const h = this.at(host);
        Object.assign(h, { report, told, os: tidy(one.os), name: tidy(one.name) });
        if (!h.way.state) h.started = num(one.started); // (a restart is being followed here: by what was heard here)
      }
    }
    /** What was found out last about each: also there when it is offline, and after the page was opened again. */
    keep() {
      this.recall();
      this.store();
    }
    store() {
      const known = [...this.hosts].filter(([, h]) => h.report).sort(([, a], [, b]) => b.told - a.told).slice(0, MOST_HOSTS);
      this.save({ hosts: Object.fromEntries(known.map(([host, { report, told, os, name, started }]) => [host, { report, told, os, name, started }])) });
    }
  }

  /** The connections „Indítás és BIOS” needs: with the computer that is looked at, without its picture and its sound – and, to
   *  wake one, with others of the same owner that are there. Only as long as somebody looks; none with a computer that this page
   *  watches already; and none with a computer that the account does not show as reachable. */
  class Links {
    /** open(room, says) → close(): a connection of its own into a computer's control room; says(why): why there is none (yet), ''
     *  once there is – never at once. ask(request): Power's. changed(host): says() of this one is another. rooms(computer): its
     *  rooms, as the account's list has them. helpers: to wake one, so many others are connected to at most. */
    constructor({ open, ask, changed = () => {}, rooms, helpers = 4 }) {
      Object.assign(this, { open, ask, changed, rooms, helpers });
      this.computers = new Map(); // id → { room: its control room ('': none now), online, own }
      this.links = new Map(); // id → { room, says, close }
      this.looked = new Set();
      this.busy = new Set(); // (those the page watches already)
      this.help = new Set(); // (connected to for `waking`)
      this.mayHelp = new Set();
      this.waking = '';
      this.approved = ''; // (the account's approved devices)
    }

    /** The account as it is now (null: signed out – what was found out about its computers is forgotten). taken: the computers
     *  that the page watches. */
    account(account, taken = []) {
      const now = new Map();
      for (const c of list(account?.computers)) {
        const id = str(c?.id);
        if (!id) continue;
        const control = list(this.rooms(c)).find((r) => r?.kind === 'remote' || r?.kind === 'gaming'); // (the always-available one is the first)
        now.set(id, { room: str(control?.code), online: c.online === true, own: id === account.computer });
      }
      const was = this.computers;
      this.computers = now;
      for (const host of was.keys()) if (!now.has(host)) this.ask({ host, forget: true });
      for (const [host, c] of now) if (was.get(host)?.online !== c.online) this.ask({ host, online: c.online });
      const approved = list(account?.devices).filter((d) => d?.approved).map((d) => str(d.id)).sort().join(' ');
      if (approved !== this.approved) for (const l of this.links.values()) if (l.says) l.room = ''; // (who was not let in may be now: anew)
      this.approved = approved;
      this.taken(taken);
    }

    taken(hosts) {
      this.busy = new Set(hosts);
      this.settle();
    }

    /** This computer is looked at, or no longer. */
    look(host, yes) {
      if (yes) this.looked.add(host);
      else this.looked.delete(host);
      this.settle();
    }

    wake(host) {
      const free = [...this.computers].filter(([id, c]) => id !== host && c.online && !c.own && c.room && !this.links.has(id) && !this.busy.has(id));
      this.mayHelp = new Set(free.slice(0, this.helpers).map(([id]) => id));
      this.help = new Set();
      this.waking = host;
      this.settle();
      this.ask({ host, wake: true, help: this.mayHelp.size });
    }

    /** What Power tells. */
    told(of) {
      if (!this.waking || of.host !== this.waking || !of.wake) return;
      if (of.wake.state === 'asked') {
        if (this.help.size || !this.mayHelp.size) return;
        this.help = this.mayHelp;
      } else {
        this.waking = '';
        this.help = new Set();
      }
      this.mayHelp = new Set();
      this.settle();
    }

    online(host) { return this.computers.get(host)?.online === true; }
    /** Why there is no connection with it (yet). */
    says(host) { return this.links.get(host)?.says ?? ''; }

    settle() {
      const roomOf = (host) => {
        const c = this.computers.get(host);
        return !c || c.own || this.busy.has(host) || !(this.looked.has(host) || this.help.has(host)) ? '' : c.room;
      };
      const over = [];
      for (const [host, l] of [...this.links]) {
        if (l.room === roomOf(host)) continue;
        this.links.delete(host);
        if (l.says) over.push(host);
        l.close();
      }
      for (const host of new Set([...this.looked, ...this.help])) {
        const room = roomOf(host);
        if (!room || this.links.has(host)) continue;
        const l = { room, says: '', close: () => {} };
        this.links.set(host, l);
        l.close = this.open(room, (why) => {
          if (this.links.get(host) !== l || l.says === why) return;
          l.says = why;
          this.changed(host);
        });
      }
      for (const host of over) this.changed(host);
    }
  }

  globalThis.ScreenSharePower = Object.freeze({ Power, Links });
})();
