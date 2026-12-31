// One clipboard for two computers, in words: what was copied where, where it was pasted, why it was not and what helps – over
// the picture and in the control panel, the same on the Mac and on Windows. (The page says the same: public/clip-words.js;
// both are held to test/fixtures/clip-words.json.)
#pragma once

#include <cstdint>
#include <string>

#include "file_words.h"
#include "json.h"

namespace ss::clipwords {

/** This device: "mac", "windows" or "web" (a page: also on a phone), and how a paste and the files' window are called there. */
struct Here {
  std::string os, paste, files;
};
inline Here here(const std::string& os) {
  if (os == "mac") return {os, " (⌘V)", " (⌘J)"};
  if (os == "windows") return {os, " (Ctrl + V)", " (Ctrl + J)"};
  return {os, "", ""};
}

/** For a moment over the picture. action: what a press on it does – "take": the files that were copied there, saved here;
 *  "files": the window with both computers' files; "access": where this system lets the app read what is copied. */
struct Note {
  std::string title, sub, action;
  bool wrong = false;
  bool operator==(const Note& o) const { return title == o.title && sub == o.sub && action == o.action && wrong == o.wrong; }
};

inline std::string items(double count, double folders) {
  const double files = count - folders;
  auto n = [](double v, const char* of) { return filewords::count(uint64_t(v)) + of; };
  if (folders < 1) return n(files, " fájl");
  if (files < 1) return n(folders, " mappa");
  return n(folders, " mappa és ") + n(files, " fájl");
}

/** What it is, and how much of it: "szöveg, 120 karakter", "kép, 1920 × 1080", "2 mappa és 3 fájl". */
inline std::string what(const Json& e) {
  const std::string kind = e["kind"].str("");
  if (kind == "text") {
    const double lines = e["lines"].num(1);
    return std::string(e["rich"].b(false) ? "formázott szöveg, " : "szöveg, ") +
           (lines > 1 ? filewords::count(uint64_t(lines)) + " sor" : filewords::count(uint64_t(e["signs"].num(0))) + " karakter");
  }
  if (kind == "image") return "kép, " + std::to_string(int(e["width"].num(0))) + " × " + std::to_string(int(e["height"].num(0)));
  if (kind != "files") return "";
  if (!e.has("folders")) return filewords::count(uint64_t(e["count"].num(0))) + " elem";
  const double size = std::strtod(e["bytes"].str("0").c_str(), nullptr);
  return items(e["count"].num(0), e["folders"].num(0)) + (e["folders"].num(0) < 1 ? ", " + filewords::size(uint64_t(size)) : ""); // (how much is in a folder is not known yet)
}
/** … at the beginning of a sentence. */
inline std::string What(const Json& e) {
  std::string s = what(e);
  if (s.rfind("szöveg", 0) == 0) s[0] = 'S';
  else if (s.rfind("formázott", 0) == 0) s[0] = 'F';
  else if (s.rfind("kép", 0) == 0) s[0] = 'K';
  return s;
}

/** What the note's button says. */
inline std::string label(const std::string& action) { return action == "take" ? "Mentés ide…" : action == "files" ? "Fájlok…" : action == "access" ? "Beállítások…" : ""; }

/* what its owner sees at the computer that is controlled */
inline std::string sharedWith(const std::string& name) { return "Közös a vágólap vele: " + (name.empty() ? "egy eszköz" : name); }
inline constexpr const char* kStopSharing = "Közös vágólap kikapcsolása";

/** What is known of the clipboard of one connection, from what the exchange ({type: clip}, exchange.h) and the engine
 *  ({type: paste}, engine.h) tell. */
class State {
 public:
  static constexpr double kByItself = 64 << 20; // (clip.h: kFetchMost)

  /** Another connection: `there` is the other computer's name, "": not known. */
  void begin(const std::string& os, const std::string& there) {
    const bool use = use_;
    *this = State();
    here_ = here(os), there_ = there, use_ = use;
  }
  void name(const std::string& there) { there_ = there; }
  void use(bool on) { use_ = on; }

  /** What to say of it now; an empty title: nothing. `clock`: "14:32", for the panel. */
  Note on(const Json& e, const std::string& clock) {
    const std::string kind = e["what"].str("");
    if (e["type"].str("") == "paste") return paste(e);
    if (kind == "there") {
      on_ = e["on"].b(false), why_ = e["why"].str(""), known_ = true;
      if (!on_) take_ = saved_ = Json(), last_.clear();
    } else if (kind == "here") {
      last_ = "Itt másoltad: " + what(e) + ". Nyisd meg ott a célmappát, és illeszd be";
    } else if (kind == "went") {
      if (e.has("no")) return {};
      fresh_ = "Innen: " + own() + " · " + what(e), take_ = saved_ = Json();
      last_ = "Innen oda: " + what(e) + " (" + clock + ")";
    } else if (kind == "came") {
      return came(e, clock);
    } else if (kind == "into") {
      return into(e, clock);
    } else if (kind == "fetched") {
      return fetched(e, clock);
    }
    return {};
  }

