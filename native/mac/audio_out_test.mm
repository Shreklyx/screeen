// The Mac app's sound output (audio_out_mac.mm – the same file that goes into the app) on a pretended Mac: its outputs, and
// which of Core Audio's calls do not work there. Two tones come in as they do from the other computer (FLAC packets, with a
// Windows computer's time); what the output is given is measured – the left tone on the left, the right one on the right.
// A local simulation: nothing is played, no device of this Mac is opened or asked for.
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMotion/CoreMotion.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/* ------------------------------------------------ the pretended Mac */

namespace pretend {

struct Device {
  double rate = 48000;
  int channels = 2;
  bool muted = false, stuck = false; // (stuck: it was started, and asks for nothing)
  float volume = 1;
  std::map<std::string, OSStatus> fails; // what a call answers here
  double slow = 0;                       // ms: starting it takes so long (Bluetooth)
  std::vector<float> heard;              // what it was given, the first two channels
  int heardRate = 0, heardChannels = 0;
};

struct Computer {
  std::mutex mu;
  std::map<AudioObjectID, Device> devices;
  AudioObjectID chosen = 0;
  int units = 0, running = 0, changed = 0; // (changed: calls that would have changed something of the user's)
};
Computer& computer() {
  static Computer c;
  return c;
}
template <typename F> auto with(F f) {
  std::lock_guard<std::mutex> l(computer().mu);
  return f(computer());
}

struct Unit {
  AURenderCallbackStruct cb = {};
  AudioStreamBasicDescription fmt = {};
  std::atomic<bool> on{false};
  std::thread thread;
  AudioObjectID opened = 0;
};

OSStatus answer(const char* call) {
  return with([&](Computer& c) -> OSStatus {
    const auto d = c.devices.find(c.chosen);
    if (d == c.devices.end()) return kAudioHardwareBadDeviceError;
    const auto f = d->second.fails.find(call);
    return f == d->second.fails.end() ? OSStatus(noErr) : f->second;
  });
}

AudioComponent findNext(AudioComponent, const AudioComponentDescription*) { return reinterpret_cast<AudioComponent>(1); }

OSStatus instanceNew(AudioComponent, AudioUnit* out) {
  if (const OSStatus s = answer("New"); s != noErr) return s;
  with([](Computer& c) { return ++c.units; });
  *out = reinterpret_cast<AudioUnit>(new Unit());
  return noErr;
}

OSStatus unitGet(AudioUnit, AudioUnitPropertyID what, AudioUnitScope scope, AudioUnitElement, void* data, UInt32* size) {
  if (what != kAudioUnitProperty_StreamFormat || scope != kAudioUnitScope_Output || *size != sizeof(AudioStreamBasicDescription)) return kAudioUnitErr_InvalidProperty;
  if (const OSStatus s = answer("Format"); s != noErr) return s;
  return with([&](Computer& c) -> OSStatus {
    AudioStreamBasicDescription f = {};
    f.mSampleRate = c.devices[c.chosen].rate;
    f.mChannelsPerFrame = UInt32(c.devices[c.chosen].channels);
    *static_cast<AudioStreamBasicDescription*>(data) = f;
    return noErr;
  });
}

OSStatus unitSet(AudioUnit unit, AudioUnitPropertyID what, AudioUnitScope, AudioUnitElement, const void* data, UInt32) {
  auto* u = reinterpret_cast<Unit*>(unit);
  if (what == kAudioUnitProperty_StreamFormat) {
    const auto& f = *static_cast<const AudioStreamBasicDescription*>(data);
    if (const OSStatus s = answer("SetFormat"); s != noErr) return s;
    if (f.mSampleRate != 48000 || f.mChannelsPerFrame != 2)
      if (const OSStatus s = answer("SetOwnFormat"); s != noErr) return s; // (it takes 48 kHz stereo, not its own)
    u->fmt = f;
  }
  if (what == kAudioUnitProperty_SetRenderCallback) {
    if (const OSStatus s = answer("Callback"); s != noErr) return s;
    u->cb = *static_cast<const AURenderCallbackStruct*>(data);
  }
  return noErr;
}

OSStatus initialize(AudioUnit) { return answer("Initialize"); }

/** The output's own thread: it asks for 5 ms at a time, and the unit goes with whatever output is chosen. */
OSStatus start(AudioUnit unit) {
  auto* u = reinterpret_cast<Unit*>(unit);
  if (const OSStatus s = answer("Start"); s != noErr) return s;
  const double slow = with([&](Computer& c) { u->opened = c.chosen; return c.devices[c.chosen].slow; });
  if (slow > 0) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(slow));
  with([](Computer& c) { return ++c.running; });
  u->on = true;
  u->thread = std::thread([u] {
    const int rate = int(u->fmt.mSampleRate), channels = int(u->fmt.mChannelsPerFrame), frames = rate / 200;
    std::vector<float> out(size_t(frames) * size_t(channels));
    for (auto due = std::chrono::steady_clock::now(); u->on; due += std::chrono::milliseconds(5)) {
      std::this_thread::sleep_until(due);
      if (with([](Computer& c) { const auto d = c.devices.find(c.chosen); return d == c.devices.end() || d->second.stuck; })) continue;
      AudioBufferList list = {};
      list.mNumberBuffers = 1;
      list.mBuffers[0] = {UInt32(channels), UInt32(out.size() * sizeof(float)), out.data()};
      AudioUnitRenderActionFlags flags = 0;
      AudioTimeStamp when = {};
      if (u->cb.inputProc) u->cb.inputProc(u->cb.inputProcRefCon, &flags, &when, 0, UInt32(frames), &list);
      with([&](Computer& c) {
        Device& d = c.devices[c.chosen];
        if (d.heardRate != rate || d.heardChannels != channels) d.heard.clear();
        d.heardRate = rate, d.heardChannels = channels;
        for (int i = 0; i < frames; ++i)
          for (int ear = 0; ear < 2; ++ear) d.heard.push_back(channels > ear ? out[size_t(i * channels + ear)] : 0);
        return 0;
      });
    }
  });
  return noErr;
}

