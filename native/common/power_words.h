// „Indítás és BIOS” of one of the account's computers, as it is shown: what the computer can do about its own start, and why it
// cannot; what was asked of it and how far that is; what is known of its firmware, from where and since when – the same on the
// Mac and on Windows; the apps only draw it. (The page shows the same: public/power-words.js; both are held to
// test/fixtures/power-words.json.) Made from the exchange's {type: power, what: of} (core/exchange.h). Nothing is said that the
// computer, or a connection to it, has not told: a computer that is not there may be off, asleep, or only out of reach.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "json.h"
#include "power_rules.h"

namespace ss::powerwords {

inline constexpr const char* kName = "Indítás és BIOS";
inline constexpr const char* kNoConsole = "Ezen a gépen a Windows indulása előtti kép és vezérlés nem érhető el a Zeyluból.";

struct Button {
  std::string id, title, why; // check wake restart firmware console; why: it does nothing now
  bool on = false;
};
struct Row {
  std::string id, title, state, badge, why; // (state: yes set no new)
};
struct Step {
  std::string time, text, kind; // kind: done now bad
};
struct Value {
  std::string name, value, from;
};
struct Page {
  std::string name, line, checked, verdict, verdictState; // (verdictState: yes no new)
  bool there = false;                                     // there is a connection with it, and it lets this device ask
  std::vector<Button> buttons;
  std::vector<Row> rows;
  std::string wayTitle, wayNote; // a restart that was asked for from here
  std::vector<Step> way;
  bool wayOver = false; // (it can be put away)
  bool wayOpen = false; // (its desktop can be opened: nobody has looked at it since)
  std::string wake;     // what became of waking it
  bool wakeBad = false;
  std::string valuesTitle;
  std::vector<Value> values;
};
/** Before a restart. tick: what has to be confirmed before `yes` can be pressed ("": nothing). */
struct Question {
  std::string title, text, tick, yes, no = "Mégse";
};

inline std::tm timeOf(double ms) {
  const std::time_t t = std::time_t(ms / 1000);
  std::tm out{};
#ifdef _WIN32
  localtime_s(&out, &t);
#else
  localtime_r(&t, &out);
#endif
  return out;
}
/** "ma 14:32", "tegnap 14:32", "2026. 12. 30. 14:32". */
inline std::string when(double ms, double now) {
  const std::tm t = timeOf(ms), a = timeOf(now), b = timeOf(now - 24 * 3600e3);
  char hour[40], day[60];
  std::snprintf(hour, sizeof hour, "%02d:%02d", t.tm_hour, t.tm_min);
  auto same = [&](const std::tm& d) { return d.tm_year == t.tm_year && d.tm_yday == t.tm_yday; };
  if (same(a)) return std::string("ma ") + hour;
  if (same(b)) return std::string("tegnap ") + hour;
  std::snprintf(day, sizeof day, "%d. %02d. %02d. ", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  return std::string(day) + hour;
}
inline std::string clock(double ms) {
  const std::tm t = timeOf(ms);
  char b[40];
  std::snprintf(b, sizeof b, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
  return b;
}
inline std::string lasted(double ms) {
  const long s = std::lround(std::max(0.0, ms) / 1000);
  return s < 60 ? std::to_string(s) + " mp" : std::to_string(s / 60) + " perc" + (s % 60 ? " " + std::to_string(s % 60) + " mp" : "");
}

inline std::string badge(const std::string& state) {
  return state == "yes" ? "Ellenőrizve" : state == "set" ? "Beállítás szükséges" : state == "no" ? "Nem támogatott" : "Még nem ellenőrzött";
}

inline std::string rowTitle(const std::string& id) {
  if (id == "wake") return "Ébresztés alvásból, hibernálásból";
  if (id == "poweron") return "Teljesen leállított gép bekapcsolása";
  if (id == "restart") return "Újraindítás";
  if (id == "firmware") return "Újraindítás az UEFI menübe";
  if (id == "bios") return "BIOS-adatok olvasása";
  if (id == "picture") return "Élőkép a Windows indulása előtt";
  if (id == "keys") return "Billentyűzet a Windows indulása előtt";
  if (id == "back") return "A Windows-asztal automatikus visszakapcsolása";
  return "";
}

/** Why a row is as it is. */
inline std::string rowWhy(const Json& r, const Json& facts, double now) {
  const std::string id = r["id"].str(""), why = r["why"].str("");
  const double at = r["at"].num(0);
  if (why == "proven") return at > 0 ? "Legutóbb sikerült: " + when(at, now) + "." : "Egy valódi próbán sikerült.";
  if (why == "unknown" && id != "firmware") return "Ezt a gépen még nem sikerült megnézni.";
  if (id == "wake") {
    if (why == "nosleep") return "Ez a gép nem tud elaludni vagy hibernálni.";
    if (why == "armed") return "A hálózati kártyán engedélyezve van. Valódi ébresztés még nem volt.";
    if (why == "modern") return "A hálózati kártyán engedélyezve van, de ez a gép modern készenlétben alszik: csak egy próba mutatja meg, hogy felébred-e.";
    if (why == "arm") return "A hálózati kártya tudja, de nincs engedélyezve. A Windows Eszközkezelőjében, a hálózati kártya „Energiagazdálkodás” lapján kapcsolható be.";
    if (why == "card") return "A gép hálózati kártyái nem jelzik, hogy fel tudnák ébreszteni.";
  } else if (id == "poweron") {
    if (why == "off")
      return facts["power"]["fast"].b(false) ? "Csak egy próba mutatja meg. A Windows nem készíti fel rá a hálózati kártyát, és a gyorsindítás is be van kapcsolva."
                                             : "Csak egy próba mutatja meg: a Windows nem készíti fel rá a hálózati kártyát, a gép beállításán múlik.";
  } else if (id == "restart") {
    if (why == "right") return "A Windows engedi. Valódi újraindítás innen még nem volt.";
    if (why == "noright") return "A gépen bejelentkezett felhasználónak nincs joga újraindítani.";
  } else if (id == "firmware") {
    if (why == "told") return "A gép jelzi, hogy egyszer a saját menüjébe tud indulni.";
    if (why == "legacy") return "Ez a Windows hagyományos BIOS-módban indul, onnan ez nem kérhető.";
    if (why == "untold") return "A gép nem jelzi, hogy a saját menüjébe tudna indulni.";
    if (why == "service") return "Ehhez a gépen be kell kapcsolni az állandó elérést.";
    if (why == "unknown") return "Az állandó elérés szolgáltatása ezt még nem nézte meg.";
  } else if (id == "bios") {
    if (why == "maker") return "A gép adatai és " + std::to_string(long(r["n"].num(0))) + " beállítás a gyártó olvasófelületéről.";
    if (why == "smbios") return "A gép alapadatai. A beállításaihoz nincs elérhető gyártói olvasófelület.";
    if (why == "empty") return "A gép nem ad meg magáról ilyen adatot.";
  } else if (id == "picture" || id == "keys") {
    if (why == "console") return "Nem található benne beépített távoli konzol.";
    if (why == "amt") return "Van benne Intel AMT, de még nem bizonyított, hogy távoli képet és billentyűzetet is ad.";
    if (why == "controller") return "Van benne távoli felügyeleti vezérlő, de még nem bizonyított, hogy képet és billentyűzetet is ad.";
  } else if (id == "back") {
    if (why == "signin") return "Bejelentkezés után magától újra elérhető. Valódi újraindítás innen még nem igazolta.";
    if (why == "service") return "Ehhez a gépen be kell kapcsolni az állandó elérést.";
  }
  return "";
}

/** A restart that did not come about. */
inline std::string refused(const std::string& why) {
  if (why == "offline") return "A gép most nem érhető el.";
  if (why == "control") return "Ehhez engedély kell a gép irányítására.";
  if (why == "noright") return "A gépen bejelentkezett felhasználónak nincs joga újraindítani.";
  if (why == "service") return "Ehhez a gépen be kell kapcsolni az állandó elérést.";
  if (why == "legacy") return "Ez a Windows hagyományos BIOS-módban indul, onnan ez nem kérhető.";
  if (why == "untold") return "A gép nem jelzi, hogy a saját menüjébe tudna indulni.";
  if (why == "locked") return "A gép zárolva van, és a Windows így csak erőszakkal indulna újra. Előbb oldd fel.";
  if (why == "users") return "Más felhasználó is be van jelentkezve a gépen, ezért nem indult újra.";
  if (why == "busy") return "A gép már egy másik újraindítást hajt végre.";
  if (why == "near") return "Ehhez meg kell erősíteni, hogy van valaki a gépnél.";
  if (why == "stopped") return "A gépnél valaki vagy egy program megállította az újraindítást.";
  if (why == "notbegun") return "A Windows nem kezdte el az újraindítást.";
  if (why == "system") return "Ezen a gépen a Zeylu ezt nem tudja megtenni.";
  if (why == "old") return "Ezen a gépen a Zeylu régebbi változata fut, az ezt még nem ismeri.";
  return "A Windows nem indította újra a gépet.";
}

inline std::string stepText(const std::string& state, const std::string& why, bool firmware) {
  if (state == "sent") return "Kérés elküldve";
  if (state == "going") return "A gép elfogadta, a Windows leáll";
  if (state == "waits") return "A Windows még fut: egy program a bezárására vagy a mentésre várhat. Ezt a gépnél kell eldönteni.";
  if (state == "gone") return firmware ? "A kapcsolat megszűnt. A BIOS-ból a PC-nél tudsz kilépni." : "A kapcsolat megszűnt";
  if (state == "back") return "A gép újra jelentkezett. Zárolva van, vagy még nem léptek be rajta";
  if (state == "desk") return "A gép újra jelentkezett, az asztala elérhető";
  if (state == "seen") return "Megérkezett az első friss kép";
  if (state == "unsure") return "Megszakadt a kapcsolat, mielőtt a gép válaszolt volna. Nem tudni, megkapta-e a kérést. A Zeylu nem kéri újra.";
  if (state == "no") return refused(why);
  return "";
}

/** A note over the computer's picture. tone: busy, good, bad. No title: nothing to say. */
struct Note {
  std::string title, text, tone;
  int seconds = 0;
  bool steps = false; // … with a button to this view, where the steps are
};

/** What a window with the computer's picture says when a restart has come further. was: the state before it. */
inline Note noteOf(const std::string& was, const Json& way) {
  const std::string state = way["state"].str("");
  // (the first that is heard of it here may be long over – and what is over already is no news)
  if (state == was || !(was == "sent" || was == "going" || was == "waits" || was == "gone" || was == "back" || was == "desk")) return {};
  if (state == "going")
    return {"A gép újraindul", way["how"].str("") == "firmware" ? "A Windows leáll, és a távoli kép megszűnik. A BIOS-ból a PC-nél tudsz kilépni." : "A Windows leáll. A kép eltűnik, és magától visszajön.", "busy", 8, true};
  if (state == "waits") return {"A Windows még nem állt le", "Egy program a bezárására vagy a mentésre várhat. Ezt a gépnél kell eldönteni.", "busy", 15, true};
  if (state == "no") return {"Az újraindítás elmaradt", refused(way["why"].str("")), "bad", 10, true};
  if (state == "unsure") return {"Nem tudni, újraindul-e a gép", "Megszakadt a kapcsolat, mielőtt válaszolt volna. A Zeylu nem kéri újra.", "bad", 10, true};
  if (state == "seen") return {"A gép újraindult", "Az asztala újra itt van.", "good", 6, false};
  return {};
}

/** What such a window says in the picture's place while a restart runs ("": what it says otherwise). */
inline std::string overPicture(const Json& way) {
  const std::string state = way["state"].str("");
  if (state == "sent") return "Az újraindítás kérése elküldve…";
  if (state == "going") return "A gép újraindul: a Windows leáll.";
  if (state == "waits") return "A Windows még nem állt le: egy program a bezárására vagy a mentésre várhat. Ezt a gépnél kell eldönteni.";
  if (state == "gone")
    return way["how"].str("") == "firmware" ? "A gép az UEFI menübe indul újra, a távoli kép megszűnt. A BIOS-ból a PC-nél tudsz kilépni. Amint a gép újra jelentkezik, a kép magától visszajön."
                                            : "A kapcsolat az újraindítással megszűnt. Amint a gép újra jelentkezik, a kép magától visszajön.";
  if (state == "back") return "A gép újra jelentkezett. A kép a feloldás vagy a bejelentkezés után jön vissza.";
  if (state == "desk") return "A gép újra jelentkezett. Kép betöltése…";
  return "";
}

inline std::string wakeText(const Json& w, double now) {
  const std::string state = w["state"].str(""), why = w["why"].str(""), by = w["by"].str("");
  if (state == "asked" && !(w["asked"].num(1) > 0)) return "Ez az eszköz most nem a gép hálózatán van. Kapcsolódás egy másik gépedhez, amelyik felébresztheti…";
  if (state == "asked") return w["asked"].num(1) > 1 ? "Más gépeid kapták a kérést, hogy ébresszék fel. Még nem válaszoltak." : "Egy másik géped kapta a kérést, hogy ébressze fel. Még nem válaszolt.";
  if (state == "sent" || state == "here") {
    std::string nets;
    for (const Json& n : w["nets"].items()) nets += (nets.empty() ? "" : ", ") + n.str("");
    const double here = w["here"].num(0);
    return "Ébresztés elküldve " + when(w["at"].num(0), now) + "-kor" + (by.empty() ? "" : " innen: " + by) + (nets.empty() ? "" : " (hálózat: " + nets + ")") + ". " +
           (here > 0 ? "A gép " + clock(here) + "-kor megjelent." : "A gép még nem jelent meg.");
  }
  if (why == "unknown") return "A gép hálózati címe még nem ismert. Csatlakozz hozzá egyszer, amikor be van kapcsolva.";
  if (why == "elsewhere") return "Ez az eszköz most nem a gép hálózatán van. Egy ott lévő, bekapcsolt másik gépeden át lehet felébreszteni.";
  if (why == "refused") return "A rendszer nem engedte elküldeni az ébresztést. Ellenőrizd a helyi hálózat engedélyét ennél az alkalmazásnál.";
  if (why == "refusedthere") return "A másik géped rendszere nem engedte elküldeni az ébresztést. Ellenőrizd azon a gépen a Zeylu helyi hálózati engedélyét.";
  if (why == "control") return "A másik géped nem engedte, hogy rajta keresztül ébressz.";
  return "";
}

/** SMBIOS writes 05/12/2026 for the 12th of May. */
inline std::string biosDate(const std::string& s) {
  auto digits = [&](size_t from, size_t n) {
    for (size_t i = from; i < from + n; ++i)
      if (s[i] < '0' || s[i] > '9') return false;
    return true;
  };
  return s.size() == 10 && s[2] == '/' && s[5] == '/' && digits(0, 2) && digits(3, 2) && digits(6, 4) ? s.substr(6) + ". " + s.substr(0, 2) + ". " + s.substr(3, 2) + "." : s;
}

inline std::string sourceName(const std::string& from) { return from == "smbios" ? "a gép firmware-e" : from == "windows" ? "Windows" : from; }

/** of: the last {type: power, what: of} about it (null: none yet), with „says”: why there is no connection with it, in the
 *  engine's words; name, online: as the account's list has them. {local: true, checking, report}: this very computer, in its own
 *  app – there it can only be looked at. */
inline Page page(const Json& of, const std::string& name, bool online, double now) {
  Page p;
  const Json &report = of["report"], &facts = report["facts"], &rows = report["rows"], &way = of["way"];
  const bool local = of["local"].b(false), open = of["open"].b(false), can = local || (open && of["can"].b(false)), checking = can && of["checking"].b(false);
  const std::string whyNot = of["why"].str(""), says = open ? "" : of["says"].str("");
  auto state = [&](const char* id) { return power::rowOf(rows, id)["state"].str("new"); };
  p.name = name.empty() ? of["name"].str("") : name;
  p.there = can;
  p.line = local                                    ? "Ez a gép. Az ellenőrzés semmit nem kapcsol be rajta, és nem indítja újra."
           : can && of["locked"].b(false)           ? "Kapcsolódva. Zárolva van, vagy még nem léptek be rajta."
           : can                                    ? "Kapcsolódva. Az asztala elérhető."
           : open && whyNot == "control"            ? "Ehhez a nézethez engedély kell a gép irányítására."
           : open && whyNot == "system"             ? "Ezen a gépen a Zeylu ezt nem tudja megnézni."
           : open && whyNot == "service"            ? "Ehhez a nézethez a gépen be kell kapcsolni az állandó elérést."
           : open && whyNot == "old"                ? "Ezen a gépen a Zeylu régebbi változata fut, az ezt még nem ismeri. Frissítsd ott az alkalmazást, aztán kapcsold be újra az állandó elérést."
           : online && !says.empty()                ? says
           : open || online                         ? "Kapcsolódás…"
                                                    : "Most nem érhető el. Lehet kikapcsolva, aludhat, vagy csak a hálózat nem éri el.";
  const double at = facts["at"].num(0);
  p.checked = checking ? "Ellenőrzés…" : at > 0 ? "Utolsó ellenőrzés: " + when(at, now) : "Ezt a gépet a Zeylu még nem ellenőrizte."; // (the time is that computer's)
  const std::string picture = state("picture"), keys = state("keys");
  p.verdictState = picture == "yes" && keys == "yes" ? "yes" : picture == "no" || keys == "no" ? "no" : "new";
  p.verdict = p.verdictState == "yes"  ? "Ennek a gépnek a BIOS-a látható és vezérelhető a Zeyluból."
              : p.verdictState == "no" ? std::string(kNoConsole) + " A BIOS menüjéhez valakinek a gépnél kell lennie."
                                       : "Még nem tudni, hogy ennek a gépnek a BIOS-a látható és vezérelhető-e a Zeyluból.";

  const std::string ws = way["state"].str("");
  const bool running = ws == "sent" || ws == "going" || ws == "waits" || ws == "gone" || ws == "back";
  const std::string away = open ? p.line : online ? "Előbb létre kell jönnie a kapcsolatnak." : "A gép most nem érhető el.";
  auto button = [&](const char* id, const char* title, const std::string& why) { p.buttons.push_back({id, title, why, why.empty()}); };
  button("check", checking ? "Ellenőrzés…" : "Kompatibilitás ellenőrzése", !can ? away : checking ? "A gép most nézi meg." : "");
  auto restart = [&](const char* id) -> std::string {
    if (!can) return away;
    if (running) return "Már folyamatban van egy újraindítás.";
    const Json& r = power::rowOf(rows, id);
    return r["state"].str("") == "yes" ? "" : r.isNull() ? "Előbb ellenőrizni kell a gépet." : rowWhy(r, facts, now);
  };
  if (!local) {
    bool address = false;
    for (const Json& n : facts["nets"].items()) address = address || (!n["mac"].str("").empty() && n["can"].b(true));
    button("wake", "Ébresztés", open || online                          ? "A gép elérhető, nem kell ébreszteni."
                                : running                               ? "A gép most indul újra."
                                : of["wake"]["state"].str("") == "asked" ? "Az ébresztés folyamatban van."
                                : !address                              ? wakeText(Json::object().set("why", "unknown"), now)
                                                                        : "");
    button("restart", "Újraindítás és visszakapcsolódás", restart("restart"));
    button("firmware", p.verdictState == "yes" ? "Újraindítás az UEFI-be" : "Újraindítás az UEFI-be – helyi kezeléssel", restart("firmware"));
    button("console", "BIOS megnyitása távolról", p.verdictState == "yes" ? "" : p.verdictState == "no" ? kNoConsole : "Csak igazoltan működő távoli kép és billentyűzet mellett használható.");
  }

  for (const Json& r : rows.items()) {
    const std::string title = rowTitle(r["id"].str(""));
    if (!title.empty()) p.rows.push_back({r["id"].str(""), title, r["state"].str(""), badge(r["state"].str("")), rowWhy(r, facts, now)});
  }

  if (!ws.empty()) {
    const bool firmware = way["how"].str("") == "firmware";
    p.wayTitle = firmware ? "Újraindítás az UEFI-be" : "Újraindítás";
    const auto& times = way["times"].items();
    double gone = 0;
    for (size_t i = 0; i < times.size(); ++i) {
      const std::string s = times[i].items().empty() ? "" : times[i].items()[0].str("");
      const double ms = times[i].size() > 1 ? times[i].items()[1].num(0) : 0;
      const bool last = i + 1 == times.size(), bad = s == "no" || s == "unsure";
      std::string text = stepText(s, way["why"].str(""), firmware);
      if (text.empty()) continue;
      if (s == "gone" && !(gone > 0)) gone = ms;
      if (s == "seen" && gone > 0) text += ". Kép nélkül: " + lasted(ms - gone);
      p.way.push_back({clock(ms), text, bad ? "bad" : last && running ? "now" : "done"});
    }
    p.wayOver = ws == "no" || ws == "unsure" || ws == "seen" || ws == "desk" || ws == "gone";
    p.wayOpen = ws == "desk" && can;
    if (ws == "gone") p.wayNote = "Amint a gép újra jelentkezik, itt látszik. A Zeylu nem kéri újra az újraindítást.";
    else if (ws == "back") p.wayNote = "A kép a feloldás vagy a bejelentkezés után jön vissza.";
  }
  if (of["wake"].isObject()) p.wake = wakeText(of["wake"], now), p.wakeBad = of["wake"]["state"].str("") == "no";

  p.valuesTitle = "BIOS-adatok a Windowsból kiolvasva – ez nem élő BIOS-kép";
  if (facts.isObject()) {
    auto source = [&](const std::string& from) { return sourceName(from) + (at > 0 ? " · " + when(at, now) : ""); }; // (each tells where it is from, and since when)
    auto value = [&](const char* what, const std::string& v, const char* from) { if (!v.empty()) p.values.push_back({what, v, source(from)}); };
    auto two = [](const std::string& a, const std::string& b) { return a.empty() || b.empty() ? a + b : a + " " + b; };
    value("Gyártó", facts["maker"].str(""), "smbios");
    value("Típus", two(facts["model"].str(""), facts["version"].str("")), "smbios");
    value("Alaplap", two(facts["boardMaker"].str(""), two(facts["board"].str(""), facts["boardVersion"].str(""))), "smbios");
    value("BIOS gyártója", facts["biosMaker"].str(""), "smbios");
    value("BIOS verziója", facts["biosVersion"].str(""), "smbios");
    value("BIOS dátuma", biosDate(facts["biosDate"].str("")), "smbios");
    const std::string boot = facts["boot"].str("");
    value("Indulási mód", boot == "uefi" ? "UEFI" : boot == "legacy" ? "hagyományos BIOS" : "", "windows");
    if (facts["secure"].isBool()) value("Biztonságos rendszerindítás", facts["secure"].b() ? "be" : "ki", "windows");
    const Json& power = facts["power"];
    if (power.isObject()) {
      std::string s;
      auto add = [&](bool yes, const char* what) { if (yes) s += (s.empty() ? "" : ", ") + std::string(what); };
      add(power["s3"].b(false), "alvás (S3)");
      add(power["s0ix"].b(false), "modern készenlét (S0)");
      add(power["s4"].b(false) && power["hiber"].b(true), "hibernálás (S4)");
      value("Energiaállapotok", s.empty() ? "nincs alvó állapota" : s, "windows");
      if (power["fast"].isBool()) value("Gyorsindítás", power["fast"].b() ? "be" : "ki", "windows");
    }
    for (const Json& n : facts["nets"].items()) {
      const std::string title = n["name"].str("");
      if (title.empty()) continue;
      const std::string kind = n["kind"].str("") == "wifi" ? "Wi-Fi" : n["kind"].str("") == "wire" ? "vezetékes" : "";
      const std::string wakes = n["armed"].b(false) ? "ébreszthet" : n["can"].b(false) ? "ébreszthetne, nincs engedélyezve" : n["can"].isBool() ? "nem ébreszt" : "";
      std::string v = kind;
      for (const std::string& more : {wakes, n["mac"].str("")})
        if (!more.empty()) v += (v.empty() ? "" : ", ") + more;
      p.values.push_back({title, v, source("windows")});
    }
    for (const Json& v : facts["values"].items())
      if (v.size() >= 3 && !v.items()[0].str("").empty()) p.values.push_back({v.items()[0].str(""), v.items()[1].str(""), source(v.items()[2].str(""))});
  }
  return p;
}

/** What is asked before it ("restart" or "firmware"). */
inline Question question(const std::string& id, const Page& p) {
  Question q;
  const std::string what = p.name.empty() ? "a gépet" : "ezt a gépet: " + p.name;
  if (id == "firmware") {
    q.title = "Újraindítod az UEFI menübe " + what + "?";
    q.text = "Mentsd el a gépen a nyitott munkáidat: a programok bezárnak. A Windows leállásakor megszűnik a távoli kép. A BIOS-ból a PC-nél tudsz kilépni. Utána a Windows a szokásos módon indul, és a gép magától újra elérhető lesz.";
    if (p.verdictState != "yes") q.tick = "Van valaki a gépnél, aki folytatni tudja";
    q.yes = "Újraindítás az UEFI-be";
  } else {
    q.title = "Újraindítod " + what + "?";
    q.text = "Mentsd el a gépen a nyitott munkáidat: a programok bezárnak. Erőszakkal egyik sem áll le: ha valamelyik mentést kér, a Windows megvárja. A kép megszakad, és a gép bejelentkezés után magától újra elérhető lesz.";
    q.yes = "Újraindítás";
  }
  return q;
}

}  // namespace ss::powerwords
