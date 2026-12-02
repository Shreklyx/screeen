"""Test a Chromium host against the production C++ session engine and SLP1 decoder.

Usage: python test/browser/to_native.py /absolute/path/to/ss-cli
Requires the dependencies documented by pixel_session.py and an installed Chromium.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import sync_playwright
from pixel_session import ROOT, TRACK, WIDTH, HEIGHT, port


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
                page.locator('#hostPassword').fill(password)
                page.locator('#btnShare').click()
                page.wait_for_function("document.querySelector('#roomLink').value.startsWith(location.origin)")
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
