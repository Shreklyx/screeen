// The Windows app's sound (native/windows/audio.cpp – the same file that goes into the app) on a pretended computer
// (test/wasapi): its outputs, what programs play on them, which of Windows' calls do not work there. What the sharer
// takes is played by a viewer's own buffer (AudioRing) and measured there – the left tone on the left, the right one on
// the right – and what is said of it has to be true: heard, silent, on another output, or the step that did not work.
// A local simulation: that the real Windows does the same, only a trial on one shows.
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "audio.h"
#include "audio_ring.h"
#include "audioclient.h"
#include "engine.h"
#include "flac_sender.h"
#include "opus_audio.h"
#include "play.h"
#include "../../tests/tone.h"

using namespace played;
using ss::sound::Source;

namespace {

int failures = 0, checks = 0, again = 0, wrong = 0; // (wrong: in this try of the scene)
std::string current;
void check(bool ok, const std::string& what, int line) {
  ++checks;
  if (ok) return;
  ++wrong;
  std::printf("HIBA (%d. sor, %s): %s\n", line, current.c_str(), what.c_str());
}
#define CHECK(ok, what) check((ok), (what), __LINE__)

std::string number(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.3f", v);
  return b;
}

bool until(double ms, const std::function<bool()>& yes) {
  for (const double end = nowMs() + ms; nowMs() < end; sleepMs(5))
    if (yes()) return true;
  return yes();
}

struct Heard {
  double left = 0, right = 0, wrong = 0; // 440 Hz on the left, 660 Hz on the right, and either on the other side
  bool good() const { return std::abs(left - 0.25) < 0.02 && std::abs(right - 0.25) < 0.02 && wrong < 0.01; }
  bool none() const { return left < 0.001 && right < 0.001; }
  std::string str() const { return "bal " + number(left) + ", jobb " + number(right) + ", átszólás " + number(wrong); }
};

/** The sharer's capture, and a viewer's buffer that is played from all the time. */
struct Sharer {
  ss::AudioRing ring;
  std::atomic<int> packets{0}, wanted{ss::kAudioFlac};
  std::atomic<double> firstTs{-1};
  std::vector<std::string> said; // (under mu)
  std::mutex mu;
  ss::AudioCapture capture;

