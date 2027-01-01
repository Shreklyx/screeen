// ss-cli – the session engine without a window: shares a recorded H.265 stream (the default format) or a
// deterministic SLP1 pixel fixture (lossless), or watches a room and reports what arrived. For tests against
// the server, the apps and the browsers.
//
//   ss-cli host --server http://127.0.0.1:8090 --password titok123 --hevc file.h265 [--fps 60] [--seconds 30]
//   ss-cli host --server http://127.0.0.1:8090 --password titok123 --pattern [--fps 60] [--seconds 30]
//   ss-cli view --server http://127.0.0.1:8090 --code abc123 [--seconds 10] [--out received]
//   host: [--hevc FILE --pattern --switch-at S (H.265 first; after S seconds the sharer switches to lossless)]
//         [--log-viewers (prints the viewers' list as it changes: each one's line – capKbps, paceMbps, queueMs)]
//         H.265: as an encoder, it follows the bitrate the engine asks for (frames padded with zeros after
//         their data up to --kbps); a keyframe asked for: the stream again from its first (IRAP) access unit
//   view: [--hevc (plays H.265 – it does not decode it)] [--verify-hevc FILE (also: every access unit one of
//         the file's, byte for byte)] [--out FILE (H.265: every access unit, a stream ffmpeg decodes; SLP1: the
//         first frame)]
//   the room's chat, both: [--name NAME] [--chat TEXT (once in the room)] [--chat-reply TEXT ({name}: who wrote)]
//   host: [--resume CODE:TOKEN (take that room back)] [--keep (leave the room open at the end, as an app quitting)]
//         [--kbps N (sets the raw fixture size for transport benchmarks)] [--relay] [--tcp] [--permanent] [--access PASSWORD (to enter)]
//         [--tone (a 440/660 Hz stereo tone as the sound: lossless FLAC, and/or Opus to the viewers whose session has it)]
//         [--clock-1970 (the tone's time is the one since 1970, as every Windows app up to 2.2.155 told it)]
//         [--sound LIST (what the sharer says of its sound: "starting,3=failed:busy:0x8889000A,5=silent:elsewhere,7=on" –
//          from the start, then from so many seconds on; without it: on with --tone, else nothing, as an older app)]
//         [--audio auto|opus|flac (Opus: auto – gaming sessions; opus – any H.265 session)] [--opus-kbps N]
//         [--bars (1280×720 colour bars instead of the noise fixture: what a window can be checked by)]
//         [--card RUN (every picture painted anew: the test card, testcard.h; its target counts the clicks)] [--size WxH]
//         [--encode (the card in H.265, by this computer's own encoder, as the app does; else lossless)]
//         [--lock-at S --unlock-at S (the screen locked: nobody controls it meanwhile)]
//         [--pause-at S --live-at S (the picture paused, then going on)] [--dismiss-at S (everyone watching sent out)]
//         [--pair-answer-delay-ms N (simulate the owner reading the pairing dialog)]
//         [--no-input (this computer cannot apply input: control is refused, "unsupported")]
//         [--input-blocked WHY (input not allowed here now, as a Mac without the Accessibility permission: control
//          is refused with WHY, e.g. "permission")]
//   both: [--files NOTES (files beside a control session: exchange.h. Asked on the standard input, a JSON a line – {"policy": …}
//          at the computer they are on, a request at the one that controls –, told as FILES lines; {"end": true}: that was
//          all, its RESULT is told and it ends; NOTES: a folder for what outlives this run)] [--disk-mbps N (as if the disk took no more)]
//         [--clip (with --files: a clipboard of its own, made up – never the real one. On the standard input: {"board": {"text",
//          "html", "hidden", "picture": bytes, "files": [paths]}} its computer's apps copy that; {"front": folder}; {"asks": true}
//          its system would ask before it is read; and at the one that controls: {"keys": "+224 +25 -25 -224"}, {"drive": true},
//          {"paste": "plain"}. Told: BOARD {…} what came onto it, PASTED {…} what is on it when a paste is pressed)]
//         [--machine FILE (with --files: this is a computer that can be asked to start again – made up, nothing of this one's is
//          looked at or started: what it says of itself (common/power_rules.h: facts). A restart is a line, RESTART windows or
//          RESTART firmware, and who reads it ends this program; on the standard input: {"machine": {"refuses": why}} it does
//          not, {"machine": {"ending": false}} somebody has stopped it, {"machine": {"facts": {…}}}, {"locked": true})]
//         [--restarts MS (with --machine: so long after a restart was asked for this program is ended in the middle of whatever
//          it does, as a system does that goes down – exit status 75: whoever runs it starts it again)]
//         [--nets LIST (192.168.7.5/24,…: the networks this one is on. What wakes a computer is never sent: a line, WAKE …)]
//         [--chacha] (ChaCha20-Poly1305 first, as a browser – else AEGIS-128L between two apps)
//         [--no-passages] (host: does not answer when it is asked for files and the like, as an app from before them)
//         [--aead NAME (measuring: this cipher alone: aegis-128l, aes-128-gcm, chacha20-poly1305)]
//         [--no-relay (straight to the other end only)] [--relay] [--turn] [--tcp] (that way only)
//   view: [--quiet (neither picture nor sound: only for what goes beside them)] [--tcp] [--no-acks (frames not confirmed)] [--access PASSWORD (the room's entry password)]
//         [--verify-pattern [--bars] (every picture exactly the host's fixture)]
//         [--verify-card RUN (every picture exactly the card it says it is; missing, repeated ones counted)]
//         [--decode (with it: H.265 too, by this computer's own decoder – how close each picture came)]
//         [--clicks N (with --verify-card, in a room this device controls: from a click to the picture showing it)]
//         [--opus (plays Opus: lists "hevc-opus-v1")] [--verify-tone (FLAC: bit for bit; Opus: SNR ≥ 15 dB)]
//         [--play RATE (through the apps' own buffer to a pretended output of that rate: how loud the two tones are there)]
//         [--drop-opus N (every Nth Opus packet lost on its way: the copy / concealment)]
//   ss-cli ws-bench --url ws://127.0.0.1:8095 [--count 240]   (round trips through an echo server; SS_NAGLE=1:
//                                                             with Nagle's algorithm on, as a control)
//   ss-cli ws-echo --port 8195 [--slow-acks]                   (that echo server, acknowledging late on Windows)
//
// Prints the engine's events as JSON lines; "host" prints "CODE <code>" and "TOKEN <token>" once the room is open,
// "view" ends with "RESULT {…}" (frames, keyframes, bytes, latency, the longest time without a frame
// and the time since the last one); chat messages as "CHAT {…}".
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "audio_ring.h"
#include "clock.h"
#include "engine.h"
#include "exchange.h"
#include "file_hash.h"
#include "key_gate.h"
#include "paper.h"
#include "flac_sender.h"
#include "opus_audio.h"
#include "card_codec.h"
#include "tone.h"
#include "pixel_lossless.h"
#include "crypto.h"

static const double kPi = 3.14159265358979323846;
#include "ws_bench.h"
#ifdef __APPLE__
#include <sys/event.h>
#endif
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

using namespace ss;

static std::string arg(int argc, char** argv, const char* name, const char* fallback = "") {
  for (int i = 1; i + 1 < argc; i++) if (std::strcmp(argv[i], name) == 0) return argv[i + 1];
  return fallback;
}

static bool flag(int argc, char** argv, const char* name) {
  for (int i = 1; i < argc; i++) if (std::strcmp(argv[i], name) == 0) return true;
  return false;
}

/** Waits this long and no longer. macOS wakes a program started from an app nobody looks at up to 100 ms late – the app
 *  itself asks it not to (native/mac/at_work.h), and this kind of timer is never put off. */
static void sleepExactly(double ms) {
#ifdef __APPLE__
  thread_local const int queue = kqueue();
  struct kevent timer, fired;
  EV_SET(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_CRITICAL | NOTE_USECONDS, int64_t(ms * 1000), nullptr);
  if (queue >= 0 && kevent(queue, &timer, 1, &fired, 1, nullptr) == 1) return;
#endif
  std::this_thread::sleep_for(std::chrono::microseconds(long(ms * 1000)));
}

/** Which way and which cipher, when a test or a measurement wants one in particular. */
static void routeArgs(int argc, char** argv, EngineConfig& cfg) {
  cfg.forceRelay = flag(argc, argv, "--relay");
  cfg.forceTurn = flag(argc, argv, "--turn");
  cfg.forceTcp = flag(argc, argv, "--tcp");
  cfg.directOnly = flag(argc, argv, "--no-relay");
  cfg.onlyAead = arg(argc, argv, "--aead");
}

// A reproducible full-range BGRA raster. Keep generation independent of the codec.
static Bytes pattern(unsigned w, unsigned h) {
  Bytes raster(size_t(w) * h * 4);
  uint32_t state = 0x112233;
  for (auto& sample : raster) {
    state = state * 1664525u + 1013904223u;
    sample = uint8_t(state >> 24);
  }
  for (size_t i = 3; i < raster.size(); i += 4) raster[i] = 255;
  return raster;
}

// Six full-height colour bars (BGRA) – red, green, yellow, blue, magenta, cyan – what the apps' own UI
// tests look for on the screen (the noise fixture has no colour to find).
static Bytes bars(unsigned w, unsigned h) {
  static const uint8_t kBgr[6][3] = {{0, 0, 255}, {0, 255, 0}, {0, 255, 255}, {255, 0, 0}, {255, 0, 255}, {255, 255, 0}};
  Bytes raster(size_t(w) * h * 4);
  for (unsigned y = 0; y < h; y++)
    for (unsigned x = 0; x < w; x++) {
      uint8_t* p = &raster[(size_t(y) * w + x) * 4];
      const uint8_t* c = kBgr[size_t(x) * 6 / w];
      p[0] = c[0];
      p[1] = c[1];
      p[2] = c[2];
      p[3] = 255;
    }
  return raster;
}

// A BT.2020 PQ ramp with exact packed 10-bit components and full alpha.
static tiles::Format pq8k() {
  tiles::Format f;
  f.width = 7680; f.height = 4320; f.layout = tiles::Layout::RGB10A2;
  f.primaries = tiles::Primaries::BT2020; f.transfer = tiles::Transfer::PQ;
  f.alpha = tiles::Alpha::Opaque;
  return f;
}

static uint32_t ramp(unsigned x, unsigned y) {
  return 0xc0000000u | (x & 1023u) | ((y & 1023u) << 10) | (((x ^ y) & 1023u) << 20);
}

