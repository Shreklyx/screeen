// What this page has to do with one of the account's computers beside its picture – the page's half of native/core/exchange.h:
// the sure channel (bulk.js) that is there when the computer says so, and who gets what comes on it. And a connection that is
// for nothing else: no picture, no sound (native/core/start_links.h: quietly).
//
// globalThis.ScreenShareExchange: { Exchange, quietly }
(() => {
  'use strict';
  const TALK = 0; // (bulk.js: what is asked and answered; the other stream: contents)
  const ASK_MS = 500, TRIES = 20; // (the question may be lost; an app from before this never answers it)

  const isObject = (x) => x !== null && typeof x === 'object' && !Array.isArray(x);

  /** The channel beside one connection, from the question whether there is one to its end. */
  class Passage {
    constructor(exchange, direct, host) {
      Object.assign(this, { exchange, direct, host, channel: 0, timer: 0, drawn: false, over: false });
    }

    /** The connection is up, and the computer knows this browser: is there a channel? */
    up() {
      if (this.over || this.channel || this.timer) return;
      let tries = 0;
      const ask = () => this.direct.sendControl({ files: 1 });
      ask();
      this.timer = setInterval(() => (++tries <= TRIES ? ask() : this.none('old')), ASK_MS);
    }

    /** What the connection tells (direct-web.js); true: it was for this one. */
    on(name, first, second) {
      if (name === 'control' && isObject(first?.files)) {
        if (this.timer) {
          if (first.files.v >= 1) this.open();
          else this.none('service'); // (it knows this, and has nothing there: nobody has switched on that it can always be reached)
        }
      } else if (name === 'bulk') this.record(first, second);
      else if (name === 'bulk-broken') this.close();
      else return name === 'bulk-room';
      return true;
    }

    open() {
      this.stopAsking();
      if (!this.direct.openBulk('host')) return;
      this.channel = this.exchange.opened(this);
      if (this.drawn) this.picture();
    }
    none(why) {
      this.stopAsking();
      for (const part of this.exchange.parts) part.noPassage(this.host, why);
    }
    stopAsking() {
      clearInterval(this.timer);
      this.timer = 0;
    }

    say(message) { return this.direct.writeBulk('host', TALK, new TextEncoder().encode(JSON.stringify(message))); }

    record(stream, bytes) {
      if (!this.channel) return;
      if (stream !== TALK) { // (nothing was asked for that would bring contents)
        this.direct.releaseBulk('host', bytes.length);
        return;
      }
      let message;
      try { message = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes)); } catch { return; }
      if (isObject(message)) this.exchange.said(this.channel, message);
    }

    /** This session's first picture is here (before there is a channel, too: then it is told once there is). */
    picture() {
      this.drawn = true;
      if (this.channel) this.exchange.parts.forEach((part) => part.picture?.(this.channel));
    }

    close() {
      this.over = true;
      this.stopAsking();
      if (!this.channel) return;
      const channel = this.channel;
      this.channel = 0;
      this.direct.closeBulk('host');
      for (const part of this.exchange.parts) part.closed(channel);
    }
  }

  class Exchange {
    /** parts, by the key their messages have: opened(channel, host, say), said(channel, message), closed(channel),
     *  noPassage(host, why), and picture(channel) where that means something (power.js). */
    constructor(parts) {
      this.byKey = parts;
      this.parts = Object.values(parts);
      this.channels = 0;
    }
    /** Beside a connection of this page with that computer. direct: direct-web.js' create(), connected to 'host'. */
    beside(direct, host) { return new Passage(this, direct, host); }

    opened(passage) {
      const channel = ++this.channels;
      for (const part of this.parts) part.opened(channel, passage.host, (message) => passage.say(message));
      return channel;
    }
    said(channel, message) {
      for (const [key, part] of Object.entries(this.byKey)) if (Object.hasOwn(message, key)) return part.said(channel, message);
    }
  }

  const DEVICE = 'Ez a gép nem engedi be ezt az eszközt. Hagyd jóvá az eszközt a fiókodban (Eszközök), vagy párosítsd a géppel.';
  const JOIN = { // (what the apps say: native/core/engine.cpp) – final: nothing here comes back by itself
    device: 'Ez a gép csak a fiókod saját eszközeit engedi be. Jelentkezz be újra ezen az eszközön.',
    owner: 'Ez a gép egy másik fiókhoz tartozik: csak annak a fióknak az eszközei csatlakozhatnak.',
    invite: 'Ebbe a szobába csak meghívóval lehet belépni.',
    access: 'Ebbe a szobába jelszóval lehet belépni.',
    storage: 'Ez a böngésző nem tud eszközkulcsot tárolni (privát ablak?), ezért innen nem jön létre kapcsolat a géppel.', // (env.pub)
  };
  const AGAIN = {
    notfound: 'A gép most nem érhető el ezen a kapcsolaton.',
    full: 'A gépnél már túl sok eszköz van bent.',
    rate: 'Túl sok próbálkozás, várj egy kicsit.',
  };

  /** A connection of its own into a computer's control room that takes neither picture nor sound, for as long as it is not closed.
   *  env – what the page's connections are made with: createSignal, signIn(signal), direct() (a transport of its own, or null),
   *  media(offer) (its format, when it is one), prove(offer, pub) → { host, psk, answer } or null (app.js), pub() (this browser's
   *  device key), caps, name(). says(why): why there is none (yet), '' once there is one – never at once. → close() */
  function quietly(env, exchange, code, says) {
    let closed = false, last = null, retry = 0, offerTimer = 0, epoch = null;
    let live = true, view = null; // { udp, session, ready, state, passage }
    const direct = env.direct();
    const say = (why) => {
      if (closed || why === last) return;
      last = why;
      says(why);
    };
    const up = () => view?.state === 'connected';
    const waits = () => say(!live ? 'A megosztás szünetel rajta.' : 'Kapcsolódás a géphez…');
    const toHost = (data, session = view?.session) => signal.send({ t: 'signal', to: 'host', data: { ...data, session } });

    function drop() {
      const v = view;
      view = null;
      v?.passage?.close();
      direct?.remove('host');
    }
    function end() {
      closed = true;
      clearTimeout(retry);
      clearTimeout(offerTimer);
      drop();
      direct?.stop();
      signal.send({ t: 'leave' });
      signal.close();
    }
    /** Nothing here comes back by itself: that is what stays said. */
    function over(why) {
      say(why);
      end();
    }

    async function join() {
      clearTimeout(retry);
      if (closed) return;
      try {
        await env.signIn(signal);
        const device = await env.pub();
        if (closed) return;
        const name = env.name();
        const res = await signal.request({ t: 'join', code, caps: env.caps, device, ...(name ? { name } : {}), ...(epoch === null ? {} : { epoch }) }, ['joined']);
        if (closed) return;
        if (Number.isSafeInteger(res.epoch)) epoch = res.epoch;
        live = res.live === true;
        if (!res.hostPresent) say('A gép kapcsolata megszakadt. Várakozás…');
        else if (!up()) waits();
      } catch (err) {
        if (closed || err.code === 'offline') return; // (when the line is there again)
        if (Object.hasOwn(JOIN, err.code)) return over(JOIN[err.code]);
        if (['account', 'account-auth', 'dismissed'].includes(err.code)) return over('A gép most nem engedi be ezt az eszközt.');
        say(`${Object.hasOwn(AGAIN, err.code) ? AGAIN[err.code] : 'Nem sikerült csatlakozni.'} Újrapróbálom…`);
        retry = setTimeout(join, err.code === 'rate' ? 30000 : err.code === 'notfound' && epoch !== null ? 3000 : 5000);
      }
    }

    function session(msg) {
      drop();
      const v = view = { udp: msg.session, session: '', state: 'starting', passage: null };
      v.ready = direct.add('viewer', 'host', { session: msg.session, secret: msg.secret });
    }

    function fail(why, text) {
      toHost({ type: 'direct-fail', why });
      drop();
      say(text);
    }

    async function offer(data) {
      // the server's session message normally comes first; wait a moment if not
      for (let i = 0; i < 40 && !closed && view?.udp !== data.udp; i++) await new Promise((r) => setTimeout(r, 50));
      if (closed) return;
      const v = view;
      if (!v || v.udp !== data.udp) return toHost({ type: 'direct-fail', why: 'unavailable' }, data.session);
      v.session = data.session;
      const media = env.media(data);
      if (!media) return fail('profile', 'A gépen a Zeylu más változata fut. Frissítsd mindkettőt.');
      const mine = await v.ready;
      if (view !== v) return;
      if (!mine || mine.error) return fail('unavailable', 'Az átvitel nem indult el. Újrapróbálom…');
      const proven = await env.prove(data, mine.pub);
      if (view !== v) return;
      if (!proven) return fail('device', DEVICE);
      v.passage = exchange.beside(direct, proven.host);
      direct.connect('host', { pub: data.pub, cands: data.cands, tcp: data.tcp === true, aead: data.aead, psk: proven.psk });
      toHost({ type: 'direct-answer', ...media, pub: mine.pub, cands: mine.cands, tcp: mine.tcp === true, aead: mine.aead, ...proven.answer, quiet: true });
      say('Közvetlen kapcsolat…');
    }

    direct?.onEvent((name, id, first, second) => {
      const v = view;
      if (!v || id !== 'host') return;
      if (v.passage?.on(name, first, second) || name !== 'state') return;
      v.state = first.state;
      if (v.state === 'connected') {
        v.passage?.up();
        say('');
      } else if (v.state === 'failed') fail('udp', 'A kapcsolat nem jött létre. Újrapróbálom…');
      else if (v.state === 'lost' || v.state === 'closed') {
        toHost({ type: 'recall' });
        drop();
        say('A kapcsolat megszakadt. Újracsatlakozás…');
      }
    });

    const signal = env.createSignal({
      onOpen: join,
      onClose: () => { if (!up()) say('Megszakadt a kapcsolat a szerverrel, újracsatlakozás…'); },
      onMessage(msg) {
        if (closed) return;
        if (msg.t === 'direct' && direct) session(msg);
        else if (msg.t === 'signal' && msg.from === 'host' && isObject(msg.data)) {
          if (msg.data.type === 'direct-offer') offer(msg.data).catch((err) => console.warn('quiet connection', err));
          else if (msg.data.type === 'unsupported') {
            drop();
            say(msg.data.why === 'device' ? DEVICE : 'Ezzel a géppel innen most nem jön létre kapcsolat.');
          }
        } else if (msg.t === 'state' || msg.t === 'host-back') {
          live = msg.live === true;
          if (!up()) waits();
        } else if (msg.t === 'host-away') {
          if (!up()) say('A gép kapcsolata megszakadt. Várakozás…');
        } else if (msg.t === 'closed') over('A gép most nem engedi be ezt az eszközt.');
      },
    });
    if (!direct) queueMicrotask(() => over('Ez a böngésző ehhez túl régi. Frissítsd, vagy használd az alkalmazást.'));
    else queueMicrotask(() => { if (last === null) say('Kapcsolódás a géphez…'); });
    return () => { if (!closed) end(); };
  }

  globalThis.ScreenShareExchange = Object.freeze({ Exchange, quietly });
})();