  Sharer()
      : capture([this](int pair, int channels, const uint8_t* d, size_t n, double ts) { ++packets, note(ts), ring.push(pair | channels << 4, d, n, ts); },
                [this](const uint8_t* d, size_t n, double ts) { ++packets, note(ts), ring.push(ss::opus_audio::kSub, d, n, ts); }, [this] { return wanted.load(); }, 256,
                [this](const Source& s) {
                  std::lock_guard<std::mutex> l(mu);
                  said.push_back(std::string(ss::sound::nameOf(s.state)) + (s.why ? ":" + s.why.step : "") + (s.elsewhere ? ":elsewhere" : ""));
                }) {
    capture.start();
  }
  void note(double ts) {
    double none = -1;
    firstTs.compare_exchange_strong(none, ts);
  }
  /** What the viewer's output gets in so many ms (after `first`). */
  Heard listen(double ms, double first = 250, int rate = 48000) {
    std::vector<float> all, out(size_t(rate) / 100 * 2);
    const double from = nowMs();
    for (double due = 0; due < first + ms; due += 10) {
      sleepMs(from + due - nowMs());
      ring.pull(out.data(), 2, rate / 100, rate);
      if (due >= first) all.insert(all.end(), out.begin(), out.end());
    }
    Heard h;
    h.left = tone::level(all, 0, 440, rate);
    h.right = tone::level(all, 1, 660, rate);
    h.wrong = std::max(tone::level(all, 0, 660, rate), tone::level(all, 1, 440, rate));
    return h;
  }
  Source::State state() const { return capture.info().source.state; }
  std::string told() const {
    const auto i = capture.info();
    return std::string(ss::sound::nameOf(i.source.state)) + (i.source.why ? " " + i.source.why.step + " " + i.source.why.code : "") + (i.layout.empty() ? "" : " · " + i.layout);
  }
};

Output playing(int rate = 48000, int channels = 2) {
  Output o;
  o.rate = rate;
  o.channels = channels;
  o.tones.assign(size_t(channels), 0);
  o.tones[0] = 440;
  if (channels > 1) o.tones[1] = 660;
  return o;
}

/** Everything here is in real time, and a busy computer may be late for it (a shared one that builds other things too): a
 *  scene that went wrong is tried again, twice at most – what went wrong stays in the output, and so does that it was tried
 *  again. What is wrong in the program goes wrong all three times. */
void scene(const char* name, const std::function<void()>& run) {
  current = name;
  for (int tries = 1;; ++tries) {
    computer().clear();
    wrong = 0;
    run();
    if (!wrong && tries > 1) ++again;
    if (wrong && tries == 3) failures += wrong;
    if (!wrong || tries == 3) {
      std::printf("%s %s%s\n", wrong ? "HIBA" : "ok  ", name, tries == 1 ? "" : wrong ? " (háromszor is)" : tries == 2 ? " (másodszorra)" : " (harmadszorra)");
      std::fflush(stdout);
      return;
    }
    sleepMs(500);
  }
}

/* ------------------------------------------------ the sharer */

void heardAsPlayed() {
  computer().add(playing());
  Sharer s;
  const Heard h = s.listen(400);
  CHECK(h.good(), h.str());
  CHECK(s.state() == Source::State::On, s.told());
  const auto i = s.capture.info();
  CHECK(i.blocks > 50 && i.silent == 0 && i.packets > 300 && std::abs(i.level - 0.25f) < 0.01f && i.madeAt > 0 && i.opened == 1 && !i.polled,
        "számlálók: " + std::to_string(i.blocks) + " blokk, " + std::to_string(i.silent) + " néma, " + std::to_string(i.packets) + " csomag, szint " + number(i.level));
  // (on Windows' own clock since the start: the viewers up to 2.2.155 throw a time since 1970 away)
  CHECK(s.firstTs > 0 && s.firstTs < 1e15, "az első csomag ideje: " + std::to_string(s.firstTs));
  const ss::sound::Flow f = s.ring.flow();
  CHECK(f.received > 300 && !f.refused && f.heardAt > 0, std::to_string(f.refused) + " eldobva ebből: " + std::to_string(f.received));
}

void everyFormat() {
  struct Case { int rate, channels, bits; bool ieee; };
  for (Case c : {Case{44100, 2, 32, true}, {96000, 2, 32, true}, {192000, 2, 32, true}, {48000, 6, 32, true}, {48000, 8, 32, true}, {48000, 2, 16, false}, {44100, 2, 24, false}, {48000, 2, 32, false}}) {
    computer().clear();
    Output o = playing(c.rate, c.channels);
    o.bits = c.bits;
    o.ieee = c.ieee;
    computer().add(o);
    Sharer s;
    const Heard h = s.listen(300, 250, c.rate);
    const std::string name = std::to_string(c.rate) + " Hz, " + std::to_string(c.channels) + " csatorna, " + std::to_string(c.bits) + (c.ieee ? " bit lebegőpontos" : " bit egész");
    CHECK(h.good(), name + ": " + h.str());
    CHECK(s.capture.info().layout == std::to_string(c.rate) + " Hz, " + std::to_string(c.channels) + " csatorna", name + ": " + s.told());
  }
}

void opusToo() {
  computer().add(playing(44100));
  Sharer s;
  s.wanted = ss::kAudioOpus;
  const Heard h = s.listen(400, 400);
  CHECK(h.good(), h.str());
  CHECK(s.ring.flow().refused == 0, "eldobott Opus-csomag");
}

void silenceIsSilence() {
  Output o = playing();
  o.tones.clear();
  Place at = computer().add(o);
  Sharer s;
  const Heard h = s.listen(300, 1200);
  CHECK(h.none(), h.str());
  CHECK(s.state() == Source::State::Silent && !s.capture.info().source.elsewhere, s.told());
  CHECK(s.packets > 300, "néma forrásnál is megy a hang: " + std::to_string(s.packets) + " csomag");
  computer().change([&] { at->tones = {440, 660}; });
  CHECK(until(1000, [&] { return s.state() == Source::State::On; }), "megszólalás után: " + s.told());
  CHECK(s.listen(300).good(), "megszólalás után nem hallani");
  computer().change([&] { at->tones.clear(); });
  CHECK(!until(1500, [&] { return s.state() != Source::State::On; }), "egy rövid szünet még nem néma forrás");
  CHECK(until(3500, [&] { return s.state() == Source::State::Silent; }), "elhallgatás után: " + s.told());
}

void playsElsewhere() {
  Output o = playing();
  o.tones.clear();
  o.name = "Monitor";
  Place standard = computer().add(o);
  Output other = playing();
  other.name = "Fejhallgató";
  Place second = computer().add(other);
  Sharer s;
  CHECK(until(2500, [&] { return s.capture.info().source.elsewhere; }), s.told());
  const auto i = s.capture.info();
  CHECK(i.output == "Monitor" && i.other == "Fejhallgató", "kimenetek: " + i.output + " / " + i.other);
  const std::string own = ss::sound::ownText(i.source, i.layout, i.output, i.other);
  CHECK(own.find("„Fejhallgató”") != std::string::npos && own.find("„Monitor”") != std::string::npos, own);
  // the user makes the two the same one
  computer().choose(second);
  CHECK(until(1500, [&] { return s.state() == Source::State::On; }), "átállítás után: " + s.told());
  CHECK(s.listen(300).good(), "átállítás után nem hallani");
  CHECK(s.capture.info().other.empty() && s.capture.info().output == "Fejhallgató", "a másik kimenet neve ott maradt");
}

void withoutSignals() {
  // Windows does not say when there is something (Windows 10 before 1703 for a loopback; a driver that never does)
  Output o = playing();
  o.signals = false;
  computer().add(o);
  Sharer s;
  const Heard h = s.listen(400, 500);
  CHECK(h.good(), h.str());
  CHECK(s.capture.info().polled && s.state() == Source::State::On, s.told());
}

void anotherWay(const char* call, HRESULT hr) {
  Output o = playing();
  o.fails[call] = hr;
  Place at = computer().add(o);
  Sharer s;
  const Heard h = s.listen(400, 500);
  CHECK(h.good(), std::string(call) + ": " + h.str() + " · " + s.told());
}

void saysWhy(const char* call, HRESULT hr, const std::string& step, const std::string& code, const std::string& words) {
  Output o = playing();
  o.fails[call] = hr;
  Place at = computer().add(o);
  Sharer s;
  CHECK(until(2000, [&] { return s.state() == Source::State::Failed; }), std::string(call) + ": " + s.told());
  const auto i = s.capture.info();
  CHECK(i.source.why.step == step && i.source.why.code == code, std::string(call) + ": " + s.told());
  CHECK(ss::sound::sourceText(i.source.why, true).find(words) != std::string::npos, ss::sound::sourceText(i.source.why, true));
  CHECK(i.layout.empty(), "hang nélkül is ezt írta: " + i.layout);
  // … and it goes on trying: when the reason is gone, there is sound, without anybody's doing
  computer().change([&] { at->fails.clear(); });
  CHECK(until(2000, [&] { return s.state() == Source::State::On; }), std::string(call) + " javulása után: " + s.told());
  CHECK(s.listen(300).good(), std::string(call) + " javulása után nem hallani");
}

void noOutput() {
  Place at = computer().add(playing());
  computer().choose(nullptr);
  Sharer s;
  CHECK(until(1000, [&] { return s.state() == Source::State::Failed; }) && s.capture.info().source.why.step == "output", s.told());
  computer().choose(at); // (a monitor's speakers wake up)
  CHECK(until(1000, [&] { return s.state() == Source::State::On; }), "a kimenet megjelenése után: " + s.told());
  CHECK(s.listen(300).good(), "a kimenet megjelenése után nem hallani");
}

void service() {
  computer().sound = false;
  computer().add(playing());
  Sharer s;
  CHECK(until(1000, [&] { return s.state() == Source::State::Failed; }) && s.capture.info().source.why.step == "service", s.told());
  computer().change([] { computer().sound = true; });
  CHECK(until(1500, [&] { return s.state() == Source::State::On; }), "a szolgáltatás indulása után: " + s.told());
}

void changesWhileUsed() {
  Place first = computer().add(playing());
  Place second = computer().add(playing(44100, 6));
  Sharer s;
  CHECK(s.listen(200).good(), "az első kimeneten nem hallani");
  // another output is chosen: other rate, other speakers
  computer().choose(second);
  CHECK(until(1000, [&] { return s.capture.info().layout == "44100 Hz, 6 csatorna"; }), "kimenetváltás után: " + s.told());
  CHECK(s.listen(300, 300, 44100).good(), "kimenetváltás után nem hallani");
  // that one is unplugged: Windows chooses the first one again
  computer().change([&] { second->gone = true; });
  sleepMs(30);
  computer().choose(first);
  CHECK(until(1000, [&] { return s.capture.info().layout == "48000 Hz, 2 csatorna"; }), "kihúzás után: " + s.told());
  CHECK(s.listen(300).good(), "kihúzás után nem hallani");
  {
    std::lock_guard<std::mutex> l(s.mu);
    for (const std::string& x : s.said) CHECK(x.rfind("failed", 0) != 0, "egy váltást hibának mondott: " + x);
  }
  std::lock_guard<std::mutex> l(computer().mu);
  CHECK(first->listening == 1 && second->listening == 0, "nyitva maradt adatfolyam");
}

void stuck() {
  Place at = computer().add(playing());
  Sharer s;
  CHECK(s.listen(200).good(), "az elején nem hallani");
  computer().change([&] { at->stuck = true; });
  CHECK(until(5000, [&] { return s.state() == Source::State::Failed; }) && s.capture.info().source.why.step == "stalled", "elakadás után: " + s.told());
  computer().change([&] { at->stuck = false; });
  CHECK(until(3000, [&] { return s.state() == Source::State::On; }), "az elakadás vége után: " + s.told());
  CHECK(s.listen(300).good(), "az elakadás vége után nem hallani");
}

void onlyWhileWanted() {
  Output o = playing();
  o.tones.clear();
  Place at = computer().add(o);
  Sharer s;
  CHECK(until(500, [&] { std::lock_guard<std::mutex> l(computer().mu); return at->playing == 1; }), "a néma ébrentartó nem indult el");
  s.wanted = 0; // nobody listens: nothing of ours plays there (the computer may fall asleep)
  CHECK(until(500, [&] { std::lock_guard<std::mutex> l(computer().mu); return at->playing == 0; }), "senki nem figyel, és mégis játszik valamit");
  const int before = s.packets;
  sleepMs(300);
  CHECK(s.packets - before <= 1, "senkinek sem küldött csomag: " + std::to_string(s.packets - before));
  CHECK(until(1500, [&] { return s.state() == Source::State::Silent; }), "hallgató nélkül: " + s.told());
  s.wanted = ss::kAudioFlac;
  computer().change([&] { at->tones = {440, 660}; });
  CHECK(s.listen(300).good(), "az új néző nem hallja");
}

/* ------------------------------------------------ the viewer */

struct Viewer {
  ss::AudioPlayer player;
  ss::FlacSender flac{2};
  std::vector<float> pcm = std::vector<float>(120);
  double from = nowMs();
  int64_t sent = 0;
  /** So many ms of the two tones come in. */
  void feed(double ms) {
    for (const double end = nowMs() + ms; nowMs() < end; sleepMs(1.25)) {
      while (double(sent) / 48 < nowMs() - from + 5) {
        for (int i = 0; i < 60; ++i, ++sent) {
          pcm[size_t(i) * 2] = float(0.25 * std::sin(2 * 3.14159265358979323846 * 440 * double(sent) / 48000));
          pcm[size_t(i) * 2 + 1] = float(0.25 * std::sin(2 * 3.14159265358979323846 * 660 * double(sent) / 48000));
        }
        const double ts = 1798663200696794.0 + double(sent - 60) * 1e6 / 48000;
        flac.send(pcm.data(), 60, [&](int pair, const uint8_t* d, size_t n) { player.push(pair | 2 << 4, d, n, ts); });
      }
    }
  }
  std::string told() const {
    const ss::sound::Output o = player.output();
    return std::string(o.open ? "nyitva " : "zárva ") + std::to_string(o.rate) + " Hz, " + std::to_string(o.channels) + " csatorna" + (o.why ? " · " + o.why.step + " " + o.why.code : "");
  }
};

/** What the speakers got in so many ms – measured again, up to five times, until it is as it should be: an output that
 *  takes a piece every few ms has nothing to play while the app's thread waits for its turn, and on a shared computer
 *  that spoils a third of these measurements. What is wrong in the program is wrong in all of them. */
Heard played(const Place& at, Viewer& v, double ms = 400) {
  v.feed(300);
  Heard h;
  for (int tries = 0; tries < 5 && !h.good(); ++tries) {
    {
      std::lock_guard<std::mutex> l(computer().mu);
      at->heard.clear();
    }
    v.feed(ms);
    std::vector<float> all;
    int rate = 0;
    {
      std::lock_guard<std::mutex> l(computer().mu);
      all = at->heard;
      rate = at->heardRate;
    }
    h = Heard();
    if (!rate || all.size() < size_t(rate) / 5) continue;
    h.left = tone::level(all, 0, 440, rate);
    h.right = tone::level(all, 1, 660, rate);
    h.wrong = std::max(tone::level(all, 0, 660, rate), tone::level(all, 1, 440, rate));
  }
  return h;
}

struct Case {
  int rate, channels, bits;
  bool ieee, shorter;
  std::string str() const { return std::to_string(rate) + " Hz, " + std::to_string(channels) + " csatorna, " + std::to_string(bits) + " bit" + (shorter ? ", rövid adagokban" : ""); }
};

void playsOn(const Case& c) {
  Output o;
  o.rate = c.rate;
  o.channels = c.channels;
  o.bits = c.bits;
  o.ieee = c.ieee;
  o.shorter = c.shorter;
  Place at = computer().add(o);
  Viewer v;
  const Heard h = played(at, v);
  CHECK(h.good(), h.str() + " · " + v.told());
  CHECK(until(1000, [&] { v.feed(20); return std::abs(v.player.flow().out - 0.25f) < 0.02f; }), "szint a kimeneten: " + number(v.player.flow().out));
  const ss::sound::Flow f = v.player.flow();
  CHECK(f.heardAt > 0 && !f.refused, "a lejátszó nem mondja, hogy szól");
}

void playerAnotherWay(const char* call, HRESULT hr) {
  Output o;
  o.fails[call] = hr;
  Place at = computer().add(o);
  Viewer v;
  const Heard h = played(at, v);
  CHECK(h.good(), std::string(call) + ": " + h.str() + " · " + v.told());
}

void playerSaysWhy(const char* call, HRESULT hr, const std::string& step, const std::string& code) {
  Output o;
  o.fails[call] = hr;
  Place at = computer().add(o);
  Viewer v;
  CHECK(until(2000, [&] { return bool(v.player.output().why); }), std::string(call) + ": " + v.told());
  const ss::sound::Output out = v.player.output();
  CHECK(!out.open && out.why.step == step && out.why.code == code, std::string(call) + ": " + v.told());
  computer().change([&] { at->fails.clear(); });
  CHECK(until(1500, [&] { return v.player.output().open && !v.player.output().why; }), std::string(call) + " javulása után: " + v.told());
  CHECK(played(at, v).good(), std::string(call) + " javulása után nem szól");
}

void playerFollows() {
  Place first = computer().add({});
  Output o;
  o.rate = 44100;
  Place second = computer().add(o);
  Viewer v;
  CHECK(played(first, v).good(), "az első kimeneten nem szól");
  computer().choose(second);
  CHECK(played(second, v).good(), "a másik kimeneten nem szól: " + v.told());
  computer().change([&] { second->gone = true; });
  sleepMs(20);
  computer().choose(first);
  CHECK(played(first, v).good(), "kihúzás után nem szól: " + v.told());
  CHECK(!v.player.output().why && v.player.output().opened == 3, v.told());
  computer().choose(nullptr);
  CHECK(until(1000, [&] { return v.player.output().why.step == "output"; }), "kimenet nélkül: " + v.told());
  computer().choose(first);
  CHECK(played(first, v).good(), "a visszadugott kimeneten nem szól: " + v.told());
}

void playerStuck() {
  Place at = computer().add({});
  Viewer v;
  CHECK(played(at, v).good(), "az elején nem szól");
  computer().change([&] { at->stuck = true; });
  CHECK(until(6000, [&] { v.feed(50); return v.player.output().why.step == "stalled"; }), "elakadás után: " + v.told());
  computer().change([&] { at->stuck = false; });
  CHECK(until(4000, [&] { v.feed(50); return v.player.output().open; }), "az elakadás vége után: " + v.told());
  CHECK(played(at, v).good(), "az elakadás vége után nem szól");
}

void ownVolumeSeen() {
  Place at = computer().add({});
  Viewer v;
  v.feed(200);
  CHECK(!v.player.output().muted, "nem volt lenémítva");
  computer().change([&] { at->muted = true; });
  CHECK(until(1500, [&] { return v.player.output().muted; }), "a gép saját némítását nem látja");
  computer().change([&] { at->muted = false, at->oursMuted = true; });
  sleepMs(1100);
  CHECK(v.player.output().muted, "a hangerőkeverőben lenémított appot nem látja");
  computer().change([&] { at->oursMuted = false; });
  CHECK(until(1500, [&] { return !v.player.output().muted; }), "a némítás vége után is némának mondja");
}

}  // namespace

