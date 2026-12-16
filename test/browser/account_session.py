"""The account on the home page in a real browser: a new account, My Computers, a passkey made and used by
Chromium's own WebAuthn stack (a virtual authenticator over DevTools), an authenticator code, sign out and back."""
import base64
import hashlib
import hmac
import os
from pathlib import Path
import secrets
import shutil
import socket
import struct
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).resolve().parents[2]


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def totp(secret, step):
    key = base64.b32decode(secret)
    h = hmac.new(key, struct.pack(">Q", step), hashlib.sha1).digest()
    o = h[19] & 15
    return "%06d" % ((struct.unpack(">I", h[o:o + 4])[0] & 0x7FFFFFFF) % 1000000)


# A computer of the account, as the desktop app will be: it signs in with the token, says which computer it is,
# and shares its screen (a watching room). Kept open in the page.
COMPUTER = """async ([token, password]) => {
  const ws = new WebSocket(location.origin.replace(/^http/, 'ws') + '/ws');
  window.pc = ws;
  const next = (t) => new Promise((resolve) => ws.addEventListener('message', function on(e) {
    const m = JSON.parse(e.data);
    if (m.t === t || m.t === 'error') { ws.removeEventListener('message', on); resolve(m); }
  }));
  await new Promise((r) => ws.addEventListener('open', r, { once: true }));
  ws.send(JSON.stringify({ t: 'account-resume', token }));
  await next('account');
  const key = btoa(String.fromCharCode(...crypto.getRandomValues(new Uint8Array(32))));
  ws.send(JSON.stringify({ t: 'computer', id: key, name: 'Irodai gép', os: 'windows' }));
  await next('account');
  ws.send(JSON.stringify({ t: 'host', password, kind: 'screen' }));
  return (await next('hosted')).code;
}"""


def main():
    http = free_port()
    # (a passkey's site is a host name, never an IP address: the page is opened as localhost)
    url = f"http://localhost:{http}"
    password = secrets.token_hex(16)
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST="127.0.0.1", PORT=str(http), HOST_PASSWORD=password, DATA_DIR=state)
        node = subprocess.Popen(["node", "server/server.js"], cwd=ROOT, env=env)
        try:
            for _ in range(100):
                try:
                    with urlopen(f"http://127.0.0.1:{http}/healthz", timeout=1) as response:
                        if response.status == 200:
                            break
                except OSError:
                    time.sleep(0.1)
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get("CHROMIUM") or shutil.which("chromium"))
                page = browser.new_page()
                page.goto(url)
                cdp = page.context.new_cdp_session(page)
                cdp.send("WebAuthn.enable")
                cdp.send("WebAuthn.addVirtualAuthenticator", {"options": {
                    "protocol": "ctap2", "transport": "internal", "hasResidentKey": True,
                    "hasUserVerification": True, "isUserVerified": True, "automaticPresenceSimulation": True}})

                # a new account (with the server's sharing password)
                page.locator("#accountNew").click()
                page.locator("#accountName").fill("anna")
                page.locator("#accountPassword").fill("hosszu-jelszo-1")
                page.locator("#accountServerPassword").fill(password)
                page.locator("#accountLogin").click()
                expect(page.locator("#accountUser")).to_have_text("anna", timeout=10000)
                expect(page.locator("#computerEmpty")).to_be_visible()

                # a computer of the account comes online and shares: listed, with a way to watch
                token = page.evaluate("() => JSON.parse(localStorage.getItem('ss-account-token'))")
                code = page.evaluate(COMPUTER, [token, password])
                item = page.locator("#computerList li")
                expect(item).to_contain_text("Irodai gép", timeout=10000)
                expect(item).to_contain_text("képernyőt oszt meg")
                expect(item.locator("button", has_text="Megnézem")).to_be_visible()

                # a passkey (the password again), then an authenticator app
                page.locator(".account-security summary").click()
                page.locator("#securityPassword").fill("hosszu-jelszo-1")
                page.locator("#passkeyAdd").click()
                expect(page.locator("#passkeyList li")).to_have_count(1, timeout=10000)
                page.locator("#totpButton").click()
                expect(page.locator("#totpSetup")).to_be_visible()
                secret = page.locator("#totpSecret").inner_text().replace(" ", "")
                step = int(time.time()) // 30
                page.locator("#securityCode").fill(totp(secret, step))
                page.locator("#totpButton").click()
                expect(page.locator("#totpState")).to_contain_text("Bekapcsolva", timeout=10000)

                # signed out; back in with the passkey alone (no password, no code)
                page.locator("#accountLogout").click()
                expect(page.locator("#accountSignedOut")).to_be_visible(timeout=10000)
                page.locator("#accountPasskey").click()
                expect(page.locator("#accountUser")).to_have_text("anna", timeout=10000)

                # signed out; back in with the password and then the code
                page.locator(".account-security").evaluate("d => { d.open = true; }")
                page.locator("#accountLogout").click()
                expect(page.locator("#accountSignedOut")).to_be_visible(timeout=10000)
                page.locator("#accountName").fill("anna")
                page.locator("#accountPassword").fill("hosszu-jelszo-1")
                page.locator("#accountLogin").click()
                expect(page.locator("#accountCode")).to_be_visible(timeout=10000)
                page.locator("#accountCode").fill(totp(secret, step + 1))
                page.locator("#accountLogin").click()
                expect(page.locator("#accountUser")).to_have_text("anna", timeout=10000)

                # a reload keeps the sign-in (the token, resumed)
                page.reload()
                expect(page.locator("#accountUser")).to_have_text("anna", timeout=10000)
                expect(page.locator("#computerList li")).to_contain_text("Irodai gép")
                print(f"Chromium {browser.version}: account, My Computers (room {code}), passkey and authenticator code: ok")
                browser.close()
        finally:
            node.terminate()
            node.wait(timeout=10)


if __name__ == "__main__":
    main()
