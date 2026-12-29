"""Test a Chromium host against the production C++ session engine and SLP1 decoder.

The server is of the older kind: it has a sharing password and does not require accounts. The gate asks for that
password once, for the new account – sharing then uses it without asking again.

Usage: python test/browser/to_native.py /absolute/path/to/ss-cli
Requires the dependencies documented by pixel_session.py and an installed Chromium.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright
from pixel_session import ROOT, TRACK, WIDTH, HEIGHT, create_account, port


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cli', type=Path)
    args = parser.parse_args()
    http = port(socket.SOCK_STREAM)
    url = f'http://127.0.0.1:{http}'
    expected = bytes(value for i in range(WIDTH * HEIGHT)
                     for value in (i % 251, (i // WIDTH * 7) % 256, i * 13 % 256, 255))
    password = secrets.token_hex(16)
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST='127.0.0.1', PORT=str(http), HOST_PASSWORD=password,
                   DIRECT_PORT=str(port(socket.SOCK_DGRAM)), DATA_DIR=state)
        node = subprocess.Popen(['node', 'server/server.js'], cwd=ROOT, env=env)
        try:
            for _ in range(100):
                try:
                    with urlopen(url + '/healthz', timeout=1):
                        break
                except OSError:
                    time.sleep(0.1)
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM') or shutil.which('chromium'))
                page = browser.new_page()
                page.add_init_script(TRACK)
                page.goto(url)
                create_account(page, 'anna')
                expect(page.locator('#askTitle')).to_have_text('Ehhez a szerverhez még jelszó kell', timeout=10000)
                page.locator('#askInput').fill(password)
                page.locator('#askOk').click()
                expect(page.locator('#view-home')).to_be_visible(timeout=10000)
                page.locator('#tab-share').click()
                page.locator('#shareScreen').click()
                page.locator('#shareFormat').select_option('lossless')  # (pixel exact: SLP1, not H.265)
                page.locator('#btnShare').click()
                expect(page.locator('#roomLink')).to_have_value(re.compile('^' + re.escape(url) + '/#'), timeout=10000)
                expect(page.locator('#ask')).to_be_hidden()
                room = page.locator('#roomLink').input_value().split('#')[1]
                proc = subprocess.run([args.cli.resolve(), 'view', '--server', url, '--code', room,
                                       '--seconds', '6', '--tcp'], check=True, capture_output=True,
                                      text=True, timeout=15)
                line = next(s for s in proc.stdout.splitlines() if s.startswith('RESULT '))
                result = json.loads(line[7:])
                print(f'Chromium {browser.version} → C++ decoder', line)
                assert result['frames'] >= 10, page.locator('#encoderStatus').inner_text()
                assert result['pixelErrors'] == 0
                assert result['firstPixelSha256'] == hashlib.sha256(expected).hexdigest()
                assert result['aead'] == 'chacha20-poly1305'
                browser.close()
        finally:
            node.terminate()
            node.wait(timeout=10)


if __name__ == '__main__':
    main()
