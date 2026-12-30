"""Sharing from the browser, more tabs and viewers at once (real Chromium, the real server).

- A shares; in tab B the screen picker is left with Cancel: A's sharing goes on untouched, and B can then watch in
  that same tab.
- A permanent room: a pause leaves the viewers in, they see it go on. Everyone sent out: they go, and see no more of
  it by themselves – neither the page that was open, nor one whose line was broken just then, nor a reload. Ending the
  sharing (the room's code stays) sends them out too.

Usage: python test/browser/sharing_session.py [--part tabs|viewers]
(when none is named: both at the same time, each with its own server and browser. A part is over in less than half a
minute: macOS 27 closes an app that has shown no window for that long, and a headless browser is one.)"""
import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright

from pixel_session import ROOT, TRACK, check_picture, create_account, port

CANCEL = """() => { navigator.mediaDevices.getDisplayMedia = async () => { throw new DOMException('Permission denied', 'NotAllowedError'); }; }"""
# the page's own sockets, so that its line can be broken – and stay so until it is let through again
SOCKETS = """
(() => {
  const Real = window.WebSocket;
  window.lines = { blocked: false, all: [] };
  window.WebSocket = class extends Real {
    constructor(url, protocols) {
      super(url, protocols);
      window.lines.all.push(this);
      if (window.lines.blocked) this.close(); // (before it opened: as if nothing answered)
    }
  };
})();
"""


def frames(page):
    return page.evaluate("() => viewer.direct ? (viewer.direct.decoded || 0) : -1")


