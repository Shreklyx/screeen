import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const app = fs.readFileSync(new URL('../public/app.js', import.meta.url), 'utf8');

function track() {
  return { readyState: 'live', stop() { this.readyState = 'ended'; }, addEventListener() {} };
}

// Use the page's actual callbacks. Stub the picker, clock and codec so the
// tests require neither capture permissions nor hardware HEVC support.
function page(drop = () => false) {
  const elements = {}, data = new Map(), mediaDevices = {}, sent = [], budgets = [];
  const field = id => (elements[id] ??= { classList: { add() {}, remove() {} }, replaceChildren() {} });
  let now = 0, calls = 0;
  class VideoEncoder {
    static async isConfigSupported() { return { supported: true }; }
    constructor(callbacks) { this.callbacks = callbacks; this.encodeQueueSize = 0; }
    configure(config) { this.config = config; this.state = 'configured'; }
    close() { this.state = 'closed'; }
    encode(frame, { keyFrame }) {
      if (drop(++calls)) return;
      this.callbacks.output({ timestamp: frame.timestamp, type: keyFrame ? 'key' : 'delta',
        byteLength: 7, copyTo(out) { out.set([0, 0, 0, 1, 2, 1, 2]); } });
    }
  }
  const context = {
    document: { readyState: 'loading', addEventListener() {}, querySelector: field },
    navigator: { userAgent: 'test', mediaDevices }, location: { origin: 'http://localhost', pathname: '/' },
    window: { RoomKey: {}, localStorage: { getItem: key => data.get(key), setItem: (key, value) => data.set(key, value) } },
    performance: { now: () => now, timeOrigin: 0 }, VideoEncoder, setTimeout() {}, clearTimeout() {},
    transport: { send(meta) { sent.push(meta); }, bitrate(bps) { budgets.push(bps); } },
  };
  vm.runInNewContext(app + '\nDIRECT = transport; globalThis.api = { settings, host, direct, onAudioSourceChange, updateSetting, pauseSharing, encodeDirectFrame, estimateDisplayHz };', context);
  const api = context.api;
  api.host.video = { ...track(), getSettings: () => ({ width: 3840, height: 2160 }) };
  api.host.previewOn = false;
  const choose = value => {
    const target = field('#setAudioSource');
    target.value = value;
    return api.onAudioSourceChange({ target });
  };
  const pipe = { captured: new Map(), skipped: 0 };
  const frame = async (width = 3840, height = 2160, interval = 40) => {
    now += interval;
    await api.encodeDirectFrame(pipe, { displayWidth: width, displayHeight: height, timestamp: now * 1000, close() {} });
  };
  return { ...api, window: context.window, field, mediaDevices, choose, saved: () => JSON.parse(data.get('ss-settings')), frame, pipe, sent, budgets };
}

function measuredRefresh(timestamp) {
  const p = page();
  let next;
  p.window.requestAnimationFrame = callback => { next = callback; };
  p.estimateDisplayHz();
  for (let frame = 0; frame < 90 && next; ++frame) {
    const callback = next;
    next = null;
    callback(timestamp(frame));
  }
  assert.equal(next, null, 'sampling must finish even with unusable timestamps');
  return p.field('#displayHz').textContent;
}

test('refresh estimation includes fast displays, tolerating rounded timestamps and dropped frames', () => {
  for (const hz of [20, 60, 144, 240, 360, 480, 500]) {
    assert.equal(measuredRefresh(i => Math.round(i * 10000 / hz) / 10), `~${hz} Hz`);
  }
  assert.equal(measuredRefresh(i => (i + Math.floor(i / 10)) * 1000 / 360), '~360 Hz');
});

test('refresh estimation stops when animation frames are throttled or timestamps do not advance', () => {
  assert.equal(measuredRefresh(i => i * 250), '– Hz');
  assert.equal(measuredRefresh(() => 0), '– Hz');
});

