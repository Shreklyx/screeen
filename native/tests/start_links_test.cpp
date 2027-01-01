// Which connections „Indítás és BIOS” has (core/start_links.h), and when: the account's list changes, windows open and close,
// another computer has to help with waking one. No connection is really made here (tests/power_session.py does).
#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "start_links.h"

using namespace ss;

static int checks = 0, failures = 0;
static void check(bool ok, const std::string& what, int line) {
  ++checks;
  if (ok) return;
  ++failures;
  std::printf("HIBA (%d. sor): %s\n", line, what.c_str());
}
#define CHECK(ok, what) check((ok), (what), __LINE__)

static std::string joined(const std::vector<std::string>& v) {
  std::string s;
  for (const std::string& one : v) s += (s.empty() ? "" : " ") + one;
  return s;
}

/** The app around it: what is open, what was asked, whose words changed. */
struct App {
  std::vector<std::string> open, asked, changed;
  std::map<std::string, power::Links::Says> says;
  power::Links links;
  App() : links(setup()) {}
  power::Links::Setup setup() {
    power::Links::Setup s;
    s.open = [this](const std::string& room, power::Links::Says to) -> std::shared_ptr<void> {
      open.push_back(room);
      says[room] = std::move(to);
      return std::shared_ptr<void>(nullptr, [this, room](void*) { open.erase(std::find(open.begin(), open.end(), room)); });
    };
    s.ask = [this](const Json& r) {
      std::string one = r["host"].str("");
      for (const char* what : {"online", "forget", "wake"})
        if (r[what].isBool()) one += std::string(r[what].b() ? "+" : "-") + what;
      if (r.has("help")) one += std::to_string(int(r["help"].num()));
      asked.push_back(one);
    };
    s.changed = [this](const std::string& host) { changed.push_back(host); };
    return s;
  }
  std::string took() {
    const std::string s = joined(asked);
    asked.clear();
    return s;
  }
};

static Json computer(const char* id, std::vector<std::pair<const char*, const char*>> rooms, bool online = true) {
  Json list = Json::array();
  for (const auto& r : rooms) list.push(Json::object().set("code", r.first).set("kind", r.second));
  return Json::object().set("id", id).set("name", id).set("os", "windows").set("online", online).set("rooms", list);
}
static Json account(std::vector<Json> computers) {
  Json list = Json::array();
  for (const Json& c : computers) list.push(c);
  return Json::object().set("user", "anna").set("computer", "mac").set("computers", list);
}
static Json wake(const char* host, const char* state) { return Json::object().set("type", "power").set("what", "of").set("host", host).set("wake", Json::object().set("state", state)); }