  /** For the panel (panel::Input): "on", or why not: "off" its owner, "none" its app is older, "control" we do not control it
   *  now, "own" switched off here, "wait" on again here, and the other one has not answered yet; "": nothing is known of it. */
  std::string state() const {
    if (!known_) return "";
    return !use_ ? "own" : on_ ? "on" : why_ == "control" || why_ == "none" ? why_ : why_ == "yours" ? "wait" : "off";
  }
  std::string text() const {
    const std::string s = state();
    if (s == "own") return "Ezen a gépen kikapcsoltad";
    if (s == "wait") return "Egyeztetés a másik géppel…";
    if (s == "none") return "A másik gépen frissíteni kell hozzá a Zeylut";
    if (s == "off") return "A másik gép gazdája kapcsolhatja be";
    if (s == "control") return "Közös lesz, amikor te irányítod a másik gépet";
    return s == "on" ? last_.empty() ? "Amit az egyik gépen másolsz, a másikon beillesztheted" : last_ : "";
  }
  /** The files that were copied there and can be saved here ({files, count, …} of what came): null – none. */
  const Json& take() const { return take_; }
  std::string takeText() const { return take_.isObject() ? items(take_["count"].num(0), take_["folders"].num(0)) + " mentése ide…" : ""; }
  /** `files` (take(), when the folder was asked for) are being saved into it now. */
  Note saving(const Json& files, const std::string& folder) {
    if (take_.isObject() && take_.dump() == files.dump()) saved_ = take_, take_ = Json(); // (something newer may have been copied there meanwhile)
    return {"Mentés ide: " + folder, what(files) + ", innen: " + that() + ". Követheted a Fájlok ablakban" + here_.files + ".", "files", false};
  }
  /** Files that were pasted there (put), or saved here, and not even the beginning of it was made. */
  Note refused(const std::string& no, bool put) {
    if (!put && !take_.isObject()) take_ = saved_; // (it can be tried again)
    return {"A másolás nem indult el", filewords::refused(no, put), "files", true};
  }

 private:
  std::string that() const { return there_.empty() ? "a másik gép" : there_; }
  std::string own() const { return here_.os == "mac" ? "ez a Mac" : here_.os == "windows" ? "ez a gép" : "ez az eszköz"; }

  Note came(const Json& e, const std::string& clock) {
    const std::string kind = e["kind"].str(""), why = e["why"].str("");
    if (kind == "broken") return {"A másolás félbeszakadt", "Megszakadt a kapcsolat a másik géppel. Másold ki ott újra.", "", true};
    if (!e["kept"].b(false)) return {}; // (something newer was copied here)
    take_ = saved_ = Json();
    if (kind == "other") {
      if (why == "closed") return {"A másik Mac nem adja át, amit ott másolnak", "Ott engedélyezhető a Zeylunak: Rendszerbeállítások, Adatvédelem és biztonság, Beillesztés más appokból.", "", true};
      if (why == "big") return {"Ez túl nagy a közös vágólapnak", "Legfeljebb 64 MB mehet át. Mentsd ott fájlba, és hozd át a Fájlok ablakban" + here_.files + ".", "files", true};
      if (why == "many") return {"Ez túl sok fájl egyszerre", "A Fájlok ablakban" + here_.files + " a mappájukat egyben áthozhatod.", "files", true};
      return {"Ez csak ott illeszthető be", "Olyasmit másoltál, amit csak a másik gép alkalmazásai értenek.", "", false};
    }
    const std::string title = "Másolva innen: " + that();
    if (kind != "files") {
      fresh_ = "Innen: " + that() + " · " + what(e);
      last_ = "Onnan ide: " + what(e) + " (" + clock + ")";
      return {title, What(e) + ". Itt is beillesztheted" + here_.paste + ".", "", false};
    }
    const double count = e["count"].num(0), outside = e["outside"].num(0);
    if (count < 1) return {"Ezt nem hozhatod át", "A másik gép gazdája nem engedélyezte azt a mappát.", "files", true};
    take_ = e, saved_ = Json(), last_ = "Ott másoltad: " + what(e);
    std::string sub = what(e) + ". ";
    if (outside > 0) sub += "További " + filewords::count(uint64_t(outside)) + " nem hozható át: nincs engedélyezett mappában. ";
    const bool big = std::strtod(e["bytes"].str("0").c_str(), nullptr) > kByItself;
    if (here_.os == "web" || big) return {title, sub + "Áthozhatod a Mentés ide gombbal.", "take", false};
    return {title, sub + "Ha átkattintasz erre a gépre, itt is beillesztheted" + here_.paste + ".", "take", false};
  }

