// Where the other computer's sound is on its way to somebody's ears, in words – the page's half of
// native/common/sound_state.h (the same sentences: test/fixtures/sound-words.json holds both to them). That a sound packet
// came proves nothing: „Lejátszás aktív” is said only when something audible was handed to an output that runs.
'use strict';

(() => {
  const AUDIBLE = 1 / 32768; // −90 dB: nobody hears anything below it
  const LATE_MS = 2000; // nothing came for so long: nothing comes
  const QUIET_MS = 3000; // nothing audible for so long: silent (music has its rests)
  const ASKED_MS = 1000; // an output that runs asks for more far sooner than this
  const SETTLE_MS = 2500; // so much time to begin with, before anything is called missing
  const STATES = ['off', 'starting', 'failed', 'listening', 'silent', 'on'];
  const SOON = 'Most indul.'; // (nothing is wrong yet)

  const clean = (x, most) => (typeof x === 'string' ? [...x].filter((c) => c >= ' ' && c !== '\u007f').slice(0, most).join('') : '');

  /** What a sharer said of its sound: { state ('' – an older one, which says nothing), step, code, elsewhere }. */
  function sourceFrom(msg) {
    const state = STATES.includes(msg?.state) ? msg.state : '';
    const failed = state === 'failed';
    return { state, step: failed ? clean(msg.step, 16) || 'start' : '', code: failed ? clean(msg.code, 48) : '', elsewhere: state === 'silent' && msg.elsewhere === true };
  }

  const withCode = (text, code) => (!code ? text : text.endsWith('.') ? `${text.slice(0, -1)} (${code}).` : `${text} (${code})`);

  /** Why the sharing computer's sound cannot be taken: on its own screen (`here`), or on a viewer's. */
  function sourceText({ step, code }, here) {
    const at = here ? 'Ezen a gépen' : 'A másik gépen';
    switch (step) {
      case 'output': return `${here ? 'Ennek a gépnek' : 'A másik gépnek'} most nincs hangkimenete. Csatlakoztass hozzá hangszórót vagy fejhallgatót.`;
      case 'service': return withCode(`${at} nem fut a Windows hangszolgáltatása.`, code);
      case 'busy': return withCode(`${at} egy másik program csak magának foglalta le a hangkimenetet. Zárd be azt a programot.`, code);
      case 'format': return withCode(`${at} a hangkimenet formátuma nem rögzíthető. Válassz ott másik formátumot vagy kimenetet.`, code);
      case 'permission': return withCode(`${at} a rendszer nem engedi a hang rögzítését.`, code);
      case 'gone': return withCode(`${at} eltűnt a hangkimenet. Az app újra keresi.`, code);
      case 'stalled': return withCode(`${at} elakadt a hang rögzítése. Az app újraindítja.`, code);
      case 'version': return `${at} a rendszer még nem tudja átadni a hangját. Ehhez macOS 13 vagy újabb kell.`;
      case 'picture': return `${at} a képernyő megosztása sem indult el, ezért hang sincs.`;
      case 'unshared': return `${at} hang nélkül indult a megosztás. A „Forrás váltása” gombbal adható hozzá.`;
      case 'browser': return `${at} a böngésző nem tud hangot küldeni. Friss Chrome-ból vagy az asztali alkalmazásból lesz hang.`;
      default: return withCode(`${at} nem indult el a hang rögzítése. Az app újra próbálja.`, code);
    }
  }

  /** Why nothing is played on this computer. */
  function outputText({ step, code = '' }) {
    switch (step) {
      case 'output': return 'Ennek a gépnek most nincs hangkimenete. Csatlakoztass vagy válassz egyet.';
      case 'service': return withCode('Ezen a gépen nem fut a Windows hangszolgáltatása.', code);
      case 'busy': return withCode('Egy másik program csak magának foglalta le a hangkimenetet. Zárd be, vagy válassz másik kimenetet.', code);
      case 'format': return withCode('A hangkimenet formátuma nem használható. Válassz másik kimenetet.', code);
      case 'stalled': return withCode('A hangkimenet elindult, de nem kér hangot. Az app újraindítja.', code);
      case 'gone': return withCode('Eltűnt a hangkimenet. Az app a következőt keresi.', code);
      case 'decode': return 'Megérkezik a hang, de nem bontható ki. Frissítsd mindkét gépen a Zeylut.';
      case 'click': return 'A böngésző kattintásra vár, mielőtt hangot adna. Válaszd a „Hang bekapcsolása” gombot.';
      case 'browser': return 'Ez a böngésző nem tudja lejátszani a hangot. Nyisd meg friss Chrome-ban, Edge-ben vagy az asztali alkalmazásban.';
      default: return withCode('Nem indult el a hangkimenet. Az app újra próbálja.', code);
    }
  }

  /**
   * What the viewer is told, at this moment: { state, text, detail }.
   * h: { since (0: not connected yet), muted, source (sourceFrom), flow: { received, receivedAt, decodedAt, askedAt,
   * audibleAt, heardAt } (0 or left out: never), output: { step, code, muted } } – times on `now`'s clock, in ms.
   */
  function tell(h, now) {
    const told = (state, text, detail = '') => ({ state, text, detail });
    const { flow = {}, output = {}, source = sourceFrom(null) } = h;
    const within = (at, ms) => at > 0 && now - at <= ms;
    const comes = within(flow.receivedAt, LATE_MS);
    const settled = now - h.since > SETTLE_MS;
    const off = source.state === 'off';
    const quiet = () => told('silent', 'Néma forrás', source.elsewhere ? 'A másik gépen egy másik kimeneten szól a hang, nem az alapértelmezetten.' : 'A másik gépen most nem szól semmi.');
    const missing = (detail) => told('missing', 'Nincs bejövő hang', detail);
    const broken = (detail) => told('failed', 'Lejátszási hiba', detail);
    if (!(h.since > 0)) return told('waiting', 'Kapcsolódás');
    if (h.muted) return told('muted', 'Helyileg némítva', off ? 'A másik gépen is ki van kapcsolva a hang.' : comes ? 'A hang közben megérkezik.' : '');
    // (what is wrong here is wrong whatever comes – but a sound that is switched off at its source needs no output)
    if (off && !comes) return told('off', 'Megosztó kikapcsolta', 'A másik gépen kapcsolható vissza, a megosztás beállításainál.');
    if (output.step) return broken(outputText(output));
    if (within(flow.decodedAt, LATE_MS)) {
      if (settled && !within(flow.askedAt, ASKED_MS)) return broken(outputText({ step: 'stalled' }));
      if (!within(flow.audibleAt, QUIET_MS)) return quiet();
      if (within(flow.heardAt, QUIET_MS)) return told('playing', 'Lejátszás aktív', output.muted ? 'Ennek a gépnek a saját hangereje viszont le van némítva.' : '');
      return settled ? broken('Megérkezik a hang, de túl késve ahhoz, hogy szóljon.') : missing(SOON);
    }
    if (comes) return broken(outputText({ step: 'decode' }));
    if (source.state === 'failed') return missing(sourceText(source, false));
    if (source.state === 'silent') return quiet();
    if (source.state === 'starting' || !settled) return missing(SOON);
    if (source.state === 'on') return missing('A másik gép rögzíti és küldi a hangot, de ide nem ér el.');
    if (source.state === 'listening') return missing('A másik gépen fut a hang rögzítése, de a rendszer most nem ad át hangot. Lehet, hogy ott nem szól semmi.');
    if (flow.received) return missing('Eddig megérkezett, most nem küld semmit a másik gép.');
    return missing('A kapcsolat él, de a másik gép nem küld hangot. Az okát a rajta lévő Zeylu nem mondja meg.');
  }

  /** Something does not work: nobody hears a sound that should be there. */
  const wrong = (told) => told.state === 'failed' || (told.state === 'missing' && told.detail !== SOON);

  /** A sharer that gets its sound in blocks (a browser): what can be said of it from those blocks alone – `now` in ms.
   *  Whether any come while nothing plays depends on the system: without one it is only „listening”. */
  function blocks(openedAt) {
    let came = 0;
    let audible = 0;
    return {
      /** One came: its loudest sample. */
      took(peak, now) {
        came = now;
        if (peak >= AUDIBLE) audible = now;
      },
      at(now) {
        if (!came || now - came > LATE_MS) return sourceFrom({ state: !came && now - openedAt <= SETTLE_MS ? 'starting' : 'listening' });
        return sourceFrom({ state: audible && now - audible <= QUIET_MS ? 'on' : 'silent' });
      },
    };
  }

  /** … as it goes to the viewers in a control message. */
  const toMessage = ({ state, step, code, elsewhere }) => ({ state, ...(state === 'failed' && { step, ...(code && { code }) }), ...(elsewhere && { elsewhere }) });

  window.ScreenShareSound = Object.freeze({ AUDIBLE, sourceFrom, sourceText, outputText, tell, wrong, blocks, toMessage });
})();
