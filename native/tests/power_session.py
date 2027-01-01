#!/usr/bin/env python3
"""A computer's own start, asked for from another device of its owner, end to end (the server, the native engine – ss-cli): the
quiet connection that takes neither picture nor sound, over UDP straight to the other end, over the server's relay and over
its WebSocket; a restart – the computer's program is killed and started again, nobody asks a second time –, followed until the
first picture of the window that stayed open; the start into its firmware's menu, with somebody at the computer only; waking it
over the network; who may not. The computer is made up (ss-cli --machine): nothing is started again here, nothing is looked up
of this one, and what would wake a computer is not sent but written down.

Usage: [SCREEEN_SERVER_BINARY=…] [ONLY=part] native/tests/power_session.py BUILD_DIR [HTTP_PORT] [UDP_PORT]"""
import json, sys, time

from files_session import Home, check, session

PC = {
    'maker': 'GYARTO', 'model': 'Gep 1', 'board': 'Lap 1', 'biosMaker': 'GYARTO', 'biosVersion': '1.2', 'biosDate': '05/12/2026', 'boot': 'uefi', 'secure': True, 'right': True, 'firmware': True,
    'service': 'running', 'startedBy': 'button', 'power': {'s3': True, 's4': True, 'hiber': True, 's0ix': False, 'fast': False}, 'console': {'amt': False, 'controller': False},
    'nets': [{'name': 'Ethernet', 'mac': 'A4:BB:6D:01:02:03', 'kind': 'wire', 'up': True, 'can': True, 'armed': True, 'v4': ['192.168.7.0/24']}],
}


def of(c):
    """What its app was told last about the computer."""
    with c.new:
        found = [json.loads(l[6:]) for l in c.lines if l.startswith('POWER {')]
    found = [j for j in found if j.get('what') == 'of']
    return found[-1] if found else {}


def steps(c):
    return [s for s, _ in of(c).get('way', {}).get('times', [])]


def row(c, id):
    r = next((r for r in of(c).get('report', {}).get('rows', []) if r['id'] == id), {})
    return f"{r.get('state')} {r.get('why')}"


def count(c, begin):
    with c.new:
        return sum(l.startswith(begin) for l in c.lines)


class Desk:
    """The computer, as often as it starts, and the devices that look at it."""

    def __init__(self, dir, name, *route, more=()):
        self.home, self.route, self.more, self.room, self.hosts = Home(dir, name), route, more, '', []
        self.facts = self.home.dir / 'gep.json'
        self.is_(PC)

    def is_(self, facts):
        self.facts.write_text(json.dumps(facts), encoding='utf-8')

    def start(self, policy=True):
        h = self.home.host(*self.home.files('pc'), '--machine', self.facts, '--log-viewers', *self.route, *self.more, policy=policy, room=self.room)
        self.room = f'{h.code}:{h.token}'
        self.hosts.append(h)
        return h

    def down(self):
        """Its system ends the program, and a while nothing is there."""
        self.hosts[-1].kill()
        time.sleep(1.2)

    def view(self, *more, **kw):
        return self.home.view(self.hosts[0], *more, *self.route, **kw)

    def phone(self, *more, **kw):
        return self.view(*self.home.files('phone'), '--quiet', *more, **kw)

    def ask(self, v, **what):
        v.say({'do': 'power', 'host': self.home.pc, **what})

    def end(self):
        self.home.end()


