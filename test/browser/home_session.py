#!/usr/bin/env python3
"""Home in Chromium against the real server: the three tabs (Gépek, Szobák, Megosztás) and the profile. A computer's two
buttons – what can be done, and why the rest cannot –, a room by its code and by its link (never cut), sharing step by
step (what a browser cannot do is said), the keyboard, and a phone's width.

    python3 test/browser/home_session.py [--shots DIR]"""
import argparse
import json
import os
import shutil
import subprocess
import tempfile
import time
from pathlib import Path
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright

from account_session import free_port
from pixel_session import ACCOUNT_PASSWORD, create_account

ROOT = Path(__file__).resolve().parents[2]

# The account's computers, played by this page's own connections: each a device key of its own, on the lines it is told
COMPUTER = """async ({ token, name, os, share }) => {
  const id = btoa(String.fromCharCode(...crypto.getRandomValues(new Uint8Array(32))));
  const codes = [];
  for (const kind of share.length ? share : [null]) {
    const ws = new WebSocket(location.origin.replace('http', 'ws') + '/ws');
    (window.pcs ||= []).push(ws);
    const next = (t) => new Promise((resolve) => ws.addEventListener('message', function on(e) {
      const m = JSON.parse(e.data);
      if (m.t === t || m.t === 'error') { ws.removeEventListener('message', on); resolve(m); }
    }));
    await new Promise((r) => ws.addEventListener('open', r, { once: true }));
    ws.send(JSON.stringify({ t: 'account-resume', token }));
    await next('account');
    ws.send(JSON.stringify({ t: 'computer', id, name, os }));
    await next('account');
    if (kind) { ws.send(JSON.stringify({ t: 'host', kind })); codes.push((await next('hosted')).code); }
  }
  return codes;
}"""
# What opening a room was asked for (the room itself is not played here: pixel_session.py, control_native.py)
OPENED = """() => {
  window.opened = [];
  startViewing = async (code, key, invite, computer, control) => {
    window.opened.push({ code, key: key ? btoa(String.fromCharCode(...key)).length : 0, invite: invite || null, computer: computer || '', control: Boolean(control) });
  };
}"""


def ok(what):
    print("ok -", what, flush=True)


