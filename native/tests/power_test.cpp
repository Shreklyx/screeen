// A computer's own start, asked for from another device (core/power.h): both ends' Exchange with a computer made up here – it
// starts again, or a program keeps it, or somebody stops it –, and between them a line that can be cut. A restart is asked for
// once, whatever becomes of the connection; each step is shown only when the computer, or the line, has told of it. What it can
// do comes of what it says of itself (common/power_rules.h), from its firmware's tables (common/smbios.h). Nothing is restarted
// and nothing is woken here: the real packet only goes to this computer's own loopback.
// power_test <part>: only that part.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "clock.h"
#include "exchange.h"
#include "power_words.h"
#include "smbios.h"

using namespace ss;
namespace fs = std::filesystem;

namespace {

int checks = 0, failures = 0;
void check(bool ok, const std::string& what, int line) {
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
double wall() { return double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }

std::vector<fs::path> made; // (this run's own folders: taken away in the end)
fs::path testFolder() {
  static std::atomic<int> n{0};
  made.push_back(fs::canonical(fs::temp_directory_path()) / ("zeylu-inditas-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(++n)));
  return made.back();
}

Json net(const char* mac, const char* v4, bool can = true, bool armed = true) {
  return Json::object().set("name", "Ethernet").set("mac", mac).set("kind", "wire").set("up", true).set("can", can).set("armed", armed).set("v4", Json::array().push(v4));
}
Json facts() {
  return Json::object()
      .set("maker", "GYARTO").set("model", "Gep 1").set("boardMaker", "GYARTO").set("board", "Lap 1").set("biosMaker", "GYARTO").set("biosVersion", "1.2").set("biosDate", "05/12/2026")
      .set("boot", "uefi").set("secure", true).set("right", true).set("firmware", true).set("service", "running").set("startedBy", "button")
      .set("power", Json::object().set("s3", true).set("s4", true).set("hiber", true).set("s0ix", false).set("fast", false))
      .set("nets", Json::array().push(net("A4:BB:6D:01:02:03", "192.168.7.0/24")))
      .set("console", Json::object().set("amt", false).set("controller", false));
}

/** The computer itself: what it is, when it started, and what becomes of a restart. Lives longer than the app on it. */
struct Pc {
  std::mutex m;
  Json is = facts();
  double started = wall() - 3600e3;
  std::string refuses;               // restart() says so
  bool ending = false, begins = true; // (begins: it starts going down when it is told)
  int looked = 0, cancelled = 0;
  std::vector<std::string> restarts;
  std::function<void()> asked;       // (while restart() is called)
  int lookMs = 0;
  power::Machine machine() {
    power::Machine x;
    x.facts = [this] {
      if (lookMs) rest(lookMs);
      std::lock_guard<std::mutex> lock(m);
      ++looked;
      return is;
    };
    x.started = [this] {
      std::lock_guard<std::mutex> lock(m);
      return started;
    };
    x.restart = [this](bool firmware) -> std::string {
      if (asked) asked();
      std::lock_guard<std::mutex> lock(m);
      if (!refuses.empty()) return refuses;
      restarts.push_back(firmware ? "firmware" : "windows");
      ending = begins;
      return "";
    };
    x.ending = [this] {
      std::lock_guard<std::mutex> lock(m);
      return ending;
    };
    x.cancel = [this] {
      std::lock_guard<std::mutex> lock(m);
      ++cancelled;
    };
    return x;
  }
  void set(const std::function<void()>& fn) {
    std::lock_guard<std::mutex> lock(m);
    fn();
  }
};

double silentMs = 6000, helpMs = 20000;

/** An app on a computer, or on a device. */
struct App {
  std::unique_ptr<Exchange> x;
  std::mutex m;
  std::vector<Json> events;
  std::vector<std::string> sent; // (magic packets: network and address)
  std::vector<wake::Net> nets;
  bool sends = true;
  App(const std::string& name, const std::string& os, const fs::path& folder, Pc* pc = nullptr, bool asks = true) {
    files::Setup s;
    s.os = os, s.name = name, s.notes = folder.u8string(), s.asks = asks;
    power::Setup p;
    if (pc) p.machine = pc->machine();
    p.lookMs = 5, p.waitsMs = 60, p.notBegunMs = 120, p.silentMs = silentMs, p.helpMs = helpMs;
    p.nets = [this] {
      std::lock_guard<std::mutex> lock(m);
      return nets;
    };
    p.send = [this](const wake::Net& n, const uint8_t mac[6]) {
      char b[40];
      std::snprintf(b, sizeof b, " %02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
      std::lock_guard<std::mutex> lock(m);
      if (sends) sent.push_back(n.name() + b);
      return sends;
    };
    x.reset(new Exchange(s, [this](const Json& e) {
      std::lock_guard<std::mutex> lock(m);
      events.push_back(e);
    }, {}, p));
  }
  ~App() { x.reset(); }
  Json last(const std::string& host = "pc", const char* what = "of") {
    std::lock_guard<std::mutex> lock(m);
    for (auto e = events.rbegin(); e != events.rend(); ++e)
      if ((*e)["type"].str("") == "power" && (*e)["what"].str("") == what && (what != std::string("of") || (*e)["host"].str("") == host)) return *e;
    return Json();
  }
  std::string way() { return last()["way"]["state"].str(""); }
  std::vector<std::string> steps() {
    std::vector<std::string> all;
    const Json now = last();
    for (const Json& t : now["way"]["times"].items()) all.push_back(t.items()[0].str(""));
    return all;
  }
  void ask(Json r, const char* host = "pc") { x->ask(r.set("do", "power").set("host", host)); }
  size_t packets() {
    std::lock_guard<std::mutex> lock(m);
    return sent.size();
  }
};

std::string joined(const std::vector<std::string>& v) {
  std::string s;
  for (const std::string& one : v) s += (s.empty() ? "" : " ") + one;
  return s;
}

/** A session: `a` controls `b`, which is known to it as `key`. */
struct Session {
  App &a, &b;
  int ca = 0, cb = 0;
  std::mutex m;
  bool open = true, held = false;
  std::vector<Json> toB, toA; // what was said (the messages of this part)
  Session(App& from, App& to, const std::string& key = "pc", bool allowed = true, const std::string& who = "eszkoz-1", bool deaf = false) : a(from), b(to), held(deaf) {
    cb = b.x->open(port(1), true, who, "Mac", allowed);
    {
      std::lock_guard<std::mutex> lock(m);
      ready = true;
    }
    ca = a.x->open(port(0), false, key);
  }
  ~Session() { cut(); }
  bool ready = false;
  void cut() {
    {
      std::lock_guard<std::mutex> lock(m);
      if (!open) return;
      open = false;
    }
    a.x->close(ca);
    b.x->close(cb);
  }
  files::Wire::Out port(int side) {
    files::Wire::Out o;
    o.write = [this, side](int channel, Bulk::Stream s, Bytes r) {
      std::lock_guard<std::mutex> lock(m);
      if (!open) return;
      if (s == Bulk::Talk) {
        const Json j = Json::parse(std::string(r.begin(), r.end()));
        if (j.has("power")) (side ? toA : toB).push_back(j);
        CHECK(r.size() <= Bulk::kTalkMax, "egy üzenet nem fér el egy rekordban: " + std::to_string(r.size()));
      }
      if (side) ca = ca ? ca : 1; // (the other end is opened right after this one, with its first number)
      if (held && !side) return;  // (lost on the way: the line is about to break)
      (void)channel;
      (side ? a : b).x->record(side ? ca : cb, s, std::move(r));
    };
    o.askRoom = [](int, size_t) {};
    o.release = [](int, size_t) {};
    return o;
  }
  int said(const char* what) {
    std::lock_guard<std::mutex> lock(m);
    int n = 0;
    for (const Json& j : toB) n += j["power"].str("") == what;
    return n;
  }
  /** What a hostile end says. */
  void say(int from, const Json& j) {
    const std::string s = j.dump();
    (from ? a : b).x->record(from ? ca : cb, Bulk::Talk, Bytes(s.begin(), s.end()));
  }
};

Json restart(const char* how, bool near = false) {
  Json r = Json::object().set("restart", how);
  return near ? r.set("near", true) : r;
}

/* ------------------------------------------------ the parts */

void tables() {
  // a PC's tables, made up: type, the bytes after the header, its strings
  Bytes t;
  auto add = [&](uint8_t type, std::vector<uint8_t> body, std::vector<std::string> strings) {
    t.push_back(type), t.push_back(uint8_t(body.size() + 4)), t.push_back(0), t.push_back(0);
    t.insert(t.end(), body.begin(), body.end());
    for (const std::string& s : strings) t.insert(t.end(), s.begin(), s.end()), t.push_back(0);
    if (strings.empty()) t.push_back(0);
    t.push_back(0);
  };
  std::vector<uint8_t> bios(0x18 - 4, 0), system(0x1B - 4, 0), board(0x0F - 4, 0), body(0x15 - 4, 0);
  bios[0] = 1, bios[1] = 2, bios[4] = 3, bios[0x14 - 4] = 1, bios[0x15 - 4] = 66;
  system[0] = 1, system[1] = 2, system[2] = 3, system[3] = 4, system[0x18 - 4] = 5, system[0x1A - 4] = 5;
  board[0] = 1, board[1] = 2, board[2] = 3;
  body[1] = 0x80 | 3;
  add(0, bios, {"LENOVO", "  M3GKT42A ", "05/12/2026"});
  add(1, system, {"LENOVO", "11T5S00000", "ThinkCentre M70s", "TITKOS-SOROZATSZAM", "To Be Filled By O.E.M."});
  add(2, board, {"LENOVO", "3185", "Default string"});
  add(3, body, {});
  add(130, {'$', 'A', 'M', 'T', 1, 1}, {});
  add(42, {0, 0, 0}, {});
  add(127, {}, {});
  const Bytes whole = t;
  const smbios::Tables r = smbios::read(whole.data(), whole.size());
  CHECK(r.any && r.maker == "LENOVO" && r.model == "11T5S00000" && r.version == "ThinkCentre M70s" && r.family.empty(), "a gép: " + r.maker + "|" + r.model + "|" + r.version + "|" + r.family);
  CHECK(r.biosVersion == "M3GKT42A" && r.biosDate == "05/12/2026" && r.biosRelease == "1.66" && r.board == "3185" && r.boardVersion.empty(), "a BIOS és az alaplap");
  CHECK(r.startedBy == "lan" && r.body == "desktop" && r.amt && r.controller, "mi indította, mi ez: " + r.startedBy + " " + r.body);
  for (const std::string* s : {&r.maker, &r.model, &r.version, &r.family, &r.board, &r.boardVersion, &r.biosVersion}) CHECK(s->find("TITKOS") == std::string::npos, "a sorozatszám kikerült");
  // cut off anywhere, and with every byte wrong in turn: nothing is read from outside (the sanitizers' build sees it)
  for (size_t n = 0; n < whole.size(); ++n) {
    const Bytes cut(whole.begin(), whole.begin() + long(n));
    smbios::read(cut.data(), cut.size());
  }
  for (size_t i = 0; i < whole.size(); ++i)
    for (uint8_t v : {uint8_t(0), uint8_t(1), uint8_t(4), uint8_t(0x7F), uint8_t(0xFF)}) {
      Bytes other = whole;
      other[i] = v;
      const smbios::Tables o = smbios::read(other.data(), other.size());
      CHECK(o.maker.size() <= 120 && o.biosVersion.size() <= 120, "túl hosszú szöveg");
    }
  Bytes amtOff;
  t.clear();
  add(130, {'$', 'A', 'M', 'T', 0, 0}, {});
  CHECK(!smbios::read(t.data(), t.size()).amt && !smbios::read(t.data(), t.size()).controller, "kikapcsolva is jelezte");
}

void packets() {
  uint8_t mac[6];
  CHECK(wake::address("A4:BB:6D:01:02:03", mac) && mac[0] == 0xA4 && mac[5] == 3, "a cím");
  CHECK(wake::address("a4-bb-6d-01-02-03", mac), "kötőjeles cím");
  for (const char* bad : {"", "A4:BB:6D:01:02", "A4:BB:6D:01:02:0G", "00:00:00:00:00:00", "01:00:5E:00:00:01", "FF:FF:FF:FF:FF:FF", "A4:BB:6D:01:02:03:04", "A4BB6D010203"}) CHECK(!wake::address(bad, mac), std::string("rossz cím átment: ") + bad);
  wake::address("A4:BB:6D:01:02:03", mac);
  const auto p = wake::packet(mac);
  bool right = p.size() == 102;
  for (size_t i = 0; right && i < p.size(); ++i) right = p[i] == (i < 6 ? 0xFF : mac[i % 6]);
  CHECK(right, "a csomag");
  auto name = [](const char* address, int prefix) { return wake::Net{address, prefix}.name(); };
  CHECK(name("192.168.7.33", 24) == "192.168.7.0/24" && name("10.1.2.3", 9) == "10.0.0.0/9" && name("x", 24).empty() && name("1.2.3.4", 0).empty(), "a hálózat neve");
  for (const wake::Net& n : wake::own()) CHECK(!n.name().empty() && n.address.rfind("127.", 0) != 0 && n.prefix < 32, "saját hálózat: " + n.name());
  // really out of a socket and into another one, on this computer alone
  UdpSocket in;
  CHECK(in.open(true), "fogadó socket");
  CHECK(wake::send({"127.0.0.1", 32}, mac, in.port()), "nem ment ki");
  uint8_t b[256];
  std::string ip;
  uint16_t port;
  int n = -1, came = 0;
  until([&] {
    while ((n = in.recvFrom(b, sizeof b, ip, port)) >= 0) came += n == 102 && !std::memcmp(b, p.data(), 102);
    return came >= 3;
  }, 2000);
  CHECK(came == 3, "megérkezett csomagok: " + std::to_string(came));
  CHECK(!wake::send({"203.0.113.7", 24}, mac), "olyan címről is elküldte, ami nem ezé a gépé");
}

void report() {
  Pc pc;
  App mac("Mac", "mac", testFolder()), win("PC", "windows", testFolder(), &pc, false);
  {
    Session s(mac, win);
    CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
    const Json e = mac.last();
    CHECK(e["open"].b() && e["can"].b() && e["os"].str() == "windows" && e["name"].str() == "PC" && !e["checking"].b(), "az állapot: " + e.dump());
    CHECK(e["report"]["rows"].size() == 8 && e["report"]["facts"]["at"].num() > wall() - 60e3, "a sorok");
    CHECK(pc.looked == 1, "hányszor nézte meg: " + std::to_string(pc.looked));
    CHECK(pc.restarts.empty() && !pc.cancelled, "a nézés változtatott valamin");
    // only when it is asked, once more
    pc.lookMs = 30;
    pc.set([&] { pc.is.set("biosVersion", "1.3"); });
    mac.ask(Json::object().set("check", true));
    CHECK(until([&] { return mac.last()["checking"].b(); }), "nem látszik, hogy most nézi");
    mac.ask(Json::object().set("check", true));
    CHECK(until([&] { return !mac.last()["checking"].b() && mac.last()["report"]["facts"]["biosVersion"].str() == "1.3"; }), "az új adat nem jött át");
    rest(60);
    CHECK(pc.looked == 2, "egyszerre kétszer nézte: " + std::to_string(pc.looked));
  }
  // not there: what was found out last stays, with its time
  CHECK(until([&] { return !mac.last()["open"].b(); }), "a bontás nem látszik");
  const Json e = mac.last();
  CHECK(!e["can"].b() && e["why"].str() == "offline" && e["report"]["facts"]["biosVersion"].str() == "1.3", "az utolsó jelentés elveszett: " + e.dump());
  mac.ask(Json::object().set("check", true));
  rest(20);
  CHECK(pc.looked == 2, "kapcsolat nélkül is megnézte");
}

void kept() { // … also after the app has started again; and it goes with the computer
  Pc pc;
  const fs::path here = testFolder();
  {
    App mac("Mac", "mac", here), win("PC", "windows", testFolder(), &pc, false);
    Session s(mac, win);
    CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg");
    rest(30);
  }
  {
    App mac("Mac", "mac", here);
    mac.x->ask(Json::object().set("do", "state"));
    CHECK(until([&] { return mac.last()["report"].isObject(); }), "újraindítás után nincs meg a jelentés");
    CHECK(mac.last()["report"]["facts"]["model"].str() == "Gep 1" && mac.last()["name"].str() == "PC" && !mac.last()["open"].b(), mac.last().dump());
    mac.ask(Json::object().set("forget", true));
    rest(30);
  }
  App mac("Mac", "mac", here);
  mac.x->ask(Json::object().set("do", "state"));
  rest(40);
  CHECK(mac.last().isNull(), "az eltávolított gép jelentése megmaradt");
}

/** Asked for at the computer itself: looked up by the program that is always there, and read by the app from its notes. */
void atItself() {
  Pc pc;
  const fs::path here = testFolder();
  CHECK(power::kept(here.u8string()).size() == 0 && power::kept("").size() == 0, "van jelentés, pedig senki se nézte meg");
  App win("PC", "windows", here, &pc, false);
  auto look = [&] { win.x->ask(Json::object().set("do", "power").set("look", true)); };
  look();
  CHECK(until([&] { return power::kept(here.u8string())["report"].isObject(); }), "nem nézte meg");
  const Json first = power::kept(here.u8string())["report"];
  CHECK(first["rows"].size() == 8 && first["facts"]["biosVersion"].str() == "1.2" && first["facts"]["at"].num() > wall() - 60e3, "a jelentés: " + first.dump());
  pc.lookMs = 30;
  pc.set([&] { pc.is.set("biosVersion", "1.3"); });
  look(), look();
  CHECK(until([&] { return power::kept(here.u8string())["report"]["facts"]["biosVersion"].str() == "1.3"; }), "másodszorra nem nézte meg");
  rest(60);
  CHECK(pc.looked == 2, "egyszerre kétszer nézte: " + std::to_string(pc.looked));
  CHECK(pc.restarts.empty() && !pc.cancelled, "a nézés változtatott valamin");
  // a device of its owner's hears of it, too; and one that is no such computer has nothing to look up
  App mac("Mac", "mac", testFolder());
  Session s(mac, win);
  CHECK(until([&] { return mac.last()["report"]["facts"]["biosVersion"].str() == "1.3"; }), "a másik eszköz nem kapta meg");
  pc.set([&] { pc.is.set("biosVersion", "1.4"); });
  look();
  CHECK(until([&] { return mac.last()["report"]["facts"]["biosVersion"].str() == "1.4"; }), "a másik eszköz nem tudta meg, hogy újra megnézték");
  mac.x->ask(Json::object().set("do", "power").set("look", true));
  rest(30);
  CHECK(pc.looked >= 3 && mac.last()["report"]["facts"]["biosVersion"].str() == "1.4", "a másik eszközön is lefutott");
}

/** Two windows of the app, each with an exchange of its own on the same notes: neither takes back what the other found out. */
void twoWindows() {
  Pc one, two;
  two.is.set("model", "Gep 2");
  const fs::path here = testFolder();
  App a("PC", "windows", here), b("PC", "windows", here), first("Egyik", "windows", testFolder(), &one, false), second("Masik", "windows", testFolder(), &two, false);
  auto of = [](App& app, const char* host) { return app.last(host)["report"]["facts"]; };
  auto stands = [&](const char* host, const char* key) {
    App c("PC", "windows", here);
    c.x->ask(Json::object().set("do", "state"));
    until([&] { return c.last(host)["report"].isObject(); }, 300);
    return of(c, host)[key].str("");
  };
  {
    Session s(a, first, "egyik");
    CHECK(until([&] { return of(a, "egyik")["model"].str("") == "Gep 1"; }), "az első ablak nem kapta meg");
  }
  one.set([&] { one.is.set("biosVersion", "1.3"); });
  rest(3);
  {
    Session s(b, first, "egyik");
    CHECK(until([&] { return of(b, "egyik").isObject(); }), "a második ablak nem kapta meg");
    b.ask(Json::object().set("check", true), "egyik");
    CHECK(until([&] { return of(b, "egyik")["biosVersion"].str("") == "1.3"; }), "a második ablak nem nézte meg újra");
    rest(20);
  }
  {
    Session s(a, second, "masik"); // (the first window writes: what it knows of the other computer is older)
    CHECK(until([&] { return of(a, "masik")["model"].str("") == "Gep 2"; }), "a másik gép jelentése nem jött meg");
    rest(20);
  }
  CHECK(stands("egyik", "biosVersion") == "1.3", "az első ablak visszaírta a régit: " + stands("egyik", "biosVersion"));
  CHECK(stands("masik", "model") == "Gep 2", "a másik gép jelentése nincs meg");
  a.x->ask(Json::object().set("do", "state")); // (and it takes up itself what the other window knows better)
  CHECK(until([&] { return of(a, "egyik")["biosVersion"].str("") == "1.3"; }), "az első ablak a régit mutatja");
  a.ask(Json::object().set("forget", true), "egyik");
  rest(30);
  CHECK(stands("egyik", "model").empty() && stands("masik", "model") == "Gep 2", "az eltávolítás nem csak azt az egy gépet vitte");
}

/** The whole way of a restart; the computer's app goes with it, and a new one starts on the same notes. */
void way(const char* how) {
  Pc pc;
  const bool firmware = !std::strcmp(how, "firmware");
  const fs::path there = testFolder();
  App mac("Mac", "mac", testFolder());
  std::unique_ptr<App> win(new App("PC", "windows", there, &pc, false));
  std::unique_ptr<Session> s(new Session(mac, *win));
  CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
  mac.x->picture(s->ca);
  mac.ask(restart(how, firmware));
  CHECK(until([&] { return mac.way() == "going"; }), "nem fogadta el: " + mac.way());
  CHECK(joined(pc.restarts) == how, "mit kért: " + joined(pc.restarts));
  CHECK(win->last("", "asked")["name"].str() == "Mac" && win->last("", "asked")["how"].str() == how, "a gépen nem látszik, ki kérte");
  mac.ask(restart(how, true)); // (pressed again)
  CHECK(until([&] { return mac.way() == "waits"; }), "nem mondja, hogy még fut: " + mac.way());
  s.reset(); // (the line is gone first, then the program)
  CHECK(until([&] { return mac.way() == "gone"; }), "a megszűnt kapcsolat nem látszik: " + mac.way());
  win.reset();
  rest(20);
  CHECK(mac.way() == "gone", "magától továbblépett: " + mac.way());
  pc.set([&] { pc.started = wall() + 1000, pc.ending = false; });
  win.reset(new App("PC", "windows", there, &pc, false));
  win->x->locked(true);
  s.reset(new Session(mac, *win));
  CHECK(until([&] { return mac.way() == "back"; }), "zárolva tért vissza: " + mac.way());
  mac.x->picture(s->ca); // (the lock screen's, or none: it is not the desktop)
  rest(20);
  CHECK(mac.way() == "back" && mac.last()["report"]["trials"][firmware ? "firmware" : "restart"].isNull(), "zárolva is sikeresnek vette");
  win->x->locked(false);
  CHECK(until([&] { return mac.way() == "seen"; }), "az első kép: " + mac.way());
  CHECK(joined(mac.steps()) == "sent going waits gone back desk seen", "a lépések: " + joined(mac.steps()));
  CHECK(until([&] { return mac.last()["report"]["trials"][firmware ? "firmware" : "restart"]["back"].num() > 0; }), "a sikeres próba nincs feljegyezve: " + mac.last().dump());
  const Json rows = mac.last()["report"]["rows"];
  CHECK(power::rowOf(rows, "back")["state"].str() == "yes" && power::rowOf(rows, "back")["why"].str() == "proven", "a visszakapcsolás sora");
  CHECK(power::rowOf(rows, "picture")["state"].str() == "no", "a sikeres újraindításból BIOS-kép lett");
  CHECK(pc.restarts.size() == 1, "többször indította újra: " + joined(pc.restarts));
  const powerwords::Page page = powerwords::page(mac.last(), "PC", true, wall());
  CHECK(page.way.size() == 7 && page.wayOver, "a nézet lépései");
  // put away
  mac.ask(Json::object().set("done", true));
  CHECK(until([&] { return mac.way().empty(); }), "nem tehető el");
  // and the trial stays, for every device
  App phone("Telefon", "web", "");
  Session other(phone, *win, "pc", true, "eszkoz-2");
  CHECK(until([&] { return power::rowOf(phone.last()["report"]["rows"], "back")["state"].str() == "yes"; }), "a másik eszköz nem látja");
}

void refusals() {
  Pc pc;
  App mac("Mac", "mac", ""), win("PC", "windows", testFolder(), &pc, false);
  Session s(mac, win);
  CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
  auto no = [&](const char* why) { return until([&] { return mac.way() == "no" && mac.last()["way"]["why"].str() == why; }); };
  mac.ask(restart("firmware"));
  CHECK(no("near") && pc.restarts.empty(), "helyi ember nélkül is elindult: " + mac.last().dump());
  pc.set([&] { pc.refuses = "noright"; });
  mac.ask(restart("windows"));
  CHECK(no("noright"), "nincs joga: " + mac.last()["way"].dump());
  pc.set([&] { pc.refuses = ""; });
  // somebody at the computer stops it: a start into the menu is not kept for the next time
  mac.ask(restart("firmware", true));
  CHECK(until([&] { return mac.way() == "going"; }), "nem indult");
  rest(20);
  pc.set([&] { pc.ending = false; });
  CHECK(no("stopped") && until([&] { return pc.cancelled == 1; }), "a megállítás: " + mac.last()["way"].dump() + " " + std::to_string(pc.cancelled));
  // the system says yes and does nothing
  pc.set([&] { pc.begins = false; });
  mac.ask(restart("windows"));
  CHECK(no("notbegun"), "nem kezdte el: " + mac.last()["way"].dump());
  CHECK(pc.cancelled == 1, "sima újraindításnál is visszavont valamit");
  // a computer that does not start into its menu
  pc.set([&] { pc.is.set("boot", "legacy"), pc.begins = true; });
  mac.ask(Json::object().set("check", true));
  CHECK(until([&] { return mac.last()["report"]["facts"]["boot"].str() == "legacy"; }), "a hagyományos mód");
  const size_t before = pc.restarts.size();
  mac.ask(restart("firmware", true));
  CHECK(no("legacy") && pc.restarts.size() == before, "hagyományos módban is kérte");
  // its owner takes the permission away
  win.x->allowed(s.cb, false);
  CHECK(until([&] { return !mac.last()["can"].b() && mac.last()["why"].str() == "control"; }), "a visszavonás nem látszik");
  mac.ask(restart("windows"));
  CHECK(no("control") && pc.restarts.size() == before, "engedély nélkül újraindította");
  s.say(0, Json::object().set("power", "restart").set("x", "0123456789abcdef").set("how", "windows")); // (past our own side)
  s.say(0, Json::object().set("power", "check"));
  rest(40);
  CHECK(pc.restarts.size() == before, "a túloldal nem ellenőrizte az engedélyt");
}

void brokenOff() { // the line breaks before the answer: nobody asks again
  Pc pc;
  App mac("Mac", "mac", ""), win("PC", "windows", testFolder(), &pc, false);
  std::unique_ptr<Session> s(new Session(mac, win));
  CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
  s->held = true;
  mac.ask(restart("windows"));
  CHECK(until([&] { return mac.way() == "sent"; }), "nem küldte el");
  CHECK(until([&] { return s->said("restart") == 1; }), "nem ment ki");
  s.reset();
  CHECK(until([&] { return mac.way() == "unsure"; }), "nem mondja, hogy bizonytalan: " + mac.way());
  s.reset(new Session(mac, win));
  CHECK(until([&] { return mac.way() == "no"; }), "a gép nem kapta meg, mégsem tisztázódott: " + mac.way());
  rest(40);
  CHECK(s->said("restart") == 0 && pc.restarts.empty(), "újra kérte");
  // … and when it did get there, only the answer was lost
  mac.ask(Json::object().set("done", true));
  pc.asked = [&] { s->cut(); };
  mac.ask(restart("windows"));
  CHECK(until([&] { return mac.way() == "unsure"; }) && until([&] { return pc.restarts.size() == 1; }), "a válasz elveszett: " + mac.way());
  pc.asked = nullptr;
  s.reset(new Session(mac, win));
  CHECK(until([&] { return mac.way() == "going" || mac.way() == "waits"; }), "a gép tudja, hogy folyamatban van: " + mac.way());
  CHECK(s->said("restart") == 0 && pc.restarts.size() == 1, "kétszer indította");
}

void replay() { // the same request once more does nothing, and another one waits for its turn
  Pc pc;
  App mac("Mac", "mac", ""), phone("Telefon", "web", ""), win("PC", "windows", testFolder(), &pc, false);
  Session s(mac, win), t(phone, win, "pc", true, "eszkoz-2");
  CHECK(until([&] { return mac.last()["report"].isObject() && phone.last()["report"].isObject(); }), "nem jött meg a jelentés");
  const Json m = Json::object().set("power", "restart").set("x", "00112233445566aa").set("how", "windows");
  for (int i = 0; i < 3; ++i) s.say(0, m);
  CHECK(until([&] { return pc.restarts.size() == 1; }), "egyszer sem");
  phone.ask(restart("windows"));
  CHECK(until([&] { return phone.way() == "no" && phone.last()["way"]["why"].str() == "busy"; }), "két újraindítás egyszerre: " + phone.last()["way"].dump());
  rest(30);
  CHECK(pc.restarts.size() == 1, "ismételte: " + joined(pc.restarts));
  // also when nothing came of it, and when it was turned down
  pc.set([&] { pc.ending = false; });
  CHECK(until([&] { return mac.last().isObject() && [&] { std::lock_guard<std::mutex> lock(s.m); return s.toA.back()["why"].str("") == "stopped"; }(); }), "a megállítás");
  pc.set([&] { pc.refuses = "noright"; });
  const Json other = Json::object().set("power", "restart").set("x", "00112233445566bb").set("how", "windows");
  s.say(0, other);
  rest(20);
  pc.set([&] { pc.refuses = ""; });
  for (int i = 0; i < 3; ++i) s.say(0, m), s.say(0, other);
  rest(30);
  CHECK(pc.restarts.size() == 1, "egy lezárt kérés újra hatott: " + joined(pc.restarts));
}

void waking() {
  Pc pc;
  const fs::path there = testFolder();
  App mac("Mac", "mac", testFolder());
  {
    App win("PC", "windows", there, &pc, false);
    Session s(mac, win);
    CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
  }
  CHECK(until([&] { return !mac.last()["open"].b(); }), "a bontás");
  auto state = [&] { return mac.last()["wake"]["state"].str(""); };
  mac.ask(Json::object().set("wake", true), "ismeretlen");
  CHECK(until([&] { return mac.last("ismeretlen")["wake"]["why"].str("") == "unknown"; }), "sosem látott gép: " + mac.last("ismeretlen").dump());
  mac.nets = {{"10.0.0.5", 8}};
  mac.ask(Json::object().set("wake", true));
  CHECK(until([&] { return state() == "no" && mac.last()["wake"]["why"].str() == "elsewhere"; }) && !mac.packets(), "idegen hálózaton");
  mac.nets = {{"10.0.0.5", 8}, {"192.168.7.20", 24}};
  mac.sends = false;
  mac.ask(Json::object().set("wake", true));
  CHECK(until([&] { return mac.last()["wake"]["why"].str() == "refused"; }), "a rendszer nem engedte");
  mac.sends = true;
  mac.ask(Json::object().set("wake", true));
  CHECK(until([&] { return state() == "sent"; }), "nem küldte el");
  CHECK(joined(mac.sent) == "192.168.7.0/24 a4bb6d010203", "mit küldött: " + joined(mac.sent));
  CHECK(mac.last()["wake"]["here"].num() == 0, "megjelentnek mondja, pedig nem jött");
  rest(30);
  CHECK(state() == "sent" && mac.packets() == 1, "magától továbblépett vagy ismételt");
  // it was asleep, and says what woke it
  pc.set([&] { pc.is.set("woke", Json::object().set("at", wall()).set("by", "lan").set("from", "sleep")); });
  App win("PC", "windows", there, &pc, false);
  Session s(mac, win);
  CHECK(until([&] { return state() == "here" && mac.last()["wake"]["here"].num() > 0; }), "a megjelenés");
  CHECK(until([&] { return mac.last()["report"]["trials"]["wake"]["from"].str("") == "sleep"; }), "a sikeres ébresztés nincs feljegyezve: " + mac.last().dump());
  CHECK(power::rowOf(mac.last()["report"]["rows"], "wake")["state"].str() == "yes" && power::rowOf(mac.last()["report"]["rows"], "poweron")["state"].str() == "new", "a sorok");
  mac.ask(Json::object().set("wake", true));
  rest(20);

  // a phone: through another computer that is there, on that network
  App helper("Masik", "mac", testFolder(), nullptr, false), phone("Telefon", "web", "");
  phone.nets = {{"10.9.9.9", 8}};
  {
    Session seen(phone, win, "pc", true, "eszkoz-2");
    CHECK(until([&] { return phone.last()["report"].isObject(); }), "a telefon jelentése");
  }
  helper.nets = {{"192.168.7.2", 24}};
  Session over(phone, helper, "masik", true, "eszkoz-2");
  CHECK(until([&] { return phone.last("masik")["why"].str("") == "system" && phone.last("masik")["open"].b(); }), "a segítő gép");
  phone.ask(Json::object().set("wake", true));
  CHECK(until([&] { return phone.last()["wake"]["state"].str("") == "sent"; }), "a segítővel: " + phone.last()["wake"].dump());
  CHECK(joined(helper.sent) == "192.168.7.0/24 a4bb6d010203" && phone.last()["wake"]["by"].str() == "Masik" && !phone.packets(), "ki küldte: " + joined(helper.sent));
  helper.x->allowed(over.cb, false);
  rest(10);
  phone.ask(Json::object().set("wake", true));
  CHECK(until([&] { return phone.last()["wake"]["state"].str("") == "no"; }) && helper.packets() == 1, "engedély nélkül is küldött");
  CHECK(phone.last()["wake"]["why"].str() == "control", "nem mondja meg, hogy a segítő nem engedte: " + phone.last()["wake"].dump());
  helper.x->allowed(over.cb, true);
  helper.sends = false;
  phone.ask(Json::object().set("wake", true));
  CHECK(until([&] { return phone.last()["wake"]["why"].str("") == "refusedthere"; }), "a segítő rendszere nem engedte: " + phone.last()["wake"].dump());
  helper.sends = true;

  // two of them: the one that is not on its network is not the last word – in whichever order they answer
  App far1("Harmadik", "windows", testFolder(), nullptr, false);
  far1.nets = {{"172.16.0.2", 16}};
  {
    Session second(phone, far1, "harmadik", true, "eszkoz-2");
    CHECK(until([&] { return phone.last("harmadik")["open"].b() && phone.last("harmadik")["why"].str("") == "system"; }), "a másik segítő");
    for (int i = 0; i < 20; ++i) {
      phone.ask(Json::object().set("wake", true));
      CHECK(until([&] { return phone.last()["wake"]["state"].str("") == "sent"; }) && phone.last()["wake"]["by"].str() == "Masik" && phone.last()["wake"]["asked"].num() == 2, "két segítővel: " + phone.last()["wake"].dump());
    }
    CHECK(!far1.packets(), "idegen hálózatra küldött");
    helper.nets = {{"10.1.1.1", 8}};
    phone.ask(Json::object().set("wake", true));
    CHECK(until([&] { return phone.last()["wake"]["state"].str("") == "no"; }) && phone.last()["wake"]["why"].str() == "elsewhere", "egyik sem ott van: " + phone.last()["wake"].dump());
    helper.nets = {{"192.168.7.2", 24}};
  }
  // one that the app only connects to now: waited for; once it is there it is asked
  helpMs = 400;
  App late("Késő", "web", "");
  {
    Session seen(late, win, "pc", true, "eszkoz-3");
    CHECK(until([&] { return late.last()["report"].isObject(); }), "a harmadik eszköz jelentése");
  }
  CHECK(until([&] { return !late.last()["open"].b(); }), "a bontás");
  const size_t had = helper.packets();
  late.ask(Json::object().set("wake", true).set("help", 1));
  CHECK(until([&] { return late.last()["wake"]["state"].str("") == "asked"; }) && late.last()["wake"]["asked"].num(-1) == 0, "nem várja meg: " + late.last()["wake"].dump());
  {
    Session now(late, helper, "masik", true, "eszkoz-3");
    CHECK(until([&] { return late.last()["wake"]["state"].str("") == "sent"; }) && helper.packets() == had + 1, "a később jött segítővel: " + late.last()["wake"].dump());
  }
  // … and one that never comes, or goes without a word: that is said, too
  const double t0 = nowMs();
  late.ask(Json::object().set("wake", true).set("help", 1));
  CHECK(until([&] { return late.last()["wake"]["state"].str("") == "no"; }) && nowMs() - t0 > 350, "sosem jött segítő: " + late.last()["wake"].dump());
  helpMs = 20000;
  App left("Elmenő", "web", "");
  {
    Session seen(left, win, "pc", true, "eszkoz-4");
    CHECK(until([&] { return left.last()["report"].isObject(); }), "a negyedik eszköz jelentése");
  }
  Session dead(left, helper, "masik", true, "eszkoz-4");
  CHECK(until([&] { return left.last("masik")["why"].str("") == "system"; }), "a segítő");
  {
    std::lock_guard<std::mutex> lock(dead.m);
    dead.held = true; // (what is asked does not get there any more)
  }
  left.ask(Json::object().set("wake", true));
  CHECK(until([&] { return left.last()["wake"]["state"].str("") == "asked"; }), "nem kérte meg");
  rest(20);
  dead.cut();
  CHECK(until([&] { return left.last()["wake"]["state"].str("") == "no"; }), "a segítő elment, mégis várja: " + left.last()["wake"].dump());
}

void onlyWatching() { // the owner lets the devices watch, not control: nothing of this is theirs then
  Pc pc;
  App mac("Mac", "mac", testFolder()), win("PC", "windows", testFolder(), &pc, false);
  Session s(mac, win);
  CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
  win.x->allowed(s.cb, true, false);
  CHECK(until([&] { return !mac.last()["can"].b(true) && mac.last()["why"].str() == "control"; }), "a kikapcsolt irányítás nem látszik: " + mac.last().dump());
  mac.ask(restart("windows"));
  CHECK(until([&] { return mac.way() == "no"; }) && mac.last()["way"]["why"].str() == "control", "nem mondta meg: " + mac.last()["way"].dump());
  s.say(1, Json::object().set("power", "restart").set("x", "00112233445566aa").set("how", "windows")); // (an app that asks all the same)
  s.say(1, Json::object().set("power", "check"));
  rest(30);
  CHECK(pc.restarts.empty() && pc.looked == 1, "irányítás nélkül is újraindult vagy megnézte");
  win.x->allowed(s.cb, true, true);
  CHECK(until([&] { return mac.last()["can"].b(); }), "a visszakapcsolás nem látszik");
}

void notProven() { // it came back by itself, by its button, or much later: that proves nothing
  struct Case {
    const char *by, *startedBy;
    double woke, started; // since it was asked for (ms)
    const char* proven;
  };
  for (const Case& c : {Case{"button", "button", 5e3, -1e9, ""}, Case{"lan", "button", 8 * 3600e3, -1e9, ""}, Case{"", "button", 20e3, -1e9, "wake"}, Case{"", "button", 10 * 60e3, -1e9, ""},
                        Case{"lan", "button", -3600e3, -1e9, ""}, Case{"lan", "button", 20e3, -1e9, "wake"}, Case{"button", "lan", -1e9, 30e3, "poweron"}, Case{"button", "button", -1e9, 30e3, ""}}) {
    Pc pc;
    App mac("Mac", "mac", "");
    const double ago = 9 * 3600e3, asked = wall() - ago;
    pc.is.set("woke", Json::object().set("at", asked + c.woke).set("by", c.by).set("from", "sleep")).set("startedBy", c.startedBy);
    pc.started = asked + c.started;
    App win("PC", "windows", testFolder(), &pc, false);
    Session s(mac, win);
    CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
    const int looked = pc.looked;
    s.say(0, Json::object().set("power", "woken").set("ago", ago));
    CHECK(until([&] { return pc.looked == looked + 1 && !mac.last()["checking"].b(); }), "nem nézte meg");
    rest(5);
    const Json trials = mac.last()["report"]["trials"];
    const std::string proven = trials.has("wake") ? "wake" : trials.has("poweron") ? "poweron" : "";
    CHECK(proven == c.proven, std::string("ébresztés bizonyítéka: ") + c.by + "/" + c.startedBy + " " + std::to_string(c.woke) + " → „" + proven + "”");
  }
}

void hostile() {
  Pc pc;
  App mac("Mac", "mac", testFolder()), win("PC", "windows", testFolder(), &pc, false);
  Session s(mac, win);
  CHECK(until([&] { return mac.last()["report"].isObject(); }), "nem jött meg a jelentés");
  // at the computer: nonsense, and too much of it
  for (const char* bad : {R"({"power":"restart"})", R"({"power":"restart","x":"00112233445566AA","how":"windows"})", R"({"power":"restart","x":"00112233445566aa","how":"off"})", R"({"power":"restart","x":5,"how":"windows"})",
                          R"({"power":"seen","x":""})", R"({"power":"seen"})", R"({"power":"woken","ago":-5})", R"({"power":"woken","ago":"x"})", R"({"power":"wake","x":"1"})", R"({"power":[1]})", R"({"power":{}})", R"({"power":null})"})
    s.say(0, Json::parse(bad));
  Json many = Json::array();
  for (int i = 0; i < 400; ++i) many.push(net("A4:BB:6D:01:02:03", "192.168.7.0/24"));
  win.nets = {{"192.168.7.2", 24}};
  s.say(0, Json::object().set("power", "wake").set("x", "00112233445566aa").set("nets", many));
  rest(40);
  CHECK(pc.restarts.empty(), "értelmetlen kérésre újraindult");
  CHECK(win.packets() <= 16, "túl sok ébresztő csomag: " + std::to_string(win.packets()));
  // at the one that asks: a report that lies, turns the line around, or has no end
  Json values = Json::array();
  for (int i = 0; i < 5000; ++i) values.push(Json::array().push(std::string(3000, 'x')).push("\xE2\x80\xAE" "fedcba" "\x01" "\xC2\x85").push("Lenovo WMI"));
  Json rows = Json::array();
  for (int i = 0; i < 100; ++i) rows.push(Json::object().set("id", "picture").set("state", i ? "maybe" : "yes").set("why", "proven"));
  s.say(1, Json::object().set("power", "there").set("can", true).set("os", std::string(5000, 'w')).set("name", "\xFF\xFEgep").set("started", 1e300)
               .set("report", Json::object().set("facts", facts().set("values", values).set("titok", "x").set("maker", 5)).set("rows", rows).set("trials", Json::object().set("restart", "x"))));
  CHECK(until([&] { return mac.last()["name"].str() == "gep"; }), "a név: " + mac.last()["name"].dump());
  const Json e = mac.last(), f = e["report"]["facts"];
  CHECK(e.dump().size() < 64 * 1024 && e["os"].str().size() <= 160, "nem szabott határt: " + std::to_string(e.dump().size()));
  CHECK(!f.has("titok") && !f.has("maker") && f["values"].items()[0].items()[1].str() == "fedcba", "amit átengedett: " + f["values"].items()[0].dump().substr(0, 200));
  CHECK(e["report"]["rows"].size() == 1, "a sorok: " + std::to_string(e["report"]["rows"].size()));
  s.say(1, Json::object().set("power", "restart").set("x", "").set("stage", "going"));
  s.say(1, Json::object().set("power", "wake").set("x", "").set("sent", Json::array().push("x")));
  rest(20);
  CHECK(mac.way().empty() && mac.last()["wake"].isNull(), "kérés nélkül is elhitte");
  // a file of notes that is not one: the app starts
  const fs::path odd = testFolder();
  fs::create_directories(odd);
  for (const char* name : {"start.state", "start.known"})
    if (FILE* out = std::fopen((odd / name).string().c_str(), "wb")) std::fputs("{\"asked\":{\"x\":\"zz\"},\"hosts\":{\"a\":5,\"b\":{\"report\":[]}}}\n{\"broken", out), std::fclose(out);
  App again("PC", "windows", odd, &pc);
  again.x->ask(Json::object().set("do", "state"));
  again.ask(Json::object().set("done", true), "b");
  CHECK(until([&] { return again.last("b")["open"].isBool(); }) && !again.last("b").has("report") && again.last("a").isNull(), "hibás jegyzetekkel nem indult, vagy elhitte: " + again.last("b").dump());
}

void ruleCases() { // what is concluded, one by one
  auto row = [](Json f, const char* id, Json trials = Json::object()) {
    const Json all = power::rows(f, trials);
    const Json& r = power::rowOf(all, id);
    return r["state"].str("") + " " + r["why"].str("");
  };
  CHECK(row(Json(), "wake") == "new unknown" && row(Json(), "restart") == "new unknown" && row(Json(), "picture") == "new unknown" && row(Json(), "bios") == "new unknown", "semmiből");
  CHECK(row(facts(), "wake") == "new armed" && row(facts(), "firmware") == "yes told" && row(facts(), "picture") == "no console" && row(facts(), "back") == "new signin", "egy átlagos gép");
  CHECK(row(facts().set("nets", Json::array().push(net("A4:BB:6D:01:02:03", "", true, false))), "wake") == "set arm", "nincs engedélyezve");
  CHECK(row(facts().set("nets", Json::array().push(net("A4:BB:6D:01:02:03", "", false, false))), "wake") == "no card", "nem tud");
  CHECK(row(facts().set("nets", Json::array().push(net("A4:BB:6D:01:02:03", "", false, true))), "wake") == "no card", "nem tud, de azt mondja, be van kapcsolva");
  CHECK(row(facts().set("console", Json::object().set("amt", true)), "picture") == "new amt" && row(facts().set("console", Json::object().set("controller", true)), "keys") == "new controller", "ami még nem bizonyíték");
  CHECK(row(facts().set("service", "none"), "back") == "set service", "szolgáltatás nélkül");
  const Json done = Json::object().set("restart", Json::object().set("back", 5)).set("wake", Json::object().set("at", 5));
  CHECK(row(facts(), "back", done) == "yes proven" && row(facts(), "wake", done) == "yes proven" && row(facts(), "poweron", done) == "new off" && row(facts(), "picture", done) == "no console", "valódi próba után");
}

/** An app from before all this: what it does not know it drops. */
void silent() {
  silentMs = 40;
  Pc pc;
  App host("PC", "windows", "", &pc, false), mac("Mac", "mac", "");
  {
    Session s(mac, host, "pc", true, "eszkoz-1", true);
    CHECK(until([&] { return mac.last()["why"].str("") == "old"; }), "nem derült ki, hogy régi: " + mac.last().dump());
    CHECK(mac.last()["open"].b(false) && !mac.last()["can"].b(true), mac.last().dump());
    mac.ask(restart("windows"));
    CHECK(until([&] { return mac.way() == "no"; }) && mac.last()["way"]["why"].str("") == "old", mac.last().dump());
    CHECK(pc.restarts.empty(), "újraindult");
    { // (only slow: it answers in the end)
      std::lock_guard<std::mutex> lock(s.m);
      s.held = false;
    }
    s.say(0, Json::object().set("power", "hello"));
    CHECK(until([&] { return mac.last()["can"].b(false) && mac.last()["why"].str("x").empty(); }), "a késve válaszoló gép: " + mac.last().dump());
  }
  CHECK(until([&] { return mac.last()["why"].str("") == "offline"; }), mac.last().dump());
  rest(80); // (and its timer does not come after it is gone)
  CHECK(mac.last()["why"].str("") == "offline", mac.last().dump());
  {
    Session s(mac, host);
    CHECK(until([&] { return mac.last()["can"].b(false); }), "a válaszoló gép");
    rest(80);
    CHECK(mac.last()["can"].b(false) && mac.last()["why"].str("x").empty(), mac.last().dump());
  }
  mac.x->noPassage("kezi", false); // (shared by hand, no channel with it)
  CHECK(until([&] { return mac.last("kezi")["why"].str("") == "service" && mac.last("kezi")["open"].b(); }), mac.last("kezi").dump());
  mac.x->noPassage("regi", true); // (not even an answer)
  CHECK(until([&] { return mac.last("regi")["why"].str("") == "old"; }), mac.last("regi").dump());
  mac.ask(Json::object().set("online", true), "regi");
  rest(10);
  CHECK(mac.last("regi")["open"].b(false), "a fiók szerint ott van");
  mac.ask(Json::object().set("online", false), "regi");
  CHECK(until([&] { return !mac.last("regi")["open"].b(true); }) && mac.last("regi")["why"].str("") == "offline", mac.last("regi").dump());
  silentMs = 6000;
}

}  // namespace

int main(int argc, char** argv) {
  const std::pair<const char*, std::function<void()>> parts[] = {
      {"tables", tables}, {"rules", ruleCases}, {"packets", packets}, {"report", report}, {"kept", kept}, {"itself", atItself}, {"windows", twoWindows}, {"restart", [] { way("windows"); }}, {"firmware", [] { way("firmware"); }},
      {"refusals", refusals}, {"broken", brokenOff}, {"replay", replay}, {"wake", waking}, {"proof", notProven}, {"watching", onlyWatching}, {"hostile", hostile}, {"silent", silent}};
  Loop::exactTimers = true;
  for (const auto& p : parts) {
    if (argc > 1 && std::strcmp(argv[1], p.first)) continue;
    const double at = nowMs();
    const int before = failures;
    p.second();
    std::printf("%-10s %s (%.0f ms)\n", p.first, failures == before ? "rendben" : "HIBÁS", nowMs() - at);
    std::fflush(stdout);
  }
  for (const fs::path& p : made) {
    std::error_code e;
    fs::remove_all(p, e);
  }
  std::printf("power_test: %d ellenőrzés, %d hiba\n", checks, failures);
  return failures || !checks ? 1 : 0;
}
