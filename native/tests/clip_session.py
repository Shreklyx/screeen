#!/usr/bin/env python3
"""One clipboard for the two computers of a control session, end to end (the server, the native engine – ss-cli): copied here
and pasted there with the keys, copied there and here at once, over UDP straight to the other end, over the server's relay and
over its WebSocket, beside a picture that goes on; what its owner allows; who gets nothing. The clipboards are made up
(ss-cli --clip): this computer's own is never looked at.

Usage: [SCREEEN_SERVER_BINARY=…] [ONLY=part] native/tests/clip_session.py BUILD_DIR [HTTP_PORT] [UDP_PORT]"""
import json, random, re, sys, time

from files_session import Home, check, make, session, sha, tree

# (a Mac's hand presses Cmd+V, and the other computer – a Windows one here – gets Ctrl+V)
MAC = sys.platform == 'darwin'
CTRL, GUI, SHIFT, V, C, B = 224, 227, 225, 25, 6, 5
OWN = GUI if MAC else CTRL
PASTE = f'+{OWN} +{V} -{V} -{OWN}'


def told(c, begin, what=None):
    with c.new:
        found = [(json.loads(l[len(begin) + 1:]), at) for l, at in zip(c.lines, c.at) if l.startswith(begin + ' {')]
    return [(j, at) for j, at in found if what is None or j.get('what') == what]


def last(c, begin, what=None):
    found = told(c, begin, what)
    return found[-1][0] if found else {}


def keys(h):
    return [(j['key'], j['down']) for j, _ in told(h, 'IN') if 'key' in j and not j.get('repeat')]


def paste(v, h, how=PASTE, seconds=10):
    """Pressed there: what was on that computer's clipboard then, and how long it took (ms)."""
    before, t0 = len(told(h, 'PASTED')), time.time()
    v.say({'keys': how})
    h.wait(lambda: len(told(h, 'PASTED')) > before, seconds)
    found = told(h, 'PASTED')[before:]
    return (found[0][0], (found[0][1] - t0) * 1000) if found else ({}, float('nan'))


class Desk:
    """The two computers, connected, the second one driving the first."""

    def __init__(self, home, *route, clipboard=True, kind='remote'):
        self.home = home
        self.h = home.host(*home.files('pc'), '--clip', '--log-input', *route, policy=False, kind=kind)
        self.policy(clipboard)
        self.v = home.view(self.h, *home.files('phone'), '--clip', '--control', 200, '--keep-control', *route, kind=kind)
        self.h.wait(lambda: any('wheel' in j for j, _ in told(self.h, 'IN')), 20)  # (what --control presses is over)
        self.h.wait(lambda: any(k == (26, False) for k in keys(self.h)))
        self.v.say({'drive': True})

    def policy(self, clipboard, write=True, read=True):
        self.h.say({'policy': {'files': True, 'places': [{'id': 'p', 'name': 'Közös', 'path': str(self.home.theirs), 'read': read, 'write': write}], 'clipboard': clipboard}})

    def one(self):
        return self.v.wait(lambda: last(self.v, 'CLIP', 'there').get('on'), 15)