OSStatus stop(AudioUnit unit) {
  auto* u = reinterpret_cast<Unit*>(unit);
  if (!u->on.exchange(false)) return noErr;
  u->thread.join();
  with([](Computer& c) { return --c.running; });
  return noErr;
}

OSStatus dispose(AudioComponentInstance unit) {
  stop(unit);
  delete reinterpret_cast<Unit*>(unit);
  with([](Computer& c) { return --c.units; });
  return noErr;
}

Boolean has(AudioObjectID, const AudioObjectPropertyAddress*) { return true; }

OSStatus get(AudioObjectID object, const AudioObjectPropertyAddress* what, UInt32, const void*, UInt32* size, void* data) {
  return with([&](Computer& c) -> OSStatus {
    if (object == kAudioObjectSystemObject) {
      if (what->mSelector != kAudioHardwarePropertyDefaultOutputDevice || *size != sizeof(AudioObjectID)) return kAudioHardwareUnknownPropertyError;
      *static_cast<AudioObjectID*>(data) = c.chosen;
      return noErr;
    }
    const auto d = c.devices.find(object);
    if (d == c.devices.end()) return kAudioHardwareBadObjectError;
    if (what->mSelector == kAudioDevicePropertyNominalSampleRate) return *static_cast<Float64*>(data) = d->second.rate, noErr;
    if (what->mSelector == kAudioDevicePropertyMute) return *static_cast<UInt32*>(data) = d->second.muted, noErr;
    if (what->mSelector == 'vmvc') return *static_cast<Float32*>(data) = d->second.volume, noErr;
    return kAudioHardwareUnknownPropertyError;
  });
}

/** Nothing of the user's may ever be changed: the app has no such call. Were there one, it would come here. */
OSStatus set(AudioObjectID, const AudioObjectPropertyAddress*, UInt32, const void*, UInt32, const void*) {
  with([](Computer& c) { return ++c.changed; });
  return noErr;
}

}  // namespace pretend

