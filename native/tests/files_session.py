#!/usr/bin/env python3
"""Files in a control session, end to end (the server, the native engine – ss-cli): over UDP straight to the other end, over
the server's relay and over its WebSocket, beside a picture that goes on; either end killed in the middle and started again;
rights taken back; who may not even ask. What arrives is compared by SHA-256 of every file.

Usage: [SCREEEN_SERVER_BINARY=…] [ONLY=part] native/tests/files_session.py BUILD_DIR [HTTP_PORT] [UDP_PORT]
APP=PROGRAM (CI only: it keeps the test's device among the app's own paired ones for a while): the real app instead, always
available, with one folder that may be used – its account's phone (ss-cli) copies there and back.
(The parts run side by side, as many as the computer has room for; everything is in a folder of its own under the system's
temporary one, removed at the end.)"""
import hashlib, json, os, pathlib, random, re, shutil, subprocess, sys, tempfile, threading, time, unicodedata, urllib.request

B = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else 'build').resolve()
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8960
UDP = int(sys.argv[3]) if len(sys.argv) > 3 else 4360
WINDOWS = os.name == 'nt'
CLI = B / ('ss-cli.exe' if WINDOWS else 'ss-cli')
ROOT = pathlib.Path(__file__).resolve().parents[2]
SRV = f'http://127.0.0.1:{PORT}'
only = os.environ.get('ONLY')
sys.stdout.reconfigure(encoding='utf-8')

out_lock = threading.Lock()
bad = []


def check(ok, what, why=''):
    with out_lock:
        print(('ok - ' if ok else 'not ok - ') + what + ('' if ok else f': {str(why)[:500]}'), flush=True)
        if not ok:
            bad.append(what)
    return ok