def way(dir, name, route):
    """Looked at without its picture; then started again from the window that shows it."""
    d = Desk(dir, name, *route)
    try:
        h = d.start()
        v = d.phone()
        check(v.wait(lambda: of(v).get('report')), f'{name}: kép nélkül is megjön, mit tud a gép', of(v))
        check(of(v).get('report', {}).get('facts', {}).get('maker') == 'GYARTO' and row(v, 'restart') == 'yes right' and row(v, 'picture') == 'no console' and row(v, 'back') == 'new signin', f'{name}: a sorai', of(v))
        check(count(h, 'LOOKED') == 1, f'{name}: egyszer nézte meg magát', count(h, 'LOOKED'))
        check(h.wait(lambda: '"quiet":true' in h.line('VIEWERS ', 1) or any('"quiet":true' in l for l in h.lines)) and any('"device":"Telefon"' in l and '"quiet":true' in l for l in h.lines), f'{name}: a gépen látszik, melyik eszköz nézi, és hogy képet nem kap')
        time.sleep(1)
        check(not count(h, 'STREAMING on'), f'{name}: kép nem készül a kedvéért')
        d.ask(v, check=True)
        check(h.wait(lambda: count(h, 'LOOKED') == 2, 5) and v.wait(lambda: not of(v).get('checking'), 5), f'{name}: kérésre újra megnézi')

        w = d.view('--files', d.home.mine, seconds=60)  # (a window with its picture, beside it)
        check(h.wait(lambda: count(h, 'STREAMING on') == 1, 15) and w.wait(lambda: of(w).get('can'), 15), f'{name}: mellette egy képes ablak', of(w))
        d.ask(w, restart='windows')
        check(h.wait(lambda: count(h, 'RESTART windows') == 1, 10), f'{name}: az újraindítás kérése odaért')
        check(w.wait(lambda: steps(w) == ['sent', 'going'], 5), f'{name}: a gép elfogadta', steps(w))
        d.down()
        check(w.wait(lambda: steps(w)[-1:] == ['gone'], 15), f'{name}: a kapcsolat megszűnt', steps(w))
        again = d.start()
        check(w.wait(lambda: steps(w)[-1:] == ['seen'], 30) and steps(w) == ['sent', 'going', 'gone', 'desk', 'seen'], f'{name}: ugyanaz az ablak magától visszakapcsolódott, az első friss képig', steps(w))
        check(w.wait(lambda: row(w, 'restart').startswith('yes proven') and row(w, 'back').startswith('yes proven'), 5), f'{name}: ettől igazolt az újraindítás és a visszatérés', (row(w, 'restart'), row(w, 'back')))
        check(v.wait(lambda: of(v).get('can') and row(v, 'back').startswith('yes proven'), 20) and not of(v).get('way'), f'{name}: a kép nélküli eszköz is újra ott van, és nem állítja, hogy ő kérte', of(v))
        time.sleep(1.5)
        check(count(again, 'RESTART') == 0 and count(h, 'RESTART') == 1, f'{name}: egyetlen újraindítás volt')
        with v.new:
            stats = [json.loads(l[6:]) for l in v.lines if l.startswith('EVENT ') and '"type":"view-stats"' in l]
        check(stats and not any(s.get('fps') or (s.get('kbps') or 0) > 300 for s in stats), f'{name}: a kép nélküli eszköz nem kapott képet', stats[-1:])
    finally:
        d.end()


def quiet(dir):
    """What the quiet connection gets, counted."""
    d = Desk(dir, 'csendes')
    try:
        h = d.start()
        w = d.view(seconds=14)
        check(h.wait(lambda: count(h, 'STREAMING on') == 1, 15), 'csendes: a másik eszköz kap képet')
        v = d.phone(seconds=5)
        r, full = v.result(), None
        check(r and r.get('frames') == 0 and not r.get('bytes'), 'csendes: a kép nélküli eszköz egyetlen képkockát sem kapott', r)
        full = w.result()
        check(full.get('frames', 0) > 100, 'csendes: a másik közben kapta', full)
        check(h.wait(lambda: count(h, 'STREAMING off') == 1, 10), 'csendes: utána nem készül kép')
    finally:
        d.end()


