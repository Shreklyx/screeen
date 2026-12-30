"""A computer's sound in the browser: heard, not only received.

The real native sharer (ss-cli: the apps' C++ engine) sends a tone – 440 Hz on the left, 660 Hz on the right – with the
time a Windows computer tells: since 1970. A Chromium page opens its invitation without a click, so the browser keeps the
sound off at first; packets go on coming meanwhile. One click, and what goes to the speakers is measured there: the left
tone on the left, the right one on the right, neither across. The picture goes on all along.

Usage: python test/browser/sound_native.py /absolute/path/to/ss-cli [--player FILE]
--player: another version of the page's player (public/direct-audio.js), to see this check fail with it.
Chromium is started muted (Playwright's default): nothing is heard in the room, only measured in the page.
"""
import argparse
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
from control_native import wait_line
from pixel_session import ROOT, port

# how loud the two tones are where the page's sound leaves for the speakers (the middle one of 12 pieces of 100 ms: whole
# waves of both); `at`: a page that stopped answers nothing
MEASURE = """async () => {
  const a = viewer.direct?.audio;
  if (!a) return { state: 'no sound opened' };
  const split = a.ctx.createChannelSplitter(2);
  const ears = [0, 1].map((c) => {
    const ear = a.ctx.createAnalyser();
    ear.fftSize = 32768;
    split.connect(ear, c);
    return ear;
  });
  a.gain.connect(split);
  await new Promise((r) => setTimeout(r, 900)); // (the analysers fill)
  const piece = a.ctx.sampleRate / 10;
  const level = (data, hz) => {
    let re = 0, im = 0;
    for (let i = 0; i < piece; i++) {
      const w = (2 * Math.PI * hz * i) / a.ctx.sampleRate;
      re += data[i] * Math.cos(w);
      im += data[i] * Math.sin(w);
    }
    return (2 * Math.hypot(re, im)) / piece;
  };
  const got = { left: [], right: [], across: [] };
  for (let i = 0; i < 12; i++) {
    await new Promise((r) => setTimeout(r, 100));
    const [l, r] = ears.map((ear) => { const d = new Float32Array(ear.fftSize); ear.getFloatTimeDomainData(d); return d.subarray(d.length - piece); });
    got.left.push(level(l, 440)); got.right.push(level(r, 660)); got.across.push(Math.max(level(l, 660), level(r, 440)));
  }
  a.gain.disconnect(split);
  const middle = (v) => Math.round(v.sort((x, y) => x - y)[v.length >> 1] * 1000) / 1000;
  return { state: a.ctx.state, volume: a.gain.gain.value, left: middle(got.left), right: middle(got.right), across: middle(got.across), wait: a.wait };
}"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cli', type=Path)
    parser.add_argument('--player', type=Path)
    args = parser.parse_args()
    http = port(socket.SOCK_STREAM)
    url = f'http://127.0.0.1:{http}'
    ok = lambda what: print('ok -', what, flush=True)
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST='127.0.0.1', PORT=str(http), HOST_PASSWORD='ci', DIRECT_PORT=str(port(socket.SOCK_DGRAM)), DATA_DIR=state)
        server, root = [os.environ['SCREEEN_SERVER_BINARY']] if os.environ.get('SCREEEN_SERVER_BINARY') else ['node', 'server/server.js'], ROOT
        if args.player:  # (from a copy of the website: what a worklet asks for does not pass through Playwright's routes)
            server, root = ['node', 'server/server.js'], Path(state) / 'site'
            for part in ('server', 'public', 'node_modules'):
                shutil.copytree(ROOT / part, root / part)
            shutil.copy(ROOT / 'package.json', root)
            shutil.copy(args.player, root / 'public' / 'direct-audio.js')
        node = subprocess.Popen(server, cwd=root, env=env)
        host = None
        log = Path(state) / 'host.log'
        try:
            for _ in range(100):
                try:
                    with urlopen(url + '/healthz', timeout=1):
                        break
                except OSError:
                    time.sleep(0.1)
            with open(log, 'w') as out:
                host = subprocess.Popen([args.cli.resolve(), 'host', '--server', url, '--password', 'ci', '--card', 'sound', '--size', '640x360', '--tone',
                                         '--clock-1970', '--seconds', '60', '--invite', '3600:5:5'], stdout=out, stderr=subprocess.STDOUT)
            link = wait_line(log, 'INVITE').split()[0]
            with sync_playwright() as pw:
                # (without a window Chromium lets sound start by itself: here as in everybody's browser)
                browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM') or shutil.which('chromium'),
                                             args=['--autoplay-policy=document-user-activation-required'])
                page = browser.new_page()
                page.goto(f'{url}/#{link}')
                # the picture is there, the sound waits for a click – with everything that comes in the meantime. (Every look
                # Playwright takes at the page counts as its user's gesture: so none until the sound was opened and kept off.)
                page.wait_for_timeout(5000)
                expect(page.locator('#directCanvas')).to_have_attribute('width', '640', timeout=5000)
                expect(page.locator('#btnUnmute')).to_be_visible(timeout=1000)
                assert page.evaluate("() => viewer.direct.audio.ctx.state") == 'suspended', 'the browser should have kept the sound off'
                ok('opened from a link: the picture goes, the sound waits for a click')
                page.locator('#btnUnmute').click()
                page.wait_for_timeout(700)
                got = page.evaluate(MEASURE)
                print(f'Chromium {browser.version}:', got, flush=True)
                volume = got.get('volume') or 1
                assert got['state'] == 'running' and abs(got['left'] / volume - 0.5) < 0.02 and abs(got['right'] / volume - 0.3) < 0.02 and got['across'] < 0.01, got
                ok('after the click: the left tone on the left, the right one on the right')
                # muted on this side and back again: the same
                page.evaluate("() => { viewer.muted = true; syncDirectVolume(); }")
                page.wait_for_timeout(200)
                quiet = page.evaluate(MEASURE)
                page.evaluate("() => { viewer.muted = false; syncDirectVolume(); }")
                page.wait_for_timeout(200)
                again = page.evaluate(MEASURE)
                assert quiet['left'] == quiet['right'] == 0, quiet
                assert abs(again['left'] / volume - 0.5) < 0.02 and abs(again['right'] / volume - 0.3) < 0.02, again
                ok('muted here: silence; back again: heard')
                browser.close()
        finally:
            if host:
                host.send_signal(signal.SIGTERM)
                host.wait(timeout=10)
            node.terminate()
            node.wait(timeout=10)


if __name__ == '__main__':
    main()
