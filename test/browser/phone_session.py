"""A phone's browser as a computer's mouse and keyboard, against the real native sharer (ss-cli: the apps' C++ engine).

A Chromium page that is a phone (its size, its touch screen, no mouse) signs in to the account and controls one of its
computers. The fingers are the browser's own touch input, the on-screen keyboard its own input method (composition,
corrections), so what is tried is the page as a phone's browser runs it – not a real phone, nor a real one's keyboard. The
sharer writes down every event it applied: that is what is checked, not what the page thinks it sent.

 - the four corners and the middle of the picture, upright and sideways, made bigger, moved, on the other screen too
 - touch, double touch, long touch, touch and drag, two fingers; both ways of pointing
 - Hungarian letters, emoji, a word corrected by the keyboard, Backspace, a long text; a shortcut; a real keyboard's keys
 - the tools fold; the picture is neither under them nor under the keyboard; the way back is always there

Usage: python test/browser/phone_session.py /absolute/path/to/ss-cli [--shots DIR] [--part places|touches|keys]
(when none is named: all three at the same time, each with its own server, computer and browser. A part is over in less
than half a minute: macOS 27 closes an app that has shown no window for that long, and a headless browser is one.)
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from urllib.request import urlopen

from playwright.sync_api import expect, sync_playwright
from control_native import wait_line
from own_native import approve
from pixel_session import ACCOUNT_PASSWORD, ROOT, create_account, port

NAME = 'Dolgozó PC'
UPRIGHT, SIDEWAYS = {'width': 390, 'height': 780}, {'width': 844, 'height': 390}

# the part of the window the on-screen keyboard leaves: Chromium's emulated phone has no keyboard of its own
VIEWPORT = """
(() => {
  const real = window.visualViewport, fake = new EventTarget();
  let covered = 0;
  Object.defineProperties(fake, {
    width: { get: () => real.width }, height: { get: () => real.height - covered }, scale: { get: () => 1 },
    offsetTop: { get: () => 0 }, offsetLeft: { get: () => 0 },
  });
  Object.defineProperty(window, 'visualViewport', { get: () => fake });
  window.__keyboard = (px) => { covered = px; fake.dispatchEvent(new Event('resize')); };
  addEventListener('resize', () => fake.dispatchEvent(new Event('resize')));
})();
"""


def until(page, js, timeout=5000):
    """Waits for the page to say yes (Playwright's own way needs "unsafe-eval", which the page's CSP rightly refuses)."""
    end = time.monotonic() + timeout / 1000
    while not page.evaluate(js):
        assert time.monotonic() < end, f'not in {timeout} ms: {js}'
        time.sleep(0.02)


class Phone:
    """Fingers and an input method, as the browser gets them from the system (the DevTools protocol)."""

    def __init__(self, page):
        self.page = page
        self.cdp = page.context.new_cdp_session(page)

    def touch(self, kind, *points):
        self.cdp.send('Input.dispatchTouchEvent', {'type': kind, 'touchPoints': [{'x': x, 'y': y, 'id': i} for i, (x, y) in enumerate(points)]})

    def tap(self, x, y, held=0.03):
        self.touch('touchStart', (x, y))
        time.sleep(held)
        self.touch('touchEnd')

    def slide(self, *ways, steps=8, pause=0.016):
        """Fingers from … to …, together."""
        self.touch('touchStart', *[a for a, _ in ways])
        for i in range(1, steps + 1):
            self.touch('touchMove', *[(a[0] + (b[0] - a[0]) * i / steps, a[1] + (b[1] - a[1]) * i / steps) for a, b in ways])
            time.sleep(pause)
        self.touch('touchEnd')

    def compose(self, text, replace=None):
        """The word being written, as an input method shows it (replace: this many characters before it are its own again)."""
        more = {} if replace is None else {'replacementStart': replace[0], 'replacementEnd': replace[1]}
        self.cdp.send('Input.imeSetComposition', {'text': text, 'selectionStart': len(text), 'selectionEnd': len(text), **more})

    def commit(self, text):
        self.cdp.send('Input.insertText', {'text': text})


class Computer:
    """What the sharer applied (its log: a line for every event)."""

    def __init__(self, log):
        self.log = log
        self.seen = 0

    def events(self):
        return [json.loads(line[3:]) for line in self.log.read_text(errors='replace').splitlines() if line.startswith('IN ')]

    def since(self, wait=0.35, none=False):
        """The events since the last look: until nothing more has come for so long. A slow computer has 3 s for the first one –
        unless there may be none."""
        n, at, end = self.seen, time.monotonic(), time.monotonic() + 3
        while time.monotonic() < end and (time.monotonic() - at < wait or n == self.seen and not none):
            time.sleep(0.05)
            if len(self.events()) != n:
                n, at = len(self.events()), time.monotonic()
        new = self.events()[self.seen:]
        self.seen += len(new)
        return new

    def text(self, new):
        """What a text field there holds now: text and its Backspaces, Enters."""
        out = []
        for e in new:
            if 'text' in e:
                out += list(e['text'])
            elif e.get('key') == 0x2A and e['down']:
                out = out[:-1]
            elif e.get('key') == 0x28 and e['down']:
                out.append('\n')
        return ''.join(out)


def clicks(new):
    """[(button, x, y)]: each press with the place the pointer was at; each one is let go."""
    out, at, down = [], None, set()
    for e in new:
        if 'to' in e:
            at = e['to']
        elif 'button' in e:
            if e['down']:
                assert e['button'] not in down, new
                down.add(e['button'])
                out.append((e['button'], round(at[0], 4), round(at[1], 4)))
            else:
                down.discard(e['button'])
    assert not down, f'held: {down}'
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('cli', type=Path)
    parser.add_argument('--shots', type=Path)
    parser.add_argument('--part', choices=['places', 'touches', 'keys'])
    args = parser.parse_args()
    if not args.part:
        parts = [subprocess.Popen([sys.executable, __file__, *sys.argv[1:], '--part', p]) for p in ('places', 'touches', 'keys')]
        sys.exit(max([p.wait() for p in parts]))
    cli = args.cli.resolve()
    http = port(socket.SOCK_STREAM)
    url = f'http://127.0.0.1:{http}'
    ok = lambda what: print('ok -', what, flush=True)
    if args.shots:
        args.shots.mkdir(parents=True, exist_ok=True)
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
                context = browser.new_context(viewport=UPRIGHT, has_touch=True, is_mobile=True, device_scale_factor=2)
                page = context.new_page()
                page.add_init_script(VIEWPORT)
                page.on('pageerror', lambda e: problems.append(str(e)))
                page.goto(url)
                create_account(page, 'anna')
                expect(page.locator('#pane-computers')).to_be_visible(timeout=10000)
                shot = lambda name: args.shots and page.screenshot(path=str(args.shots / f'{name}.png'))
                box = lambda sel: page.locator(sel).bounding_box()

                # 1. the three tabs at the bottom of a small screen, big enough for a thumb, nothing wider than the screen
                tabs = [box(f'#tab-{t}') for t in ('computers', 'rooms', 'share')]
                bar = box('.home-tabs')
                assert bar['y'] + bar['height'] >= UPRIGHT['height'] - 1 and all(t['height'] >= 44 and t['width'] >= 90 for t in tabs), (bar, tabs)
                assert page.evaluate('() => document.documentElement.scrollWidth <= innerWidth')
                for t in ('rooms', 'share', 'computers'):
                    page.locator(f'#tab-{t}').tap()
                    expect(page.locator(f'#pane-{t}')).to_be_visible()
                ok('a small screen: the three tabs at the bottom, each opens its part')

                subprocess.run([cli, 'account', '--server', url, '--login', f'anna:{ACCOUNT_PASSWORD}', '--token-file', str(token), '--seconds', '2'],
                               capture_output=True, timeout=20)
                with open(log, 'w') as out:
                    host = subprocess.Popen([cli, 'host', '--server', url, '--account-token-file', str(token), '--computer', f'{NAME}:windows',
                                             '--card', 'telefon', '--seconds', '240', '--kind', 'remote', '--device-key', str(Path(state) / 'host.key'),
                                             '--device-name', NAME, '--trust-file', str(trust), '--own-devices', '--always-on', '--unattended',
                                             '--screens', '2', '--log-input', '--key-repeat', '300:50', '--double-click', '700'], stdout=out, stderr=subprocess.STDOUT)
                wait_line(log, 'CODE')
                approve(page, NAME)
                shot('1-gepek')
                page.locator('#computerList li', has_text=NAME).get_by_role('button', name=f'Irányítás: {NAME}').tap()
                expect(page.locator('#touchBar')).to_be_visible(timeout=20000)
                expect(page.locator('#directCanvas')).to_be_visible(timeout=20000)
                page.wait_for_timeout(1000)  # (the picture has settled in)
                phone, pc = Phone(page), Computer(log)
                pc.since(none=True)

                def picture():
                    """The shared picture's own box in the window (its element also has black beside it)."""
                    return page.evaluate("""() => {
                      const c = document.querySelector('#directCanvas'), r = c.getBoundingClientRect(), s = Math.min(r.width / c.width, r.height / c.height);
                      return { x: r.x + (r.width - c.width * s) / 2, y: r.y + (r.height - c.height * s) / 2, w: c.width * s, h: c.height * s };
                    }""")

                seen = lambda: page.evaluate("""() => {
                  const r = document.querySelector('#picturePlace').getBoundingClientRect(); return { x: r.x, y: r.y, w: r.width, h: r.height }; }""")

                def on_screen(fx, fy):
                    p = picture()
                    return p['x'] + fx * p['w'], p['y'] + fy * p['h']

                def same_place(points, what, near=0.004):
                    """A touch on each of these places of the picture clicks that place."""
                    for fx, fy in points:  # (too far from each other to be a double touch)
                        phone.tap(*on_screen(fx, fy))
                    got = clicks(pc.since())
                    if len(got) != len(points):
                        shot('hiba')
                        there = page.evaluate("(l) => l.map(([x, y]) => { const e = document.elementFromPoint(x, y); return [Math.round(x), Math.round(y), e && (e.id || e.className)]; })", [on_screen(*q) for q in points])
                        raise AssertionError((what, got, there, seen(), picture()))
                    p = picture()
                    for (fx, fy), (button, x, y) in zip(points, got):
                        # (as near as a CSS pixel of this phone is, or nearer)
                        assert button == 1 and abs(x - fx) <= max(near, 1.01 / p['w']) and abs(y - fy) <= max(near, 1.01 / p['h']), (what, (fx, fy), (x, y))

                FIVE = [(0.02, 0.03), (0.98, 0.03), (0.02, 0.97), (0.98, 0.97), (0.5, 0.5)]
                def places():
                    same_place(FIVE, 'upright')
                    tools = page.evaluate("""() => [...document.querySelectorAll('.touch-line button')].filter((b) => b.offsetParent)
                      .map((b) => { const r = b.getBoundingClientRect(); return [b.id, r.left, r.right, r.width, r.height, b.scrollWidth <= b.clientWidth]; })""")
                    assert len(tools) >= 10 and all(l >= 0 and r <= UPRIGHT['width'] and w >= 44 and h >= 44 and whole for _, l, r, w, h, whole in tools), tools
                    ok('upright: the four corners and the middle – each touch clicks where it is')
                    shot('2-allo')

                    page.set_viewport_size(SIDEWAYS)
                    page.wait_for_timeout(500)
                    same_place(FIVE, 'sideways')
                    shot('3-fekvo')
                    ok('sideways: the same')

                    # the whole screen, as the browser gives it: the same places, and what the page has to say is seen there too
                    page.locator('#touchFull').tap()
                    until(page, "() => document.fullscreenElement?.id === 'watch'")
                    page.wait_for_timeout(300)
                    same_place(FIVE[:4:3], 'the whole screen')
                    page.locator('#touchWay').tap()
                    expect(page.locator('#watch > #toast')).to_contain_text('Érintőpad')
                    page.locator('#touchWay').tap()
                    page.locator('#touchFull').tap()
                    until(page, "() => !document.fullscreenElement && document.body === document.querySelector('#toast').parentNode")
                    page.wait_for_timeout(300)
                    ok('the whole screen: the same places; the page\'s messages are seen in it')

                    # 2. made bigger with two fingers: nothing goes to the computer; then what is in view is clicked where it is
                    mx, my = on_screen(0.5, 0.5)
                    phone.slide(((mx - 20, my), (mx - 140, my)), ((mx + 20, my), (mx + 140, my)))
                    page.wait_for_timeout(300)
                    zoom = page.evaluate('() => viewer.touch.zoom')
                    assert zoom > 3, zoom
                    assert pc.since(none=True) == [], 'two fingers apart: nothing for the computer'
                    def in_view():
                        p, s = picture(), seen()
                        left, right = max(p['x'], s['x']), min(p['x'] + p['w'], s['x'] + s['w'])
                        top, bottom = max(p['y'], s['y']), min(p['y'] + p['h'], s['y'] + s['h'])
                        at = lambda x, y: ((x - p['x']) / p['w'], (y - p['y']) / p['h'])
                        a, b = at(left + 12, top + 12), at(right - 12, bottom - 12)
                        return [(a[0], a[1]), (b[0], a[1]), (a[0], b[1]), (b[0], b[1]), ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2)]

                    same_place(in_view(), 'made bigger', 0.002)
                    before = picture()
                    s = seen()
                    phone.slide(((s['x'] + 300, s['y'] + 120), (s['x'] + 160, s['y'] + 60)))
                    page.wait_for_timeout(200)
                    assert picture()['x'] < before['x'] - 60, 'one finger moves the bigger picture'
                    assert pc.since(none=True) == [], 'and nothing goes to the computer'
                    same_place(in_view(), 'moved', 0.002)
                    page.set_viewport_size(UPRIGHT)
                    page.wait_for_timeout(500)
                    assert page.evaluate('() => viewer.touch.zoom') > 3
                    same_place(in_view(), 'turned while bigger', 0.002)
                    shot('4-nagyitva')
                    ok(f'made {zoom:.1f}× bigger, moved, turned: the corners and the middle of what is seen are clicked where they are')
                    mx, my = on_screen(*in_view()[4])
                    phone.slide(((mx - 150, my), (mx - 10, my)), ((mx + 150, my), (mx + 10, my)))
                    page.wait_for_timeout(200)
                    assert page.evaluate('() => viewer.touch.zoom') == 1
                    pc.since(none=True)

                    # 3. the other screen – an upright one: asked for with one touch, its picture comes, and is clicked where it is
                    expect(page.locator('#touchScreen')).to_contain_text('Képernyő 1/2')
                    page.locator('#touchScreen').scroll_into_view_if_needed()
                    page.locator('#touchScreen').tap()
                    expect(page.locator('#touchScreen')).to_contain_text('Képernyő 2/2', timeout=5000)
                    until(page, "() => { const c = document.querySelector('#directCanvas'); return c.height > c.width; }", timeout=5000)
                    page.wait_for_timeout(400)
                    same_place(FIVE, 'the other screen, upright')
                    shot('5-masik-kepernyo')
                    page.set_viewport_size(SIDEWAYS)
                    page.wait_for_timeout(500)
                    same_place(FIVE, 'the other screen, sideways', 0.008)
                    page.set_viewport_size(UPRIGHT)
                    page.locator('#touchScreen').scroll_into_view_if_needed()
                    page.locator('#touchScreen').tap()
                    expect(page.locator('#touchScreen')).to_contain_text('Képernyő 1/2', timeout=5000)
                    until(page, "() => { const c = document.querySelector('#directCanvas'); return c.width > c.height; }", timeout=5000)
                    page.wait_for_timeout(400)
                    same_place(FIVE, 'back on the first screen')
                    ok('the computer\'s other screen and back: the picture turns, and each touch clicks where it is')

                def touches():
                    # 4. what the touches mean
                    x, y = on_screen(0.4, 0.6)
                    phone.tap(x, y)
                    time.sleep(0.08)
                    phone.tap(x + 9, y - 6)
                    got = clicks(pc.since())
                    assert len(got) == 2 and got[0] == got[1], got
                    times = [e['t'] for e in pc.events()[-8:] if e.get('button') and e['down']]
                    assert times[-1] - times[-2] < 480, times
                    ok(f'a double touch: two clicks at the same place, {times[-1] - times[-2]:.0f} ms apart (a double click)')
                    time.sleep(0.5)
                    phone.tap(x, y, held=0.65)
                    got = clicks(pc.since())
                    assert [g[0] for g in got] == [2] and abs(got[0][1] - 0.4) < 0.006, got
                    ok('a long touch: one right click there')
                    page.locator('#touchRight').tap()
                    expect(page.locator('#touchRight')).to_have_attribute('aria-pressed', 'true')
                    phone.tap(x, y)
                    time.sleep(0.4)
                    expect(page.locator('#touchRight')).to_have_attribute('aria-pressed', 'false')
                    phone.tap(x, y)
                    assert [g[0] for g in clicks(pc.since())] == [2, 1]
                    ok('the right button\'s own tool: for the next touch only')
                    time.sleep(0.5)
                    # a touch, and one that stays and moves: one click, then a drag – far enough apart not to be a double click
                    phone.tap(x, y)
                    time.sleep(0.1)
                    phone.touch('touchStart', (x, y))
                    time.sleep(0.25)
                    for i in range(1, 11):
                        phone.touch('touchMove', (x + i * 8, y + i * 3))
                        time.sleep(0.03)
                    time.sleep(0.3)
                    phone.touch('touchMove', (x + 100, y + 40))
                    phone.touch('touchEnd')
                    new = pc.since()
                    downs = [e['t'] for e in new if e.get('button') == 1 and e['down']]
                    assert len(clicks(new)) == 2 and 700 < downs[1] - downs[0] < 1500, new  # (this computer's: 700 ms)
                    held = [e for e in new if e['t'] >= downs[1]]
                    moves = [e['to'] for e in held if 'to' in e]
                    p = picture()
                    assert abs(clicks(new)[1][1] - 0.4) < 0.006 and abs(moves[-1][0] - (x + 100 - p['x']) / p['w']) < 0.006 and held[-1].get('button') == 1 and not held[-1]['down'], (held, p)
                    ok(f'a touch and one that stays: a drag ({downs[1] - downs[0]:.0f} ms after the click – not a double click), let go where the finger was')
                    page.locator('#touchHold').tap()
                    time.sleep(0.6)
                    phone.slide(((x, y), (x - 80, y - 30)))
                    new = pc.since()
                    assert len(clicks(new)) == 1 and len([e for e in new if 'to' in e]) >= 5, new
                    page.locator('#touchHold').tap()
                    phone.slide(((x, y), (x - 80, y - 30)))
                    assert clicks(pc.since()) == []
                    ok('the drag tool: a finger that moves holds; without it: it only points')
                    phone.slide(((x - 30, y + 40), (x - 30, y - 40)), ((x + 30, y + 40), (x + 30, y - 40)))
                    new = pc.since()
                    wheel = sum(e['wheel'][0] for e in new if 'wheel' in e)
                    assert wheel < -200 and clicks(new) == [], new
                    ok(f'two fingers up: the wheel ({wheel / 120:.1f} notches down), no click')
                    # beside the picture (upright there is black above it): nothing
                    p = picture()
                    phone.tap(p['x'] + 50, p['y'] - 60)
                    assert pc.since(none=True) == []
                    ok('a touch on the black beside the picture: nothing')

                    # 5. the other way: the finger moves the pointer from where it is
                    page.locator('#touchWay').tap()
                    expect(page.locator('#touchWay')).to_contain_text('Érintőpad')
                    pc.since(none=True)
                    start = page.evaluate('() => viewer.touch.cursor')
                    low = box('#picturePlace')['y'] + box('#picturePlace')['height'] - 70  # (above the tools, however tall their words make them)
                    phone.slide(((100, low), (160, low)))
                    new = pc.since()
                    last = [e['to'] for e in new if 'to' in e][-1]
                    assert last[0] > start['x'] + 0.1 and abs(last[1] - start['y']) < 0.02 and clicks(new) == [], (start, last)
                    phone.tap(320, 200)
                    got = clicks(pc.since())
                    assert len(got) == 1 and abs(got[0][1] - last[0]) < 0.001 and abs(got[0][2] - last[1]) < 0.001, (last, got)
                    ok('trackpad: the finger moves the pointer, a touch anywhere clicks at the pointer')
                    page.locator('#touchHold').tap()
                    phone.slide(((100, low), (150, low)))
                    phone.slide(((100, low), (150, low + 40)))
                    assert [e for e in pc.since() if e.get('button')] != [] and page.evaluate("() => document.querySelector('#touchHold').getAttribute('aria-pressed')") == 'true'
                    page.locator('#touchHold').tap()
                    new = pc.since()
                    assert [(e['button'], e['down']) for e in new if 'button' in e] == [(1, False)], new
                    ok('trackpad: the drag tool holds while the finger is put back, and lets go when it is turned off')
                    page.locator('#touchWay').tap()

                def keys():
                    # 6. the on-screen keyboard
                    page.locator('#touchKeyboard').scroll_into_view_if_needed()
                    page.locator('#touchKeyboard').tap()
                    expect(page.locator('#touchField')).to_be_focused()
                    page.evaluate('() => __keyboard(330)')
                    page.wait_for_timeout(300)
                    bar, stage = box('#touchBar'), box('#picturePlace')
                    assert bar['y'] + bar['height'] <= UPRIGHT['height'] - 330 + 1 and stage['y'] + stage['height'] <= bar['y'] + 1 and stage['height'] > 150, (bar, stage)
                    p = picture()
                    assert p['y'] >= stage['y'] - 1 and p['y'] + p['h'] <= stage['y'] + stage['height'] + 1, (p, stage)
                    page.evaluate("() => toast('Üzenet a billentyűzet fölött')")
                    page.wait_for_timeout(700)
                    says = page.evaluate("() => { const t = document.querySelector('#toast'), r = t.getBoundingClientRect(), z = (e) => Number(getComputedStyle(e).zIndex); return [r.top, r.bottom, z(t) > z(document.querySelector('#watch'))]; }")
                    assert says[0] >= 0 and says[1] < bar['y'] and says[2], says
                    shot('6-billentyuzet')
                    pc.since(none=True)
                    # letter by letter, as a phone's keyboard puts a word together; then the word corrected, a space, an emoji
                    for i in range(1, 6):
                        phone.compose('arvíz'[:i])
                        time.sleep(0.02)
                    phone.compose('árvíztűrő')
                    phone.commit('árvíztűrő')
                    phone.commit(' ')
                    phone.commit('👨‍👩‍👧')
                    phone.commit('😀')
                    new = pc.since()
                    assert pc.text(new) == 'árvíztűrő 👨‍👩‍👧😀', (pc.text(new), new)
                    assert all('text' in e or e.get('key') == 0x2A for e in new), new
                    page.keyboard.press('Backspace')
                    left = pc.since()
                    assert [e.get('key') for e in left] == [0x2A, 0x2A], left  # (one Backspace, down and up)
                    ok('a word written, corrected with its accents, a space, two emoji, a Backspace: all of it once')
                    # a correction after the space: the keyboard takes back what is committed
                    start = page.evaluate("() => document.querySelector('#touchField').value.length")
                    phone.commit('tehn ')
                    phone.compose('then', replace=(start, start + 4))
                    phone.commit('then')
                    page.evaluate("() => { const f = document.querySelector('#touchField'); f.setSelectionRange(f.value.length, f.value.length); }")
                    new = pc.since()
                    assert pc.text(new) == page.evaluate("(n) => document.querySelector('#touchField').value.slice(n)", start), (pc.text(new), new)
                    ok(f'a word corrected after it was written: the computer has what the keyboard has ({pc.text(new)!r})')
                    long = 'Hosszú szöveg: Árvíztűrő tükörfúrógép, „idézet” – 3 €; 😀 ' * 60
                    phone.commit(long)
                    until(page, '() => !viewer.control.ctl.writing', timeout=15000)
                    assert pc.text(pc.since()) == long
                    ok(f'a long text ({len(long)} characters): as it is, once')
                    phone.commit('sor\n')
                    assert pc.text(pc.since()) == 'sor\n'
                    # a shortcut: the tool's Ctrl and a letter of the keyboard
                    page.locator('#touchKeys').tap()
                    ctrl = page.locator('.touch-keys [data-mod="224"]')
                    ctrl.tap()
                    expect(ctrl).to_have_attribute('aria-pressed', 'true')
                    expect(page.locator('#touchField')).to_be_focused()
                    phone.compose('z')
                    new = pc.since()
                    assert [(e.get('key'), e.get('down'), e.get('text')) for e in new] == [(224, True, None), (None, None, 'z'), (224, False, None)], new
                    expect(ctrl).to_have_attribute('aria-pressed', 'false')
                    phone.commit('alma')
                    assert pc.text(pc.since()).endswith('alma')
                    ok('Ctrl for one letter: held while it is typed (the computer presses the key that writes it), then let go')
                    page.locator('#touchCopy').tap()
                    page.locator('#touchPaste').tap()
                    new = pc.since()
                    assert [(e.get('key'), e.get('text')) for e in new] == [(224, None), (None, 'c'), (224, None), (224, None), (None, 'v'), (224, None)], new
                    for usage in (41, 80, 58):  # Esc, left, F1
                        key = page.locator(f'.touch-keys [data-key="{usage}"]')
                        key.scroll_into_view_if_needed()
                        key.tap()
                    new = pc.since()
                    assert [(e['key'], e['down']) for e in new] == [(41, True), (41, False), (80, True), (80, False), (58, True), (58, False)], new
                    ok('Copy, Paste, Esc, an arrow, F1: pressed and let go')
                    # held: the computer repeats it; a modifier held long stays until it is touched again
                    key = page.locator('.touch-keys [data-key="80"]')
                    key.scroll_into_view_if_needed()
                    b = key.bounding_box()
                    phone.tap(b['x'] + 20, b['y'] + 20, held=1.0)
                    new = pc.since()
                    assert [e['down'] for e in new if not e.get('repeat')] == [True, False] and sum(1 for e in new if e.get('repeat')) >= 4, new
                    ok('a key held: the computer repeats it as its own')
                    # a real keyboard, while the field has the focus: keys as keys, nothing written twice
                    page.keyboard.down('ShiftLeft')
                    page.keyboard.press('KeyA')
                    page.keyboard.up('ShiftLeft')
                    new = pc.since()
                    assert [(e.get('key'), e.get('down')) for e in new] == [(225, True), (4, True), (4, False), (225, False)], new
                    ok('a real keyboard\'s keys go as keys, by their place, and write nothing into the field')
                    shot('6b-billentyuzet-billentyukkel')
                    # the keyboard stays while the picture is touched
                    phone.tap(*on_screen(0.5, 0.5))
                    expect(page.locator('#touchField')).to_be_focused()
                    assert len(clicks(pc.since())) == 1
                    page.locator('#touchKeyboard').scroll_into_view_if_needed()
                    page.locator('#touchKeyboard').tap()
                    expect(page.locator('#touchField')).not_to_be_focused()
                    page.evaluate('() => __keyboard(0)')
                    page.wait_for_timeout(300)
                    keys_there = page.evaluate("() => [...document.querySelectorAll('.touch-keys button')].map((b) => b.getBoundingClientRect()).filter((r) => r.left < 0 || r.right > innerWidth || r.height < 38 || r.width < 40).length")
                    assert keys_there == 0 and box('#picturePlace')['height'] > 250, (keys_there, box('#picturePlace'))
                    ok('a touch on the picture leaves the keyboard up; its own tool puts it away')

                    shot('7-billentyuk')

                    # 7. folded: the picture has the screen, the way back is there with one touch
                    full = box('#picturePlace')
                    page.locator('#touchFold').tap()
                    page.wait_for_timeout(200)
                    assert box('#picturePlace')['height'] > full['height'] + 40
                    expect(page.locator('#touchEnd')).to_be_visible()
                    assert box('#touchEnd')['width'] >= 44 and box('#touchEnd')['height'] >= 44
                    shot('8-osszecsukva')
                    same_place(FIVE[:1] + FIVE[4:], 'folded')
                    page.set_viewport_size(SIDEWAYS)
                    page.wait_for_timeout(300)
                    shot('9-osszecsukva-fekvo')
                    page.set_viewport_size(UPRIGHT)
                    # something held when control ends: let go
                    ctrl.evaluate('() => 0')
                    page.locator('#touchFold').tap()
                    ctrl.scroll_into_view_if_needed()
                    ctrl.tap()
                    page.locator('#touchEnd').tap()
                    expect(page.locator('#touchBar')).to_be_hidden()
                    expect(page.locator('#btnControl')).to_have_attribute('aria-pressed', 'false')
                    new = pc.since()
                    assert [(e.get('key'), e.get('down')) for e in new] == [(224, True), (224, False)], new
                    assert not page.evaluate("() => document.querySelector('#watch').classList.contains('pseudo-full')")
                    phone.tap(*on_screen(0.5, 0.5))
                    assert pc.since(none=True) == []
                    shot('10-csak-nezes')
                    ok('one touch ends control: what was held is let go, the page is as it was, a touch does nothing more there')
                    # only watching: bigger here too
                    mx, my = on_screen(0.5, 0.5)
                    phone.slide(((mx - 20, my), (mx - 110, my)), ((mx + 20, my), (mx + 110, my)))
                    assert page.evaluate('() => viewer.touch.zoom') > 2 and pc.since() == []
                    ok('while only watching the picture can be made bigger as well, and nothing is sent')
                    # and once more: the numbering of texts and questions starts anew
                    page.locator('#btnControl').tap()
                    expect(page.locator('#touchBar')).to_be_visible(timeout=10000)
                    page.locator('#touchKeyboard').tap()
                    phone.commit('újra')
                    assert pc.text(pc.since()) == 'újra'
                    ok('control again: what is written arrives again')

                {'places': places, 'touches': touches, 'keys': keys}[args.part]()
                assert not problems, problems
                browser.close()
            host.send_signal(signal.SIGINT)
            host.wait(timeout=20)
            applied = json.loads(wait_line(log, 'INPUT'))
            assert applied['keysHeld'] == 0 and applied['buttonDown'] == applied['buttonUp'] and applied['keyDown'] == applied['keyUp'], applied
            ok(f"in all {applied['buttonDown']} presses and {applied['keyDown']} keys: every one was let go")
        except Exception:
            print('--- the sharer\'s log (end) ---\n' + (log.read_text(errors='replace')[-4000:] if log.exists() else ''), flush=True)
            raise
        finally:
            if host and host.poll() is None:
                host.kill()
            node.terminate()
            node.wait(timeout=10)


if __name__ == '__main__':
    main()