static bool checkRamp(Bytes& surface, bool initialize) {
  const auto f = pq8k();
  for (unsigned y = 0; y < f.height; ++y) {
    for (unsigned x = 0; x < f.width; ++x) {
      auto* p = surface.data() + (size_t(y) * f.width + x) * 4;
      const uint32_t v = ramp(x, y);
      for (unsigned b = 0; b < 4; ++b) {
        const auto component = uint8_t(v >> (8 * b));
        if (initialize) p[b] = component;
        else if (p[b] != component) return false;
      }
    }
  }
  return true;
}

static float toneSample(long long sample, int channel) {
  const double frequency = channel ? 660 : 440;
  const double gain = channel ? 0.3 : 0.5;
  const double phase = (sample % 48000) * 2 * kPi * frequency / 48000;
  const auto v = float(std::round(gain * std::sin(phase) * 8388608) / 8388608);
  return v == 0 ? 0.0f : v;
}

/** Access units of an H.265 Annex B stream, split at the access unit delimiters (NAL type 35). */
static std::vector<Bytes> splitAccessUnits(const Bytes& data) {
  std::vector<size_t> starts;
  for (size_t i = 0; i + 4 < data.size(); i++) {
    if (data[i] || data[i + 1]) continue;
    const size_t sc = data[i + 2] == 1 ? 3 : !data[i + 2] && data[i + 3] == 1 ? 4 : 0;
    if (!sc || i + sc >= data.size() || ((data[i + sc] >> 1) & 0x3F) != 35) continue;
    starts.push_back(i);
    i += sc;
  }
  std::vector<Bytes> out;
  for (size_t k = 0; k < starts.size(); k++)
    out.emplace_back(data.begin() + long(starts[k]), data.begin() + long(k + 1 < starts.size() ? starts[k + 1] : data.size()));
  return out;
}

static std::vector<Bytes> readAccessUnits(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  Bytes data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  return splitAccessUnits(data);
}

static std::mutex printMu;
static void line(const std::string& s) {
  std::lock_guard<std::mutex> l(printMu);
  std::printf("%s\n", s.c_str());
  std::fflush(stdout);
}

static std::shared_ptr<Paper> paper; // --clip
static std::mutex engineMu;
static Engine* engineNow = nullptr; // (for what is pressed on the standard input)

static Json described(const clip::Content& c) {
  Json j = clip::about(c);
  for (const auto& f : {std::make_pair("text", &c.text), std::make_pair("html", &c.html), std::make_pair("rtf", &c.rtf)})
    if (!f.second->empty()) j.set(f.first, *f.second);
  if (c.hidden) j.set("hidden", true);
  if (c.sign) j.set("sign", true);
  if (!c.picture.empty()) {
    FileHash h;
    h.update(c.picture.data(), c.picture.size());
    j.set("sha", FileHash::hex(h.digest()));
  }
  return j;
}

/** … of --clip's lines (see above); false: it is something else. */
static bool clipLine(const Json& j) {
  if (!paper) return false;
  if (j.has("board")) {
    const Json& b = j["board"];
    clip::Content c;
    c.text = b["text"].str(""), c.html = b["html"].str(""), c.hidden = b["hidden"].b(false);
    if (b["picture"].isNumber()) c.picture = madeUpPng(size_t(b["picture"].num()), 1920, 1080, uint32_t(b["salt"].num(1)));
    for (const Json& f : b["files"].items()) c.files.push_back(f.str(""));
    line("COPIED " + described(c).dump());
    paper->copy(std::move(c));
    return true;
  }
  if (j.has("front")) return paper->open(j["front"].str("")), true;
  if (j.has("asks")) return paper->asks = j["asks"].b(), true;
  std::lock_guard<std::mutex> lock(engineMu);
  if (!engineNow) return j.has("keys") || j.has("drive") || j.has("paste");
  if (j.has("drive")) return engineNow->setDriving(j["drive"].b()), true;
  if (j.has("paste")) return engineNow->paste(j["paste"].str("") == "plain"), true;
  if (!j.has("keys")) return false;
  std::istringstream in(j["keys"].str(""));
  for (std::string one; in >> one;) {
    input::Event e;
    e.type = input::kKey, e.a = std::atoi(one.c_str() + 1), e.b = one[0] == '+';
    engineNow->sendInput(&e, 1);
  }
  return true;
}