class Cli:
    """One run of ss-cli: its lines as they come, what it is asked on its standard input."""

    def __init__(self, *args):
        self.lines, self.at, self.asks, self.new = [], [], 0, threading.Condition()
        self.p = subprocess.Popen([str(CLI), *map(str, args)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8')
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        for l in self.p.stdout:
            with self.new:
                self.lines.append(l.rstrip('\n'))
                self.at.append(time.time())
                self.new.notify_all()

    def line(self, begin, seconds=15):
        """The first line that begins so (without that)."""
        until = time.time() + seconds
        with self.new:
            while True:
                for l in self.lines:
                    if l.startswith(begin):
                        return l[len(begin):].strip()
                if time.time() > until or (self.p.poll() is not None and not self.reader.is_alive()):
                    return ''
                self.new.wait(0.1)

    def files(self, what):
        with self.new:
            return [json.loads(l[6:]) for l in self.lines if l.startswith('FILES ') and f'"what":"{what}"' in l]

    def wait(self, fn, seconds=30):
        until = time.time() + seconds
        while True:
            v = fn()
            if v or time.time() > until:
                return v
            with self.new:
                self.new.wait(0.05)

    def say(self, j):
        self.p.stdin.write(json.dumps(j, ensure_ascii=False) + '\n')
        self.p.stdin.flush()

    def make(self, j):
        """A transfer; its id (or why not)."""
        self.asks += 1
        ask = self.asks
        self.say({**j, 'ask': ask})
        found = self.wait(lambda: [e for w in ('made', 'refused') for e in self.files(w) if e['ask'] == ask])
        return found[0].get('id') or 'nem: ' + found[0].get('no', '?') if found else 'semmi'

    def answer(self, j):
        self.asks += 1
        ask = self.asks
        self.say({**j, 'ask': ask})
        self.wait(lambda: [e for e in self.files('answer') if e['ask'] == ask and ('end' in e or 'no' in e)])
        a = {'rows': []}
        for e in self.files('answer'):
            if e['ask'] == ask:
                rows = a['rows'] + e.get('rows', [])
                a = {**a, **e, 'rows': rows}
        return a

    def transfer(self, id):
        lists = self.files('transfers')
        return next((t for t in lists[-1]['list'] if t['id'] == id), {}) if lists else {}

    def until(self, id, *states, seconds=60):
        self.wait(lambda: self.transfer(id).get('state') in states, seconds)
        return self.transfer(id)

    def there(self):
        e = self.files('there')
        return e[-1] if e else {}

    def result(self, what='RESULT '):
        self.p.wait(60)
        self.reader.join(5)
        return json.loads(self.line(what) or '{}')

    def finish(self):
        """That was all that was wanted of it: what it has seen (however long it would have stayed)."""
        self.say({'end': True})
        return self.result()

    def kill(self):
        self.p.kill()
        self.p.wait()
        self.reader.join(5)

    def end(self):
        if self.p.poll() is None:
            self.p.terminate()
            try:
                self.p.wait(5)
            except subprocess.TimeoutExpired:
                self.p.kill()


def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def tree(folder):
    return {str(p.relative_to(folder)): 'mappa' if p.is_dir() else sha(p) for p in sorted(folder.rglob('*'))}


def make(p, size, seed=1):
    p.parent.mkdir(parents=True, exist_ok=True)
    r = random.Random(seed)
    with open(p, 'wb') as f:
        block = r.randbytes(1 << 20)
        at = 0
        while at < size:
            f.write(at.to_bytes(8, 'big') + block[8:min(len(block), size - at)] if size - at >= 8 else block[:size - at])
            at += len(block)
        f.truncate(size)


class Home:
    """A computer with a folder it lets its paired phone reach, and the phone's own."""

    def __init__(self, dir, name):
        # (what goes on the command line in plain letters: Windows gives a program those in another encoding)
        self.dir = dir / re.sub(r'\W', '', unicodedata.normalize('NFD', name).encode('ascii', 'ignore').decode())
        for d in ('gep-jegyzet', 'telefon-jegyzet'):
            (self.dir / d).mkdir(parents=True)
        self.theirs, self.mine = self.dir / 'gép', self.dir / 'telefon'
        self.theirs.mkdir()
        self.mine.mkdir()
        self.trust = self.dir / 'trust.txt'
        self.runs = []
        self.phone = self.key('phone')
        self.trust.write_text(self.phone + ' Telefon\n')
        self.pc = self.key('pc')

    def key(self, name):
        c = Cli('account', '--server', SRV, '--device-key', self.dir / f'{name}.key', '--seconds', 0)
        k = c.line('DEVICE ')
        c.end()
        return k

    def host(self, *more, policy=True, kind='remote', room=''):
        h = Cli('host', '--server', SRV, '--password', 'ci', '--pattern', '--seconds', 90, '--kind', kind, '--device-key', self.dir / 'pc.key', '--device-name', 'Irodai PC', '--os', 'windows',
                '--trust-file', self.trust, *(['--resume', room] if room else []), *more)
        self.runs.append(h)
        if policy:
            self.policy(h)
        h.room, h.code, h.token = h.line('ROOM '), h.line('CODE '), h.line('TOKEN ')
        return h

    def policy(self, h, read=True, write=True, files=True):
        h.say({'policy': {'files': files, 'places': [{'id': 'p', 'name': 'Közös', 'path': str(self.theirs), 'read': read, 'write': write}]}})

    def view(self, h, *more, key='phone', kind='remote', seconds=80):
        v = Cli('view', '--server', SRV, '--code', h.room, '--seconds', seconds, '--kind', kind, '--device-key', self.dir / f'{key}.key', '--device-name', 'Telefon', '--expect-host', self.pc, *more)
        self.runs.append(v)
        return v

    def files(self, side):
        return ['--files', self.dir / ('gep-jegyzet' if side == 'pc' else 'telefon-jegyzet')]

    def end(self):
        for r in self.runs:
            r.end()


def halves(folder):
    return [p for p in folder.rglob('*') if p.name.startswith('.zeylu-') or p.name.endswith('.resz')]


def way(dir, name, route, expect):
    """A folder there and back over one way, beside the picture and the mouse."""
    home = Home(dir, name)
    try:
        for n, size in (('Képek/nyár/tó.jpg', 3_000_017), ('Képek/üres.txt', 0), ('Képek/ékezetes árvíztűrő.txt', 1), ('Képek/😀.bin', 262_145), ('nagy.bin', 60_000_003)):
            make(home.mine / n, size, len(n))
        (home.mine / 'Képek' / 'üres mappa').mkdir()
        h = home.host(*home.files('pc'), *route)
        v = home.view(h, *home.files('phone'), *route, '--control', 9000, '--keep-control')  # (the mouse moves 1000 times a second meanwhile)
        check(v.wait(lambda: v.there().get('files')), f'{name}: a másik gép megmondja, mit enged', v.there())
        t0 = time.time()
        put = v.make({'do': 'put', 'from': [str(home.mine / 'Képek'), str(home.mine / 'nagy.bin')], 'place': 'p', 'way': []})
        t = v.until(put, 'done', 'failed', 'paused', 'asking', seconds=40)
        took = time.time() - t0
        check(t.get('state') == 'done' and tree(home.mine) == tree(home.theirs), f'{name}: mappa és nagy fájl oda ({took:.1f} s, 63 MB)', t)
        (home.dir / 'vissza').mkdir()
        t0 = time.time()
        get = v.make({'do': 'get', 'names': ['Képek', 'nagy.bin'], 'place': 'p', 'way': [], 'to': str(home.dir / 'vissza')})
        t = v.until(get, 'done', 'failed', 'paused', 'asking', seconds=40)
        took = time.time() - t0
        check(t.get('state') == 'done' and tree(home.dir / 'vissza') == tree(home.mine), f'{name}: … és vissza ({took:.1f} s)', t)
        a = v.answer({'do': 'find', 'place': 'p', 'way': [], 'text': 'arvizturo'})
        check([r[0] for r in a['rows']] == ['ékezetes árvíztűrő.txt'], f'{name}: keresés a másik gépen', a)
        r = v.finish()
        ways = {p for l in v.lines for p in re.findall(r'"path":"(\w+)"', l)}
        check(ways == {expect} and r.get('frames', 0) > 300 and r.get('control') == 'granted', f'{name}: közben ment a kép és az irányítás ({r.get("frames")} kép, út: {", ".join(ways)}, leghosszabb szünet {r.get("maxGap")} ms)', r)
    finally:
        home.end()


def killed(dir):
    """Either end ends without a word in the middle of it."""
    home = Home(dir, 'megölve')
    try:
        make(home.mine / 'nagy.bin', 150_000_001, 5)
        make(home.theirs / 'onnan.bin', 150_000_001, 6)
        # (a disk that takes its time: both have to be in the middle when one end goes, also where little else is fast)
        slow = ['--disk-mbps', 12]
        h = home.host(*home.files('pc'), *slow, '--permanent')
        v = home.view(h, *home.files('phone'), *slow)
        v.wait(lambda: v.there().get('files'))
        (home.dir / 'ide').mkdir()
        put = v.make({'do': 'put', 'from': [str(home.mine / 'nagy.bin')], 'place': 'p', 'way': []})
        get = v.make({'do': 'get', 'names': ['onnan.bin'], 'place': 'p', 'way': [], 'to': str(home.dir / 'ide')})
        far = lambda c: all(int(c.transfer(x).get('safe', 0)) > 20_000_000 for x in (put, get))
        check(v.wait(lambda: far(v), 40), 'megölve: mindkét irány elindult', (v.transfer(put), v.transfer(get)))
        v.kill()  # the app that asked
        check(not (home.theirs / 'nagy.bin').exists() and not (home.dir / 'ide' / 'onnan.bin').exists(), 'megölve: ami félkész, nem látszik késznek')
        v = home.view(h, *home.files('phone'), *slow)
        v.wait(lambda: v.there().get('files'))
        t = v.until(put, 'paused')
        check(t.get('why') == 'restart' and int(t['safe']) > 20_000_000, 'megölve: az új indulás tud róla', t)
        for x in (put, get):
            v.say({'do': 'go', 'id': x})
        before = {x: int(v.transfer(x)['safe']) for x in (put, get)}
        check(v.wait(lambda: all(int(v.transfer(x).get('safe', 0)) > max(before[x], 45_000_000) for x in (put, get)), 40), 'megölve: onnan megy tovább, ahol tartott', (before, v.transfer(put), v.transfer(get)))
        room = f'{h.code}:{h.token}'
        h.kill()  # the computer it is about
        check(v.until(put, 'waiting').get('why') == 'offline' and v.until(get, 'waiting').get('why') == 'offline', 'megölve: a másik gép nélkül vár', (v.transfer(put), v.transfer(get)))
        h = home.host(*home.files('pc'), *slow, '--permanent', room=room)
        a, b = v.until(put, 'done', 'failed', 'paused', seconds=60), v.until(get, 'done', 'failed', 'paused', seconds=60)
        check(a.get('state') == 'done' and b.get('state') == 'done', 'megölve: a másik gép visszatérése után magától befejezte', (a, b, h.lines[-3:]))
        check(sha(home.theirs / 'nagy.bin') == sha(home.mine / 'nagy.bin') and sha(home.dir / 'ide' / 'onnan.bin') == sha(home.theirs / 'onnan.bin') and not halves(home.dir), 'megölve: mindkettő bájtra azonos, félkész nem maradt', halves(home.dir))
    finally:
        home.end()


def rights(dir):
    """What its owner takes back ends at once; what was never given is not there."""
    home = Home(dir, 'jogok')
    try:
        make(home.mine / 'nagy.bin', 200_000_000, 5)
        make(home.theirs / 'onnan.bin', 1000, 6)
        h = home.host(*home.files('pc'), '--disk-mbps', 40, policy=False)
        v = home.view(h, *home.files('phone'))
        check(v.wait(lambda: v.there().get('why') == 'off'), 'jogok: amíg a gazdája be nem kapcsolja, nincs fájlátvitel', v.there())
        check(v.make({'do': 'put', 'from': [str(home.mine / 'nagy.bin')], 'place': 'p', 'way': []}) == 'nem: off' and v.answer({'do': 'list', 'place': 'p', 'way': []}).get('no') == 'off', 'jogok: … kérni sem lehet')
        home.policy(h)
        check(v.wait(lambda: v.there().get('files')), 'jogok: a bekapcsolás azonnal látszik', v.there())
        put = v.make({'do': 'put', 'from': [str(home.mine / 'nagy.bin')], 'place': 'p', 'way': []})
        v.wait(lambda: int(v.transfer(put).get('safe', 0)) > 40_000_000)
        shown = h.wait(lambda: h.files('host') and h.files('host')[-1]['list'])
        check(shown and shown[0]['device'] == 'Telefon' and shown[0]['put'], 'jogok: a gépen látszik, ki mit másol', shown)
        home.policy(h, files=False)
        t = v.until(put, 'paused')
        size = sum(p.stat().st_size for p in halves(home.theirs))
        time.sleep(1)
        check(t.get('why') == 'revoked' and size == sum(p.stat().st_size for p in halves(home.theirs)) and not (home.theirs / 'nagy.bin').exists(), 'jogok: a visszavonás futó átvitelt is azonnal megállít', (t, size))
        home.policy(h)
        v.wait(lambda: v.there().get('files'))
        v.say({'do': 'go', 'id': put})
        t = v.until(put, 'done', 'failed')
        check(t.get('state') == 'done' and sha(home.theirs / 'nagy.bin') == sha(home.mine / 'nagy.bin'), 'jogok: az engedély után onnan folytatható', t)
        v.end()
        # its owner is asked first: no files before the yes to control
        h.end()
        h = home.host(*home.files('pc'), '--ask-control', 'yes')
        v = home.view(h, *home.files('phone'), seconds=12)
        check(v.wait(lambda: v.there().get('why') == 'control'), 'jogok: ahol a gazdáját kérdezik, addig nincs fájl sem', v.there())
        v.end()
        v = home.view(h, *home.files('phone'), '--control', 1000, '--keep-control', seconds=12)
        check(v.wait(lambda: v.there().get('files')), 'jogok: … az igen után van', v.there())
        v.end()
        # its screen is not to be seen: the files have a switch of their own
        h.end()
        h = home.host(*home.files('pc'), '--no-view')
        v = home.view(h, *home.files('phone'), seconds=5)
        v.wait(lambda: v.there().get('files'))
        get = v.make({'do': 'get', 'names': ['onnan.bin'], 'place': 'p', 'way': [], 'to': str(home.mine)})
        t = v.until(get, 'done', 'failed')
        check(t.get('state') == 'done' and sha(home.mine / 'onnan.bin') == sha(home.theirs / 'onnan.bin') and v.result().get('frames') == 0, 'jogok: kikapcsolt nézésnél is megy a fájl, a kép nem', (t, v.result()))
    finally:
        home.end()


def strangers(dir):
    """Who has nothing to do with it: a watching room, an app from before this, a device that is not paired."""
    home = Home(dir, 'idegenek')
    try:
        make(home.theirs / 'titok.txt', 10)
        h = home.host(*home.files('pc'), kind='screen')
        v = home.view(h, *home.files('phone'), kind='screen', seconds=4)
        r = v.result()
        check(r.get('frames', 0) > 0 and not v.files('there'), 'idegenek: nézős szobában nincs fájlátvitel', (r, v.files('there')))
        h.end()
        for more, why, what in (['--no-passages'], 'old', 'a régebbi alkalmazásról megmondja, hogy frissíteni kell'), ([], 'service', 'ahol nincs állandó elérés, ott azt mondja meg'):
            h = home.host(*more, policy=False)
            v = home.view(h, *home.files('phone'), seconds=14)
            check(v.wait(lambda: v.there().get('why') == why, 14), f'idegenek: {what}', v.there())
            v.end()
            h.end()
        h = home.host(*home.files('pc'))
        home.key('stranger')
        v = home.view(h, *home.files('phone'), key='stranger', seconds=4)
        r = v.result()
        check(r.get('frames') == 0 and not v.there().get('files') and not v.there().get('places'), 'idegenek: nem párosított eszköz semmit sem kap', (r, v.there()))
    finally:
        home.end()


class Paired:
    """On Windows the app knows its paired devices from the registry: the test's phone is one of them for so long."""

    def __init__(self, key):
        self.key = key if WINDOWS else None

    def __enter__(self):
        if self.key:
            import winreg
            with winreg.CreateKey(winreg.HKEY_CURRENT_USER, r'Software\ScreenShare\Paired') as k:
                winreg.SetValueEx(k, self.key, 0, winreg.REG_SZ, 'Telefon')

    def __exit__(self, *_):
        if self.key:
            import winreg
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\ScreenShare\Paired', 0, winreg.KEY_SET_VALUE) as k:
                winreg.DeleteValue(k, self.key)


def app(dir, program):
    """The app itself, always available (--smoke-agent, given a folder that may be used): the phone of the same account."""
    home, agent = Home(dir, 'alkalmazás'), None
    log = home.dir / 'agent.log'
    token = {who: home.dir / f'{who}.token' for who in ('gep', 'telefon')}

    def said(begin, seconds=30):
        until = time.time() + seconds
        while time.time() < until:
            for l in log.read_text(encoding='utf-8', errors='replace').splitlines() if log.exists() else []:
                if l.startswith(begin):
                    return l[len(begin):].strip()
                if l.startswith('HOST-ERROR'):
                    return ''
            if agent and agent.poll() is not None:
                break
            time.sleep(0.1)
        return ''

    try:
        for who, how in (('gep', '--register'), ('telefon', '--login')):
            Cli('account', '--server', SRV, how, 'anna:jelszo-12345' + (':ci' if how == '--register' else ''), '--token-file', token[who], '--seconds', 2).p.wait(30)
        for n, size in (('Képek/nyár/tó.jpg', 3_000_017), ('Képek/üres.txt', 0), ('Képek/ékezetes árvíztűrő.txt', 1), ('Képek/😀.bin', 262_145), ('nagy.bin', 60_000_003)):
            make(home.mine / n, size, len(n))
        (home.mine / 'Képek' / 'üres mappa').mkdir()
        with Paired(home.phone):
            agent = subprocess.Popen([program, '--smoke-agent', SRV, str(token['gep']), '75', str(log), str(home.theirs)])
            me = ['--device-key', home.dir / 'phone.key', '--device-name', 'Telefon', '--account-token-file', token['telefon'], '--expect-host', said('DEVICE '), '--kind', 'remote', '--hevc']
            room = said('ROOM ')
            if not check(room, 'az alkalmazás szobája él', log.read_text(encoding='utf-8', errors='replace') if log.exists() else 'nincs napló'):
                return
            if not WINDOWS:  # (paired by its link; in this mode the app says yes by itself)
                pair = Cli('view', '--server', SRV, '--code', said('PAIRLINK '), '--seconds', 5, '--pair', *me)
                check(pair.line('PAIRED ', 20), 'a telefon párosítva', pair.lines[-3:])
                pair.p.wait(30)
            v = Cli('view', '--server', SRV, '--code', room, '--seconds', 45, *me, *home.files('phone'))
            home.runs.append(v)
            check(v.wait(lambda: v.there().get('files'), 20), 'az alkalmazás megmondja, mit enged', (v.there(), v.lines[-3:]))
            place = (v.there().get('places') or [{}])[0]
            check(place.get('name') == 'Próba' and place.get('read') and place.get('write') and v.there().get('os') == ('windows' if WINDOWS else 'mac'), '… a mappáját, mindkét irányban', v.there())
            p = {'place': place.get('id', ''), 'way': []}
            t0 = time.time()
            t = v.until(v.make({'do': 'put', 'from': [str(home.mine / 'Képek'), str(home.mine / 'nagy.bin')], **p}), 'done', 'failed', 'paused', 'asking')
            check(t.get('state') == 'done' and tree(home.mine) == tree(home.theirs), f'mappa és nagy fájl az alkalmazás gépére ({time.time() - t0:.1f} s, 63 MB)', t)
            (home.dir / 'vissza').mkdir()
            t0 = time.time()
            t = v.until(v.make({'do': 'get', 'names': ['Képek', 'nagy.bin'], 'to': str(home.dir / 'vissza'), **p}), 'done', 'failed', 'paused', 'asking')
            check(t.get('state') == 'done' and tree(home.dir / 'vissza') == tree(home.mine), f'… és vissza ({time.time() - t0:.1f} s)', t)
            a = v.answer({'do': 'find', 'text': 'arvizturo', **p})
            check([r[0] for r in a['rows']] == ['ékezetes árvíztűrő.txt'], 'keresés az alkalmazás gépén', a)
            again = v.make({'do': 'put', 'from': [str(home.mine / 'nagy.bin')], **p})
            check(v.until(again, 'asking', 'done', 'failed').get('state') == 'asking', 'ami már ott van: kérdez', v.transfer(again))
            v.say({'do': 'choose', 'id': again, 'rest': 'both'})
            t = v.until(again, 'done', 'failed', 'paused')
            both = sorted(p.name for p in home.theirs.iterdir())
            check(t.get('state') == 'done' and len(both) == 3 and {sha(home.theirs / n) for n in both if n != 'Képek'} == {sha(home.mine / 'nagy.bin')}, '… mindkettő megmarad', (t, both))
            check(v.answer({'do': 'list', **p, 'way': ['..']}).get('no') and v.answer({'do': 'list', 'place': 'nincs', 'way': []}).get('no'), 'a mappáján kívülre nem lehet belátni')
            check(not halves(home.dir), 'félkész nem maradt', halves(home.dir))
            check(said('FILES begin') is not None and 'FILES begin' in log.read_text(encoding='utf-8', errors='replace') and 'FILES end' in log.read_text(encoding='utf-8', errors='replace'), 'a gépen látszott, hogy másolás folyik')
            v.end()
    finally:
        home.end()
        if agent:
            agent.terminate()
            try:
                agent.wait(5)
            except subprocess.TimeoutExpired:
                agent.kill()


def session(parts_of, prefix, at_once=8):
    """The server, and the parts beside it, side by side – no more than so many at once: how many of them were wrong."""
    dir = pathlib.Path(tempfile.mkdtemp(prefix=prefix)).resolve()
    server = os.environ.get('SCREEEN_SERVER_BINARY')
    env = {**os.environ, 'PORT': str(PORT), 'HOST_PASSWORD': 'ci', 'DIRECT_PORT': str(UDP), 'DATA_DIR': str(dir / 'data'), 'HOST': '127.0.0.1'}
    log = open(dir / 'server.log', 'w')
    s = subprocess.Popen([server] if server else ['node', 'server/server.js'], cwd=ROOT, env=env, stdout=log, stderr=log)
    try:
        for _ in range(80):
            try:
                urllib.request.urlopen(SRV + '/healthz', timeout=1)
                break
            except OSError:
                time.sleep(0.1)
        parts = parts_of(dir)
        room = threading.Semaphore(at_once)

        def run(name, fn):
            with room:
                t0 = time.time()
                try:
                    fn()
                except Exception as e:  # noqa: BLE001 (a part that ended early is a failed one)
                    import traceback
                    check(False, f'{name}: a próba megszakadt', traceback.format_exc()[-900:])
                with out_lock:
                    print(f'({name}: {time.time() - t0:.0f} s)', flush=True)

        threads = [threading.Thread(target=run, args=(n, fn)) for n, fn in parts.items() if not only or only == n]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
    finally:
        s.terminate()
        s.wait()
        if os.environ.get('KEEP'):
            print('naplók:', dir)
        else:
            shutil.rmtree(dir, ignore_errors=True)
    print(f'{len(bad)} hiba')
    return 1 if bad else 0


def parts_of(dir):
    if program := os.environ.get('APP'):
        return {'app': lambda: app(dir, program)}
    return {
        'direct': lambda: way(dir, 'közvetlen', ['--no-relay'], 'lan'),
        'relay': lambda: way(dir, 'szerveren át', ['--relay'], 'relay'),
        'tcp': lambda: way(dir, 'websocket', ['--tcp'], 'tcp'),
        'killed': lambda: killed(dir),
        'rights': lambda: rights(dir),
        'strangers': lambda: strangers(dir),
    }


if __name__ == '__main__':
    # (each of them keeps about two processors busy: with more of them at once they measure the computer, not the app)
    sys.exit(session(parts_of, 'zeylu-files-', max(2, (os.cpu_count() or 4) // 2)))