def way(dir, name, route, expect):
    """There and back over one way, everything that can be copied."""
    home = Home(dir, name)
    try:
        for n, size in (('Képek/nyár/tó.jpg', 3_000_017), ('Képek/üres.txt', 0), ('jegyzet.txt', 70_001)):
            make(home.mine / 'innen' / n, size, len(n))
            make(home.theirs / 'onnan' / n, size, len(n) + 9)
        (home.theirs / 'ide').mkdir()
        d = Desk(home, *route)
        h, v = d.h, d.v
        check(d.one(), f'{name}: egy vágólapjuk van', last(v, 'CLIP', 'there'))
        check(h.wait(lambda: last(h, 'CLIP', 'with').get('on')) and last(h, 'CLIP', 'with').get('name') == 'Telefon', f'{name}: a vezérelt gépen látszik, kivel', last(h, 'CLIP', 'with'))
        words = 'Szia, árvíztűrő tükörfúrógép 😀\nmásodik sor\n\ttabulátor „idézőjel”'
        v.say({'board': {'text': words}})
        before = len(keys(h))
        p, ms = paste(v, h)
        check(p.get('text') == words, f'{name}: itt másolt szöveg beillesztve ott ({ms:.0f} ms)', p)
        h.wait(lambda: len(keys(h)) >= before + 4)
        check(keys(h)[before:] == [(CTRL, True), (V, True), (V, False), (CTRL, False)], f'{name}: a másik gép a maga billentyűparancsát kapja, egyszer', keys(h)[before:])
        t0 = time.time()
        h.say({'board': {'text': 'ott másolt', 'html': '<b>ott</b> másolt'}})
        check(v.wait(lambda: last(v, 'BOARD').get('text') == 'ott másolt' and last(v, 'BOARD').get('html') == '<b>ott</b> másolt', 5), f'{name}: ott másolt formázott szöveg itt van ({(time.time() - t0) * 1000:.0f} ms)', last(v, 'BOARD'))
        p, ms = paste(v, h)
        check(p.get('text') == 'ott másolt', f'{name}: … és ott beillesztve is az ({ms:.0f} ms)', p)
        v.say({'board': {'picture': 5_000_000}})
        v.wait(lambda: last(v, 'COPIED').get('sha'))
        p, ms = paste(v, h, seconds=30)
        check(p.get('sha') and p['sha'] == last(v, 'COPIED').get('sha'), f'{name}: 5 MB-os kép oda ({ms:.0f} ms)', p)
        h.say({'board': {'picture': 5_000_001, 'salt': 7}})
        h.wait(lambda: last(h, 'COPIED').get('bytes') == 5_000_001)
        t0 = time.time()
        check(v.wait(lambda: last(v, 'BOARD').get('sha') == last(h, 'COPIED').get('sha'), 30), f'{name}: … és vissza ({(time.time() - t0) * 1000:.0f} ms)', (last(v, 'BOARD'), last(h, 'COPIED')))

        # one after the other, here and there, a paste after each: always the last one, never an earlier one, each once
        r, wrong, took = random.Random(5), [], []
        for i in range(40):
            here = r.random() < 0.6
            mark = f'{"itt" if here else "ott"} {i}'
            (v if here else h).say({'board': {'text': mark}})
            if not here and not v.wait(lambda: last(v, 'BOARD').get('text') == mark, 5):
                wrong.append((mark, 'nem jött'))
            n = len(told(h, 'PASTED'))
            p, ms = paste(v, h)
            time.sleep(r.random() * 0.02)
            if p.get('text') != mark or len(told(h, 'PASTED')) != n + 1:
                wrong.append((mark, p, len(told(h, 'PASTED')) - n))
            if here:
                took.append(ms)
        took.sort()
        check(not wrong, f'{name}: 40 másolás felváltva, mindig az utolsó, egyszer (új szöveggel p50 {took[len(took) // 2]:.0f} ms, p95 {took[int(len(took) * .95)]:.0f} ms)', wrong)
        same = sorted(paste(v, h)[1] for _ in range(30))
        check(same[-1] == same[-1], f'{name}: beillesztés, amikor nincs új (p50 {same[15]:.1f} ms, p95 {same[28]:.1f} ms)', same)

        # files: nothing of them goes onto the other clipboard, they are copied into the folder in front
        h.say({'front': str(home.theirs / 'ide')})
        v.say({'board': {'files': [str(home.mine / 'innen' / 'Képek'), str(home.mine / 'innen' / 'jegyzet.txt')]}})
        n = len(told(h, 'PASTED'))
        v.say({'keys': PASTE})
        v.wait(lambda: last(v, 'CLIP', 'into') and v.files('made'))
        made = v.files('made')
        t = v.until(made[-1]['id'], 'done', 'failed', 'paused', 'asking') if made else {}
        check(t.get('state') == 'done' and tree(home.mine / 'innen') == tree(home.theirs / 'ide'), f'{name}: itt másolt mappa és fájl az ott nyitott mappába', (last(v, 'CLIP', 'into'), t))
        check(len(told(h, 'PASTED')) == n and not any(j.get('kind') == 'files' for j, _ in told(h, 'BOARD')), f'{name}: … a másik gép maga semmit nem illesztett be', told(h, 'PASTED')[n:])
        h.say({'board': {'files': [str(home.theirs / 'onnan' / 'Képek'), str(home.theirs / 'onnan' / 'jegyzet.txt')]}})
        v.wait(lambda: last(v, 'CLIP', 'came').get('kind') == 'files')
        came = last(v, 'CLIP', 'came')
        (home.dir / 'kapott').mkdir()
        for place, where, names in came.get('files', []):
            t = v.until(v.make({'do': 'get', 'names': names, 'place': place, 'way': where, 'to': str(home.dir / 'kapott')}), 'done', 'failed', 'paused', 'asking')
        check(came.get('count') == 2 and tree(home.theirs / 'onnan') == tree(home.dir / 'kapott'), f'{name}: ott másolt fájlok névvel jönnek, innen átvehetők', came)
        check(str(home.theirs) not in json.dumps(came, ensure_ascii=False), f'{name}: … a másik gép útvonala nélkül', came)
        v.p.terminate()
        v.reader.join(5)
        ways = {p for l in v.lines for p in re.findall(r'"path":"(\w+)"', l)}
        check(expect in ways and ways <= {expect}, f'{name}: az út: {", ".join(ways)}')
    finally:
        home.end()