/** --machine and --nets: a computer that is not this one. */
struct MadeUp {
  std::mutex m;
  Json facts;
  std::string refuses;
  bool ending = false;
  int restarts = 0; // (--restarts)
};
static power::Setup powerArg(int argc, char** argv, const std::shared_ptr<MadeUp>& pc) {
  power::Setup s;
  std::vector<wake::Net> nets;
  std::istringstream list(arg(argc, argv, "--nets"));
  for (std::string one; std::getline(list, one, ',');) nets.push_back({one.substr(0, one.find('/')), std::atoi(one.substr(one.find('/') + 1).c_str())});
  s.nets = [nets] { return nets; };
  s.send = [](const wake::Net& net, const uint8_t mac[6]) {
    char b[40];
    std::snprintf(b, sizeof b, " %02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    line("WAKE " + net.name() + b);
    return true;
  };
  if (!pc) return s;
  const double started = double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  s.machine.started = [started] { return started; };
  s.machine.facts = [pc] {
    line("LOOKED");
    std::lock_guard<std::mutex> lock(pc->m);
    return pc->facts;
  };
  s.machine.restart = [pc](bool firmware) -> std::string {
    std::lock_guard<std::mutex> lock(pc->m);
    if (!pc->refuses.empty()) return pc->refuses;
    pc->ending = true;
    line(firmware ? "RESTART firmware" : "RESTART windows");
    if (pc->restarts > 0)
      std::thread([after = pc->restarts] {
        std::this_thread::sleep_for(std::chrono::milliseconds(after));
        line("DOWN");
        std::_Exit(75);
      }).detach();
    return "";
  };
  s.machine.ending = [pc] {
    std::lock_guard<std::mutex> lock(pc->m);
    return pc->ending;
  };
  s.machine.cancel = [] { line("CANCEL"); };
  return s;
}

/** A run is over before its time, cleanly – its results are still told: a host's by Ctrl+C / SIGTERM, with --files either's
 *  by {"end": true}. */
static volatile std::sig_atomic_t gStop = 0;
static void onStopSignal(int) { gStop = 1; }

/** --files NOTES (see above). */
static std::shared_ptr<Exchange> exchangeArg(int argc, char** argv) {
  if (!flag(argc, argv, "--files")) return nullptr;
  files::Setup s;
  s.notes = arg(argc, argv, "--files");
  s.os = arg(argc, argv, "--os", "linux");
  s.name = arg(argc, argv, "--device-name", "ss-cli");
  if (const int most = std::atoi(arg(argc, argv, "--disk-mbps", "0").c_str())) s.writing = [most](size_t n) { sleepExactly(double(n) / most / 1000); };
  clip::Setup clipboard;
  if (flag(argc, argv, "--clip")) {
    static Loop desk; // (its app's main thread)
    desk.start(false);
    paper = std::make_shared<Paper>();
    paper->wrote = [](const clip::Content& c) { line("BOARD " + described(c).dump()); };
    clipboard.board = paper;
    clipboard.onBoard = [](std::function<void()> fn) { desk.post(std::move(fn)); };
  }
  std::shared_ptr<MadeUp> pc;
  if (flag(argc, argv, "--machine")) {
    std::ifstream in(arg(argc, argv, "--machine"), std::ios::binary);
    pc = std::make_shared<MadeUp>();
    pc->facts = Json::parse(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    pc->restarts = std::atoi(arg(argc, argv, "--restarts", "0").c_str());
  }
  auto exchange = std::make_shared<Exchange>(s, [](const Json& e) {
    const std::string type = e["type"].str("");
    line((type == "clip" ? "CLIP " : type == "power" ? "POWER " : "FILES ") + e.dump());
  }, clipboard, powerArg(argc, argv, pc));
  std::thread([to = std::weak_ptr<Exchange>(exchange), pc] {
    std::string rest;
    char b[4096];
#ifdef _WIN32
    for (int n; (n = _read(0, b, sizeof b)) > 0;) {
#else
    for (ssize_t n; (n = read(0, b, sizeof b)) > 0;) {
#endif
      rest.append(b, size_t(n));
      for (size_t at; (at = rest.find('\n')) != std::string::npos; rest.erase(0, at + 1)) {
        const Json j = Json::parse(rest.substr(0, at));
        const auto x = to.lock();
        if (!x) return;
        if (j.has("end")) gStop = 1;
        if (j.has("end") || clipLine(j)) continue;
        if (pc && j.has("machine")) {
          std::lock_guard<std::mutex> lock(pc->m);
          const Json& now = j["machine"];
          if (now.has("refuses")) pc->refuses = now["refuses"].str("");
          if (now.has("ending")) pc->ending = now["ending"].b(false);
          if (now.has("facts")) pc->facts = now["facts"];
        }
        else if (j.has("locked")) x->locked(j["locked"].b());
        else if (j.has("policy")) x->policy(j["policy"]);
        else if (j.has("stop")) x->stop(j["stop"].str(""));
        else if (j.isObject()) x->ask(j);
      }
    }
  }).detach();
  return exchange;
}

/** The chat options (both modes): prints what is said, says --chat once in the room, answers others
 *  with --chat-reply. Returns true for the chat's events (printed here). */
struct Chat {
  std::string say, reply;
  bool said = false;
  Engine* engine = nullptr;
  Chat(int argc, char** argv) : say(arg(argc, argv, "--chat")), reply(arg(argc, argv, "--chat-reply")) {}
  bool on(const Json& e) {
    const std::string& type = e["type"].str();
    if (type == "name" && !say.empty() && !said && engine) {
      said = true;
      engine->sendChat(say);
    }
    if (type == "chat" && !reply.empty() && !e["mine"].b(false) && engine) {
      std::string text = reply;
      size_t at = text.find("{name}");
      if (at != std::string::npos) text.replace(at, 6, e["name"].str());
      engine->sendChat(text);
    }
    if (type.compare(0, 4, "chat") != 0) return false;
    line("CHAT " + e.dump());
    return true;
  }
};


/* ---- remote control and device keys (control sessions) */

static SessionType kindArg(int argc, char** argv) {
  const std::string k = arg(argc, argv, "--kind", "screen");
  if (k == "local-gaming") return SessionType::LocalGaming;
  return k == "remote" ? SessionType::RemoteDesktop : k == "gaming" ? SessionType::EsportGaming : k == "cinema" ? SessionType::Cinema : SessionType::ScreenShare;
}

/** --device-key FILE: this run's device key (made and kept there the first time). */
static std::optional<DeviceIdentity> deviceArg(int argc, char** argv) {
  const std::string path = arg(argc, argv, "--device-key");
  if (path.empty()) return std::nullopt;
  uint8_t secret[32];
  std::ifstream in(path, std::ios::binary);
  if (!(in && in.read(reinterpret_cast<char*>(secret), 32) && in.gcount() == 32)) {
    X25519 k = X25519::generate();
    std::memcpy(secret, k.secret.data(), 32);
    std::ofstream o(path, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(secret), 32);
  }
  DeviceIdentity d;
  d.key = X25519::fromSecret(secret);
  d.name = arg(argc, argv, "--device-name", "ss-cli");
  line("DEVICE " + base64Encode(d.key.pub.data(), 32));
  return d;
}

/** The account: --account-token-file FILE (the token a sign-in kept there; none: no account), --computer
 *  NAME:OS (this run is that computer in the account's list – with --device-key). */
static std::string readToken(const std::string& path) {
  std::ifstream in(path);
  std::string t;
  std::getline(in, t);
  return t;
}
static void accountArgs(int argc, char** argv, EngineConfig& cfg) {
  const std::string tokenFile = arg(argc, argv, "--account-token-file");
  if (!tokenFile.empty()) cfg.accountToken = readToken(tokenFile);
  if (!arg(argc, argv, "--account-token").empty()) cfg.accountToken = arg(argc, argv, "--account-token");
  const std::string computer = arg(argc, argv, "--computer");
  const size_t colon = computer.rfind(':');
  if (colon != std::string::npos) {
    cfg.computerName = computer.substr(0, colon);
    cfg.computerOs = computer.substr(colon + 1);
  } else if (cfg.accountToken.empty()) {
    cfg.computerOs = arg(argc, argv, "--os"); // (what the one that controls it is told)
  }
}
/** An event as the log shows it: a sign-in's token is not written out. */
static std::string logged(Json e) {
  if (e["token"].isString() && (e["type"].str() == "account")) e.set("token", "<kept>");
  return e.dump();
}

/** --trust-file FILE: the paired devices' keys, one per line ("pub name"). */
struct Trusted {
  std::string path;
  std::mutex mu;
  std::vector<std::pair<std::string, std::string>> list;
  void load() {
    std::ifstream in(path);
    std::string l;
    while (std::getline(in, l)) {
      size_t sp = l.find(' ');
      if (sp != std::string::npos) list.emplace_back(l.substr(0, sp), l.substr(sp + 1));
    }
  }
  std::optional<std::string> find(const std::string& pub) {
    std::lock_guard<std::mutex> g(mu);
    for (auto& [p, n] : list) if (p == pub) return n;
    return std::nullopt;
  }
  void clear() {
    std::lock_guard<std::mutex> g(mu);
    list.clear();
  }
  void add(const std::string& pub, const std::string& name) {
    std::lock_guard<std::mutex> g(mu);
    list.emplace_back(pub, name);
    if (!path.empty()) std::ofstream(path, std::ios::app) << pub << ' ' << name << '\n';
  }
};

/** What the sharer applied (only the controlling, paired device's input). */
struct Applied {
  std::mutex mu;
  long events = 0, dx = 0, dy = 0, keyDown = 0, keyUp = 0, buttonDown = 0, buttonUp = 0, wheel = 0, abs = 0, pads = 0, repeats = 0;
  std::string text; // (what was typed as text, in all)
  input::Pad pad; // (controller 0 as it is now)
  std::vector<int> held = std::vector<int>(256, 0);
  void on(const input::Event& e) {
    std::lock_guard<std::mutex> g(mu);
    if (e.repeat) { ++repeats; return; } // (a held key's repeated press: this side makes it)
    ++events;
    if (e.type == input::kText) text += e.text;
    if (e.type == input::kMoveRel) { dx += e.a; dy += e.b; }
    if (e.type == input::kMoveAbs) ++abs;
    if (e.type == input::kWheel) wheel += e.a;
    if (e.type == input::kKey) { (e.b ? keyDown : keyUp)++; held[size_t(e.a)] = e.b; }
    if (e.type == input::kButton) (e.b ? buttonDown : buttonUp)++;
    if (e.type == input::kPad) { ++pads; if (e.a == 0) pad = e.pad; }
  }
  Json json() {
    std::lock_guard<std::mutex> g(mu);
    int still = 0;
    for (int h : held) still += h;
    Json j = Json::object();
    j.set("events", double(events)).set("dx", double(dx)).set("dy", double(dy)).set("keyDown", double(keyDown)).set("keyUp", double(keyUp))
        .set("buttonDown", double(buttonDown)).set("buttonUp", double(buttonUp)).set("wheel", double(wheel)).set("abs", double(abs)).set("keysHeld", double(still))
        .set("pads", double(pads)).set("padLx", double(pad.lx)).set("padNeutral", pad.neutral());
    if (repeats) j.set("repeats", double(repeats));
    if (!text.empty()) j.set("text", text);
    return j;
  }
};

static int host(int argc, char** argv) {
  const std::string hevcFile = arg(argc, argv, "--hevc");
  const std::string cardRun = arg(argc, argv, "--card");
  const bool encode = !cardRun.empty() && flag(argc, argv, "--encode");
  const bool losslessSource = flag(argc, argv, "--pattern") || flag(argc, argv, "--8k-pq") || (!cardRun.empty() && !encode);
  if (hevcFile.empty() && !losslessSource && !encode) {
    line("host requires --hevc FILE (H.265) or --pattern (lossless SLP1)");
    return 2;
  }
  std::vector<Bytes> units;
  if (!hevcFile.empty()) {
    units = readAccessUnits(hevcFile);
    if (units.empty()) {
      line("no access units in --hevc");
      return 2;
    }
  }
  const double switchAt = std::stod(arg(argc, argv, "--switch-at", "0"));
  if (switchAt > 0 && (hevcFile.empty() || !losslessSource)) {
    line("--switch-at needs both --hevc FILE and --pattern");
    return 2;
  }
  const int fps = std::stoi(arg(argc, argv, "--fps", "60"));
  const double seconds = std::stod(arg(argc, argv, "--seconds", "30"));
  const double kbpsMax = std::stod(arg(argc, argv, "--kbps", "0"));
  if (fps < 1 || fps > 240 || !std::isfinite(kbpsMax) || kbpsMax < 0 || kbpsMax > 5000000) return 2; // (up to 5 Gbit/s)
  const bool tiled = flag(argc, argv, "--8k-pq");
  const bool colourBars = !tiled && flag(argc, argv, "--bars");
  unsigned cardW = 1280, cardH = 720;
  if (const std::string size = arg(argc, argv, "--size"); !size.empty() && (std::sscanf(size.c_str(), "%ux%u", &cardW, &cardH) != 2 || cardW < 640 || cardH < 360 || cardW > 4096 || cardH > 4096 || cardW % 2 || cardH % 2)) {
    line("--size WxH: even, from 640x360 to 4096x4096");
    return 2;
  }
  const bool large = colourBars || !cardRun.empty();
  const unsigned width = tiled ? pq8k().width : !cardRun.empty() ? cardW : large ? 1280 : 64;
  const unsigned height = tiled ? pq8k().height : !cardRun.empty() ? cardH : large ? 720 : kbpsMax ? std::max(1u, unsigned(kbpsMax * 1000 / (8 * fps * width * 4))) : 16;
  Bytes raster, frame;
  if (tiled) {
    raster.resize(size_t(width) * height * 4);
    checkRamp(raster, true);
  } else if (cardRun.empty()) {
    raster = colourBars ? bars(width, height) : pattern(width, height);
    frame = pixel::encode(raster.data(), width, height, size_t(width) * 4);
  }
  std::unique_ptr<card::Painter> painter;
  if (!cardRun.empty()) painter = std::make_unique<card::Painter>(int(width), int(height), cardRun);
  std::atomic<int> shownWidth{int(width)}, shownHeight{int(height)}; // (the card's, of the screen that is shared now)
  std::atomic<bool> turned{false};
  std::atomic<unsigned> clicks{0};
  std::atomic<bool> streaming{false}, key{true};
  std::atomic<int> keyframes{0};
  std::atomic<double> asked{kbpsMax}; // (H.265: the bitrate the engine asks for, kbit/s)
  double natural = 0;                 // (H.265: the file's own bytes a frame)
  for (const Bytes& u : units) natural += double(u.size()) / double(units.size());
  bool lossless = hevcFile.empty() && !encode;
  std::unique_ptr<card::Sharer> sharer; // (after the engine: gone before it)
  card::Sharer* pipeline = nullptr;
  EngineConfig cfg;
  cfg.server = arg(argc, argv, "--server", "http://127.0.0.1:8090");
  if (tiled) cfg.tileFormat = pq8k();
  cfg.losslessVideo = lossless;
  cfg.encoderName = !lossless ? "ss-cli H.265" : tiled ? "SLP2 RGB10A2" : "SLP1 BGRA8";
  cfg.preferChaCha = flag(argc, argv, "--chacha"); // (ChaCha20-Poly1305 first, as a browser)
  cfg.noPassages = flag(argc, argv, "--no-passages");
  routeArgs(argc, argv, cfg);
  Chat chat(argc, argv);
  cfg.sessionType = kindArg(argc, argv);
  cfg.audioCodec = arg(argc, argv, "--audio", "auto"); // (auto: Opus in gaming sessions, to the viewers that play it)
  cfg.device = deviceArg(argc, argv);
  accountArgs(argc, argv, cfg);
  Trusted trusted;
  trusted.path = arg(argc, argv, "--trust-file");
  trusted.load();
  cfg.pairedDevice = [&trusted](const std::string& pub) { return trusted.find(pub); };
  // --ask-control yes,no,-: the owner is asked before each control, and answers so (-: does not)
  std::deque<std::string> controlAnswers;
  for (std::istringstream in(arg(argc, argv, "--ask-control")); in.good();) {
    controlAnswers.emplace_back();
    std::getline(in, controlAnswers.back(), ',');
  }
  cfg.unattendedControl = arg(argc, argv, "--ask-control").empty();
  cfg.exchange = exchangeArg(argc, argv);
  // --own-devices: the account's approved devices come in without pairing (--own-off-at S: until then); --unpair-at S: the
  // pairings are taken back; --own-grace-ms: how long the server's last word counts; --watch-only: nobody controls
  // (--watch-only-at S: from then on); --no-view: its owner does not let it be seen (--view-off-at S, --view-on-at S)
  cfg.ownDevices = flag(argc, argv, "--own-devices");
  cfg.ownGraceMs = std::stod(arg(argc, argv, "--own-grace-ms", "600000"));
  cfg.quietMs = std::stod(arg(argc, argv, "--quiet-ms", "15000"));
  cfg.controlAllowed = !flag(argc, argv, "--watch-only");
  cfg.viewingAllowed = !flag(argc, argv, "--no-view");
  cfg.alwaysOn = flag(argc, argv, "--always-on");
  const bool approvePairing = flag(argc, argv, "--approve-pairing");
  const double pairDelay = std::stod(arg(argc, argv, "--pair-answer-delay-ms", "0"));
  std::mutex pairMu;
  std::deque<std::pair<double, std::string>> pairAnswers;
  Applied applied;
  Engine* hostEngine = nullptr;
  const bool logViewers = flag(argc, argv, "--log-viewers"); // (the viewers' list as it changes: their lines)
  // temporary invitations: --invite TTL:USES:VIEWERS[:PASSWORD|#[:short]] once the room is there (TTL 0: until the
  // session ends; #: a numeric access code; short: with a code of its own, too), --revoke-after S,
  // --invite-only-after S (seconds from the start)
  const std::string inviteSpec = arg(argc, argv, "--invite");
  const double revokeAfter = std::stod(arg(argc, argv, "--revoke-after", "0"));
  const double inviteOnlyAfter = std::stod(arg(argc, argv, "--invite-only-after", "0"));
  std::mutex inviteMu;
  std::string inviteId;
  bool invited = false;
  EngineCallbacks cb;
  cb.event = [&chat, logViewers, &hostEngine, approvePairing, pairDelay, &pairMu, &pairAnswers, &controlAnswers,
              &trusted, &inviteSpec, &invited, &inviteMu, &inviteId](const Json& e) {
    if (e["type"].str() == "control-request" && hostEngine && !controlAnswers.empty()) {
      const std::string answer = controlAnswers.front();
      controlAnswers.pop_front();
      if (answer != "-") hostEngine->allowControl(e["id"].str(), answer == "yes", e["prompt"].str());
    }
    if (e["type"].str() == "hosted") {
      line("CODE " + e["code"].str());
      line("TOKEN " + e["token"].str());
      const std::string& link = e["link"].str();
      line("ROOM " + link.substr(link.find('#') + 1)); // (code.key: what a viewer with the link joins)
      if (!inviteSpec.empty() && !invited && hostEngine) {
        invited = true;
        std::vector<std::string> f;
        for (size_t at = 0;;) {
          size_t c = inviteSpec.find(':', at);
          f.push_back(inviteSpec.substr(at, c == std::string::npos ? std::string::npos : c - at));
          if (c == std::string::npos) break;
          at = c + 1;
        }
        // (TTL 0: until the sharer ends the session; PASSWORD "#": a numeric access code the server draws)
        const bool numeric = f.size() > 3 && f[3] == "#";
        hostEngine->createInvite(std::atoi(f[0].c_str()), f.size() > 1 ? std::atoi(f[1].c_str()) : 1,
                                 f.size() > 2 ? std::atoi(f[2].c_str()) : 1, f.size() > 3 && !numeric ? f[3] : "", "", numeric,
                                 f.size() > 4 && f[4] == "short");
      }
    }
    if (e["type"].str() == "invite") {
      const std::string& link = e["link"].str();
      std::lock_guard<std::mutex> l(inviteMu);
      if (inviteId.empty()) inviteId = e["id"].str();
      // (code.key~token: the guest's link; then its id, and its numeric access code if it has one)
      line("INVITE " + link.substr(link.find('#') + 1) + " " + e["id"].str() + (e["code"].isString() ? " " + e["code"].str() : ""));
      if (e["pass"].isString()) line("PASS " + e["pass"].str()); // (the invitation's own code)
    }
    if (e["type"].str() == "pair-request" && hostEngine) {
      if (pairDelay > 0) {
        std::lock_guard<std::mutex> l(pairMu);
        pairAnswers.emplace_back(nowMs() + pairDelay, e["id"].str());
      } else hostEngine->approvePairing(e["id"].str(), approvePairing);
    }
    if (e["type"].str() == "paired") trusted.add(e["pub"].str(), e["name"].str());
    if (!chat.on(e) && (e["type"].str() != "viewers" || logViewers)) line("EVENT " + logged(e));
  };
  // --no-input: a sharer that cannot apply input: control is refused ("unsupported")
  double pointerX = 0, pointerY = 0; // (the engine's thread)
  // --log-input: every event as it is applied, a line each
  const bool logInput = flag(argc, argv, "--log-input");
  if (!flag(argc, argv, "--no-input")) cb.input = [&](const input::Event& e) {
    applied.on(e);
    if (paper && e.type == input::kKey && e.b && !e.repeat && (e.a == input::kKeyV || e.a == input::kKeyInsert)) line("PASTED " + described(paper->there()).dump());
    if (logInput) {
      Json j = Json::object();
      switch (e.type) {
        case input::kMoveRel: j.set("by", Json::array().push(e.a).push(e.b)); break;
        case input::kMoveAbs: j.set("to", Json::array().push(e.a / 65535.0).push(e.b / 65535.0)); break;
        case input::kButton: j.set("button", e.a).set("down", e.b != 0); break;
        case input::kWheel: j.set("wheel", Json::array().push(e.a).push(e.b)); break;
        case input::kKey: j.set("key", e.a).set("down", e.b != 0); if (e.repeat) j.set("repeat", true); break;
        case input::kText: j.set("text", e.text); break;
        case input::kPad: j.set("pad", e.a); break;
        case input::kState: break;
      }
      line("IN " + j.set("t", std::round(nowMs() * 10) / 10).dump());
    }
    if (e.type == input::kMoveAbs) { pointerX = e.a / 65535.0; pointerY = e.b / 65535.0; }
    if (painter && e.type == input::kButton && e.a == input::kLeft && e.b && card::onTarget(pointerX, pointerY, shownWidth, shownHeight)) ++clicks;
  };
  if (const std::string why = arg(argc, argv, "--input-blocked"); !why.empty()) cb.inputBlocked = [why] { return why; };
  // --pads N: this computer presents N virtual game controllers (the test counts what would be pressed on them)
  if (const int pads = std::atoi(arg(argc, argv, "--pads", "0").c_str()); pads > 0) cb.inputPads = [pads] { return pads; };
  // --no-text: an older app, which only presses keys; --key-repeat DELAY:EVERY (ms): a held key repeats here
  cfg.textInput = !flag(argc, argv, "--no-text");
  if (const std::string every = arg(argc, argv, "--key-repeat"); every.find(':') != std::string::npos) {
    const std::pair<double, double> own{std::atof(every.c_str()), std::atof(every.c_str() + every.find(':') + 1)};
    cb.keyRepeat = [own] { return own; };
  }
  // --double-click MS: within how much two clicks are a double click here (the viewer is told)
  if (const int ms = std::atoi(arg(argc, argv, "--double-click", "0").c_str()); ms > 0) cb.doubleClick = [ms] { return ms; };
  // --screens N: this computer has N, every second one standing on its side; the controlling viewer changes which one is
  // shared (a lossless --card: its picture turns too)
  const int screens = std::atoi(arg(argc, argv, "--screens", "1").c_str());
  if (screens > 1) cb.screen = [&, screens](int n) {
    line("SCREEN " + std::to_string(n));
    if (!cardRun.empty() && !encode && n % 2 != (shownWidth != int(width))) turned = true;
    if (hostEngine) hostEngine->setScreens(screens, n);
  };
  cb.streaming = [&](bool on) {
    streaming = on;
    if (pipeline) pipeline->setStreaming(on);
    line(std::string("STREAMING ") + (on ? "on" : "off"));
  };
  cb.keyframe = [&] { key = true; keyframes++; if (pipeline) pipeline->keyframe(); };
  cb.bitrate = [&](double bps) {
    line("BITRATE " + std::to_string(int(bps)));
    asked = bps / 1000;
    if (pipeline) pipeline->setBitrate(bps);
  };
  Engine engine(cfg, cb);
  if (encode) {
    std::string why;
    sharer = card::openSharer(engine, int(width), int(height), fps, why);
    if (!sharer) {
      line("--encode: " + why);
      return 3;
    }
    pipeline = sharer.get();
  }
  struct Gone { std::unique_ptr<card::Sharer>& s; ~Gone() { s.reset(); } } gone{sharer};
  hostEngine = &engine;
  if (screens > 1) engine.setScreens(screens, 0);
  chat.engine = &engine;
  engine.setName(arg(argc, argv, "--name"));
  if (kbpsMax > 0) engine.setTargetKbps(kbpsMax);
  if (!arg(argc, argv, "--needs").empty()) engine.setNeeds(arg(argc, argv, "--needs"));
  if (!arg(argc, argv, "--allow-pairing").empty()) engine.allowPairing(std::stod(arg(argc, argv, "--allow-pairing")));
  std::string resume = arg(argc, argv, "--resume");
  size_t colon = resume.find(':');
  if (flag(argc, argv, "--permanent") || !arg(argc, argv, "--access").empty()) engine.setRoomOptions(flag(argc, argv, "--permanent"), arg(argc, argv, "--access"));
  engine.host(arg(argc, argv, "--password"), colon == std::string::npos ? "" : resume.substr(0, colon), colon == std::string::npos ? "" : resume.substr(colon + 1));
  // the sound: a tone, lossless (FLAC, 2.5 ms packets with the one before again – as the apps send)
  std::atomic<bool> toneOn{flag(argc, argv, "--tone")};
  std::thread tone;
  if (toneOn) {
    tone = std::thread([&] {
      FlacSender flac(2);
      OpusSender opus(2, 120, std::atoi(arg(argc, argv, "--opus-kbps", "256").c_str()));
      bool flacOn = false, opusOn = false;
      double at = nowMs();
      const double from = flag(argc, argv, "--clock-1970") ? std::floor(at / 1000) * 1e6 : 0; // (whole seconds: whole tones)
      long long sample = 0;
      std::vector<float> pcm(240);
      while (toneOn) {
        at += 2.5;
        double wait = at - nowMs();
        if (wait > 0) sleepExactly(wait);
        const double ts = from + double(sample) * 1e6 / 48000;
        for (int i = 0; i < 120; i++, sample++) {
          pcm[size_t(i) * 2] = toneSample(sample, 0);
          pcm[size_t(i) * 2 + 1] = toneSample(sample, 1);
        }
        // what the viewers take: FLAC and/or Opus (each started afresh when it was not being sent)
        const int want = streaming ? engine.audioWanted() : 0;
        if ((want & kAudioFlac) && !flacOn) flac = FlacSender(2);
        if ((want & kAudioOpus) && !opusOn) opus.reset();
        flacOn = want & kAudioFlac;
        opusOn = want & kAudioOpus;
        if (flacOn) flac.send(pcm.data(), 120, [&](int pair, const uint8_t* d, size_t n) { engine.sendAudio(pair, 2, d, n, ts); });
        if (opusOn) opus.send(pcm.data(), 120, ts, [&](const uint8_t* d, size_t n, double t) { engine.sendOpus(d, n, t); });
      }
    });
  }
  double start = nowMs(), next = start;
  size_t n = 0, u = 0, hevcSent = 0;
  double lastViewers = 0;
  bool revoked = false, inviteOnly = false;
  // --lock-at S / --unlock-at S: the screen locked (as the always-available host does on the system's lock)
  const double lockAt = std::stod(arg(argc, argv, "--lock-at", "0")), unlockAt = std::stod(arg(argc, argv, "--unlock-at", "0"));
  bool locked = false, unlocked = false;
  const double ownOffAt = std::stod(arg(argc, argv, "--own-off-at", "0")), watchOnlyAt = std::stod(arg(argc, argv, "--watch-only-at", "0"));
  const double unpairAt = std::stod(arg(argc, argv, "--unpair-at", "0"));
  bool ownOff = false, watchOnly = false, unpaired = false;
  const double viewOffAt = std::stod(arg(argc, argv, "--view-off-at", "0")), viewOnAt = std::stod(arg(argc, argv, "--view-on-at", "0"));
  bool viewOff = false, viewOn = false;
  const double pauseAt = std::stod(arg(argc, argv, "--pause-at", "0")), liveAt = std::stod(arg(argc, argv, "--live-at", "0"));
  const double dismissAt = std::stod(arg(argc, argv, "--dismiss-at", "0"));
  bool paused = false, live = false, dismissed = false;
  std::signal(SIGINT, onStopSignal);
  std::signal(SIGTERM, onStopSignal);
  std::vector<std::pair<double, sound::Source>> sounds; // --sound: when, what
  {
    std::stringstream list(arg(argc, argv, "--sound", toneOn ? "on" : ""));
    for (std::string one; std::getline(list, one, ',');) {
      const size_t eq = one.find('=');
      std::vector<std::string> part;
      std::stringstream words(eq == std::string::npos ? one : one.substr(eq + 1));
      for (std::string w; std::getline(words, w, ':');) part.push_back(w);
      if (part.empty()) continue;
      sound::Source s = sound::Source::of(sound::stateOf(part[0]));
      if (s.state == sound::Source::State::Failed && part.size() > 1) s.why = {part[1], part.size() > 2 ? part[2] : ""};
      s.elsewhere = s.state == sound::Source::State::Silent && part.size() > 1 && part[1] == "elsewhere";
      sounds.emplace_back(eq == std::string::npos ? 0 : std::stod(one.substr(0, eq)), s);
    }
  }
  size_t soundSaid = 0;
  while (nowMs() - start < seconds * 1000 && !gStop) {
    for (; soundSaid < sounds.size() && nowMs() - start >= sounds[soundSaid].first * 1000; ++soundSaid) {
      engine.setSound(sounds[soundSaid].second);
      line(std::string("SOUND ") + sound::nameOf(sounds[soundSaid].second.state));
    }
    if (pairDelay > 0) {
      std::lock_guard<std::mutex> l(pairMu);
      while (!pairAnswers.empty() && nowMs() >= pairAnswers.front().first) {
        engine.approvePairing(pairAnswers.front().second, approvePairing);
        pairAnswers.pop_front();
        line("PAIR-ANSWER");
      }
    }
    if (lockAt > 0 && !locked && nowMs() - start >= lockAt * 1000) {
      locked = true;
      engine.setControlLocked(true);
      line("LOCKED");
    }
    if (unlockAt > 0 && locked && !unlocked && nowMs() - start >= unlockAt * 1000) {
      unlocked = true;
      engine.setControlLocked(false);
      line("UNLOCKED");
    }
    if (ownOffAt > 0 && !ownOff && nowMs() - start >= ownOffAt * 1000) {
      ownOff = true;
      engine.setOwnDevices(false);
      line("OWN-OFF");
    }
    if (unpairAt > 0 && !unpaired && nowMs() - start >= unpairAt * 1000) {
      unpaired = true;
      trusted.clear();
      engine.pairedChanged();
      line("UNPAIRED");
    }
    if (watchOnlyAt > 0 && !watchOnly && nowMs() - start >= watchOnlyAt * 1000) {
      watchOnly = true;
      engine.setControlAllowed(false);
      line("WATCH-ONLY");
    }
    if (viewOffAt > 0 && !viewOff && nowMs() - start >= viewOffAt * 1000) {
      viewOff = true;
      engine.setViewingAllowed(false);
      line("VIEW-OFF");
    }
    if (viewOnAt > 0 && !viewOn && nowMs() - start >= viewOnAt * 1000) {
      viewOn = true;
      engine.setViewingAllowed(true);
      line("VIEW-ON");
    }
    if (pauseAt > 0 && !paused && nowMs() - start >= pauseAt * 1000) {
      paused = true;
      engine.setLive(false);
      line("PAUSED");
    }
    if (liveAt > 0 && !live && nowMs() - start >= liveAt * 1000) {
      live = true;
      engine.setLive(true);
      line("LIVE");
    }
    if (dismissAt > 0 && !dismissed && nowMs() - start >= dismissAt * 1000) {
      dismissed = true;
      engine.dismissViewers();
      line("DISMISS");
    }
    if (revokeAfter > 0 && !revoked && nowMs() - start >= revokeAfter * 1000) {
      std::lock_guard<std::mutex> l(inviteMu);
      if (!inviteId.empty()) {
        revoked = true;
        engine.revokeInvite(inviteId);
        line("REVOKED " + inviteId);
      }
    }
    if (inviteOnlyAfter > 0 && !inviteOnly && nowMs() - start >= inviteOnlyAfter * 1000) {
      inviteOnly = true;
      engine.setInviteOnly(true);
      line("INVITE-ONLY");
    }
    // the sharer switches the picture's format (its viewers are connected again in the new one)
    if (!lossless && switchAt > 0 && nowMs() - start >= switchAt * 1000) {
      lossless = true;
      engine.setLossless(true);
      line("FORMAT lossless");
    }
    // A tile is separately paced and recoverable. Keep the same frame identity
    // when sweeping the same still, so a later copy can fill a missing tile.
    // (H.265: a sleep that ended late is made up for, so that the pictures a second come out right – by one picture, not
    // more: several at once are not what a screen gives, and the engine's queue asks for a new start at the fifth)
    const double step = tiled && lossless ? 2.5 : 1000.0 / fps;
    next = std::max(next, nowMs() - (lossless ? 0 : step)) + step;
    double wait = next - nowMs();
    if (wait > 0) sleepExactly(wait);
    if (!streaming) continue;
    if (encode) {
      const double shown = nowMs();
      sharer->picture(painter->frame(uint32_t(hevcSent++), uint8_t(clicks)), shown);
      continue;
    }
    if (!lossless) {
      if (key.exchange(false)) u = 0; // (the stream again from its first access unit: VPS/SPS/PPS + IDR)
      const Bytes& au = units[u % units.size()];
      const bool isKey = u % units.size() == 0;
      const double want = kbpsMax > 0 ? std::min(kbpsMax, asked.load()) * 1000 / 8 / fps : 0;
      if (want > natural) {
        Bytes padded(au);
        padded.resize(au.size() + size_t(want - natural), 0); // (trailing_zero_8bits: the stream stays valid)
        engine.sendVideo(padded.data(), padded.size(), isKey, nowMs(), double(u) * 1e6 / fps);
      } else {
        engine.sendVideo(au.data(), au.size(), isKey, nowMs(), double(u) * 1e6 / fps);
      }
      u++;
      hevcSent++;
      if (nowMs() - lastViewers > 2000) {
        lastViewers = nowMs();
        engine.setEncoderStats(1.0, 1280, 720, fps);
      }
      continue;
    }
    if (tiled) {
      const auto index = uint32_t(n % tiles::count(*cfg.tileFormat));
      Bytes packet;
      if (tiles::encode(*cfg.tileFormat, 1, index, raster.data(), raster.size(), width * 4, packet))
        engine.sendLosslessVideo(std::move(packet), start, 0);
    } else if (painter) {
      if (turned.exchange(false)) {
        const int w = shownHeight, h = shownWidth;
        shownWidth = w;
        shownHeight = h;
        painter = std::make_unique<card::Painter>(w, h, cardRun);
      }
      const double painted = nowMs();
      const card::View v = painter->frame(uint32_t(n), uint8_t(clicks));
      engine.sendLosslessVideo(pixel::encode(v.data, unsigned(v.width), unsigned(v.height), v.stride), painted, double(n) * 1e6 / fps);
    } else engine.sendLosslessVideo(frame, nowMs(), double(n) * 1e6 / fps);
    n++;
    if (nowMs() - lastViewers > 2000) {
      lastViewers = nowMs();
      engine.setEncoderStats(0.0, width, height, fps);
    }
  }
  toneOn = false;
  if (tone.joinable()) tone.join();
  line("SENT " + std::to_string(n) + " hevc " + std::to_string(hevcSent) + " keyframe-requests " + std::to_string(keyframes.load()));
  line("INPUT " + applied.json().dump());
  if (sharer) line("ENCODER " + sharer->about().dump());
  hostEngine = nullptr;
  if (flag(argc, argv, "--keep")) engine.keepRoom();
  chat.engine = nullptr;
  return 0;
}

static int view(int argc, char** argv) {
  double seconds = std::stod(arg(argc, argv, "--seconds", "10"));
  std::string out = arg(argc, argv, "--out");
  std::mutex mu;
  uint64_t frames = 0, keys = 0, bytes = 0, audio = 0, lossless = 0, losslessBad = 0;
  // Opus (gaming sessions, --opus): frames decoded, bad packets, the tone's signal against the error
  OpusReceiver opusRx;
  const int dropOpus = std::atoi(arg(argc, argv, "--drop-opus", "0").c_str());
  uint64_t opusPackets = 0, opusBad = 0;
  double opusSignal = 0, opusError = 0;
  const bool verifyPattern = flag(argc, argv, "--verify-pattern");
  const bool verifyBars = flag(argc, argv, "--bars");
  const bool verifyTone = flag(argc, argv, "--verify-tone");
  // --play RATE: an output that asks for 10 ms at a time, as a computer's would (what it got: the first two channels)
  const int playRate = std::atoi(arg(argc, argv, "--play", "0").c_str());
  AudioRing ring;
  std::vector<float> played;
  const bool tiled = flag(argc, argv, "--8k-pq");
  const std::string verifyHevcFile = arg(argc, argv, "--verify-hevc");
  const std::vector<Bytes> hevcUnits = verifyHevcFile.empty() ? std::vector<Bytes>() : readAccessUnits(verifyHevcFile);
  if (!verifyHevcFile.empty() && hevcUnits.empty()) {
    line("no access units in --verify-hevc");
    return 2;
  }
  uint64_t hevcFrames = 0, hevcKeys = 0, hevcBad = 0;
  const std::string cardRun = arg(argc, argv, "--verify-card");
  std::unique_ptr<card::Painter> painter;
  card::Series cards(card::runOf(cardRun));
  std::unique_ptr<card::Clicker> clicker;
  std::unique_ptr<card::Player> player;     // (--decode: H.265 as the app plays it)
  std::vector<double> textDb, wholeDb, shownMs; // how close to the card a picture came; from painted to drawn
  double chartWorst = 0;
  uint64_t checkedAfter = 0;
  bool hevcFirstKey = false;
  Bytes surface;
  std::unique_ptr<tiles::Receiver> tiledReceiver;
  if (tiled) {
    const auto f = pq8k();
    surface.resize(size_t(f.width) * f.height * 4);
    tiledReceiver = std::make_unique<tiles::Receiver>(f, surface.data(), surface.size(), size_t(f.width) * 4);
  }
  uint64_t tilesReceived = 0;
  uint64_t pixelErrors = 0;
  uint64_t notOpaque = 0; // frames with a pixel whose alpha is not 255 (a browser would blend it)
  Json firstNotOpaque;    // the first of them: how many such pixels, where, which alpha (where they come from)
  Bytes expected;
  unsigned expectedWidth = 0, expectedHeight = 0;
  std::string firstHash;
  double skips = 0; // frames the transport could not complete (it went on from a keyframe)
  std::string aead;  // the connection's cipher
  bool firstKey = false, sawFrame = false;
  double firstFrameAt = 0, lastFrameAt = 0, maxGap = 0; // (a picture that stood still: the longest time without a frame)
  std::vector<double> lat, audioLat, arrivalSkew;
  double latestAudioAge = NAN, latestAudioAt = 0;
  std::vector<std::pair<double, double>> latAt; // (when, latency): the second half of the run, settled
  std::ofstream file;
  if (!out.empty()) file.open(out, std::ios::binary);
  Engine* enginePtr = nullptr;
  EngineConfig cfg;
  if (tiled) cfg.tileFormat = pq8k();
  const bool decode = flag(argc, argv, "--decode");
  cfg.hevcDecode = flag(argc, argv, "--hevc") || !hevcUnits.empty() || decode;
  cfg.opusDecode = flag(argc, argv, "--opus");
  cfg.server = arg(argc, argv, "--server", "http://127.0.0.1:8090");
  cfg.preferChaCha = flag(argc, argv, "--chacha"); // (ChaCha20-Poly1305 first, as a browser)
  routeArgs(argc, argv, cfg);
  cfg.noAcks = flag(argc, argv, "--no-acks");
  cfg.sessionType = kindArg(argc, argv);
  cfg.audioCodec = arg(argc, argv, "--audio", "auto"); // (auto: Opus in gaming sessions, to the viewers that play it)
  cfg.device = deviceArg(argc, argv);
  accountArgs(argc, argv, cfg);
  cfg.expectHost = arg(argc, argv, "--expect-host");
  cfg.ownDevices = flag(argc, argv, "--own-devices"); // (the account's approved computers: without pairing)
  // --follow-kind: the room's kind decides (as the apps); --trust-file: the computers paired with (kept on pairing)
  cfg.followRoomKind = flag(argc, argv, "--follow-kind");
  Trusted trusted;
  trusted.path = arg(argc, argv, "--trust-file");
  trusted.load();
  if (!trusted.path.empty()) cfg.pairedDevice = [&trusted](const std::string& pub) { return trusted.find(pub); };
  cfg.testInputWithoutControl = flag(argc, argv, "--spoof-input");
  cfg.exchange = exchangeArg(argc, argv);
  cfg.quiet = flag(argc, argv, "--quiet");
  const int controlMoves = std::atoi(arg(argc, argv, "--control", "0").c_str());
  const bool pair = flag(argc, argv, "--pair");
  std::atomic<bool> granted{false};
  std::atomic<long> typed{0}; // (pieces of our text the sharer has)
  std::atomic<int> screenSeen{0};
  std::string controlState = "off", pairedPub;
  const int padMoves = std::atoi(arg(argc, argv, "--pad", "0").c_str()); // (controller 0: its left stick swept, A held)
  int padsAllowed = -1;
  long padSent = 0;
  Chat chat(argc, argv);
  EngineCallbacks cb;
  cb.event = [&](const Json& e) {
    if (e["type"].str() == "view-stats") {
      std::lock_guard<std::mutex> l(mu);
      skips += e["skips"].num(0);
      aead = e["aead"].str(aead);
    }
    if (e["type"].str() == "control") {
      std::lock_guard<std::mutex> l(mu);
      controlState = e["state"].str();
      granted = controlState == "granted";
      if (granted) padsAllowed = int(e["pads"].num(0));
    }
    if (e["type"].str() == "typed") { typed = long(e["pieces"].num()); return; }
    if (e["type"].str() == "screens") screenSeen = int(e["screen"].num());
    if (e["type"].str() == "paired") {
      { std::lock_guard<std::mutex> l(mu); pairedPub = e["pub"].str(); line("PAIRED " + pairedPub); }
      trusted.add(e["pub"].str(), e["name"].str());
    }
    if (!chat.on(e)) line("EVENT " + logged(e));
  };
  cb.media = [&](const MediaMeta& m, const uint8_t* d, size_t n) {
    std::lock_guard<std::mutex> l(mu);
    if (m.stream == 1) {
      audio++;
      if (playRate) ring.push(m.sub, d, n, m.ts);
      double off = enginePtr ? enginePtr->clockOffset() : NAN;
      if (std::isfinite(off)) {
        latestAudioAt = nowMs(); latestAudioAge = latestAudioAt + off - m.capture;
        audioLat.push_back(latestAudioAge);
      }
      // Opus: decoded (lost ones from the next one's copy, or concealed); the tone compared, 2.5 ms of look-ahead later
      if (opus_audio::isOpus(m.sub)) {
        ++opusPackets;
        if (dropOpus > 0 && opusPackets % uint64_t(dropOpus) == 0) return; // (--drop-opus N: every Nth lost on its way)
        bool ok = opusRx.push(d, n, m.ts, [&](const OpusReceiver::Frame& f) {
          if (f.concealed || !verifyTone) return;
          const auto start = std::llround(f.tsUs * 48000.0 / 1e6) - 120;
          for (int i = 0; i < f.frames * 2; ++i) {
            const double want = start + i / 2 >= 0 ? toneSample(start + i / 2, i % 2) : 0;
            opusSignal += want * want;
            opusError += (f.pcm[i] - want) * (f.pcm[i] - want);
          }
        });
        if (!ok) ++opusBad;
        return;
      }
      // lossless (FLAC): this frame (after its length) decodes, whole, with its checksums
      if (m.sub & FlacSender::kLosslessPair) {
        size_t len = n >= 2 ? size_t(d[0] | d[1] << 8) : 0;
        float pcm[lossless::kMaxFrames * 2];
        int ch = 0;
        bool ok = n >= 2 + len && len && lossless::decode(d + 2, len, pcm, lossless::kMaxFrames, &ch) == 120 && ch == 2;
        if (ok && verifyTone) {
          const auto start = std::llround(m.ts * 48000.0 / 1e6);
          for (int i = 0; i < 240; ++i) ok &= pcm[i] == toneSample(start + i / 2, i % 2);
        }
        if (ok) ++lossless;
        else ++losslessBad;
      }
      return;
    }
    if (m.hevc) {
      if (player) player->push(d, n, m.key, m.capture);
      // H.265: one of the file's access units, byte for byte (after it: only the zeros it was padded with)
      if (!hevcUnits.empty()) {
        bool found = false;
        for (const Bytes& au : hevcUnits) {
          if (n < au.size() || std::memcmp(d, au.data(), au.size()) != 0) continue;
          found = std::all_of(d + au.size(), d + n, [](uint8_t b) { return b == 0; });
          if (found) break;
        }
        if (!found) { ++hevcBad; return; }
      }
      if (!hevcFrames) hevcFirstKey = m.key;
      ++hevcFrames;
      hevcKeys += m.key;
      bytes += n;
      if (file) file.write(reinterpret_cast<const char*>(d), std::streamsize(n));
      double at = nowMs();
      if (!firstFrameAt) firstFrameAt = at;
      if (lastFrameAt) maxGap = std::max(maxGap, at - lastFrameAt);
      lastFrameAt = at;
      double off = enginePtr ? enginePtr->clockOffset() : NAN;
      if (!std::isnan(off)) {
        lat.push_back(nowMs() + off - m.capture);
        latAt.emplace_back(at, lat.back());
        if (std::isfinite(latestAudioAge) && std::abs(at-latestAudioAt)<100)
          arrivalSkew.push_back(std::abs(lat.back()-latestAudioAge));
      }
      return;
    }
    if (tiledReceiver) {
      auto status = tiledReceiver->push(d, n);
      if (status == tiles::Received::Rejected) { ++pixelErrors; return; }
      ++tilesReceived;
      bytes += n;
      if (status != tiles::Received::Complete) return;
      if (verifyPattern && !checkRamp(surface, false)) { ++pixelErrors; return; }
      uint8_t digest[32];
      sha256(surface.data(), surface.size(), digest);
      firstHash = toHex(digest, sizeof digest);
      ++frames;
      if (file) file.write(reinterpret_cast<const char*>(surface.data()), std::streamsize(surface.size()));
      return;
    }
    pixel::Frame decoded;
    if (!pixel::decode(d, n, decoded)) { ++pixelErrors; return; }
    {
      const auto& px = decoded.pixels;
      size_t count = 0;
      unsigned lo = 255, hi = 0, x0 = decoded.width, y0 = decoded.height, x1 = 0, y1 = 0;
      bool withinAlpha = true; // every colour value at most the alpha (as premultiplied pixels are)
      for (size_t i = 3, at = 0; i < px.size(); i += 4, ++at) {
        const unsigned a = px[i];
        if (a == 255) continue;
        ++count;
        lo = std::min(lo, a);
        hi = std::max(hi, a);
        const unsigned x = unsigned(at % decoded.width), y = unsigned(at / decoded.width);
        x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
        if (px[i - 1] > a || px[i - 2] > a || px[i - 3] > a) withinAlpha = false;
      }
      if (count && !notOpaque++) {
        Json box = Json::array();
        for (unsigned v : {x0, y0, x1, y1}) box.push(double(v));
        firstNotOpaque = Json::object();
        firstNotOpaque.set("pixels", double(count)).set("of", double(px.size() / 4)).set("box", box)
            .set("alphaMin", double(lo)).set("alphaMax", double(hi)).set("colorsWithinAlpha", withinAlpha);
      }
    }
    if (verifyPattern) {
      if (expectedWidth != decoded.width || expectedHeight != decoded.height) {
        expectedWidth = decoded.width;
        expectedHeight = decoded.height;
        expected = verifyBars ? bars(expectedWidth, expectedHeight) : pattern(expectedWidth, expectedHeight);
      }
      if (expected != decoded.pixels) { ++pixelErrors; return; }
    }
    if (!cardRun.empty()) {
      const int w = int(decoded.width), h = int(decoded.height), unit = card::unitFor(w, h);
      const card::View got{decoded.pixels.data(), w, h, size_t(w) * 4};
      card::Id id;
      const bool readable = card::read(got, 0, 0, unit, id);
      cards.add(readable, id, nowMs());
      if (!painter) painter = std::make_unique<card::Painter>(w, h, cardRun);
      if (!readable || card::compare(got, 0, 0, painter->frame(id.frame, id.clicks), {0, 0, w, h}).pixels) { ++pixelErrors; return; }
      if (clicker && granted) clicker->picture(id, nowMs(), unit, w, h);
    }
    if (!sawFrame) {
      uint8_t digest[32];
      sha256(decoded.pixels.data(), decoded.pixels.size(), digest);
      firstHash = toHex(digest, sizeof digest);
      if (file) file.write(reinterpret_cast<const char*>(d), std::streamsize(n));
      sawFrame = true;
      firstKey = m.key;
    }
    frames++;
    keys += m.key;
    bytes += n;
    double at = nowMs();
    if (!firstFrameAt) firstFrameAt = at;
    if (lastFrameAt) maxGap = std::max(maxGap, at - lastFrameAt);
    lastFrameAt = at;
    double off = enginePtr ? enginePtr->clockOffset() : NAN;
    if (!std::isnan(off)) {
      lat.push_back(nowMs() + off - m.capture);
      latAt.emplace_back(at, lat.back());
    }
  };
  std::atomic<bool> speaking{playRate > 0};
  std::thread speaker;
  if (speaking) speaker = std::thread([&] {
    std::vector<float> period(size_t(playRate) / 100 * 2);
    for (double due = nowMs(); speaking; due += 10) {
      if (const double wait = due - nowMs(); wait > 0) sleepExactly(wait);
      ring.pull(period.data(), 2, playRate / 100, playRate);
      played.insert(played.end(), period.begin(), period.end());
    }
  });
  Engine engine(cfg, cb);
  enginePtr = &engine;
  if (decode && !cardRun.empty()) {
    player = card::openPlayer([&](const card::View& got, double capture) {
      const double now = nowMs(), off = engine.clockOffset();
      std::lock_guard<std::mutex> l(mu);
      const int unit = card::unitFor(got.width, got.height);
      card::Id id;
      const bool readable = card::read(got, 0, 0, unit, id);
      if (cards.add(readable, id, now, readable && !card::whole(got, 0, 0, unit, id.frame)) != card::Series::kNew) return;
      if (std::isfinite(off)) shownMs.push_back(now + off - capture);
      if (clicker && granted) clicker->picture(id, now, unit, got.width, got.height);
      if (cards.fresh < checkedAfter) return;
      checkedAfter = cards.fresh + 15; // (the closer look: four times a second)
      if (!painter) painter = std::make_unique<card::Painter>(got.width, got.height, cardRun);
      const card::View want = painter->frame(id.frame, id.clicks);
      textDb.push_back(card::compare(got, 0, 0, want, {unit, 23 * unit, 78 * unit, 8 * unit}).psnr);
      wholeDb.push_back(card::compare(got, 0, 0, want, painter->whole()).psnr);
      if (cards.fresh > 30) chartWorst = std::max(chartWorst, card::chartError(got, 0, 0, unit));
    }, [&engine] { return engine.clockOffset(); }, [&engine] { engine.requestKeyframe(); });
    if (!player) {
      line("--decode: no H.265 decoder in this build");
      return 3;
    }
  }
  chat.engine = &engine;
  engine.setName(arg(argc, argv, "--name"));
  if (!arg(argc, argv, "--access").empty()) engine.setAccess(arg(argc, argv, "--access"));
  if (const int wanted = std::atoi(arg(argc, argv, "--clicks", "0").c_str()); wanted > 0 && !cardRun.empty())
    clicker = std::make_unique<card::Clicker>(wanted, [&engine](double x, double y) {
      input::Event e[3];
      e[0].type = input::kMoveAbs;
      e[0].a = int(x * 65535);
      e[0].b = int(y * 65535);
      for (int i : {1, 2}) { e[i].type = input::kButton; e[i].a = input::kLeft; e[i].b = i == 1; }
      engine.sendInput(e, 3);
    });
  {
    std::lock_guard<std::mutex> lock(engineMu);
    engineNow = &engine;
  }
  engine.join(arg(argc, argv, "--code"));
  double start = nowMs();
  if (clicker) engine.requestControl(true);
  if (pair) {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    engine.requestPairing();
  }
  long inputSent = 0, sentDx = 0;
  if (controlMoves > 0 || cfg.testInputWithoutControl) {
    // ask for control as soon as the picture's connection is there; then, with it: a key held while the mouse
    // moves controlMoves steps at 1000 Hz (each its own packet), a click and a wheel notch – and let go of control
    if (!cfg.testInputWithoutControl) engine.requestControl(true);
    while (nowMs() - start < seconds * 1000 && !granted && !cfg.testInputWithoutControl) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (cfg.testInputWithoutControl) std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    if (granted || cfg.testInputWithoutControl) {
      auto ev = [&](input::Type t, int a, int b) { input::Event e; e.type = t; e.a = a; e.b = b; engine.sendInput(&e, 1); ++inputSent; };
      ev(input::kKey, 26, 1); // W down
      double at = nowMs();
      for (int i = 0; i < std::max(controlMoves, 200); ++i) {
        at += 1.0;
        while (nowMs() < at) sleepExactly(0.1);
        ev(input::kMoveRel, 1, -1);
        ++sentDx;
      }
      ev(input::kButton, input::kLeft, 1);
      ev(input::kButton, input::kLeft, 0);
      ev(input::kWheel, 120, 0);
      for (int i = 1; i <= padMoves; ++i) { // a controller at 1000 Hz: each state its own packet
        at += 1.0;
        while (nowMs() < at) sleepExactly(0.1);
        input::Event p;
        p.type = input::kPad;
        p.a = 0;
        p.pad.buttons = input::kPadA;
        p.pad.lx = int16_t(std::min(32767, i * 16));
        p.pad.rt = uint8_t(i & 0xff);
        engine.sendInput(&p, 1);
        ++padSent;
      }
      ev(input::kKey, 26, 0); // W up
      if (flag(argc, argv, "--hold-at-end")) ev(input::kKey, 44, 1); // (Space held when control ends: the sharer must let go)
      // --hold-key USAGE:MS: held down so long (what repeats is made there); --screen N: another of the sharer's screens –
      // a right click at once (too early: we still see the old one, it must not go) and a middle one when it is here
      if (const std::string hold = arg(argc, argv, "--hold-key"); hold.find(':') != std::string::npos) {
        ev(input::kKey, std::atoi(hold.c_str()), 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(hold.c_str() + hold.find(':') + 1)));
        ev(input::kKey, std::atoi(hold.c_str()), 0);
      }
      if (const int screen = std::atoi(arg(argc, argv, "--screen", "-1").c_str()); screen >= 0) {
        engine.chooseScreen(screen);
        ev(input::kButton, input::kRight, 1);
        ev(input::kButton, input::kRight, 0);
        for (int i = 0; i < 100 && screenSeen != screen; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        ev(input::kButton, input::kMiddle, 1);
        ev(input::kButton, input::kMiddle, 0);
      }
      // --type TEXT: written there as text, a piece after the other, each until the sharer says that it has it
      const std::string typing = arg(argc, argv, "--type");
      for (size_t from = 0, n = 0; from < typing.size(); ++n) {
        size_t to = std::min(typing.size(), from + 60);
        while (to < typing.size() && (static_cast<unsigned char>(typing[to]) & 0xc0) == 0x80) --to; // (whole characters)
        input::Event piece;
        piece.type = input::kText;
        piece.n = uint32_t(n);
        piece.text = typing.substr(from, to - from);
        for (int tries = 0; tries < 50 && typed <= long(n); ++tries) {
          engine.sendInput(&piece, 1);
          for (int i = 0; i < 20 && typed <= long(n); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (typed <= long(n)) { line("TYPING stopped at " + std::to_string(from)); break; }
        from = to;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      if (!flag(argc, argv, "--keep-control")) engine.requestControl(false);
    }
  }
  while (nowMs() - start < seconds * 1000 && !gStop) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  {
    std::lock_guard<std::mutex> lock(engineMu);
    engineNow = nullptr;
  }
  if (player) player->detach();
  speaking = false;
  if (speaker.joinable()) speaker.join();
  std::lock_guard<std::mutex> l(mu);
  std::sort(lat.begin(), lat.end());
  Json r = Json::object();
  r.set("frames", double(frames)).set("keyframes", double(keys)).set("bytes", double(bytes)).set("audio", double(audio)).set("firstKey", firstKey);
  if (tiledReceiver) r.set("tilesReceived", double(tilesReceived)).set("incompleteFrames", double(tiledReceiver->incompleteFrames()));
  r.set("pixelErrors", double(pixelErrors)).set("notOpaque", double(notOpaque)).set("firstPixelSha256", firstHash);
  if (notOpaque) r.set("firstNotOpaque", firstNotOpaque);
  if (!cardRun.empty())
    r.set("card", Json::object().set("fresh", double(cards.fresh)).set("again", double(cards.again)).set("back", double(cards.back)).set("missed", double(cards.missed))
                      .set("foreign", double(cards.foreign)).set("unreadable", double(cards.unreadable)).set("fps", cards.fps()).set("longestMs", cards.longestMs).set("torn", double(cards.torn)));
  if (player) {
    const auto q = [](const std::vector<double>& v, double p) { return v.empty() ? Json() : Json(std::round(card::quantile(v, p) * 100) / 100); };
    r.set("decoder", player->about());
    r.set("shown", Json::object().set("p50", q(shownMs, 0.5)).set("p95", q(shownMs, 0.95)).set("p99", q(shownMs, 0.99)).set("max", q(shownMs, 1)).set("n", double(shownMs.size())));
    r.set("quality", Json::object().set("textDbMedian", q(textDb, 0.5)).set("textDbWorst", q(textDb, 0)).set("wholeDbMedian", q(wholeDb, 0.5)).set("chartWorst", std::round(chartWorst * 10) / 10).set("n", double(textDb.size())));
  }
  if (clicker) {
    const auto q = [&](double p) { return clicker->ms.empty() ? Json() : Json(std::round(card::quantile(clicker->ms, p) * 100) / 100); };
    r.set("clicks", Json::object().set("answered", double(clicker->ms.size())).set("lost", double(clicker->lost)).set("p50", q(0.5)).set("p95", q(0.95)).set("p99", q(0.99)).set("max", q(1)));
  }
  if (playRate) {
    // from half a second after the first sound on: the left tone on the left, the right one on the right, neither across
    size_t from = 0;
    while (from < played.size() && played[from] == 0) ++from;
    from = from / 2 + size_t(playRate) / 2;
    const auto level = [&](size_t channel, double hz) { return std::round(tone::level(played, channel, hz, playRate, from) * 10000) / 10000; };
    const sound::Flow f = ring.flow();
    r.set("played", Json::object().set("left", level(0, 440)).set("right", level(1, 660)).set("across", std::max(level(0, 660), level(1, 440)))
                        .set("refused", double(f.refused)).set("dry", double(f.dry)).set("status", ring.status()));
  }
  r.set("lossless", double(lossless)).set("losslessBad", double(losslessBad));
  const double opusSnr = opusError > 0 ? 10 * std::log10(opusSignal / opusError) : (opusSignal > 0 ? 99 : 0);
  r.set("opusPackets", double(opusPackets)).set("opusBad", double(opusBad)).set("opusDecoded", double(opusRx.decoded()));
  r.set("opusRecovered", double(opusRx.recovered())).set("opusConcealed", double(opusRx.concealed())).set("opusSnr", std::round(opusSnr * 10) / 10);
  r.set("hevcFrames", double(hevcFrames)).set("hevcKeyframes", double(hevcKeys)).set("hevcFirstKey", hevcFirstKey).set("hevcBad", double(hevcBad));
  r.set("latMedian", lat.empty() ? Json() : Json(std::round(lat[lat.size() / 2] * 10) / 10));
  r.set("latP90", lat.empty() ? Json() : Json(std::round(lat[lat.size() * 9 / 10] * 10) / 10));
  r.set("latP95", lat.empty() ? Json() : Json(lat[lat.size() * 95 / 100]));
  r.set("latP99", lat.empty() ? Json() : Json(lat[lat.size() * 99 / 100]));
  std::sort(audioLat.begin(), audioLat.end()); std::sort(arrivalSkew.begin(), arrivalSkew.end());
  // Network arrival-age difference only: excludes capture buffering, decode, rendering and audio device.
  r.set("audioArrivalP95", audioLat.empty() ? Json() : Json(audioLat[audioLat.size()*95/100]));
  r.set("avArrivalAgeDifferenceP95", arrivalSkew.empty() ? Json() : Json(arrivalSkew[arrivalSkew.size()*95/100]));
  r.set("avArrivalSamples", double(arrivalSkew.size()));
  std::vector<double> late; // the second half of the run: after the line's speed was found
  for (auto& [when, ms] : latAt)
    if (when >= start + seconds * 500) late.push_back(ms);
  std::sort(late.begin(), late.end());
  if (!late.empty())
    r.set("lateMedian", std::round(late[late.size() / 2] * 10) / 10).set("lateP99", std::round(late[late.size() * 99 / 100] * 10) / 10);
  r.set("maxGap", std::round(maxGap)).set("lastGap", lastFrameAt ? Json(std::round(nowMs() - lastFrameAt)) : Json()).set("skips", skips);
  r.set("aead", aead);
  // (from asking to enter the room until the first whole picture is here – before it is decoded)
  r.set("firstFrameMs", firstFrameAt ? Json(std::round((firstFrameAt - start) * 10) / 10) : Json());
  r.set("control", controlState).set("inputSent", double(inputSent)).set("sentDx", double(sentDx));
  if (padMoves) r.set("padSent", double(padSent)).set("padsAllowed", double(padsAllowed));
  if (!pairedPub.empty()) r.set("paired", pairedPub);
  line("RESULT " + r.dump());
  enginePtr = nullptr;
  chat.engine = nullptr;
  const bool toneBad = verifyTone && (opusPackets ? opusBad || opusSnr < 15 || lossless : !lossless || losslessBad);
  return pixelErrors || hevcBad || toneBad || ((tiled || verifyPattern) && !frames) || (!cardRun.empty() && (!cards.fresh || cards.unreadable || cards.foreign || cards.torn)) ||
                 (!hevcUnits.empty() && !hevcFrames)
             ? 1
             : 0;
}

/** ss-cli account: the app's own sign-in, without a room. --token-file FILE: the sign-in kept there (read at
 *  the start, written when a new one comes, emptied when signed out). Then, in order: --register USER:PW:HOSTPW,
 *  --login USER:PW[:CODE], --approve ID:PW, --remove-device ID:PW, --delete-room CODE, --remove-computer ID,
 *  --new-password OLD:NEW, --logout, --logout-all PW; --seconds S: how long it stays on (the computers' and the devices' list as they change: COMPUTERS
 *  and DEVICES lines). With --device-key the sign-in is on that device, and with --computer NAME:OS it is that computer. */
static int account(int argc, char** argv) {
  EngineConfig cfg;
  cfg.server = arg(argc, argv, "--server", "http://127.0.0.1:8090");
  cfg.device = deviceArg(argc, argv);
  const std::string tokenFile = arg(argc, argv, "--token-file");
  accountArgs(argc, argv, cfg);
  if (!tokenFile.empty()) cfg.accountToken = readToken(tokenFile);
  std::mutex mu;
  std::string user;
  int answers = 0;
  EngineCallbacks cb;
  cb.event = [&](const Json& e) {
    const std::string type = e["type"].str();
    if (type == "account") {
      std::lock_guard<std::mutex> l(mu);
      if (e["token"].isString() && !tokenFile.empty()) std::ofstream(tokenFile, std::ios::trunc) << e["token"].str() << '\n';
      if (e["user"].isNull() && !tokenFile.empty()) std::ofstream(tokenFile, std::ios::trunc);
      user = e["user"].str("");
      line("ACCOUNT " + (user.empty() ? std::string("-") : user) + " " + e["reason"].str(""));
      answers++;
    }
    if (type == "computers") line("COMPUTERS " + e["list"].dump());
    if (type == "devices" || (type == "account" && e["devices"].isArray())) line("DEVICES " + (type == "devices" ? e["list"] : e["devices"]).dump());
    if (type == "account-error") {
      std::lock_guard<std::mutex> l(mu);
      answers++;
    }
    line("EVENT " + logged(e));
  };
  Engine engine(cfg, cb);
  auto split = [](const std::string& v) {
    std::vector<std::string> parts;
    size_t at = 0;
    for (size_t c; (c = v.find(':', at)) != std::string::npos; at = c + 1) parts.push_back(v.substr(at, c - at));
    parts.push_back(v.substr(at));
    return parts;
  };
  // (the sign-in kept: the app's start)
  if (!cfg.accountToken.empty()) engine.account(Json::object().set("t", "account-resume").set("token", cfg.accountToken));
  if (!arg(argc, argv, "--register").empty()) {
    auto p = split(arg(argc, argv, "--register"));
    if (p.size() < 2) return 2;
    Json m = Json::object();
    m.set("t", "account-register").set("user", p[0]).set("password", p[1]).set("label", "ss-cli");
    if (p.size() > 2) m.set("hostPassword", p[2]); // (a server without REQUIRE_ACCOUNT wants its sharing password)
    engine.account(m);
  }
  if (!arg(argc, argv, "--login").empty()) {
    auto p = split(arg(argc, argv, "--login"));
    Json m = Json::object();
    m.set("t", "account-login").set("user", p[0]).set("password", p.size() > 1 ? p[1] : "").set("label", "ss-cli");
    if (p.size() > 2) m.set("code", p[2]);
    engine.account(m);
  }
  for (const char* what : {"approve", "remove"}) {
    const auto p = split(arg(argc, argv, what[0] == 'a' ? "--approve" : "--remove-device"));
    if (p.size() == 2) engine.account(Json::object().set("t", std::string("device-") + what).set("id", p[0]).set("password", p[1]));
  }
  if (!arg(argc, argv, "--delete-room").empty()) engine.account(Json::object().set("t", "room-delete").set("code", arg(argc, argv, "--delete-room")));
  if (!arg(argc, argv, "--remove-computer").empty()) engine.account(Json::object().set("t", "computer-remove").set("id", arg(argc, argv, "--remove-computer")));
  if (const auto p = split(arg(argc, argv, "--new-password")); p.size() == 2)
    engine.account(Json::object().set("t", "account-password").set("password", p[0]).set("newPassword", p[1]).set("label", "ss-cli"));
  if (flag(argc, argv, "--logout")) engine.account(Json::object().set("t", "account-logout"));
  if (!arg(argc, argv, "--logout-all").empty()) engine.account(Json::object().set("t", "account-revoke-sessions").set("password", arg(argc, argv, "--logout-all")));
  std::this_thread::sleep_for(std::chrono::milliseconds(int(std::stod(arg(argc, argv, "--seconds", "3")) * 1000)));
  std::lock_guard<std::mutex> l(mu);
  line("RESULT " + Json::object().set("user", user.empty() ? Json() : Json(user)).set("answers", answers).dump());
  return 0;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: ss-cli host|view …\n");
    return 2;
  }
  Loop::exactTimers = true; // (as the app while it shares or watches)
  std::string mode = argv[1];
  if (mode == "host") return host(argc, argv);
  if (mode == "view") return view(argc, argv);
  if (mode == "account") return account(argc, argv);
  if (mode == "ws-bench") {
    line("BENCH " + wsBench(openPlainWebSocket, arg(argc, argv, "--url"), std::atoi(arg(argc, argv, "--count", "240").c_str())).dump());
    return 0;
  }
  if (mode == "ws-echo") return wsEchoServe(uint16_t(std::atoi(arg(argc, argv, "--port", "8195").c_str())), flag(argc, argv, "--slow-acks")) ? 0 : 1;
  return 2;
}
