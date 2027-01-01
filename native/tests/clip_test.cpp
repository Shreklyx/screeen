// One clipboard for two computers (core/clip.h): both ends' Exchange with clipboards made up here – the test never looks at
// the real one –, and between them a line that can be held up, or cut. What is copied last counts; nothing goes back to where
// it came from, nothing old takes the place of something newer, however late it comes; a paste goes when its content is there,
// or not at all. Files are only told, by the owner's folders. What a hostile end says does no harm. And all that is told on the
// way can be said in words (common/clip_words.h), with nothing missing from them.
// clip_test <part>: only that part; clip_test order <rounds> <seed>: more of them.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "clip_words.h"
#include "clock.h"
#include "exchange.h"
#include "paper.h"

using namespace ss;
using clip::Content;
namespace fs = std::filesystem;

namespace {

int checks = 0, failures = 0;
std::mutex checking; // (what is told is looked at where it is told)
void check(bool ok, const std::string& what, int line) {
  std::lock_guard<std::mutex> lock(checking);
  ++checks;
  if (ok) return;
  ++failures;
  std::printf("HIBA (%d. sor): %s\n", line, what.c_str());
  std::fflush(stdout);
}
#define CHECK(ok, what) check((ok), (what), __LINE__)

bool until(const std::function<bool()>& yes, double ms = 10000) {
  const double end = nowMs() + ms;
  while (!yes())
    if (nowMs() > end) return false;
    else std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return true;
}
void rest(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

fs::path testFolder() {
  return fs::canonical(fs::temp_directory_path()) / ("zeylu-vagolap-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
}
/** A link to a folder; false: this user may not make one (on Windows that takes a right of its own). */
bool link(const fs::path& to, const fs::path& at) {
  std::error_code e;
  fs::create_directory_symlink(to, at, e);
#ifndef _WIN32
  CHECK(!e, "a link could not be made: " + e.message());
#endif
  return !e;
}
void put(const fs::path& p, const std::string& what) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << what;
}
std::string has(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}
/** … and away with them: all that was open there is closed by now (on Windows something else may still look into a file for a
 *  moment: a virus scanner). */
void away(const fs::path& top) {
  std::error_code e;
  const bool gone = until([&] { return fs::remove_all(top, e), !e && !fs::exists(top, e); });
  CHECK(gone, "something is still open in the test's folder: " + e.message());
}

/** Something done on a loop's thread, and waited for. */
void on(Loop& loop, const std::function<void()>& fn) {
  std::mutex m;
  std::condition_variable cv;
  bool done = false;
  loop.post([&] {
    fn();
    std::lock_guard<std::mutex> lock(m);
    done = true;
    cv.notify_one();
  });
  std::unique_lock<std::mutex> lock(m);
  cv.wait(lock, [&] { return done; });
}

Content text(const std::string& s) {
  Content c;
  c.text = s;
  return c;
}
Bytes png(size_t size, uint32_t w = 640, uint32_t h = 480, uint32_t salt = 1) { return madeUpPng(size, w, h, salt); }

struct Paste { // what became of one
  uint32_t p;
  bool go;
  std::string why, there; // (there: what was on the other one's clipboard at that moment)
};

/** A sentence with a hole in it: something that is told is not in the event. */
bool holes(const std::string& s) {
  for (const char* bad : {"  ", " ,", " .", " ·  ", ": ,", ", ,", " 0 elem", " 0 fájl", " 0 karakter", " 0 × "})
    if (s.find(bad) != std::string::npos) return true;
  return !s.empty() && (s[0] == ' ' || s[0] == ',' || s[0] == '.' || s.back() == ' ' || s.back() == ':' || s.back() == ',');
}
std::atomic<bool> hostileNow{false};

/** One computer: its app's exchange, its clipboard, its main thread. */
struct Computer {
  std::shared_ptr<Paper> paper = std::make_shared<Paper>();
  Loop desk;
  std::unique_ptr<Exchange> x;
  std::mutex m;
  std::vector<Json> events;
  clipwords::State words; // what its user is told of all that
  explicit Computer(const std::string& os, const std::string& notes = "", double hiddenMs = 90000) {
    words.begin(os, os == "mac" ? "PC" : "Mac");
    desk.start(false);
    files::Setup s;
    s.os = os, s.name = os == "mac" ? "Mac" : "PC", s.notes = notes;
    clip::Setup c;
    c.board = paper;
    c.onBoard = [this](std::function<void()> fn) { desk.post(std::move(fn)); };
    c.tickMs = 5, c.hiddenMs = hiddenMs;
    x.reset(new Exchange(s, [this](const Json& e) {
      std::lock_guard<std::mutex> lock(m);
      events.push_back(e);
      if (e["type"].str("") != "clip" || e["what"].str("") == "with" || hostileNow) return;
      const clipwords::Note n = words.on(e, "14:32");
      for (const std::string& s : {n.title, n.sub, words.text(), words.takeText()}) CHECK(!holes(s), "a mondatból hiányzik valami: „" + s + "” " + e.dump());
    }, c));
  }
  ~Computer() {
    x.reset();
    desk.stop();
  }
  std::vector<Json> said(const std::string& what, const char* type = "clip") {
    std::lock_guard<std::mutex> lock(m);
    std::vector<Json> v;
    for (const Json& e : events)
      if (e["type"].str("") == type && e["what"].str("") == what) v.push_back(e);
    return v;
  }
  std::string state() { // (as its panel has it)
    std::lock_guard<std::mutex> lock(m);
    return words.state();
  }
  Json last(const std::string& what) {
    const auto v = said(what);
    return v.empty() ? Json() : v.back();
  }
  void forget() {
    std::lock_guard<std::mutex> lock(m);
    events.clear();
  }
};

/** A session: `a` controls `b`. */
struct Session {
  Computer &a, &b;
  std::string host;
  int ca = 0, cb = 0;
  std::mutex m;
  bool open = true;
  struct One {
    Bulk::Stream stream;
    Bytes record;
  };
  struct Way {
    std::deque<One> queue;
    bool held = false, heldData = false;
    uint64_t written = 0, gone = 0, below = 0, talk = 0, data = 0; // (messages about the clipboard; bytes of contents)
  } way[2]; // 0: from a to b
  std::vector<std::string> talked[2];
  std::vector<Paste> pastes;
  uint32_t p = 0;

  Session(Computer& from, Computer& to, const std::string& key = "gep-1", bool shares = true, bool allowed = true) : a(from), b(to), host(key) {
    b.x->policy(Json::object().set("files", false).set("places", Json::array()).set("clipboard", shares));
    cb = b.x->open(port(1), true, "eszkoz-1", "Mac", allowed);
    ca = a.x->open(port(0), false, host);
    settle();
  }
  ~Session() { cut(); }
  void cut() {
    {
      std::lock_guard<std::mutex> lock(m);
      if (!open) return;
      open = false;
    }
    a.x->close(ca);
    b.x->close(cb);
    settle();
  }
  files::Wire::Out port(int side) {
    files::Wire::Out o;
    o.write = [this, side](int, Bulk::Stream s, Bytes r) {
      std::lock_guard<std::mutex> lock(m);
      Way& w = way[side];
      w.written += r.size() + 4;
      if (s == Bulk::Talk) {
        const Json j = Json::parse(std::string(r.begin(), r.end()));
        if (j.has("clip")) w.talk++, talked[side].push_back(j.dump());
      } else {
        w.data += r.size();
      }
      w.queue.push_back({s, std::move(r)});
      flow(side);
    };
    o.askRoom = [this, side](int, size_t below) {
      std::lock_guard<std::mutex> lock(m);
      way[side].below = below;
      flow(side);
    };
    o.release = [](int, size_t) {};
    if (!side)
      o.pasted = [this](int, uint32_t n, bool go, const std::string& why) {
        std::string there = b.paper->words();
        std::lock_guard<std::mutex> lock(m);
        pastes.push_back({n, go, why, there});
      };
    return o;
  }
  /** (locked) */
  void flow(int from) {
    Way& w = way[from];
    for (auto it = w.queue.begin(); it != w.queue.end() && open;) {
      if (w.held) break;
      if (w.heldData && it->stream == Bulk::Data) {
        ++it;
        continue;
      }
      w.gone += it->record.size() + 4;
      (from ? a : b).x->record(from ? ca : cb, it->stream, std::move(it->record));
      it = w.queue.erase(it);
    }
    if (open && w.below && w.written - w.gone < w.below) w.below = 0, (from ? b : a).x->room(from ? cb : ca, w.gone);
  }
  void hold(int from, bool yes, bool onlyData = false) {
    std::lock_guard<std::mutex> lock(m);
    (onlyData ? way[from].heldData : way[from].held) = yes;
    flow(from);
  }
  /** All that was going on is done (as far as the line lets it). */
  void settle() {
    for (int i = 0; i < 6; i++)
      for (Computer* c : {&a, &b}) on(c->x->loop(), [] {}), on(c->desk, [] {});
  }
  void drive(bool yes = true) {
    if (yes) b.x->controls(cb, true), settle();
    a.x->driving(ca, yes);
    settle();
  }
  uint32_t press(bool plain = false) {
    a.x->paste(ca, ++p, plain);
    return p;
  }
  /** Copied there, and that computer has seen it: what it says of it is on its way. */
  void copyThere(const std::string& words) {
    const int looked = b.paper->looked();
    b.paper->copy(words);
    CHECK(until([&] { return b.paper->looked() > looked; }), "what was copied there is not even looked at: " + words);
    settle();
  }
  size_t done() {
    std::lock_guard<std::mutex> lock(m);
    return pastes.size();
  }
  /** Pressed, and what became of it. */
  Paste paste(bool plain = false, double ms = 5000) {
    const size_t before = done();
    const uint32_t n = press(plain);
    until([&] { return done() > before; }, ms);
    std::lock_guard<std::mutex> lock(m);
    return pastes.size() > before ? pastes.back() : Paste{n, false, "semmi", ""};
  }
  uint64_t talk(int side) {
    std::lock_guard<std::mutex> lock(m);
    return way[side].talk;
  }
  uint64_t data(int side) {
    std::lock_guard<std::mutex> lock(m);
    return way[side].data;
  }
  void say(int side, const Json& j) { // (as anybody could who does not keep to the rules)
    const std::string s = j.dump();
    raw(side, Bulk::Talk, Bytes(s.begin(), s.end()));
  }
  void raw(int side, Bulk::Stream s, Bytes r) { (side ? a : b).x->record(side ? ca : cb, s, std::move(r)); }
};

/* ------------------------------------------------ */

const std::string kWords = "Árvíztűrő tükörfúrógép\nmásodik sor\n\n\t漢字 – 😀👩‍👩‍👧‍👦 „idézet”";

void texts() {
  Computer mac("mac"), pc("windows");
  mac.paper->copy(kWords);
  pc.paper->copy("ami ott volt");
  Session s(mac, pc);
  rest(30);
  CHECK(mac.paper->looked() == 0 && pc.paper->looked() == 0, "before anybody drives, nobody looks at a clipboard");
  CHECK(mac.last("there")["why"].str("") == "control", "… and the other end says why: this device does not control it");

  s.drive();
  CHECK(mac.last("there")["on"].b(false), "it is one clipboard now");
  CHECK(pc.last("with")["on"].b(false) && pc.last("with")["name"].str("") == "Mac", "… and the controlled computer's app knows whose");
  CHECK(until([&] { return pc.paper->words() == kWords; }), "what was copied here is there: every letter, line, sign");
  CHECK(until([&] { return !mac.said("went").empty(); }), "the app hears that it went");
  const Json went = mac.last("went");
  CHECK(went["kind"].str("") == "text" && went["lines"].num() == 4 && !went.has("no") && went["host"].str("") == "gep-1", "… what, and where: " + went.dump());
  CHECK(mac.said("came").empty() && mac.paper->words() == kWords, "it does not come back");
  const uint64_t before = s.talk(0);
  const Paste one = s.paste();
  CHECK(one.go && one.there == kWords, "a paste goes");
  CHECK(s.talk(0) == before, "… without a word: there is nothing new");
  rest(40);
  CHECK(s.done() == 1, "… once");

  // copied there, by its own app
  pc.paper->copy("ott másolva\nkét sor");
  CHECK(until([&] { return mac.paper->words() == "ott másolva\nkét sor"; }), "what is copied there is here");
  CHECK(until([&] { return !mac.said("came").empty(); }) && mac.last("came")["kept"].b(false) && mac.last("came")["lines"].num() == 2, "… and the app hears of it");
  const uint64_t quiet = s.talk(0);
  CHECK(s.paste().go && s.talk(0) == quiet && pc.paper->words() == "ott másolva\nkét sor", "copied there and pasted there: that computer's own business, nothing is sent");
  rest(40);
  CHECK(pc.paper->written().size() == 1, "nothing was written there but the one text (" + std::to_string(pc.paper->written().size()) + ")");

  // the same words again: another copy, as good as any
  for (int k = 0; k < 20; k++) {
    mac.paper->copy("innen " + std::to_string(k));
    const Paste got = s.paste();
    CHECK(got.go && got.there == "innen " + std::to_string(k), "copied here and pasted there, " + std::to_string(k));
    pc.paper->copy("onnan " + std::to_string(k));
    CHECK(until([&] { return mac.paper->words() == "onnan " + std::to_string(k); }), "copied there, " + std::to_string(k));
    s.settle();
  }
  CHECK(pc.paper->written().size() == 21 && mac.paper->written().size() == 21, "one after the other: each went once, none went round");

  // rich text goes with its plain form; a picture beside a text too
  Content rich = text("félkövér");
  rich.html = "<b>félkövér</b>", rich.rtf = "{\\rtf1 {\\b f\\u233?lk\\u246?v\\u233?r}}", rich.picture = png(9000);
  mac.paper->copy(rich);
  CHECK(s.paste().go, "rich text goes");
  const Content there = pc.paper->there();
  CHECK(there.text == rich.text && there.html == rich.html && there.rtf == rich.rtf && there.picture == rich.picture, "… as it was");
  CHECK(mac.last("went")["rich"].b(false), "… and is told as such");
}

/** A Mac asks its user before an app may read what another one copied – but not when a paste was pressed. */
void asks() {
  Computer mac("mac"), pc("windows");
  mac.paper->asks = true;
  mac.paper->copy("titkos-e, nem tudni");
  pc.paper->copy("ami ott volt");
  Session s(mac, pc);
  s.drive();
  rest(30);
  CHECK(mac.paper->looked() == 0 && pc.paper->words() == "ami ott volt", "it is not read while that would ask somebody");
  const Paste one = s.paste();
  CHECK(one.go && one.there == "titkos-e, nem tudni", "a paste reads it, and goes when it is there: " + one.why + " " + one.there);
  mac.paper->shut = true;
  mac.paper->copy("más");
  const Paste no = s.paste();
  CHECK(!no.go && no.why == "closed-here", "not allowed at all: no paste of something else instead (" + no.why + ")");
  CHECK(pc.paper->words() == "titkos-e, nem tudni", "… and nothing changes there");
  mac.paper->shut = false;
  Content own;
  own.other = true;
  mac.paper->copy(own);
  const Paste odd = s.paste();
  CHECK(!odd.go && odd.why == "other", "what only this computer's apps understand: the older one there is not pasted in its place (" + odd.why + ")");
  mac.paper->copy(Content());
  CHECK(s.paste().go, "nothing at all on it: a paste is that computer's own business");
  // the controlled one is a Mac that does not let its app look
  Computer mac2("mac");
  mac2.paper->asks = true;
  mac.paper->copy("más");
  Session t(mac, mac2, "gep-2");
  t.drive();
  mac2.paper->copy("ott");
  CHECK(until([&] { return mac.last("came")["why"].str("") == "closed"; }), "there: something was copied, but its system does not let it be read");
  CHECK(mac.paper->words() == "más", "… what is here stays");
  mac.paper->copy("innen");
  const Paste to = t.paste();
  CHECK(to.go && to.there == "innen", "… and the way there works all the same");
}

/** Both copy; the messages cross. */
void crossing() {
  Computer mac("mac"), pc("windows");
  Session s(mac, pc);
  s.drive();
  // what was copied there while ours was on its way is the newer one
  s.hold(0, true);
  mac.paper->copy("régebbi, innen");
  const size_t before = s.done();
  s.press();
  s.settle();
  pc.paper->copy("újabb, ott");
  CHECK(until([&] { return mac.paper->words() == "újabb, ott"; }), "copied there meanwhile: it comes here");
  s.hold(0, false);
  CHECK(until([&] { return s.done() > before; }), "the paste is let go");
  CHECK(s.pastes.back().go && pc.paper->words() == "újabb, ott", "… and pastes what is there: the late one did not take its place");
  CHECK(mac.last("went")["no"].str("") == "newer", "… and the app knows: " + mac.last("went").dump());
  rest(30);
  CHECK(mac.paper->words() == "újabb, ott" && pc.paper->words() == "újabb, ott", "both have the same");

  // copied here while theirs was on its way: that one is of no use any more, when we are not there to see it
  s.hold(1, true);
  s.copyThere("onnan, lassan");
  s.drive(false);
  mac.paper->copy("itt, közben");
  s.hold(1, false);
  CHECK(until([&] { return mac.last("came")["kept"].isBool() && !mac.last("came")["kept"].b(true); }), "it came late: it does not take the place of what was copied here since");
  CHECK(mac.paper->words() == "itt, közben", "…");
  // … and nothing was copied here since: it is still what the hand copied last
  s.drive(true);
  s.settle();
  s.hold(1, true);
  s.copyThere("Ctrl+C, és már kint is vagyok");
  s.drive(false);
  s.hold(1, false);
  CHECK(until([&] { return mac.paper->words() == "Ctrl+C, és már kint is vagyok"; }), "copied there, and the window left at once: it is here");

  // copied twice before the first was there: only the last is pasted
  s.drive(true);
  s.hold(0, true);
  mac.paper->copy("első");
  const size_t two = s.done();
  s.press();
  s.settle();
  mac.paper->copy("második");
  s.press();
  s.settle();
  s.hold(0, false);
  CHECK(until([&] { return s.done() >= two + 2; }), "both pastes are answered");
  CHECK(!s.pastes[two].go && s.pastes[two].why == "again" && s.pastes[two + 1].go && s.pastes[two + 1].there == "második", "copied twice, pressed twice in a hurry: the last one is pasted, once");
}

/** Only the one that is driven, only while it is driven. */
void onlyWhile() {
  Computer mac("mac"), pc("windows"), other("windows");
  pc.paper->copy("pc"), other.paper->copy("másik pc");
  Session s(mac, pc, "gep-1"), t(mac, other, "gep-2");
  t.b.x->controls(t.cb, true); // (both may; only one has the keyboard)
  t.settle();
  s.drive();
  mac.paper->copy("a vezetetté");
  CHECK(s.paste().go && pc.paper->words() == "a vezetetté", "it goes to the computer that is driven");
  s.drive(false);
  const int looked = mac.paper->looked();
  mac.paper->copy("jelszavam-nem-ide-tartozik");
  rest(60);
  s.settle();
  CHECK(mac.paper->looked() == looked, "while nothing is driven the clipboard here is not looked at");
  CHECK(pc.paper->words() == "a vezetetté" && other.paper->words() == "másik pc", "… and what is copied here goes nowhere");
  mac.paper->copy("a másiké");
  t.drive();
  CHECK(until([&] { return other.paper->words() == "a másiké"; }), "the other window: now to that one");
  CHECK(pc.paper->words() == "a vezetetté", "… only");
  // what was copied on one goes to the other when that is driven
  t.drive(false);
  s.drive();
  pc.paper->copy("az elsőről");
  CHECK(until([&] { return mac.paper->words() == "az elsőről"; }), "copied on the first");
  s.drive(false);
  t.drive();
  CHECK(until([&] { return other.paper->words() == "az elsőről"; }), "… pasted on the second");
  CHECK(t.paste().go, "…");

  // who does not control it any more hears nothing of what is copied there
  s.b.x->controls(s.cb, false);
  s.settle();
  const uint64_t told = s.talk(1);
  const int there = pc.paper->looked();
  pc.paper->copy("csak a gazdájáé");
  rest(60);
  CHECK(s.talk(1) == told && pc.paper->looked() == there, "control ended: what its owner copies is not even looked at");
  mac.paper->copy("nem ér oda");
  const Paste p = s.paste();
  CHECK(p.go && pc.paper->words() == "csak a gazdájáé", "… and nothing from here gets there (a V would be that computer's own)");
}

void pictures() {
  Computer mac("mac"), pc("windows");
  pc.paper->copy("régi");
  Session s(mac, pc);
  s.drive();
  Content shot;
  shot.picture = png(9u << 20, 2560, 1440);
  s.hold(0, true, true); // (the contents wait, what is said does not: a slow line)
  mac.paper->copy(shot);
  const size_t before = s.done();
  s.press();
  CHECK(until([&] { return pc.paper->written().size() == 1; }), "a big one is on its way: the old one is not there to be pasted in its place");
  CHECK(pc.paper->words().empty(), "… it is empty meanwhile");
  rest(30);
  CHECK(s.done() == before, "the paste waits");
  s.hold(0, false, true);
  CHECK(until([&] { return s.done() > before; }) && s.pastes.back().go, "… and goes when all of it is there");
  CHECK(pc.paper->there().picture == shot.picture, "9 MB, every byte");
  CHECK(mac.last("went")["kind"].str("") == "image" && mac.last("went")["width"].num() == 2560, "… told as the picture it is");
  const auto log = pc.paper->written();
  CHECK(log.size() == 2 && log[1] == "picture", "… written once");

  // from there
  shot.picture = png(3u << 20, 1920, 1080, 5);
  pc.paper->copy(shot);
  CHECK(until([&] { return mac.paper->there().picture == shot.picture; }), "a picture from there");
  CHECK(until([&] { return mac.last("came")["bytes"].num() == double(shot.picture.size()); }), "…");

  // replaced on its way: only the last one arrives
  Content a, b;
  a.picture = png(6u << 20, 800, 600, 7), b.picture = png(6u << 20, 801, 601, 8);
  s.hold(0, true, true);
  mac.paper->copy(a);
  s.press();
  s.settle();
  mac.paper->copy(b);
  s.press();
  s.settle();
  const size_t wrote = pc.paper->written().size();
  const size_t was = s.done();
  s.hold(0, false, true);
  CHECK(until([&] { return pc.paper->there().picture == b.picture; }), "the second one is there");
  CHECK(until([&] { return s.done() > was; }) && s.pastes.back().go, "… and pasted");
  size_t of = 0;
  const auto all = pc.paper->written();
  for (size_t i = wrote; i < all.size(); i++) of += all[i] == "picture";
  CHECK(of == 1, "the first never was");

  // more than goes over
  Content big;
  big.picture = png(clip::kMost + 1000, 9000, 9000);
  mac.paper->copy(big);
  const Paste no = s.paste();
  CHECK(!no.go && no.why == "big", "too big for a clipboard: no paste of what was there before (" + no.why + ")");
  big.text = "van szövege is";
  mac.paper->copy(big);
  const Paste yes = s.paste();
  CHECK(yes.go && yes.there == "van szövege is" && pc.paper->there().picture.empty(), "… what fits of it goes");
}

/** Cut off on its way; and what is left of it. */
void breaks() {
  Computer mac("mac"), pc("windows");
  pc.paper->copy("régi");
  Content shot;
  shot.picture = png(5u << 20);
  {
    Session s(mac, pc);
    s.drive();
    s.hold(0, true, true);
    mac.paper->copy(shot);
    s.press();
    s.settle();
    s.cut();
    rest(20);
    CHECK(s.done() == 0, "the connection ends: the paste does not take place, and nobody is told any more (key_gate.h: its control is over)");
  }
  CHECK(mac.paper->there().picture == shot.picture, "what was copied is still here");
  {
    Session s(mac, pc); // (another connection)
    s.drive();
    CHECK(until([&] { return pc.paper->there().picture == shot.picture; }), "in the next connection it goes again");
    CHECK(s.paste().go, "…");
    // from there, cut off
    mac.forget();
    s.hold(1, true, true);
    Content other;
    other.picture = png(4u << 20, 100, 100, 9);
    pc.paper->copy(other);
    CHECK(until([&] { return mac.paper->there().picture.empty(); }), "one from there is on its way: what was here is not pasted for it");
    // the first piece only
    {
      std::lock_guard<std::mutex> lock(s.m);
      auto& q = s.way[1].queue;
      for (auto it = q.begin(); it != q.end(); ++it)
        if (it->stream == Bulk::Data) {
          mac.x->record(s.ca, it->stream, std::move(it->record));
          q.erase(it);
          break;
        }
    }
    s.settle();
    s.cut();
    CHECK(until([&] { return mac.last("came")["kind"].str("") == "broken"; }), "cut off: the app is told");
    CHECK(pc.paper->there().picture == other.picture, "… and the source is as it was");
  }
}

void hidden() {
  Computer mac("mac", "", 400), pc("windows", "", 400);
  pc.paper->copy("ami ott volt");
  Session s(mac, pc);
  Content secret = text("Tit0k!");
  secret.hidden = true;
  mac.paper->copy(secret);
  s.drive();
  rest(30);
  CHECK(pc.paper->words() == "ami ott volt", "a password is not sent only because the window is in front");
  const Paste one = s.paste();
  CHECK(one.go && one.there == "Tit0k!" && pc.paper->there().hidden, "pasted, it goes – with the mark that nobody keeps it");
  CHECK(until([&] { return pc.paper->words().empty(); }, 2000), "… and does not stay there");
  CHECK(mac.paper->words() == "Tit0k!", "… here it is that app's own business");
  rest(30);
  CHECK(mac.said("came").empty(), "that it was taken away there is nobody's copy");
  CHECK(s.paste().go, "(a paste after that is that computer's own: empty)");
  // not what was copied there since
  secret.text = "masik-Tit0k";
  mac.paper->copy(secret);
  CHECK(s.paste().go, "another one");
  pc.paper->copy("fontos, ott másolva");
  rest(600);
  CHECK(pc.paper->words() == "fontos, ott másolva", "what was copied there since stays");
  // from there
  secret.text = "onnan-Tit0k";
  pc.paper->copy(secret);
  CHECK(until([&] { return mac.paper->words() == "onnan-Tit0k"; }) && mac.paper->there().hidden, "one from there, marked too");
  CHECK(until([&] { return mac.paper->words().empty(); }, 2000), "… and gone here after a while");
  CHECK(pc.paper->words() == "onnan-Tit0k", "… there it is that app's own");
}

void rights() {
  Computer mac("mac"), pc("windows");
  pc.paper->copy("a gazdájáé");
  Session s(mac, pc, "gep-1", false);
  mac.paper->copy("innen");
  s.drive();
  CHECK(mac.last("there")["why"].str("") == "off", "its owner has not switched it on: that is said");
  const int looked = pc.paper->looked();
  Paste p = s.paste();
  CHECK(p.go && pc.paper->words() == "a gazdájáé", "a V is that computer's own");
  pc.paper->copy("nem mondja meg");
  rest(40);
  CHECK(pc.paper->looked() == looked && mac.paper->words() == "innen", "… and what is copied there is not looked at");
  // one that does not keep to the rules
  s.say(0, Json::object().set("clip", "set").set("n", 5).set("base", 0).set("text", "betolakodó"));
  s.say(0, Json::object().set("clip", "get").set("p", 3));
  s.say(0, Json::object().set("clip", "into").set("p", 3));
  s.say(0, Json::object().set("clip", "paste").set("p", 3).set("n", 0).set("plain", true));
  s.settle();
  CHECK(pc.paper->words() == "nem mondja meg" && pc.paper->looked() == looked, "asked for all the same: nothing is written, nothing is read");
  pc.x->policy(Json::object().set("files", false).set("clipboard", true));
  s.settle();
  CHECK(until([&] { return pc.paper->words() == "innen"; }), "switched on while it is driven: from now on it is one");
  // … and off again in the middle of a paste
  s.hold(0, true);
  mac.paper->copy("már nem");
  const size_t before = s.done();
  s.press();
  s.settle();
  pc.x->policy(Json::object().set("files", false).set("clipboard", false));
  CHECK(until([&] { return s.done() > before; }) && !s.pastes.back().go && s.pastes.back().why == "closed", "switched off meanwhile: the paste does not take place");
  s.hold(0, false);
  s.settle();
  rest(20);
  CHECK(pc.paper->words() == "innen", "… and what was on its way is not taken any more");
  // this device's own switch
  pc.x->policy(Json::object().set("files", false).set("clipboard", true));
  s.settle();
  until([&] { return pc.paper->words() == "már nem"; });
  mac.x->ask(Json::object().set("do", "clip").set("use", false));
  s.settle();
  mac.paper->copy("enyém");
  CHECK(s.paste().go && pc.paper->words() == "már nem", "switched off here: a paste is only a paste there");
  CHECK(mac.last("there")["why"].str("") == "yours" && mac.state() != "on" && !pc.last("with")["on"].b(true), "… the other computer knows, too: its owner is not told any more that it is one");
  const int before2 = pc.paper->looked();
  const uint64_t quiet = s.talk(1), still = s.data(1);
  pc.paper->copy("tiéd");
  rest(40);
  CHECK(mac.paper->words() == "enyém" && pc.paper->looked() == before2 && s.talk(1) == quiet && s.data(1) == still, "… and what is copied there is not even looked at");
  mac.x->ask(Json::object().set("do", "clip").set("use", true));
  s.settle();
  CHECK(mac.last("there")["on"].b(false) && pc.last("with")["on"].b(false), "on again: told, and answered");
  CHECK(until([&] { return pc.paper->words() == "enyém"; }), "… it begins as it does when a computer is driven: with what is here");
  mac.paper->copy("megint közös");
  CHECK(s.paste().go && pc.paper->words() == "megint közös", "… and goes on like that");
  pc.paper->copy("onnan is");
  CHECK(until([&] { return mac.paper->words() == "onnan is"; }), "… both ways");
  { // one that is opened while it is off, and hears of it before it is driven
    mac.x->ask(Json::object().set("do", "clip").set("use", false));
    Computer other("windows");
    Session t(mac, other, "gep-5");
    t.drive();
    const int looked = other.paper->looked();
    other.paper->copy("az övé");
    rest(40);
    CHECK(other.paper->looked() == looked && mac.paper->words() == "onnan is" && t.paste().go, "a computer that is reached while it is off: the same");
    t.cut();
    mac.x->ask(Json::object().set("do", "clip").set("use", true));
    s.settle();
  }
  // no clipboard at all at the other end (its app knows none)
  Computer old("windows");
  old.x.reset(new Exchange(files::Setup(), [](const Json&) {}));
  Session t(mac, old, "gep-9");
  t.drive();
  CHECK(mac.last("there")["why"].str("") == "none" && t.paste().go, "a computer without one: said, and a paste is a key");
  // the app asks how it is
  mac.forget();
  mac.x->ask(Json::object().set("do", "state"));
  s.settle();
  CHECK(mac.said("there").size() == 2, "the app can ask for all of it again");
}

void plain() {
  Computer mac("mac"), pc("windows");
  Session s(mac, pc);
  s.drive();
  Content rich = text("csak a szöveg");
  rich.html = "<h1>csak a szöveg</h1>", rich.rtf = "{\\rtf1 csak}";
  mac.paper->copy(rich);
  Paste p = s.paste(true);
  Content there = pc.paper->there();
  CHECK(p.go && there.text == "csak a szöveg" && there.html.empty() && there.rtf.empty(), "as plain text: only that is there");
  CHECK(mac.paper->there().html == rich.html, "… here it is as it was");
  // … also when it was copied there
  pc.paper->copy(rich);
  p = s.paste(true);
  there = pc.paper->there();
  CHECK(p.go && there.text == "csak a szöveg" && there.html.empty(), "copied there, too");
  Content shot;
  shot.picture = png(5000);
  mac.paper->copy(shot);
  p = s.paste(true);
  CHECK(!p.go && p.why == "notext", "a picture has none: nothing is pasted (" + p.why + ")");
  CHECK(pc.paper->there().picture == shot.picture, "… and stays there as it is");
}

void copiedFiles() {
  const fs::path top = testFolder();
  auto s8 = [](const fs::path& p) { return p.u8string(); };
  const fs::path here = top / fs::u8path("itt"), shared = top / fs::u8path("Megosztott ő"), readOnly = top / "csak-innen", outside = top / "titkos";
  for (const fs::path& p : {here / fs::u8path("mappa/mély"), shared / fs::u8path("Képek/üres"), readOnly, outside, top / "n0", top / "n1"}) fs::create_directories(p);
  put(here / fs::u8path("levél.txt"), "tartalom"), put(here / fs::u8path("mappa/mély/másik.txt"), "mélyen");
  put(shared / fs::u8path("Képek/nyár.jpg"), "kép"), put(shared / fs::u8path("Képek/tél.jpg"), "másik kép"), put(readOnly / "innen.txt", "innen"), put(outside / "jelszavak.txt", "nem");
  {
    Computer mac("mac", s8(top / "n0")), pc("windows", s8(top / "n1"));
    Session s(mac, pc);
    Json places = Json::array();
    places.push(Json::object().set("id", "p").set("name", "Megosztott").set("path", s8(shared)).set("read", true).set("write", true));
    places.push(Json::object().set("id", "r").set("name", "Csak innen").set("path", s8(readOnly)).set("read", true).set("write", false));
    const Json policy = Json::object().set("places", places).set("clipboard", true);
    pc.x->policy(Json(policy).set("files", true));
    s.drive();
    until([&] { return !mac.said("there", "files").empty() && mac.said("there", "files").back()["files"].b(false); });

    // here copied, there pasted: into the folder that is open there
    Content some;
    some.files = {s8(here / fs::u8path("levél.txt")), s8(here / "mappa")};
    mac.paper->copy(some);
    pc.paper->open(s8(shared / fs::u8path("Képek")));
    Paste p = s.paste();
    CHECK(!p.go && p.why == "files", "files are not pasted by a key, they are copied: " + p.why);
    CHECK(until([&] { return fs::exists(shared / fs::u8path("Képek/mappa/mély/másik.txt")) && fs::exists(shared / fs::u8path("Képek/levél.txt")); }), "… into the folder in front, all of them");
    const Json into = mac.last("into");
    CHECK(into["count"].num() == 2 && into["name"].str("") == fs::u8path("Képek").u8string() && !into.has("no"), "… the app is told where: " + into.dump());
    CHECK(until([&] { return !mac.said("made", "files").empty(); }) && mac.said("made", "files").back()["ask"].str("") == "clip", "… it is a transfer like any other");
    CHECK(pc.paper->written().empty(), "… and that computer's clipboard has nothing to do with it");
    {
      std::lock_guard<std::mutex> lock(s.m);
      bool told = false;
      for (const std::string& t : s.talked[0]) told = told || t.find(s8(here)) != std::string::npos || t.find("levél") != std::string::npos;
      CHECK(!told, "the clipboard does not tell what the files here are called, nor where they are");
    }

    const struct {
      fs::path at;
      const char* why;
      const char* name;
    } cases[] = {{fs::path(), "front", ""}, {outside, "outside", "titkos"}, {readOnly, "denied", "csak-innen"}, {shared / "nincs", "missing", "nincs"}};
    for (const auto& c : cases) {
      pc.paper->open(c.at.empty() ? "" : s8(c.at));
      mac.forget();
      p = s.paste();
      const Json no = mac.last("into");
      CHECK(!p.go && no["no"].str("") == c.why && no["name"].str("") == c.name, std::string("a folder that is not for it: ") + c.why + " – " + no.dump());
      CHECK(mac.said("made", "files").empty(), "… nothing is copied");
    }
    if (link(outside, shared / "kifele")) {
      pc.paper->open(s8(shared / "kifele"));
      p = s.paste();
      CHECK(mac.last("into")["no"].str("") == "link", "… nor through a link out of it: " + mac.last("into").dump());
    }
    CHECK(fs::exists(outside / "jelszavak.txt") && std::distance(fs::directory_iterator(outside), fs::directory_iterator()) == 1, "… nothing got there");
    pc.x->policy(Json(policy).set("files", false));
    pc.paper->open(s8(shared));
    p = s.paste();
    CHECK(mac.last("into")["no"].str("") == "off", "files switched off by the owner: " + mac.last("into").dump());
    pc.x->policy(Json(policy).set("files", true));
    s.settle();

    // there copied
    mac.forget();
    some.files = {s8(shared / fs::u8path("Képek/nyár.jpg")), s8(shared / fs::u8path("Képek/tél.jpg")), s8(shared / fs::u8path("Képek/üres")), s8(readOnly / "innen.txt"), s8(outside / "jelszavak.txt"), s8(shared / "kifele"), s8(shared / "nincs.txt")};
    pc.paper->copy(some);
    CHECK(until([&] { return !mac.said("came").empty(); }), "files copied there are told here");
    const Json came = mac.last("came");
    CHECK(came["kind"].str("") == "files" && came["count"].num() == 4 && came["outside"].num() == 3 && came["folders"].num() == 1 && came["kept"].b(false), "… how many, and how many are not for us: " + came.dump());
    CHECK(came.dump().find("jelszavak") == std::string::npos && came.dump().find(s8(top)) == std::string::npos, "… no path, and no name of what is outside");
    CHECK(mac.paper->there().sign && mac.paper->there().files.empty(), "… this clipboard has only their sign");
    size_t groups = 0;
    for (const Json& g : came["files"].items()) {
      groups++;
      mac.x->ask(Json::object().set("do", "get").set("ask", double(groups)).set("host", "gep-1").set("place", g.items()[0]).set("way", g.items()[1]).set("names", g.items()[2]).set("to", s8(here)));
    }
    CHECK(groups == 2 && until([&] { return fs::exists(here / fs::u8path("nyár.jpg")) && fs::exists(here / fs::u8path("tél.jpg")) && fs::exists(here / "innen.txt") && fs::is_directory(here / fs::u8path("üres")); }), "… and they can be had as they were told");
    const uint64_t quiet = s.talk(0);
    CHECK(s.paste().go && s.talk(0) == quiet, "copied there and pasted there: that computer copies them itself");

    // files here, and then the window is taken: the app may tell that a paste would copy them
    s.drive(false);
    some.files = {s8(here / fs::u8path("levél.txt"))};
    mac.paper->copy(some);
    s.drive();
    CHECK(until([&] { return mac.last("here")["count"].num() == 1; }), "files copied here: the app hears that a paste would copy them");
    // too many to be told
    some.files.assign(6000, s8(shared / fs::u8path("Képek/nyár.jpg")));
    pc.paper->copy(some);
    CHECK(until([&] { return mac.last("came")["why"].str("") == "many"; }), "thousands of them: only that");
  }
  away(top);
}

/** Copied there, pasted here – in this computer's own file manager. */
void fetched() {
  const fs::path top = testFolder(), shared = top / fs::u8path("Közös ő"), notes = top / "n0";
  for (const fs::path& p : {notes, top / "n1"}) fs::create_directories(p);
  put(shared / fs::u8path("nyár.jpg"), "kép"), put(shared / fs::u8path("mappa/mély/másik.txt"), "mélyen"), put(shared / fs::u8path("mappa/üres.txt"), "");
  put(shared / fs::u8path("nagy mappa/benne.bin"), std::string(66u << 20, 'x')), put(top / "titkos.txt", "nem");
  // what an app that ended left there: too old, a link in it is not followed; one of today stays
  put(notes / "paste/regi/V/a/b.txt", "x"), put(notes / "paste/mai/V/a.txt", "x"), put(top / "kint/marad.txt", "x");
  link(top / "kint", notes / "paste/regi/V/ki");
  fs::last_write_time(notes / "paste/regi", fs::file_time_type::clock::now() - std::chrono::hours(50));
  auto s8 = [](const fs::path& p) { return p.u8string(); };
  auto folders = [&] { return fs::exists(notes / "paste") ? std::distance(fs::directory_iterator(notes / "paste"), fs::directory_iterator()) : 0; };
  {
    Computer mac("mac", s8(notes)), pc("windows", s8(top / "n1"));
    Session s(mac, pc);
    Json places = Json::array();
    places.push(Json::object().set("id", "p").set("name", "Közös").set("path", s8(shared)).set("read", true).set("write", true));
    pc.x->policy(Json::object().set("places", places).set("clipboard", true).set("files", true));
    s.drive();
    until([&] { return !mac.said("there", "files").empty() && mac.said("there", "files").back()["files"].b(false); });
    CHECK(!fs::exists(notes / "paste/regi") && fs::exists(notes / "paste/mai/V/a.txt") && fs::exists(top / "kint/marad.txt"), "what was left there days ago is gone, and only that");

    auto copyThere = [&](std::vector<fs::path> all) {
      mac.forget();
      Content c;
      for (const fs::path& p : all) c.files.push_back(s8(p));
      pc.paper->copy(c);
      return until([&] { return !mac.said("came").empty(); });
    };
    CHECK(copyThere({shared / fs::u8path("nyár.jpg"), shared / "mappa", top / "titkos.txt"}), "copied there");
    s.settle();
    CHECK(mac.said("made", "files").empty() && mac.paper->there().sign, "while the other computer is driven, nothing comes by itself");
    s.drive(false);
    CHECK(until([&] { return !mac.said("fetched").empty(); }), "its user turns to this one: they come");
    Content c = mac.paper->there();
    CHECK(c.files.size() == 2 && !c.sign && !mac.last("fetched").has("no") && mac.last("fetched")["count"].num() == 2, "… and are on this clipboard: " + mac.last("fetched").dump());
    if (c.files.size() == 2) {
      const fs::path in = fs::u8path(c.files[0]).parent_path();
      CHECK(in.filename() == fs::u8path("Vágólap") && in.parent_path().parent_path() == notes / "paste", "… from a folder of ours: " + s8(in));
      CHECK(has(in / fs::u8path("nyár.jpg")) == "kép" && has(in / fs::u8path("mappa/mély/másik.txt")) == "mélyen" && fs::exists(in / fs::u8path("mappa/üres.txt")), "… all of them, whole");
    }
    s.drive();
    const uint64_t quiet = s.talk(0);
    CHECK(s.paste().go && s.talk(0) == quiet && mac.said("into").empty(), "pasted there after all: that computer copies its own");

    // something is copied here while they are on their way: that is what is pasted here
    s.hold(1, true, true);
    copyThere({shared / fs::u8path("nyár.jpg")});
    s.drive(false);
    until([&] { return !mac.said("made", "files").empty(); });
    mac.paper->copy("itt másolt");
    s.hold(1, false, true);
    CHECK(until([&] { return !mac.said("fetched").empty(); }) && mac.last("fetched")["no"].str("") == "newer" && mac.paper->words() == "itt másolt", "something newer from here stays: " + mac.last("fetched").dump());
    CHECK(until([&] { return folders() == 2; }), "… and they are removed again");

    // how much is in a folder is known only when it is looked into: too much does not come by itself, and nothing of it is left
    s.drive();
    copyThere({shared / "nagy mappa"});
    CHECK(mac.last("came")["bytes"].str("") == "0" && mac.last("came")["folders"].num() == 1, "a folder: its size is not known yet");
    s.drive(false);
    CHECK(until([&] { return !mac.said("fetched").empty(); }) && mac.last("fetched")["no"].str("") == "big" && mac.paper->there().sign, "a folder with too much in it: " + mac.last("fetched").dump());
    CHECK(until([&] { return folders() == 2; }), "… nothing of it stays");
    CHECK(until([&] {
            const auto all = mac.said("transfers", "files");
            if (all.empty()) return false;
            for (const Json& t : all.back()["list"].items())
              if (t["state"].str("") != "done") return false;
            return true;
          }), "… nor in the list of transfers");
    s.drive();
    copyThere({shared / fs::u8path("nagy mappa/benne.bin")});
    s.drive(false);
    s.settle();
    CHECK(mac.said("made", "files").empty() && mac.said("fetched").empty(), "a big file: only told, never fetched unasked");

    // switched off on the way, here or there: they do not appear on the clipboard any more, and nothing of them stays
    for (const bool here : {true, false}) {
      s.drive();
      s.hold(1, true, true);
      CHECK(copyThere({shared / fs::u8path("nyár.jpg")}), "copied there once more");
      s.drive(false);
      until([&] { return !mac.said("made", "files").empty(); });
      auto turn = [&](bool on) {
        if (here) mac.x->ask(Json::object().set("do", "clip").set("use", on));
        else pc.x->policy(Json::object().set("places", places).set("clipboard", on).set("files", true));
        s.settle();
      };
      turn(false);
      CHECK(until([&] { return !mac.said("fetched").empty(); }) && mac.last("fetched")["no"].str("") == "closed", std::string(here ? "switched off here" : "switched off there") + ": they do not come");
      s.hold(1, false, true);
      rest(40);
      CHECK(mac.paper->there().files.empty() && until([&] { return folders() == 2; }), "… and nothing of them is left");
      turn(true);
    }

    // the connection ends on the way
    s.drive();
    s.hold(1, true, true);
    copyThere({shared / fs::u8path("nyár.jpg")});
    s.drive(false);
    until([&] { return !mac.said("made", "files").empty(); });
    s.cut();
    CHECK(until([&] { return !mac.said("fetched").empty(); }) && mac.last("fetched")["no"].str("") == "closed" && until([&] { return folders() == 2; }), "the connection ends on the way: nothing stays");
    // its user does not want one clipboard: nothing comes
    mac.x->ask(Json::object().set("do", "clip").set("use", false));
    Session t(mac, pc);
    pc.x->policy(Json::object().set("places", places).set("clipboard", true).set("files", true));
    t.drive();
    mac.forget();
    Content one;
    one.files = {s8(shared / fs::u8path("nyár.jpg"))};
    pc.paper->copy(one);
    rest(50);
    t.drive(false);
    t.settle();
    CHECK(mac.said("made", "files").empty() && mac.said("came").empty(), "switched off here: nothing comes");
  }
  away(top);
}

void hostile() {
  struct Names { // (with anything in them, until all of it is over)
    Names() { hostileNow = true; }
    ~Names() { hostileNow = false; }
  } names;
  Computer mac("mac"), pc("windows");
  mac.paper->copy("innen");
  pc.paper->copy("onnan");
  Session s(mac, pc);
  s.drive();
  CHECK(until([&] { return pc.paper->words() == "innen"; }), "(the two are connected)");
  s.settle();
  const size_t written = pc.paper->written().size();
  auto rec = [](uint32_t n, uint32_t at, uint32_t total, const Bytes& body, uint8_t what = 5) {
    Bytes r(20 + body.size());
    r[0] = what;
    putU32(&r[4], n), putU32(&r[12], at), putU32(&r[16], total);
    if (!body.empty()) std::memcpy(&r[20], body.data(), body.size());
    return r;
  };
  auto whole = [&](uint32_t n, const Json& head, const std::string& body) {
    const std::string h = head.dump();
    Bytes b(4 + h.size() + body.size());
    putU32(b.data(), uint32_t(h.size()));
    std::memcpy(&b[4], h.data(), h.size());
    if (!body.empty()) std::memcpy(&b[4 + h.size()], body.data(), body.size());
    return rec(n, 0, uint32_t(b.size()), b);
  };
  const Json head = Json::object().set("clip", "set").set("base", 0);
  auto parts = [](std::initializer_list<std::pair<const char*, const char*>> all) {
    Json p = Json::array();
    for (const auto& one : all) p.push(Json::array().push(one.first).push(one.second));
    return p;
  };
  for (int side : {0, 1}) {
    const uint32_t n = 1000000;
    s.raw(side, Bulk::Data, Bytes(3, 5));
    s.raw(side, Bulk::Data, rec(n, 0, 0, {}));
    s.raw(side, Bulk::Data, rec(n, 0, 0xffffffffu, Bytes(100, 1)));                                                       // (as if it were 4 GB)
    s.raw(side, Bulk::Data, rec(n, 5, 200, Bytes(100, 1)));                                                               // (from the middle)
    s.raw(side, Bulk::Data, rec(n, 0, 200, Bytes(100, 1))), s.raw(side, Bulk::Data, rec(n + 1, 100, 200, Bytes(100, 1))); // (two mixed)
    s.raw(side, Bulk::Data, rec(n, 0, 200, Bytes(100, 1))), s.raw(side, Bulk::Data, rec(n, 100, 300, Bytes(100, 1)));     // (its size changes)
    s.raw(side, Bulk::Data, rec(n, 0, 100, Bytes(200, 1)));                                                               // (more than it said)
    s.raw(side, Bulk::Data, rec(n, 0, 100, Bytes(100, 0xff)));                                                            // (its head as long as the world)
    s.raw(side, Bulk::Data, whole(n, Json(head).set("n", 7).set("parts", parts({{"text", "3"}})), "abc"));                // (another number inside)
    s.raw(side, Bulk::Data, whole(n, Json(head).set("n", n).set("parts", parts({{"text", "30"}})), "abc"));               // (longer than there is)
    s.raw(side, Bulk::Data, whole(n, Json(head).set("n", n).set("parts", parts({{"text", "18446744073709551615"}, {"html", "4"}})), "abc"));
    s.raw(side, Bulk::Data, whole(n, Json(head).set("n", n).set("parts", parts({{"text", "-3"}})), "abc"));
    s.raw(side, Bulk::Data, whole(n, Json(head).set("n", n).set("parts", Json("nem lista")), "abc"));
    s.raw(side, Bulk::Data, whole(n, Json(head).set("n", n).set("parts", parts({{"text", "2"}})), "abc"));                // (something is left over)
    for (const char* bad : {"\xff\xfe", "\xc0\xaf", "\xed\xa0\x80"}) s.say(side, Json(head).set("n", n + 2).set("text", bad)); // (no text: half a letter …)
    s.say(side, Json(head).set("n", n + 2).set("text", std::string("a\0b", 3)));
    for (const Json& odd : {Json(), Json(-5), Json(1e300), Json(1e6 + 0.5), Json("7"), Json(0)}) s.say(side, Json(head).set("n", odd).set("text", "x"));
    s.say(side, Json::object().set("clip", Json::object()));
    s.say(side, Json::object().set("clip", "ismeretlen").set("n", 3));
    s.say(side, Json::object().set("clip", "coming"));
    s.say(side, Json::object().set("clip", "have").set("n", 4e9));
    s.say(side, Json::object().set("clip", "ready").set("p", 12345));
    s.say(side, Json::object().set("clip", "paste").set("p", 0));
    s.say(side, Json::object().set("clip", "into").set("p", 77).set("place", "p").set("way", Json::array().push("..").push("..")));
  }
  s.settle();
  CHECK(pc.paper->written().size() == written && pc.paper->words() == "innen", "none of it gets onto the clipboard there");
  CHECK(mac.paper->words() == "innen" && s.done() == 0, "… nor here, and no paste goes for it");
  // pictures that are none, or would be too big to look into
  const Json image = parts({{"picture", "5000"}});
  Bytes bomb = png(5000, 60000, 60000), none(5000, 7), zero = png(5000, 0, 10);
  uint32_t n = 1000100;
  for (const Bytes& b : {bomb, none, zero}) {
    n++;
    s.raw(0, Bulk::Data, whole(n, Json(head).set("n", n).set("parts", image), std::string(b.begin(), b.end())));
  }
  s.settle();
  CHECK(pc.paper->written().size() == written, "a picture of 3600 million dots, one that is none, one without a height: not taken");
  // … and the honest one after all that
  mac.paper->copy("rendes");
  s.say(0, Json(head).set("n", 5).set("text", "régi szám"));
  s.settle();
  CHECK(pc.paper->words() == "innen", "an old number is not taken either");
  // (its numbers were driven up above: a new connection starts anew)
  s.cut();
  Session t(mac, pc);
  t.drive();
  CHECK(t.paste().go && pc.paper->words() == "rendes", "an honest one goes on as if nothing had been");
}

/** What a paste costs; and that it does not wait for the files' thread. */
void quick() {
  Computer mac("mac"), pc("windows");
  mac.paper->copy("innen");
  Session s(mac, pc);
  s.drive();
  until([&] { return !mac.said("went").empty(); });
  std::vector<double> took;
  for (int k = 0; k < 300; k++) {
    const double from = nowMs();
    const size_t before = s.done();
    s.press();
    while (s.done() == before && nowMs() - from < 1000) std::this_thread::yield();
    took.push_back(nowMs() - from);
  }
  std::sort(took.begin(), took.end());
  std::printf("  egy V, amikor nincs új a vágólapon: p50 %.3f ms, p99 %.3f ms\n", took[150], took[296]);
  CHECK(took[150] < 5, "nothing new: it goes at once");
  mac.x->loop().post([] { rest(600); }); // (a piece of a file goes to a disk that takes its time)
  const double from = nowMs();
  CHECK(s.paste().go && nowMs() - from < 300, "… also while a file is being written: " + std::to_string(nowMs() - from) + " ms");
  // another app has the clipboard open for a moment
  pc.paper->busy = 3;
  pc.paper->copy("türelem");
  CHECK(until([&] { return mac.paper->words() == "türelem"; }), "somebody else had it open: looked at again");
  // … and one that lets nobody write
  pc.paper->stuck = true;
  mac.paper->copy("nem kerül oda");
  const Paste p = s.paste();
  CHECK(mac.last("went")["no"].str("") == "board", "it could not be put there: said (" + mac.last("went").dump() + ", " + p.why + ")");
  CHECK(!p.go, "… and what is there instead is not pasted for it");
  pc.paper->stuck = false;
}

/** Asked for: the way of a phone, whose clipboard may only be written when its user touches something. */
void asked() {
  Computer phone("ios"), pc("windows");
  phone.paper->copy("telefoné");
  pc.paper->copy("régóta ott van");
  Session s(phone, pc);
  s.b.x->controls(s.cb, true);
  s.settle();
  phone.x->ask(Json::object().set("do", "clip").set("get", true).set("host", "gep-1"));
  CHECK(until([&] { return phone.last("came")["asked"].b(false); }), "what is there comes when it is asked for, however old");
  CHECK(phone.paper->words() == "régóta ott van" && phone.last("came")["kept"].b(false), "…");
  phone.forget();
  pc.paper->copy(Content());
  phone.x->ask(Json::object().set("do", "clip").set("get", true).set("host", "gep-1"));
  CHECK(until([&] { return !phone.said("came").empty() && phone.last("came")["asked"].b(false); }) && phone.last("came")["kind"].str("") == "other", "nothing on it: said, too");
  CHECK(phone.paper->words() == "régóta ott van", "… and what is here stays");
}

/** Both copy, paste, leave and come back in any order over a line that stops and goes: in the end both have the one that was
 *  copied last (there, when it crossed), and nothing went round. */
void anyOrder(int rounds, unsigned seed) {
  std::mt19937 rnd(seed);
  size_t differ = 0, wrongPastes = 0, round = 0, most = 0;
  for (int r = 0; r < rounds; r++) {
    Computer mac("mac"), pc("windows");
    Session s(mac, pc);
    s.drive();
    bool driving = true;
    int copies = 0;
    for (int k = 0; k < 25; k++) {
      switch (rnd() % 9) {
        case 0: case 1: mac.paper->copy("m" + std::to_string(k)), copies++; break;
        case 2: case 3: pc.paper->copy("p" + std::to_string(k)), copies++; break;
        case 4: if (driving) s.press(); break;
        case 5: s.hold(int(rnd() % 2), rnd() % 2); break;
        case 6: driving = !driving, s.a.x->driving(s.ca, driving); break;
        default: rest(int(rnd() % 8));
      }
    }
    s.hold(0, false), s.hold(1, false);
    if (!driving) s.a.x->driving(s.ca, true);
    s.settle();
    rest(25);
    s.settle();
    if (copies) s.paste();
    until([&] { return mac.paper->words() == pc.paper->words(); }, 1500);
    if (mac.paper->words() != pc.paper->words()) {
      differ++;
      std::printf("  %d. kör: itt „%s”, ott „%s”\n", r, mac.paper->words().c_str(), pc.paper->words().c_str());
    }
    for (const Paste& p : s.pastes) wrongPastes += !p.go && p.why != "again" && p.why != "closed";
    const size_t wrote = mac.paper->written().size() + pc.paper->written().size();
    most = std::max(most, wrote);
    round += wrote > size_t(copies) + 1;
    s.settle();
    const uint64_t talk = s.talk(0) + s.talk(1);
    rest(12);
    s.settle();
    round += s.talk(0) + s.talk(1) != talk;
  }
  CHECK(differ == 0, "in the end both have the same: " + std::to_string(differ) + " of " + std::to_string(rounds) + " did not");
  CHECK(wrongPastes == 0, "no paste was refused without a reason");
  CHECK(round == 0, "nothing went round: " + std::to_string(round) + " (at most " + std::to_string(most) + " were written)");
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0); // (line by line is not for every system: Windows' C library ends the program for it)
  const std::string only = argc > 1 ? argv[1] : "";
  const std::pair<const char*, std::function<void()>> all[] = {
      {"texts", texts}, {"asks", asks}, {"crossing", crossing}, {"while", onlyWhile}, {"pictures", pictures}, {"breaks", breaks}, {"hidden", hidden}, {"rights", rights},
      {"plain", plain}, {"files", copiedFiles}, {"fetched", fetched}, {"hostile", hostile}, {"quick", quick}, {"asked", asked}, {"order", [&] { anyOrder(argc > 2 ? std::atoi(argv[2]) : 60, argc > 3 ? unsigned(std::atoi(argv[3])) : 31); }}};
  bool any = false;
  for (const auto& one : all) {
    if (!only.empty() && only != one.first) continue;
    any = true;
    const double from = nowMs();
    const int before = failures;
    try {
      one.second();
    } catch (const std::exception& e) {
      CHECK(false, std::string(one.first) + " ended early: " + e.what());
    }
    std::printf("%s %s (%.0f ms)\n", failures == before ? "ok" : "HIBÁS", one.first, nowMs() - from);
  }
  std::printf("clip_test: %d ellenőrzés, %d hiba\n", checks, failures);
  return failures || !any ? 1 : 0;
}
