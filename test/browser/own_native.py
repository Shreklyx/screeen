"""An account's approved devices control its computers without pairing: a browser against the real native sharer (ss-cli,
the apps' C++ engine).

The browser that made the account approves the computer that signed in to it; then one click under "Gépek" gives the
picture and control – no link, no code, no question there. A second browser with the right password alone waits: nothing
opens there, not even with the computer's room. Approved, it takes control over; taken off the account, it is out at once,
and what it held at the computer is let go.

Usage: python test/browser/own_native.py /absolute/path/to/ss-cli
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright
from control_native import sign_in, wait_line
from pixel_session import ACCOUNT_PASSWORD, ROOT, create_account, port

NAME = 'Nappali PC'


def approve(page, name):
    """The owner's yes to a new device of the account: at the notice, with the password."""
    page.locator('#deviceNotice', has_text=name).get_by_role('button', name='Engedélyezés').click(timeout=10000)
    page.locator('#askInput').fill(ACCOUNT_PASSWORD)
    page.locator('#askOk').click()
    expect(page.locator('#deviceNotice')).to_be_hidden(timeout=10000)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cli', type=Path)
    cli = parser.parse_args().cli.resolve()
    http = port(socket.SOCK_STREAM)
    url = f'http://127.0.0.1:{http}'
    ok = lambda what: print('ok -', what, flush=True)
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST='127.0.0.1', PORT=str(http), HOST_PASSWORD='', REQUIRE_ACCOUNT='1',
                   DIRECT_PORT=str(port(socket.SOCK_DGRAM)), DATA_DIR=state)
        server = [os.environ['SCREEEN_SERVER_BINARY']] if os.environ.get('SCREEEN_SERVER_BINARY') else ['node', 'server/server.js']
        node = subprocess.Popen(server, cwd=ROOT, env=env)
        host = None
        log, token, trust = (Path(state) / name for name in ('host.log', 'pc.token', 'trusted.txt'))
        trust.write_text('')
        try:
            for _ in range(100):
                try:
                    with urlopen(url + '/healthz', timeout=1):
                        break
                except OSError:
                    time.sleep(0.1)
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM') or shutil.which('chromium'))
                problems = []

                def open_page(address=url):
                    page = browser.new_context(viewport={'width': 1280, 'height': 720}).new_page()
                    page.on('pageerror', lambda e: problems.append(str(e)))
                    page.goto(address)
                    return page

                page = open_page()
                create_account(page, 'anna')
                expect(page.locator('#pane-computers')).to_be_visible(timeout=10000)
                subprocess.run([cli, 'account', '--server', url, '--login', f'anna:{ACCOUNT_PASSWORD}', '--token-file', str(token),
                                '--seconds', '2'], capture_output=True, timeout=20)
                assert token.read_text().strip()
                with open(log, 'w') as out:
                    host = subprocess.Popen([cli, 'host', '--server', url, '--account-token-file', str(token), '--computer', f'{NAME}:windows',
                                             '--pattern', '--seconds', '60', '--kind', 'remote', '--device-key', str(Path(state) / 'host.key'),
                                             '--device-name', NAME, '--trust-file', str(trust), '--own-devices', '--always-on', '--unattended',
                                             '--log-viewers'], stdout=out, stderr=subprocess.STDOUT)
                code = wait_line(log, 'CODE')
                item = lambda p: p.locator('#computerList li', has_text=NAME)
                control = lambda p: item(p).get_by_role('button', name=f'Irányítás: {NAME}')
                expect(item(page)).to_contain_text('Engedélyre vár', timeout=10000)
                expect(control(page)).to_be_disabled()
                approve(page, NAME)

                # 1. one click: the picture and control; nothing was asked, nothing was paired
                expect(item(page)).to_contain_text('Windows · Elérhető', timeout=10000)
                expect(item(page).locator('.computer-help')).to_have_count(0)
                control(page).click()
                expect(page.locator('#directCanvas')).to_be_visible(timeout=20000)
                expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'true', timeout=10000)
                assert page.evaluate('() => viewer.direct.deviceAuth') is True
                assert page.evaluate("() => localStorage.getItem('ss-paired-computers')") in (None, '[]') and trust.read_text() == ''
                ok('one click under Gépek: the picture and control, with no link, no code and no question')

                # 2. another browser, signed in with the password alone: it waits; the room's code opens nothing either
                other = open_page()
                sign_in(other, 'anna')
                expect(other.locator('#deviceNotice')).to_contain_text('Ez az eszköz még jóváhagyásra vár', timeout=10000)
                expect(control(other)).to_be_disabled()
                expect(item(other)).to_contain_text('Engedélyezd egy már jóváhagyott eszközödön')
                other.evaluate('(room) => { location.hash = room; }', code)  # (the page opens it by itself)
                expect(other.locator('#overlayText')).to_contain_text('Ez az eszköz még jóváhagyásra vár.', timeout=20000)
                assert other.evaluate('() => viewer.direct === null') and other.locator('#btnControl').is_hidden() and other.locator('#btnStart').is_hidden()
                ok('a new browser with the password alone: no picture and no control before it is approved')

                # 3. approved by the first: its picture comes by itself; it takes control over there, and holds a key
                page.bring_to_front()
                page.goto(url)
                approve(page, 'Chrome')
                other.bring_to_front()
                expect(other.locator('#overlay')).to_be_hidden(timeout=15000)
                expect(other.locator('#directCanvas')).to_be_visible()
                other.goto(url)
                expect(control(other)).to_be_enabled(timeout=10000)
                control(other).click()
                expect(other.locator('#btnControl')).to_have_attribute('aria-pressed', 'true', timeout=20000)
                expect(item(page)).to_contain_text('irányítja', timeout=10000)
                other.locator('#directCanvas').click()
                other.keyboard.down('KeyC')
                time.sleep(0.3)
                ok('approved on the first one: the same click works there too, and the list says who controls the computer')

                # 4. taken off the account: out at once, and what it held is let go
                page.bring_to_front()
                page.locator('#profileButton').click()
                page.locator('#deviceList li', has_text='Chrome').filter(has_not_text='Ez az eszköz').get_by_role('button', name='Eltávolítás').click()
                page.locator('#askInput').fill(ACCOUNT_PASSWORD)
                page.locator('#askOk').click()
                expect(other.locator('#overlayText')).to_have_text('Ezt az eszközt eltávolították a fiókodból.', timeout=10000)
                assert other.evaluate('() => viewer.direct === null && viewer.closed')
                ok('taken off the account: its picture and control end at once, and it is told why')
                assert not problems, problems
                browser.close()
            host.send_signal(signal.SIGINT)
            host.wait(timeout=20)
            applied = json.loads(wait_line(log, 'INPUT'))
            assert applied['keyDown'] == applied['keyUp'] >= 1 and applied['keysHeld'] == 0, applied
            ok('the key it held at the computer was let go')
            rows = [r for line in log.read_text().splitlines() if line.startswith('EVENT ') and '"viewers"' in line for r in json.loads(line[6:]).get('list', [])]
            assert rows and all(r.get('own') for r in rows if r.get('device')), rows[:3]
            ok('the computer lists them as the account\'s own devices, not as paired ones')
        except Exception:
            print('--- the sharer\'s log (end) ---\n' + (log.read_text(errors='replace')[-5000:] if log.exists() else ''), flush=True)
            raise
        finally:
            if host and host.poll() is None:
                host.kill()
            node.terminate()
            node.wait(timeout=10)


if __name__ == '__main__':
    main()