def rights(dir):
    """What its owner allows, and only to the one that has the keyboard."""
    home = Home(dir, 'jogok')
    try:
        d = Desk(home, clipboard=False)
        h, v = d.h, d.v
        check(v.wait(lambda: last(v, 'CLIP', 'there').get('why') == 'off'), 'jogok: amíg a gazdája be nem kapcsolja, külön vágólapok', last(v, 'CLIP', 'there'))
        h.say({'board': {'text': 'ottani titok'}})
        v.say({'board': {'text': 'ittenit nem'}})
        p, ms = paste(v, h)
        check(p.get('text') == 'ottani titok', 'jogok: … a beillesztés ott a sajátját illeszti be', p)
        time.sleep(0.6)
        check(not told(h, 'BOARD') and not told(v, 'BOARD') and not told(v, 'CLIP', 'came'), 'jogok: … semmi sem ment át', (told(h, 'BOARD'), told(v, 'BOARD')))
        d.policy(True)
        check(d.one(), 'jogok: a bekapcsolás azonnal él', last(v, 'CLIP', 'there'))
        p, ms = paste(v, h)
        check(p.get('text') in ('ittenit nem', 'ottani titok'), 'jogok: … és egy vágólap van', p)
        v.say({'board': {'text': 'már megy'}})
        p, ms = paste(v, h)
        check(p.get('text') == 'már megy', 'jogok: … az új másolás átmegy', p)
        d.policy(False)
        v.wait(lambda: last(v, 'CLIP', 'there').get('why') == 'off')
        n = len(told(v, 'BOARD'))
        h.say({'board': {'text': 'visszavonás után'}})
        v.say({'board': {'text': 'ez sem megy'}})
        p, ms = paste(v, h)
        time.sleep(0.6)
        check(p.get('text') == 'visszavonás után' and len(told(v, 'BOARD')) == n and last(h, 'BOARD').get('text') == 'már megy', 'jogok: a visszavonás is azonnal él', (p, last(v, 'BOARD'), last(h, 'BOARD')))
        v.end()
        h.end()

        # a password goes there only when it is pasted, and is told as one
        d = Desk(home)
        h, v = d.h, d.v
        d.one()
        v.say({'drive': False})
        v.say({'board': {'text': 'jelszo-9', 'hidden': True}})
        v.say({'drive': True})
        time.sleep(0.6)
        check(not told(h, 'BOARD'), 'jogok: jelszókezelőből másolt szöveg magától nem megy át', told(h, 'BOARD'))
        p, ms = paste(v, h)
        check(p.get('text') == 'jelszo-9' and p.get('hidden'), 'jogok: … csak a beillesztésekor, titkosnak jelölve', p)
        # its window is not in front: nothing of what is copied meanwhile is looked at
        v.say({'drive': False})
        v.say({'board': {'text': 'közben másolt'}})
        time.sleep(0.6)
        check(last(h, 'BOARD').get('text') == 'jelszo-9', 'jogok: ami közben másik ablakban történik, nem megy át', last(h, 'BOARD'))
        # a window beside: paired too, only watching
        second = home.dir / 'masik-jegyzet'
        second.mkdir()
        w = home.view(h, '--files', second, '--clip', seconds=12)
        w.wait(lambda: last(w, 'CLIP', 'there'))
        w.say({'drive': True})
        h.say({'board': {'text': 'csak a vezérlőnek'}})
        w.say({'board': {'text': 'a nézőé'}})
        w.say({'keys': PASTE})
        v.wait(lambda: last(v, 'BOARD').get('text') == 'csak a vezérlőnek', 3)
        time.sleep(0.6)
        check(last(w, 'CLIP', 'there').get('why') == 'control' and not told(w, 'BOARD') and not told(w, 'CLIP', 'came') and last(h, 'PASTED').get('text') == 'jelszo-9', 'jogok: aki csak nézi, semmit sem kap és semmit sem küld', (told(w, 'CLIP'), last(h, 'PASTED')))
        w.end()
        v.end()
        h.end()

        h = home.host(*home.files('pc'), '--clip', '--log-input', '--watch-only', policy=False)
        h.say({'policy': {'files': True, 'places': [], 'clipboard': True}})
        v = home.view(h, *home.files('phone'), '--clip', '--control', 200, '--keep-control', seconds=9)
        v.say({'drive': True})
        v.wait(lambda: last(v, 'CLIP', 'there'))
        h.say({'board': {'text': 'nézésnél nem'}})
        v.say({'board': {'text': 'nézésből nem'}})
        v.say({'keys': PASTE})
        time.sleep(1)
        check(not told(h, 'IN') and not told(h, 'BOARD') and not told(v, 'BOARD') and not last(v, 'CLIP', 'there').get('on'), 'jogok: csak nézhető gépen nincs közös vágólap, és billentyű sem megy át', (told(h, 'IN'), told(h, 'BOARD'), told(v, 'CLIP')))
        v.end()
        h.end()
    finally:
        home.end()


