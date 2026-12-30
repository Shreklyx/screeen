"""Loopback HTTP/WS host and viewers. Synthetic lossless BGRA track in a real browser.

The server wants accounts (REQUIRE_ACCOUNT): the sharer makes one at the gate, the watcher makes another and lands
in the room of the link; a guest watches with a temporary link and no account. Signing out ends the sharing."""
import hashlib
import os
import re
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).resolve().parents[2]
WIDTH, HEIGHT = 257, 129
# Deterministic opaque pixels with differing channels. The canvas readback uses RGBA.
expected = bytes(value for i in range(WIDTH * HEIGHT)
                 for value in (i * 13 % 256, (i // WIDTH * 7) % 256, i % 251, 255))

TRACK = """
navigator.mediaDevices.getDisplayMedia = async () => {
    const w = 257, h = 129, pixels = new Uint8Array(w * h * 4);
    for (let i = 0; i < w*h; ++i) {
      pixels[4*i] = i % 251;
      pixels[4*i+1] = Math.floor(i/w) * 7;
      pixels[4*i+2] = i * 13;
      pixels[4*i+3] = 255;
    }
    const track = new MediaStreamTrackGenerator({kind: 'video'});
    const writer = track.writable.getWriter();
    let t = 0;
    async function feed() {
      const frame = new VideoFrame(pixels, {format:'BGRA',codedWidth:w,codedHeight:h,timestamp:t,
        colorSpace:{primaries:'bt709',transfer:'iec61966-2-1',matrix:'rgb',fullRange:true}});
      try { await writer.write(frame); }
      finally { frame.close(); }
      t += 80000;
      setTimeout(feed, 80);
    }
    feed();
    return new MediaStream([track]);
};
"""


ACCOUNT_PASSWORD = "hosszu-jelszo-1"


def create_account(page, user, password=ACCOUNT_PASSWORD):
    """A new account at the gate: nothing else of the page shows before it."""
    expect(page.locator("#view-gate")).to_be_visible(timeout=10000)
    expect(page.locator("#view-home")).to_be_hidden()
    page.locator("#gateNew").click()
    page.locator("#accountName").fill(user)
    page.locator("#accountPassword").fill(password)
    page.locator("#accountAgain").fill(password)
    page.locator("#accountSubmit").click()


def port(typ):
    with socket.socket(type=typ) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def check_picture(page, who):
    """The picture is there, and every pixel of it is the sharer's."""
    try:
        expect(page.locator("#directCanvas")).to_have_attribute("width", str(WIDTH), timeout=20000)
    except Exception:
        print(who, "status:", page.locator("#overlayText").all_text_contents(), page.locator("#viewerInfo").all_text_contents())
        raise
    result = page.evaluate("""async () => {
        const canvas = document.querySelector('#directCanvas');
        const image = canvas.getContext('2d').getImageData(0,0,canvas.width,canvas.height);
        const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', image.data));
        return {hash:Array.from(hash,x=>x.toString(16).padStart(2,'0')).join(''),
                cipher: viewer.direct.aead, path: viewer.direct.path};
    }""")
    assert result["hash"] == hashlib.sha256(expected).hexdigest(), (who, result)
    assert result["cipher"] in {"chacha20-poly1305", "aes-128-gcm"}, (who, result)
    return result


def main():
    http, udp = port(socket.SOCK_STREAM), port(socket.SOCK_DGRAM)
    url = f"http://127.0.0.1:{http}"
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST="127.0.0.1", PORT=str(http), DIRECT_PORT=str(udp),
                   HOST_PASSWORD="", REQUIRE_ACCOUNT="1", DATA_DIR=state)
        node = subprocess.Popen(["node", "server/server.js"], cwd=ROOT, env=env)
        try:
            for _ in range(100):
                try:
                    with urlopen(url + "/healthz", timeout=1) as response:
                        if response.status == 200:
                            break
                except OSError:
                    time.sleep(0.1)
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get("CHROMIUM") or shutil.which("chromium"))
                # (three people: each in a browser of their own)
                host, viewer, guest = (browser.new_context().new_page() for _ in range(3))
                host.add_init_script(TRACK)
                host.goto(url)
                create_account(host, "anna")
                expect(host.locator("#view-home")).to_be_visible(timeout=10000)
                # the lossless picture (pixel exact): the sharer's choice ("Kép: veszteségmentes RGB")
                host.locator("#tab-share").click()
                host.locator("#shareScreen").click()
                host.locator("#shareFormat").select_option("lossless")
                host.locator("#btnShare").click()
                expect(host.locator("#roomLink")).to_have_value(re.compile(r"http://127\.0\.0\.1:.+#"), timeout=10000)
                # the room's link: the gate first, then straight into the room
                viewer.goto(host.locator("#roomLink").input_value())
                expect(viewer.locator("#gateLead")).to_contain_text("fiókkal nézheted", timeout=10000)
                create_account(viewer, "bela")
                result = check_picture(viewer, "Viewer")
                print(f"Chromium {browser.version} synthetic BGRA host to viewer canvas:", result)

                # a temporary link: no account. The room's own link is not one
                host.locator("#btnInvite").click()
                expect(host.locator("#inviteLink")).to_have_value(re.compile("~"), timeout=10000)
                guest.goto(url)
                expect(guest.locator("#view-gate")).to_be_visible(timeout=10000)
                guest.locator("#guestLink").fill(host.locator("#roomLink").input_value())
                guest.locator("#guestForm button").click()
                expect(guest.locator("#guestError")).to_contain_text("nem ideiglenes meghívó")
                guest.locator("#guestLink").fill(host.locator("#inviteLink").input_value())
                guest.locator("#guestForm button").click()
                check_picture(guest, "Guest")
                assert guest.evaluate("() => localStorage.getItem('ss-account-token')") is None
                expect(host.locator("#viewerList li")).to_have_count(2)
                print("A temporary link: the same picture with no account")

                # an invitation that can be typed: its short code alone – no account, no link –, as it is read out
                host.locator("#inviteShort").check()
                host.locator("#btnInvite").click()
                expect(host.locator("#invitePassValue")).to_have_text(re.compile(r"^[a-z0-9]{5}-[a-z0-9]{5}$"), timeout=10000)
                typed = host.locator("#invitePassValue").inner_text()
                expect(host.locator("#inviteList li", has_text="beírható kóddal is")).to_have_count(1)
                caller = browser.new_context().new_page()
                caller.goto(url)
                for wrong, why in (("k7x2pq", "nem ideiglenes meghívó"), ("", "Írd be a kódot")):
                    caller.locator("#guestLink").fill(wrong)
                    caller.locator("#guestForm button").click()
                    expect(caller.locator("#guestError")).to_contain_text(why)
                caller.locator("#guestLink").fill("aaaaa-aaaaa")  # (the shape is right, no such invitation)
                caller.locator("#guestForm button").click()
                expect(caller.locator("#overlayText")).to_contain_text("Ez az ideiglenes kód nem jó, lejárt, elfogyott vagy visszavonták.", timeout=10000)
                caller.goto(url)
                caller.locator("#guestLink").fill(f" {typed.upper()} ")
                caller.locator("#guestForm button").click()
                check_picture(caller, "Guest with the code")
                assert caller.evaluate("() => localStorage.getItem('ss-account-token')") is None and typed.replace("-", "") in caller.url
                caller.reload()  # (its own place is kept: the code was for one guest)
                check_picture(caller, "Guest with the code, after a reload")
                late = browser.new_context().new_page()
                late.goto(f"{url}/#{typed}")
                expect(late.locator("#overlayText")).to_contain_text("elfogyott", timeout=10000)
                late.context.close()
                caller.context.close()
                print("An invitation's typed code: the same picture with no account and no link, once")

                # signed out in another tab: the sharing ends there too, for everybody
                tab = host.context.new_page()
                tab.goto(url)
                tab.locator("#profileButton").click()
                tab.locator("#accountLogout").click()
                tab.locator("#askOk").click()
                expect(tab.locator("#view-gate")).to_be_visible(timeout=10000)
                expect(host.locator("#view-gate")).to_be_visible(timeout=10000)
                expect(host.locator("#accountError")).to_contain_text("a megosztás véget ért")
                for page in (viewer, guest):
                    expect(page.locator("#overlay")).to_be_visible(timeout=10000)
                print("Signing out ends the sharing:", viewer.locator("#overlayText").inner_text())
                browser.close()
        finally:
            node.terminate()
            node.wait(timeout=10)


if __name__ == "__main__":
    main()
