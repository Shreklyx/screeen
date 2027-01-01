// The Windows app's „Indítás és BIOS” window, without Windows and without a computer: every state that the words' own test
// knows (test/fixtures/power-words.json) is drawn, in a narrow window and in a wide one, and the mouse and the keys are used
// on it. What matters most: nothing is restarted before it was asked and answered. A local simulation, on a Mac: the real
// window round it is start_window.cpp's, and only Windows shows that.
//   windows_start_test [FOLDER]   … and its pictures go into the folder (started from the repository's)
#include <cstdio>
#include <fstream>
#include <sstream>

#include "start_screen.h"
#include "starts.h"
#include "use.h"

namespace ss::ui {
namespace {

struct TestStart : StartScreen {
  std::vector<std::string> done;
  std::wstring title;
  double clock = 1000, time = 0;
  float W = kFirstW, H = kFirstH;
  float drawn = 0, contentHeight = 0; // (use.h looks at them: the main window scrolls)
  bool boxShown(int) const { return false; }

  const Json& of() const { return of_; }
  int fronts = 0;
  bool gone = false;
  void front() override { fronts++; }
  void close() override { gone = true; }
  void does(const std::string& what, bool attended) override { done.push_back(what + (attended ? "+" : "")); }
  void redraw() override {}
  void rename(const std::wstring& t) override { title = t; }
  double wall() override { return time; }