#define AudioComponentFindNext pretend::findNext
#define AudioComponentInstanceNew pretend::instanceNew
#define AudioComponentInstanceDispose pretend::dispose
#define AudioUnitGetProperty pretend::unitGet
#define AudioUnitSetProperty pretend::unitSet
#define AudioUnitInitialize pretend::initialize
#define AudioUnitUninitialize pretend::stop
#define AudioOutputUnitStart pretend::start
#define AudioOutputUnitStop pretend::stop
#define AudioObjectHasProperty pretend::has
#define AudioObjectGetPropertyData pretend::get
#define AudioObjectSetPropertyData pretend::set
#include "audio_out_mac.mm"

#include "../tests/tone.h"
#include "flac_sender.h"

/* ------------------------------------------------ what is tried */

using pretend::computer;
using pretend::Device;
using pretend::with;

namespace {

int failures = 0, checks = 0, again = 0, wrong = 0;
std::string current;
void check(bool ok, const std::string& what, int line) {
  ++checks;
  if (ok) return;
  ++wrong;
  std::printf("HIBA (%d. sor, %s): %s\n", line, current.c_str(), what.c_str());
}
#define CHECK(ok, what) check((ok), (what), __LINE__)

/** In real time, on a computer that may be busy with other things: tried again twice at most, and it says so. */
void scene(const char* name, const std::function<void()>& run) {
  current = name;
  for (int tries = 1;; ++tries) {
    with([](pretend::Computer& c) { c.devices.clear(); c.chosen = 0; return 0; });
    wrong = 0;
    run();
    if (!wrong && tries > 1) ++again;
    if (wrong && tries == 3) failures += wrong;
    if (!wrong || tries == 3) {
      std::printf("%s %s%s\n", wrong ? "HIBA" : "ok  ", name, tries == 1 ? "" : wrong ? " (háromszor is)" : tries == 2 ? " (másodszorra)" : " (harmadszorra)");
      std::fflush(stdout);
      return;
    }
  }
}

std::string number(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.3f", v);
  return b;
}

double ms() { return ss::sound::nowMs(); }

AudioObjectID add(Device d, bool choose = true) {
  return with([&](pretend::Computer& c) {
    const AudioObjectID id = 40 + AudioObjectID(c.devices.size());
    c.devices[id] = std::move(d);
    if (choose) c.chosen = id;
    return id;
  });
}
void choose(AudioObjectID id) { with([&](pretend::Computer& c) { return c.chosen = id; }); }
void change(AudioObjectID id, const std::function<void(Device&)>& f) { with([&](pretend::Computer& c) { f(c.devices[id]); return 0; }); }

struct Heard {
  double left = 0, right = 0, across = 0;
  bool good(double loud = 0.25) const { return std::abs(left - loud) < 0.02 && std::abs(right - loud) < 0.02 && across < 0.01; }
  bool none() const { return left < 0.001 && right < 0.001; }
  std::string str() const { return "bal " + number(left) + ", jobb " + number(right) + ", átszólás " + number(across); }
};

/** The app's output, and the two tones that come in: 440 Hz on the left, 660 Hz on the right, in FLAC packets. */
struct Viewer {
  ss::MacAudioOut out;
  ss::FlacSender flac{2};
  std::vector<float> pcm = std::vector<float>(120);
  double from = ms();
  int64_t sent = 0;