def firmware(dir):
    """Into its firmware's menu: somebody has to be there; and it may be locked when it is back."""
    d = Desk(dir, 'uefi')
    try:
        h = d.start()
        v = d.phone()
        check(v.wait(lambda: of(v).get('report')), 'uefi: a gép megmondja, mit tud', of(v))
        check(row(v, 'firmware') == 'yes told', 'uefi: jelzi, hogy tudja', row(v, 'firmware'))
        d.ask(v, restart='firmware')
        check(v.wait(lambda: steps(v) == ['sent', 'no'], 5) and of(v)['way']['why'] == 'near', 'uefi: megerősítés nélkül nem indul', of(v).get('way'))
        h.say({'machine': {'refuses': 'locked'}})
        d.ask(v, restart='firmware', near=True)
        check(v.wait(lambda: of(v)['way']['why'] == 'locked', 5) and not count(h, 'RESTART') and h.wait(lambda: count(h, 'CANCEL') == 1, 5), 'uefi: amit a Windows nem enged, azt megmondja', of(v).get('way'))
        h.say({'machine': {'refuses': ''}})
        d.ask(v, restart='firmware', near=True)
        check(h.wait(lambda: count(h, 'RESTART firmware') == 1, 5) and v.wait(lambda: steps(v) == ['sent', 'going'], 5), 'uefi: megerősítve elindul', steps(v))
        time.sleep(1.5)  # (it looks once a second whether its system is on its way down)
        h.say({'machine': {'ending': False}})
        check(v.wait(lambda: steps(v)[-1:] == ['no'], 5) and of(v)['way']['why'] == 'stopped' and h.wait(lambda: count(h, 'CANCEL') == 2, 5), 'uefi: a gépnél megállították: a kérés vissza is van vonva', of(v).get('way'))
        d.ask(v, restart='firmware', near=True)
        # (its answer, too: a computer that goes before it has answered leaves it open whether it had been asked)
        check(h.wait(lambda: count(h, 'RESTART firmware') == 2, 5) and v.wait(lambda: steps(v) == ['sent', 'going'], 5), 'uefi: újra kérhető', steps(v))
        h.say({'locked': True})
        d.down()
        check(v.wait(lambda: steps(v)[-1:] == ['gone'], 15), 'uefi: a kapcsolat megszűnt', steps(v))
        h = d.start(policy=False)
        h.say({'locked': True})
        d.home.policy(h)
        check(v.wait(lambda: 'back' in steps(v) and of(v).get('locked'), 30), 'uefi: visszajött, zárolva', (steps(v), of(v).get('locked')))
        check(not count(h, 'RESTART'), 'uefi: nem indult el még egyszer')
        h.say({'locked': False})
        check(v.wait(lambda: steps(v)[-1:] == ['desk'], 10), 'uefi: feloldás után az asztala is elérhető', steps(v))
        time.sleep(0.5)
        check(steps(v)[-1] == 'desk', 'uefi: kép nélkül nem állítja, hogy képet látott', steps(v))
    finally:
        d.end()


def wake(dir):
    """Woken over the network – only on a network that both are on, and with an address that it has given itself."""
    d = Desk(dir, 'ebresztes')
    try:
        h = d.start()
        v = d.phone('--nets', '10.0.0.3/24,192.168.7.5/24')
        check(v.wait(lambda: of(v).get('report')), 'ébresztés: egyszer ott volt a gép', of(v))
        check(row(v, 'wake') == 'new armed', 'ébresztés: még nem volt próbája', row(v, 'wake'))
        h.kill()
        check(v.wait(lambda: of(v).get('open') is False, 15), 'ébresztés: a gép eltűnt', of(v))
        d.ask(v, wake=True)
        check(v.wait(lambda: count(v, 'WAKE ') == 1, 5) and v.line('WAKE ') == '192.168.7.0/24 A4:BB:6D:01:02:03', 'ébresztés: a közös hálózaton, a gép saját címére', v.line('WAKE ', 1))
        check(v.wait(lambda: of(v).get('wake', {}).get('state') == 'sent', 5) and not of(v)['wake']['here'], 'ébresztés: elküldve – a gép még nem jelent meg', of(v).get('wake'))
        d.is_({**PC, 'woke': {'at': time.time() * 1000, 'by': 'lan', 'from': 'sleep'}})
        d.start()
        check(v.wait(lambda: of(v).get('wake', {}).get('state') == 'here', 30), 'ébresztés: megjelent', of(v).get('wake'))
        check(v.wait(lambda: row(v, 'wake') == 'yes proven', 10), 'ébresztés: a gép szerint a hálózat ébresztette – igazolt', row(v, 'wake'))
        check(count(v, 'WAKE ') == 1, 'ébresztés: egyszer ment el', count(v, 'WAKE '))
    finally:
        d.end()