def in_a_row(page):
    """The three tabs beside each other, as wide as each other."""
    boxes = [page.get_by_role("tab").nth(i).bounding_box() for i in range(3)]
    assert len({round(b["y"]) for b in boxes}) == 1 and len({round(b["width"]) for b in boxes}) == 1, boxes
    assert boxes[0]["x"] < boxes[1]["x"] < boxes[2]["x"], boxes


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--shots", type=Path)
    args = parser.parse_args()
    http = free_port()
    url = f"http://localhost:{http}"

    def shot(page, name):
        if args.shots:
            args.shots.mkdir(parents=True, exist_ok=True)
            page.wait_for_timeout(900)  # (what comes in has settled)
            page.screenshot(path=str(args.shots / f"{name}.png"), full_page=True)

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
                context = browser.new_context(viewport={"width": 1180, "height": 820})
                page = context.new_page()
                problems = []
                page.on("pageerror", lambda e: problems.append(str(e)))
                page.goto(url)
                shot(page, "0-kapu")
                create_account(page, "anna")

                # signed in: the computers, and exactly three tabs, in this order
                expect(page.locator("#pane-computers")).to_be_visible(timeout=10000)
                tabs = page.get_by_role("tab")
                expect(tabs).to_have_text(["Gépek", "Szobák", "Megosztás"])
                expect(tabs.nth(0)).to_have_attribute("aria-selected", "true")
                in_a_row(page)
                for pane in ("#pane-rooms", "#pane-share", "#pane-profile"):
                    expect(page.locator(pane)).to_be_hidden()
                expect(page.locator("#computerEmpty")).to_contain_text("lépsz ugyanebbe a fiókba")
                ok("signed in: Gépek is open; three tabs, in order; the account and its settings are not on them")

                token = page.evaluate("() => JSON.parse(localStorage.getItem('ss-account-token'))")
                helper = context.new_page()  # (the other computers' connections live in a page of their own)
                helper.goto(url)
                pc = lambda name, system, *share: helper.evaluate(COMPUTER, {"token": token, "name": name, "os": system, "share": list(share)})
                gamer = pc("Gamer PC", "windows", "remote", "screen")
                office = pc("Irodai gép", "windows")
                mac = pc("MacBook", "mac", "screen")
                pc("Régi gép", "windows")
                helper.evaluate("() => window.pcs.pop().close()")
                assert office == [] and len(gamer) == 2 and len(mac) == 1
                row = lambda name: page.locator("#computerList li", has_text=name)
                button = lambda what, name: page.locator("#computerList").get_by_role("button", name=f"{what}: {name}")
                expect(page.locator("#computerList li")).to_have_count(4, timeout=10000)
                expect(row("Régi gép")).to_contain_text("Offline", timeout=10000)
                page.evaluate(OPENED)

                # one row a computer, whatever it shares; its two buttons, and why one of them does nothing now
                for name, system, state_text, watch, control, help_text in (
                        ("Gamer PC", "Windows", "Elérhető", True, True, ""),
                        ("Irodai gép", "Windows", "Online", False, False, "Kapcsold be rajta az állandó elérést, vagy indíts rajta megosztást."),
                        ("MacBook", "Mac", "Képernyőt oszt meg", True, False, "Az irányításhoz kapcsold be rajta az állandó elérést."),
                        ("Régi gép", "Windows", "Offline", False, False, "Kapcsold be a gépet, és indítsd el rajta a Zeylut.")):
                    expect(row(name)).to_have_count(1)
                    expect(row(name)).to_contain_text(f"{system} · {state_text}")
                    expect(button("Nézés", name)).to_be_enabled(enabled=watch)
                    expect(button("Irányítás", name)).to_be_enabled(enabled=control)
                    if help_text:
                        expect(row(name)).to_contain_text(help_text)
                    else:
                        expect(row(name).locator(".computer-help")).to_have_count(0)
                button("Nézés", "Gamer PC").click()
                button("Irányítás", "Gamer PC").click()
                button("Nézés", "MacBook").click()
                assert page.evaluate("() => window.opened") == [
                    {"code": gamer[0], "key": 0, "invite": None, "computer": "Gamer PC", "control": False},
                    {"code": gamer[0], "key": 0, "invite": None, "computer": "Gamer PC", "control": True},
                    {"code": mac[0], "key": 0, "invite": None, "computer": "MacBook", "control": False}], page.evaluate("() => window.opened")
                ok("one row a computer: Nézés asks for no control, Irányítás does; what cannot be done says why, and what helps")

                # taking a computer out is in its details, and is asked first
                expect(page.locator("#computerList").get_by_role("button", name="Eltávolítás a fiókból")).to_have_count(0)
                button("Részletek", "Régi gép").click()
                expect(button("Részletek", "Régi gép")).to_have_attribute("aria-expanded", "true")
                shot(page, "1-gepek")
                row("Régi gép").get_by_role("button", name="Eltávolítás a fiókból").click()
                page.locator("#askOk").click()
                expect(page.locator("#computerList li")).to_have_count(3, timeout=10000)
                ok("the other things are in the computer's details; taking it out is asked first")

                # no room code, no sharing form, no installer beside the computers
                for other in ("#joinCode", "#btnShare", "#downloads", "#accountLogout"):
                    expect(page.locator(other)).to_be_hidden()

                # the rooms: the code field, and what the account's computers share – not a computer's own background line
                page.keyboard.press("Tab")
                tabs.nth(0).focus()
                page.keyboard.press("ArrowRight")
                expect(tabs.nth(1)).to_be_focused()
                expect(tabs.nth(1)).to_have_attribute("aria-selected", "true")
                expect(page.locator("#pane-rooms")).to_be_visible()
                rooms = page.locator("#roomList li")
                expect(rooms).to_have_count(2)
                expect(rooms.filter(has_text=gamer[1])).to_contain_text("Gamer PC")
                expect(rooms.filter(has_text=mac[0])).to_contain_text("MacBook")
                expect(rooms.filter(has_text=gamer[0])).to_have_count(0)
                shot(page, "2-szobak")

                field, enter = page.get_by_label("Szobakód vagy meghívólink"), page.locator("#joinForm").get_by_role("button", name="Belépés")
                enter.click()
                expect(page.locator("#joinError")).to_have_text("Írd be a szobakódot, vagy illeszd be a linket.")
                field.fill("ab")
                expect(page.locator("#joinError")).to_be_hidden()
                enter.click()
                expect(page.locator("#joinError")).to_contain_text("túl rövid")
                page.evaluate("() => { window.opened = []; }")
                key, invite = "a" * 26, "Meghivo_1234567890-abc"  # (their real lengths: 16 bytes in base32, 22 letters)
                for typed in ("K7X2PQ", "k7x2pq9w4m2d", f"https://pelda.hu/#k7x2pq.{key}", f"https://pelda.hu/#k7x2pq9w.{key}~{invite}"):
                    field.fill(typed)
                    enter.click()
                print("opened:", json.dumps(page.evaluate("() => window.opened")), flush=True)
                got = [(o["code"], bool(o["key"]), o["invite"]) for o in page.evaluate("() => window.opened")]
                assert got == [("k7x2pq", False, None), ("k7x2pq9w4m2d", False, None), ("k7x2pq", True, None),
                               ("k7x2pq9w", True, invite)], got
                ok("a room by its code, a longer code whole, a link with its key, an invitation – each as it was given")

                # sharing: first only what for
                page.locator("#tab-share").click()
                choices = page.locator("#shareChoices .choice")
                expect(choices.locator("strong")).to_have_text(["Képernyőmegosztás", "Távoli asztal", "Játék"])
                for text in ("Te használod a gépet, a többiek nézik.", "Az engedélyezett eszközről használhatod ezt a gépet.", "Válaszd ki, ki játszik."):
                    expect(page.locator("#shareChoices")).to_contain_text(text)
                expect(page.locator("#btnShare")).to_be_hidden()
                shot(page, "3-megosztas")
                page.locator("#shareGame").click()
                games = page.locator("#shareGames .choice")
                expect(games.locator("strong")).to_have_text(["Távoli játék", "Helyi játék – csak nézés"])
                expect(games.nth(1)).to_contain_text("az egeret és a kontrollert nem vehetik át")
                shot(page, "4-jatek")
                games.nth(0).click()
                expect(page.locator("#shareNeedsApp")).to_contain_text("Böngészőből nem megy")
                page.locator("#shareBack").click()
                expect(page.locator("#shareGames")).to_be_visible()
                games.nth(1).click()
                expect(page.locator("#shareTitle")).to_have_text("Helyi játék – csak nézés")
                expect(page.locator("#btnShare")).to_have_text("Indítás")
                page.locator("#shareBack").click()
                page.locator("#shareBack").click()
                page.locator("#shareRemote").click()
                expect(page.locator("#shareNeedsApp")).to_contain_text("kapcsold be az állandó elérést")
                expect(page.locator("#shareSetup")).to_be_hidden()
                page.locator("#shareBack").click()
                page.locator("#shareScreen").click()
                shot(page, "5-inditas")
                page.locator("#shareFormat").select_option("lossless")  # (this Chromium may have no H.265 encoder)
                expect(page.locator("#btnShare")).to_be_enabled()
                ok("sharing: three choices, a game's two; what a browser cannot do is said; the picture and Indítás only then")

                # the profile: the account, its security, the apps – and back
                page.locator("#profileButton").click()
                expect(page.locator("#accountUser")).to_have_text("anna")
                expect(page.locator("#accountLogout")).to_be_visible()
                expect(page.locator("#downloads")).to_be_visible()
                for pane in ("#pane-computers", "#pane-rooms", "#pane-share"):
                    expect(page.locator(pane)).to_be_hidden()
                shot(page, "6-profil")
                page.locator("#profileButton").click()
                expect(page.locator("#pane-computers")).to_be_visible()

                # a reload keeps the tab; signing in again starts at the computers
                page.locator("#tab-rooms").click()
                page.reload()
                expect(page.locator("#pane-rooms")).to_be_visible(timeout=10000)
                expect(page.locator("#joinCode")).to_have_value(f"https://pelda.hu/#k7x2pq9w.{key}~{invite}")
                ok("the profile has the account and the apps; a reload keeps the tab and what was typed")

                # a phone: nothing sticks out, the two buttons are big enough for a finger
                phone = browser.new_context(viewport={"width": 390, "height": 844}, has_touch=True, is_mobile=True, device_scale_factor=2)
                phone.add_init_script(f"localStorage.setItem('ss-account-token', {json.dumps(json.dumps(token))});")
                small = phone.new_page()
                small.goto(url)
                expect(small.locator("#computerList li")).to_have_count(3, timeout=10000)
                for tab, name in (("#tab-computers", "7-telefon-gepek"), ("#tab-rooms", "8-telefon-szobak"), ("#tab-share", "9-telefon-megosztas"), ("#profileButton", "10-telefon-profil")):
                    small.locator(tab).click()
                    small.wait_for_timeout(300)
                    wide = small.evaluate("() => document.documentElement.scrollWidth")
                    assert wide <= 390, f"{tab}: {wide} px wide"
                    shot(small, name)
                small.locator("#tab-computers").click()
                small.wait_for_timeout(900)
                in_a_row(small)
                for what in ("Nézés", "Irányítás"):
                    box = small.locator("#computerList").get_by_role("button", name=f"{what}: Gamer PC").bounding_box()
                    assert box["height"] >= 44 and box["width"] >= 90, (what, box)
                ok("a phone's width: nothing sticks out, the buttons are big enough for a finger")

                # signed out: whoever comes next starts at the computers
                page.locator("#profileButton").click()
                page.locator("#accountLogout").click()
                page.locator("#askOk").click()
                expect(page.locator("#view-gate")).to_be_visible(timeout=10000)
                page.locator("#gateHave").click()
                page.locator("#accountName").fill("anna")
                page.locator("#accountPassword").fill(ACCOUNT_PASSWORD)
                page.locator("#accountSubmit").click()
                expect(page.locator("#pane-computers")).to_be_visible(timeout=10000)
                ok("signing in opens Gépek, whatever tab was open before")
                assert not problems, problems
                browser.close()
        finally:
            node.terminate()
            node.wait(timeout=10)


if __name__ == "__main__":
    main()
