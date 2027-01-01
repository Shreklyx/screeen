// „Indítás és BIOS” of the account's computers on this page: a box over it that says what is known of one (power.js) in words
// (power-words.js), and where being woken or started again is asked for. And the connections that takes: beside the picture,
// where the page has that computer's (exchange.js: beside) – else a quiet one of its own, as long as somebody looks (power.js:
// Links). The apps' windows are its twins: native/mac/start_window.mm, native/windows/start_screen.cpp.
//
// As account.js: it uses what app.js has for the whole page ($, ask, toast, store), and the account's lists.
//
// window.ScreenSharePowerView: { init, account, watching, open, startable, overPicture, shows, beside }
window.ScreenSharePowerView = (() => {
  'use strict';
  const WORDS = window.ScreenSharePowerWords;
  const KNOWN = 'ss-starts'; // what was found out about them: in this browser, until its account is signed out here
  const WAYS = 'ss-ways'; // the restarts that are followed: as long as this tab is there

  // what the page does: env (exchange.js: quietly); ready: once it is known what this browser can; onOpen(name, room, control): the
  // computer's desktop, please; onTold(host, was, way): what has become of a restart – its state before, and as it is now
  let page = { env: null, ready: Promise.resolve(), onOpen() {}, onTold() {} };
  let power = null, links = null, exchange = null;
  const states = new Map(); // host → the state its restart had when it was told last
  let watched = ''; // the computer whose picture this page has, or waits for
  let shown = ''; // … and the one in the box,
  let called = ''; // the name the page knows it by,
  let now = null; // what the box says of it (WORDS.page),
  let asking = ''; // and the button whose question is over it
  const built = {}; // the box's parts as they were built last: anew only when they have changed

  const at = (id) => document.getElementById(`starts${id}`);
  const listed = (host) => ACCOUNT.state?.computers?.find((c) => c.id === host);
  const keep = (key, what, kind) => (Object.keys(what).length ? store.set(key, what, kind) : store.remove(key, kind));

  function init(given) {
    page = given;
    power = new window.ScreenSharePower.Power({
      tell,
      load: () => ({ hosts: store.get(KNOWN, null) }), save: ({ hosts }) => keep(KNOWN, hosts),
      ways: { load: () => store.get(WAYS, null, 'session'), save: (ways) => keep(WAYS, ways, 'session') },
    });
    exchange = new window.ScreenShareExchange.Exchange({ power });
    links = new window.ScreenSharePower.Links({
      open: (room, says) => window.ScreenShareExchange.quietly(page.env, exchange, room, says),
      ask: (request) => power.ask(request),
      changed: (host) => { if (host === shown) show(); },
      rooms: ACCOUNT.words.roomsOf,
    });
    const box = $('#starts');
    box.addEventListener('click', (e) => {
      const b = e.target.closest('[data-does]');
      if (b && b.getAttribute('aria-disabled') !== 'true') does(b.dataset.does);
    });
    at('Close').addEventListener('click', () => box.close());
    box.addEventListener('close', () => {
      const host = shown;
      shown = '';
      links.look(host, false);
    });
    document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'visible') show(); }); // (what was „ma” may be „tegnap”)
  }

  function tell(of) {
    const { host, way } = of, was = states.get(host) ?? '';
    states.set(host, way?.state ?? '');
    links.told(of);
    if (host === shown) show();
    page.onTold(host, was, way);
  }

  /** The account as it is now; null: signed out here – what was found out about its computers goes too. */
  function account(state) {
    links.account(state, watched ? [watched] : []);
    if (!state) power.ask({ forget: true });
    if (shown && (!state || (shown !== watched && !listed(shown)))) closeBox();
    else show();
  }

  /** This page has that computer's picture, or waits for it. */
  function watching(host) {
    watched = host;
    links.taken([host]);
  }

  /* ---- the box */

  /** Of this computer, by the name the page knows it by (the account's own is better, where there is one). */
  async function open(host, name = '') {
    const box = $('#starts');
    if (!host || box.open) return;
    [shown, called] = [host, name];
    for (const part of Object.keys(built)) delete built[part];
    box.showModal();
    at('Page').scrollTop = 0;
    show();
    ACCOUNT.follow(); // (in a room the page has none of the account's lists yet: who is there, and could wake it)
    await page.ready;
    if (shown === host) links.look(host, true);
  }

  function closeBox() {
    if (asking) $('#ask').close('');
    $('#starts').close();
  }

  function text(el, words) { if (el.textContent !== words) el.textContent = words; }

  function make(tag, cls, ...inside) {
    const el = document.createElement(tag);
    if (cls) el.className = cls;
    el.append(...inside);
    return el;
  }
  function dot(state) {
    const el = make('span', 'state-dot');
    el.dataset.state = state;
    return el;
  }

  /** One part of the box. what: all it is built of – nothing: it is not there. */
  function part(name, what, build) {
    const as = JSON.stringify(what);
    if (built[name] === as) return;
    built[name] = as;
    at(name).hidden = !what.length;
    if (what.length) build(at(name));
  }

  function show() {
    if (!shown) return;
    const online = links.online(shown);
    const p = now = WORDS.page({ ...power.of(shown), says: links.says(shown) }, listed(shown)?.name || called, online);
    const box = $('#starts');
    text(at('Name'), p.name || 'A másik gép');
    text(at('Line'), p.line);
    at('There').dataset.state = p.there ? 'yes' : online ? 'set' : 'no';
    text(at('Checked'), p.checked);
    text(at('Verdict'), p.verdict);
    at('Can').dataset.state = p.verdictState;
    for (const b of p.buttons) {
      const el = box.querySelector(`[data-does="${b.id}"]`), why = at(`Why-${b.id}`);
      text(el.querySelector('span'), b.title);
      el.setAttribute('aria-disabled', String(!b.on)); // (not disabled: it can be reached, and what is beside it read)
      el.title = b.why;
      if (why) text(why, b.why);
    }
    part('Way', p.wayTitle ? [p.wayTitle, p.wayNote, p.wayOver, p.wayOpen, p.way] : [], (card) => {
      text(card.querySelector('h3'), p.wayTitle);
      card.querySelector('ol').replaceChildren(...p.way.map((s) => {
        const li = make('li', '', make('time', '', s.time), dot(s.kind), make('span', '', s.text));
        li.dataset.kind = s.kind;
        return li;
      }));
      const note = card.querySelector('p');
      text(note, p.wayNote);
      note.hidden = !p.wayNote;
      card.querySelector('[data-does="open"]').hidden = !p.wayOpen;
      card.querySelector('[data-does="done"]').hidden = !p.wayOver;
    });
    part('Wake', p.wake ? [p.wake, p.wakeBad] : [], (line) => {
      text(line, p.wake);
      line.classList.toggle('bad', p.wakeBad);
    });
    part('Rows', p.rows, (section) => section.querySelector('ul').replaceChildren(...p.rows.map((r) => {
      const badge = make('span', 'state-badge', r.badge);
      badge.dataset.state = r.state;
      return make('li', '', dot(r.state), make('div', '', make('strong', '', r.title), make('p', 'hint', r.why)), badge);
    })));
    part('Values', p.values.length ? [p.valuesTitle, p.values] : [], (section) => {
      text(section.querySelector('h3'), p.valuesTitle);
      section.querySelector('dl').replaceChildren(...p.values.map((v) => make('div', '', make('dt', '', v.name), make('dd', '', v.value), make('dd', 'from', v.from))));
    });
    // what the question is about cannot be done any more: nobody is to answer it
    if (asking && !p.buttons.find((b) => b.id === asking)?.on) $('#ask').close('');
  }

  /** What a press has brought is seen, and what is still to come under it: on a phone it goes to the top for that. */
  function inSight(name, tall) {
    const [all, of] = [at('Page'), at(name)].map((el) => el.getBoundingClientRect());
    if (of.top < all.top || of.top + tall > all.bottom) at(name).scrollIntoView({ block: 'start', behavior: reducedMotion() ? 'auto' : 'smooth' });
  }

  async function does(what) {
    const host = shown;
    if (what === 'wake') {
      links.wake(host);
      show();
      inSight('Wake', 110);
    } else if (what === 'open') openDesktop(host);
    else if (what === 'check') power.ask({ host, check: true });
    else if (what === 'done') {
      power.ask({ host, done: true });
      at('Page').focus(); // (the button goes with its card)
    } else if (what === 'restart' || what === 'firmware') {
      const q = WORDS.question(what, now);
      asking = what;
      const yes = await ask({ title: q.title, text: q.text, tick: q.tick, ok: q.yes, cancel: q.no, careful: true });
      asking = '';
      if (!yes || shown !== host || !now.buttons.find((b) => b.id === what)?.on) return;
      // (near: somebody is at the computer – that was ticked)
      power.ask({ host, ...(what === 'firmware' ? { restart: 'firmware', near: Boolean(q.tick) } : { restart: 'windows' }) });
      show();
      inSight('Way', 300);
    }
  }

  function openDesktop(host) {
    if (host === watched) return closeBox(); // (it is under the box)
    const c = listed(host), card = c && ACCOUNT.words.computer(c, ACCOUNT.state, (id) => Boolean(REMOTE.paired.get(id)));
    const room = card?.control || card?.watch;
    if (!room) return;
    closeBox();
    page.onOpen(c.name, room, Boolean(card.control));
  }

  return {
    init, account, watching, open,
    /** This is a computer whose start can be looked at from here. */
    startable: (host) => Boolean(host) && (power.of(host)?.os || listed(host)?.os) === 'windows',
    /** What stands in the place of this computer's picture while it is being started again from here ('': the page's own words). */
    overPicture: (host) => (host ? WORDS.overPicture(power.of(host)?.way) : ''),
    /** Its box is open. */
    shows: (host) => Boolean(host) && host === shown,
    /** Beside the page's own connection with it (exchange.js). */
    beside: (direct, host) => exchange.beside(direct, host),
    get power() { return power; }, // (tests)
  };
})();
