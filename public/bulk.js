// What must arrive whole (files, the clipboard, what is asked of the other computer), over packets that may be lost – the
// apps' native/core/bulk.{h,cpp} once more: the same on the wire, and the same care for the picture and the mouse, which do not
// wait behind a file. How a packet looks, how fast it goes and why is told there; here only what a browser does otherwise:
// a place in a stream is an ordinary number, exact up to 2^53 bytes (8 PiB) – what lies beyond is refused.
//
// No socket, no clock, no timer in here: the time is given, the packets are handed over (direct-web.js; the tests:
// test/bulk.test.js, over the same counted lines as the apps' one).
//
// globalThis.ScreenShareBulk: { Bulk, TALK, DATA }
(() => {
  'use strict';
  const TALK = 0, DATA = 1, STREAMS = 2; // (what is asked and answered, small: first – and contents)
  const HEAD = 24, ACK_HEAD = 52, RUNS = 64;
  const TALK_MAX = 64 * 1024, DATA_MAX = 256 * 1024 + 64; // the biggest record
  const FIRST_WINDOW = 64 * 1024; // how far one may go before the other end has said anything
  const BUSY_MS = 8, QUIET_MS = 30, LEAST_MS = 1.5; // (the queue on the way: at most, and what is always allowed)
  const SMALL = 1100; // a piece that goes into any packet
  const OVER = HEAD + 58; // what a packet costs beside its piece
  const FIRST = 32 * 1024, LEAST_CWND = 4 * (SMALL + OVER), MOST_CWND = 64 * 1024 * 1024;
  const FIRST_LOOP_MS = 50, SPAN_MS = 10000, ACK_MS = 5, MOST_TIMEOUT_MS = 2000;
  const MANY = 0.02; // so great a part lost: the line is full (Wi-Fi loses less than that by itself)
  const MOST_GAP = 2 ** 30;
  const QUESTION = 0x80;
  const U32 = 2 ** 32;

  const micros = (ms) => Math.floor(ms * 1000) % U32;
  const cost = (len) => (len ? len + OVER : 0); // (a question does not count)
  const clamp = (x, least, most) => Math.min(most, Math.max(least, x));
  const view = (b) => new DataView(b.buffer, b.byteOffset, b.byteLength);
  const putU64 = (v, at, x) => { v.setUint32(at, Math.floor(x / U32)); v.setUint32(at + 4, x % U32); };
  /** NaN: beyond 2^53. */
  const getU64 = (v, at) => {
    const high = v.getUint32(at);
    return high < 0x200000 ? high * U32 + v.getUint32(at + 4) : NaN;
  };

  /** What is taken from its front, put at its end, and looked at by number. */
  class Row {
    constructor() { this.all = []; this.head = 0; }
    get length() { return this.all.length - this.head; }
    at(i) { return this.all[this.head + i]; }
    push(x) { this.all.push(x); }
    shift() {
      const x = this.all[this.head];
      this.all[this.head++] = undefined;
      if (this.head > 256 && this.head * 2 > this.all.length) { this.all = this.all.slice(this.head); this.head = 0; }
      return x;
    }
    clear() { this.all = []; this.head = 0; }
  }

  /** From … to (not in it), apart from each other, in order. */
  class Ranges {
    constructor() { this.all = []; }
    get first() { return this.all[0]; }
    /** The number of the first one that begins after `at`. */
    after(at) {
      let low = 0, high = this.all.length;
      while (low < high) {
        const mid = (low + high) >> 1;
        if (this.all[mid].from > at) high = mid;
        else low = mid + 1;
      }
      return low;
    }
    add(from, to) {
      if (from >= to) return;
      let i = this.after(from);
      if (i && this.all[i - 1].to >= from) from = this.all[--i].from;
      let n = i;
      while (n < this.all.length && this.all[n].from <= to) to = Math.max(to, this.all[n++].to);
      this.all.splice(i, n - i, { from, to });
    }
    cut(from, to) {
      if (from >= to) return;
      let i = this.after(from);
      if (i && this.all[i - 1].to > from) i--;
      let n = i;
      const left = [];
      while (n < this.all.length && this.all[n].from < to) {
        const r = this.all[n++];
        if (r.from < from) left.push({ from: r.from, to: from });
        if (r.to > to) left.push({ from: to, to: r.to });
      }
      this.all.splice(i, n - i, ...left);
    }
  }

  class Bulk {
    /** events: send(body) – a BULK packet; ack(body) – a BULK_ACK one; record(stream, bytes) – one, whole and in order (a DATA
     *  one counts against the window until release()); broken() – the other end does not keep to the rules: nothing more is
     *  taken from it, or sent to it. None of them may end this object: the owner does that later.
     *  limits: talkWindow, dataWindow – what is kept of what the other end sends; startAt (tests): the streams begin there. */
    constructor(events, { talkWindow = 1024 * 1024, dataWindow = 16 * 1024 * 1024, startAt = 0 } = {}) {
      this.ev = events;
      this.broken = false;
      this.busy = false;
      this.mostPiece = SMALL;
      // sending: confirmed up to (base), sent for the first time up to (next), written up to (end), how far we may go (limit)
      this.out = [TALK, DATA].map(() => ({ base: startAt, next: startAt, end: startAt, limit: startAt + FIRST_WINDOW, chunks: new Row(), confirmed: new Ranges(), lost: new Ranges() }));
      // receiving: handed on up to (next), done with up to (released), the window's end as last told
      this.in = [TALK, DATA].map((s) => {
        const longest = s === TALK ? TALK_MAX : DATA_MAX;
        return { next: startAt, released: startAt, told: startAt + FIRST_WINDOW, longest, window: Math.max(s === TALK ? talkWindow : dataWindow, 2 * (longest + 4)),
          early: [], head: new Uint8Array(4), headGot: 0, record: null, got: 0 };
      });
      this.firstPn = 1; this.nextPn = 1; this.newest = 0; // sent's first one; the next one's number; the newest confirmed
      this.sent = new Row();
      this.inFlight = 0;
      this.srtt = 0; this.rttVar = 0; this.rtt = 0; // with the time an answer waits at the other end; rtt: without
      this.reorder = 3; // so many newer ones confirmed before one is taken for lost
      this.lossAt = 0; // when the next one is, by its age (0: none)
      this.backoff = 0; this.asked = 0; // questions without an answer; … without the room that was asked for
      this.heardAt = 0; this.sentAt = 0;
      // how much may be on its way
      this.cwnd = FIRST;
      this.slow = true; this.limited = false; // the first, fast growth; all that was allowed was on its way in this round
      this.roundPn = 1;
      this.roundConfirmed = 0; this.roundLost = 0;
      this.roundAt = 0; this.roundBytes = 0; this.roundQueue = 0;
      this.brought = [0, 0]; // the last two rounds' speed, bytes a ms
      this.depth = 1e9; this.depthAt = 0; // the queue that ran over (ms), and when
      // the time on the way: relative (the two clocks are not the same), against the least of the last two spans
      this.haveDelay = false;
      this.delayRef = 0;
      this.delays = [0, 0, 0, 0]; this.least = [0, 0]; this.leastAt = 0; this.queue = 0; this.touchedAt = 0; this.drainUntil = 0;
      this.delayCount = 0;
      this.tokens = 0; this.tokensAt = 0; // no bursts: as many bytes at once as the rate gives in a moment
      // receiving: the packets that are here, by number, the newest first
      this.runs = [];
      this.delay = 0;
      this.newestAt = 0; this.ackSince = 0;
      this.ackCount = 0;
      this.ackNow = false;
      this.counts = { sent: 0, again: 0, received: 0, twice: 0, bytesConfirmed: 0 };
    }

    /* ---- the app's: sending (after each of these: pump) */

    /** One record, 1 … TALK_MAX / DATA_MAX bytes (not to be changed after this); false: another size, or the channel is broken. */
    write(stream, record) {
      if (this.broken || !record.length || record.length > this.in[stream].longest) return false;
      const o = this.out[stream], length = new Uint8Array(4);
      view(length).setUint32(0, record.length);
      o.chunks.push({ at: o.end, data: length });
      o.chunks.push({ at: o.end + 4, data: record });
      o.end += 4 + record.length;
      return true;
    }

    /** What was written and is not on its way yet (bytes): the next piece of a file is written when this is small. */
    waiting(stream = -1) { return this.out.reduce((n, o, s) => (stream < 0 || s === stream ? n + o.end - o.next : n), 0); }
    /** … and all that is kept: also what is on its way, until it is confirmed. */
    kept(stream) { return this.out[stream].end - this.out[stream].base; }

    /** The most of a stream that one packet takes on the way in use. */
    setPiece(bytes) { this.mostPiece = clamp(bytes, SMALL, 60 * 1024); }
    /** The picture, the sound or the mouse uses the line now (or not). */
    setBusy(busy) { this.busy = busy; }

    /** Another way is in use: how long packets take there, and how many fit, is not known yet. */
    moved() {
      this.haveDelay = false;
      this.queue = this.drainUntil = this.srtt = this.rttVar = this.rtt = this.tokens = 0;
      this.brought = [0, 0];
      this.roundBytes = this.roundQueue = 0;
      this.depth = 1e9;
      this.backoff = this.asked = 0;
      this.slow = true;
      this.setCwnd(Math.min(this.cwnd, 2 * FIRST));
    }

    get stats() {
      return { ...this.counts, rtt: this.rtt, queue: this.queue, cwnd: this.cwnd, inFlight: this.inFlight, early: this.in[TALK].early.length + this.in[DATA].early.length };
    }

    fail() {
      if (this.broken) return;
      this.broken = true;
      for (const o of this.out) o.chunks.clear();
      for (const i of this.in) { i.early = []; i.record = null; }
      this.ev.broken();
    }

    /* ---- sending */

    loop() { return this.srtt > 0 ? Math.max(this.srtt, 0.5) : FIRST_LOOP_MS; } // from a packet to its answer, ms
    way() { return Math.max(0.5, this.loop() - this.queue); } // … without the queue

    /** The queue that may be on the way, ms. On a short way a short one does as well: it only has to last until the next
     *  answer. Where it ran over, it is kept under that. */
    target() {
      const most = this.busy ? clamp(this.way() / 4, LEAST_MS, BUSY_MS) : clamp(this.way() / 2, 2 * LEAST_MS, QUIET_MS);
      return Math.max(LEAST_MS, Math.min(most, this.depth * 0.6));
    }

    rate() { return (this.cwnd / this.loop()) * (this.slow ? (this.busy ? 1.5 : 2) : 1.25); } // bytes a ms

    carried(now) { // what the line brought lately, bytes a ms
      const span = now - this.roundAt, here = span > this.way() / 2 ? this.roundBytes / span : 0;
      return Math.max(here, this.brought[0], this.brought[1]);
    }

    /** Big pieces are cheap, but each one is in the way of the picture and the mouse for as long as it takes: 2 ms at most. */
    piece() { return clamp(Math.floor(this.rate() * 2), SMALL, this.mostPiece); }

    setCwnd(bytes) { this.cwnd = clamp(bytes, LEAST_CWND, MOST_CWND); }

    /** The next piece: TALK before DATA, what was lost before what is new. */
    pick() {
      const most = this.piece();
      for (let stream = 0; stream < STREAMS; stream++) {
        const o = this.out[stream], lost = o.lost.first, end = Math.min(o.end, o.limit);
        if (lost) return { stream, at: lost.from, len: Math.min(most, lost.to - lost.from), again: true };
        if (o.next < end) return { stream, at: o.next, len: Math.min(most, end - o.next), again: false };
      }
      return null;
    }

    /** The other end has no room (or its word that it has some again was lost). */
    blocked() { return this.out.some((o) => o.next < o.end && o.next >= o.limit); }

    copyOut(o, at, to, offset, len) {
      let low = 0, high = o.chunks.length; // (the last one that begins at `at` or before)
      while (high - low > 1) {
        const mid = (low + high) >> 1;
        if (o.chunks.at(mid).at > at) high = mid;
        else low = mid;
      }
      for (; len; low++) {
        const c = o.chunks.at(low), from = at - c.at, n = Math.min(len, c.data.length - from);
        to.set(c.data.subarray(from, from + n), offset);
        offset += n; at += n; len -= n;
      }
    }

    transmit(what, at, len, now) {
      const b = new Uint8Array(HEAD + len), v = view(b);
      b[0] = what;
      v.setUint32(4, micros(now));
      putU64(v, 8, this.nextPn);
      putU64(v, 16, at);
      if (len) this.copyOut(this.out[what], at, b, HEAD, len);
      this.sent.push({ at, len, stream: what & ~QUESTION, state: 0, time: now }); // state: 0 on its way, 1 confirmed, 2 taken for lost
      this.nextPn++;
      this.inFlight += cost(len);
      this.tokens -= cost(len);
      this.sentAt = now;
      this.counts.sent++;
      this.ev.send(b);
    }

    timeout() { return Math.min(MOST_TIMEOUT_MS, Math.max(this.loop() + 4 * this.rttVar, 20) + ACK_MS) * 2 ** Math.min(this.backoff, 6); }

    /** Sends what is due, at most `budget` packets; how many ms until there is more to do (0: at once; -1: nothing is). */
    pump(now, budget = 48) {
      if (this.broken) return -1;
      if (this.ackNow || this.ackCount >= 2 || (this.ackCount && now - this.ackSince >= ACK_MS)) this.sendAck(now);
      if (this.lossAt > 0 && now >= this.lossAt) this.findLost(now);

      // nothing is answered, or the other end has had no room for a while: a question, which it answers at once – each one
      // later than the one before, while nothing changes
      const due = (since) => since + Math.min(this.timeout() * 2 ** Math.min(this.asked, 6), MOST_TIMEOUT_MS);
      let dueAt = due(Math.max(this.sentAt, this.heardAt));
      if ((this.inFlight || this.blocked()) && now >= dueAt) {
        if (!this.inFlight) this.asked++;
        this.transmit(DATA | QUESTION, 0, 0, now);
        if (++this.backoff === 3) { // (a line that was cut: it begins again from the start)
          this.setCwnd(FIRST);
          this.slow = true;
        }
        dueAt = due(now);
      }

      if (!this.inFlight && now - this.sentAt > 1000) { // (after a pause: the line may be another one by now)
        this.setCwnd(Math.min(this.cwnd, 4 * FIRST));
        this.slow = true;
      }
      const r = this.rate();
      this.tokens = Math.min(this.tokens + Math.max(0, now - this.tokensAt) * r, Math.max(8 * (SMALL + OVER), r * 4));
      this.tokensAt = now;
      const draining = now < this.drainUntil;
      const allowed = draining ? LEAST_CWND : this.cwnd;
      let nextAt = -1;
      for (let p; (p = this.pick());) {
        if (this.inFlight && this.inFlight + cost(p.len) > allowed) { // (on when something is confirmed)
          if (draining) nextAt = this.drainUntil;
          else this.limited = true;
          break;
        }
        if (this.tokens <= 0) {
          nextAt = now + Math.max(0.5, -this.tokens / r);
          break;
        }
        if (budget-- <= 0) {
          nextAt = now;
          break;
        }
        if (p.again) {
          this.out[p.stream].lost.cut(p.at, p.at + p.len);
          this.counts.again++;
        } else {
          this.out[p.stream].next += p.len;
        }
        this.transmit(p.stream, p.at, p.len, now);
        dueAt = due(now);
      }

      let wait = -1;
      const by = (when) => { wait = wait < 0 ? Math.max(0, when - now) : Math.min(wait, Math.max(0, when - now)); };
      if (nextAt >= 0) by(nextAt);
      if (this.ackCount) by(this.ackSince + ACK_MS);
      if (this.lossAt > 0) by(this.lossAt);
      if (this.inFlight || this.blocked()) by(dueAt);
      return wait;
    }

    /* ---- what the other end says of it */

    confirm(stream, from, to) {
      const o = this.out[stream], was = o.base;
      from = Math.max(from, o.base);
      if (from >= to) return;
      o.lost.cut(from, to);
      if (from === o.base) o.base = to;
      else o.confirmed.add(from, to);
      while (o.confirmed.first && o.confirmed.first.from <= o.base) o.base = Math.max(o.base, o.confirmed.all.shift().to);
      while (o.chunks.length && o.chunks.at(0).at + o.chunks.at(0).data.length <= o.base) o.chunks.shift();
      if (stream === DATA) this.counts.bytesConfirmed += o.base - was;
    }

    /** It is sent again – except what came there in another packet. */
    lose(s) {
      s.state = 2;
      this.inFlight -= cost(s.len);
      if (!s.len) return;
      this.roundLost++;
      const o = this.out[s.stream], to = s.at + s.len;
      let from = Math.max(s.at, o.base);
      while (from < to) {
        const i = o.confirmed.after(from), before = o.confirmed.all[i - 1], next = o.confirmed.all[i];
        if (before && before.to > from) { from = before.to; continue; }
        const end = next ? Math.min(to, next.from) : to;
        o.lost.add(from, end);
        from = end;
      }
    }

    /** One is taken for lost when enough newer ones are there, or one newer and it had time enough. */
    findLost(now) {
      this.lossAt = 0;
      const late = this.loop() * 1.25 + 1;
      for (let i = 0; i < this.sent.length && this.firstPn + i < this.newest; i++) {
        const s = this.sent.at(i);
        if (s.state) continue;
        if (this.newest - (this.firstPn + i) >= this.reorder || now - s.time >= late) this.lose(s);
        else if (this.lossAt <= 0) this.lossAt = s.time + late;
      }
    }

    forgetSent(now) {
      const old = 3 * this.loop();
      while (this.sent.length && this.sent.at(0).state && (this.sent.at(0).state === 1 || now - this.sent.at(0).time > old || this.sent.length > 200000)) {
        this.sent.shift();
        this.firstPn++;
      }
    }

    /** How long the newest packet took, against the least one took lately: the queue on the way. */
    onDelay(delay, now) {
      if (now - this.touchedAt > 2 * SPAN_MS) this.haveDelay = false; // (after a long pause the two clocks have gone apart)
      this.touchedAt = now;
      if (!this.haveDelay) {
        this.haveDelay = true;
        this.delayRef = delay;
        this.delayCount = 0;
        this.least = [0, 0];
        this.leastAt = now;
      }
      const d = ((delay - this.delayRef) | 0) / 1000;
      this.delays[this.delayCount++ % 4] = d;
      if (now - this.leastAt >= SPAN_MS) {
        this.least = [d, this.least[0]];
        this.leastAt = now;
        // a queue that is always there would soon be taken for the way itself: it runs empty once
        if (!this.slow) this.drainUntil = now + this.queue + 1.5 * this.loop();
      }
      this.least[0] = Math.min(this.least[0], d);
      let lately = d; // (one late by chance says nothing)
      for (let i = 0; i < Math.min(this.delayCount, 4); i++) lately = Math.min(lately, this.delays[i]);
      this.queue = Math.max(0, lately - Math.min(this.least[0], this.least[1]));
      this.roundQueue = Math.max(this.roundQueue, this.queue);
      if (this.slow && this.queue > this.target() / 2) { // the line is full: from now on carefully
        this.lessAtOnce();
        this.nextRound(now);
      }
    }

    /** The end of the fast growth: back to what the line really brought (what was allowed has grown on meanwhile). */
    lessAtOnce() {
      this.slow = false;
      const fits = this.carried(this.touchedAt) * (this.way() + this.target() / 2);
      this.setCwnd(Math.min((this.cwnd * (this.way() + this.target() / 2)) / (this.way() + this.queue), fits > 0 ? fits : this.cwnd));
    }

    /** Once in the time a packet and its answer take: more, less or as much. */
    roundEnd(now) {
      const many = this.roundLost >= 3 && this.roundLost > (this.roundConfirmed + this.roundLost) * MANY;
      if (now - this.depthAt > SPAN_MS && this.depth < 1e6) { // (the line may be another one by now: a little more, now and then)
        this.depth = this.depth < QUIET_MS ? this.depth * 1.25 : 1e9;
        this.depthAt = now;
      }
      if (many) {
        this.depth = Math.min(this.depth, this.roundQueue);
        this.depthAt = now;
      }
      const fits = (this.way() + this.target()) / (this.way() + this.queue); // so many times as much: then the queue is what it may be
      if (many && this.slow) this.lessAtOnce();
      else if (many) this.setCwnd(this.cwnd * Math.min(fits, this.busy ? 0.85 : 0.7));
      else if (this.queue > this.target()) this.setCwnd(this.cwnd * Math.max(0.5, fits));
      else if (this.limited) this.setCwnd(this.slow ? this.cwnd * (this.busy ? 1.5 : 2) : this.cwnd * Math.min(1.25, 1 + (fits - 1) / 2) + SMALL);
      this.nextRound(now);
    }

    nextRound(now) {
      this.brought = [now > this.roundAt ? this.roundBytes / Math.max(now - this.roundAt, this.way() / 2) : 0, this.brought[0]];
      this.roundAt = now;
      this.roundBytes = this.roundQueue = 0;
      this.roundPn = this.nextPn;
      this.roundConfirmed = this.roundLost = 0;
      this.limited = false;
    }

    onAck(b, now) {
      if (this.broken) return undefined;
      const runs = b.length ? b[0] : 0;
      if (!runs || runs > RUNS || b.length !== ACK_HEAD + runs * 8 || b[1] || b[2] || b[3]) return this.fail();
      const v = view(b), newest = getU64(v, 12);
      if (!(newest > 0 && newest < this.nextPn)) return this.fail(); // (one that was never sent)
      for (let s = 0; s < STREAMS; s++) {
        const here = getU64(v, 20 + s * 16), may = getU64(v, 28 + s * 16), o = this.out[s];
        if (!(here <= o.next && may >= here)) return this.fail();
        this.confirm(s, o.base, here);
        if (may > o.limit) { // (one answer can overtake another)
          o.limit = may;
          this.asked = 0;
        }
      }
      this.heardAt = now;
      this.backoff = 0;
      let end = newest + 1;
      for (let i = 0; i < runs; i++) {
        const missing = v.getUint32(ACK_HEAD + i * 8), count = v.getUint32(ACK_HEAD + i * 8 + 4);
        if (!count || (i ? !missing : missing) || missing + count >= end) return this.fail();
        end -= missing;
        const from = end - count;
        for (let pn = Math.max(from, this.firstPn); pn < end; pn++) {
          const s = this.sent.at(pn - this.firstPn);
          if (s.state === 1) continue;
          if (s.state === 2) this.reorder = Math.min(this.reorder * 2, 256); // (it was only late: more patience)
          else this.inFlight -= cost(s.len);
          s.state = 1;
          if (!s.len) continue;
          this.confirm(s.stream, s.at, s.at + s.len);
          this.roundConfirmed++;
          this.roundBytes += cost(s.len);
        }
        end = from;
      }
      if (newest > this.newest) {
        this.newest = newest;
        if (newest >= this.firstPn) {
          const took = Math.max(0, now - this.sent.at(newest - this.firstPn).time);
          const there = Math.min(took, v.getUint32(8) / 1000);
          this.rtt = this.rtt > 0 ? this.rtt + (took - there - this.rtt) / 8 : took - there;
          if (this.srtt > 0) {
            this.rttVar += (Math.abs(took - this.srtt) - this.rttVar) / 4;
            this.srtt += (took - this.srtt) / 8;
          } else {
            this.srtt = Math.max(took, 0.01);
            this.rttVar = took / 2;
          }
          this.onDelay(v.getUint32(4), now);
        }
      }
      this.findLost(now);
      if (this.newest >= this.roundPn) this.roundEnd(now);
      this.forgetSent(now);
      return undefined;
    }

    /* ---- receiving */

    windowEnd(i) { return i.released + i.window; }

    /** One more packet is here; false: it was already. */
    note(pn) {
      const r = this.runs;
      if (r.length && pn === r[0].to + 1) { // (nearly always)
        r[0].to = pn;
        return true;
      }
      let i = 0;
      while (i < r.length && r[i].from > pn) i++;
      if (i < r.length && pn <= r[i].to) return false;
      const older = i < r.length && r[i].to + 1 === pn, newer = i > 0 && r[i - 1].from === pn + 1;
      if (older && newer) {
        r[i - 1].from = r[i].from;
        r.splice(i, 1);
      } else if (older) {
        r[i].to = pn;
      } else if (newer) {
        r[i - 1].from = pn;
      } else if (i < RUNS) {
        r.splice(i, 0, { from: pn, to: pn });
        if (r.length > RUNS) r.pop(); // (what is that old is told by the streams' own places)
        if (!i) this.ackNow = true; // something is missing before it: told at once
      }
      return true;
    }

    onPacket(b, now) {
      if (this.broken) return undefined;
      if (b.length < HEAD || b[1] || b[2] || b[3]) return this.fail();
      const v = view(b), question = Boolean(b[0] & QUESTION), s = b[0] & ~QUESTION;
      const pn = getU64(v, 8), at = getU64(v, 16), len = b.length - HEAD;
      const newest = this.runs.length ? this.runs[0].to : 0;
      if (s >= STREAMS || question !== !len || !(pn > 0) || pn - newest > MOST_GAP) return this.fail();
      const i = this.in[s];
      if (len) {
        if (!(at + len <= this.windowEnd(i))) return this.fail(); // (it was not told that it may go that far)
        // crumbs that wait would take more room than what is in them: as if it had been lost
        if (at > i.next && i.early.length >= i.window / 512 + 64) return undefined;
      }
      this.counts.received++;
      if (!this.ackCount++) this.ackSince = now;
      if (!this.note(pn)) {
        this.counts.twice++;
        return undefined;
      }
      if (pn > newest) {
        this.newestAt = now;
        this.delay = (micros(now) - v.getUint32(4) + U32) % U32;
      }
      if (question) this.ackNow = true;
      else this.keep(s, at, b.subarray(HEAD));
      return undefined;
    }

    /** A piece of a stream: handed on when it is the next one, else kept until it is. */
    keep(s, at, d) {
      const i = this.in[s];
      const skip = (to) => { // what is before `to` is here already
        const k = Math.min(d.length, to - at);
        d = d.subarray(k);
        at += k;
      };
      if (at < i.next) skip(i.next);
      if (!d.length) {
        this.counts.twice++;
        return;
      }
      if (at > i.next) {
        const early = i.early;
        let n = 0, high = early.length; // (the first one that begins after `at`)
        while (n < high) {
          const mid = (n + high) >> 1;
          if (early[mid].at > at) high = mid;
          else n = mid + 1;
        }
        if (n) {
          const end = early[n - 1].at + early[n - 1].data.length;
          if (end > at) skip(end);
        }
        for (; d.length && n < early.length && early[n].at < at + d.length; n++) {
          const there = early[n];
          if (there.at > at) early.splice(n++, 0, { at, data: d.slice(0, there.at - at) });
          skip(there.at + there.data.length);
        }
        if (d.length) early.splice(n, 0, { at, data: d.slice() });
        return;
      }
      this.take(s, d);
      while (!this.broken && i.early.length && i.early[0].at <= i.next) {
        const piece = i.early.shift(), end = piece.at + piece.data.length;
        if (end > i.next) this.take(s, piece.data.subarray(i.next - piece.at));
      }
    }

    /** The next bytes of a stream: its records are cut out of it. */
    take(s, d) {
      const i = this.in[s];
      i.next += d.length;
      for (let n = 0; n < d.length && !this.broken;) {
        if (i.headGot < 4) {
          i.head[i.headGot++] = d[n++];
          if (i.headGot < 4) continue;
          const want = view(i.head).getUint32(0);
          if (!want || want > i.longest) { this.fail(); return; }
          i.record = new Uint8Array(want);
          i.got = 0;
          continue;
        }
        const k = Math.min(d.length - n, i.record.length - i.got);
        i.record.set(d.subarray(n, n + k), i.got);
        i.got += k;
        n += k;
        if (i.got < i.record.length) return;
        const whole = i.record;
        i.headGot = 0;
        i.record = null;
        if (s === TALK) this.freed(i, whole.length);
        this.ev.record(s, whole);
      }
    }

    freed(i, n) {
      i.released = Math.min(i.next, i.released + n + 4); // (with its length)
      if (this.windowEnd(i) - i.told >= i.window / 4) this.ackNow = true;
    }

    /** A DATA record of n bytes is done with (on the disk): there is room for as much more. */
    release(n) { if (!this.broken) this.freed(this.in[DATA], n); }

    sendAck(now) {
      this.ackCount = 0;
      this.ackNow = false;
      if (!this.runs.length) return;
      const b = new Uint8Array(ACK_HEAD + this.runs.length * 8), v = view(b);
      b[0] = this.runs.length;
      v.setUint32(4, this.delay);
      v.setUint32(8, clamp(Math.floor((now - this.newestAt) * 1000), 0, 4e9));
      putU64(v, 12, this.runs[0].to);
      this.in.forEach((i, s) => {
        i.told = Math.max(i.told, this.windowEnd(i));
        putU64(v, 20 + s * 16, i.next);
        putU64(v, 28 + s * 16, i.told);
      });
      let runs = 0;
      for (; runs < this.runs.length; runs++) {
        const r = this.runs[runs], count = r.to - r.from + 1;
        v.setUint32(ACK_HEAD + runs * 8, runs ? this.runs[runs - 1].from - r.to - 1 : 0);
        v.setUint32(ACK_HEAD + runs * 8 + 4, Math.min(count, U32 - 1));
        if (count >= U32) { // (what is before that was told long ago)
          runs++;
          break;
        }
      }
      b[0] = runs;
      this.ev.ack(b.subarray(0, ACK_HEAD + runs * 8));
    }
  }

  globalThis.ScreenShareBulk = Object.freeze({ Bulk, TALK, DATA, TALK_MAX, DATA_MAX });
})();
