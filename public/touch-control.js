'use strict';

// A phone – any touch screen – as the computer's mouse and keyboard: what fingers do on the picture, what the on-screen
// keyboard writes, and the keys a phone does not have. remote-control.js sends it to the computer.
//
//  - Two ways to point. "direct": the click goes where the finger is. "pad": the finger moves the computer's pointer from
//    where it is, as a trackpad does (in a game: the mouse's own relative motion).
//  - One touch clicks, a second one soon after it makes it a double click, a long one is a right click. A touch and then
//    one that stays (or moves) takes hold and drags. Two fingers along: the wheel. Two fingers apart: the picture is made
//    bigger here – nothing of that goes to the computer, and nothing two fingers did ends in a click.
//  - The on-screen keyboard writes into a field of this page and corrects there as it likes. What has changed in the field
//    is what is typed at the computer: so many Backspaces, then this text. A real keyboard's keys go as the keys they are.
//
// window.ScreenShareTouch: { Gestures, View, change, create }

(function (root) {
  const REMOTE = root.ScreenShareRemote;

  /* ------------------------------------------------ what the fingers mean */

  const SLOP = 9;          // CSS px: a finger that stays trembles this much
  const LONG_MS = 500;     // a touch this long, without a move, is a right click
  const AGAIN_MS = 300;    // the next touch this soon after the last one …
  const AGAIN_NEAR = 45;   // … and this near to it belongs to it
  const STAYS_MS = 180;    // the second touch, still there: it takes hold
  const APART = 20;        // two fingers this much further from (nearer to) each other: bigger (smaller)
  const DOUBLE_CLICK_MS = 500; // how long after a click the computer counts another as its second one

  /**
   * Fingers in (down, move, up, cancel: an id, a place in CSS px, the time in ms), their meaning out:
   *   on.tap(x, y, count)               a click there – count 2: the second one of a double click, at the first one's place
   *   on.long(x, y)                     a right click there
   *   on.glide(x, y, dx, dy, dt)        one finger moves, nothing is held
   *   on.grab(x, y), on.drag(x, y, dx, dy, dt), on.drop()
   *   on.scroll(x, y, dx, dy, first)    two fingers along; x, y: between them
   *   on.pinch(x, y, factor, dx, dy)    two fingers apart (and along)
   * tick(t) has to be called when `deadline` is due.
   */
  class Gestures {
    constructor(on, { doubleClickMs = DOUBLE_CLICK_MS } = {}) {
      this.on = on;
      this.doubleClickMs = doubleClickMs;
      this.grabAtOnce = false; // (the "drag" button: a finger that moves takes hold, no second touch needed)
      this.fingers = new Map();
      this.state = 'none'; // one | glide | held (a right click was made) | drag | two | scroll | pinch | over (until all are up) | late
      this.deadline = Infinity;
      this.first = null;   // the finger that began it
      this.last = null;    // the last tap: { x, y, t, count }
      this.clickedAt = -Infinity;
      this.holding = false; // the button is down (a drag's: it waits, see take)
    }

    down(id, x, y, t) {
      this.tick(t);
      if (this.state === 'late') this.take(t); // (a new touch: the drag that waited is done now)
      const finger = { x, y, x0: x, y0: y, t0: t, t };
      this.fingers.set(id, finger);
      const n = this.fingers.size;
      if (n === 1) {
        const l = this.last;
        this.first = id;
        this.again = Boolean(l && t - l.t <= AGAIN_MS && Math.hypot(x - l.x, y - l.y) <= AGAIN_NEAR);
        this.state = 'one';
        this.deadline = t + (this.again ? STAYS_MS : LONG_MS);
      } else if (n === 2 && (this.state === 'one' || this.state === 'glide')) {
        this.state = 'two';
        this.last = null;
        this.deadline = Infinity;
        this.pair = this.between();
        this.pair0 = this.pair;
      } else if (this.state !== 'drag') {
        this.state = 'over';
        this.last = null;
        this.deadline = Infinity;
      }
    }

    move(id, x, y, t) {
      this.tick(t);
      const f = this.fingers.get(id);
      if (!f) return;
      const dx = x - f.x;
      const dy = y - f.y;
      const dt = Math.max(1, t - f.t);
      if (!dx && !dy) return;
      if (this.state === 'one') {
        const far = Math.hypot(x - f.x0, y - f.y0);
        if (far <= SLOP) return; // (still where it began: f.x stays, the whole way counts once it moves)
        f.x = x; f.y = y; f.t = t;
        if (this.again || this.grabAtOnce) { this.grab(f, t); return; }
        this.state = 'glide';
        this.last = null;
        this.deadline = Infinity;
        const past = 1 - SLOP / far; // (what trembling is was not a move)
        this.on.glide(x, y, (x - f.x0) * past, (y - f.y0) * past, Math.max(1, t - f.t0));
        return;
      }
      f.x = x; f.y = y; f.t = t;
      if (this.state === 'glide') this.on.glide(x, y, dx, dy, dt);
      else if (this.state === 'drag' && id === this.first) { if (this.holding) this.on.drag(x, y, dx, dy, dt); }
      else if (this.state === 'two' || this.state === 'scroll' || this.state === 'pinch') this.twoMoved();
    }

    up(id, x, y, t) {
      this.move(id, x, y, t);
      const f = this.fingers.get(id);
      if (!f) return;
      this.fingers.delete(id);
      const none = !this.fingers.size;
      if (this.state === 'one') {
        const l = this.again ? this.last : { x: f.x0, y: f.y0, count: 0 };
        this.state = 'none';
        this.deadline = Infinity;
        this.last = { x: l.x, y: l.y, t, count: l.count + 1 };
        this.clickedAt = t;
        this.on.tap(l.x, l.y, l.count + 1);
      } else if (this.state === 'drag' && id === this.first) {
        if (this.holding) { this.holding = false; this.on.drop(); this.clickedAt = t; this.state = none ? 'none' : 'over'; }
        else { this.lateEnd = f; this.state = 'late'; } // (let go before the button could go down: done when it can)
        this.last = null;
      } else if (none) {
        this.state = 'none';
        this.deadline = Infinity;
      } else if (this.state !== 'drag') {
        this.state = 'over';
      }
    }

    /** The system took the finger (a call, its own gesture): nothing it began is finished. */
    cancel(id, t) {
      this.tick(t);
      if (!this.fingers.delete(id)) return;
      if (this.state === 'drag' && id === this.first) this.letGo();
      this.last = null;
      this.deadline = Infinity;
      this.state = this.fingers.size ? 'over' : 'none';
    }

    /** Everything ends here (the page lost the focus, control is over). */
    reset() {
      this.letGo();
      this.fingers.clear();
      this.state = 'none';
      this.last = null;
      this.deadline = Infinity;
    }

    tick(t) {
      if (t < this.deadline) return;
      this.deadline = Infinity;
      if (this.state === 'one') {
        const f = this.fingers.get(this.first);
        if (this.again) { this.grab(f, t); return; }
        this.state = 'held';
        this.last = null;
        this.on.long(f.x0, f.y0);
        this.clickedAt = -Infinity;
      } else if (this.state === 'late' || (this.state === 'drag' && !this.holding)) this.take(t);
    }

    /** A drag begins where the finger came down. But the first touch was a click: a press too soon after it the computer
     *  takes for the second one of a double click – it would open what it should take hold of. So it waits until then. */
    grab(finger, t) {
      this.state = 'drag';
      this.last = null;
      this.grabbed = finger;
      const from = this.clickedAt + this.doubleClickMs + 20;
      if (t >= from) this.take(t);
      else this.deadline = from;
    }

    take(t) {
      const late = this.state === 'late';
      const f = this.grabbed;
      this.deadline = Infinity;
      this.on.grab(f.x0, f.y0);
      if (f.x !== f.x0 || f.y !== f.y0) this.on.drag(f.x, f.y, f.x - f.x0, f.y - f.y0, Math.max(1, f.t - f.t0));
      if (!late) { this.holding = true; return; }
      this.on.drop();
      this.clickedAt = t;
      this.state = 'none';
    }

    letGo() {
      if (this.holding) { this.holding = false; this.on.drop(); }
      this.grabbed = null;
    }

    between() {
      const [a, b] = [...this.fingers.values()];
      return { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2, d: Math.max(1, Math.hypot(a.x - b.x, a.y - b.y)) };
    }

    twoMoved() {
      const now = this.between();
      const was = this.pair;
      if (this.state === 'two') {
        const start = this.pair0;
        const along = Math.hypot(now.x - start.x, now.y - start.y);
        const apart = Math.abs(now.d - start.d);
        if (apart >= APART && apart > along) this.state = 'pinch';
        else if (along > SLOP && along >= apart) this.state = 'scroll';
        else return;
        // (from here on: a jump at the start would be what decided it, not what was meant)
        this.pair = now;
        if (this.state === 'scroll') this.on.scroll(now.x, now.y, 0, 0, true);
        return;
      }
      this.pair = now;
      if (this.state === 'scroll') this.on.scroll(now.x, now.y, now.x - was.x, now.y - was.y, false);
      else this.on.pinch(now.x, now.y, now.d / was.d, now.x - was.x, now.y - was.y);
    }
  }

  /* ------------------------------------------------ the picture here: how big, which part */

  const BIGGEST = 8;

  /** The picture as big as fits its place – or bigger, a part of it in view. Only here: what is clicked is found from where
   *  the picture's element is on the page, however it is moved. */
  class View {
    constructor() {
      this.z = 1;
      this.x = 0; this.y = 0; // the element's own corner, moved by this much (its place: 0, 0 … w, h)
      this.w = 0; this.h = 0;
      this.pw = 0; this.ph = 0; // the picture in it, at z = 1
    }

    /** The place's size, the picture's (any unit: only its shape counts). What is in the middle stays there. */
    fit(w, h, picW, picH) {
      const mid = this.z > 1 && this.pw > 0 ? this.picture(this.w / 2, this.h / 2) : null;
      this.w = w; this.h = h;
      const s = picW > 0 && picH > 0 ? Math.min(w / picW, h / picH) : 0;
      this.pw = picW * s; this.ph = picH * s;
      if (mid) {
        this.x = w / 2 - ((w - this.pw) / 2 + mid.x * this.pw) * this.z;
        this.y = h / 2 - ((h - this.ph) / 2 + mid.y * this.ph) * this.z;
      }
      this.settle();
    }

    /** Where on the picture (0…1 each way) a point of the place is. */
    picture(x, y) {
      return { x: ((x - this.x) / this.z - (this.w - this.pw) / 2) / this.pw, y: ((y - this.y) / this.z - (this.h - this.ph) / 2) / this.ph };
    }

    zoom(factor, x, y) {
      const z = Math.max(1, Math.min(BIGGEST, this.z * factor));
      const k = z / this.z;
      this.x = x - (x - this.x) * k;
      this.y = y - (y - this.y) * k;
      this.z = z;
      this.settle();
    }

    pan(dx, dy) { this.x += dx; this.y += dy; this.settle(); }

    /** This point of the picture comes into view (with a margin around it: a part of the place). */
    show(px, py, margin = 0.12) {
      const go = (at, size, place) => {
        const m = place * margin;
        return at < m ? m - at : at > place - m ? place - m - at : 0;
      };
      const at = (p, moved, place, pic) => moved + ((place - pic) / 2 + p * pic) * this.z;
      this.pan(go(at(px, this.x, this.w, this.pw), this.pw, this.w), go(at(py, this.y, this.h, this.ph), this.ph, this.h));
    }

    /** No black beside it that need not be there. */
    settle() {
      const one = (moved, place, pic) => {
        const edge = ((place - pic) / 2) * this.z; // the picture's near edge, in the element made bigger
        const size = pic * this.z;
        if (size <= place) return (place - size) / 2 - edge;
        return Math.min(-edge, Math.max(place - size - edge, moved));
      };
      this.x = one(this.x, this.w, this.pw);
      this.y = one(this.y, this.h, this.ph);
      if (this.z === 1) { this.x = 0; this.y = 0; }
    }

    get css() { return this.z === 1 ? '' : `translate(${this.x.toFixed(2)}px, ${this.y.toFixed(2)}px) scale(${this.z.toFixed(4)})`; }
  }

  /* ------------------------------------------------ the on-screen keyboard's text */

  const MARK = /^\p{M}/u;

  /** What was done to a text to make it into another: so many characters taken from its end, this written after them. */
  function change(was, is) {
    const a = REMOTE.characters(was);
    const b = REMOTE.characters(is);
    let same = 0;
    while (same < a.length && same < b.length && a[same] === b[same]) same++;
    // (an accent that came to – or went from – a letter that stays: the letter is written again with it)
    while (same > 0 && (MARK.test(a[same] || '') || MARK.test(b[same] || ''))) same--;
    return { back: a.length - same, text: b.slice(same).join('') };
  }

  // What the field holds when nothing was written: an empty one would give no Backspace to notice. Short "words": a
  // keyboard that takes away whole words when Backspace is held takes a little at a time.
  const NOTHING = 'a\u200b'.repeat(8);
  const LONGEST = 2000; // (then it starts anew: a keyboard looks at the last words only)

  /* ------------------------------------------------ on the page */

  const LEFT = 1;
  const RIGHT = 2;
  const CTRL = 224;
  const SHIFT = 225;
  const CMD = 227;

  /**
   * watch: the picture's frame with what belongs to it; stage: the picture's place in it; canvas(): the picture;
   * bar, field: the tools and the keyboard's field (index.html: #touchBar, #touchField); store: { get, set };
   * control(): remote-control.js' controller, or null; info(): { os, screens, screen, gaming, width (the shared picture's),
   * doubleClickMs }; say(text), zoomed(z), changed() – control began or ended, the tools came up or went: what the page
   * does; tools: what its own buttons do, by their ids.
   */
  function create({ watch, stage, canvas, bar, field, store, control, info, say, zoomed = () => {}, changed = () => {}, tools = {} }) {
    const doc = root.document;
    const $ = (id) => bar.querySelector(`#${id}`);
    const view = new View();
    const ios = /iPad|iPhone|iPod/.test(root.navigator.userAgent) || (/Macintosh/.test(root.navigator.userAgent) && root.navigator.maxTouchPoints > 1);
    let on = false;      // the tools are shown: this touch screen controls a computer
    let way = store.get('ss-touch-way', 'direct') === 'pad' ? 'pad' : 'direct';
    let rightNext = false;
    let hold = false;    // the "drag" button
    let beside = false;  // this drag began beside the picture: nothing of it counts
    let cursor = { x: 0.5, y: 0.5 }; // where the pointer is on the picture (pad)
    let rest = { x: 0, y: 0, up: 0, right: 0 }; // parts of a count not sent yet
    let timer = 0;
    const mods = new Map(); // a modifier's usage → 'once' (until the next key or click) | 'held'

    /* ---- pointing */

    const pad = () => way === 'pad' || info().gaming;
    const buzz = () => { try { root.navigator.vibrate?.(12); } catch { /* (not here) */ } };
    /** The pointer goes to where the click is meant for; false: beside the picture. */
    const aim = (c, x, y, clamp = false) => {
      if (info().gaming) return true;
      const p = pad() ? cursor : c.at(x, y, clamp);
      if (!p) return false;
      if (!pad()) cursor = p;
      c.point(p.x, p.y);
      return true;
    };
    const click = (x, y, button) => {
      const c = control();
      if (!c || !aim(c, x, y)) return;
      c.click(button);
      used();
    };
    const glide = (dx, dy, dt) => {
      const c = control();
      const el = canvas();
      const shown = el.getBoundingClientRect();
      const speed = Math.hypot(dx, dy) / dt; // slow: exact; quick: far
      const gain = 1.2 + 2 * Math.max(0, Math.min(1, (speed - 0.2) / 1.3));
      if (info().gaming) {
        rest.x += dx * gain * 1.5;
        rest.y += dy * gain * 1.5;
        const x = Math.trunc(rest.x);
        const y = Math.trunc(rest.y);
        rest.x -= x;
        rest.y -= y;
        c.by(x, y);
        return;
      }
      cursor = c.pointer || cursor; // (a mouse may have moved it since)
      const s = Math.min(shown.width / (el.width || 1), shown.height / (el.height || 1));
      const to = (at, d, size) => Math.max(0, Math.min(1, at + (d * gain) / Math.max(1, size)));
      cursor = { x: to(cursor.x, dx, el.width * s), y: to(cursor.y, dy, el.height * s) };
      c.point(cursor.x, cursor.y);
      if (view.z > 1) { view.show(cursor.x, cursor.y); place(); }
    };

    const fingers = new Gestures({
      tap(x, y) {
        if (!control()) return;
        if (hold && pad()) { setHold(false); return; } // (it lets go of what is dragged)
        click(x, y, rightNext ? RIGHT : LEFT);
        setRight(false);
      },
      long(x, y) {
        if (!control() || (hold && pad())) return;
        buzz();
        click(x, y, RIGHT);
        setRight(false);
      },
      glide(x, y, dx, dy, dt) {
        const c = control();
        if (c && pad()) glide(dx, dy, dt);
        else if (view.z > 1) { view.pan(dx, dy); place(); }
        else if (c) { const p = c.at(x, y); if (p) { cursor = p; c.point(p.x, p.y); } }
      },
      grab(x, y) {
        const c = control();
        beside = !c || (hold && pad()) || !aim(c, x, y);
        if (beside) return;
        buzz();
        c.press(LEFT, true);
      },
      drag(x, y, dx, dy, dt) {
        const c = control();
        if (!c || (beside && !(hold && pad()))) return;
        if (pad()) glide(dx, dy, dt);
        else aim(c, x, y, true); // (out of the picture: its edge)
      },
      drop() {
        const c = control();
        if (c && !beside) { c.press(LEFT, false); used(); }
        beside = false;
      },
      scroll(x, y, dx, dy, first) {
        const c = control();
        if (!c) { if (view.z > 1) { view.pan(dx, dy); place(); } return; }
        if (first) { rest.up = rest.right = 0; beside = !aim(c, x, y); return; }
        if (beside) return;
        // what is under the fingers goes with them: as many of the computer's own pixels as the fingers' are, 100 to a notch
        const shown = canvas().getBoundingClientRect();
        const k = 1.2 * Math.max(1, Math.min(8, (info().width || canvas().width) / Math.max(1, shown.width)));
        rest.up += dy * k;
        rest.right -= dx * k;
        const up = Math.trunc(rest.up);
        const right = Math.trunc(rest.right);
        rest.up -= up;
        rest.right -= right;
        c.wheel(up, right);
      },
      pinch(x, y, factor, dx, dy) {
        const box = stage.getBoundingClientRect();
        view.zoom(factor, x - box.left, y - box.top);
        view.pan(dx, dy);
        place();
      },
    });

    const arm = () => {
      root.clearTimeout(timer);
      if (fingers.deadline !== Infinity) timer = root.setTimeout(() => { fingers.tick(root.performance.now()); arm(); }, Math.max(0, fingers.deadline - root.performance.now()));
    };
    const finger = (ev) => {
      if (ev.pointerType !== 'touch') return;
      if (ev.type === 'pointerdown' && control() && !on) show(true); // (a computer with a touch screen: it is used now)
      const t = root.performance.now();
      if (ev.type === 'pointerdown') {
        fingers.doubleClickMs = info().doubleClickMs || DOUBLE_CLICK_MS;
        fingers.down(ev.pointerId, ev.clientX, ev.clientY, t);
      } else if (ev.type === 'pointermove') fingers.move(ev.pointerId, ev.clientX, ev.clientY, t);
      else if (ev.type === 'pointerup') fingers.up(ev.pointerId, ev.clientX, ev.clientY, t);
      else fingers.cancel(ev.pointerId, t);
      if (control()) ev.preventDefault();
      arm();
    };
    for (const type of ['pointerdown', 'pointermove', 'pointerup', 'pointercancel']) stage.addEventListener(type, finger, { passive: false });
    // the touch's own mouse events, its magnifier, the page's zoom: not on a computer's picture (the field keeps the focus)
    const ours = (ev) => { if (control() && ev.cancelable) ev.preventDefault(); };
    stage.addEventListener('touchstart', ours, { passive: false });
    stage.addEventListener('touchend', ours, { passive: false });
    stage.addEventListener('gesturestart', (ev) => ev.preventDefault());

    /* ---- the picture's place */

    let lastZ = 1;
    function place() {
      canvas().style.transformOrigin = view.z === 1 ? '' : '0 0';
      canvas().style.transform = view.css;
      // (watching, at its own size: the page scrolls under the finger as anywhere)
      stage.style.touchAction = control() || view.z > 1 ? 'none' : 'pan-x pan-y';
      if (view.z !== lastZ) { lastZ = view.z; zoomed(view.z); }
    }
    /** The place or the picture has another size (the phone turned, the keyboard came up, another screen of the computer). */
    function fit() {
      view.fit(stage.clientWidth, stage.clientHeight, canvas().width, canvas().height);
      if (on && way === 'pad' && view.z > 1) view.show(cursor.x, cursor.y);
      place();
    }

    const vv = root.visualViewport;
    /** The on-screen keyboard is up: it covers a part of the window. */
    const keyboardUp = () => Boolean(vv) && doc.documentElement.clientHeight - vv.height * vv.scale > 120;
    /** The part of the window that can be seen: above the keyboard. */
    function room() {
      if (!on) return;
      const page = doc.documentElement.style; // (the page's messages keep to it too)
      page.setProperty('--room-top', `${Math.round(vv?.offsetTop || 0)}px`);
      page.setProperty('--room-height', vv ? `${Math.round(vv.height)}px` : '100dvh');
      watch.classList.toggle('keyboard-up', keyboardUp());
      sync();
    }
    vv?.addEventListener('resize', room);
    vv?.addEventListener('scroll', room);
    root.addEventListener('resize', room);
    if (root.ResizeObserver) new root.ResizeObserver(fit).observe(stage);
    else root.addEventListener('resize', fit);

    /* ---- keys and text */

    const setMod = (usage, state) => {
      const c = control();
      const was = mods.get(usage) || '';
      if (state) mods.set(usage, state);
      else mods.delete(usage);
      if (c && Boolean(was) !== Boolean(state)) c.key(usage, Boolean(state));
      sync();
    };
    /** A key or a click was made with them: those meant for one are let go. */
    const used = () => { for (const [usage, state] of [...mods]) if (state === 'once') setMod(usage, ''); };
    const tapKey = (usage) => {
      const c = control();
      if (!c) return;
      c.key(usage, true);
      c.key(usage, false);
      used();
    };
    /** Ctrl (Cmd on a Mac) and a letter: the key that writes this letter there, on whatever layout. */
    const shortcut = (letter) => {
      const c = control();
      if (!c) return;
      const main = info().os === 'mac' ? CMD : CTRL;
      const mine = !mods.has(main);
      if (mine) c.key(main, true);
      if (!c.write(letter)) { const u = REMOTE.hidUsage(`Key${letter.toUpperCase()}`); c.key(u, true); c.key(u, false); }
      if (mine) c.key(main, false);
      used();
    };

    let was = '';
    let composing = false;
    const caretLast = () => { try { field.setSelectionRange(field.value.length, field.value.length); } catch { /* (not shown) */ } };
    const startAnew = () => { field.value = was = NOTHING; composing = false; caretLast(); };
    const written = () => {
      const c = control();
      const is = field.value;
      const { back, text } = change(was, is);
      was = is;
      if (!c || (!back && !text)) return;
      if ([...mods.keys()].some((usage) => usage !== SHIFT)) {
        // A shortcut: this character with what is held. It is not written there, so nothing of it is there to be corrected.
        const [first, ...more] = REMOTE.characters(REMOTE.typable(text));
        c.write(first || '\b');
        used();
        if (more.length) c.write(more.join(''));
        startAnew();
        return;
      }
      c.write('\b'.repeat(back) + (mods.has(SHIFT) ? text.toLocaleUpperCase('hu') : text));
      if (text) used();
      if (!composing && (is.length < 4 || is.length > LONGEST)) startAnew();
    };
    field.addEventListener('compositionstart', () => { composing = true; });
    field.addEventListener('compositionend', () => {
      composing = false;
      written(); // (a browser that tells the end after the last change: nothing is left to say)
      if (field.value.length < 4 || field.value.length > LONGEST) startAnew();
    });
    field.addEventListener('input', written);
    // a real keyboard (Bluetooth): its keys are keys – on an iPhone the on-screen one also names keys, but only while it is up
    const real = (ev) => {
      if (!REMOTE.hidUsage(ev.code) || ev.keyCode === 229 || ev.isComposing) return false;
      const soft = ios && keyboardUp() && !ev.ctrlKey && !ev.metaKey && !ev.altKey;
      return !(soft && ([...String(ev.key)].length === 1 || ev.key === 'Enter' || ev.key === 'Backspace' || ev.key === 'Shift'));
    };
    field.addEventListener('keydown', (ev) => { if (control() && real(ev)) control().realKey(ev); });
    field.addEventListener('keyup', (ev) => { if (control() && REMOTE.hidUsage(ev.code)) control().realKey(ev); });
    field.addEventListener('focus', () => { startAnew(); sync(); });
    field.addEventListener('blur', () => sync());
    doc.addEventListener('selectionchange', () => { // (what is written goes to the end of it, there too)
      if (doc.activeElement === field && !composing && field.selectionStart !== field.value.length) caretLast();
    });

    /* ---- the tools */

    const pressed = (id, state) => $(id).setAttribute('aria-pressed', String(Boolean(state)));
    const MOD_NAMES = { mac: { 224: '⌃ Ctrl', 225: '⇧ Shift', 226: '⌥ Option', 227: '⌘ Cmd' }, other: { 224: 'Ctrl', 225: 'Shift', 226: 'Alt', 227: 'Win' } };
    function sync() {
      if (!on) return;
      const i = info();
      const names = MOD_NAMES[i.os === 'mac' ? 'mac' : 'other'];
      $('touchWayText').textContent = i.gaming ? 'Játék' : way === 'pad' ? 'Érintőpad' : 'Közvetlen';
      $('touchWay').disabled = Boolean(i.gaming);
      $('touchWay').setAttribute('aria-label', i.gaming ? 'Játék: az ujjad az egeret mozgatja' : way === 'pad' ? 'Érintőpad mód: az ujjad a távoli mutatót mozgatja. Váltás közvetlen módra' : 'Közvetlen mód: oda kattintasz, ahová bököd. Váltás érintőpad módra');
      pressed('touchKeyboard', doc.activeElement === field);
      pressed('touchRight', rightNext);
      pressed('touchHold', hold);
      const more = i.screens > 1;
      $('touchScreen').hidden = !more;
      if (more) $('touchScreenText').textContent = `Képernyő ${i.screen + 1}/${i.screens}`;
      for (const b of bar.querySelectorAll('[data-mod]')) {
        const usage = Number(b.dataset.mod);
        b.textContent = names[usage];
        b.setAttribute('aria-pressed', String(mods.has(usage)));
        b.classList.toggle('locked', mods.get(usage) === 'held');
      }
    }
    function setRight(state) { rightNext = state; sync(); }
    function setHold(state) {
      const c = control();
      if (hold === state) return;
      hold = state;
      fingers.grabAtOnce = hold && !pad();
      if (c && pad()) { // (a trackpad is small: the button stays down while the finger is put back)
        if (hold && !info().gaming) c.point(cursor.x, cursor.y);
        c.press(LEFT, hold);
        if (!hold) used();
      }
      sync();
    }

    // a button of the tools keeps the focus where it is (the keyboard stays up)
    bar.addEventListener('mousedown', (ev) => { if (ev.target !== field) ev.preventDefault(); });
    bar.addEventListener('contextmenu', (ev) => ev.preventDefault());
    const does = {
      touchKeyboard() {
        if (!control()?.text) { say('A másik gépen régebbi Zeylu fut, ezért erről a billentyűzetről nem tud szöveget fogadni. Frissítsd ott a Zeylut.'); return; }
        const open = doc.activeElement === field;
        if (open && (keyboardUp() || !vv)) { field.blur(); return; }
        if (open) field.blur(); // (put away by the phone's own button: asked for again)
        field.focus({ preventScroll: true });
      },
      touchWay() {
        setHold(false);
        const at = control()?.pointer;
        if (at) cursor = at;
        way = way === 'pad' ? 'direct' : 'pad';
        store.set('ss-touch-way', way);
        say(way === 'pad' ? 'Érintőpad: az ujjad a távoli mutatót mozgatja, egy érintés ott kattint.' : 'Közvetlen: oda kattintasz, ahová bököd.');
        if (way === 'pad' && view.z > 1) { view.show(cursor.x, cursor.y); place(); }
        sync();
      },
      touchRight() {
        if (!pad()) { setRight(!rightNext); return; }
        click(0, 0, RIGHT);
      },
      touchHold() { setHold(!hold); },
      touchKeys() { watch.classList.toggle('keys-open'); pressed('touchKeys', watch.classList.contains('keys-open')); store.set('ss-touch-keys', watch.classList.contains('keys-open')); },
      touchCopy() { shortcut('c'); },
      touchPaste() { shortcut('v'); },
      touchFold() { fold(!watch.classList.contains('folded')); },
      ...tools,
    };
    function fold(state) {
      watch.classList.toggle('folded', state);
      $('touchFold').setAttribute('aria-expanded', String(!state));
      $('touchFold').setAttribute('aria-label', state ? 'Eszköztár kinyitása' : 'Eszköztár összecsukása');
      if (state && doc.activeElement === field) field.blur();
    }
    // A tap is a key's press and release. Held, the key stays down (the computer repeats it as its own keyboard does), a
    // modifier stays for good. A finger that only moves the row along presses nothing.
    let kept = null; // { timer, was (long enough), down (this key) }
    let heldUntilNow = false;
    const letGo = () => {
      if (!kept) return;
      root.clearTimeout(kept.timer);
      if (kept.down) { control()?.key(kept.down, false); used(); }
      kept = null;
    };
    bar.addEventListener('pointerdown', (ev) => {
      const b = ev.target.closest?.('button');
      letGo();
      heldUntilNow = false;
      if (!b || !(b.dataset.key || b.dataset.mod)) return;
      kept = { down: 0, was: false, timer: root.setTimeout(() => {
        kept.was = true;
        if (b.dataset.mod) { buzz(); setMod(Number(b.dataset.mod), 'held'); }
        else { kept.down = Number(b.dataset.key); control()?.key(kept.down, true); }
      }, b.dataset.mod ? LONG_MS : 220) };
    });
    for (const type of ['pointerup', 'pointercancel']) bar.addEventListener(type, () => { heldUntilNow = Boolean(kept?.was) && type === 'pointerup'; letGo(); });
    bar.addEventListener('click', (ev) => {
      const b = ev.target.closest?.('button');
      const skip = heldUntilNow; // (the click that ends a long press)
      heldUntilNow = false;
      if (!b || skip) return;
      if (b.dataset.key) tapKey(Number(b.dataset.key));
      else if (b.dataset.mod) setMod(Number(b.dataset.mod), mods.has(Number(b.dataset.mod)) ? '' : 'once');
      else does[b.id]?.();
    });

    function show(state) {
      if (on === state) return;
      on = state;
      bar.hidden = !state;
      watch.classList.toggle('touching', state);
      if (state) {
        fold(false);
        watch.classList.toggle('keys-open', store.get('ss-touch-keys', false) === true);
        pressed('touchKeys', watch.classList.contains('keys-open'));
        cursor = control()?.pointer || { x: 0.5, y: 0.5 };
        room();
      } else if (doc.activeElement === field) field.blur();
      sync();
      changed();
      fit();
    }

    return {
      /** Control began, on a device whose main pointer is a finger: the tools come up. */
      begin() {
        fingers.reset();
        mods.clear();
        rightNext = false;
        hold = false;
        fingers.grabAtOnce = false;
        show(root.matchMedia('(hover: none) and (pointer: coarse)').matches);
        changed();
        place();
      },
      /** Control is over (its presses are let go of by the controller). */
      end() {
        fingers.reset();
        letGo();
        mods.clear();
        rightNext = false;
        hold = false;
        show(false);
        place();
      },
      /** The controller let go of everything (the page lost the focus). */
      released() {
        beside = true;
        fingers.reset();
        beside = false;
        mods.clear();
        hold = false;
        fingers.grabAtOnce = false;
        sync();
      },
      get shown() { return on; },
      get zoom() { return view.z; },
      get cursor() { return cursor; },
      fit, sync, room,
      /** The whole picture again. */
      whole() { view.z = 1; fit(); },
    };
  }

  root.ScreenShareTouch = { Gestures, View, change, create };
})(typeof window !== 'undefined' ? window : globalThis);
