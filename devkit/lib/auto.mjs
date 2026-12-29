// The automatic ways: "Mentéskor" sends what was saved, builds what changed and runs the quick tests; "Teljes
// ellenőrzés" builds from nothing, runs everything and then the two computers together. Saves in quick succession are
// one; a newer save ends the check of an older one.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { MODES } from './config.mjs';
import { keptHome } from './source.mjs';
import { Refusal } from '../runner/wire.mjs';

const QUIET = 1500, LONGEST = 10000;

function alive(pid) { try { process.kill(pid, 0); return true; } catch (e) { return e.code === 'EPERM'; } }

export class Auto {
  /** @param onEvent({ at, text, level, runId? }) */
  constructor(controller, { onEvent = () => {}, quietMs = QUIET } = {}) {
    Object.assign(this, { controller, onEvent, quietMs, mode: 'manual', watcher: null, dirty: false, busy: null, run: null, timer: null, firstChange: 0, events: [] });
    this.lock = controller.config.path('figyelo.json');
    this.token = crypto.randomUUID();
  }

  say(text, level = 'info', runId = null) {
    const e = { at: new Date().toISOString(), text, level, runId };
    this.events = [...this.events.slice(-49), e];
    this.onEvent(e);
  }

  start(mode, target = {}) {
    if (!Object.hasOwn(MODES, mode)) throw new Refusal('bad-mode', `Ismeretlen mód: ${String(mode).slice(0, 40)}. Lehet: ${Object.keys(MODES).join(', ')}.`);
    this.stop();
    if (mode === 'manual') return;
    let held = null;
    try { held = JSON.parse(fs.readFileSync(this.lock, 'utf8')); } catch { /* nobody watches */ }
    if (held && held.token !== this.token && alive(held.pid)) throw new Refusal('watching', 'Egy másik ablak már figyeli a projektet. Előbb ott kapcsold ki.');
    const { machine, project } = this.controller.config.target(target);
    fs.writeFileSync(this.lock, JSON.stringify({ pid: process.pid, token: this.token, project: project.id, machine: machine.id }), { mode: 0o600 });
    Object.assign(this, { mode, machine, project });
    this.watcher = fs.watch(project.root, { recursive: true }, (event, name) => { if (!name || !keptHome(String(name).normalize('NFC'))) this.changed(); });
    this.watcher.on('error', (e) => { this.say(`A figyelés leállt: ${e.message}`, 'error'); this.stop(); });
    this.say(`Figyelés: ${path.basename(project.root)} → ${machine.name}`);
    this.changed();
  }

  stop() {
    clearTimeout(this.timer);
    this.watcher?.close();
    if (this.watcher) try { if (JSON.parse(fs.readFileSync(this.lock, 'utf8')).token === this.token) fs.rmSync(this.lock); } catch { /* gone */ }
    Object.assign(this, { watcher: null, dirty: false, mode: 'manual', firstChange: 0 });
  }

  changed() {
    this.dirty = true;
    const now = Date.now();
    this.firstChange ||= now;
    clearTimeout(this.timer);
    this.timer = setTimeout(() => this.#go(), Math.min(this.quietMs, Math.max(0, this.firstChange + LONGEST - now)));
  }

  async #go() {
    if (this.busy) {
      // (a check of what is no longer the source: ended, the newer one follows)
      const run = this.run;
      if (run) { this.run = null; await this.controller.cancel(run, 'újabb mentés').catch(() => {}); }
      return;
    }
    this.busy = this.#cycle().catch((e) => this.say(e instanceof Refusal ? e.message : `Váratlan hiba: ${e.message}`, 'error'));
    await this.busy;
    this.busy = null;
    if (this.dirty && this.watcher) this.changed();
  }

  async #cycle() {
    const { controller, machine, project } = this;
    const at = { machine: machine.id, project: project.id };
    this.dirty = false;
    this.firstChange = 0;
    const s = await controller.sync({ ...at, origin: 'auto' });
    if (s.conflict) { this.say(`Ütközés: ${s.plan.conflicts.length} fájlt kézzel módosítottak a tesztgépen. Nem írtam felül semmit.`, 'error'); return; }
    if (s.job && s.job.state !== 'succeeded') { this.say(`A szinkron nem sikerült: ${s.job.summary}`, 'error', s.job.runId); return; }
    const source = s.snapshot.manifest.sourceId;
    if (s.unchanged && this.last === source) return;
    if (this.dirty) return;
    this.last = source;
    const full = this.mode === 'full';
    let { job } = await controller.start({ ...at, kind: 'pipeline', params: full ? { full: true } : {}, origin: 'auto' });
    this.run = job.runId;
    this.say(`${job.title}: ${source}`, 'info', job.runId);
    if (job.state === 'needs_decision') this.say(`Jóváhagyásra vár: ${job.decision.text}`, 'warning', job.runId);
    while (!job.over) {
      ({ job } = await controller.job(job.runId, { waitMs: 5000 }));
      if (job.state === 'needs_decision') await new Promise((r) => setTimeout(r, 1000));
    }
    this.run = null;
    this.say(`${job.stateText}: ${job.summary}`, job.state === 'succeeded' ? 'info' : 'error', job.runId);
    if (full && job.state === 'succeeded' && !this.dirty) {
      const b = await controller.pair({ ...at, kind: 'bench', params: { seconds: 10, repeats: 1 } });
      this.run = b.job.runId;
      this.say('Kétgépes próba', 'info', b.job.runId);
      let two = b.job;
      while (!two.over && two.state !== 'needs_decision') ({ job: two } = await controller.job(two.runId, { waitMs: 5000 }));
      this.run = null;
      this.say(`${two.stateText}: ${two.summary ?? two.decision?.text}`, two.state === 'succeeded' ? 'info' : 'error', two.runId);
    }
  }
}