test('switching from a mic to display audio stops the mic before the picker, and cancel leaves sound off', async () => {
  const p = page();
  const mic = p.host.audio = track();
  p.settings.audioSource = 'mic';
  const pipe = p.direct.audio = { track: mic };
  const picker = Promise.withResolvers();
  p.mediaDevices.getDisplayMedia = ({ audio }) => { assert.ok(audio); return picker.promise; };
  const change = p.choose('display');
  assert.equal(mic.readyState, 'ended');
  assert.equal(pipe.stopped, true);
  assert.equal(p.saved().audioSource, 'mic');
  assert.equal(p.saved().audio, false);
  picker.reject(new DOMException('cancelled', 'NotAllowedError'));
  await change;
  assert.equal(p.host.video.readyState, 'live');
  assert.equal(p.host.audio, null);
  assert.equal(p.direct.audio, null);
  assert.equal(p.field('#setAudioSource').value, 'mic');
  assert.equal(p.field('#setAudio').checked, false);
  assert.equal(p.saved().audio, false);

  const newMic = track();
  p.mediaDevices.getUserMedia = async () => ({ getAudioTracks: () => [newMic] });
  await p.updateSetting('audio', true);
  assert.equal(p.host.audio, newMic);
  assert.equal(p.saved().audio, true);
});

test('a successful switch saves display audio and never requests the previous microphone again', async () => {
  const p = page();
  p.settings.audioSource = 'mic';
  const mic = p.host.audio = track(), video = track(), system = track();
  p.mediaDevices.getDisplayMedia = async () => ({ getVideoTracks: () => [video], getAudioTracks: () => [system] });
  await p.choose('display');
  assert.equal(mic.readyState, 'ended');
  assert.equal(p.host.video, video);
  assert.equal(p.host.audio, system);
  assert.equal(p.saved().audioSource, 'display');
  assert.equal(p.saved().audio, true);
});

test('a picker resolving after pause cannot restart video or the old mic', async () => {
  const p = page();
  p.settings.audioSource = 'mic';
  p.host.audio = track();
  const video = track(), audio = track();
  p.mediaDevices.getDisplayMedia = async () => ({ getVideoTracks: () => [video], getAudioTracks: () => [audio] });
  const change = p.choose('display');
  p.pauseSharing();
  await change;
  assert.equal(video.readyState, 'ended');
  assert.equal(audio.readyState, 'ended');
  assert.equal(p.host.video, null);
  assert.equal(p.saved().audio, false);
});

test('eight silent drops spread over 24 submissions do not permanently stop HEVC', async () => {
  const p = page(n => n <= 24 && n % 3 === 0);
  for (let i = 0; i < 200; ++i) await p.frame();
  assert.equal(p.sent.at(-1).ts, 200 * 40000);
  assert.equal(p.pipe.captured.size, 0);
});

test('a full encoder stall rebuilds the encoder and resumes with a keyframe', async () => {
  const p = page(n => n <= 8);
  for (let i = 0; i < 8; ++i) await p.frame();
  const previous = p.pipe.encoder;
  previous.encodeQueueSize = 2;
  await p.frame(3840, 2160, 1000);
  assert.equal(previous.state, 'closed');
  assert.equal(p.sent.length, 1);
  assert.equal(p.sent[0].key, true);
  assert.equal(p.pipe.captured.size, 0);
});

test('live HEVC resolution changes use the selected dimensions for both encoder and automatic bitrate', async () => {
  const p = page();
  await p.frame();
  const previous = p.pipe.encoder;
  p.updateSetting('res', '720');
  await p.frame();
  assert.equal(previous.state, 'closed');
  assert.equal(p.pipe.encoder.config.width, 1280);
  assert.equal(p.pipe.encoder.config.height, 720);
  assert.equal(p.pipe.encoder.config.bitrate, 6636000);
  assert.equal(p.budgets.at(-1), 6636000);
  assert.equal(p.sent.at(-1).key, true);
  await p.frame(2160, 3840);
  assert.equal(p.pipe.config.width, 720);
  assert.equal(p.pipe.config.height, 1280);
  await p.frame(1600, 1200);
  assert.equal(p.pipe.config.width, 960);
  assert.equal(p.pipe.config.height, 720);
  await p.frame(640, 480);
  assert.equal(p.pipe.config.width, 640);
  assert.equal(p.pipe.config.height, 480);
});