  void feed(double forMs) {
    for (const double end = ms() + forMs; ms() < end; std::this_thread::sleep_for(std::chrono::microseconds(1250)))
      while (double(sent) / 48 < ms() - from + 5) {
        for (int i = 0; i < 60; ++i, ++sent) {
          pcm[size_t(i) * 2] = float(0.25 * std::sin(2 * M_PI * 440 * double(sent) / 48000));
          pcm[size_t(i) * 2 + 1] = float(0.25 * std::sin(2 * M_PI * 660 * double(sent) / 48000));
        }
        const double ts = 1798663200696794.0 + double(sent - 60) * 1e6 / 48000;
        flac.send(pcm.data(), 60, [&](int pair, const uint8_t* d, size_t n) { out.push(pair | 2 << 4, d, n, ts); });
      }
  }
  bool until(double most, const std::function<bool()>& yes) {
    for (const double end = ms() + most; ms() < end; feed(10))
      if (yes()) return true;
    return yes();
  }
  /** What that output is given from now on – measured again, up to five times, until it is as loud as it should be: on a
   *  shared computer the output's thread or this one wakes late now and then, and that spoils a measurement. What is wrong
   *  in the program is wrong in all of them. */
  Heard heard(AudioObjectID id, double loud = 0.25) {
    feed(250);
    Heard h;
    for (int tries = 0; tries < 5; ++tries) {
      change(id, [](Device& d) { d.heard.clear(); });
      feed(400);
      std::vector<float> v;
      int rate = 0;
      change(id, [&](Device& d) { v = d.heard, rate = d.heardRate; });
      h = Heard();
      if (!rate || v.size() < size_t(rate) / 5) continue;
      h.left = tone::level(v, 0, 440, rate);
      h.right = tone::level(v, 1, 660, rate);
      h.across = std::max(tone::level(v, 0, 660, rate), tone::level(v, 1, 440, rate));
      if (loud > 0 ? h.good(loud) : h.none()) break;
    }
    return h;
  }
  std::string told() const {
    const ss::sound::Output o = out.output();
    return std::string(o.open ? "nyitva " : "zárva ") + std::to_string(o.rate) + " Hz, " + std::to_string(o.channels) + " csatorna, " + std::to_string(o.opened) + ". megnyitás" +
           (o.why ? " · " + o.why.step + " " + o.why.code : "");
  }
  /** What the viewer reads in the "Hang" line. */
  ss::sound::Told line() const {
    ss::sound::Here h;
    h.since = from;
    h.flow = out.flow();
    h.output = out.output();
    return ss::sound::tell(h, ms());
  }
};

struct Case {
  double rate;
  int channels, givenRate, givenChannels;
  std::string str() const { return number(rate) + " Hz, " + std::to_string(channels) + " csatorna"; }
};

void playsOn(const Case& c) {
  Device d;
  d.rate = c.rate;
  d.channels = c.channels;
  const AudioObjectID id = add(d);
  Viewer v;
  const Heard h = v.heard(id);
  CHECK(h.good(), h.str() + " · " + v.told());
  change(id, [&](Device& x) { CHECK(x.heardRate == c.givenRate && x.heardChannels == c.givenChannels, std::to_string(x.heardRate) + " Hz-en " + std::to_string(x.heardChannels) + " csatornát kapott"); });
  const ss::sound::Output o = v.out.output();
  CHECK(o.open && !o.why && o.opened == 1 && o.rate == int(c.rate), v.told());
  CHECK(v.until(1000, [&] { return std::abs(v.out.flow().out - 0.25f) < 0.02f; }), "szint a kimeneten: " + number(v.out.flow().out));
  const ss::sound::Flow f = v.out.flow();
  CHECK(f.heardAt > 0 && !f.refused, "a lejátszó nem mondja, hogy szól");
}

void saysWhy(const char* call, OSStatus status, const std::string& step, const std::string& code, const std::string& words) {
  Device d;
  d.fails[call] = status;
  const AudioObjectID id = add(d);
  Viewer v;
  CHECK(v.until(1500, [&] { return bool(v.out.output().why); }), std::string(call) + ": " + v.told());
  const ss::sound::Output o = v.out.output();
  CHECK(!o.open && o.why.step == step && o.why.code == code, std::string(call) + ": " + v.told());
  CHECK(v.until(500, [&] { return v.line().state == ss::sound::State::Failed; }) && v.line().detail.find(words) != std::string::npos, v.line().text + " · " + v.line().detail);
  // the reason is gone: it plays, without anybody's doing
  change(id, [](Device& x) { x.fails.clear(); });
  CHECK(v.until(2500, [&] { return v.out.output().open; }), std::string(call) + " javulása után: " + v.told());
  const Heard h = v.heard(id);
  CHECK(h.good(), std::string(call) + " javulása után: " + h.str());
  CHECK(v.line().state == ss::sound::State::Playing, v.line().text + " · " + v.line().detail);
}

void anotherFormat() {
  Device d;
  d.rate = 96000;
  d.channels = 6;
  d.fails["SetOwnFormat"] = kAudioUnitErr_FormatNotSupported;
  const AudioObjectID id = add(d);
  Viewer v;
  const Heard h = v.heard(id);
  CHECK(h.good(), h.str() + " · " + v.told());
}

void noOutput() {
  Viewer v;
  CHECK(v.until(1000, [&] { return v.out.output().why.step == "output"; }), v.told());
  CHECK(v.until(500, [&] { return v.line().detail.find("nincs hangkimenete") != std::string::npos; }), v.line().detail);
  v.feed(1200); // (longer than the buffer: before, it counted for hours after this)
  const AudioObjectID id = add({});
  CHECK(v.until(2000, [&] { return v.out.output().open; }), "a kimenet megjelenése után: " + v.told());
  const Heard h = v.heard(id);
  CHECK(h.good(), "a kimenet megjelenése után: " + h.str());
}

void another() {
  const AudioObjectID first = add({});
  Device d;
  d.rate = 96000;
  d.channels = 6;
  const AudioObjectID second = add(d, false);
  Viewer v;
  CHECK(v.heard(first).good(), "az első kimeneten nem szól");
  choose(second); // (headphones)
  CHECK(v.until(1500, [&] { return v.out.output().rate == 96000 && v.out.output().open; }), "váltás után: " + v.told());
  Heard h = v.heard(second);
  CHECK(h.good(), "váltás után: " + h.str());
  change(second, [](Device& x) { CHECK(x.heardChannels == 6, "a hatcsatornás kimenet nem hat csatornát kapott"); });
  change(second, [](Device& x) { x.rate = 44100; }); // (set to another rate in Audio MIDI Setup)
  CHECK(v.until(1500, [&] { return v.out.output().rate == 44100 && v.out.output().open; }), "másik mintavétel után: " + v.told());
  h = v.heard(second);
  CHECK(h.good(), "másik mintavétel után: " + h.str());
  with([&](pretend::Computer& c) { c.chosen = first; c.devices.erase(second); return 0; }); // (unplugged)
  CHECK(v.until(1500, [&] { return v.out.output().rate == 48000 && v.out.output().open; }), "kihúzás után: " + v.told());
  h = v.heard(first);
  CHECK(h.good(), "kihúzás után: " + h.str());
  CHECK(v.out.output().opened == 4 && with([](pretend::Computer& c) { return c.units; }) == 1, "nyitva maradt kimenet: " + v.told());
}

void stuck() {
  const AudioObjectID id = add({});
  Viewer v;
  CHECK(v.heard(id).good(), "az elején nem szól");
  change(id, [](Device& d) { d.stuck = true; });
  CHECK(v.until(3500, [&] { return v.out.output().why.step == "stalled"; }), "elakadás után: " + v.told());
  CHECK(v.line().state == ss::sound::State::Failed && v.line().detail.find("nem kér hangot") != std::string::npos, v.line().text + " · " + v.line().detail);
  change(id, [](Device& d) { d.stuck = false; });
  CHECK(v.until(3000, [&] { return v.line().state == ss::sound::State::Playing; }), "az elakadás után: " + v.told() + " · " + v.line().detail);
  const Heard h = v.heard(id);
  CHECK(h.good(), "az elakadás után: " + h.str());
}

void slowToWake() {
  Device d;
  d.slow = 900; // (Bluetooth headphones)
  const AudioObjectID id = add(d);
  const double before = ms();
  Viewer v;
  CHECK(ms() - before < 100, "az app " + number(ms() - before) + " ms-ig állt a kimenetre várva");
  CHECK(v.until(2500, [&] { return v.out.output().open; }), v.told());
  const Heard h = v.heard(id);
  CHECK(h.good(), h.str());
}

void quieter() {
  const AudioObjectID id = add({});
  Viewer v;
  v.out.setVolume(0.5f);
  Heard h = v.heard(id, 0.125);
  CHECK(h.good(0.125), "fél hangerőn: " + h.str());
  v.out.setVolume(0);
  h = v.heard(id, 0);
  CHECK(h.none(), "némítva: " + h.str());
  v.out.setVolume(1);
  h = v.heard(id);
  CHECK(h.good(), "visszakapcsolva: " + h.str());
  // the Mac's own mute and volume: seen, said, never touched
  CHECK(!v.out.output().muted, "nem volt lenémítva");
  change(id, [](Device& d) { d.muted = true; });
  CHECK(v.until(1200, [&] { return v.out.output().muted; }), "a gép saját némítását nem látja");
  CHECK(v.line().state == ss::sound::State::Playing && v.line().detail.find("saját hangereje") != std::string::npos, v.line().detail);
  change(id, [](Device& d) { d.muted = false, d.volume = 0; });
  v.feed(700);
  CHECK(v.out.output().muted, "a nullára vett hangerőt nem látja");
  change(id, [](Device& d) { d.volume = 0.4f; });
  CHECK(v.until(1200, [&] { return !v.out.output().muted; }), "a némítás vége után is némának mondja");
  CHECK(with([](pretend::Computer& c) { return c.changed; }) == 0, "az app hozzányúlt a gép hangbeállításához");
}

void closes() {
  const AudioObjectID id = add({});
  {
    Viewer v;
    v.heard(id);
    CHECK(with([](pretend::Computer& c) { return c.units == 1 && c.running == 1; }), "nem egy kimenet volt nyitva");
  }
  CHECK(with([](pretend::Computer& c) { return c.units == 0 && c.running == 0; }), "a néző bezárása után nyitva maradt a kimenet");
}

}  // namespace

