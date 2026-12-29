"""The account in a real browser: the gate (nothing shows before there is an account), a new account, My Computers, a
passkey made and used by Chromium's own WebAuthn stack (a virtual authenticator over DevTools), an authenticator code,
sign out and back, and signing out everywhere from another browser."""
import base64
import hashlib
import hmac
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright
from pixel_session import ACCOUNT_PASSWORD, create_account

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


# A computer of the account, as the desktop app is: it signs in with the token, says which computer it is,
# and shares its screen (a watching room). Kept open in the page.
COMPUTER = """async (token) => {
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
  ws.send(JSON.stringify({ t: 'host', kind: 'screen' }));
  return (await next('hosted')).code;
}"""


def sign_in(page, user, password=ACCOUNT_PASSWORD):
    page.locator("#gateHave").click()
    page.locator("#accountName").fill(user)
    page.locator("#accountPassword").fill(password)
    page.locator("#accountSubmit").click()


def profile(page):
    """The account itself: behind the profile button, not on a tab."""
    if page.locator("#pane-profile").is_hidden():
        page.locator("#profileButton").click()


def sign_out(page):
    profile(page)
    page.locator("#accountLogout").click()
    page.locator("#askOk").click()
    expect(page.locator("#view-gate")).to_be_visible(timeout=10000)
    expect(page.locator("#view-home")).to_be_hidden()


def main():
    http = free_port()
    # (a passkey's site is a host name, never an IP address: the page is opened as localhost)
    url = f"http://localhost:{http}"
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST="127.0.0.1", PORT=str(http), HOST_PASSWORD="", REQUIRE_ACCOUNT="1", DATA_DIR=state)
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
                page = browser.new_context().new_page()
                page.goto(url)
                cdp = page.context.new_cdp_session(page)
                cdp.send("WebAuthn.enable")
                cdp.send("WebAuthn.addVirtualAuthenticator", {"options": {
                    "protocol": "ctap2", "transport": "internal", "hasResidentKey": True,
                    "hasUserVerification": True, "isUserVerified": True, "automaticPresenceSimulation": True}})

                # nothing but the gate before there is an account; the form says what is wrong with it
                expect(page.locator("#view-gate")).to_be_visible(timeout=10000)
                for view in ("#view-home", "#view-host", "#view-viewer"):
                    expect(page.locator(view)).to_be_hidden()
                for (user, first, again), wrong in {
                    ("An", "", ""): "Ez a név így nem jó",
                    ("Tamás", ACCOUNT_PASSWORD, ACCOUNT_PASSWORD): "ékezet és szóköz nélkül",
                    ("anna", "rovid", "rovid"): "legalább 10 karakter",
                    ("anna", ACCOUNT_PASSWORD, "masik-jelszo-2"): "A két jelszó nem egyezik",
                }.items():
                    page.locator("#accountName").fill(user)
                    page.locator("#accountPassword").fill(first)
                    page.locator("#accountAgain").fill(again)
                    page.locator("#accountSubmit").click()
                    expect(page.locator("#accountError")).to_contain_text(wrong)
                expect(page.locator("#view-home")).to_be_hidden()

                # a new account: a name and a password, nothing else
                create_account(page, "anna")
                expect(page.locator("#view-home")).to_be_visible(timeout=10000)
                expect(page.locator("#accountUser")).to_have_text("anna")
                expect(page.locator("#computerEmpty")).to_be_visible()

                # a computer of the account comes online and shares: listed, with a way to watch
                token = page.evaluate("() => JSON.parse(localStorage.getItem('ss-account-token'))")
                code = page.evaluate(COMPUTER, token)
                item = page.locator("#computerList li")
                expect(item).to_contain_text("Irodai gép", timeout=10000)
                expect(item).to_contain_text("Képernyőt oszt meg")
                expect(item.get_by_role("button", name="Nézés: Irodai gép")).to_be_enabled()
                # (only a screen is shared there: why it cannot be controlled, and what helps, is said)
                expect(item.get_by_role("button", name="Irányítás: Irodai gép")).to_be_disabled()
                expect(item).to_contain_text("Az irányításhoz kapcsold be rajta az állandó elérést.")

                # a passkey (the password again), then an authenticator app
                profile(page)
                page.locator(".account-security summary").click()
                page.locator("#securityPassword").fill(ACCOUNT_PASSWORD)
                page.locator("#passkeyAdd").click()
                expect(page.locator("#passkeyList li")).to_have_count(1, timeout=10000)
                page.locator("#totpButton").click()
                expect(page.locator("#totpSetup")).to_be_visible()
                secret = page.locator("#totpSecret").inner_text().replace(" ", "")
                step = int(time.time()) // 30
                page.locator("#securityCode").fill(totp(secret, step))
                page.locator("#totpButton").click()
                expect(page.locator("#totpState")).to_contain_text("Bekapcsolva", timeout=10000)

                # signing out is asked first; then only the gate is left. Back in with the passkey alone (no password, no code)
                page.locator("#accountLogout").click()
                page.locator("#askCancel").click()
                expect(page.locator("#view-home")).to_be_visible()
                sign_out(page)
                page.locator("#accountPasskey").click()
                expect(page.locator("#accountUser")).to_have_text("anna", timeout=10000)

                # signed out; back in with the password and then the code
                sign_out(page)
                sign_in(page, "anna")
                expect(page.locator("#accountCode")).to_be_visible(timeout=10000)
                page.locator("#accountCode").fill(totp(secret, step + 1))
                page.locator("#accountSubmit").click()
                expect(page.locator("#accountUser")).to_have_text("anna", timeout=10000)

                # a reload keeps the sign-in (the token, resumed)
                page.reload()
                expect(page.locator("#accountUser")).to_have_text("anna", timeout=10000)
                expect(page.locator("#computerList li")).to_contain_text("Irodai gép")

                # another browser: the name is taken, a wrong password lets nobody in
                other = browser.new_context().new_page()
                other.goto(url)
                create_account(other, "anna", "valaki-mas-jelszava")
                expect(other.locator("#accountError")).to_contain_text("már foglalt", timeout=10000)
                sign_in(other, "anna", "valaki-mas-jelszava")
                expect(other.locator("#accountError")).to_have_text("Hibás felhasználónév vagy jelszó.", timeout=10000)
                expect(other.locator("#view-home")).to_be_hidden()

                # a lost device: every sign-in of the account ends, wherever it is open
                second = page.context.new_page()
                second.goto(url)
                expect(second.locator("#accountUser")).to_have_text("anna", timeout=10000)
                profile(second)
                second.locator(".account-security summary").click()
                second.locator("#accountLogoutAll").click()
                expect(second.locator("#securityError")).to_have_text("Add meg a jelszavadat.")
                second.locator("#securityPassword").fill(ACCOUNT_PASSWORD)
                second.locator("#accountLogoutAll").click()
                second.locator("#askOk").click()
                for tab in (second, page):
                    expect(tab.locator("#view-gate")).to_be_visible(timeout=10000)
                    expect(tab.locator("#accountError")).to_have_text("A fiókodból mindenhol kijelentkeztél.")
                page.reload()
                expect(page.locator("#gateForm")).to_be_visible(timeout=10000)
                expect(page.locator("#view-home")).to_be_hidden()
                print(f"Chromium {browser.version}: account, My Computers (room {code}), passkey and authenticator code: ok")
                browser.close()
        finally:
            node.terminate()
            node.wait(timeout=10)


if __name__ == "__main__":
    main()