def goes_on(page, who):
    """New pictures keep coming."""
    before = frames(page)
    for _ in range(50):
        if frames(page) > before + 3:
            return
        time.sleep(0.1)
    raise AssertionError(f"{who}: the picture stopped ({before} -> {frames(page)}), {page.locator('#overlayText').all_text_contents()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--part", choices=["tabs", "viewers"])
    args = parser.parse_args()
    if not args.part:
        parts = [subprocess.Popen([sys.executable, __file__, "--part", p]) for p in ("tabs", "viewers")]
        sys.exit(max([p.wait() for p in parts]))
    http, udp = port(socket.SOCK_STREAM), port(socket.SOCK_DGRAM)
    url = f"http://127.0.0.1:{http}"
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST="127.0.0.1", PORT=str(http), DIRECT_PORT=str(udp),
                   HOST_PASSWORD="", REQUIRE_ACCOUNT="1", DATA_DIR=state)
        server = [os.environ["SCREEEN_SERVER_BINARY"]] if os.environ.get("SCREEEN_SERVER_BINARY") else ["node", "server/server.js"]
        node = subprocess.Popen(server, cwd=ROOT, env=env)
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
                mine, theirs, third = (browser.new_context() for _ in range(3))
                a = mine.new_page()
                a.add_init_script(TRACK)
                a.goto(url)
                create_account(a, "anna")
                expect(a.locator("#view-home")).to_be_visible(timeout=10000)
                a.locator("#tab-share").click()
                a.locator("#shareScreen").click()
                a.locator("#shareFormat").select_option("lossless")
                a.locator("#permanentRoom").check()
                a.locator("#btnShare").click()
                expect(a.locator("#roomLink")).to_have_value(re.compile(r"#[a-z0-9]{6}\."), timeout=10000)
                link = a.locator("#roomLink").input_value()
                code = a.locator("#roomCode").inner_text()

                viewer = theirs.new_page()
                viewer.goto(link)
                create_account(viewer, "bela")
                check_picture(viewer, "Viewer")

                if args.part == "tabs":
                    # tab B of the same browser: the picker is left – nothing happens to A
                    b = mine.new_page()
                    b.goto(url)
                    expect(b.locator("#view-home")).to_be_visible(timeout=10000)
                    b.evaluate(CANCEL)
                    b.locator("#tab-share").click()
                    b.locator("#shareScreen").click()
                    b.locator("#btnShare").click()
                    time.sleep(1)
                    assert a.evaluate("() => isLive() && host.code === %r" % code), "A's sharing was touched"
                    expect(a.locator("#liveBadge")).to_have_text("ÉLŐ")
                    goes_on(viewer, "the viewer while tab B's picker was left")
                    expect(b.locator("#view-home")).to_be_visible()
                    assert b.evaluate("() => host.code === null && host.signal === null"), "tab B still holds something of the room"
                    # and B watches in that same tab
                    b.locator("#tab-rooms").click()
                    b.locator("#joinCode").fill(link)
                    b.locator("#joinForm button[type=submit]").click()
                    check_picture(b, "Tab B")
                    goes_on(b, "tab B")
                    expect(a.locator("#viewerList li")).to_have_count(2)
                    b.close()
                    print("ok - a picker left with Cancel in tab B: tab A shares on, and B can watch in the same tab")
                else:
                    # a pause: the viewers stay in
                    a.locator("#btnStop").click()
                    expect(viewer.locator("#overlayText")).to_contain_text("szünetel", timeout=10000)
                    expect(a.locator("#viewerList li")).to_have_count(1)
                    a.locator("#btnResume").click()
                    expect(viewer.locator("#overlay")).to_be_hidden(timeout=10000)
                    goes_on(viewer, "the viewer after a pause")
                    print("ok - paused and resumed: the viewer stayed in, and sees it go on")

                    # everyone out – a second viewer's line is broken just then
                    offline = third.new_page()
                    offline.add_init_script(SOCKETS)
                    offline.goto(link)
                    create_account(offline, "cili")
                    check_picture(offline, "Second viewer")
                    offline.evaluate("() => { lines.blocked = true; for (const s of lines.all) s.close(); }")
                    expect(a.locator("#viewerList li")).to_have_count(1, timeout=10000)
                    a.locator("#btnDismiss").click()
                    a.locator("#askOk").click()
                    expect(viewer.locator("#overlayText")).to_contain_text("minden nézőt kiléptetett", timeout=10000)
                    expect(a.locator("#noViewers")).to_be_visible(timeout=10000)
                    offline.evaluate("() => { lines.blocked = false; }")
                    expect(offline.locator("#overlayText")).to_contain_text("minden nézőt kiléptetett", timeout=20000)
                    a.locator("#btnStop").click()
                    a.locator("#btnResume").click()
                    time.sleep(1.5)
                    for page, who in ((viewer, "the viewer"), (offline, "the viewer with the broken line")):
                        assert frames(page) == -1, f"{who} sees the next sharing by itself"
                        assert "#" not in page.url, f"{who}: the room is still in the address ({page.url.split('#')[0]}#…)"
                    expect(a.locator("#noViewers")).to_be_visible()
                    viewer.reload()
                    expect(viewer.locator("#view-home")).to_be_visible(timeout=10000)
                    expect(a.locator("#noViewers")).to_be_visible()
                    print("ok - everyone sent out: nobody sees the next sharing by itself (open page, broken line, reload)")

                    # opened again by its user: welcome; the sharing ended: out, the code stays
                    viewer.goto(link)
                    check_picture(viewer, "The viewer again")
                    a.locator("#btnClose").click()
                    a.locator("#askOk").click()
                    expect(viewer.locator("#overlayText")).to_contain_text("befejezte a megosztást", timeout=10000)
                    expect(a.locator("#view-home")).to_be_visible(timeout=10000)
                    a.locator("#shareScreen").click()  # (the tab is kept, and starts from the choices again)
                    a.locator("#btnShare").click()
                    expect(a.locator("#roomCode")).to_have_text(code, timeout=10000)
                    time.sleep(1.5)
                    assert frames(viewer) == -1, "the old viewer sees the next sharing by itself"
                    expect(a.locator("#noViewers")).to_be_visible()
                    print("ok - the sharing ended: the permanent room keeps its code, its old viewer does not come back by itself")
                browser.close()
        finally:
            node.terminate()
            node.wait(timeout=10)


if __name__ == "__main__":
    main()
