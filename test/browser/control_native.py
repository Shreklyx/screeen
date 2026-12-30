"""Remote control from a browser, against the real native sharer (ss-cli: the apps' C++ engine).

The computer is signed in to an account (REQUIRE_ACCOUNT, no password anywhere), and lets in paired devices only. A
Chromium page of the same account finds it under "Gépek" and opens it to control it: the page asks for its full link, then
to pair (the computer's owner says yes), connects as the paired device (its device key proved, mixed into the connection's
keys), gets control and sends mouse, wheel, keys and a game controller. The sharer counts what it applied: every press has
its release, nothing stays held. Then the page comes back as the paired device with no pairing at all; a second browser of
the account that is not paired gets no picture and no control, another account nothing.
(Without pairing, between the account's approved devices: own_native.py.)

Usage: python test/browser/control_native.py /absolute/path/to/ss-cli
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
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright
from pixel_session import ACCOUNT_PASSWORD, ROOT, create_account, port

# a game controller the page can see (the Gamepad API's standard layout), moved by the test
PAD = """
window.__pad = { lx: 0, a: false };
// every text the waiting overlay showed (the pairing code is there only a moment when the owner says yes at once)
window.__overlay = [];
addEventListener('DOMContentLoaded', () => {
  const el = document.querySelector('#overlayText');
  new MutationObserver(() => window.__overlay.push(el.textContent)).observe(el, { childList: true, characterData: true, subtree: true });
});
navigator.getGamepads = () => {
  const b = (p, v) => ({ pressed: p, touched: p, value: v ?? (p ? 1 : 0) });
  const buttons = Array.from({ length: 17 }, () => b(false));
  buttons[0] = b(window.__pad.a);
  return [{ id: 'test pad', index: 0, connected: true, mapping: 'standard', timestamp: performance.now(),
            axes: [window.__pad.lx, 0, 0, 0], buttons }];
};
"""


# the computer's picture: the test card, which says which picture it is and counts the clicks on its target
RUN = 'run-browser-control'
CARD = Path(__file__).with_name('card.js').read_text()


def wait_line(path, prefix, timeout=15):
    end = time.time() + timeout
    while time.time() < end:
        for line in Path(path).read_text(errors='replace').splitlines():
            if line.startswith(prefix + ' '):
                return line[len(prefix) + 1:]
        time.sleep(0.1)
    raise AssertionError(f'{prefix} missing in {path}:\n' + Path(path).read_text(errors='replace')[-3000:])


def sign_in(page, user):
    expect(page.locator('#view-gate')).to_be_visible(timeout=10000)
    page.locator('#gateHave').click()
    page.locator('#accountName').fill(user)
    page.locator('#accountPassword').fill(ACCOUNT_PASSWORD)
    page.locator('#accountSubmit').click()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cli', type=Path)
    parser.add_argument('--shots', type=Path, help='a folder for pictures of the page')
    args = parser.parse_args()
    http = port(socket.SOCK_STREAM)
    url = f'http://127.0.0.1:{http}'
    ok = lambda what: print('ok -', what, flush=True)
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST='127.0.0.1', PORT=str(http), HOST_PASSWORD='', REQUIRE_ACCOUNT='1',
                   DIRECT_PORT=str(port(socket.SOCK_DGRAM)), DATA_DIR=state)
        node = subprocess.Popen(['node', 'server/server.js'], cwd=ROOT, env=env)
        host = None
        log = Path(state) / 'host.log'
        try:
            for _ in range(100):
                try:
                    with urlopen(url + '/healthz', timeout=1):
                        break
                except OSError:
                    time.sleep(0.1)
            trust = Path(state) / 'trusted.txt'
            trust.write_text('')
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM') or shutil.which('chromium'))
                ctx = browser.new_context(viewport={'width': 1280, 'height': 720})
                page = ctx.new_page()
                page.add_init_script(PAD)
                page.on('console', lambda m: print('page:', m.text) if m.type in ('error', 'warning') else None)
                page.goto(url)
                create_account(page, 'anna')
                expect(page.locator('#pane-computers')).to_be_visible(timeout=10000)
                # the computer: signed in to the account by itself, a remote-desktop room, its own device key, one virtual
                # game controller; its owner says yes to the pairing (--approve-pairing) – control then needs no further
                # yes (as the app's "allow when paired")
                token = Path(state) / 'pc.token'
                made = subprocess.run([args.cli.resolve(), 'account', '--server', url, '--login', f'anna:{ACCOUNT_PASSWORD}',
                                       '--token-file', str(token), '--seconds', '2'], capture_output=True, text=True, timeout=20)
                assert token.exists() and token.read_text().strip(), made.stdout + made.stderr
                with open(log, 'w') as out:
                    host = subprocess.Popen([args.cli.resolve(), 'host', '--server', url, '--account-token-file', str(token),
                                             '--computer', 'Gamer PC:windows', '--card', RUN, '--log-input',
                                             '--seconds', '120', '--kind', 'remote', '--device-key', str(Path(state) / 'host.key'),
                                             '--device-name', 'Gamer PC', '--trust-file', str(trust), '--allow-pairing', '60',
                                             '--approve-pairing', '--pads', '1'], stdout=out, stderr=subprocess.STDOUT)
                room = wait_line(log, 'ROOM')
                code = wait_line(log, 'CODE')
                host_dev = wait_line(log, 'DEVICE')

                # 1. the account's computer, not paired – and it lets in paired devices only (a yes to it in the account
                #    would change nothing): it takes its full link (the key in it proves the computer), the code alone is
                #    not enough
                item = page.locator('#computerList li', has_text='Gamer PC')
                expect(item).to_contain_text('Elérhető', timeout=10000)
                expect(item).to_contain_text('Csak párosított eszközt enged be.')
                item.get_by_role('button', name='Irányítás').click()
                expect(page.locator('#overlayText')).to_contain_text('Erre csak egyszer van szükség', timeout=20000)
                expect(page.locator('#btnControl')).to_be_hidden()
                link = page.get_by_label('a szoba teljes linkje')
                pair = page.get_by_role('button', name='Párosítás', exact=True)
                link.fill(code)
                pair.click()
                expect(page.locator('#toast')).to_contain_text('a teljes link kell')
                expect(link).to_be_visible()
                ok('a computer of the account: found under Gépek, not opened before it is paired by its full link')
                link.fill(f'{url}/#{room}')
                pair.click()
                page.wait_for_function("() => window.__overlay.some((t) => /állnia: \\d{6}/.test(t))", timeout=10000)
                shown = re.search(r'állnia: (\d{6})', '\n'.join(page.evaluate('() => window.__overlay'))).group(1)
                # 2. paired: the computer connects again, to the paired device – picture, and the control button
                expect(page.locator('#btnControl')).to_be_visible(timeout=20000)
                events = [json.loads(l[6:]) for l in log.read_text().splitlines() if l.startswith('EVENT ')]
                host_code = next(e['code'] for e in events if e.get('type') == 'paired')
                assert shown == host_code, (shown, host_code)
                ok(f'pairing: the page and the computer show the same code ({shown})')
                kept = page.evaluate("() => JSON.parse(localStorage.getItem('ss-paired-computers'))")
                assert [k['pub'] for k in kept] == [host_dev], kept
                assert page.evaluate('() => viewer.device.kind') == 'webcrypto', 'the device key: WebCrypto, non-extractable'
                dev = page.evaluate('() => viewer.device.pub')
                assert dev in trust.read_text(), 'the computer keeps the browser\'s device key'
                ok('pairing: each side keeps the other\'s key (the browser\'s private key non-extractable)')
                expect(page.locator('#directCanvas')).to_be_visible(timeout=20000)
                assert page.evaluate('() => viewer.direct.deviceAuth') is True

                # 3. control: asked for at once (it was opened to control it), given (unattended for the paired device)
                expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'true', timeout=10000)
                ok('control granted to the paired browser')
                # the picture itself: this run's, each one new, in order, its colours and its moving square right; and
                # the target clicked – every click comes back on a picture
                page.evaluate(CARD)
                page.evaluate('(run) => { window.__card = zeyluCard.watch(run); }', RUN)
                page.wait_for_timeout(3000)
                box = page.locator('#directCanvas').bounding_box()
                for i in range(30):
                    page.mouse.click(box['x'] + box['width'] * 69 / 80, box['y'] + box['height'] * 16 / 45)
                    assert page.evaluate('() => window.__card.settled(3000)'), f'click {i}: no picture shows it'
                card = page.evaluate('() => { window.__card.stop(); return window.__card.result(); }')
                print('card:', json.dumps(card), flush=True)
                assert card['fresh'] >= 100 and card['foreign'] + card['unreadable'] + card['back'] + card['torn'] == 0, card
                assert card['chartWorst'] <= 2, card
                assert card['clicks']['answered'] == 30, card
                ok('the picture is this run\'s, in order, with the right colours; 30 clicks came back on it')
                def until(script, what):  # (the page's rules allow no eval: wait_for_function would need it)
                    end = time.time() + 5
                    while not page.evaluate(script):
                        assert time.time() < end, what
                        page.wait_for_timeout(30)
                # the whole picture is the computer's, also where the page has its own controls while it only watches: its
                # task bar at the very bottom, in the window and in full screen (there a small tab keeps the way back in sight)
                def lands(x, y, what):
                    b = page.locator('#directCanvas').bounding_box()
                    s = min(b['width'] / 16, b['height'] / 9)
                    seen = len(log.read_text().splitlines())
                    page.mouse.move(b['x'] + b['width'] / 2 + (x - 0.5) * 16 * s, b['y'] + b['height'] / 2 + (y - 0.5) * 9 * s)
                    page.wait_for_timeout(80)
                    page.mouse.down()
                    page.mouse.up()
                    end = time.time() + 3
                    at = None
                    while time.time() < end:
                        at = None
                        for line in log.read_text().splitlines()[seen:]:
                            if line.startswith('IN '):
                                e = json.loads(line[3:])
                                if 'to' in e:
                                    at = e['to']
                                if e.get('button') == 1 and e.get('down') and at:
                                    assert abs(at[0] - x) < 0.004 and abs(at[1] - y) < 0.004, (what, at, x, y)
                                    return
                        time.sleep(0.03)
                    raise AssertionError(f'{what}: no click arrived')
                for x in (0.03, 0.5, 0.97):
                    lands(x, 0.985, 'the bottom edge, in the window')
                expect(page.locator('#controlHint')).to_contain_text('vissza: bal')
                page.locator('#btnFullscreen').click()
                until('() => Boolean(document.fullscreenElement) && canvas().getBoundingClientRect().height === innerHeight', 'full screen')  # (the chat beside it)
                page.mouse.move(640, 400)
                page.wait_for_timeout(300)
                for x in (0.03, 0.5, 0.97):
                    lands(x, 0.985, 'the bottom edge, in full screen')
                lands(0.2, 0.01, 'the top edge, in full screen')
                expect(page.locator('#controlHint')).to_be_visible()
                expect(page.locator('#btnMute')).to_be_hidden()
                if args.shots:
                    page.screenshot(path=str(args.shots / 'iranyitas-teljes.png'))
                page.locator('#controlHint').hover()
                expect(page.locator('#btnMute')).to_be_visible()
                if args.shots:
                    page.screenshot(path=str(args.shots / 'iranyitas-teljes-nyitva.png'))
                page.locator('#btnExitFullscreen').click()
                until('() => !document.fullscreenElement', 'the window again')
                extra = 7
                ok('its bottom edge is clicked there, not on the page\'s controls: in the window and in full screen')
                assert page.evaluate('() => canvas().style.cursor') in ('none', ''), 'one pointer over the picture'

                # left Ctrl + left Alt gives the mouse and the keyboard back; AltGr (left Ctrl, right Alt) does not; K asks
                # again – once, however long it is held
                pressed = lambda: page.locator('#btnControl').get_attribute('aria-pressed')
                page.keyboard.down('ControlLeft')
                page.keyboard.down('AltRight')
                page.wait_for_timeout(150)
                assert pressed() == 'true', 'AltGr is a key of the computer\'s'
                page.keyboard.up('AltRight')
                page.keyboard.up('ControlLeft')
                for first, second in (('ControlLeft', 'AltLeft'), ('AltLeft', 'ControlLeft')):
                    page.keyboard.down(first)
                    page.keyboard.down(second)
                    expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'false', timeout=2000)
                    expect(page.locator('#controlHint')).to_be_hidden()
                    page.keyboard.up(second)
                    page.keyboard.up(first)
                    page.keyboard.down('KeyK')
                    for _ in range(3):
                        page.keyboard.down('KeyK')  # (held: the browser repeats it)
                    page.keyboard.up('KeyK')
                    expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'true', timeout=5000)
                ok('left Ctrl + left Alt, in either order, gives the mouse and the keyboard back; AltGr does not; K asks again')
                if args.shots:
                    page.screenshot(path=str(args.shots / 'iranyitas-ablak.png'))
                box = page.locator('#directCanvas').bounding_box()
                cx, cy = box['x'] + box['width'] / 2, box['y'] + box['height'] / 2
                for i in range(20):
                    page.mouse.move(cx - 100 + i * 10, cy - 50 + i * 5)
                page.mouse.click(cx, cy)
                page.mouse.click(cx, cy, button='right')
                page.mouse.wheel(0, -100)  # up: one notch
                page.keyboard.press('KeyA')
                page.keyboard.down('ShiftLeft')
                page.keyboard.press('KeyB')
                page.keyboard.up('ShiftLeft')
                page.keyboard.down('KeyC')  # held when control ends: let go there
                page.evaluate('() => { window.__pad.lx = 0.5; window.__pad.a = true; }')
                time.sleep(0.5)
                page.evaluate('() => { window.__pad.lx = -1; }')
                time.sleep(0.5)
                sent = page.evaluate('() => viewer.control.ctl.sent')
                page.locator('#btnControl').click()  # control given back (C still down here)
                expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'false', timeout=5000)
                page.keyboard.up('KeyC')
                time.sleep(0.5)

                # 4. again, as the paired device: straight to the picture, no pairing asked
                page.reload()
                expect(page.locator('#btnControl')).to_be_visible(timeout=20000)
                assert page.get_by_role('button', name='Párosítás kérése').count() == 0
                ok('the paired browser comes back with no pairing (its device key proved)')
                page.close()

                # 5. another browser of the account (its own device key, not paired), with the full link: no picture, no control
                other = browser.new_context().new_page()
                other.goto(f'{url}/#{room}')
                sign_in(other, 'anna')
                expect(other.get_by_role('button', name='Párosítás kérése')).to_be_visible(timeout=20000)
                expect(other.locator('#overlayText')).to_contain_text('csak párosított eszköz irányíthatja')
                expect(other.locator('#btnControl')).to_be_hidden()
                assert other.evaluate('() => viewer.direct === null'), 'an unpaired device gets no connection'
                # … and with the code only (no key): it cannot even ask to pair
                other.close()
                other = browser.new_context().new_page()
                other.goto(f'{url}/#{code}')
                sign_in(other, 'anna')
                expect(other.get_by_label('a szoba teljes linkje')).to_be_visible(timeout=20000)
                assert other.evaluate('() => viewer.direct === null')
                ok('a browser that is not paired: no picture, no control (and no pairing without the link)')
                # another account: the computer is not its own
                stranger = browser.new_context().new_page()
                stranger.goto(f'{url}/#{room}')
                create_account(stranger, 'bela')
                expect(stranger.locator('#overlayText')).to_contain_text('másik fiókhoz tartozik', timeout=20000)
                ok('another account cannot open it, not even with the full link')
                browser.close()

            host.send_signal(signal.SIGINT)
            host.wait(timeout=20)
            applied = json.loads(wait_line(log, 'INPUT'))
            print('applied at the computer:', applied, '| sent by the page:', sent, flush=True)
            assert applied['abs'] >= 20, applied
            ok(f"{applied['abs']} pointer moves applied")
            assert applied['buttonDown'] == applied['buttonUp'] == 32 + extra, applied
            ok('the clicks on the target, on the edges and the two after them (left, right): pressed and released')
            assert applied['wheel'] == 120, applied
            ok('the wheel: one notch up')
            # A, Shift, B, C; AltGr's two; the first key of each way back
            assert applied['keyDown'] == applied['keyUp'] == 4 + 2 + 2, applied
            assert applied['keysHeld'] == 0, applied
            ok('keys: A, Shift+B and C, AltGr, the first key of each way back – every press released, C let go when control ended')
            assert applied['pads'] >= 2 and applied['padNeutral'] is True, applied
            ok('the game controller: its states applied, neutral again at the end')
        except Exception:
            print('--- the sharer\'s log (end) ---\n' + log.read_text(errors='replace')[-6000:], flush=True)
            raise
        finally:
            if host and host.poll() is None:
                host.kill()
            node.terminate()
            node.wait(timeout=10)


if __name__ == '__main__':
    main()
