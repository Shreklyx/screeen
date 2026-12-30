#!/usr/bin/env python3
"""Home in Chromium against the real server: the three tabs (Gépek, Szobák, Megosztás) and the profile. A new device waits
for its owner's yes; a computer's two buttons – what can be done, and why the rest cannot, as it changes –, the rooms and
giving a permanent one up, a room by its code and by its link (never cut), sharing step by step (what a browser cannot do
is said), the keyboard, and a phone's width.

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

from account_session import free_port, sign_in
from own_computer import PLAY
from pixel_session import ACCOUNT_PASSWORD, create_account

ROOT = Path(__file__).resolve().parents[2]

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

                notice = page.locator("#deviceNotice")
                expect(notice).to_be_hidden()  # (made here: this browser is the account's first approved device)
                helper = context.new_page()  # (the other computers' connections live in a page of their own)
                helper.goto(url)
                page.bring_to_front()  # (a page behind another draws too seldom for its buttons to be pressed)
                always = {"always": True, "own": True}

                def pc(name, system, *share, state=None, old=False):
                    return helper.evaluate(PLAY, {"user": "anna", "password": ACCOUNT_PASSWORD, "name": name, "os": system, "share": list(share), "state": state, "old": old})["codes"]

                def tell(name, **state):
                    helper.evaluate("([name, state]) => window.computers[name].tell(state)", [name, {**always, **state}])

                row = lambda name: page.locator("#computerList li", has_text=name)
                device = lambda name: page.locator("#deviceList li", has_text=name)
                button = lambda what, name: page.locator("#computerList").get_by_role("button", name=f"{what}: {name}")

                def shows(name, state_text, watch, control, help_text=""):
                    expect(row(name)).to_have_count(1)
                    expect(row(name)).to_contain_text(state_text, timeout=10000)
                    expect(button("Nézés", name)).to_be_enabled(enabled=watch)
                    expect(button("Irányítás", name)).to_be_enabled(enabled=control)
                    if help_text:
                        expect(row(name).locator(".computer-help")).to_contain_text(help_text)
                    else:
                        expect(row(name).locator(".computer-help")).to_have_count(0)

                # a new computer signs in with the password alone: it waits for a yes, and nothing opens there until then
                gamer = pc("Gamer PC", "windows", "remote", "screen", state=always)
                shows("Gamer PC", "Windows · Engedélyre vár", True, False, "Hagyd jóvá ezt a gépet")
                expect(notice).to_contain_text("Új eszköz lépett be a fiókodba, és jóváhagyásra vár: Gamer PC. Ha nem te vagy az")
                shot(page, "1-uj-eszkoz")
                notice.get_by_role("button", name="Engedélyezés").click()
                expect(page.locator("#askTitle")).to_have_text("Engedélyezed: Gamer PC?")
                page.locator("#askInput").fill("nem-ez-a-jelszo")
                page.locator("#askOk").click()
                expect(page.locator("#askText")).to_have_text("Hibás jelszó. Próbáld újra.", timeout=10000)
                shows("Gamer PC", "Windows · Engedélyre vár", True, False, "Hagyd jóvá ezt a gépet")
                page.locator("#askInput").fill(ACCOUNT_PASSWORD)
                page.locator("#askOk").click()
                expect(notice).to_be_hidden(timeout=10000)
                shows("Gamer PC", "Windows · Elérhető", True, True)
                ok("a new device waits for its owner's yes – with the password, a wrong one gives nothing; then one click opens it")

                # more of them: approved in the profile, one by one; one taken off is signed out at once
                office = pc("Irodai gép", "windows")
                mac = pc("MacBook", "mac", "screen")
                old = pc("Régi gép", "windows", "remote", old=True)  # (its app is from before the devices)
                pc("Idegen gép", "linux", "remote", state=always)
                assert office == [] and len(gamer) == 2 and len(mac) == 1 and len(old) == 1
                expect(page.locator("#computerList li")).to_have_count(5, timeout=10000)
                expect(notice).to_contain_text("3 új eszköz lépett be a fiókodba, és jóváhagyásra vár:")
                notice.get_by_role("button", name="Eszközök").click()
                expect(page.locator("#pane-profile")).to_be_visible()
                expect(page.locator("#deviceList li")).to_have_count(5)
                expect(page.locator("#deviceList li").first).to_contain_text("Ez az eszköz · Jóváhagyva")
                shot(page, "2-eszkozok")
                for name in ("Irodai gép", "MacBook"):
                    device(name).get_by_role("button", name="Engedélyezés").click()
                    page.locator("#askInput").fill(ACCOUNT_PASSWORD)
                    page.locator("#askOk").click()
                    expect(device(name)).to_contain_text("· Jóváhagyva", timeout=10000)
                    expect(device(name).get_by_role("button", name="Engedélyezés")).to_have_count(0)
                device("Idegen gép").get_by_role("button", name="Eltávolítás").click()
                expect(page.locator("#askText")).to_contain_text("Azonnal kijelentkezik")
                page.locator("#askInput").fill(ACCOUNT_PASSWORD)
                page.locator("#askOk").click()
                expect(page.locator("#deviceList li")).to_have_count(4, timeout=10000)
                expect(notice).to_be_hidden()
                page.locator("#tab-computers").click()
                expect(page.locator("#computerList li")).to_have_count(4)
                page.evaluate(OPENED)
                ok("several new devices: each approved or taken off in the profile; one taken off is out of the account at once")

                # one row a computer, whatever it shares; its two buttons, and why one of them does nothing now
                shows("Gamer PC", "Windows · Elérhető", True, True)
                shows("Irodai gép", "Windows · Online", False, False, "Kapcsold be rajta az állandó elérést, vagy indíts rajta megosztást.")
                shows("MacBook", "Mac · Képernyőt oszt meg", True, False, "Az irányításhoz kapcsold be rajta az állandó elérést.")
                shows("Régi gép", "Windows · Elérhető", True, True, "Frissítsd rajta a Zeylut")
                button("Nézés", "Gamer PC").click()
                button("Irányítás", "Gamer PC").click()
                button("Nézés", "MacBook").click()
                assert page.evaluate("() => window.opened") == [
                    {"code": gamer[0], "key": 0, "invite": None, "computer": "Gamer PC", "control": False},
                    {"code": gamer[0], "key": 0, "invite": None, "computer": "Gamer PC", "control": True},
                    {"code": mac[0], "key": 0, "invite": None, "computer": "MacBook", "control": False}], page.evaluate("() => window.opened")
                ok("one row a computer: Nézés asks for no control, Irányítás does; what cannot be done says why, and what helps")

                # what a computer says of itself shows as it changes, without a reload
                for state, text, control, help_text in (
                        ({"locked": True}, "Zárolva", False, "A képernyője zárolva van."),
                        ({"busy": "Anna telefonja"}, "Foglalt – Anna telefonja irányítja", True, "átveszed tőle"),
                        ({"needs": "input"}, "Csak nézhető", False, "nem tud bemenetet fogadni"),
                        ({"own": False}, "Elérhető", True, "Csak párosított eszközt enged be."),
                        ({}, "Elérhető", True, "")):
                    tell("Gamer PC", **state)
                    shows("Gamer PC", f"Windows · {text}", True, control, help_text)
                tell("Gamer PC", needs="capture")
                shows("Gamer PC", "Windows · Engedélyre vár", False, False, "Engedélyezd rajta a képernyő felvételét.")
                tell("Gamer PC", busy="MacBook")
                helper.evaluate("() => window.computers['Régi gép'].close()")
                shows("Régi gép", "Windows · Offline", False, False, "Kapcsold be a gépet, és indítsd el rajta a Zeylut.")
                ok("locked, in use, waiting for a permission, off: the row says it as it happens")

                # taking a computer out is in its details, and is asked first
                expect(page.locator("#computerList").get_by_role("button", name="Eltávolítás a fiókból")).to_have_count(0)
                button("Részletek", "Régi gép").click()
                expect(button("Részletek", "Régi gép")).to_have_attribute("aria-expanded", "true")
                shot(page, "3-gepek")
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
                # … and a permanent one, whether somebody shares in it now or not; giving it up is asked first
                kept = helper.evaluate("""async () => {
                  const ws = window.computers['Irodai gép'].sockets[0];
                  const ask = (msg, t) => new Promise((resolve) => {
                    ws.addEventListener('message', function on(e) { const m = JSON.parse(e.data); if (m.t === t) { ws.removeEventListener('message', on); resolve(m); } });
                    ws.send(JSON.stringify(msg));
                  });
                  const { code } = await ask({ t: 'host', kind: 'screen', permanent: true }, 'hosted');
                  return code;
                }""")
                expect(rooms.filter(has_text=kept)).to_contain_text("Irodai gép", timeout=10000)
                expect(rooms.filter(has_text=kept)).to_contain_text("Állandó szoba · szünetel")
                helper.evaluate("() => window.computers['Irodai gép'].close()")
                expect(rooms.filter(has_text=kept)).to_contain_text("Most nincs adás", timeout=10000)
                shot(page, "4-szobak")
                rooms.filter(has_text=kept).get_by_role("button", name="Részletek").click()
                rooms.filter(has_text=kept).get_by_role("button", name="Állandó szoba törlése…").click()
                expect(page.locator("#askText")).to_contain_text(f"A(z) {kept} kód és a szoba minden meghívója megszűnik.")
                page.locator("#askOk").click()
                expect(rooms).to_have_count(2, timeout=10000)
                ok("the rooms: what the computers share, no background line, a permanent one until it is given up")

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
                shot(page, "5-megosztas")
                page.locator("#shareGame").click()
                games = page.locator("#shareGames .choice")
                expect(games.locator("strong")).to_have_text(["Távoli játék", "Helyi játék – csak nézés"])
                expect(games.nth(1)).to_contain_text("az egeret és a kontrollert nem vehetik át")
                shot(page, "6-jatek")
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
                shot(page, "7-inditas")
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
                shot(page, "8-profil")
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
                small = phone.new_page()
                small.on("pageerror", lambda e: problems.append(str(e)))
                small.goto(url)
                expect(small.locator("#view-gate")).to_be_visible(timeout=10000)
                sign_in(small, "anna")
                expect(small.locator("#computerList li")).to_have_count(3, timeout=10000)
                # … signed in with the password alone, it waits too: it watches what is shared, and controls nothing
                expect(small.locator("#deviceNotice")).to_contain_text("Ez az eszköz még jóváhagyásra vár")
                expect(small.locator("#computerList").get_by_role("button", name="Irányítás: Gamer PC")).to_be_disabled()
                expect(small.locator("#computerList li", has_text="Gamer PC")).to_contain_text("Engedélyezd egy már jóváhagyott eszközödön")
                for tab, name in (("#tab-computers", "9-telefon-gepek"), ("#tab-rooms", "10-telefon-szobak"), ("#tab-share", "11-telefon-megosztas"), ("#profileButton", "12-telefon-profil")):
                    small.locator(tab).click()
                    small.wait_for_timeout(300)
                    wide = small.evaluate("() => document.documentElement.scrollWidth")
                    assert wide <= 390, f"{tab}: {wide} px wide"
                    shot(small, name)
                small.locator("#tab-computers").click()
                small.wait_for_timeout(900)
                # (approved on the other browser: the buttons work here at once)
                page.bring_to_front()
                page.locator("#deviceNotice").get_by_role("button", name="Engedélyezés").click()
                page.locator("#askInput").fill(ACCOUNT_PASSWORD)
                page.locator("#askOk").click()
                expect(small.locator("#deviceNotice")).to_be_hidden(timeout=10000)
                expect(small.locator("#computerList").get_by_role("button", name="Irányítás: Gamer PC")).to_be_enabled()
                in_a_row(small)
                for what in ("Nézés", "Irányítás"):
                    box = small.locator("#computerList").get_by_role("button", name=f"{what}: Gamer PC").bounding_box()
                    assert box["height"] >= 44 and box["width"] >= 90, (what, box)
                ok("a phone's width: nothing sticks out, the buttons are big enough for a finger; it waits for a yes too")

                # taken off the account: it is out at once, and the gate says why
                page.locator("#profileButton").click()
                page.locator("#deviceList li", has_text="Android").or_(page.locator("#deviceList li").nth(1)).first.get_by_role("button", name="Eltávolítás").click()
                page.locator("#askInput").fill(ACCOUNT_PASSWORD)
                page.locator("#askOk").click()
                expect(small.locator("#view-gate")).to_be_visible(timeout=10000)
                expect(small.locator("#view-gate")).to_contain_text("Ezt az eszközt eltávolították a fiókodból.")
                ok("a device taken off the account is signed out at once, and is told why")

                # signed out: whoever comes next starts at the computers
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