int main(int argc, char** argv) {
  const std::string side = argc > 1 ? argv[1] : ""; // (sharer, viewer; none given: both)
  if (side != "viewer") {
    scene("a megosztott gép hangja a nézőnél szól, bal és jobb a helyén", heardAsPlayed);
    scene("minden mintavétel, csatornaszám és bitmélység", everyFormat);
    scene("Opus, 44,1 kHz-es kimenetről", opusToo);
    scene("a csend csend, és utána megszólal", silenceIsSilence);
    scene("a hang egy másik kimeneten szól", playsElsewhere);
    scene("a Windows nem jelez a hangról", withoutSignals);
    scene("a jelzés beállítása nem sikerül", [] { anotherWay("SetEventHandle", E_INVALIDARG); });
    scene("a kimenetet más program foglalta le", [] { saysWhy("Initialize", AUDCLNT_E_DEVICE_IN_USE, "busy", "0x8889000A", "másik program"); });
    scene("a hang olvasója nem jön létre", [] { saysWhy("GetService", E_FAIL, "reader", "0x80004005", "nem indult el"); });
    scene("a rögzítés nem indul el", [] { saysWhy("Start", E_FAIL, "start", "0x80004005", "nem indult el"); });
    scene("a hangszolgáltatás leállt", [] { saysWhy("Start", AUDCLNT_E_SERVICE_NOT_RUNNING, "service", "0x88890010", "hangszolgáltatása"); });
    scene("a rendszer nem engedi", [] { saysWhy("Activate", E_ACCESSDENIED, "permission", "0x80070005", "nem engedi"); });
    scene("nincs kimenet, aztán lesz", noOutput);
    scene("nincs hangrendszer, aztán lesz", service);
    scene("kimenetváltás és kihúzás megosztás közben", changesWhileUsed);
    scene("a rögzítés szó nélkül elakad", stuck);
    scene("néző nélkül nem játszik semmit", onlyWhileWanted);
  }
  if (side != "sharer") {
    for (const Case& c : {Case{48000, 2, 32, true, true}, {48000, 2, 32, true, false}, {44100, 2, 32, true, true}, {96000, 2, 32, true, true}, {192000, 8, 32, true, true},
                          {384000, 2, 32, true, true}, {48000, 2, 24, false, true}, {48000, 6, 16, false, false}})
      scene(("a néző gépén szól: " + c.str()).c_str(), [&] { playsOn(c); });
    scene("a néző kimenete nem jelez", [] { playerAnotherWay("SetEventHandle", E_INVALIDARG); });
    scene("a néző kimenete foglalt", [] { playerSaysWhy("Initialize", AUDCLNT_E_DEVICE_IN_USE, "busy", "0x8889000A"); });
    scene("a néző kimenete nem indul el", [] { playerSaysWhy("Start", E_FAIL, "start", "0x80004005"); });
    scene("a néző kimenetének írója nem jön létre", [] { playerSaysWhy("GetService", E_FAIL, "writer", "0x80004005"); });
    scene("a néző kimenetet vált, kihúz, visszadug", playerFollows);
    scene("a néző kimenete szó nélkül elakad", playerStuck);
    scene("a néző gépének saját némítása", ownVolumeSeen);
  }
  computer().clear();
  std::printf("%d ellenőrzés, %d hiba, %d jelenet csak ismétlésre (helyi szimuláció, nem valódi Windows)\n", checks, failures, again);
  return failures ? 1 : 0;
}
