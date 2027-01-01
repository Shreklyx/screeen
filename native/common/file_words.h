// Files between two computers in words: how much, how fast, how long still, where a transfer stands, why it waits or failed
// and what helps – the same on the Mac and on Windows. (The page says the same: public/file-words.js; both are held to
// test/fixtures/file-words.json.)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "json.h"

namespace ss::filewords {

/** 1 234 567: groups of three, with a space that does not break. */
inline std::string count(uint64_t n) {
  const std::string d = std::to_string(n);
  std::string s;
  for (size_t i = 0; i < d.size(); i++) {
    if (i && (d.size() - i) % 3 == 0 && d.size() > 4) s += "\xC2\xA0";
    s += d[i];
  }
  return s;
}

/** "999 bájt", "1,5 kB", "340 MB", "4,29 GB": three figures, a thousand each. */
inline std::string size(uint64_t bytes) {
  if (bytes < 1000) return std::to_string(bytes) + " bájt";
  static const char* const units[] = {"kB", "MB", "GB", "TB", "PB", "EB"};
  double v = double(bytes) / 1000;
  int u = 0;
  while (v >= 999.5 && u < 5) v /= 1000, u++;
  char b[32];
  std::snprintf(b, sizeof b, v < 9.995 ? "%.2f" : v < 99.95 ? "%.1f" : "%.0f", v);
  std::string s = b;
  const size_t dot = s.find('.');
  if (dot != std::string::npos) {
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    else s[dot] = ',';
  }
  return s + " " + units[u];
}

/** How long still: "pár másodperc", "kb. 40 másodperc", "kb. 3 perc", "kb. 2 óra 10 perc", "több mint egy nap". */
inline std::string left(double ms) {
  if (!(ms >= 0)) return "";
  const double s = ms / 1000;
  if (s < 8) return "pár másodperc";
  if (s < 55) return "kb. " + std::to_string(int(std::ceil(s / 5)) * 5) + " másodperc";
  const int min = int(std::ceil(s / 60));
  if (min < 60) return "kb. " + std::to_string(min) + " perc";
  if (min >= 24 * 60) return "több mint egy nap";
  const int rest = (min % 60) / 10 * 10;
  return "kb. " + std::to_string(min / 60) + " óra" + (rest ? " " + std::to_string(rest) + " perc" : "");
}

inline std::string speed(double bytesPerSecond) { return size(uint64_t(std::max(0.0, bytesPerSecond))) + "/s"; }

/** Why there are no files with that computer now, and what helps. */
inline std::string noFiles(const std::string& why) {
  if (why == "off") return "Ezen a gépen nincs engedélyezve a fájlátvitel. A gép tulajdonosa a Zeylu beállításaiban, a „Fájlátvitel” kapcsolóval engedélyezheti.";
  if (why == "control") return "Ennek a gépnek a tulajdonosát minden alkalommal megkérdezzük. Kérj irányítást: ha engedélyezi, a fájlok is elérhetők.";
  if (why == "old") return "A másik gépen régebbi Zeylu fut, amely még nem tud fájlokat átvinni. Frissítsd ott az alkalmazást.";
  if (why == "service") return "Fájlokat az állandó elérésen át lehet másolni. Ezen a gépen ez most nincs bekapcsolva.";
  if (why == "none") return "A gép tulajdonosa egyetlen mappát sem jelölt ki.";
  return "Most nincs kapcsolat ezzel a géppel.";
}

/** Why a transfer waits, stands, or failed – or one of its files did. put: from here to the other computer. */
inline std::string why(const std::string& w, bool put) {
  if (w.empty()) return "";
  if (w == "queue") return "Sorban áll, az előtte lévők után indul.";
  if (w == "offline") return "Nincs kapcsolat a másik géppel. Amint újra van, onnan megy tovább, ahol tartott.";
  if (w == "restart") return "Az alkalmazás közben újraindult. A Folytatás onnan viszi tovább, ahol tartott.";
  if (w == "user") return "Te állítottad meg.";
  if (w == "off") return "A másik gépen kikapcsolták a fájlátvitelt.";
  if (w == "control") return "A másik gép tulajdonosának előbb engedélyeznie kell az irányítást.";
  if (w == "old") return "A másik gépen régebbi Zeylu fut, amely még nem tud fájlokat átvinni.";
  if (w == "revoked") return "A másik gép tulajdonosa közben visszavonta az engedélyt.";
  if (w == "stopped") return "A másik gépen leállították.";
  if (w == "denied") return "Nincs hozzá jogosultság.";
  if (w == "full") return put ? "A másik gépen nincs elég szabad hely." : "Ezen a gépen nincs elég szabad hely.";
  if (w == "place") return "A másik gépen ez a mappa közben máshová került. Biztonságból nem folytatható oda.";
  if (w == "here") return "Ezen a gépen a célmappa most nem érhető el.";
  if (w == "other") return "Ezt az átvitelt egy másik eszköz kezdte.";
  if (w == "missing") return "Már nincs ott.";
  if (w == "changed") return "Másolás közben megváltozott.";
  if (w == "hash") return "Ami megérkezett, nem egyezik az eredetivel.";
  if (w == "sums") return "A két gép végső összegzése nem egyezik.";
  if (w == "some") return "Néhány fájl nem jött át.";
  if (w == "link") return "Hivatkozás: ezeket nem másoljuk, mert máshová vezethetnek.";
  if (w == "name") return "Ilyen név ott nem adható.";
  if (w == "busy") return "Egy másik program használja.";
  if (w == "kind") return "Mappa van a helyén, vagy fordítva.";
  if (w == "big") return "A célmeghajtó fájlrendszere ekkora fájlt nem tárolhat (FAT32: legfeljebb 4 GB).";
  if (w == "exists") return "Ilyen nevű már van.";
  if (w == "many") return "Egyszerre legfeljebb egymillió fájl és mappa másolható. Válassz ki kevesebbet.";
  if (w == "rules" || w == "list") return "A két alkalmazás nem értette meg egymást. Frissítsd mindkét gépen a Zeylut.";
  if (w == "io") return "A meghajtó hibát jelzett.";
  return "Nem sikerült (" + w + ").";
}

/** Why a transfer was not even begun. */
inline std::string refused(const std::string& no, bool put) { return no == "offline" ? noFiles("") : why(no, put); }

/** "nyaralas.zip", "Képek és még 2 elem" */
inline std::string title(const std::string& name, uint64_t more) {
  const std::string n = name.empty() ? "Fájlok" : name;
  return more ? n + " és még " + count(more) + " elem" : n;
}

/** Whether it is over, for good. */
inline bool over(const std::string& state) { return state == "done" || state == "failed" || state == "cancelled"; }

/** Where a transfer stands (an entry of the exchange's `transfers`): one line. */
inline std::string line(const Json& t) {
  const std::string state = t["state"].str(""), w = why(t["why"].str(""), t["put"].b(false));
  auto bytes = [&](const char* key) { return uint64_t(std::strtoull(t[key].str("0").c_str(), nullptr, 10)); };
  const uint64_t all = bytes("bytes"), safe = bytes("safe");
  const uint64_t files = uint64_t(t["files"].num(0)), done = uint64_t(t["done"].num(0)), bad = uint64_t(t["bad"].num(0)), skipped = uint64_t(t["skipped"].num(0)), out = uint64_t(t["left"].num(0));
  const std::string much = count(files) + " fájl, " + size(all);
  const std::string rest = std::string(skipped ? " · " + count(skipped) + " kihagyva" : "") + (out ? " · " + count(out) + " nem másolható" : "");
  if (state == "queue") return w.empty() ? "Sorban áll." : w;
  if (state == "listing") return "A fájlok összeírása… " + much;
  if (state == "looking") return "A célmappa megnézése… " + much;
  if (state == "asking") return "A válaszodra vár.";
  if (state == "preparing") return "Előkészítés: ami már megvan, azt ellenőrzi… " + much;
  if (state == "ending") return "Végső ellenőrzés… " + much;
  if (state == "moving") {
    std::string s = size(safe) + " / " + size(all) + " a lemezen";
    if (files > 1) s += " · " + count(done) + " / " + count(files) + " fájl";
    if (t["rate"].num(0) > 0) s += " · " + speed(t["rate"].num()) + " · még " + left(t["leftMs"].num(0));
    return s;
  }
  if (state == "waiting") return "Vár: " + w;
  if (state == "paused") return "Áll: " + w + (safe ? " Eddig " + size(safe) + " / " + size(all) + "." : "");
  if (state == "done") return "Kész, ellenőrizve: " + much + rest;
  if (state == "cancelled") return "Megszakítva. A félkész részeket töröltük, az eredeti fájlok megmaradtak.";
  if (state == "failed") return (bad ? count(bad) + " fájl nem jött át, " + count(done) + " igen." : "Nem sikerült.") + (w.empty() || t["why"].str("") == "some" ? "" : " " + w) + rest;
  return "";
}

/** The connection is about to be given up while so many are on their way. */
inline std::string leaving(int running) {
  return running == 1 ? "Még tart egy átvitel ezzel a géppel. Kapcsolat nélkül megáll, de semmi sem vész el: a következő kapcsolatnál onnan folytatódik, ahol tartott."
                      : "Még tart " + std::to_string(running) + " átvitel ezzel a géppel. Kapcsolat nélkül megállnak, de semmi sem vész el: a következő kapcsolatnál onnan folytatódnak, ahol tartottak.";
}

/** What another computer does with this one's files (an entry of the exchange's `host`): from where to where, how far. */
inline std::string hostRoute(const Json& h) {
  const std::string who = h["device"].str("Egy másik eszköz"), here = "Ez a gép: " + h["path"].str("");
  return h["put"].b(false) ? who + " → " + here : here + " → " + who;
}
inline std::string hostLine(const Json& h) {
  auto bytes = [&](const char* key) { return uint64_t(std::strtoull(h[key].str("0").c_str(), nullptr, 10)); };
  const uint64_t files = uint64_t(h["files"].num(0));
  return size(bytes("safe")) + " / " + size(bytes("bytes")) + (files > 1 ? " · " + count(uint64_t(h["done"].num(0))) + " / " + count(files) + " fájl" : "");
}

/** How much of it is safely there: 0…1; below 0: that is not known (yet), or it is over. */
inline double part(const Json& t) {
  const std::string state = t["state"].str("");
  if (over(state) || state == "listing" || state == "queue" || state == "looking") return -1;
  const double all = double(std::strtoull(t["bytes"].str("0").c_str(), nullptr, 10)), safe = double(std::strtoull(t["safe"].str("0").c_str(), nullptr, 10));
  return all > 0 ? std::min(1.0, safe / all) : 0;
}

/** "42%" – never 100 before all of it is there and checked. */
inline std::string percent(double part) { return part < 0 ? "" : std::to_string(std::min(99, int(part * 100))) + "%"; }

}  // namespace ss::filewords
