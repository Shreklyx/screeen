// The account. Nothing of the page shows before there is one: the gate stands in front of it – a new account, or
// signing in (password, authenticator code, passkey). Only a temporary viewing link opens without one (app.js).
// Then: the account's computers ("Gépek"), the rooms they share ("Szobák") and, in the profile, its security settings.
// Loaded before app.js, which starts it (init); its helpers ($, store, createSignal, ask, toast …) are used only then.
// The sign-in token stays in this browser (localStorage); the server keeps only its hash.
window.ScreenShareAccount = (() => {
  'use strict';
  const TOKEN_KEY = 'ss-account-token';
  const USER_KEY = 'ss-account-user'; // the last name signed in with: the form offers signing in first then
  const NAME = /^[a-z0-9._-]{3,32}$/; // (the server's rules)
  const PASSWORD_MIN = 10;
  const NAME_RULE = 'A név 3–32 jel lehet: kis angol betű, szám, pont, kötőjel, aláhúzás.';
  const TEXT = {
    'account-auth': 'Hibás felhasználónév vagy jelszó.',
    'account-code': 'Hibás kód. Nézd meg újra a hitelesítő alkalmazásban.',
    'account-exists': 'Ez a név már foglalt. Válassz másikat, vagy ha a tiéd, lépj be vele.',
    'account-bad': 'A név 3–32 jel lehet (kis angol betű, szám, pont, kötőjel, aláhúzás), a jelszó legalább 10 karakter.',
    'account-full': 'A fiókban nincs több hely (túl sok gép, belépés vagy passkey).',
    'register-closed': 'Ezen a szerveren most nem lehet új fiókot létrehozni.',
    account: 'Előbb lépj be a fiókodba.',
    auth: 'Hibás megosztási jelszó.',
    rate: 'Túl sok próbálkozás. Várj egy kicsit, és próbáld újra.',
    storage: 'A szerver nem tudta elmenteni. Próbáld újra később.',
    passkey: 'A passkey-t a szerver nem fogadta el. Próbáld újra.',
    'passkey-exists': 'Ez a passkey már egy fiókhoz tartozik.',
    'passkey-origin': 'Passkey-t csak a weboldalról lehet használni.',
    offline: 'Nem érem el a szervert. Nézd meg az internetkapcsolatot.',
    timeout: 'A szerver nem válaszolt. Próbáld újra.',
  };
  const REGISTER_TEXT = {
    rate: 'Innen most nem hozható létre több fiók. Várj egy kicsit, és próbáld újra.',
    'account-full': 'A szerveren nincs több hely új fióknak.',
  };
  const PASSKEY_TEXT = { 'account-auth': 'Ezt a passkey-t a szerver nem ismeri. Lépj be a jelszavaddal.' };
  const SECURITY_TEXT = { 'account-auth': 'Hibás jelszó.' };
  function textOf(err, special = {}) {
    const code = typeof err?.code === 'string' ? err.code : '';
    if (code) return special[code] || TEXT[code] || `Nem sikerült (${code}).`;
    return err?.name === 'NotAllowedError' ? 'A passkey használata megszakadt.' : err?.message || 'Ismeretlen hiba.';
  }
  const OS = { windows: 'Windows', mac: 'Mac', linux: 'Linux', web: 'Böngésző' };
  const CONTROL = new Set(['remote', 'gaming']); // (rooms to control – the others are only watched)
  const passkeys = Boolean(window.PublicKeyCredential && navigator.credentials && window.isSecureContext);

  // what the page does with it (app.js): onSignedIn(), onSignedOut(text), onOpen(name, room, control)
  let page = { onSignedIn() {}, onSignedOut() {}, onOpen() {} };
  let signal = null; // the account's own connection
  let state = null; // the last {t: 'account'} from the server: signed in
  let tokenHere = null; // (kept here too: a browser that stores nothing still works until the page closes)
  let registering = true; // the form makes a new account – or signs in
  let codeNeeded = false; // the password was right: the account asks for its authenticator code too
  let busy = false;
  let offline = false;
  let roomWaits = false; // a room's link was opened: it goes on there once signed in

  const token = () => tokenHere || store.get(TOKEN_KEY, null);
  const b64u = (buf) => btoa(String.fromCharCode(...new Uint8Array(buf))).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
  const unb64u = (s) => Uint8Array.from(atob(s.replace(/-/g, '+').replace(/_/g, '/') + '==='.slice((s.length + 3) % 4)), (c) => c.charCodeAt(0));
  const deviceLabel = () => `Böngésző (${navigator.userAgentData?.platform || navigator.platform || 'web'})`.slice(0, 40);

  /* ---- the connection ---- */

  function socket() {
    signal ??= createSignal({
      onMessage,
      onOpen: () => { offline = false; renderGate(); resume(); },
      onClose: () => { offline = true; renderGate(); },
    });
    return signal;
  }

  async function request(msg, types = ['account']) {
    const s = socket();
    await s.whenOpen();
    return s.request(msg, types);
  }

  /** Every time the connection opens: back in with the kept sign-in (a server that started again knows this connection no more). */
  function resume() {
    const kept = token();
    if (!kept) return;
    request({ t: 'account-resume', token: kept }).then((msg) => { if (token() === kept) show(msg); }).catch((err) => {
      if (token() !== kept) return; // ("Belépés másik fiókkal" meanwhile)
      if (err.code === 'account-auth') {
        forget();
        page.onSignedOut('A belépésed lejárt vagy visszavonták. Lépj be újra.');
      } else if (err.code !== 'offline') setTimeout(() => { if (!state) resume(); }, 5000); // (offline: when it opens again)
    });
  }

  function onMessage(msg) {
    if (msg.t === 'computers' && state) {
      state.computers = msg.list;
      renderComputers();
    } else if (msg.t === 'account') show(msg);
  }

  /** Signed out, says the server – here, in another tab, on another device. */
  function ended(msg) {
    forget();
    page.onSignedOut(msg.reason === 'signed-out' ? 'A fiókodból mindenhol kijelentkeztél.' : '');
  }

  /** What the server says about the account: signed in (it as it stands now) – or out. */
  function show(msg) {
    if (!msg.user) return ended(msg);
    if (msg.token) {
      tokenHere = msg.token;
      store.set(TOKEN_KEY, msg.token);
    }
    const fresh = !state;
    state = msg;
    store.set(USER_KEY, msg.user);
    $('#accountUser').textContent = state.user;
    $('#accountState').textContent = state.totp ? 'belépve, kóddal is védve' : 'belépve';
    renderComputers();
    renderSecurity();
    if (!fresh) return;
    for (const id of ['#accountPassword', '#accountAgain', '#accountCode', '#securityPassword', '#securityCode']) $(id).value = '';
    codeNeeded = false;
    page.onSignedIn();
  }

  /** The sign-in kept in this browser goes. */
  function forget() {
    tokenHere = state = null;
    store.remove(TOKEN_KEY);
    registering = codeNeeded = false;
  }

  /** Another connection of the page signs in too (sharing and watching have their own): rooms open to accounts only. */
  async function signIn(connection) {
    const kept = token();
    if (!kept) throw Object.assign(new Error('account-auth'), { code: 'account-auth' });
    await connection.request({ t: 'account-resume', token: kept }, ['account']);
  }

  /* ---- the gate ---- */

  /** The gate: waiting for the kept sign-in, or the form. `note`: why we are here; `room`: a link waits behind it. */
  function open(note = '', room = false) {
    roomWaits = room;
    registering = !store.get(USER_KEY, '');
    codeNeeded = false;
    if (!$('#accountName').value) $('#accountName').value = store.get(USER_KEY, '');
    formError(note);
    error($('#guestError'), '');
    renderGate();
    if (token()) socket();
    else focusGate();
  }

  /** The gate as it stands: which fields it asks for, what its button says. */
  function renderGate() {
    const waiting = Boolean(token()) && !state;
    $('#view-gate').classList.toggle('waiting', waiting);
    $('#gateWait').hidden = !waiting;
    $('#gateForm').hidden = waiting;
    $('#gateWaitText').textContent = offline ? 'Nem érem el a szervert. Újrapróbálom…' : 'Belépés a fiókodba…';
    $('#gateLead').textContent = waiting ? 'Képernyőmegosztás hanggal, a lehető legkisebb késéssel.'
      : roomWaits ? 'Ezt a megosztást fiókkal nézheted. Hozz létre egyet, vagy lépj be, és már nyílik is.'
      : 'Hozz létre fiókot, vagy lépj be. Utána eléred a gépeidet.';
    $('#gateNew').setAttribute('aria-pressed', String(registering));
    $('#gateHave').setAttribute('aria-pressed', String(!registering));
    $('#accountAgainRow').hidden = !registering;
    $('#accountCodeRow').hidden = !codeNeeded;
    $('#accountPassword').autocomplete = registering ? 'new-password' : 'current-password';
    $('#accountPassword').placeholder = registering ? 'legalább 10 karakter' : 'jelszó';
    $('#accountHint').textContent = registering ? NAME_RULE
      : codeNeeded ? 'Írd be a kódot a hitelesítő alkalmazásból.'
      : 'Lépj be ugyanezzel a fiókkal a másik gépeiden is: így innen irányíthatod őket.';
    $('#accountSubmit').textContent = registering ? (busy ? 'Létrehozás…' : 'Fiók létrehozása') : (busy ? 'Belépés…' : 'Belépés');
    for (const id of ['#accountSubmit', '#accountPasskey', '#gateNew', '#gateHave']) $(id).disabled = busy;
    $('#accountPasskey').hidden = registering || !passkeys;
  }

  function focusGate() {
    // (not on a touch screen, where that would push the keyboard up)
    if (window.matchMedia?.('(hover: hover)').matches) $($('#accountName').value ? '#accountPassword' : '#accountName').focus({ preventScroll: true });
  }

  function choose(create) {
    registering = create;
    codeNeeded = false;
    formError('');
    renderGate();
    focusGate();
  }

  function error(el, text) {
    el.textContent = text;
    el.hidden = !text;
  }

  /** What is wrong with the form stands where its hint was. */
  function formError(text) {
    error($('#accountError'), text);
    $('#accountHint').hidden = Boolean(text);
  }

  function gateError(text, field) {
    formError(text);
    shake($('#accountForm'));
    if (field) {
      $(field).focus();
      $(field).select();
    }
  }

  async function submit(e) {
    e.preventDefault();
    if (busy) return;
    const user = $('#accountName').value.trim().toLowerCase();
    const password = $('#accountPassword').value;
    const code = $('#accountCode').value.trim();
    if (!user) return gateError('Add meg a felhasználónevet.', '#accountName');
    if (registering && !NAME.test(user)) return gateError('Ez a név így nem jó: 3–32 jel legyen, ékezet és szóköz nélkül.', '#accountName');
    if (!password) return gateError('Add meg a jelszót.', '#accountPassword');
    if (registering && password.length < PASSWORD_MIN) return gateError('A jelszó legalább 10 karakter legyen.', '#accountPassword');
    if (registering && password !== $('#accountAgain').value) return gateError('A két jelszó nem egyezik.', '#accountAgain');
    if (codeNeeded && !/^[0-9]{6}$/.test(code)) return gateError('A kód 6 számjegy a hitelesítő alkalmazásból.', '#accountCode');
    $('#accountName').value = user;
    const create = registering;
    await working(async () => {
      const msg = { t: create ? 'account-register' : 'account-login', user, password, label: deviceLabel(), ...(codeNeeded ? { code } : {}) };
      try {
        const answer = await (create ? register(msg) : request(msg));
        if (answer) show(answer);
      } catch (err) {
        if (err.code === 'account-code' && !codeNeeded) { // the password was right: now the code
          codeNeeded = true;
          renderGate();
          $('#accountCode').focus();
          return;
        }
        gateError(textOf(err, create ? REGISTER_TEXT : {}), err.code === 'account-exists' ? '#accountName' : err.code === 'account-code' ? '#accountCode' : null);
      }
    });
  }

  /** A server that keeps a sharing password without requiring accounts takes it for a new account too: asked only then. */
  async function register(msg) {
    const tried = async (hostPassword) => {
      try {
        return await request(hostPassword === undefined ? msg : { ...msg, hostPassword });
      } catch (err) {
        if (err.code === 'auth') return null;
        throw err;
      }
    };
    const kept = sharePassword.get();
    const answer = (await tried()) || (kept && (await tried(kept)));
    if (answer) return answer;
    const typed = await ask({
      title: 'Ehhez a szerverhez még jelszó kell',
      text: 'Ez a szerver új fiókot csak a megosztási jelszavával enged létrehozni. Ezt most egyszer kell megadnod, utána a fiókoddal lépsz be.',
      field: 'megosztási jelszó', secret: true, ok: 'Fiók létrehozása',
    });
    if (!typed) return null;
    const made = await request({ ...msg, hostPassword: typed });
    sharePassword.keep(typed); // (such a server asks for it at every sharing from a browser too)
    return made;
  }

  async function working(run) {
    formError('');
    busy = true;
    renderGate();
    try {
      await run();
    } finally {
      busy = false;
      renderGate();
    }
  }

  async function passkeySignIn() {
    if (busy) return;
    await working(async () => {
      try {
        const opt = await request({ t: 'passkey-options', mode: 'login' }, ['passkey-options']);
        const cred = await navigator.credentials.get({
          publicKey: { challenge: unb64u(opt.challenge), rpId: opt.rpId, userVerification: 'required', timeout: 120000 },
        });
        const r = cred.response;
        show(await request({
          t: 'passkey-login', id: b64u(cred.rawId), clientDataJSON: b64u(r.clientDataJSON), authenticatorData: b64u(r.authenticatorData),
          signature: b64u(r.signature), label: deviceLabel(),
        }));
      } catch (err) {
        gateError(textOf(err, PASSKEY_TEXT));
      }
    });
  }

  /* ---- the computers, and the rooms they share ---- */

  /** A computer's rooms: its always-available one and what is shared on it can go on side by side (an older server tells one). */
  const roomsOf = (c) => (!c.online ? [] : Array.isArray(c.rooms) ? c.rooms : c.room ? [{ code: c.room, kind: c.kind }] : []);

  /** What a computer is doing, which of its rooms can be watched and controlled – and when one cannot, why, and what
   *  helps. (The apps say the same: native/common/computers.h.) */
  function cardOf(c) {
    const rooms = roomsOf(c);
    const control = rooms.find((r) => CONTROL.has(r.kind));
    const watch = control || rooms[0];
    if (!c.online) return { look: '', state: 'Offline', help: 'Kapcsold be a gépet, és indítsd el rajta a Zeylut.' };
    if (!watch) return { look: 'online', state: 'Online', help: 'Most nem érhető el innen. Kapcsold be rajta az állandó elérést, vagy indíts rajta megosztást.' };
    if (!control) return { look: 'online sharing', state: watch.kind === 'cinema' ? 'Mozit vetít' : 'Képernyőt oszt meg', watch, help: 'Most csak nézhető. Az irányításhoz kapcsold be rajta az állandó elérést.' };
    return { look: 'online sharing', state: control.kind === 'gaming' ? 'Elérhető, távoli játékra' : 'Elérhető', watch, control, help: '' };
  }

  function element(tag, cls, ...inside) {
    const el = document.createElement(tag);
    if (cls) el.className = cls;
    el.append(...inside);
    return el;
  }

  function button(text, cls, run) {
    const b = element('button', `btn ${cls}`, text);
    b.type = 'button';
    if (run) b.addEventListener('click', run);
    else b.disabled = true;
    return b;
  }

  const opened = new Set(); // whose details are open (the list is drawn again whenever something changes)

  function computerRow(c) {
    const card = cardOf(c);
    const text = element('div', 'computer-text', element('strong', '', c.name), element('span', '', `${OS[c.os] || c.os} · ${card.state}`));
    if (card.help) text.append(element('span', 'computer-help', card.help));
    // watching sends nothing there; controlling asks for control at once. A control room lets in paired devices only
    // (this browser paired with the computer once, over its full link: the computer checks)
    const watch = button('Nézés', '', card.watch && (() => page.onOpen(c.name, card.watch, false)));
    const control = button('Irányítás', 'btn-primary', card.control && (() => page.onOpen(c.name, card.control, true)));
    for (const b of [watch, control]) {
      b.setAttribute('aria-label', `${b.textContent}: ${c.name}`);
      if (b.disabled) b.title = card.help;
    }
    const more = button('⋯', 'btn-ghost computer-more', () => {
      if (!opened.delete(c.id)) opened.add(c.id);
      details.hidden = !opened.has(c.id);
      more.setAttribute('aria-expanded', String(!details.hidden));
    });
    const details = element('div', 'computer-details',
      element('span', 'hint', c.added ? `A fiókban ${new Date(c.added).toLocaleDateString('hu-HU')} óta.` : ''),
      button('Eltávolítás a fiókból', 'btn-danger btn-sm', async () => {
        if (await ask({ title: `Eltávolítod a fiókból: ${c.name}?`, text: 'A gép újra megjelenik, ha azon ismét belépnek ebbe a fiókba.', ok: 'Eltávolítás', danger: true }))
          socket().send({ t: 'computer-remove', id: c.id });
      }));
    details.hidden = !opened.has(c.id);
    more.setAttribute('aria-label', `Részletek: ${c.name}`);
    more.setAttribute('aria-expanded', String(!details.hidden));
    return element('li', card.look, element('span', 'computer-dot'), text, element('div', 'computer-buttons', watch, control, more), details);
  }

  function roomRow(c, room) {
    const text = element('div', 'computer-text', element('strong', '', c.name), element('span', '', `${room.kind === 'cinema' ? 'Mozi' : 'Képernyőmegosztás'} · csak nézés · kód: ${room.code}`));
    const go = button('Belépés', '', () => page.onOpen(c.name, room, false));
    go.setAttribute('aria-label', `Belépés: ${c.name}, ${room.code}`);
    return element('li', 'online sharing', element('span', 'computer-dot'), text, element('div', 'computer-buttons', go));
  }

  function renderComputers() {
    const computers = state.computers || [];
    const rows = computers.map(computerRow);
    $('#computerList').replaceChildren(...rows);
    $('#computerList').hidden = !rows.length;
    $('#computerEmpty').hidden = Boolean(rows.length);
    // (a computer's own background connection is no room to go in to: that is under Gépek)
    const rooms = computers.flatMap((c) => roomsOf(c).filter((r) => !CONTROL.has(r.kind)).map((r) => roomRow(c, r)));
    $('#roomList').replaceChildren(...rooms);
    $('#roomList').hidden = !rooms.length;
    $('#roomEmpty').hidden = Boolean(rooms.length);
  }

  async function signOut() {
    const yes = await ask({
      title: 'Kijelentkezel a fiókból?',
      text: 'Amíg újra be nem lépsz, innen nem oszthatsz meg, nem nézhetsz és nem irányíthatsz semmit. Ami most fut, az véget ér.',
      ok: 'Kijelentkezés', danger: true,
    });
    if (!yes) return;
    try {
      show(await request({ t: 'account-logout' }));
    } catch (err) {
      toast(textOf(err), 'error');
    }
  }

  /* ---- security: passkeys, the authenticator app, signing out everywhere ---- */

  function renderSecurity() {
    const list = $('#passkeyList');
    list.replaceChildren();
    for (const k of state.passkeys || []) {
      const li = document.createElement('li');
      const name = document.createElement('span');
      name.textContent = `${k.name} · ${new Date(k.added).toLocaleDateString('hu-HU')}`;
      const remove = document.createElement('button');
      remove.className = 'btn btn-ghost';
      remove.type = 'button';
      remove.textContent = 'Törlés';
      remove.addEventListener('click', () => guarded(() => request({ t: 'passkey-remove', id: k.id, password: $('#securityPassword').value })));
      li.append(name, remove);
      list.append(li);
    }
    $('#passkeyAdd').hidden = !passkeys;
    $('#passkeyUnsupported').hidden = passkeys;
    $('#totpState').textContent = state.totp ? 'Bekapcsolva: belépéskor a jelszó mellé kód is kell.' : 'Kikapcsolva.';
    $('#totpButton').textContent = state.totp ? 'Kikapcsolás' : 'Bekapcsolás';
    $('#securityCode').hidden = !state.totp && $('#totpSetup').hidden;
  }

  const securityError = (err) => error($('#securityError'), err ? textOf(err, SECURITY_TEXT) : '');

  // a change in the security settings: the result shown, the password field cleared when it worked
  async function guarded(run) {
    securityError(null);
    try {
      show(await run());
      $('#securityPassword').value = '';
      $('#securityCode').value = '';
      return true;
    } catch (err) {
      securityError(err);
      return false;
    }
  }

  async function passkeyAdd() {
    securityError(null);
    try {
      const opt = await request({ t: 'passkey-options', mode: 'register', password: $('#securityPassword').value }, ['passkey-options']);
      const cred = await navigator.credentials.create({
        publicKey: {
          challenge: unb64u(opt.challenge),
          rp: { id: opt.rpId, name: 'Zeylu' },
          user: { id: unb64u(opt.user.id), name: opt.user.name, displayName: opt.user.name },
          pubKeyCredParams: [{ type: 'public-key', alg: -7 }], // ES256 (P-256) only
          authenticatorSelection: { residentKey: 'required', userVerification: 'required' },
          attestation: 'none',
          excludeCredentials: opt.exclude.map((id) => ({ type: 'public-key', id: unb64u(id) })),
          timeout: 120000,
        },
      });
      const name = (navigator.userAgentData?.platform || navigator.platform || 'Passkey').slice(0, 40);
      await guarded(() => request({
        t: 'passkey-register', id: b64u(cred.rawId), clientDataJSON: b64u(cred.response.clientDataJSON),
        attestationObject: b64u(cred.response.attestationObject), name,
      }));
    } catch (err) {
      securityError(err);
    }
  }

  async function totp() {
    securityError(null);
    if (state.totp) {
      await guarded(() => request({ t: 'account-totp-off', code: $('#securityCode').value.trim(), password: $('#securityPassword').value }));
      return;
    }
    if ($('#totpSetup').hidden) {
      try {
        const setup = await request({ t: 'account-totp' }, ['account-totp']);
        $('#totpSecret').textContent = setup.secret.replace(/(.{4})/g, '$1 ').trim();
        $('#totpLink').href = setup.uri;
        $('#totpSetup').hidden = false;
        $('#securityCode').hidden = false;
        $('#totpButton').textContent = 'Kód ellenőrzése';
        $('#securityCode').focus();
      } catch (err) {
        securityError(err);
      }
      return;
    }
    if (await guarded(() => request({ t: 'account-totp-on', code: $('#securityCode').value.trim() }))) {
      $('#totpSetup').hidden = true;
      renderSecurity();
    }
  }

  async function signOutEverywhere() {
    if (!$('#securityPassword').value) {
      error($('#securityError'), 'Add meg a jelszavadat.');
      $('#securityPassword').focus();
      return;
    }
    if (await ask({ title: 'Kijelentkezel mindenhol?', text: 'Minden eszközön kijelentkezel, ezen is. Ami most fut, az véget ér.', ok: 'Kijelentkezés mindenhol', danger: true }))
      await guarded(() => request({ t: 'account-revoke-sessions', password: $('#securityPassword').value }));
  }

  /* ---- start ---- */

  function init(hooks) {
    page = hooks;
    $('#accountForm').addEventListener('submit', submit);
    $('#gateNew').addEventListener('click', () => choose(true));
    $('#gateHave').addEventListener('click', () => choose(false));
    $('#gateOther').addEventListener('click', () => {
      forget();
      renderGate();
      focusGate();
    });
    $('#accountPasskey').addEventListener('click', passkeySignIn);
    $('#accountLogout').addEventListener('click', signOut);
    $('#passkeyAdd').addEventListener('click', passkeyAdd);
    $('#totpButton').addEventListener('click', totp);
    $('#accountLogoutAll').addEventListener('click', signOutEverywhere);
    // signed in in another tab meanwhile: the gate here opens too
    window.addEventListener('storage', (e) => {
      if (e.key !== TOKEN_KEY || !token() || state || $('#view-gate').hidden) return;
      formError('');
      renderGate();
      if (socket().open) resume(); // (else as soon as it opens)
    });
  }

  return { init, open, signIn, ended, forget, get known() { return Boolean(token()); } };
})();
