// „Indítás és BIOS” of one of the account's computers, in words – the page's half of native/common/power_words.h (the same
// sentences: test/fixtures/power-words.json holds both to them). Made from what public/power.js tells of a computer; nothing is
// said that the computer, or a connection to it, has not told: one that is not there may be off, asleep, or only out of reach.
//
// globalThis.ScreenSharePowerWords: { NAME, page, question, noteOf, overPicture, wakeText }
(() => {
  'use strict';
  const NAME = 'Indítás és BIOS';
  const NO_CONSOLE = 'Ezen a gépen a Windows indulása előtti kép és vezérlés nem érhető el a Zeyluból.';

  // (what comes is another computer's word: only what is of the right kind counts)
  const str = (x) => (typeof x === 'string' ? x : '');
  const num = (x, other = 0) => (typeof x === 'number' && Number.isFinite(x) ? x : other);
  const bool = (x, other = false) => (typeof x === 'boolean' ? x : other);
  const list = (x) => (Array.isArray(x) ? x : []);
  const isObject = (x) => x !== null && typeof x === 'object' && !Array.isArray(x);
  const two = (n) => String(n).padStart(2, '0');

  /** „ma 14:32”, „tegnap 14:32”, „2026. 12. 30. 14:32”. */
  function when(ms, now) {
    const t = new Date(ms), hour = `${two(t.getHours())}:${two(t.getMinutes())}`;
    const day = (d) => `${d.getFullYear()}-${d.getMonth()}-${d.getDate()}`;
    if (day(t) === day(new Date(now))) return `ma ${hour}`;
    if (day(t) === day(new Date(now - 24 * 3600e3))) return `tegnap ${hour}`;
    return `${t.getFullYear()}. ${two(t.getMonth() + 1)}. ${two(t.getDate())}. ${hour}`;
  }
  function clock(ms) {
    const t = new Date(ms);
    return `${two(t.getHours())}:${two(t.getMinutes())}:${two(t.getSeconds())}`;
  }
  function lasted(ms) {
    const s = Math.round(Math.max(0, ms) / 1000);
    return s < 60 ? `${s} mp` : `${Math.floor(s / 60)} perc${s % 60 ? ` ${s % 60} mp` : ''}`;
  }

  const badge = (state) => ({ yes: 'Ellenőrizve', set: 'Beállítás szükséges', no: 'Nem támogatott' })[state] || 'Még nem ellenőrzött';

  const ROWS = {
    wake: 'Ébresztés alvásból, hibernálásból',
    poweron: 'Teljesen leállított gép bekapcsolása',
    restart: 'Újraindítás',
    firmware: 'Újraindítás az UEFI menübe',
    bios: 'BIOS-adatok olvasása',
    picture: 'Élőkép a Windows indulása előtt',
    keys: 'Billentyűzet a Windows indulása előtt',
    back: 'A Windows-asztal automatikus visszakapcsolása',
  };
  const rowTitle = (id) => (Object.hasOwn(ROWS, id) ? ROWS[id] : '');
  const rowOf = (rows, id) => list(rows).find((r) => r?.id === id);

  const LEGACY = 'Ez a Windows hagyományos BIOS-módban indul, onnan ez nem kérhető.';
  const UNTOLD = 'A gép nem jelzi, hogy a saját menüjébe tudna indulni.';
  const SERVICE = 'Ehhez a gépen be kell kapcsolni az állandó elérést.';
  const NO_RIGHT = 'A gépen bejelentkezett felhasználónak nincs joga újraindítani.';

  const WHY = {
    wake: {
      nosleep: 'Ez a gép nem tud elaludni vagy hibernálni.',
      armed: 'A hálózati kártyán engedélyezve van. Valódi ébresztés még nem volt.',
      modern: 'A hálózati kártyán engedélyezve van, de ez a gép modern készenlétben alszik: csak egy próba mutatja meg, hogy felébred-e.',
      arm: 'A hálózati kártya tudja, de nincs engedélyezve. A Windows Eszközkezelőjében, a hálózati kártya „Energiagazdálkodás” lapján kapcsolható be.',
      card: 'A gép hálózati kártyái nem jelzik, hogy fel tudnák ébreszteni.',
    },
    poweron: {
      off: (r, facts) => (bool(facts?.power?.fast)
        ? 'Csak egy próba mutatja meg. A Windows nem készíti fel rá a hálózati kártyát, és a gyorsindítás is be van kapcsolva.'
        : 'Csak egy próba mutatja meg: a Windows nem készíti fel rá a hálózati kártyát, a gép beállításán múlik.'),
    },
    restart: { right: 'A Windows engedi. Valódi újraindítás innen még nem volt.', noright: NO_RIGHT },
    firmware: {
      told: 'A gép jelzi, hogy egyszer a saját menüjébe tud indulni.',
      legacy: LEGACY,
      untold: UNTOLD,
      service: SERVICE,
      unknown: 'Az állandó elérés szolgáltatása ezt még nem nézte meg.',
    },
    bios: {
      maker: (r) => `A gép adatai és ${Math.trunc(num(r.n))} beállítás a gyártó olvasófelületéről.`,
      smbios: 'A gép alapadatai. A beállításaihoz nincs elérhető gyártói olvasófelület.',
      empty: 'A gép nem ad meg magáról ilyen adatot.',
    },
    picture: {
      console: 'Nem található benne beépített távoli konzol.',
      amt: 'Van benne Intel AMT, de még nem bizonyított, hogy távoli képet és billentyűzetet is ad.',
      controller: 'Van benne távoli felügyeleti vezérlő, de még nem bizonyított, hogy képet és billentyűzetet is ad.',
    },
    back: { signin: 'Bejelentkezés után magától újra elérhető. Valódi újraindítás innen még nem igazolta.', service: SERVICE },
  };
  WHY.keys = WHY.picture;

  /** Why a row is as it is. */
  function rowWhy(r, facts, now) {
    const id = str(r.id), why = str(r.why), at = num(r.at);
    if (why === 'proven') return at > 0 ? `Legutóbb sikerült: ${when(at, now)}.` : 'Egy valódi próbán sikerült.';
    if (why === 'unknown' && id !== 'firmware') return 'Ezt a gépen még nem sikerült megnézni.';
    const words = Object.hasOwn(WHY, id) && Object.hasOwn(WHY[id], why) ? WHY[id][why] : '';
    return typeof words === 'function' ? words(r, facts) : words;
  }

  const REFUSED = {
    offline: 'A gép most nem érhető el.',
    control: 'Ehhez engedély kell a gép irányítására.',
    noright: NO_RIGHT,
    service: SERVICE,
    legacy: LEGACY,
    untold: UNTOLD,
    locked: 'A gép zárolva van, és a Windows így csak erőszakkal indulna újra. Előbb oldd fel.',
    users: 'Más felhasználó is be van jelentkezve a gépen, ezért nem indult újra.',
    busy: 'A gép már egy másik újraindítást hajt végre.',
    near: 'Ehhez meg kell erősíteni, hogy van valaki a gépnél.',
    stopped: 'A gépnél valaki vagy egy program megállította az újraindítást.',
    notbegun: 'A Windows nem kezdte el az újraindítást.',
    system: 'Ezen a gépen a Zeylu ezt nem tudja megtenni.',
    old: 'Ezen a gépen a Zeylu régebbi változata fut, az ezt még nem ismeri.',
  };
  /** A restart that did not come about. */
  const refused = (why) => (Object.hasOwn(REFUSED, why) ? REFUSED[why] : 'A Windows nem indította újra a gépet.');

  function stepText(state, why, firmware) {
    switch (state) {
      case 'sent': return 'Kérés elküldve';
      case 'going': return 'A gép elfogadta, a Windows leáll';
      case 'waits': return 'A Windows még fut: egy program a bezárására vagy a mentésre várhat. Ezt a gépnél kell eldönteni.';
      case 'gone': return firmware ? 'A kapcsolat megszűnt. A BIOS-ból a PC-nél tudsz kilépni.' : 'A kapcsolat megszűnt';
      case 'back': return 'A gép újra jelentkezett. Zárolva van, vagy még nem léptek be rajta';
      case 'desk': return 'A gép újra jelentkezett, az asztala elérhető';
      case 'seen': return 'Megérkezett az első friss kép';
      case 'unsure': return 'Megszakadt a kapcsolat, mielőtt a gép válaszolt volna. Nem tudni, megkapta-e a kérést. A Zeylu nem kéri újra.';
      case 'no': return refused(why);
      default: return '';
    }
  }

  /** What is said over the computer's picture when a restart has come further: { title, text, tone: busy good bad, seconds,
   *  steps: with a button to this view } – null: nothing to say. was: the state before it. */
  function noteOf(was, way) {
    const state = str(way?.state), firmware = way?.how === 'firmware';
    // (the first that is heard of it here may be long over – and what is over already is no news)
    if (state === was || !['sent', 'going', 'waits', 'gone', 'back', 'desk'].includes(was)) return null;
    const note = (title, text, tone, seconds, steps) => ({ title, text, tone, seconds, steps });
    switch (state) {
      case 'going': return note('A gép újraindul', firmware ? 'A Windows leáll, és a távoli kép megszűnik. A BIOS-ból a PC-nél tudsz kilépni.' : 'A Windows leáll. A kép eltűnik, és magától visszajön.', 'busy', 8, true);
      case 'waits': return note('A Windows még nem állt le', 'Egy program a bezárására vagy a mentésre várhat. Ezt a gépnél kell eldönteni.', 'busy', 15, true);
      case 'no': return note('Az újraindítás elmaradt', refused(str(way.why)), 'bad', 10, true);
      case 'unsure': return note('Nem tudni, újraindul-e a gép', 'Megszakadt a kapcsolat, mielőtt válaszolt volna. A Zeylu nem kéri újra.', 'bad', 10, true);
      case 'seen': return note('A gép újraindult', 'Az asztala újra itt van.', 'good', 6, false);
      default: return null;
    }
  }

  /** What stands in the picture's place while a restart runs ('': what stands there otherwise). */
  function overPicture(way) {
    switch (str(way?.state)) {
      case 'sent': return 'Az újraindítás kérése elküldve…';
      case 'going': return 'A gép újraindul: a Windows leáll.';
      case 'waits': return 'A Windows még nem állt le: egy program a bezárására vagy a mentésre várhat. Ezt a gépnél kell eldönteni.';
      case 'gone':
        return way.how === 'firmware'
          ? 'A gép az UEFI menübe indul újra, a távoli kép megszűnt. A BIOS-ból a PC-nél tudsz kilépni. Amint a gép újra jelentkezik, a kép magától visszajön.'
          : 'A kapcsolat az újraindítással megszűnt. Amint a gép újra jelentkezik, a kép magától visszajön.';
      case 'back': return 'A gép újra jelentkezett. A kép a feloldás vagy a bejelentkezés után jön vissza.';
      case 'desk': return 'A gép újra jelentkezett. Kép betöltése…';
      default: return '';
    }
  }

  function wakeText(w, now) {
    const state = str(w?.state), by = str(w?.by), asked = num(w?.asked, 1);
    if (state === 'asked') {
      if (!(asked > 0)) return `${w.why === 'browser' ? 'Böngészőből nem küldhető ébresztés.' : 'Ez az eszköz most nem a gép hálózatán van.'} Kapcsolódás egy másik gépedhez, amelyik felébresztheti…`;
      return asked > 1 ? 'Más gépeid kapták a kérést, hogy ébresszék fel. Még nem válaszoltak.' : 'Egy másik géped kapta a kérést, hogy ébressze fel. Még nem válaszolt.';
    }
    if (state === 'sent' || state === 'here') {
      const nets = list(w.nets).map(str).join(', '), here = num(w.here);
      return `Ébresztés elküldve ${when(num(w.at), now)}-kor${by && ` innen: ${by}`}${nets && ` (hálózat: ${nets})`}. ${here > 0 ? `A gép ${clock(here)}-kor megjelent.` : 'A gép még nem jelent meg.'}`;
    }
    return {
      unknown: 'A gép hálózati címe még nem ismert. Csatlakozz hozzá egyszer, amikor be van kapcsolva.',
      elsewhere: 'Ez az eszköz most nem a gép hálózatán van. Egy ott lévő, bekapcsolt másik gépeden át lehet felébreszteni.',
      browser: 'Böngészőből nem küldhető ébresztés. Egy bekapcsolt másik gépeden át lehet felébreszteni, amelyik a gép hálózatán van.', // (here only)
      refused: 'A rendszer nem engedte elküldeni az ébresztést. Ellenőrizd a helyi hálózat engedélyét ennél az alkalmazásnál.',
      refusedthere: 'A másik géped rendszere nem engedte elküldeni az ébresztést. Ellenőrizd azon a gépen a Zeylu helyi hálózati engedélyét.',
      control: 'A másik géped nem engedte, hogy rajta keresztül ébressz.',
    }[str(w?.why)] || '';
  }

  /** SMBIOS writes 05/12/2026 for the 12th of May. */
  const biosDate = (s) => s.replace(/^(\d\d)\/(\d\d)\/(\d{4})$/, '$3. $1. $2.');
  const sourceName = (from) => (from === 'smbios' ? 'a gép firmware-e' : from === 'windows' ? 'Windows' : from);

  /** of: the last that is known of it (null: nothing yet), with `says`: why there is no connection with it, in the page's own
   *  words; name, online: as the account's list has them. */
  function page(of, name, online, now = Date.now()) {
    const report = isObject(of?.report) ? of.report : {}, facts = isObject(report.facts) ? report.facts : null;
    const rows = list(report.rows), way = of?.way;
    const open = bool(of?.open), can = open && bool(of?.can), checking = can && bool(of?.checking);
    const whyNot = str(of?.why), says = open ? '' : str(of?.says);
    const state = (id) => str(rowOf(rows, id)?.state) || 'new';
    const p = { name: name || str(of?.name), there: can, buttons: [], rows: [], wayTitle: '', wayNote: '', way: [], wayOver: false, wayOpen: false, wake: '', wakeBad: false, values: [] };
    p.line = can && bool(of.locked) ? 'Kapcsolódva. Zárolva van, vagy még nem léptek be rajta.'
      : can ? 'Kapcsolódva. Az asztala elérhető.'
        : open && whyNot === 'control' ? 'Ehhez a nézethez engedély kell a gép irányítására.'
          : open && whyNot === 'system' ? 'Ezen a gépen a Zeylu ezt nem tudja megnézni.'
            : open && whyNot === 'service' ? 'Ehhez a nézethez a gépen be kell kapcsolni az állandó elérést.'
              : open && whyNot === 'old' ? 'Ezen a gépen a Zeylu régebbi változata fut, az ezt még nem ismeri. Frissítsd ott az alkalmazást, aztán kapcsold be újra az állandó elérést.'
                : online && says ? says
                  : open || online ? 'Kapcsolódás…'
                    : 'Most nem érhető el. Lehet kikapcsolva, aludhat, vagy csak a hálózat nem éri el.';
    const at = num(facts?.at); // (the time is that computer's)
    p.checked = checking ? 'Ellenőrzés…' : at > 0 ? `Utolsó ellenőrzés: ${when(at, now)}` : 'Ezt a gépet a Zeylu még nem ellenőrizte.';
    const picture = state('picture'), keys = state('keys');
    p.verdictState = picture === 'yes' && keys === 'yes' ? 'yes' : picture === 'no' || keys === 'no' ? 'no' : 'new';
    p.verdict = p.verdictState === 'yes' ? 'Ennek a gépnek a BIOS-a látható és vezérelhető a Zeyluból.'
      : p.verdictState === 'no' ? `${NO_CONSOLE} A BIOS menüjéhez valakinek a gépnél kell lennie.`
        : 'Még nem tudni, hogy ennek a gépnek a BIOS-a látható és vezérelhető-e a Zeyluból.';

    const ws = str(way?.state), running = ['sent', 'going', 'waits', 'gone', 'back'].includes(ws);
    const away = open ? p.line : online ? 'Előbb létre kell jönnie a kapcsolatnak.' : 'A gép most nem érhető el.';
    const button = (id, title, why) => p.buttons.push({ id, title, why, on: !why });
    const restart = (id) => {
      if (!can) return away;
      if (running) return 'Már folyamatban van egy újraindítás.';
      const r = rowOf(rows, id);
      return r?.state === 'yes' ? '' : r ? rowWhy(r, facts, now) : 'Előbb ellenőrizni kell a gépet.';
    };
    button('check', checking ? 'Ellenőrzés…' : 'Kompatibilitás ellenőrzése', !can ? away : checking ? 'A gép most nézi meg.' : '');
    button('wake', 'Ébresztés', open || online ? 'A gép elérhető, nem kell ébreszteni.'
      : running ? 'A gép most indul újra.'
        : of?.wake?.state === 'asked' ? 'Az ébresztés folyamatban van.'
          : !list(facts?.nets).some((n) => str(n?.mac) && bool(n.can, true)) ? wakeText({ why: 'unknown' }, now) : '');
    button('restart', 'Újraindítás és visszakapcsolódás', restart('restart'));
    button('firmware', p.verdictState === 'yes' ? 'Újraindítás az UEFI-be' : 'Újraindítás az UEFI-be – helyi kezeléssel', restart('firmware'));
    button('console', 'BIOS megnyitása távolról', p.verdictState === 'yes' ? '' : p.verdictState === 'no' ? NO_CONSOLE : 'Csak igazoltan működő távoli kép és billentyűzet mellett használható.');

    for (const r of rows) {
      const title = isObject(r) ? rowTitle(str(r.id)) : '';
      if (title) p.rows.push({ id: r.id, title, state: str(r.state), badge: badge(str(r.state)), why: rowWhy(r, facts, now) });
    }

    if (ws) {
      const firmware = way.how === 'firmware', times = list(way.times);
      p.wayTitle = firmware ? 'Újraindítás az UEFI-be' : 'Újraindítás';
      let gone = 0;
      times.forEach((t, i) => {
        const s = str(t?.[0]), ms = num(t?.[1]);
        let text = stepText(s, str(way.why), firmware);
        if (!text) return;
        if (s === 'gone' && !(gone > 0)) gone = ms;
        if (s === 'seen' && gone > 0) text += `. Kép nélkül: ${lasted(ms - gone)}`;
        p.way.push({ time: clock(ms), text, kind: s === 'no' || s === 'unsure' ? 'bad' : i + 1 === times.length && running ? 'now' : 'done' });
      });
      p.wayOver = ['no', 'unsure', 'seen', 'desk', 'gone'].includes(ws); // (it can be put away)
      p.wayOpen = ws === 'desk' && can; // (its desktop can be opened: nobody has looked at it since)
      if (ws === 'gone') p.wayNote = 'Amint a gép újra jelentkezik, itt látszik. A Zeylu nem kéri újra az újraindítást.';
      else if (ws === 'back') p.wayNote = 'A kép a feloldás vagy a bejelentkezés után jön vissza.';
    }
    if (isObject(of?.wake)) {
      p.wake = wakeText(of.wake, now);
      p.wakeBad = of.wake.state === 'no';
    }

    p.valuesTitle = 'BIOS-adatok a Windowsból kiolvasva – ez nem élő BIOS-kép';
    if (facts) {
      const source = (from) => sourceName(from) + (at > 0 ? ` · ${when(at, now)}` : ''); // (each tells where it is from, and since when)
      const value = (title, v, from) => { if (v) p.values.push({ name: title, value: v, from: source(from) }); };
      const both = (...parts) => parts.map(str).filter(Boolean).join(' ');
      value('Gyártó', str(facts.maker), 'smbios');
      value('Típus', both(facts.model, facts.version), 'smbios');
      value('Alaplap', both(facts.boardMaker, facts.board, facts.boardVersion), 'smbios');
      value('BIOS gyártója', str(facts.biosMaker), 'smbios');
      value('BIOS verziója', str(facts.biosVersion), 'smbios');
      value('BIOS dátuma', biosDate(str(facts.biosDate)), 'smbios');
      value('Indulási mód', { uefi: 'UEFI', legacy: 'hagyományos BIOS' }[str(facts.boot)] || '', 'windows');
      if (typeof facts.secure === 'boolean') value('Biztonságos rendszerindítás', facts.secure ? 'be' : 'ki', 'windows');
      const power = facts.power;
      if (isObject(power)) {
        const sleeps = [[bool(power.s3), 'alvás (S3)'], [bool(power.s0ix), 'modern készenlét (S0)'], [bool(power.s4) && bool(power.hiber, true), 'hibernálás (S4)']];
        value('Energiaállapotok', sleeps.filter(([yes]) => yes).map(([, what]) => what).join(', ') || 'nincs alvó állapota', 'windows');
        if (typeof power.fast === 'boolean') value('Gyorsindítás', power.fast ? 'be' : 'ki', 'windows');
      }
      for (const n of list(facts.nets)) {
        const title = str(n?.name);
        if (!title) continue;
        const kind = { wifi: 'Wi-Fi', wire: 'vezetékes' }[str(n.kind)] || '';
        const wakes = bool(n.armed) ? 'ébreszthet' : bool(n.can) ? 'ébreszthetne, nincs engedélyezve' : typeof n.can === 'boolean' ? 'nem ébreszt' : '';
        p.values.push({ name: title, value: [kind, wakes, str(n.mac)].filter(Boolean).join(', '), from: source('windows') });
      }
      for (const v of list(facts.values)) if (Array.isArray(v) && v.length >= 3 && str(v[0])) p.values.push({ name: v[0], value: str(v[1]), from: source(str(v[2])) });
    }
    return p;
  }

  /** What is asked before it ('restart' or 'firmware'). tick: what has to be confirmed before `yes` can be pressed. */
  function question(id, p) {
    const what = p.name ? `ezt a gépet: ${p.name}` : 'a gépet';
    if (id === 'firmware') {
      return {
        title: `Újraindítod az UEFI menübe ${what}?`,
        text: 'Mentsd el a gépen a nyitott munkáidat: a programok bezárnak. A Windows leállásakor megszűnik a távoli kép. A BIOS-ból a PC-nél tudsz kilépni. Utána a Windows a szokásos módon indul, és a gép magától újra elérhető lesz.',
        tick: p.verdictState === 'yes' ? '' : 'Van valaki a gépnél, aki folytatni tudja',
        yes: 'Újraindítás az UEFI-be',
        no: 'Mégse',
      };
    }
    return {
      title: `Újraindítod ${what}?`,
      text: 'Mentsd el a gépen a nyitott munkáidat: a programok bezárnak. Erőszakkal egyik sem áll le: ha valamelyik mentést kér, a Windows megvárja. A kép megszakad, és a gép bejelentkezés után magától újra elérhető lesz.',
      tick: '',
      yes: 'Újraindítás',
      no: 'Mégse',
    };
  }

  globalThis.ScreenSharePowerWords = Object.freeze({ NAME, page, question, noteOf, overPicture, wakeText });
})();
