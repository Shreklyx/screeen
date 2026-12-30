"""An account's computers, played by a page's own connections (page.evaluate): each with a device key of its own, signed
in by itself with the password – as the apps do it –, and saying of itself what they say."""

# ({ user, password, name, os, share: [kinds], state: {always, own, locked, busy, needs}, old: an app from before the
# devices }) → { id, codes }; window.computers[name]: { sockets, tell(state), close() }
PLAY = """async ({ user, password, name, os, share = [], state = null, old = false }) => {
  const b64 = (bytes) => btoa(String.fromCharCode(...new Uint8Array(bytes)));
  const raw = (text) => Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
  const pair = await crypto.subtle.generateKey({ name: 'X25519' }, false, ['deriveBits']);
  const id = b64(await crypto.subtle.exportKey('raw', pair.publicKey));
  const secretWith = async (pub) => new Uint8Array(await crypto.subtle.deriveBits(
    { name: 'X25519', public: await crypto.subtle.importKey('raw', raw(pub), { name: 'X25519' }, false, []) }, pair.privateKey, 256));
  const sockets = [];
  const codes = [];
  let token = null;
  for (const kind of share.length ? share : [null]) {
    const ws = new WebSocket(location.origin.replace(/^http/, 'ws') + '/ws');
    sockets.push(ws);
    const ask = (msg, t) => new Promise((resolve, reject) => {
      ws.addEventListener('message', function on(e) {
        const m = JSON.parse(e.data);
        if (m.t !== t && m.t !== 'error') return;
        ws.removeEventListener('message', on);
        if (m.t === 'error') reject(new Error(`${msg.t}: ${m.code}`)); else resolve(m);
      });
      ws.send(JSON.stringify(msg));
    });
    await new Promise((r) => ws.addEventListener('open', r, { once: true }));
    const hello = old ? null : await ask({ t: 'device-hello' }, 'device-hello');
    if (token) await ask({ t: 'account-resume', token }, 'account');
    else ({ token } = await ask({ t: 'account-login', user, password }, 'account'));
    if (hello) {
      const c = await wasmCrypto();
      const proof = REMOTE.protocol.proof(c, await secretWith(hello.key), 'account', hello.key, id);
      await ask({ t: 'account-device', id, name, os, proof }, 'account');
    }
    await ask({ t: 'computer', id, name, os }, 'account');
    if (kind) codes.push((await ask({ t: 'host', kind }, 'hosted')).code);
  }
  const tell = (s) => sockets[0].send(JSON.stringify({ t: 'computer-state', always: false, own: false, locked: false, busy: '', needs: '', ...s }));
  if (state) tell(state);
  (window.computers ||= {})[name] = { id, sockets, tell, close: () => sockets.forEach((ws) => ws.close()) };
  return { id, codes };
}"""
