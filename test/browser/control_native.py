"""Remote control from a browser, against the real native sharer (ss-cli: the apps' C++ engine).

A Chromium page opens a remote-desktop room by its full link, asks to pair (the sharer's owner says yes),
connects as the paired device (its device key proved, mixed into the connection's keys), asks for control and
sends mouse, wheel, keys and a game controller. The sharer counts what it applied: every press has its
release, nothing stays held. Then the page comes back as the paired device with no pairing at all, and a
second browser that is not paired gets no picture and no control.

Usage: python test/browser/control_native.py /absolute/path/to/ss-cli
"""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import signal
import socket
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright
from pixel_session import ROOT, port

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


def wait_line(path, prefix, timeout=15):
    end = time.time() + timeout
    while time.time() < end:
        for line in Path(path).read_text(errors='replace').splitlines():
            if line.startswith(prefix + ' '):
                return line[len(prefix) + 1:]
        time.sleep(0.1)
    raise AssertionError(f'{prefix} missing in {path}:\n' + Path(path).read_text(errors='replace')[-3000:])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cli', type=Path)
    args = parser.parse_args()
    http = port(socket.SOCK_STREAM)
    url = f'http://127.0.0.1:{http}'
    password = secrets.token_hex(16)
    ok = lambda what: print('ok -', what, flush=True)
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST='127.0.0.1', PORT=str(http), HOST_PASSWORD=password,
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
            # the computer: a remote-desktop room, its own device key, one virtual game controller; its owner
            # says yes to the pairing (--approve-pairing) – control then needs no further yes (as the app's
            # "allow when paired")
            with open(log, 'w') as out:
                host = subprocess.Popen([args.cli.resolve(), 'host', '--server', url, '--password', password, '--pattern',
                                         '--seconds', '90', '--kind', 'remote', '--device-key', str(Path(state) / 'host.key'),
                                         '--device-name', 'Gamer PC', '--trust-file', str(trust), '--allow-pairing', '60',
                                         '--approve-pairing', '--pads', '1'], stdout=out, stderr=subprocess.STDOUT)
            room = wait_line(log, 'ROOM')
            code = wait_line(log, 'CODE')
            host_dev = wait_line(log, 'DEVICE')
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM') or shutil.which('chromium'))
                ctx = browser.new_context(viewport={'width': 1280, 'height': 720})
                page = ctx.new_page()
                page.add_init_script(PAD)
                page.on('console', lambda m: print('page:', m.text) if m.type in ('error', 'warning') else None)
                page.goto(f'{url}/#{room}')

                # 1. not paired: the page offers pairing (the full link: its key proves the computer)
                pair = page.get_by_role('button', name='Párosítás kérése')
                expect(pair).to_be_visible(timeout=20000)
                expect(page.locator('#btnControl')).to_be_hidden()
                pair.click()
                page.wait_for_function("() => window.__overlay.some((t) => /kódot: \\d{6}/.test(t))", timeout=10000)
                shown = re.search(r'kódot: (\d{6})', '\n'.join(page.evaluate('() => window.__overlay'))).group(1)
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

                # 3. control: asked, given (unattended for the paired device)
                page.locator('#btnControl').click()
                expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'true', timeout=10000)
                ok('control granted to the paired browser')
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

                # 5. another browser (its own device key, not paired), with the full link: no picture, no control
                other = browser.new_context().new_page()
                other.goto(f'{url}/#{room}')
                expect(other.get_by_role('button', name='Párosítás kérése')).to_be_visible(timeout=20000)
                expect(other.locator('#btnControl')).to_be_hidden()
                assert other.evaluate('() => viewer.direct === null'), 'an unpaired device gets no connection'
                # … and with the code only (no key): it cannot even ask to pair
                other.close()
                other = browser.new_context().new_page()
                other.goto(f'{url}/#{code}')
                expect(other.locator('#overlayText')).to_contain_text('teljes linkjét', timeout=20000)
                ok('a browser that is not paired: no picture, no control (and no pairing without the link)')
                browser.close()

            host.send_signal(signal.SIGINT)
            host.wait(timeout=20)
            applied = json.loads(wait_line(log, 'INPUT'))
            print('applied at the computer:', applied, '| sent by the page:', sent, flush=True)
            assert applied['abs'] >= 20, applied
            ok(f"{applied['abs']} pointer moves applied")
            assert applied['buttonDown'] == 2 and applied['buttonUp'] == 2, applied
            ok('both clicks (left, right) pressed and released')
            assert applied['wheel'] == 120, applied
            ok('the wheel: one notch up')
            assert applied['keyDown'] == applied['keyUp'] == 4, applied
            assert applied['keysHeld'] == 0, applied
            ok('keys: A, Shift+B and C – every press released, C let go when control ended')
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
