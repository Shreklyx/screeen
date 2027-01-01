"""„Indítás és BIOS” of an account's computer in a browser, against the real native engine (ss-cli).

What the computer is, is made up (ss-cli --machine): nothing is started again here, nothing of this one is looked up, and what
would wake a computer is not sent but written down. Its program is killed and started again, as a restart does it.

 - home: under "Gépek" → "…" → „Indítás és BIOS…”: what it can do comes without its picture; the look-up again; into its
   firmware's menu only with the owner's yes that somebody is there, once; back locked, then its desktop – opened from there
 - picture: from the window that shows it: the keys stay here while the box is open; a restart, and the same window has the
   picture again by itself, with nothing pressed and nothing asked twice
 - wake: while it is off the last look is there with its time; woken through another computer of the account
 - phone: the same on a small touch screen, and a device that is not approved yet gets nothing until it is

Usage: python test/browser/start_native.py /absolute/path/to/ss-cli [--shots DIR] [--part home|picture|wake|phone]
(when none is named: all at the same time, each with its own server, computers and browser; each is over in half a minute –
see phone_session.py)
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright
from control_native import sign_in, wait_line
from own_native import approve
from phone_session import until
from pixel_session import ACCOUNT_PASSWORD, ROOT, create_account, port

PARTS = ('home', 'picture', 'wake', 'phone')
NAME, OTHER = 'Nappali PC', 'Irodai gép'
MACHINE = {
    'maker': 'GYÁRTÓ', 'model': 'Gép 1', 'board': 'Lap 1', 'biosMaker': 'GYÁRTÓ', 'biosVersion': '1.2', 'biosDate': '05/12/2026', 'boot': 'uefi', 'secure': True, 'right': True, 'firmware': True,
    'service': 'running', 'startedBy': 'button', 'power': {'s3': True, 's4': True, 'hiber': True, 's0ix': False, 'fast': False}, 'console': {'amt': False, 'controller': False},
    'nets': [{'name': 'Ethernet', 'mac': 'A4:BB:6D:01:02:03', 'kind': 'wire', 'up': True, 'can': True, 'armed': True, 'v4': ['192.168.7.0/24']}],
}


class Computer:
    """One of the account's computers, as often as its program starts."""

    def __init__(self, cli, url, state, name, *more):
        self.cli, self.url, self.name, self.more, self.room, self.runs = cli, url, name, more, '', []
        self.dir = Path(state) / re.sub(r'\W', '', name.encode('ascii', 'ignore').decode())
        self.dir.mkdir()
        (self.dir / 'trusted.txt').write_text('')
        self.facts = self.dir / 'gep.json'
        self.is_(MACHINE)
        subprocess.run([cli, 'account', '--server', url, '--login', f'anna:{ACCOUNT_PASSWORD}', '--token-file', self.dir / 'token', '--seconds', '1'], capture_output=True, timeout=20)
        assert (self.dir / 'token').read_text().strip()

    def is_(self, facts):
        self.facts.write_text(json.dumps(facts), encoding='utf-8')

    def start(self, locked=False):
        log = self.dir / f'{len(self.runs)}.log'
        with open(log, 'w') as out:
            run = subprocess.Popen([self.cli, 'host', '--server', self.url, '--account-token-file', self.dir / 'token', '--computer', f'{self.name}:windows', '--os', 'windows', '--pattern',
                                    '--seconds', '60', '--kind', 'remote', '--device-key', self.dir / 'key', '--device-name', self.name, '--trust-file', self.dir / 'trusted.txt', '--own-devices',
                                    '--permanent', '--always-on', '--unattended', '--log-viewers', '--log-input', '--files', self.dir / 'notes', '--machine', self.facts,
                                    *(['--resume', self.room] if self.room else []), *self.more], stdin=subprocess.PIPE, stdout=out, stderr=subprocess.STDOUT)
        self.runs.append((run, log))
        if locked:
            self.say({'locked': True})
        self.say({'policy': {'files': False, 'clipboard': False, 'places': []}})
        self.room = f"{wait_line(log, 'CODE')}:{wait_line(log, 'TOKEN')}"

    def say(self, what):
        self.runs[-1][0].stdin.write((json.dumps(what) + '\n').encode())
        self.runs[-1][0].stdin.flush()

    def down(self):
        """Its system ends the program without a word, and nothing is there."""
        self.runs[-1][0].kill()
        self.runs[-1][0].wait()

    def lines(self, begin):
        """… of all its starts."""
        return [line for _, log in self.runs for line in log.read_text(errors='replace').splitlines() if line.startswith(begin)]

    def quiet(self):
        """Somebody has been connected without its picture."""
        return any('"quiet":true' in line for line in self.lines(''))

    def wait(self, begin, n=1, timeout=10):
        end = time.time() + timeout
        while len(self.lines(begin)) < n:
            assert time.time() < end, f'{begin}: {len(self.lines(begin))} of {n}'
            time.sleep(0.05)

    def end(self):
        for run, _ in self.runs:
            if run.poll() is None:
                run.kill()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cli', type=Path)
    parser.add_argument('--shots', type=Path, help='a folder for pictures of the page')
    parser.add_argument('--part', choices=PARTS)
    args = parser.parse_args()
    if not args.part:
        parts = [subprocess.Popen([sys.executable, __file__, *sys.argv[1:], '--part', p]) for p in PARTS]
        sys.exit(max([p.wait() for p in parts]))
    cli = args.cli.resolve()
    http = port(socket.SOCK_STREAM)
    url = f'http://127.0.0.1:{http}'
    began = time.time()
    ok = lambda what: print(f'ok - {args.part}: {what} ({time.time() - began:.0f} s)', flush=True)
    if args.shots:
        args.shots.mkdir(parents=True, exist_ok=True)
    computers, problems = [], []
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST='127.0.0.1', PORT=str(http), HOST_PASSWORD='', REQUIRE_ACCOUNT='1',
                   DIRECT_PORT=str(port(socket.SOCK_DGRAM)), DATA_DIR=state)
        server = [os.environ['SCREEEN_SERVER_BINARY']] if os.environ.get('SCREEEN_SERVER_BINARY') else ['node', 'server/server.js']
        node = subprocess.Popen(server, cwd=ROOT, env=env)
        try:
            for _ in range(100):
                try:
                    with urlopen(url + '/healthz', timeout=1):
                        break
                except OSError:
                    time.sleep(0.1)
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM') or shutil.which('chromium'))

                def open_page(phone=False):
                    size = {'viewport': {'width': 390, 'height': 780}, 'has_touch': True, 'is_mobile': True, 'device_scale_factor': 2} if phone else {'viewport': {'width': 1280, 'height': 800}}
                    page = browser.new_context(**size).new_page()
                    page.on('pageerror', lambda e: problems.append(str(e)))
                    page.goto(url)
                    return page

                def computer(name, *more):
                    """Started, signed in to the account and approved on its first device."""
                    pc = Computer(cli, url, state, name, *more)
                    computers.append(pc)
                    pc.start()
                    approve(page, name)
                    expect(item(name)).to_contain_text('Windows · Elérhető', timeout=10000)
                    return pc

                def shot(name, of=None):
                    if args.shots:
                        time.sleep(0.5)  # (what moves in has)
                        (of or page).screenshot(path=str(args.shots / f'{args.part}-{name}.png'))

                item = lambda name, p=None: (p or page).locator('#computerList li', has_text=name)
                box = lambda p=None: (p or page).locator('#starts')
                press = lambda what, p=None: box(p).locator(f'[data-does="{what}"]')
                row = lambda title, p=None: box(p).locator('#startsRows li', has_text=title)
                steps = lambda p=None: [s.split('\n')[-1] for s in box(p).locator('#startsWay li').all_inner_texts()]

                def open_box(name, p=None):
                    item(name, p).get_by_role('button', name=f'Részletek: {name}').click()
                    item(name, p).get_by_role('button', name='Indítás és BIOS…').click()
                    expect(box(p)).to_be_visible()

                page = open_page(args.part == 'phone')
                create_account(page, 'anna')
                expect(page.locator('#pane-computers')).to_be_visible(timeout=10000)
                pc = computer(NAME)

                def home():
                    open_box(NAME)
                    expect(box().locator('#startsName')).to_have_text(NAME)
                    expect(box().locator('#startsLine')).to_have_text('Kapcsolódva. Az asztala elérhető.', timeout=10000)
                    expect(box().locator('#startsVerdict')).to_contain_text('Ezen a gépen a Windows indulása előtti kép és vezérlés nem érhető el a Zeyluból.')
                    expect(box().locator('#startsRows li')).to_have_count(8)
                    expect(row('Élőkép a Windows indulása előtt')).to_contain_text('Nem támogatott')
                    expect(row('Automatikus visszakapcsol').or_(row('automatikus visszakapcsolása'))).to_contain_text('Még nem ellenőrzött')
                    expect(box().locator('#startsValues div', has_text='Gyártó').first).to_contain_text(re.compile('GYÁRTÓ.*a gép firmware-e · ma ', re.S))
                    expect(press('console')).to_have_attribute('aria-disabled', 'true')
                    expect(press('wake')).to_have_attribute('aria-disabled', 'true')
                    shot('1-ott')
                    assert pc.quiet() and not pc.lines('STREAMING on')
                    ok('from the list: what it can do, each thing with its state – and no picture is made for that')
                    press('check').click()
                    pc.wait('LOOKED', 2)
                    ok('looked up again when asked')

                    # into its firmware's menu: what that means first, and nothing without somebody at the computer
                    expect(press('firmware')).to_have_text('Újraindítás az UEFI-be – helyi kezeléssel')
                    press('firmware').click()
                    question = page.locator('#ask')
                    expect(question).to_contain_text('A Windows leállásakor megszűnik a távoli kép. A BIOS-ból a PC-nél tudsz kilépni.')
                    expect(page.locator('#askOk')).to_be_disabled()
                    assert page.evaluate('() => document.activeElement.id') == 'askCancel'
                    shot('2-kerdes')
                    page.locator('#askCancel').click()
                    press('firmware').click()
                    question.get_by_text('Van valaki a gépnél, aki folytatni tudja').click()
                    expect(page.locator('#askOk')).to_be_enabled()
                    assert pc.lines('RESTART') == [], 'Mégse: nothing has gone'
                    page.locator('#askOk').click()
                    pc.wait('RESTART firmware')
                    expect(box().locator('#startsWay li')).to_have_count(2, timeout=5000)
                    pc.down()
                    expect(box().locator('#startsWay')).to_contain_text('A kapcsolat megszűnt. A BIOS-ból a PC-nél tudsz kilépni.', timeout=10000)
                    expect(press('wake')).to_have_attribute('aria-disabled', 'true')
                    shot('3-megszunt')
                    ok('into its firmware’s menu: Mégse starts nothing, the yes needs somebody there; the connection ends')
                    pc.start(locked=True)
                    expect(box().locator('#startsWay')).to_contain_text('Zárolva van, vagy még nem léptek be rajta', timeout=10000)
                    pc.say({'locked': False})
                    expect(press('open')).to_be_visible(timeout=5000)
                    assert steps() == ['Kérés elküldve', 'A gép elfogadta, a Windows leáll', 'A kapcsolat megszűnt. A BIOS-ból a PC-nél tudsz kilépni.',
                                       'A gép újra jelentkezett. Zárolva van, vagy még nem léptek be rajta', 'A gép újra jelentkezett, az asztala elérhető'], steps()
                    shot('4-visszajott')
                    assert len(pc.lines('RESTART')) == 1, 'asked for once'
                    press('open').click()
                    expect(page.locator('#directCanvas')).to_be_visible(timeout=10000)
                    expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'true', timeout=5000)
                    expect(box()).to_be_hidden()
                    ok('back locked, then its desktop: each told as it comes, and opened from there; it was asked for once')

                def picture():
                    item(NAME).get_by_role('button', name=f'Irányítás: {NAME}').click()
                    expect(page.locator('#directCanvas')).to_be_visible(timeout=10000)
                    expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'true', timeout=10000)
                    keys = lambda: [(e['key'], e['down']) for e in (json.loads(line[3:]) for line in pc.lines('IN ')) if 'key' in e]
                    page.keyboard.press('KeyA')
                    page.keyboard.down('ShiftLeft')
                    page.mouse.move(640, 400)
                    page.locator('#btnStart').click()
                    expect(box().locator('#startsLine')).to_have_text('Kapcsolódva. Az asztala elérhető.', timeout=10000)
                    for key in ('Tab', 'ArrowDown', 'KeyR'):
                        page.keyboard.press(key)
                    page.keyboard.up('ShiftLeft')
                    time.sleep(0.4)
                    assert keys() == [(4, True), (4, False), (225, True), (225, False)], keys()
                    assert len(pc.lines('STREAMING on')) == 1 and not pc.quiet()
                    shot('1-kep-felett')
                    ok('over the picture, on its own connection: the keys are the box’s, and what was held is let go')

                    press('restart').click()
                    expect(page.locator('#ask')).to_contain_text('Mentsd el')
                    expect(page.locator('#askTick')).to_be_hidden()
                    page.locator('#askOk').click()
                    pc.wait('RESTART windows')
                    expect(box().locator('#startsWay li')).to_have_count(2, timeout=5000)
                    box().locator('#startsClose').click()
                    pc.down()
                    expect(page.locator('#overlayText')).to_have_text('A kapcsolat az újraindítással megszűnt. Amint a gép újra jelentkezik, a kép magától visszajön.', timeout=12000)
                    expect(page.locator('#btnStart')).to_be_visible()
                    expect(page.locator('#viewerLive')).to_have_text('NINCS KÉP')
                    shot('2-nincs-kep')
                    ok('the connection ends: said in the picture’s place, and the window stays')
                    pc.start()
                    expect(page.locator('#overlay')).to_be_hidden(timeout=15000)
                    expect(page.locator('#toast')).to_contain_text('A gép újraindult. Az asztala újra itt van.')
                    expect(page.locator('#viewerLive')).to_have_text('ÉLŐ')
                    shot('3-ujra-itt')
                    page.mouse.move(600, 420)  # (the page's controls are seen for 2.5 s after the mouse was)
                    page.locator('#btnStart').click()
                    expect(box().locator('#startsWay li')).to_have_count(5)
                    assert steps()[:4] == ['Kérés elküldve', 'A gép elfogadta, a Windows leáll', 'A kapcsolat megszűnt', 'A gép újra jelentkezett, az asztala elérhető'] and re.fullmatch(r'Megérkezett az első friss kép\. Kép nélkül: \d+ mp', steps()[4]), steps()
                    for title in ('Újraindítás', 'automatikus visszakapcsolása'):
                        expect(row(title).filter(has_text='Legutóbb sikerült').first).to_contain_text('Ellenőrizve', timeout=5000)
                    press('done').click()
                    expect(box().locator('#startsWay')).to_be_hidden()
                    shot('4-igazolt')
                    time.sleep(1)
                    assert len(pc.lines('RESTART')) == 1, 'asked for once'
                    ok('it is back, and the same window has its picture again by itself: that proves the restart and the way back')

                def wake():
                    computer(OTHER, '--nets', '10.0.0.3/24,192.168.7.5/24')
                    other = computers[-1]
                    open_box(NAME)
                    expect(box().locator('#startsRows li')).to_have_count(8, timeout=10000)
                    pc.down()
                    expect(box().locator('#startsLine')).to_have_text('Most nem érhető el. Lehet kikapcsolva, aludhat, vagy csak a hálózat nem éri el.', timeout=10000)
                    expect(box().locator('#startsChecked')).to_contain_text('Utolsó ellenőrzés: ma ')
                    expect(box().locator('#startsRows li')).to_have_count(8)
                    for what in ('check', 'restart', 'firmware', 'console'):
                        expect(press(what)).to_have_attribute('aria-disabled', 'true')
                    page.reload()  # (what was found out is this browser's, until it is signed out)
                    expect(item(NAME)).to_contain_text('Windows · Offline', timeout=10000)
                    open_box(NAME)
                    expect(box().locator('#startsRows li')).to_have_count(8)
                    expect(box().locator('#startsChecked')).to_contain_text('Utolsó ellenőrzés: ma ')
                    shot('1-nincs-ott')
                    ok('while it is off: what was seen last, with its time – and that it may only be out of reach')
                    press('wake').click()
                    other.wait('WAKE ')
                    assert other.lines('WAKE ') == ['WAKE 192.168.7.0/24 A4:BB:6D:01:02:03'], other.lines('WAKE ')
                    expect(box().locator('#startsWake')).to_contain_text(re.compile(rf'Ébresztés elküldve ma \d\d:\d\d-kor innen: {OTHER} \(hálózat: 192\.168\.7\.0/24\)\. A gép még nem jelent meg\.'), timeout=5000)
                    shot('2-elkuldve')
                    ok('woken through the other computer, on the network that both are on: sent is not yet there')
                    pc.is_({**MACHINE, 'woke': {'at': time.time() * 1000, 'by': 'lan', 'from': 'sleep'}})
                    pc.start()
                    expect(box().locator('#startsWake')).to_contain_text(re.compile(r'A gép \d\d:\d\d:\d\d-kor megjelent\.'), timeout=15000)
                    expect(row('Ébresztés alvásból')).to_contain_text('Ellenőrizve', timeout=10000)
                    shot('3-megjelent')
                    assert len(other.lines('WAKE ')) == 1 and not any(c.lines('RESTART') or c.lines('STREAMING on') for c in computers)
                    ok('it has appeared, woken by the network as it says itself: proven')
                    # signed out: nothing of it is kept in this browser
                    box().locator('#startsClose').click()
                    assert page.evaluate("() => localStorage.getItem('ss-starts')")
                    page.locator('#profileButton').click()
                    page.locator('#accountLogout').click()
                    page.locator('#askOk').click()
                    expect(page.locator('#view-gate')).to_be_visible(timeout=10000)
                    assert page.evaluate("() => localStorage.getItem('ss-starts')") is None
                    ok('signed out: what was found out about the computers is gone from this browser')

                def phone():
                    other = open_page(phone=True)
                    sign_in(other, 'anna')
                    expect(other.locator('#deviceNotice')).to_contain_text('Ez az eszköz még jóváhagyásra vár', timeout=10000)
                    open_box(NAME, other)
                    expect(box(other).locator('#startsLine')).to_contain_text('Hagyd jóvá az eszközt a fiókodban (Eszközök)', timeout=10000)
                    expect(box(other).locator('#startsRows')).to_be_hidden()
                    for what in ('check', 'wake', 'restart', 'firmware', 'console'):
                        expect(press(what, other)).to_have_attribute('aria-disabled', 'true')
                    shot('1-nincs-jovahagyva', other)
                    assert not pc.quiet()
                    ok('a device that is not approved: it gets nothing of the computer, and is told what it waits for')
                    approve(page, 'Chrome')
                    expect(box(other).locator('#startsRows li')).to_have_count(8, timeout=10000)
                    ok('approved: it is there, in the box that stayed open')
                    size = other.evaluate("""() => { const r = document.querySelector('#starts').getBoundingClientRect(), p = document.querySelector('#startsPage');
                      return [r.left, r.top, r.width, r.height, innerWidth, innerHeight, p.scrollWidth <= p.clientWidth,
                        Math.min(...[...document.querySelectorAll('#starts button')].filter((b) => b.offsetParent).map((b) => b.getBoundingClientRect().height))]; }""")
                    assert size[:2] == [0, 0] and size[2:4] == size[4:6] and size[6] and size[7] >= 44, size
                    shot('2-telefon', other)
                    press('restart', other).tap()
                    other.locator('#askOk').tap()
                    pc.wait('RESTART windows')
                    expect(box(other).locator('#startsWay li')).to_have_count(2, timeout=5000)
                    until(other, """() => { const [w, p] = ['startsWay', 'startsPage'].map((id) => document.getElementById(id).getBoundingClientRect());
                      return w.top >= p.top && w.bottom <= p.bottom; }""")
                    shot('3-ujraindul', other)
                    time.sleep(1.5)  # (it looks once a second whether its system is on its way down)
                    pc.say({'machine': {'ending': False}})
                    expect(box(other).locator('#startsWay')).to_contain_text('A gépnél valaki vagy egy program megállította az újraindítást.', timeout=5000)
                    press('done', other).tap()
                    box(other).locator('#startsClose').tap()
                    ok('on a phone: the whole window, big enough for a thumb, and what follows a press is in sight')

                    # … and beside the picture, among the fingers' tools
                    item(NAME, other).get_by_role('button', name=f'Irányítás: {NAME}').tap()
                    expect(other.locator('#touchBar')).to_be_visible(timeout=15000)
                    expect(other.locator('#directCanvas')).to_be_visible(timeout=10000)
                    other.locator('#touchStart').scroll_into_view_if_needed()
                    other.locator('#touchStart').tap()
                    expect(box(other).locator('#startsLine')).to_have_text('Kapcsolódva. Az asztala elérhető.', timeout=5000)
                    shot('4-kep-felett', other)
                    ok('… and from the picture, among its tools')

                {'home': home, 'picture': picture, 'wake': wake, 'phone': phone}[args.part]()
                assert not problems, problems
                browser.close()
            for c in computers:
                c.runs[-1][0].send_signal(signal.SIGINT)
                c.runs[-1][0].wait(timeout=20)
        except Exception:
            for c in computers:
                for _, log in c.runs:
                    print(f"--- {c.name}, {log.name} (end) ---\n" + '\n'.join(line[:400] for line in log.read_text(errors='replace').splitlines() if not line.startswith('VIEWERS'))[-3000:], flush=True)
            raise
        finally:
            for c in computers:
                c.end()
            node.terminate()
            node.wait(timeout=10)


if __name__ == '__main__':
    main()
