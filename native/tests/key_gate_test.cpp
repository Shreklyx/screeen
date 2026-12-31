// What is pressed, and what goes to the other computer for it (common/key_gate.h): against the examples that the page's twin
// is held to as well (test/fixtures/key-gate.json, test/key-gate.test.js). A step of theirs is what happens here and what goes
// out for it:
//   +C -C (a key down, up)  press release (the left mouse button)  move  wheel  text:…  lost (the window loses the front)
//   go no (what becomes of the paste asked for last)  plain (a button of the app's)  700 (so many ms since the last paste)
// and going out: the same; ? (a paste is asked for)  !why (it is not waited for any more)  ~ (it takes its time)
// Then the same rules on many rows of keys nobody thought of: nothing is lost, doubled or left held down.
// Run from the project's folder (CTest does).
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "json.h"
#include "key_gate.h"

using namespace ss;
using namespace ss::input;

namespace {

int checks = 0, failures = 0;
void check(bool ok, const std::string& what) {
  checks++;
  if (ok) return;
  failures++;
  std::printf("FAILED: %s\n", what.c_str());
}

const std::map<std::string, int> kKeys = {
    {"A", 0x04}, {"B", 0x05}, {"C", 0x06}, {"D", 0x07}, {"E", 0x08}, {"S", 0x16}, {"V", 0x19}, {"Z", 0x1D}, {"Insert", 0x49},
    {"LCtrl", 0xE0}, {"LShift", 0xE1}, {"LAlt", 0xE2}, {"LGui", 0xE3}, {"RCtrl", 0xE4}, {"RShift", 0xE5}, {"RAlt", 0xE6}, {"RGui", 0xE7}};

Event make(Type t, int a = 0, int b = 0) {
  Event e;
  e.type = t, e.a = a, e.b = b;
  return e;
}
std::string word(const Event& e) {
  if (e.type == kKey) {
    for (const auto& k : kKeys)
      if (k.second == e.a) return (e.b ? "+" : "-") + k.first;
    return "?key";
  }
  return e.type == kButton ? e.b ? "press" : "release" : e.type == kWheel ? "wheel" : e.type == kText ? "text:" + e.text : e.type == kState ? "lost" : "move";
}

/** A gate, and what went out of it. */
struct Tried {
  std::string out;
  uint32_t asked = 0;
  double now = 0, at = 0;
  size_t sends = 0;
  KeyGate gate;
  void say(const std::string& s) { out += (out.empty() ? "" : " ") + s; }
  Tried()
      : gate({[this](const Event* e, size_t n) {
                sends++;
                for (size_t i = 0; i < n; i++) say(word(e[i]));
              },
              [this](uint32_t p, bool plain) { asked = p, at = now, say(plain ? "?plain" : "?"); },
              [this](uint32_t, const char* why) { say(std::string("!") + why); }, [this](uint32_t) { say("~"); }}) {}
  std::string did() { return std::exchange(out, ""); }
};

bool step(Tried& t, const std::string& steps) {
  std::vector<Event> all; // (one after the other: as it comes from the keyboard)
  std::istringstream in(steps);
  for (std::string s; in >> s;) {
    if (s == "go" || s == "no") t.gate.pasted(t.asked, s == "go", t.now);
    else if (s == "plain") t.gate.paste(true, t.now);
    else if (s[0] >= '0' && s[0] <= '9') {
      const double until = t.at + std::stod(s);
      for (double w; (w = t.gate.wait(t.now)) >= 0 && t.now + w <= until;) t.now += w, t.gate.tick(t.now);
      t.now = until;
      t.gate.tick(t.now);
    } else {
      Event e;
      if (s[0] == '+' || s[0] == '-') {
        const auto k = kKeys.find(s.substr(1));
        if (k == kKeys.end()) return false;
        e = make(kKey, k->second, s[0] == '+');
      } else if (s == "press" || s == "release") e = make(kButton, kLeft, s == "press");
      else if (s == "move") e = make(kMoveAbs, 1, 1);
      else if (s == "wheel") e = make(kWheel, 120);
      else if (s == "lost") e = make(kState);
      else if (s.rfind("text:", 0) == 0) e = make(kText), e.text = s.substr(5);
      else return false;
      t.now += 1;
      t.gate.on(&e, 1, t.now);
    }
  }
  return true;
}

void examples() {
  std::ifstream f("test/fixtures/key-gate.json", std::ios::binary);
  const Json all = Json::parse(std::string(std::istreambuf_iterator<char>(f), {}));
  check(all.items().size() > 40, "the examples are there (run it from the project's folder)");
  for (const Json& one : all.items()) {
    Tried t;
    t.gate.set(one["here"].str(""), one["there"].str(""), one["translate"].b(), one["wait"].b());
    for (const Json& s : one["steps"].items()) {
      const std::string what = s.items().at(0).str(""), want = s.items().at(1).str("");
      const bool known = step(t, what);
      const std::string got = t.did();
      check(known && got == want, one["name"].str("") + " – " + what + ": got „" + got + "”, not „" + want + "”");
    }
  }
}

/** Anything pressed in any order. */
void anything() {
  std::mt19937 rnd(20261231);
  const std::vector<int> keys = {0x04, 0x05, 0x06, 0x08, 0x19, 0x19, 0x19, 0x49, 0xE0, 0xE0, 0xE1, 0xE2, 0xE3, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7};
  size_t wrongHeld = 0, wrongPastes = 0, wrongLetters = 0, asks = 0, gone = 0, late = 0;
  for (int round = 0; round < 4000; round++) {
    std::bitset<256> there, here;
    bool ctrlV = false; // (a paste went that was not let go to)
    size_t ups = 0, downs = 0, wantDowns = 0;
    uint32_t asked = 0;
    bool may = false, doubled = false;
    const bool mac = rnd() % 2, toMac = rnd() % 2;
    double now = 1000, askedAt = 0;
    KeyGate* g = nullptr;
    auto paste = [&](int usage) {
      auto h = [&](int u) { return there[size_t(u)] || there[size_t(u + 4)]; };
      return toMac ? usage == kKeyV && h(kLeftGui) && !h(kLeftCtrl) : !h(kLeftAlt) && !h(kLeftGui) && (usage == kKeyV ? h(kLeftCtrl) : usage == kKeyInsert && h(kLeftShift) && !h(kLeftCtrl));
    };
    KeyGate gate({[&](const Event* e, size_t n) {
                    for (size_t i = 0; i < n; i++) {
                      if (e[i].type != kKey) continue;
                      const size_t u = size_t(e[i].a);
                      if (e[i].b && !there[u]) {
                        if (paste(e[i].a)) {
                          if (!may) ctrlV = true;
                          else if (now - askedAt > KeyGate::kMostWaitMs) late++;
                          may = false;
                          gone++;
                        }
                        if (e[i].a == 0x08) downs++;
                      }
                      if (e[i].b && there[u] && e[i].a == 0x08) doubled = true;
                      there[u] = e[i].b != 0;
                      ups += !e[i].b;
                    }
                  },
                  [&](uint32_t p, bool) { asked = p, askedAt = now, asks++; }, nullptr, nullptr});
    g = &gate;
    gate.set(mac ? "mac" : "windows", toMac ? "mac" : "windows", rnd() % 4 != 0, true);
    for (int k = 0; k < 60; k++) {
      now += rnd() % 8 == 0 ? rnd() % 1500 : rnd() % 40;
      if (const double w = g->wait(now); w == 0) g->tick(now);
      if (asked && rnd() % 5 == 0) {
        may = rnd() % 3 != 0;
        g->pasted(asked, may, now);
        may = false, asked = 0;
        continue;
      }
      const int u = keys[rnd() % keys.size()];
      const Event e = make(kKey, u, !here[size_t(u)]);
      here[size_t(u)] = e.b != 0;
      if (u == 0x08 && e.b) wantDowns++;
      g->on(&e, 1, now);
    }
    // everything is let go, and what waited is over
    for (int u = 0; u < 256; u++)
      if (here[size_t(u)]) {
        const Event e = make(kKey, u, 0);
        g->on(&e, 1, now);
      }
    for (int k = 0; k < 100 && g->wait(now) >= 0; k++) now += g->wait(now), g->tick(now); // (each V of a row may wait anew)
    wrongHeld += there.any() || g->waiting();
    wrongPastes += ctrlV;
    wrongLetters += downs != wantDowns || doubled;
  }
  check(wrongHeld == 0, "nothing stays held at the other computer, nothing waits for ever (" + std::to_string(wrongHeld) + " of 4000 rows)");
  check(wrongPastes == 0, "no paste goes that was not let go (" + std::to_string(wrongPastes) + ")");
  check(wrongLetters == 0, "every other key arrives once (" + std::to_string(wrongLetters) + ")");
  check(late == 0, "none goes after its time");
  check(asks > 2000 && gone > 300, "pastes were tried: " + std::to_string(asks) + " asked, " + std::to_string(gone) + " gone");
}

void packets() {
  // a long row that waited goes in packets that hold it: nothing is cut off (input.h's Sender drops what does not fit)
  Tried t;
  t.gate.set("windows", "windows", true, true);
  step(t, "+LCtrl +V -V -LCtrl");
  t.did();
  std::vector<Event> many;
  for (int i = 0; i < 40; i++) {
    Event e = make(kText);
    e.text = std::string(239, 'x');
    many.push_back(e);
  }
  t.gate.on(many.data(), many.size(), t.now);
  std::vector<size_t> sizes;
  size_t texts = 0;
  Tried u;
  size_t biggest = 0;
  KeyGate g({[&](const Event* e, size_t n) {
               size_t bytes = 0;
               for (size_t i = 0; i < n; i++) bytes += e[i].type == kText ? 6 + e[i].text.size() : eventSize(e[i].type), texts += e[i].type == kText;
               biggest = std::max(biggest, bytes);
               sizes.push_back(n);
             },
             [&](uint32_t p, bool) { u.asked = p; }, nullptr, nullptr});
  g.set("windows", "windows", true, true);
  for (const char* s : {"+LCtrl", "+V", "-V", "-LCtrl"}) {
    const Event e = make(kKey, kKeys.at(s + 1), s[0] == '+');
    g.on(&e, 1, 1);
  }
  g.on(many.data(), many.size(), 2);
  g.pasted(u.asked, true, 3);
  check(texts == 40 && biggest <= 1000, "what waited goes whole, in " + std::to_string(sizes.size()) + " packets of at most " + std::to_string(biggest) + " bytes");
  Sender sender;
  check(sender.packet(many.data(), 3, 0).size() <= kMaxPacket, "(three such texts fit one packet)");

  // no more is kept than so much, whoever leans on the keyboard
  Tried v;
  v.gate.set("windows", "windows", true, true);
  step(v, "+LCtrl +V -V");
  v.did();
  for (size_t i = 0; i < KeyGate::kMostQueued + 10; i++) step(v, "press release");
  check(!v.gate.waiting() && v.did().find("!keys") != std::string::npos, "too much of it: the paste is given up, the rest goes");

  // control ends in the middle of it
  Tried w;
  w.gate.set("mac", "windows", true, true);
  step(w, "+LGui +V");
  w.did();
  w.gate.reset();
  check(w.did() == "!" && !w.gate.waiting() && w.gate.wait(w.now) < 0, "control ended: nothing waits");
  step(w, "+C");
  check(w.did() == "+C", "… and a key is only itself again");
  // the switch is turned while the key is held
  w.gate.reset();
  step(w, "+LGui +C");
  w.did();
  w.gate.set("mac", "windows", false, true);
  check(w.did() == "-LCtrl", "translation switched off while it is held: nothing stays held there");
}

}  // namespace

int main() {
  examples();
  anything();
  packets();
  std::printf("key_gate_test: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
