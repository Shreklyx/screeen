// The account on the home page: sign in (password, authenticator code, passkey), My Computers ("Saját gépek"),
// and the account's security settings. Uses app.js's helpers ($, store, createSignal, toast, startViewing).
// The sign-in token stays in this browser (localStorage); the server keeps only its hash.
(() => {
  'use strict';
  const TOKEN_KEY = 'ss-account-token';
  const TEXT = {
    'account-auth': 'Hibás felhasználónév, jelszó vagy kód.',
    'account-code': 'Írd be a kódot a hitelesítő alkalmazásból.',
    'account-bad': 'A felhasználónév 3–32 kisbetű, szám, pont, kötőjel vagy aláhúzás; a jelszó legalább 10 karakter.',
    'account-exists': 'Ilyen nevű fiók már van.',
    'account-full': 'Elérted a fiókok, passkey-k vagy gépek számának felső határát.',
    auth: 'Hibás megosztási jelszó. Új fiókot csak a szerver megosztási jelszavával lehet létrehozni.',
    rate: 'Túl sok próbálkozás. Várj egy kicsit, és próbáld újra.',
    storage: 'A szerver nem tudta menteni a fiókot. Próbáld újra később.',
    passkey: 'A passkey-t a szerver nem fogadta el. Próbáld újra.',
    'passkey-exists': 'Ez a passkey már egy fiókhoz tartozik.',
    'passkey-origin': 'Passkey-t csak a weboldalról lehet használni.',
    account: 'Előbb jelentkezz be.',
    offline: 'Nem sikerült elérni a szervert.',
    timeout: 'A szerver nem válaszolt időben.',
  };
  const textOf = (err) => TEXT[err?.code] || (err?.name === 'NotAllowedError' ? 'A passkey használata megszakadt.' : err?.message) || 'Ismeretlen hiba.';
  const OS = { windows: 'Windows', mac: 'Mac', linux: 'Linux', web: 'Böngésző' };
  const KIND = { screen: 'képernyőt oszt meg', cinema: 'filmet oszt meg', remote: 'távoli asztal', gaming: 'játék' };
  const passkeys = Boolean(window.PublicKeyCredential && navigator.credentials && window.isSecureContext);

  let signal = null;
  let state = null; // the last {t: 'account'} from the server
  let registering = false;
  let codeNeeded = false;

  const b64u = (buf) => btoa(String.fromCharCode(...new Uint8Array(buf))).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
  const unb64u = (s) => Uint8Array.from(atob(s.replace(/-/g, '+').replace(/_/g, '/') + '==='.slice((s.length + 3) % 4)), (c) => c.charCodeAt(0));

  function socket() {
    if (!signal) signal = createSignal({ onMessage, onOpen: resume });
    return signal;
  }
  async function request(msg, types = ['account']) {
    const s = socket();
    await s.whenOpen();
    return s.request(msg, types);
  }
  function resume() {
    const token = store.get(TOKEN_KEY, null);
    // (every time the connection opens: a server that restarted knows this connection no more)
    if (token) request({ t: 'account-resume', token }).then(show).catch((err) => {
      if (err.code === 'account-auth') store.remove(TOKEN_KEY);
    });
  }

  function onMessage(msg) {
    if (msg.t === 'computers' && state) {
      state.computers = msg.list;
      renderComputers();
    } else if (msg.t === 'account') show(msg);
  }

  function error(el, err) {
    el.textContent = err ? textOf(err) : '';
    el.hidden = !err;
  }

  function show(msg) {
    if (msg.token) store.set(TOKEN_KEY, msg.token);
    if (!msg.user) {
      state = null;
      store.remove(TOKEN_KEY);
      if (msg.reason === 'signed-out') toast('A fiókodból mindenhol kijelentkeztél.', 'warn');
    } else state = msg;
    $('#accountSignedOut').hidden = Boolean(state);
    $('#accountSignedIn').hidden = !state;
    $('#accountUser').hidden = !state;
    $('#accountUser').textContent = state ? state.user : '';
    if (!state) return;
    renderComputers();
    renderSecurity();
  }

  function renderComputers() {
    const list = $('#computerList');
    list.replaceChildren();
    for (const c of state.computers || []) {
      const li = document.createElement('li');
      const left = document.createElement('div');
      const name = document.createElement('div');
      name.className = 'computer-name';
      name.textContent = c.name;
      const st = document.createElement('div');
      st.className = `computer-state${c.online ? ' online' : ''}`;
      const dot = document.createElement('span');
      dot.className = 'dot';
      st.append(dot, `${OS[c.os] || c.os} · ${c.online ? (c.room ? `bekapcsolva, ${KIND[c.kind] || 'megoszt'}` : 'bekapcsolva') : 'kikapcsolva'}`);
      left.append(name, st);
      li.append(left);
      // a watching room opens here; a control room (remote desktop, gaming) only from a paired app
      if (c.online && c.room && (c.kind === 'screen' || c.kind === 'cinema')) {
        const open = document.createElement('button');
        open.className = 'btn';
        open.type = 'button';
        open.textContent = 'Megnézem';
        open.addEventListener('click', () => startViewing(c.room, null, '', null));
        li.append(open);
      } else if (c.online && c.room) {
        const hint = document.createElement('span');
        hint.className = 'computer-state';
        hint.textContent = 'vezérlés a párosított asztali alkalmazásból';
        li.append(hint);
      }
      const remove = document.createElement('button');
      remove.className = 'btn btn-ghost';
      remove.type = 'button';
      remove.textContent = 'Eltávolítás';
      remove.addEventListener('click', () => {
        if (confirm(`Eltávolítod a(z) „${c.name}” gépet a fiókból?`)) socket().send({ t: 'computer-remove', id: c.id });
      });
      li.append(remove);
      list.append(li);
    }
    $('#computerEmpty').hidden = Boolean(state.computers?.length);
  }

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

  // a change in the security settings: the result shown, the password field cleared when it worked
  async function guarded(run) {
    error($('#securityError'), null);
    try {
      show(await run());
      $('#securityPassword').value = '';
      $('#securityCode').value = '';
      return true;
    } catch (err) {
      error($('#securityError'), err);
      return false;
    }
  }

  // the form signs up (a new account) or in
  function setRegistering(on) {
    registering = on;
    $('#accountServerPassword').hidden = !on;
    $('#accountPassword').autocomplete = on ? 'new-password' : 'current-password';
    $('#accountLogin').textContent = on ? 'Fiók létrehozása' : 'Belépés';
    $('#accountNew').textContent = on ? 'Van már fiókom' : 'Új fiók';
  }

  async function signIn(e) {
    e.preventDefault();
    error($('#accountError'), null);
    const user = $('#accountName').value.trim();
    const password = $('#accountPassword').value;
    const label = `Böngésző (${navigator.userAgentData?.platform || navigator.platform || 'web'})`.slice(0, 40);
    try {
      const msg = registering
        ? { t: 'account-register', user, password, hostPassword: $('#accountServerPassword').value, label }
        : { t: 'account-login', user, password, label, ...(codeNeeded ? { code: $('#accountCode').value.trim() } : {}) };
      show(await request(msg));
      $('#accountPassword').value = '';
      $('#accountCode').value = '';
      $('#accountServerPassword').value = '';
      codeNeeded = false;
      $('#accountCode').hidden = true;
      setRegistering(false); // (signed out later, the form signs in again)
    } catch (err) {
      if (err.code === 'account-code' && !codeNeeded) {
        // the password was right: now the code
        codeNeeded = true;
        $('#accountCode').hidden = false;
        $('#accountCode').focus();
        return;
      }
      error($('#accountError'), err);
    }
  }

  async function passkeySignIn() {
    error($('#accountError'), null);
    try {
      const opt = await request({ t: 'passkey-options', mode: 'login' }, ['passkey-options']);
      const cred = await navigator.credentials.get({
        publicKey: { challenge: unb64u(opt.challenge), rpId: opt.rpId, userVerification: 'required', timeout: 120000 },
      });
      const r = cred.response;
      show(await request({
        t: 'passkey-login', id: b64u(cred.rawId), clientDataJSON: b64u(r.clientDataJSON), authenticatorData: b64u(r.authenticatorData),
        signature: b64u(r.signature), label: 'Passkey',
      }));
    } catch (err) {
      error($('#accountError'), err);
    }
  }

  async function passkeyAdd() {
    error($('#securityError'), null);
    try {
      const opt = await request({ t: 'passkey-options', mode: 'register', password: $('#securityPassword').value }, ['passkey-options']);
      const cred = await navigator.credentials.create({
        publicKey: {
          challenge: unb64u(opt.challenge),
          rp: { id: opt.rpId, name: 'Screen Share' },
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
      error($('#securityError'), err);
    }
  }

  async function totp() {
    error($('#securityError'), null);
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
        error($('#securityError'), err);
      }
      return;
    }
    if (await guarded(() => request({ t: 'account-totp-on', code: $('#securityCode').value.trim() }))) $('#totpSetup').hidden = true;
    renderSecurity();
  }

  function init() {
    if (!$('#account')) return;
    $('#accountForm').addEventListener('submit', signIn);
    $('#accountPasskey').hidden = !passkeys;
    $('#accountPasskey').addEventListener('click', passkeySignIn);
    $('#accountNew').addEventListener('click', () => {
      setRegistering(!registering);
      error($('#accountError'), null);
    });
    $('#passkeyAdd').addEventListener('click', passkeyAdd);
    $('#totpButton').addEventListener('click', totp);
    $('#accountLogout').addEventListener('click', () => request({ t: 'account-logout' }).then(show).catch((err) => error($('#securityError'), err)));
    $('#accountLogoutAll').addEventListener('click', () => {
      if (confirm('Minden eszközön kijelentkezel, ezen is. Folytatod?'))
        guarded(() => request({ t: 'account-revoke-sessions', password: $('#securityPassword').value }));
    });
    // signed in before: back in (only then is a connection opened for the account)
    if (store.get(TOKEN_KEY, null)) socket();
  }

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', init);
  else init();
})();