  void frame(float scale, float wider) {
    clock += 40;
    anim.frame(clock);
    canvas.begin(W, H, scale, wider);
    StartScreen::draw(W, H);
    canvas.end();
  }
  /** As it is once nothing moves. */
  void draw(float scale = 1, float wider = 1) {
    for (int i = 0; i < 70; i++) {
      frame(0.1f, wider);
      if (!anim.active()) break;
    }
    frame(scale, wider);
  }
  void press(float x, float y) {
    moved(x, y);
    down(x, y);
    up(x, y);
    left();
  }
  bool click(int id) {
    for (const Hit& h : hits)
      if (h.id == id) return press(h.r.cx(), h.r.cy()), true;
    return false;
  }
  bool there(int id) {
    draw();
    return std::any_of(hits.begin(), hits.end(), [&](const Hit& h) { return h.id == id; });
  }
  std::string took() {
    std::string all;
    for (const std::string& d : done) all += (all.empty() ? "" : " ") + d;
    done.clear();
    return all;
  }
};

/** All that the page says is there to be read, and whole: from the top to the end of it. */
std::string missing(TestStart& w) {
  std::vector<std::string> wanted;
  const powerwords::Page& p = w.page();
  for (const std::string& s : {p.name, p.line, p.checked, p.verdict, p.wayTitle, p.wayNote, p.wake, p.rows.empty() ? "" : std::string("Mit tud ez a gép?"), p.values.empty() ? "" : p.valuesTitle}) wanted.push_back(s);
  for (const auto& b : p.buttons) wanted.push_back(b.title), wanted.push_back(b.id == "check" ? "" : b.why);
  for (const auto& r : p.rows) wanted.push_back(r.title), wanted.push_back(r.badge), wanted.push_back(r.why);
  for (const auto& s : p.way) wanted.push_back(s.time), wanted.push_back(s.text);
  for (const auto& v : p.values) wanted.push_back(v.name), wanted.push_back(v.value), wanted.push_back(v.from);
  std::string out;
  const float H = std::exchange(w.H, 6000);
  w.draw();
  for (const std::string& s : wanted)
    if (!s.empty() && std::none_of(w.canvas.said().begin(), w.canvas.said().end(), [&](const auto& one) { return one.first == widen(s); })) out += " „" + s + "”";
  // … none of it over another, or beside the window
  const auto& said = w.canvas.said();
  for (size_t i = 0; i < said.size(); i++) {
    const Rect& r = said[i].second;
    if (r.x < 0 || r.right() > w.W + 0.5f || r.y < 0) out += " kilóg: „" + narrow(said[i].first) + "” " + where(r);
    for (size_t j = 0; j < i; j++)
      if (over(r.inset(0, 2), said[j].second.inset(0, 2))) out += " egymáson: „" + narrow(said[i].first) + "” " + where(r) + " és „" + narrow(said[j].first) + "” " + where(said[j].second);
  }
  w.H = H;
  return out;
}

void run() {
  std::ifstream in("test/fixtures/power-words.json");
  std::stringstream all;
  all << in.rdbuf();
  const Json cases = Json::parse(all.str());
  check(cases.size() > 50, "the words' cases are there: " + std::to_string(cases.size()));
  auto named = [&](const std::string& title) -> const Json& {
    for (const Json& c : cases.items())
      if (c["title"].str("") == title) return c;
    check(false, "there is such a case: " + title);
    return cases.items()[0];
  };
  auto shown = [](TestStart& w, const Json& c) {
    w.time = c["now"].num(0);
    w.show(c["of"], c["name"].str(""), c["online"].b(false));
  };

  /* ---- every state, drawn */

  for (const float W : {StartScreen::kLeastW, StartScreen::kFirstW, 1500.0f}) {
    std::string wrong;
    for (const Json& c : cases.items()) {
      TestStart w;
      w.W = W;
      shown(w, c);
      const std::string bad = missing(w);
      w.H = StartScreen::kLeastH;
      for (const float wider : {1.0f, 1.06f}) {
        w.draw(1, wider);
        const std::string look = wrongWith(w, {widen(w.page().name)}); // (a long name may end in …)
        if (!look.empty()) wrong += "\n      " + c["title"].str("") + ":" + look;
      }
      if (!bad.empty()) wrong += "\n      " + c["title"].str("") + ":" + bad;
    }
    check(wrong.empty(), "every state can be read, " + std::to_string(int(W)) + " wide" + wrong);
  }

  /* ---- its pictures */

  auto picture = [&](const std::string& title, const std::string& file, float H) {
    TestStart w;
    w.H = H;
    shown(w, named(title));
    w.show(w.of(), "Irodai gép", named(title)["online"].b(false));
    look(w, file);
  };
  picture("egy átlagos PC, minden megvan", "win-inditas-1", 1290);
  picture("újraindítás: desk", "win-inditas-2-visszatert", StartScreen::kFirstH);
  picture("nem tudni, megkapta-e", "win-inditas-3-nem-tudni", StartScreen::kFirstH);
  picture("ébresztés egy másik gépen át", "win-inditas-4-ebresztes", StartScreen::kFirstH);
  picture("a saját gép, a szolgáltatás is megnézte", "win-inditas-5-sajat", StartScreen::kFirstH);

  /* ---- nothing is asked of the computer before it was read and answered */

  const Json &ready = named("egy átlagos PC, minden megvan"), &busy = named("újraindítás: going"), &off = named("ugyanaz, amikor nincs ott");
  TestStart w;
  shown(w, ready);
  check(w.title == L"Indítás és BIOS – " + widen(w.page().name) && w.took().empty() && !w.asking(), "the window is called after the computer, and asks nothing by itself");
  check(press(w, L"Kompatibilitás ellenőrzése") && w.took() == "check", "looked at again: only when it is pressed");
  check(!press(w, L"Ébresztés") && !press(w, L"BIOS megnyitása távolról") && w.took().empty(), "what it cannot do now does nothing");
  check(press(w, L"Újraindítás és visszakapcsolódás") && w.asking() && w.took().empty() && reads(w, L"Mentsd el a gépen a nyitott munkáidat"), "a restart is asked about first: what is open there has to be saved");
  look(w, "win-inditas-6-kerdes");
  check(!w.there(S_CHECK) && !w.there(S_WAKE) && !w.there(S_TICK) && w.there(S_YES) && w.there(S_NO), "only the question can be pressed");
  w.wheel(300, 300, -5);
  check(w.key(VkReturn, {}) && w.key(VkSpace, {}) && w.asking() && w.took().empty(), "Enter and the space bar, pressed for something else, are no answer");
  check(press(w, L"Mégse") && !w.asking() && w.took().empty(), "Mégse: nothing happens");
  press(w, L"Újraindítás és visszakapcsolódás");
  check(w.key(VkEscape, {}) && !w.asking() && w.took().empty(), "Esc too");
  press(w, L"Újraindítás és visszakapcsolódás");
  check(press(w, L"Újraindítás") && w.took() == "restart" && !w.asking(), "said yes: once");
  check(!press(w, L"Újraindítás") || w.took().empty(), "… and only once");

  // into the firmware's menu: somebody has to be at it
  check(press(w, L"Újraindítás az UEFI-be – helyi kezeléssel") && w.asking() && reads(w, L"A BIOS-ból a PC-nél tudsz kilépni.") && w.took().empty(), "into the firmware's menu: what becomes of the picture is said first");
  look(w, "win-inditas-7-uefi");
  check(!press(w, L"Újraindítás az UEFI-be") && !w.there(S_YES) && w.took().empty(), "it cannot be pressed until somebody is said to be at the computer");
  check(press(w, L"Van valaki a gépnél, aki folytatni tudja") && w.there(S_YES), "… confirmed: now it can");
  press(w, L"Van valaki a gépnél, aki folytatni tudja");
  check(!w.there(S_YES), "… and taken back");
  press(w, L"Van valaki a gépnél, aki folytatni tudja");
  look(w, "win-inditas-8-uefi-megerositve");
  check(press(w, L"Újraindítás az UEFI-be") && w.took() == "firmware+" && !w.asking(), "asked for, with what was confirmed");
  press(w, L"Újraindítás az UEFI-be – helyi kezeléssel");
  check(!w.there(S_YES) && press(w, L"Mégse"), "the next time it has to be confirmed anew");

  // what the question is about cannot be done any more: it goes, and nobody's press counts for it
  press(w, L"Újraindítás és visszakapcsolódás");
  w.draw();
  const Rect yes = [&] {
    for (const Hit& h : w.hits)
      if (h.id == S_YES) return h.r;
    return Rect{};
  }();
  w.moved(yes.cx(), yes.cy());
  w.down(yes.cx(), yes.cy());
  shown(w, busy);
  w.up(yes.cx(), yes.cy());
  check(!w.asking() && w.took().empty(), "a restart has begun meanwhile: the question goes, and what was being pressed is no answer");
  shown(w, off);
  check(!w.there(S_RESTART) && press(w, L"Ébresztés") && w.took() == "wake", "not there: it can be woken");

  /* ---- a restart that is followed */

  shown(w, named("újraindítás: desk"));
  check(press(w, L"Asztal megnyitása") && press(w, L"Rendben") && w.took() == "open done", "back again: its desktop can be opened, the steps put away");
  shown(w, named("újraindítás: gone"));
  check(!w.there(S_RESTART) && !w.there(S_OPEN) && w.there(S_DONE), "not back yet: no second request, no desktop to open");

  /* ---- this computer itself */

  shown(w, named("a saját gép, a szolgáltatás is megnézte"));
  check(w.there(S_CHECK) && !w.there(S_RESTART) && !w.there(S_FIRMWARE) && !w.there(S_WAKE) && !w.there(S_CONSOLE) && !reads(w, L"Újraindítás és visszakapcsolódás"), "at the computer itself: only looked at");

  /* ---- the keys alone */

  TestStart k;
  shown(k, ready);
  k.W = StartScreen::kLeastW, k.H = StartScreen::kLeastH;
  auto presses = [&](int vk, Mods m = {}) { const bool used = k.key(vk, m); return k.draw(), used; };
  k.draw();
  check(k.hits.size() < 4, "a low window: not everything is in sight");
  presses(VkTab);
  check(presses(VkReturn) && k.took() == "check", "the first key: the first button");
  presses(VkTab);
  check(presses(VkSpace) && k.asking() && k.took().empty(), "the next one: a restart, asked about");
  check(presses(VkReturn) && !k.asking() && k.took().empty(), "the first thing the keys are on is Mégse");
  presses(VkEnd);
  check(!k.there(S_FIRMWARE), "(scrolled to the end: the next button is out of sight)");
  presses(VkTab);
  check(k.there(S_FIRMWARE), "what the keys are on comes into sight");
  presses(VkTab, {false, true, false});
  presses(VkTab);
  presses(VkReturn);
  presses(VkTab); // (from Mégse round to the tick: there is nothing else to press yet)
  presses(VkSpace);
  check(k.there(S_YES), "ticked with the space bar");
  for (int i = 0; i < 2; i++) presses(VkTab);
  check(presses(VkReturn) && k.took() == "firmware+", "… and said yes with the keys");
  check(presses(VkEnd) && reads(k, L"Ethernet") && presses(VkHome) && reads(k, L"Kompatibilitás ellenőrzése"), "to the end and back");
  check(presses(VkPageDown) && presses(VkPageUp) && presses(VkDown) && presses(VkUp) && !presses('A') && !presses(VkEscape) && !presses(VkTab, {true, false, false}) && !presses(VkUp, {false, false, true}), "what is the window's own, and what is not");

  /* ---- the wheel and the bar */

  auto top = [&] {
    k.draw();
    for (const auto& [text, r] : k.canvas.said())
      if (text == widen(k.page().name)) return r.y;
    return -9999.0f;
  };
  const float first = top();
  k.wheel(300, 300, -2);
  const float rolled = top();
  check(rolled < first - 100, "the wheel scrolls");
  k.wheel(300, 300, 50);
  check(std::fabs(top() - first) < 1, "… no further than the top");
  k.moved(k.W - 5, 30);
  k.draw();
  k.down(k.W - 5, 30);
  k.moved(k.W - 5, 130);
  const float held = top();
  k.up(k.W - 5, 130);
  check(held < first - 100 && std::fabs(top() - held) < 1 && k.took().empty(), "the bar, held, too");
  k.key(VkEnd, {});
  k.W = 1200, k.H = 1400;
  check(std::fabs(top() - first) < 1, "a window that has room for everything is at the top again");

  /* ---- another day */

  k.H = StartScreen::kFirstH;
  check(reads(k, L"Utolsó ellenőrzés: ma "), "looked at today");
  k.time += 24 * 3600e3;
  k.again();
  check(reads(k, L"Utolsó ellenőrzés: tegnap ") && !reads(k, L"Utolsó ellenőrzés: ma "), "the window stays open until the next day: it was yesterday");
}

/* ------------------------------------------------ the windows, and what their presses come to */

/** The app around them: what was asked of the exchange, which quiet connections there are, what else it had to do. */
struct TestApp {
  std::vector<home::Computer> list;
  std::vector<std::string> asked, did;
  std::set<std::string> connected;
  std::map<std::string, power::Links::Says> says;
  std::vector<std::shared_ptr<TestStart>> made;
  std::function<void()> closes; // as if its user closed the newest one
  Json kept = Json::object();
  bool none = false; // (no window can be made)
  Starts starts{setup()};

