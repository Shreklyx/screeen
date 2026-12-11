"""Loopback HTTP/WS host and viewer. Synthetic lossless BGRA track in a real browser."""
import hashlib
import os
import re
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).resolve().parents[2]
WIDTH, HEIGHT = 257, 129
# Deterministic opaque pixels with differing channels. The canvas readback uses RGBA.
expected = bytes(value for i in range(WIDTH * HEIGHT)
                 for value in (i * 13 % 256, (i // WIDTH * 7) % 256, i % 251, 255))

TRACK = """
navigator.mediaDevices.getDisplayMedia = async () => {
    const w = 257, h = 129, pixels = new Uint8Array(w * h * 4);
    for (let i = 0; i < w*h; ++i) {
      pixels[4*i] = i % 251;
      pixels[4*i+1] = Math.floor(i/w) * 7;
      pixels[4*i+2] = i * 13;
      pixels[4*i+3] = 255;
    }
    const track = new MediaStreamTrackGenerator({kind: 'video'});
    const writer = track.writable.getWriter();
    let t = 0;
    async function feed() {
      const frame = new VideoFrame(pixels, {format:'BGRA',codedWidth:w,codedHeight:h,timestamp:t,
        colorSpace:{primaries:'bt709',transfer:'iec61966-2-1',matrix:'rgb',fullRange:true}});
      try { await writer.write(frame); }
      finally { frame.close(); }
      t += 80000;
      setTimeout(feed, 80);
    }
    feed();
    return new MediaStream([track]);
};
"""


def port(typ):
    with socket.socket(type=typ) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def main():
    http, udp = port(socket.SOCK_STREAM), port(socket.SOCK_DGRAM)
    url = f"http://127.0.0.1:{http}"
    password = secrets.token_hex(16)
    with tempfile.TemporaryDirectory() as state:
        env = dict(os.environ, HOST="127.0.0.1", PORT=str(http), DIRECT_PORT=str(udp),
                   HOST_PASSWORD=password, DATA_DIR=state)
        node = subprocess.Popen(["node", "server/server.js"], cwd=ROOT, env=env)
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
                host = browser.new_page()
                viewer = browser.new_page()
                host.add_init_script(TRACK)
                host.goto(url)
                host.locator("#hostPassword").fill(password)
                # the lossless picture (pixel exact): the sharer's choice ("Kép: veszteségmentes RGB")
                host.locator("#shareFormat").select_option("lossless")
                host.locator("#btnShare").click()
                expect(host.locator("#roomLink")).to_have_value(re.compile(r"http://127\.0\.0\.1:.+#"), timeout=10000)
                viewer.goto(host.locator("#roomLink").input_value())
                try:
                    expect(viewer.locator("#directCanvas")).to_have_attribute("width", "257", timeout=20000)
                except Exception:
                    print("Host status:", host.locator("#encoderStatus").all_text_contents())
                    print("Viewer status:", viewer.locator("#viewerInfo").all_text_contents())
                    raise
                result = viewer.evaluate("""async () => {
                    const canvas = document.querySelector('#directCanvas');
                    const image = canvas.getContext('2d').getImageData(0,0,canvas.width,canvas.height);
                    const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', image.data));
                    return {hash:Array.from(hash,x=>x.toString(16).padStart(2,'0')).join(''),
                            cipher: viewer.direct.aead, path: viewer.direct.path};
                }""")
                assert result["hash"] == hashlib.sha256(expected).hexdigest(), result
                assert result["cipher"] in {"chacha20-poly1305", "aes-128-gcm"}, result
                print(f"Chromium {browser.version} synthetic BGRA host to viewer canvas:", result)
                browser.close()
        finally:
            node.terminate()
            node.wait(timeout=10)


if __name__ == "__main__":
    main()