int main(int argc, char** argv) {
  const std::string part = argc > 1 ? argv[1] : ""; // (outputs, faults; none given: both)
  @autoreleasepool {
    if (part != "faults") {
      for (const Case& c : {Case{48000, 2, 48000, 2}, {96000, 2, 96000, 2}, {44100, 2, 44100, 2}, {192000, 2, 192000, 2}, {48000, 6, 48000, 6}, {96000, 8, 96000, 8},
                            {384000, 2, 48000, 2}, {44099.5, 2, 48000, 2}, {48000, 24, 48000, 8}})
        scene(("szól, bal és jobb a helyén: " + c.str()).c_str(), [&] { playsOn(c); });
      scene("a kimenet a saját formátumát nem fogadja el, 48 kHz sztereót igen", anotherFormat);
      scene("másik kimenet, másik mintavétel, kihúzás", another);
      scene("lassan ébredő kimenet: az app nem áll meg", slowToWake);
      scene("hangerő, némítás, a gép saját némítása", quieter);
      scene("a néző bezárása", closes);
    }
    if (part != "outputs") {
      scene("nincs kimenet, aztán lesz", noOutput);
      scene("a kimenetet más program foglalta le", [] { saysWhy("Initialize", kAudioDevicePermissionsError, "busy", "'!hog'", "másik program"); });
      scene("a kimenet nem nyílik meg", [] { saysWhy("New", kAudio_ParamError, "open", "-50", "Nem indult el"); });
      scene("a kimenet egyetlen formátumot sem fogad el", [] { saysWhy("SetFormat", kAudioUnitErr_FormatNotSupported, "format", "-10868", "formátuma"); });
      scene("a kimenet nem indul el", [] { saysWhy("Start", kAudioHardwareUnspecifiedError, "start", "'what'", "Nem indult el"); });
      scene("a kimenet szó nélkül elakad", stuck);
    }
  }
  std::printf("%d ellenőrzés, %d hiba, %d jelenet csak ismétlésre (helyi szimuláció, nem valódi hangkimenet)\n", checks, failures, again);
  return failures ? 1 : 0;
}
