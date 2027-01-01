// The account. Nothing of the page shows before there is one: the gate stands in front of it – a new account, or
// signing in (password, authenticator code, passkey). Only a temporary viewing link opens without one (app.js).
// Then: the account's computers ("Gépek"), the rooms it opened ("Szobák") and, in the profile, the devices it is signed
// in on – this browser is one of them, by its own key – and its security settings.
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
    device: 'Ezt csak egy már jóváhagyott eszközödön teheted meg.',
    notfound: 'Ez már nincs a fiókodban.',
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
  const PASSWORD_TEXT = { 'account-auth': 'Hibás jelszó. Próbáld újra.' };
  const passkeys = Boolean(window.PublicKeyCredential && navigator.credentials && window.isSecureContext);

  /* ---- what the account's lists say, in words. The apps say the same (native/common/computers.h):
     test/fixtures/home-words.json holds both to it ---- */

  const OS = { windows: 'Windows', mac: 'Mac', linux: 'Linux', web: 'Böngésző' };
  const CONTROL = new Set(['remote', 'gaming']); // (rooms to control – the others are only watched)
  const listOf = (x) => (Array.isArray(x) ? x : []);
  const systemOf = (os, what) => (os ? `${OS[os] || os} · ${what}` : what);
  const deviceIn = (a, id) => listOf(a.devices).find((d) => d.id === id);
  const approvedIn = (a, id) => Boolean(id && deviceIn(a, id)?.approved);

  const words = {
    /** This device is an approved one: it may approve the others. */
    canApprove: (a) => approvedIn(a, a.device),
    /** The account has an approved device: a new one waits for its yes. (None: an account from before the devices –
     *  there only pairing opens a computer.) */
    someApproved: (a) => listOf(a.devices).some((d) => d.approved),

    /** A computer's rooms: its always-available one and what is shared on it can go on side by side (an older server tells one). */
    roomsOf: (c) => (!c.online ? [] : Array.isArray(c.rooms) ? c.rooms : c.room ? [{ code: c.room, kind: c.kind }] : []),

    /** What a computer is doing, which of its rooms can be watched and controlled – and when one cannot, why, and what
     *  helps. `paired`: whether this device is paired with it (it lets that one in whatever the account says). */
    computer(c, a, paired = () => false) {
      const rooms = words.roomsOf(c);
      const room = rooms.find((r) => CONTROL.has(r.kind));
      const shown = rooms.find((r) => !CONTROL.has(r.kind));
      const mac = c.os === 'mac';
      const old = !Array.isArray(a.devices); // (a server from before the devices)
      const card = (state, help, watch, control, look = 'online sharing') => ({ state: systemOf(c.os, state), help, watch, control, look });
      if (a.computer && c.id === a.computer) {
        return card('Ez a gép', c.busy ? `Most ${c.busy} irányítja.`
          : !room ? 'A többi eszközöd most nem éri el. Ehhez kapcsold be az állandó elérést.'
          : old || (c.own && c.approved) ? 'A többi eszközöd eléri.'
          : c.own ? 'Csak a párosított eszközeid érik el, amíg ezt a gépet jóvá nem hagyod: Profil, Eszközök.' : 'Csak a párosított eszközeid érik el.');
      }
      if (!c.online) return card('Offline', 'Kapcsold be a gépet, és indítsd el rajta a Zeylut.', undefined, undefined, '');
      if (c.needs === 'capture') {
        return card('Engedélyre vár', mac ? 'Engedélyezd rajta a képernyőfelvételt: Rendszerbeállítások, Adatvédelem és biztonság.' : 'Engedélyezd rajta a képernyő felvételét.', undefined, undefined, 'online');
      }
      if (!room) {
        if (c.always) return card('Kapcsolódik…', 'A gép most kapcsolódik. Néhány másodperc múlva elérhető.', shown, undefined, 'online');
        if (!shown) return card('Online', 'Most nem érhető el innen. Kapcsold be rajta az állandó elérést, vagy indíts rajta megosztást.', undefined, undefined, 'online');
        return card(shown.kind === 'cinema' ? 'Mozit vetít' : 'Képernyőt oszt meg', 'Most csak nézhető. Az irányításhoz kapcsold be rajta az állandó elérést.', shown);
      }
      // who gets in there: a paired device always; the others of the account when it wants them, and both are approved ones
      const known = old || paired(c.id);
      const some = words.someApproved(a);
      const here = words.canApprove(a);
      const ready = room.kind === 'gaming' ? 'Elérhető játékra' : 'Elérhető';
      if (!known && c.own && some && !c.approved) {
        return card('Engedélyre vár', here ? 'Hagyd jóvá ezt a gépet: Profil, Eszközök. Utána innen egy kattintással eléred.'
          : 'Ez az eszköz és az a gép is jóváhagyásra vár. Engedélyezd őket egy már jóváhagyott eszközödön: Profil, Eszközök.', shown, undefined, 'online');
      }
      if (!known && c.own && some && !here) return card(ready, 'Ez az eszköz még jóváhagyásra vár. Engedélyezd egy már jóváhagyott eszközödön: Profil, Eszközök.', shown);
      if (c.locked) return card('Zárolva', 'A képernyője zárolva van. Irányítani a feloldása után lehet.', room, undefined, 'online');
      if (c.needs === 'input') {
        return card('Csak nézhető', mac ? 'Az irányításhoz engedélyezd rajta a Kisegítő lehetőségeket: Rendszerbeállítások, Adatvédelem és biztonság.' : 'Ez a gép most nem tud bemenetet fogadni.', room);
      }
      if (c.busy) return card(`Foglalt – ${c.busy} irányítja`, 'Ha innen irányítod, átveszed tőle.', room, room);
      return card(ready, known ? '' : !c.approved && !deviceIn(a, c.id) ? 'Frissítsd rajta a Zeylut, és lépj be rajta újra – vagy párosítsd egyszer a teljes linkjével.'
        : !c.own ? 'Csak párosított eszközt enged be. Párosítsd egyszer a teljes linkjével, vagy kapcsold be rajta a saját eszközeid elérését.'
        : !some ? 'A fiókodban még nincs jóváhagyott eszköz, ezért párosítsd egyszer a teljes linkjével.' : '', room, room);
    },

    /** Another of the account's computers whose start can be looked at from here („Indítás és BIOS”) – when it is off, too. */
    startable: (c, a) => c.os === 'windows' && c.id !== a.computer,

    /** The rooms the account opened – what is shared now, and the permanent ones. (A computer's own background connection
     *  is no room to go in to: that is under Gépek.) */
    rooms(a) {
      const computers = listOf(a.computers);
      const kindName = (kind) => (kind === 'cinema' ? 'Mozi' : 'Képernyőmegosztás');
      if (!Array.isArray(a.rooms)) {
        return computers.flatMap((c) => words.roomsOf(c).filter((r) => !CONTROL.has(r.kind)).map((r) => ({
          code: r.code, title: c.name, state: `${kindName(r.kind)} · csak nézés · kód: ${r.code}`, own: Boolean(a.computer) && c.id === a.computer, sharing: true, permanent: false,
        })));
      }
      return a.rooms.map((r) => {
        const what = !r.sharing ? 'Most nincs adás' : `${r.permanent ? 'Állandó szoba' : kindName(r.kind)} · ${r.live ? 'csak nézés' : 'szünetel'}`;
        return {
          code: r.code, title: !r.sharing ? 'Állandó szoba' : computers.find((c) => c.id === r.computer)?.name || 'Böngészőből megosztva', state: `${what} · kód: ${r.code}`,
          own: Boolean(r.sharing && a.computer && r.computer === a.computer), sharing: Boolean(r.sharing), permanent: Boolean(r.permanent),
        };
      });
    },

    /** The devices: this one, then those that wait for a yes, then the others – the last used first. */
    devices(a) {
      return listOf(a.devices).map((d) => {
        const here = Boolean(a.device) && d.id === a.device;
        return { id: d.id, name: d.name, here, approved: Boolean(d.approved), added: d.added || 0, seen: d.seen || 0,
          state: systemOf(d.os, `${here ? 'Ez az eszköz · ' : ''}${d.approved ? 'Jóváhagyva' : 'Jóváhagyásra vár'}`) };
      }).sort((x, y) => y.here - x.here || x.approved - y.approved || y.seen - x.seen);
    },

    /** What the owner has to know about the devices, above the lists ('': nothing). */
    notice(a) {
      if (!Array.isArray(a.devices)) return '';
      if (!words.someApproved(a)) {
        return 'A fiókodban még nincs jóváhagyott eszköz, ezért a gépeidet csak párosítás után irányíthatod. Kapcsold be itt a hitelesítő kódot (Profil, Biztonság): ezzel ez lesz az első jóváhagyott eszközöd.';
      }
      if (!words.canApprove(a)) return 'Ez az eszköz még jóváhagyásra vár, addig innen nem irányíthatod a gépeidet. Engedélyezd egy már jóváhagyott eszközödön: Profil, Eszközök.';
      const waiting = words.devices(a).filter((d) => !d.approved);
      if (!waiting.length) return '';
      return `${waiting.length === 1 ? 'Új' : `${waiting.length} új`} eszköz lépett be a fiókodba, és jóváhagyásra vár: ${waiting.map((d) => d.name).join(', ')}. Ha nem te vagy az, távolítsd el, és változtass jelszót.`;
    },
  };

  // what the page does with it (app.js): onSignedIn(), onSignedOut(text), onOpen(name, room, control), onDevices(), onStart(id) –
  // „Indítás és BIOS” of that computer –, onLists(state): the computers, the rooms or the devices are others (null: signed out)
  let page = { onSignedIn() {}, onSignedOut() {}, onOpen() {}, onDevices() {}, onStart() {}, onLists() {} };
  let signal = null; // the account's own connection
  let state = null; // the last {t: 'account'} from the server: signed in
  let tokenHere = null; // (kept here too: a browser that stores nothing still works until the page closes)
  let registering = true; // the form makes a new account – or signs in
  let codeNeeded = false; // the password was right: the account asks for its authenticator code too
  let busy = false;
  let offline = false;
  let roomWaits = false; // a room's link was opened: it goes on there once signed in
  let hello = ''; // the connection's fresh key, for the proof of this browser's own (none: a server from before the devices)
  const stateWaiters = new Set(); // (see known)

  const token = () => tokenHere || store.get(TOKEN_KEY, null);
  const b64u = (buf) => btoa(String.fromCharCode(...new Uint8Array(buf))).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
  const unb64u = (s) => Uint8Array.from(atob(s.replace(/-/g, '+').replace(/_/g, '/') + '==='.slice((s.length + 3) % 4)), (c) => c.charCodeAt(0));
  const deviceLabel = () => `Böngésző (${navigator.userAgentData?.platform || navigator.platform || 'web'})`.slice(0, 40);

  /* ---- the connection ---- */

  function socket() {
    signal ??= createSignal({
      onMessage,
      onOpen: () => { offline = false; renderGate(); resume(); },
      onClose: () => { offline = true; hello = ''; renderGate(); },
    });
    return signal;
  }

  async function request(msg, types = ['account']) {
    const s = socket();
    await s.whenOpen();
    return s.request(msg, types);
  }

  /** A sign-in, then the device it is on: this browser, its key proven with the connection's fresh one (asked for together
   *  with the sign-in, so nobody waits for a server that does not answer it). The answer is the account as this device sees
   *  it. A browser that can keep no key (a private window) is signed in on no device: it watches, and controls nothing. */
  async function enter(msg) {
    const s = socket();
    await s.whenOpen();
    if (!hello) s.send({ t: 'device-hello' });
    const answer = await s.request(msg, ['account']);
    if (!answer.user || !hello) return answer;
    try {
      const c = await wasmCrypto();
      const { pub: id, name, shared } = await REMOTE.getDevice(c);
      const secret = await shared(hello);
      if (!secret) return answer;
      const told = await s.request({ t: 'account-device', id, name, os: 'web', proof: REMOTE.protocol.proof(c, secret, 'account', hello, id) }, ['account']);
      return answer.token ? { ...told, token: answer.token } : told;
    } catch (err) {
      console.warn('device', err);
      return answer;
    }
  }

  /** Every time the connection opens: back in with the kept sign-in (a server that started again knows this connection no more). */
  function resume() {
    const kept = token();
    if (!kept) return;
    enter({ t: 'account-resume', token: kept }).then((msg) => { if (token() === kept) show(msg); }).catch((err) => {
      if (token() !== kept) return; // ("Belépés másik fiókkal" meanwhile)
      if (err.code === 'account-auth') {
        forget();
        page.onSignedOut('A belépésed lejárt vagy visszavonták. Lépj be újra.');
      } else if (err.code !== 'offline') setTimeout(() => { if (!state) resume(); }, 5000); // (offline: when it opens again)
    });
  }

  function onMessage(msg) {
    if (msg.t === 'device-hello') hello = typeof msg.key === 'string' ? msg.key : '';
    else if (msg.t === 'computers' && state) {
      state.computers = msg.list;
      state.rooms = msg.rooms;
      renderLists();
    } else if (msg.t === 'devices' && state) {
      state.devices = msg.list;
      state.device = msg.device;
      renderLists();
    } else if (msg.t === 'account') show(msg);
  }

  /** Signed out, says the server – here, in another tab, on another device. */
  function ended(msg) {
    forget();
    page.onSignedOut(msg.reason === 'signed-out' ? 'A fiókodból mindenhol kijelentkeztél.'
      : msg.reason === 'device-removed' ? 'Ezt az eszközt eltávolították a fiókodból.' : '');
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
    renderLists();
    renderSecurity();
    for (const w of stateWaiters) w();
    stateWaiters.clear();
    if (!fresh) return;
    for (const id of ['#accountPassword', '#accountAgain', '#accountCode', '#securityPassword', '#securityCode']) $(id).value = '';
    codeNeeded = false;
    page.onSignedIn();
  }

  /** The account's computer with this key, when this browser goes in there without pairing: both are approved devices of
   *  the account (which they are is the server's word; that the other one holds the key, its proof in every connection). */
  async function trusted(id) {
    if (!state && token()) {
      socket();
      await new Promise((resolve) => { stateWaiters.add(resolve); setTimeout(resolve, 8000); });
    }
    if (!state || !words.canApprove(state) || !approvedIn(state, id)) return null;
    return listOf(state.computers).find((c) => c.id === id) || null;
  }

  /** The sign-in kept in this browser goes – and what the page has shown of the account. */
  function forget() {
    tokenHere = state = null;
    store.remove(TOKEN_KEY);
    registering = codeNeeded = false;
    for (const id of ['#accountUser', '#computerList', '#roomList', '#deviceList', '#deviceNoticeText', '#deviceNoticeButtons', '#passkeyList']) $(id).replaceChildren();
    for (const id of ['#securityPassword', '#securityCode']) $(id).value = '';
    closeTotpSetup();
    page.onLists(null);
  }

  /** The lists are wanted where the page has not asked for them yet: in a room (onLists, as soon as they are there). */
  function follow() { if (!state && token()) socket(); }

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
        const answer = await (create ? register(msg) : enter(msg));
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
        return await enter(hostPassword === undefined ? msg : { ...msg, hostPassword });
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
    const made = await enter({ ...msg, hostPassword: typed });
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
        show(await enter({
          t: 'passkey-login', id: b64u(cred.rawId), clientDataJSON: b64u(r.clientDataJSON), authenticatorData: b64u(r.authenticatorData),
          signature: b64u(r.signature), label: deviceLabel(),
        }));
      } catch (err) {
        gateError(textOf(err, PASSKEY_TEXT));
      }
    });
  }

  /* ---- the computers, the rooms and the devices ---- */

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

  /** The button that opens a row's other things. */
  function moreOf(id, name, ...inside) {
    const details = element('div', 'computer-details', ...inside);
    const more = button('⋯', 'btn-ghost computer-more', () => {
      if (!opened.delete(id)) opened.add(id);
      details.hidden = !opened.has(id);
      more.setAttribute('aria-expanded', String(!details.hidden));
    });
    details.hidden = !opened.has(id);
    more.setAttribute('aria-label', `Részletek: ${name}`);
    more.setAttribute('aria-expanded', String(!details.hidden));
    return { more, details };
  }

  function computerRow(c) {
    const card = words.computer(c, state, (id) => Boolean(REMOTE.paired.get(id)));
    const text = element('div', 'computer-text', element('strong', '', c.name), element('span', '', card.state));
    if (card.help) text.append(element('span', 'computer-help', card.help));
    // watching sends nothing there; controlling asks for control at once. A control room lets in paired devices, and
    // the account's approved ones where its owner chose so: the computer checks
    const watch = button('Nézés', '', card.watch && (() => page.onOpen(c.name, card.watch, false)));
    const control = button('Irányítás', 'btn-primary', card.control && (() => page.onOpen(c.name, card.control, true)));
    for (const b of [watch, control]) {
      b.setAttribute('aria-label', `${b.textContent}: ${c.name}`);
      if (b.disabled) b.title = card.help;
    }
    const { more, details } = moreOf(c.id, c.name,
      element('span', 'hint', c.added ? `A fiókban ${new Date(c.added).toLocaleDateString('hu-HU')} óta.` : ''),
      element('div', 'computer-buttons', ...(words.startable(c, state) ? [button('Indítás és BIOS…', 'btn-sm', () => page.onStart(c.id))] : []),
        button('Eltávolítás a fiókból', 'btn-danger btn-sm', async () => {
          if (await ask({ title: `Eltávolítod a fiókból: ${c.name}?`, text: 'A gép újra megjelenik, ha azon ismét belépnek ebbe a fiókba.', ok: 'Eltávolítás', danger: true }))
            socket().send({ t: 'computer-remove', id: c.id });
        })));
    return element('li', card.look, element('span', 'computer-dot'), text, element('div', 'computer-buttons', watch, control, more), details);
  }

  function roomRow(r) {
    const text = element('div', 'computer-text', element('strong', '', r.title), element('span', '', r.state));
    const buttons = element('div', 'computer-buttons');
    const row = element('li', r.sharing ? 'online sharing' : '', element('span', 'computer-dot'), text, buttons);
    if (!r.own) {
      const go = button('Belépés', '', () => page.onOpen(r.title, r, false));
      go.setAttribute('aria-label', `Belépés: ${r.title}, ${r.code}`);
      buttons.append(go);
    }
    if (r.permanent) {
      const { more, details } = moreOf(`#${r.code}`, `${r.title}, ${r.code}`,
        element('span', 'hint', 'A kódja addig él, amíg nem törlöd.'),
        button('Állandó szoba törlése…', 'btn-danger btn-sm', () => deleteRoom(r.code)));
      buttons.append(more);
      row.append(details);
    }
    return row;
  }

  /** The permanent room is given up: its code and its invitations end, and what is shared in it now. (True: it is.) */
  async function deleteRoom(code) {
    const yes = await ask({
      title: 'Törlöd az állandó szobát?', ok: 'Szoba törlése', danger: true,
      text: `A(z) ${code} kód és a szoba minden meghívója megszűnik. Ha éppen megosztasz benne, az is véget ér. Ezt nem lehet visszavonni.`,
    });
    if (!yes) return false;
    try {
      await request({ t: 'room-delete', code }, ['room-deleted']);
      if (store.get('ss-permanent-room', null)?.code === code) store.remove('ss-permanent-room'); // (this browser's own one)
      toast('Az állandó szoba megszűnt.', 'info', 4000);
      return true;
    } catch (err) {
      toast(textOf(err, { notfound: 'Ez a szoba már nincs meg.' }), 'error', 6000);
      return false;
    }
  }

  function deviceRow(d) {
    const day = (ms) => new Date(ms).toLocaleDateString('hu-HU');
    const text = element('div', 'computer-text', element('strong', '', d.name), element('span', '', d.state),
      element('span', '', `Belépett: ${day(d.added)} · utoljára itt: ${day(d.seen)}`));
    const buttons = element('div', 'computer-buttons');
    if (!d.approved && words.canApprove(state)) buttons.append(button('Engedélyezés', 'btn-primary', () => approveDevice(d)));
    buttons.append(button('Eltávolítás', '', () => removeDevice(d)));
    for (const b of buttons.children) b.setAttribute('aria-label', `${b.textContent}: ${d.name}`);
    return element('li', d.approved ? 'online sharing' : 'online waiting', element('span', 'computer-dot'), text, buttons);
  }

  /** The account's password, for one thing: asked again when it was wrong. What the server answers, or null (left). */
  async function withPassword(question, send) {
    for (let wrong = ''; ;) {
      const password = await ask({ ...question, text: wrong || question.text, field: 'a fiókod jelszava', secret: true });
      if (!password) return null;
      try {
        return await send(password);
      } catch (err) {
        if (err.code === 'account-auth') { wrong = textOf(err, PASSWORD_TEXT); continue; }
        toast(textOf(err), 'error', 6000);
        return null;
      }
    }
  }

  async function approveDevice(d) {
    const done = await withPassword({
      title: `Engedélyezed: ${d.name}?`, ok: 'Engedélyezés',
      text: 'Ezután irányíthatja a gépeidet, és más eszközt is engedélyezhet. Csak akkor engedélyezd, ha te léptél be rajta.',
    }, (password) => request({ t: 'device-approve', id: d.id, password }));
    if (!done) return;
    show(done);
    toast(`Engedélyezve: ${d.name}.`, 'info', 4000);
  }

  async function removeDevice(d) {
    const done = await withPassword({
      title: `Eltávolítod a fiókodból: ${d.name}?`, ok: 'Eltávolítás', danger: true,
      text: d.here ? 'Ezen az eszközön véget ér a belépés, és ami most fut, az is.' : 'Azonnal kijelentkezik, és ami rajta fut, az is véget ér. Csak új belépéssel és új jóváhagyással térhet vissza.',
    }, (password) => request({ t: 'device-remove', id: d.id, password }));
    if (done) show(done);
  }

  function renderLists() {
    const computers = listOf(state.computers).map(computerRow);
    $('#computerList').replaceChildren(...computers);
    $('#computerList').hidden = !computers.length;
    $('#computerEmpty').hidden = Boolean(computers.length);
    const rooms = words.rooms(state).map(roomRow);
    $('#roomList').replaceChildren(...rooms);
    $('#roomList').hidden = !rooms.length;
    $('#roomEmpty').hidden = Boolean(rooms.length);
    const devices = words.devices(state);
    $('#deviceList').replaceChildren(...devices.map(deviceRow));
    $('#deviceBox').hidden = !devices.length;
    // (every approved device lost, only a stronger sign-in makes a new one an approved one: said while it can be set up)
    $('#deviceSpare').hidden = Boolean(state.totp || listOf(state.passkeys).length);
    const text = words.notice(state);
    const waiting = devices.filter((d) => !d.approved && words.canApprove(state));
    $('#deviceNotice').hidden = !text;
    $('#deviceNotice').classList.toggle('calm', !waiting.length);
    $('#deviceNoticeText').textContent = text;
    $('#deviceNoticeButtons').replaceChildren(...(waiting.length === 1
      ? [button('Engedélyezés', 'btn-primary', () => approveDevice(waiting[0])), button('Eltávolítás', '', () => removeDevice(waiting[0]))]
      : [button('Eszközök', '', () => page.onDevices())]));
    page.onLists(state);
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

  /** The authenticator's secret is not kept in the page once it is set up (or given up). */
  function closeTotpSetup() {
    $('#totpSetup').hidden = true;
    $('#totpSecret').textContent = '';
    $('#totpLink').removeAttribute('href');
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
    // (on an account that has no approved device yet, this one becomes the first – with the password)
    const password = $('#securityPassword').value;
    if (!password && Array.isArray(state.devices) && !words.someApproved(state)) {
      error($('#securityError'), 'Add meg a jelszavadat is: ezzel ez lesz az első jóváhagyott eszközöd.');
      $('#securityPassword').focus();
      return;
    }
    if (await guarded(() => request({ t: 'account-totp-on', code: $('#securityCode').value.trim(), ...(password ? { password } : {}) }))) {
      closeTotpSetup();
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

  return {
    init, open, follow, signIn, ended, forget, trusted, deleteRoom, words,
    get known() { return Boolean(token()); },
    /** What the server said last about the account (none: not signed in here yet). */
    get state() { return state; },
  };
})();