int main() {
  const Json mac = computer("mac", {}), pc = computer("pc", {{"szoba1", "remote"}, {"film22", "screen"}}), off = computer("pc", {{"szoba1", "remote"}}, false);
  {
    App a;
    a.links.look("pc", true);
    CHECK(a.open.empty() && !a.links.online("pc"), "fiók nélkül kapcsolódik");
    a.links.account(account({mac, pc}), {});
    CHECK(joined(a.open) == "szoba1" && a.links.online("pc"), "a megnézett gép irányítható szobájához: " + joined(a.open));
    CHECK(a.took() == "mac+online pc+online", "ki van ott");
    a.links.account(account({mac, pc}), {});
    CHECK(a.took().empty() && a.open.size() == 1, "ugyanaz a lista újra");
    a.says["szoba1"]("Kapcsolódás a géphez…");
    a.says["szoba1"]("Kapcsolódás a géphez…");
    CHECK(a.links.says("pc") == "Kapcsolódás a géphez…" && joined(a.changed) == "pc", "mit mond");
    // a window with its picture has the connection: this one goes, and is back when that is closed
    a.links.taken({"pc"});
    CHECK(a.open.empty() && a.links.says("pc").empty() && a.changed.size() == 2, "a képes ablak mellett");
    a.says["szoba1"]("egy régi szó");
    CHECK(a.links.says("pc").empty() && a.changed.size() == 2, "a bontott kapcsolat még beszél");
    a.links.taken({});
    CHECK(joined(a.open) == "szoba1", "a képes ablak után");
    a.says["szoba1"]("Új");
    CHECK(a.links.says("pc") == "Új", "az új kapcsolat szava");
    // it goes, and is back – in another room
    a.links.account(account({mac, off}), {});
    CHECK(a.open.empty() && a.took() == "pc-online" && !a.links.online("pc"), "a gép elment");
    a.links.account(account({mac, computer("pc", {{"szoba9", "gaming"}})}), {});
    CHECK(joined(a.open) == "szoba9" && a.took() == "pc+online", "másik szobával jött vissza");
    a.links.account(account({mac, computer("pc", {{"film22", "screen"}})}), {});
    CHECK(a.open.empty(), "nézős szobába is bement");
    a.links.account(account({mac, pc}), {});
    a.links.look("pc", false);
    CHECK(a.open.empty(), "a nézet bezárása után is nyitva maradt");
    a.links.look("pc", true);
    a.links.account(account({mac}), {});
    CHECK(a.open.empty() && a.took() == "pc+forget", "a fiókból eltávolított gép");
    a.links.account(Json(), {});
    CHECK(a.took() == "mac+forget", "kijelentkezés után");
  }
  { // not let in, and then approved by another device of the account: asked again, by itself
    auto with = [&](const Json& computers, bool here) {
      Json devices = Json::array();
      devices.push(Json::object().set("id", "pc").set("approved", true)).push(Json::object().set("id", "mac").set("approved", here));
      return Json(computers).set("devices", devices);
    };
    App a;
    a.links.look("pc", true);
    a.links.account(with(account({mac, pc}), false), {});
    const auto first = a.says["szoba1"];
    first("Ez a gép nem engedi be ezt az eszközt.");
    a.says.clear();
    a.links.account(with(account({mac, pc}), false), {});
    CHECK(a.says.empty() && a.open.size() == 1, "ugyanazzal a listával újra próbálta");
    a.links.account(with(account({mac, pc}), true), {});
    CHECK(a.says.count("szoba1") && a.open.size() == 1 && a.links.says("pc").empty() && a.changed.size() == 2, "jóváhagyás után újra");
    first("egy régi szó");
    CHECK(a.links.says("pc").empty(), "az elutasított kapcsolat még beszél");
    a.says["szoba1"]("");
    a.says.clear();
    a.links.account(with(account({mac, pc}), false), {});
    CHECK(a.says.empty() && a.open.size() == 1, "ami él, azt nem bontja");
  }
  { // this very computer is never connected to
    App a;
    a.links.account(account({computer("mac", {{"sajat1", "remote"}})}), {});
    a.links.look("mac", true);
    CHECK(a.open.empty(), "saját magához kapcsolódott");
  }
  const Json home1 = computer("otthoni", {{"otthon1", "remote"}}), home2 = computer("garazs", {{"garazs1", "remote"}}), seen = computer("tv", {{"tv1", "screen"}});
  { // woken by another one, that is connected to for it – and no longer than that
    App a;
    a.links.account(account({mac, off, home1, home2, seen}), {});
    a.links.look("pc", true);
    a.took();
    a.links.wake("pc");
    CHECK(a.took() == "pc+wake2" && a.open.empty(), "még nem kell segítség");
    a.links.told(wake("pc", "asked"));
    CHECK(joined(a.open) == "garazs1 otthon1", "a segítők: " + joined(a.open));
    a.links.told(wake("pc", "asked"));
    a.links.told(wake("masik", "sent"));
    CHECK(a.open.size() == 2, "másik gép híre");
    a.links.told(wake("pc", "sent"));
    CHECK(a.open.empty(), "a segítők nyitva maradtak");
    a.links.told(wake("pc", "asked"));
    CHECK(a.open.empty(), "kérés nélkül kapcsolódott");
  }
  { // on its own network nobody else is needed; those that are connected already are no helpers to wait for
    App a;
    a.links.account(account({mac, off, home1, home2}), {"otthoni"});
    a.links.look("garazs", true);
    a.took();
    a.links.wake("pc");
    CHECK(a.took() == "pc+wake0" && joined(a.open) == "garazs1", "a már meglévő kapcsolatok");
    a.links.told(wake("pc", "asked"));
    CHECK(joined(a.open) == "garazs1", "újat nyitott");
    a.links.told(wake("pc", "no"));
    CHECK(joined(a.open) == "garazs1", "a nézett gépét is bontotta");
  }
  { // no more than four
    App a;
    std::vector<Json> many = {mac, off};
    std::vector<std::string> names;
    for (int i = 0; i < 9; ++i) names.push_back("gep" + std::to_string(i));
    for (const std::string& n : names) many.push_back(computer(n.c_str(), {{n.c_str(), "remote"}}));
    a.links.account(account(many), {});
    a.took();
    a.links.wake("pc");
    a.links.told(wake("pc", "asked"));
    CHECK(a.asked.back() == "pc+wake4" && a.open.size() == 4, "ennyi segítő: " + std::to_string(a.open.size()));
  }
  std::printf("start_links_test: %d ellenőrzés, %d hiba\n", checks, failures);
  return failures || !checks ? 1 : 0;
}