  Note into(const Json& e, const std::string& clock) {
    const std::string no = e["no"].str(""), name = e["name"].str(""), files = "a Fájlok ablakban" + here_.files;
    const std::string there = name.empty() ? "Ebbe a mappába nem másolhatsz" : "Ebbe a mappába nem másolhatsz: " + name;
    if (!e.has("no")) {
      last_ = "Innen oda: " + what(e) + " ide: " + name + " (" + clock + ")";
      return {"Másolás ide: " + that() + ", " + name, what(e) + ", innen: " + own() + ". Követheted " + files + ".", "files", false};
    }
    if (no == "front") return {"Nyiss meg ott egy mappát", "A fájlok abba kerülnek, amelyik a másik gép fájlkezelőjében elöl van. Vagy válaszd ki " + files + ".", "files", true};
    if (no == "off") return {"A fájlátvitel ki van kapcsolva a másik gépen", "A gazdája ott, a profiljában kapcsolhatja be.", "", true};
    if (no == "outside") return {there, "A másik gép gazdája nem engedélyezte. Az engedélyezett mappákat " + files + " látod.", "files", true};
    if (no == "denied") return {there, "Onnan csak áthozni lehet, vagy a másik gép nem enged bele írni.", "files", true};
    return {there, "Válassz másikat " + files + ".", "files", true};
  }

  Note fetched(const Json& e, const std::string& clock) {
    const std::string no = e["no"].str(""), of = what(take_.isObject() ? take_ : e);
    if (!e.has("no")) {
      last_ = "Onnan ide: " + of + " (" + clock + ")";
      return {"Itt is beillesztheted" + here_.paste, "Átért " + of + " innen: " + that() + ".", "", false};
    }
    if (no == "big") return {"Ez magától nem jön át, mert nagy", "Áthozhatod a Mentés ide gombbal.", "take", false};
    if (no == "failed" || no == "board") return {"A fájlokat nem sikerült áthozni", "Próbáld a Mentés ide gombbal.", "take", true};
    return {};
  }

  Note paste(const Json& e) {
    const std::string state = e["state"].str(""), why = e["why"].str(""), over = "A beillesztés elmaradt";
    if (state == "slow") return {"Úton van, amit beillesztesz", "Amint átért, bekerül. Ha közben mást nyomsz meg, elmarad.", "", false};
    if (state == "made") {
      if (fresh_.empty()) return {};
      Note n{"Beillesztve ide: " + that(), fresh_, "", false};
      fresh_.clear(); // (told once of each)
      return n;
    }
    if (why == "closed-here")
      return here_.os == "mac" ? Note{"A macOS nem adta át, amit itt másoltál", "Engedélyezd a Zeylunak: Rendszerbeállítások, Adatvédelem és biztonság, Beillesztés más appokból.", "access", true}
             : here_.os == "web" ? Note{"A böngésző nem adta át, amit itt másoltál", "Engedélyezd ennek az oldalnak a vágólapot, vagy használd a Beillesztés oda gombot.", "", true}
                                 : Note{"Ezen a gépen most foglalt a vágólap", "Egy másik alkalmazás éppen használja. Próbáld újra.", "", true};
    if (why == "closed") return {over, "A közös vágólapot közben kikapcsolták a másik gépen.", "", true};
    if (why == "big") return {"Ez túl nagy a közös vágólapnak", "Legfeljebb 64 MB mehet át. Mentsd fájlba, és másold át a Fájlok ablakban" + here_.files + ".", "files", true};
    if (why == "other") return {"Ezt csak itt illesztheted be", "Olyasmit másoltál, amit csak ennek a gépnek az alkalmazásai értenek.", "", true};
    if (why == "notext") return {"Nincs szöveg a vágólapon", "Sima szövegként csak szöveget lehet beilleszteni.", "", true};
    if (why == "board") return {"A másik gépen most foglalt a vágólap", "Egy ottani alkalmazás éppen használja. Próbáld újra.", "", true};
    if (why == "rules") return {"Ezt a másik gép nem veszi át", "Hibás a tartalma, vagy túl nagy a kép.", "", true};
    if (why == "keys") return {over, "Közben mást nyomtál meg, ezért nem került máshová. Nyomd meg újra.", "", true};
    if (why == "late") return {over, "Fél perc alatt sem ért át a tartalma. Nyomd meg újra.", "", true};
    if (why == "off") return {over, "Ehhez irányítanod kell a másik gépet, és a gazdájának engedélyeznie kell a vágólapot.", "", true};
    return {};
  }

  Here here_ = here("");
  std::string there_, why_, last_, fresh_; // (fresh: what the next paste will bring there, not told yet)
  bool on_ = false, known_ = false, use_ = true;
  Json take_, saved_; // (saved: on its way into a folder here)
};

}  // namespace ss::clipwords