def watching(dir):
    """The devices may watch it, not control it: then they neither look into its start nor start it again – from the moment on."""
    d = Desk(dir, 'csaknezes', more=['--watch-only-at', 6])
    try:
        h = d.start()
        v = d.phone()
        check(v.wait(lambda: of(v).get('can'), 5), 'csak nézés: amíg irányíthatják, kérhető', of(v))
        check(h.line('WATCH-ONLY', 10) == '' and v.wait(lambda: of(v).get('why') == 'control', 10), 'csak nézés: az irányítás kikapcsolása azonnal érvényes', of(v))
        d.ask(v, restart='windows')
        check(v.wait(lambda: steps(v) == ['no'], 5) and of(v)['way']['why'] == 'control' and not count(h, 'RESTART'), 'csak nézés: nem indul újra', of(v).get('way'))
        h = d.home.host(*d.home.files('pc'), '--machine', d.facts, '--watch-only')
        w = d.home.view(h, *d.home.files('phone'), '--quiet', seconds=8)
        check(w.wait(lambda: of(w).get('why') == 'control', 8) and not count(h, 'LOOKED'), 'csak nézés: meg sem nézi magát', of(w))
    finally:
        d.end()


def strangers(dir):
    """Who may not: where its owner wants to be asked first, who is not one of its devices – and an app that has none of this."""
    d = Desk(dir, 'idegenek', more=['--ask-control', 'no'])
    try:
        h = d.start()
        v = d.phone()
        check(v.wait(lambda: of(v).get('why') == 'control', 15) and not of(v).get('report'), 'idegenek: ahol előbb engedély kell, ott semmit nem árul el', of(v))
        d.ask(v, restart='windows')
        check(v.wait(lambda: steps(v) == ['no'], 5) and of(v)['way']['why'] == 'control' and not count(h, 'RESTART'), 'idegenek: és nem indul újra', of(v).get('way'))
        d.home.key('stranger')
        s = d.phone(key='stranger', seconds=4)
        s.result()
        check(not of(s) and not count(h, 'LOOKED'), 'idegenek: nem párosított eszköz semmit nem kap', of(s))
        h.end()
        for more, why, what in (['--no-passages'], 'old', 'a régebbi alkalmazásról megmondja'), ([], 'service', 'ahol nincs állandó elérés, ott azt mondja meg'):
            h = d.home.host(*more, policy=False)
            v = d.home.view(h, *d.home.files('phone'), '--quiet', seconds=16)
            check(v.wait(lambda: of(v).get('why') == why, 15), f'idegenek: {what}', of(v))
            v.end()
            h.end()
        h = d.home.host(*d.home.files('pc'))
        v = d.home.view(h, *d.home.files('phone'), '--quiet', seconds=8)
        check(v.wait(lambda: of(v).get('why') == 'system', 8), 'idegenek: amelyik gép nem tudja, az megmondja', of(v))
    finally:
        d.end()


def parts_of(dir):
    return {
        'direct': lambda: way(dir, 'közvetlen', ['--no-relay']),
        'relay': lambda: way(dir, 'szerveren át', ['--relay']),
        'tcp': lambda: way(dir, 'websocket', ['--tcp']),
        'quiet': lambda: quiet(dir),
        'firmware': lambda: firmware(dir),
        'wake': lambda: wake(dir),
        'watching': lambda: watching(dir),
        'strangers': lambda: strangers(dir),
    }


if __name__ == '__main__':
    sys.exit(session(parts_of, 'zeylu-start-'))
