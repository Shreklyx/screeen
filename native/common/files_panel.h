// The „Fájlok” panel, the same on the Mac and on Windows: a folder of this computer on one side, one of the other computer's
// on the other, what is on its way between them, and what has to be decided. What the exchange tells (core/exchange.h) becomes
// rows and words here, what is pressed becomes its requests; the apps only draw it. (The page has its twin:
// public/files-panel.js; both are held to test/fixtures/file-words.json.)
//
// One of it for each connection's window, on the app's own thread.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "control_panel.h"
#include "file_words.h"
#include "json.h"
#include "names.h"

namespace ss::filepanel {

using Way = std::vector<std::string>;

inline uint64_t bytesOf(const Json& j) { return std::strtoull(j.str("0").c_str(), nullptr, 10); }
inline Json listOf(const std::vector<std::string>& of) {
  Json j = Json::array();
  for (const std::string& s : of) j.push(s);
  return j;
}

/** "2026. 12. 31. 06:53" */
inline std::string dateText(double ms) {
  if (!(ms > 0)) return "";
  const std::tm t = panel::localTime(int64_t(ms));
  char b[64];
  std::snprintf(b, sizeof b, "%d. %02d. %02d. %02d:%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
  return b;
}

/** As people order names: small and big letters, with and without accents beside each other, "kép 2" before "kép 10". */
inline bool before(const std::string& a, const std::string& b) {
  const std::string x = names::folded(a), y = names::folded(b);
  size_t i = 0, k = 0;
  auto digit = [](char c) { return c >= '0' && c <= '9'; };
  while (i < x.size() && k < y.size()) {
    if (digit(x[i]) && digit(y[k])) {
      while (i < x.size() && x[i] == '0') i++;
      while (k < y.size() && y[k] == '0') k++;
      size_t n = 0, m = 0;
      while (i + n < x.size() && digit(x[i + n])) n++;
      while (k + m < y.size() && digit(y[k + m])) m++;
      if (n != m) return n < m;
      const int c = x.compare(i, n, y, k, m);
      if (c) return c < 0;
      i += n, k += m;
    } else if (x[i] != y[k]) {
      return static_cast<unsigned char>(x[i]) < static_cast<unsigned char>(y[k]);
    } else {
      i++, k++;
    }
  }
  if (x.size() - i != y.size() - k) return x.size() - i < y.size() - k;
  return a < b;
}

struct Row {
  std::string kind; // f: a file, x: a program, d: a folder, l: a link, o: something else, p: one of the allowed folders, v: a drive
  std::string name;
  std::string size, date;
  std::string note;   // beside the name: where a search found it; what an allowed folder may be used for
  bool hidden = false;
  uint64_t bytes = 0;
  double modified = 0;
  std::string id;     // p: the place's, v: its path
  Way way;            // a search's: the folder it is in, from the one that was searched
  bool opens() const { return kind == "d" || kind == "p" || kind == "v"; }
  /** Links lead elsewhere; a drive or an allowed folder is not copied as a whole by accident. */
  bool copies() const { return kind == "f" || kind == "x" || kind == "d"; }
};

/** What a list is ordered by. */
enum class By { Name, Size, Date };

struct Side {
  bool there = false;       // the other computer's
  std::string computer;     // its name
  std::string place;        // there: which allowed folder (empty: their list)
  Way way;                  // … and the way in it
  std::string path;         // here: the folder's whole path (empty: the drives); there: the same, for people
  std::vector<std::string> crumbs; // the way, from the first one that can be gone back to
  std::string free;         // "Szabad hely: 118 GB"
  std::string empty;        // said in the place of the rows
  std::string search;       // the names being looked for (empty: the folder itself)
  bool searching = false, loading = false, more = false; // (more: there are more than are shown)
  bool hidden = false;      // hidden ones are shown, too
  bool takes = false, gives = false; // something can be copied into this folder; out of it
  By by = By::Name;
  bool down = false;
  std::vector<Row> rows;
  int revision = 0; // another number whenever the rows are others, or in another order
  int opened = 0;   // … and whenever it is another folder
  bool old = false; // the rows are still the ones of the folder before: nothing is opened or copied of them
  std::string came; // the folder that was left by going up: where one goes on in the list
};

struct Card { // a transfer
  std::string id, title, route, line, percent;
  double part = -1; // 0…1: how much of the bar; below 0: none
  panel::Tone tone = panel::Tone::Off;
  std::vector<panel::Action> actions; // pause, go, cancel, retry, choose, folder, details, forget
  std::string sure; // cancel: what is lost with it – to be asked first (empty: nothing, it can go at once)
  bool put = false, over = false;
  std::string folder; // where it is on this computer now (to be opened)
};

/** What has to be decided before a transfer begins: names that are taken there, one after the other – or that there is no
 *  room (then it can only be looked at again, or given up). */
struct Question {
  struct Taken {
    size_t index = 0;
    std::string path, name;
    std::string comes, there; // "3,2 MB, 2026. 12. 31. 06:53": the one that would come, the one that is there
    std::string note;         // why it cannot take its place
    bool replaces = true;
  };
  /** One of the ways to go on with a name that is taken. */
  struct Option {
    std::string id, label, detail; // both, name (a new one is typed), skip, replace
  };
  std::string id, title, text;
  bool put = false;
  std::vector<Taken> taken; // what is to be answered
  uint64_t more = 0;        // … and so many that are not in the list
  bool full = false;
  std::vector<std::string> out; // these cannot be there at all, and stay out
  size_t at = 0;            // the one that is asked about now
  Json said = Json::array();
  /** How many more it could be said for at once. */
  uint64_t rest() const { return (taken.size() > at + 1 ? taken.size() - at - 1 : 0) + more; }
  const Taken* now() const { return at < taken.size() ? &taken[at] : nullptr; }

  /* what is asked, in words */
  std::string heading() const {
    if (now()) return "„" + now()->name + "” már van " + (put ? "a másik gépen" : "ezen a gépen");
    return full ? "Nincs elég szabad hely" : "Nem minden fér el azon a meghajtón";
  }
  std::string body() const {
    const Taken* t = now();
    if (!t) return "Átvitel: " + title + "\n" + text;
    std::string s = "Átvitel: " + title;
    if (t->path != t->name) s += "\nHelye: " + t->path;
    s += "\nJön: " + t->comes;
    if (!t->there.empty()) s += "\nOtt van: " + t->there;
    if (!t->note.empty()) s += "\n" + t->note;
    return s;
  }
  std::vector<Option> options() const {
    const Taken* t = now();
    if (!t) return {};
    std::vector<Option> all = {{"both", "Mindkettő megtartása", "Az új a következő szabad nevet kapja."},
                               {"name", "Átnevezés", "Az új ezen a néven kerül a meglévő mellé:"},
                               {"skip", "Kihagyás", "Marad a meglévő, az új nem jön át."}};
    if (t->replaces) all.push_back({"replace", "Felülírás", "A meglévőt az új váltja fel, de csak akkor, ha az egész megérkezett és ellenőrizve van."});
    return all;
  }
  /** "A többi 12-re is ez érvényes" (empty: there is no other). */
  std::string forRest() const { return rest() ? "A többire is ez érvényes (még " + filewords::count(rest()) + ")" : ""; }
  /** The button that goes on, where nothing is to be chosen. */
  std::string goOn() const { return now() ? "Rendben" : full ? "Újra megnézem" : "Folytatás ezek nélkül"; }
};

struct Details {
  std::string id, title;
  std::vector<std::pair<std::string, std::string>> bad; // the file's way and name, why
};

class Panel {
 public:
  using Ask = std::function<void(const Json& request)>;
  /** host: the other computer's key; home: the folder to begin with here; ownName: this computer's. */
  Panel(std::string host, const std::string& hostName, const std::string& home, Ask ask, const std::string& ownName = "") : host_(std::move(host)), ask_(std::move(ask)) {
    sides_[1].there = true;
    sides_[1].computer = hostName;
    sides_[1].empty = filewords::noFiles("offline");
    sides_[0].computer = ownName.empty() ? "Ez a gép" : "Ez a gép: " + ownName;
    sides_[0].path = home;
    list(false);
    ask_(Json::object().set("do", "state"));
  }

  const Side& side(bool there) const { return sides_[there]; }
  const std::string& host() const { return host_; }
  /** Said once, about the last thing that was pressed (empty: nothing to say). */
  std::string notice() { return std::exchange(notice_, std::string()); }
  /** Changes with everything that is drawn. */
  int revision() const { return revision_; }

  /* ---- what the exchange tells ({type: "files"}) */

  void event(const Json& e) {
    const std::string& what = e["what"].str();
    if (what == "there") {
      if (e["host"].str("") == host_) onThere(e);
    } else if (what == "answer") {
      onAnswer(e);
    } else if (what == "made" || what == "refused") {
      if (!mine_.erase(e["ask"].num(-1))) return;
      if (what == "refused") say(filewords::refused(e["no"].str(""), true));
      else last_ = e["id"].str("");
    } else if (what == "transfers") {
      onTransfers(e);
    } else if (what == "ask") {
      onQuestion(e);
    } else if (what == "details") {
      onDetails(e);
    } else {
      return;
    }
    revision_++;
  }

  /* ---- the two folders */

  void open(bool there, size_t row) {
    Side& s = sides_[there];
    if (s.old || row >= s.rows.size() || !s.rows[row].opens()) return;
    const Row r = s.rows[row];
    if (r.kind == "p") s.place = r.id, s.way.clear();
    else if (r.kind == "v") s.path = r.id;
    else if (there) s.way.insert(s.way.end(), r.way.begin(), r.way.end()), s.way.push_back(r.name);
    else {
      for (const std::string& w : r.way) s.path = join(s.path, w);
      s.path = join(s.path, r.name);
    }
    s.search.clear();
    list(there);
  }

  bool canGoUp(bool there) const { return there ? !sides_[1].place.empty() && (places_.size() > 1 || !sides_[1].way.empty()) : !sides_[0].path.empty(); }
  void up(bool there) {
    Side& s = sides_[there];
    std::string from;
    if (!s.search.empty()) {
      s.search.clear(); // (out of the search, back to its folder)
    } else {
      if (!canGoUp(there)) return;
      from = left(there, s.crumbs.empty() ? 0 : s.crumbs.size() - 1);
      if (!there) s.path = parent(s.path);
      else if (s.way.empty()) s.place.clear();
      else s.way.pop_back();
    }
    list(there);
    s.came = from;
  }

  /** One of the crumbs. */
  void jump(bool there, size_t crumb) {
    Side& s = sides_[there];
    if (crumb >= s.crumbs.size() || (there && s.place.empty())) return;
    s.search.clear();
    const std::string from = left(there, crumb + 1);
    if (there) {
      if (places_.size() > 1 && crumb == 0) s.place.clear(), s.way.clear();
      else s.way.resize(std::min(s.way.size(), crumb - (places_.size() > 1 ? 1 : 0)));
    } else {
      for (size_t n = s.crumbs.size() - 1; n > crumb; n--) s.path = parent(s.path);
    }
    list(there);
    s.came = from;
  }

  /** A folder of this computer, by its path (one the person chose; a place of the side bar). */
  void go(const std::string& path) {
    sides_[0].path = path;
    sides_[0].search.clear();
    list(false);
  }

  void refresh(bool there) { list(there); }
  void showHidden(bool there, bool yes) {
    if (std::exchange(sides_[there].hidden, yes) != yes) list(there);
  }
  /** Names in the folder that is open, and in all below it. */
  void search(bool there, const std::string& text) {
    Side& s = sides_[there];
    if (s.search == text) return;
    s.search = text;
    list(there);
  }

  void order(bool there, By by) {
    Side& s = sides_[there];
    if (s.by == by) s.down = !s.down;
    else s.by = by, s.down = by != By::Name; // (the biggest, the newest first)
    sort(s);
    s.revision++, revision_++;
  }

  /** A new folder in the one that is open. */
  void makeFolder(bool there, const std::string& name) {
    Side& s = sides_[there];
    if (!s.takes) return say(takesNot(there));
    if (!names::single(name)) return say("Ilyen név nem adható: egyetlen név legyen, perjel nélkül.");
    ask(there, Json::object().set("do", "folder").set("name", name), Asked::Folder);
  }

  /* ---- copying */

  /** Why nothing can be copied that way now; empty: it can. */
  std::string cannot(bool toThere) const {
    const Side &from = sides_[!toThere], &to = sides_[toThere];
    if (!files_) return filewords::noFiles(why_);
    if (!from.gives) return toThere ? "" : from.place.empty() ? "Nyiss meg egy mappát a másik gépen." : "Ebből a mappából a gép tulajdonosa nem engedi a letöltést.";
    if (!to.takes) return takesNot(toThere);
    return "";
  }

  /** The folder that is open there, with its computer: "Irodai PC: Letöltések / Munka", "Ez a gép: /Users/x/Letöltések"
   *  (empty: none is). */
  std::string where(bool there) const {
    const Side& s = sides_[there];
    if (!there) return s.path.empty() ? "" : "Ez a gép: " + s.path;
    if (!files_ || s.place.empty()) return "";
    std::string all;
    for (size_t i = places_.size() > 1 ? 1 : 0; i < s.crumbs.size(); i++) all += (all.empty() ? "" : " / ") + s.crumbs[i];
    return s.computer + ": " + all;
  }
  /** Beside the button that copies: to where, or why not. */
  std::string target(bool toThere) const {
    const std::string no = cannot(toThere);
    return no.empty() ? "Ide: " + where(toThere) : no;
  }
  static const char* copyLabel(bool toThere) { return toThere ? "Másolás a másik gépre" : "Másolás erre a gépre"; }
  /** "12 elem · 3 kijelölve (45 MB)" */
  std::string counted(bool there, const std::vector<size_t>& chosen) const {
    const Side& s = sides_[there];
    if (s.rows.empty() && chosen.empty()) return "";
    std::string t = (s.more ? "Az első " : "") + filewords::count(s.rows.size()) + (there && s.place.empty() ? " mappa" : " elem");
    if (chosen.empty()) return t;
    uint64_t bytes = 0;
    bool files = true; // (how much is in a folder is not known yet)
    for (const size_t i : chosen) {
      if (i >= s.rows.size()) continue;
      files = files && (s.rows[i].kind == "f" || s.rows[i].kind == "x");
      bytes += s.rows[i].bytes;
    }
    return t + " · " + filewords::count(chosen.size()) + " kijelölve" + (files ? " (" + filewords::size(bytes) + ")" : "");
  }
  /** Whether that button does something for these rows. */
  bool copies(bool toThere, const std::vector<size_t>& chosen) const {
    const std::vector<Row>& rows = sides_[!toThere].rows;
    return cannot(toThere).empty() && !sides_[!toThere].old && std::any_of(chosen.begin(), chosen.end(), [&](size_t i) { return i < rows.size() && rows[i].copies(); });
  }

  /** The chosen rows of one side into the folder that is open on the other; their number. */
  size_t copy(bool toThere, const std::vector<size_t>& rows) {
    if (const std::string no = cannot(toThere); !no.empty()) return say(no), 0;
    size_t n = 0;
    const std::vector<Json> all = picked(!toThere, rows, n);
    for (const Json& r : all) into(r);
    return n;
  }

  /** Ctrl+C, Cmd+C in one of the lists: these, to be pasted into the folder that is open on the other side by then. */
  size_t mark(bool there, const std::vector<size_t>& rows) {
    size_t n = 0;
    marked_ = sides_[there].gives ? picked(there, rows, n) : std::vector<Json>();
    markedThere_ = there;
    if (n) say(filewords::count(n) + " elem kijelölve. Nyisd meg a célmappát a másik oldalon, és illeszd be oda.");
    return n;
  }
  /** … Ctrl+V, Cmd+V there. False: nothing was chosen on the other side. */
  bool pasteMarked(bool intoThere) {
    if (marked_.empty() || markedThere_ == intoThere) return false;
    if (const std::string no = takesNow(intoThere); !no.empty()) return say(no), true;
    for (const Json& r : marked_) into(r);
    return true;
  }

  /** Files of this computer by their paths (dropped here, pasted): into the folder that is open there. */
  bool put(const std::vector<std::string>& paths) {
    if (paths.empty()) return false;
    if (const std::string no = takesNow(true); !no.empty()) return say(no), false;
    into(Json::object().set("do", "put").set("from", listOf(paths)));
    return true;
  }

  /* ---- what is on its way */

  const std::vector<Card>& cards() const { return cards_; }
  bool anyOver() const { return std::any_of(cards_.begin(), cards_.end(), [](const Card& c) { return c.over; }); }
  /** All that is over leaves the list (its files stay). */
  void forgetOver() {
    for (const Card& c : cards_)
      if (c.over) ask_(Json::object().set("do", "forget").set("id", c.id));
  }
  /** "2 átvitel, 45%" – "" when nothing is on its way. */
  std::string summary() const { return summary_; }
  /** The same of what the exchange tells ({what: "transfers"}), for one computer's window that has no panel open (host
   *  empty: of all). */
  static std::string summaryOf(const Json& e, const std::string& host = "", int* running = nullptr) {
    int n = 0;
    double all = 0, safe = 0;
    for (const Json& t : e["list"].items()) {
      if (filewords::over(t["state"].str("")) || (!host.empty() && t["host"].str("") != host)) continue;
      n++;
      all += double(bytesOf(t["bytes"])), safe += double(bytesOf(t["safe"]));
    }
    if (running) *running = n;
    return !n ? "" : std::to_string(n) + " átvitel" + (all > 0 ? ", " + filewords::percent(safe / all) : "");
  }
  int running() const { return running_; }
  /** The newest one of this window (to be shown first). */
  const std::string& last() const { return last_; }

  void press(const std::string& id, const std::string& action) {
    if (action == "choose") {
      for (Question& q : questions_)
        if (q.id == id) std::swap(q, questions_.front()), later_.erase(id);
    } else if (action == "folder") {
      return; // (the app's: Card::folder)
    } else {
      ask_(Json::object().set("do", action).set("id", id));
    }
    revision_++;
  }

  /** What is to be decided now. */
  const Question* question() const { return questions_.empty() || later_.count(questions_.front().id) ? nullptr : &questions_.front(); }
  /** Of the one that is asked about: skip, replace, both (name: the new one's name; empty: the next free one) – toAll: all
   *  the others the same way. No room, or only what stays out: anything means that it should go on (looked at again). */
  void answer(const std::string& what, const std::string& name = "", bool toAll = false) {
    if (questions_.empty()) return;
    Question& q = questions_.front();
    if (what == "both" && !name.empty() && !names::single(name)) return say("Ilyen név nem adható: egyetlen név legyen, perjel nélkül.");
    if (q.at < q.taken.size()) {
      const Question::Taken& t = q.taken[q.at++];
      Json one = Json::array().push(double(t.index)).push(what == "replace" && !t.replaces ? "both" : what);
      if (what == "both" && !name.empty() && name != t.name) one.push(name);
      q.said.push(one);
      if (!toAll && q.at < q.taken.size()) return void(revision_++);
    }
    // (more than could be listed, and not said for all: beside each other, nothing is lost)
    ask_(Json::object().set("do", "choose").set("id", q.id).set("one", q.said).set("rest", toAll ? what : "both"));
    questions_.erase(questions_.begin());
    revision_++;
  }
  /** The question stays with its transfer; it is asked again when its button is pressed. */
  void later() {
    if (questions_.empty()) return;
    later_.insert(questions_.front().id);
    std::rotate(questions_.begin(), questions_.begin() + 1, questions_.end());
    revision_++;
  }
  void giveUp() {
    if (questions_.empty()) return;
    ask_(Json::object().set("do", "cancel").set("id", questions_.front().id));
    questions_.erase(questions_.begin());
    revision_++;
  }

  std::optional<Details> details() { return std::exchange(details_, std::nullopt); }

  /** This system's paths. */
  static std::string join(const std::string& folder, const std::string& name) {
    const char last = folder.empty() ? '/' : folder.back();
    return folder + (last == '/' || last == '\\' ? "" : folder.find('/') == 0 ? "/" : "\\") + name;
  }
  /** Of a drive's own folder: "" (the drives). */
  static std::string parent(const std::string& path) {
    std::string p = path;
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    if (p == "/" || (p.size() == 2 && p[1] == ':') || (p.compare(0, 9, "/Volumes/") == 0 && p.find('/', 9) == std::string::npos)) return "";
    const size_t cut = p.find_last_of("/\\");
    if (cut == std::string::npos) return "";
    if (cut == 0) return "/";
    if (p.compare(0, 2, "\\\\") == 0 && std::count(p.begin(), p.end(), '\\') <= 3) return ""; // (\\server\share)
    return p.substr(0, cut == 2 && p[1] == ':' ? 3 : cut);
  }

 private:
  enum class Asked { List, Find, Folder };
  struct Listing {
    double number = -1;
    Asked what = Asked::List;
    std::vector<Row> rows;
  };

  static double next() {
    static double n = 0; // (one row of numbers for all windows of the app)
    return ++n;
  }

  void say(const std::string& s) { notice_ = s, revision_++; }

  /** The chosen rows of a side as what is to be copied: without the folder they go into. */
  std::vector<Json> picked(bool there, const std::vector<size_t>& rows, size_t& n) {
    const Side& from = sides_[there];
    std::map<Way, std::vector<std::string>> by; // (what a search found is in many folders: from there a transfer for each)
    size_t links = 0;
    n = 0;
    if (from.old) return say("Ennek a mappának a tartalma még nem érkezett meg."), std::vector<Json>();
    for (const size_t i : rows) {
      if (i >= from.rows.size()) continue;
      const Row& r = from.rows[i];
      if (r.copies()) by[r.way].push_back(r.name), n++;
      else links++;
    }
    if (!n) return say(links ? "A hivatkozásokat nem másoljuk, mert máshová vezethetnek." : "Jelölj ki legalább egy fájlt vagy mappát."), std::vector<Json>();
    std::vector<Json> all;
    std::vector<std::string> paths;
    for (const auto& f : by) {
      if (there) {
        Way way = from.way;
        way.insert(way.end(), f.first.begin(), f.first.end());
        all.push_back(Json::object().set("do", "get").set("place", from.place).set("way", listOf(way)).set("names", listOf(f.second)));
        continue;
      }
      std::string in = from.path;
      for (const std::string& w : f.first) in = join(in, w);
      for (const std::string& name : f.second) paths.push_back(join(in, name));
    }
    if (!there) all.push_back(Json::object().set("do", "put").set("from", listOf(paths)));
    return all;
  }
  /** … into the folder that is open on the other side now. */
  void into(Json r) {
    if (r["do"].str("") == "put") r.set("place", sides_[1].place).set("way", listOf(sides_[1].way));
    else r.set("to", sides_[0].path);
    make(r);
  }
  std::string takesNow(bool there) const { return !files_ ? filewords::noFiles(why_) : sides_[there].takes ? "" : takesNot(there); }
  std::string takesNot(bool there) const {
    const Side& s = sides_[there];
    if (!there) return "Nyiss meg egy mappát ezen a gépen.";
    if (!files_) return filewords::noFiles(why_);
    return s.place.empty() ? "Nyiss meg egy mappát a másik gépen." : "Ebbe a mappába a gép tulajdonosa nem engedi a feltöltést.";
  }

  void make(Json r) {
    const double n = next();
    mine_.insert(n);
    ask_(r.set("ask", n).set("host", host_));
  }

  void ask(bool there, Json r, Asked what) {
    Side& s = sides_[there];
    if (there) r.set("host", host_).set("place", s.place).set("way", listOf(s.way));
    else r.set("here", s.path);
    const double n = next();
    if (what == Asked::Folder) folders_[n] = there;
    else at_[there].number = n, at_[there].what = what, at_[there].rows.clear();
    ask_(r.set("ask", n));
  }

  void list(bool there) {
    Side& s = sides_[there];
    Listing& at = at_[there];
    if (at.number >= 0 && at.what == Asked::Find) {
      Json stop = Json::object().set("do", "stop").set("ask", at.number);
      if (there) stop.set("host", host_);
      else stop.set("here", s.path);
      ask_(stop);
    }
    at = Listing();
    if (there && files_ && !place(s.place)) s.place.clear(), s.way.clear(); // (not connected now: it goes on in the same folder later)
    if (const std::string now = folder(there); now != opened_[there]) opened_[there] = now, s.opened++, s.old = !s.rows.empty();
    s.crumbs = crumbs(there);
    s.empty.clear(), s.came.clear();
    s.loading = s.searching = s.more = false;
    revision_++;
    if (there) {
      const Json* p = place(s.place);
      s.gives = p && (*p)["read"].b(false), s.takes = p && (*p)["write"].b(false);
      s.free = p && (*p)["free"].isString() ? "Szabad hely: " + filewords::size(bytesOf((*p)["free"])) : "";
      if (!files_ || !p) {
        s.path.clear(), s.rows.clear(), s.search.clear(), s.revision++, s.old = false;
        if (!files_) s.empty = filewords::noFiles(why_);
        else if (places_.empty()) s.empty = filewords::noFiles("none");
        else
          for (const Json& one : places_) {
            Row r;
            r.kind = "p", r.id = one["id"].str(""), r.name = one["name"].str("");
            const bool out = one["read"].b(false), in = one["write"].b(false);
            r.note = !one["no"].str("").empty() ? filewords::why(one["no"].str(""), true) : out && in ? "oda és vissza" : out ? "csak onnan ide" : in ? "csak innen oda" : "";
            if (one["free"].isString()) r.size = filewords::size(bytesOf(one["free"])) + " szabad";
            s.rows.push_back(r);
          }
        return;
      }
    } else {
      s.gives = s.takes = !s.path.empty();
      if (s.path.empty()) s.search.clear();
    }
    s.loading = true;
    if (s.search.empty()) return ask(there, Json::object().set("do", "list").set("hidden", s.hidden), Asked::List);
    s.searching = true;
    s.rows.clear(), s.revision++, s.old = false;
    ask(there, Json::object().set("do", "find").set("text", s.search).set("hidden", s.hidden), Asked::Find);
  }

  /** Which folder is open there. */
  std::string folder(bool there) const {
    std::string f = there ? sides_[1].place : sides_[0].path;
    if (there)
      for (const std::string& w : sides_[1].way) f += "\n" + w;
    return f;
  }
  /** What that part of the way is called in the list of the folder above it. */
  std::string left(bool there, size_t crumb) const {
    const Side& s = sides_[there];
    if (crumb == 0 || crumb >= s.crumbs.size()) return "";
    if (there || crumb > 1) return s.crumbs[crumb];
    return ""; // (a drive goes by its name there, not by its path)
  }

  const Json* place(const std::string& id) const {
    for (const Json& p : places_)
      if (!id.empty() && p["id"].str("") == id) return &p;
    return nullptr;
  }

  std::vector<std::string> crumbs(bool there) const {
    const Side& s = sides_[there];
    std::vector<std::string> all;
    if (there) {
      if (!files_) return all;
      if (places_.size() > 1 || s.place.empty()) all.push_back("Mappák");
      if (const Json* p = place(s.place)) all.push_back((*p)["name"].str(""));
      all.insert(all.end(), s.way.begin(), s.way.end());
      return all;
    }
    for (std::string p = s.path; !p.empty(); p = parent(p)) {
      const std::string up = parent(p);
      std::string name = up.empty() ? p : p.substr(up.size() + (up.back() == '/' || up.back() == '\\' ? 0 : 1));
      if (up.empty() && p.compare(0, 9, "/Volumes/") == 0) name = p.substr(9);
      all.insert(all.begin(), name);
    }
    all.insert(all.begin(), "Meghajtók");
    return all;
  }

  void onThere(const Json& e) {
    files_ = e["files"].b(false);
    why_ = e["why"].str("offline");
    if (!e["name"].str("").empty()) sides_[1].computer = e["name"].str();
    places_.clear();
    for (const Json& p : e["places"].items()) places_.push_back(p);
    Side& s = sides_[1];
    if (files_ && !place(s.place)) s.place = places_.size() == 1 ? places_[0]["id"].str("") : "", s.way.clear();
    const bool stays = files_ && place(s.place) && !s.rows.empty() && !s.loading;
    if (!stays) return list(true);
    const Json* p = place(s.place); // (what may be done there may have changed; the folder is as it was)
    s.gives = (*p)["read"].b(false), s.takes = (*p)["write"].b(false);
    s.crumbs = crumbs(true);
  }

  void onAnswer(const Json& e) {
    const double n = e["ask"].num(-1);
    if (auto f = folders_.find(n); f != folders_.end()) {
      const bool there = f->second;
      folders_.erase(f);
      if (e.has("no")) say(filewords::why(e["no"].str(""), true));
      else list(there);
      return;
    }
    for (const bool there : {false, true}) {
      Listing& at = at_[there];
      Side& s = sides_[there];
      if (at.number != n) continue;
      for (const Json& row : e["rows"].items()) at.rows.push_back(rowOf(row, !there));
      const bool end = e.has("end") || e.has("no");
      if (!end && at.what != Asked::Find) return; // (a folder is shown when all of it is here; what is found, as it comes)
      s.rows = at.rows;
      sort(s);
      s.revision++, s.old = false;
      if (!end) return;
      at.number = -1;
      s.loading = s.searching = false;
      s.more = e["more"].b(false);
      if (e["free"].isString()) s.free = "Szabad hely: " + filewords::size(bytesOf(e["free"]));
      else if (!there && s.path.empty()) s.free.clear();
      if (e.has("path")) s.path = e["path"].str(""), opened_[there] = folder(there); // (the same one, as this computer writes it)
      s.crumbs = crumbs(there);
      if (e.has("no")) {
        const std::string no = e["no"].str("");
        s.rows.clear();
        s.empty = no == "missing" ? "Ez a mappa már nincs meg." : no == "offline" ? filewords::noFiles("offline") : filewords::why(no, there);
        if (no == "missing" || no == "link" || no == "kind") s.takes = s.gives = false;
      } else if (s.rows.empty()) {
        s.empty = s.search.empty() ? "Üres mappa." : "Nincs ilyen nevű.";
      }
    }
  }

  static Row rowOf(const Json& j, bool here) {
    const std::vector<Json>& f = j.items();
    Row r;
    if (f.size() < 5) return r;
    r.name = f[0].str(""), r.kind = f[1].str("o"), r.bytes = bytesOf(f[2]), r.modified = f[3].num(0), r.hidden = f[4].b(false);
    if (r.kind == "v") {
      r.id = f.size() > 5 ? f[5].str("") : "";
      r.note = r.id == "/" ? "" : r.id;
      if (r.name.empty()) r.name = r.id == "/" ? "Ez a gép" : r.id, r.note.clear();
      if (!f[2].str("").empty()) r.size = filewords::size(r.bytes) + " szabad";
      return r;
    }
    if (r.kind == "f" || r.kind == "x") r.size = filewords::size(r.bytes);
    if (r.kind == "l") r.note = "hivatkozás";
    r.date = dateText(r.modified);
    if (f.size() > 5 && f[5].isArray()) {
      for (const Json& w : f[5].items()) {
        r.way.push_back(w.str(""));
        r.note += (r.note.empty() ? "" : here && !r.way.empty() && r.way[0].find('\\') == 0 ? "\\" : " / ") + r.way.back();
      }
    }
    return r;
  }

  static void sort(Side& s) {
    const By by = s.by;
    const bool down = s.down;
    std::stable_sort(s.rows.begin(), s.rows.end(), [by, down](const Row& a, const Row& b) {
      if (a.opens() != b.opens()) return a.opens(); // (folders first)
      if (by == By::Size && a.bytes != b.bytes) return down ? a.bytes > b.bytes : a.bytes < b.bytes;
      if (by == By::Date && a.modified != b.modified) return down ? a.modified > b.modified : a.modified < b.modified;
      return by == By::Name && down ? before(b.name, a.name) : before(a.name, b.name);
    });
  }

  void onTransfers(const Json& e) {
    cards_.clear();
    summary_ = summaryOf(e, "", &running_);
    std::set<std::string> asked;
    bool again[2] = {};
    std::vector<const Json*> newest; // (what is over: the last one first, after what is not)
    for (const Json& t : e["list"].items()) newest.push_back(&t);
    std::stable_sort(newest.begin(), newest.end(), [](const Json* a, const Json* b) {
      const bool x = filewords::over((*a)["state"].str("")), y = filewords::over((*b)["state"].str(""));
      return x != y ? y : x && (*a)["ended"].num(0) > (*b)["ended"].num(0);
    });
    for (const Json* one : newest) {
      const Json& t = *one;
      const std::string id = t["id"].str(""), state = t["state"].str("");
      const bool put = t["put"].b(false), over = filewords::over(state), ours = t["host"].str("") == host_;
      Card c;
      c.id = id, c.put = put, c.over = over;
      c.title = filewords::title(t["name"].str(""), uint64_t(t["more"].num(0)));
      std::string where = t["placeName"].str("");
      for (const Json& w : t["way"].items()) where += " / " + w.str("");
      const std::string other = t["hostName"].str("A másik gép") + (where.empty() ? "" : ": " + where);
      c.route = put ? "Ez a gép → " + other : other + " → " + (t["here"].str("").empty() ? "Ez a gép" : t["here"].str());
      c.line = filewords::line(t);
      if (over && t["ended"].num(0) > 0) c.line += " · " + dateText(t["ended"].num());
      c.part = filewords::part(t);
      c.percent = filewords::percent(c.part);
      c.tone = state == "done" ? panel::Tone::On : state == "failed" || state == "asking" || state == "paused" || state == "waiting" ? panel::Tone::Warn : over || state == "queue" ? panel::Tone::Off : panel::Tone::Remote;
      auto button = [&c](const char* what, const char* label) { c.actions.push_back({what, label}); };
      if (state == "asking") button("choose", "Választás…"), asked.insert(id);
      if (state == "paused") button("go", "Folytatás");
      else if (!over && state != "asking") button("pause", "Szünet");
      if (!over) button("cancel", "Megszakítás");
      if (state == "failed") button("retry", "A hibásak újra");
      if (over && (t["bad"].num(0) || t["left"].num(0))) button("details", "Részletek…");
      if (!put && state == "done") button("folder", "Mappa megnyitása"), c.folder = t["here"].str("");
      if (over) button("forget", "Eltávolítás a listáról");
      if (const uint64_t safe = bytesOf(t["safe"]); !over && safe) c.sure = "Az eddig átvitt " + filewords::size(safe) + " félkész rész törlődik. Az eredeti fájlok megmaradnak.";
      // what came to an end since the last time: the folder it went to is shown anew
      std::string& was = states_[id];
      if ((was.empty() ? listed_ : was != state) && over && ours) again[put] = true; // (a small one may be done before it is told of)
      was = state;
      cards_.push_back(std::move(c));
    }
    listed_ = true;
    questions_.erase(std::remove_if(questions_.begin(), questions_.end(), [&](const Question& q) { return !asked.count(q.id); }), questions_.end());
    for (const bool there : {false, true})
      if (again[there] && !sides_[there].loading && sides_[there].search.empty() && (there ? !sides_[1].place.empty() : !sides_[0].path.empty())) list(there);
  }

  void onQuestion(const Json& e) {
    if (e["host"].str("") != host_) return; // (the window of that connection asks it)
    const bool put = e["put"].b(false);
    Question q;
    q.id = e["id"].str("");
    q.put = put;
    q.title = filewords::title(e["name"].str(""), uint64_t(e["more"].num(0)));
    auto about = [](const Json& size, const Json& modified) {
      const std::string d = dateText(modified.num(0));
      return filewords::size(bytesOf(size)) + (d.empty() ? "" : ", " + d);
    };
    for (const Json& one : e["list"].items()) {
      const std::vector<Json>& f = one.items();
      if (f.size() < 7) continue;
      const std::string why = f[6].str("");
      if (why == "big") {
        q.out.push_back(f[1].str("") + " (" + filewords::size(bytesOf(f[2])) + ")");
        continue;
      }
      Question::Taken t;
      t.index = size_t(f[0].num(0)), t.path = f[1].str("");
      t.name = t.path.substr(t.path.rfind('/') + 1); // (no '/' in it: from its beginning)
      t.comes = about(f[2], f[3]);
      if (why == "kind") t.replaces = false, t.note = "Ott mappa van ezen a néven, itt fájl – vagy fordítva. Csak más néven férhet mellé.";
      else t.there = about(f[4], f[5]);
      q.taken.push_back(std::move(t));
    }
    const uint64_t count = uint64_t(e["count"].num(0)), listed = q.taken.size() + q.out.size();
    q.more = count > listed ? count - listed : 0;
    const std::string where = put ? "A másik gépen" : "Ezen a gépen";
    if (!q.taken.empty()) q.text = where + (q.taken.size() + q.more == 1 ? " már van ilyen nevű." : " " + filewords::count(q.taken.size() + q.more) + " ilyen nevű már van.");
    if (!q.out.empty()) q.text += (q.text.empty() ? "" : " ") + std::string("A célmeghajtó fájlrendszere ekkora fájlt nem tárolhat, ezért kimarad: ") + q.out.front() + (q.out.size() > 1 ? " és még " + filewords::count(q.out.size() - 1) : "") + ".";
    if (e["short"].b(false)) {
      q.full = q.taken.empty();
      q.text += (q.text.empty() ? "" : " ") + where + " nincs elég hely: " + filewords::size(bytesOf(e["need"])) + " kellene, és " + filewords::size(bytesOf(e["free"])) + " a szabad, amelyből egy kevésnek meg kell maradnia.";
    }
    const std::string id = q.id;
    questions_.erase(std::remove_if(questions_.begin(), questions_.end(), [&](const Question& o) { return o.id == id; }), questions_.end());
    questions_.push_back(std::move(q));
  }

  void onDetails(const Json& e) {
    Details d;
    d.id = e["id"].str("");
    for (const Card& c : cards_)
      if (c.id == d.id) d.title = c.title;
    for (const char* key : {"bad", "left"})
      for (const Json& one : e[key].items())
        if (one.items().size() > 1) d.bad.emplace_back(one.items()[0].str(""), filewords::why(one.items()[1].str(""), true));
    if (const uint64_t more = uint64_t(e["leftMore"].num(0))) d.bad.emplace_back("…", "és még " + filewords::count(more));
    details_ = std::move(d);
  }

  std::string host_;
  Ask ask_;
  Side sides_[2]; // here, there
  Listing at_[2];
  std::string opened_[2]; // which folder each shows
  std::map<double, bool> folders_; // new folders being made: which side
  std::set<double> mine_;          // transfers asked for here
  bool files_ = false;
  std::string why_ = "offline";
  std::vector<Json> places_;
  std::vector<Card> cards_;
  std::map<std::string, std::string> states_; // (what each was the last time)
  bool listed_ = false;                       // (… and whether there was one)
  std::vector<Question> questions_;
  std::set<std::string> later_;
  std::vector<Json> marked_; // (Ctrl+C in a list)
  bool markedThere_ = false;
  std::optional<Details> details_;
  std::string notice_, summary_, last_;
  int running_ = 0, revision_ = 0;
};

}  // namespace ss::filepanel