  Starts::Setup setup() {
    Starts::Setup s;
    s.window = [this](Starts::Does does, std::function<void()> closed) -> std::shared_ptr<StartScreen> {
      if (none) return nullptr;
      struct Told : TestStart {
        Starts::Does to;
        void does(const std::string& what, bool attended) override {
          const Starts::Does does = to; // (as the real one does: what is pressed may close it)
          does(what, attended);
        }
      };
      auto w = std::make_shared<Told>();
      w->to = std::move(does);
      made.push_back(w);
      closes = std::move(closed);
      return w;
    };
    s.computers = [this] { return list; };
    s.connect = [this](const std::string& room, power::Links::Says to) -> std::shared_ptr<void> {
      connected.insert(room);
      says[room] = std::move(to);
      return std::shared_ptr<void>(nullptr, [this, room](void*) { connected.erase(room); });
    };
    s.ask = [this](const Json& r) {
      std::string one = r["host"].str("");
      for (const char* k : {"check", "done", "restart", "near", "wake", "help", "online", "forget"})
        if (r.has(k)) one += std::string(" ") + k + (r[k].isString() ? "=" + r[k].str() : r[k].isNumber() ? "=" + std::to_string(int(r[k].num())) : r[k].b() ? "" : "-");
      asked.push_back(one);
    };
    s.desktop = [this](const std::string& c) { did.push_back("desktop " + c); };
    s.here = "ANNA-PC";
    s.kept = [this] { return kept; };
    s.look = [this] { did.push_back("look"); };
    return s;
  }
  static std::string joined(std::vector<std::string>& v) {
    std::string all;
    for (const std::string& s : v) all += (all.empty() ? "" : "|") + s;
    v.clear();
    return all;
  }
  std::string tookAsked() { return joined(asked); }
  std::string tookDid() { return joined(did); }
  void settle(const std::string& with = "") {
    Json computers = Json::array();
    for (const home::Computer& c : list)
      computers.push(Json::object().set("id", c.id).set("name", c.name).set("os", c.os).set("online", c.online).set("rooms", Json::array().push(Json::object().set("code", "szoba-" + c.id).set("kind", "remote"))));
    starts.settle(list.empty() ? Json() : Json::object().set("user", "anna").set("computer", "pc").set("computers", computers), with);
  }
};

home::Computer computer(const char* id, const char* name, bool online, bool own = false) {
  home::Computer c;
  c.id = id, c.name = name, c.os = "windows", c.online = online, c.own = own;
  return c;
}

void windows(const Json& ready) {
  TestApp a;
  check(a.tookAsked() == "", "what is known of them from before is asked for (" + std::to_string(a.made.size()) + ")");
  a.list = {computer("pc", "ANNA-PC", true, true), computer("iroda", "Irodai gép", true), computer("regi", "Régi laptop", false)};
  a.settle();
  a.tookAsked();
  const std::string iroda = "szoba-iroda";
  a.starts.open("nincs");
  a.starts.open("pc");
  check(a.made.empty() && a.connected.empty(), "no window for what is not one of the account's others");
  a.none = true;
  a.starts.open("iroda");
  check(a.connected.empty() && !a.starts.windowOf("iroda"), "Windows made no window: nothing is left behind");
  a.none = false;
  a.starts.open("iroda");
  check(a.made.size() == 1 && a.made[0]->fronts == 1 && a.connected == std::set<std::string>{iroda}, "looked at: a window, and a quiet connection");
  a.starts.open("iroda");
  check(a.made.size() == 1 && a.made[0]->fronts == 2, "… once: the same one comes to the front");
  TestStart& w = *a.made[0];
  a.says[iroda]("Kapcsolódás a géphez…");
  check(reads(w, L"Kapcsolódás a géphez…") && w.title == L"Indítás és BIOS – Irodai gép", "what the connection says is read there");
  a.says[iroda]("");
  auto told = [&](const Json& of) { a.starts.told(Json(of).set("type", "power").set("what", "of").set("host", "iroda")); };
  told(ready["of"]);
  check(reads(w, L"Kapcsolódva") && reads(w, L"Irodai gép"), "… and what the computer told, under the account's name for it");
  press(w, L"Kompatibilitás ellenőrzése");
  press(w, L"Újraindítás és visszakapcsolódás");
  check(a.tookAsked() == "iroda check", "looked at again; a restart is not asked for yet");
  press(w, L"Újraindítás");
  check(a.tookAsked() == "iroda restart=windows", "… now it is, of that one");
  press(w, L"Újraindítás az UEFI-be – helyi kezeléssel");
  press(w, L"Van valaki a gépnél, aki folytatni tudja");
  press(w, L"Újraindítás az UEFI-be");
  check(a.tookAsked() == "iroda restart=firmware near", "into its firmware: with what was confirmed");
  told(Json(ready["of"]).set("way", Json::object().set("how", "windows").set("state", "desk").set("times", Json::array().push(Json::array().push("sent").push(1)).push(Json::array().push("desk").push(2)))));
  check(press(w, L"Asztal megnyitása") && a.tookDid() == "desktop iroda" && press(w, L"Rendben") && a.tookAsked() == "iroda done", "back: its desktop, or the steps put away");

  // the app's window has a connection with it: that one is enough
  a.settle("iroda");
  check(a.connected.empty() && !a.made[0]->gone, "watched by the app's window: no second connection, the same window here");
  a.settle();
  check(a.connected == std::set<std::string>{iroda}, "… and back with that one's end");

  // one that is off
  a.starts.open("regi");
  a.tookAsked();
  check(a.made.size() == 2 && a.connected.size() == 1, "one that is not there: a window, no connection");
  TestStart& off = *a.made[1];
  Json known = ready["of"];
  a.starts.told(Json(known).set("type", "power").set("what", "of").set("host", "regi").set("open", false));
  check(press(off, L"Ébresztés") && a.tookAsked() == "regi wake help=0", "woken (the other one is connected to already: no connection more to wait for)");
  a.starts.told(Json(known).set("type", "power").set("what", "of").set("host", "ismeretlen"));

  // closed by its user; removed from the account; signed out
  a.closes();
  check(!a.starts.windowOf("regi") && a.starts.windowOf("iroda"), "closed by its user: that one");
  a.list.erase(a.list.begin() + 1);
  a.settle();
  check(a.made[0]->gone && !a.starts.windowOf("iroda") && a.connected.empty() && a.tookAsked() == "iroda forget", "removed from the account: its window goes, and what was known of it");

  // this computer itself
  a.starts.open("");
  TestStart& here = *a.made[2];
  check(a.tookDid() == "look" && reads(here, L"ANNA-PC") && a.tookAsked().empty(), "this one: nothing is known yet, so it is looked at; nothing is asked of anybody");
  check(!press(here, L"Ellenőrzés…") && a.tookDid().empty(), "… once at a time");
  Json report = ready["of"]["report"];
  a.starts.looked(Json::object().set("report", report));
  check(reads(here, L"Ébresztés alvásból, hibernálásból") && !reads(here, L"Újraindítás és visszakapcsolódás") && press(here, L"Kompatibilitás ellenőrzése") && a.tookDid() == "look", "what came of it; and again when it is pressed");
  a.starts.looked(Json::object());
  check(reads(here, L"Ébresztés alvásból, hibernálásból") && here.there(S_CHECK), "nothing came of it: what was known before stays");
  a.closes();
  Json facts = report["facts"];
  facts.set("at", facts["at"].num(0) + 60e3);
  a.kept = Json::object().set("report", Json(report).set("facts", facts));
  a.starts.open("");
  check(a.made.size() == 4 && a.tookDid().empty() && a.made[3]->of()["report"]["facts"]["at"].num() == facts["at"].num(), "opened again: what its background program found since, without looking anew");
  facts.set("at", 5);
  a.kept = Json::object().set("report", Json(report).set("facts", facts));
  a.starts.open("");
  check(a.made[3]->of()["report"]["facts"]["at"].num() > 5, "… never an older one");
  a.list.clear();
  a.settle();
  check(a.starts.windowOf("") != nullptr, "signed out: this computer can still be looked at");
}

/** The app ends: they go, and nothing calls back into it. */
void ends() {
  std::vector<std::shared_ptr<TestStart>> made;
  power::Links::Says late;
  {
    TestApp a;
    a.list = {computer("iroda", "Irodai gép", true)};
    a.settle();
    a.starts.open("iroda");
    a.starts.open("");
    made = a.made;
    late = a.says["szoba-iroda"];
  }
  late("Egy késői szó");
  check(made.size() == 2 && made[0]->gone && made[1]->gone, "with the app's end its windows go");
}

}  // namespace
}  // namespace ss::ui

int main(int argc, char** argv) {
  setenv("TZ", "UTC", 1);
  if (argc > 1) ss::ui::pictures = argv[1];
  ss::ui::run();
  {
    std::ifstream in("test/fixtures/power-words.json");
    std::stringstream all;
    all << in.rdbuf();
    const ss::Json cases = ss::Json::parse(all.str());
    for (const ss::Json& c : cases.items())
      if (c["title"].str("") == "egy átlagos PC, minden megvan") ss::ui::windows(c);
  }
  ss::ui::ends();
  printf(ss::ui::failures ? "%d FAILED\n" : "all passed\n", ss::ui::failures);
  return ss::ui::failures ? 1 : 0;
}