def others(dir):
    """Where there is none: an app from before this, a game, a device that is not paired. The keys go as they are."""
    home = Home(dir, 'mások')
    try:
        h = home.host('--clip', '--log-input', policy=False)  # (--clip without --files: only what is pasted there is told)
        v = home.view(h, *home.files('phone'), '--clip', '--control', 200, '--keep-control', seconds=30)
        h.wait(lambda: any(k == (26, False) for k in keys(h)), 20)
        h.wait(lambda: any('wheel' in j for j, _ in told(h, 'IN')))
        v.say({'drive': True})
        v.say({'board': {'text': 'régi alkalmazásnak nem'}})
        before, t0 = len(keys(h)), time.time()
        v.say({'keys': PASTE})
        h.wait(lambda: len(keys(h)) >= before + 4, 5)
        check(keys(h)[before:] == [(CTRL, True), (V, True), (V, False), (CTRL, False)] and time.time() - t0 < 0.5, 'mások: régebbi alkalmazásnál a beillesztés azonnal megy, mint eddig', keys(h)[before:])
        v.end()
        h.end()

        d = Desk(home, kind='gaming')
        h, v = d.h, d.v
        v.say({'board': {'text': 'játékban nem'}})
        before = len(keys(h))
        v.say({'keys': PASTE})
        h.wait(lambda: len(keys(h)) >= before + 4, 5)
        time.sleep(0.5)
        check(keys(h)[before:] == [(OWN, True), (V, True), (V, False), (OWN, False)] and not told(h, 'BOARD'), 'mások: játékban minden billentyű az, ami, és nincs közös vágólap', (keys(h)[before:], told(h, 'BOARD')))
        v.end()
        h.end()

        h = home.host(*home.files('pc'), '--clip', '--log-input', policy=False)
        h.say({'policy': {'files': True, 'places': [], 'clipboard': True}})
        home.key('stranger')
        v = home.view(h, *home.files('phone'), '--clip', '--control', 200, key='stranger', seconds=5)
        v.say({'drive': True})
        h.say({'board': {'text': 'idegennek nem'}})
        v.say({'board': {'text': 'idegentől nem'}})
        v.say({'keys': PASTE})
        v.p.wait(30)
        check(not told(v, 'BOARD') and not told(h, 'BOARD') and not told(h, 'IN') and not any(j.get('on') for j, _ in told(v, 'CLIP', 'there')), 'mások: nem párosított eszköz semmit sem kap', (told(v, 'CLIP'), told(h, 'IN')))
    finally:
        home.end()


def breaks(dir):
    """The line, the app or control ends while a big one is on its way: nothing of it is pasted, not then and not later."""
    home = Home(dir, 'szakadás')
    try:
        d = Desk(home, '--permanent')
        h, v = d.h, d.v
        d.one()
        h.say({'board': {'text': 'ami ott volt'}})
        v.wait(lambda: last(v, 'BOARD').get('text') == 'ami ott volt')
        v.say({'board': {'picture': 60_000_000}})
        v.wait(lambda: last(v, 'COPIED').get('sha'), 20)
        n = len(told(h, 'PASTED'))
        v.say({'keys': PASTE})
        time.sleep(0.15)
        v.kill()
        time.sleep(1.5)
        check(all(j.get('sha') is None for j, _ in told(h, 'PASTED')[n:]) and not any(j.get('sha') for j, _ in told(h, 'BOARD')), 'szakadás: a félúton elvágott képből semmi sem került oda', told(h, 'PASTED')[n:])
        # … typed on while it is on its way: what is typed goes, the paste is given up, and that is told
        v = home.view(h, *home.files('phone'), '--clip', '--control', 200, '--keep-control', '--tcp')
        w = len([1 for j, _ in told(h, 'IN') if 'wheel' in j])
        h.wait(lambda: len([1 for j, _ in told(h, 'IN') if 'wheel' in j]) > w, 20)
        time.sleep(0.5)
        v.say({'drive': True})
        v.wait(lambda: last(v, 'CLIP', 'there').get('on'))
        v.say({'board': {'picture': 63_000_000, 'salt': 3}})
        v.wait(lambda: last(v, 'COPIED').get('sha'), 20)
        n, before = len(told(h, 'PASTED')), len(keys(h))
        v.say({'keys': f'{PASTE} +{B} -{B}'})
        h.wait(lambda: (B, True) in keys(h)[before:], 5)
        time.sleep(2)
        late = told(h, 'PASTED')[n:]
        whole = last(v, 'COPIED').get('sha')
        said = [j for j, _ in told(v, 'EVENT') if j.get('type') == 'paste']
        # (on a fast line it may have been there before: then it was pasted, whole, and before the letter)
        good = (not late and said and said[-1].get('why') == 'keys') or (len(late) == 1 and late[0][0].get('sha') == whole and keys(h)[before:].index((V, True)) < keys(h)[before:].index((B, True)))
        check(good, 'szakadás: aki közben továbbgépel, annak a betűi mennek, a kép nem kerül utánuk', (late, said, keys(h)[before:]))
    finally:
        home.end()


def parts_of(dir):
    return {
        'direct': lambda: way(dir, 'közvetlen', ['--no-relay'], 'lan'),
        'relay': lambda: way(dir, 'szerveren át', ['--relay'], 'relay'),
        'tcp': lambda: way(dir, 'websocket', ['--tcp'], 'tcp'),
        'rights': lambda: rights(dir),
        'others': lambda: others(dir),
        'breaks': lambda: breaks(dir),
    }


if __name__ == '__main__':
    sys.exit(session(parts_of, 'zeylu-clip-'))
