// Files between two computers (core/files.h): both ends' Exchange, on real folders – and between them a connection made up
// here, which can be cut at any byte. What arrives is compared with what was sent; what was not finished
// must not look finished; nothing leads out of what the owner allowed. Everything is made in a folder of its own under the
// system's temporary one, which is removed at the end.
//
// files_test big <folder>: files of 4 GiB, 4 GiB + 1, 5 GiB and 20 GiB, each when there is room for it (not among the usual
// tests). files_test <part>: only that part.
#include "exchange.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/resource.h>
#endif

#include "clock.h"
#include "crypto.h"
#include "names.h"

using namespace ss;
using namespace ss::files;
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

fs::path wide(const std::string& s) { return fs::u8path(s); }
std::string narrow(const fs::path& p) { return p.u8string(); }
/** As the system takes it however long it is (on Windows an ordinary path has at most 260 letters). */
fs::path lengthy(fs::path p) {
#ifdef _WIN32
  p = L"\\\\?\\" + p.make_preferred().native();
#endif
  return p;
}

struct Temp {
  fs::path at;
  Temp(const fs::path& in = fs::temp_directory_path()) {
    at = in / ("zeylu-fajlok-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(at);
    at = fs::canonical(at);
  }
  ~Temp() {
    std::error_code e;
    fs::remove_all(lengthy(at), e);
  }
};

/** A file whose every byte depends on its place, and on `salt`. */
void make(const fs::path& p, uint64_t size, uint32_t salt = 1) {
  std::ofstream f(p, std::ios::binary);
  std::vector<uint32_t> b(64 * 1024);
  uint64_t at = 0;
  while (at < size) {
    for (size_t i = 0; i < b.size(); i++) b[i] = uint32_t((at / 4 + i) * 2654435761u) ^ (salt * 0x9E3779B9u) ^ uint32_t(at >> 20);
    const size_t n = size_t(std::min<uint64_t>(size - at, b.size() * 4));
    f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(n));
    at += n;
  }
}
std::string shaOf(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return "nincs";
  FileHash h;
  std::vector<char> b(1 << 20);
  while (f.read(b.data(), std::streamsize(b.size())), f.gcount() > 0) h.update(reinterpret_cast<const uint8_t*>(b.data()), size_t(f.gcount()));
  return FileHash::hex(h.digest());
}
/** Everything in a folder: way ("a/b") → what it is ("mappa", or its hash). */
std::map<std::string, std::string> all(const fs::path& in) {
  std::map<std::string, std::string> m;
  const fs::path top = lengthy(in);
  for (const auto& e : fs::recursive_directory_iterator(top)) {
    std::string way = narrow(e.path()).substr(narrow(top).size() + 1);
#ifdef _WIN32
    std::replace(way.begin(), way.end(), '\\', '/');
#endif
    m[way] = e.is_directory() ? "mappa" : shaOf(e.path());
  }
  return m;
}
/** How many files and folders this program has open (where it can be counted: elsewhere 0). */
size_t openNow() {
  size_t n = 0;
#ifndef _WIN32
  for (int f = 0; f < 1024; f++) n += ::fcntl(f, F_GETFD) != -1;
#endif
  return n;
}
size_t halves(const fs::path& in) {
  size_t n = 0;
  for (const auto& e : fs::recursive_directory_iterator(in)) n += names::isPartial(narrow(e.path().filename()));
  return n;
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

/** The two ends and what is between them. */
class Pair {
 public:
  static constexpr size_t kWindow = 16u << 20; // (as in bulk.h: so much may be on its way to the disk)
  std::unique_ptr<Exchange> ends[2];           // 0: who asks, 1: whose computer it is
  Setup setups[2];
  std::string host = "gep-1", device = "eszkoz-1";
  bool allowed = true;
  std::atomic<uint64_t> data[2] = {};    // bytes of Data that arrived at each
  std::atomic<uint64_t> cutAfter[2];     // … and after how many of them the connection ends (each side's own)
  std::atomic<size_t> mostWaiting{0};    // so much was at one end at most, not on the disk yet

  Pair(const std::string& askerNotes = "", const std::string& keeperNotes = "") {
    cutAfter[0] = cutAfter[1] = ~0ull;
    setups[0].notes = askerNotes, setups[0].os = "mac", setups[0].name = "Az enyém";
    setups[1].notes = keeperNotes, setups[1].os = "windows", setups[1].name = "A másik";
    for (int side : {0, 1}) make(side);
  }
  ~Pair() { cut(); }
  /** This end's app anew. */
  void make(int side) {
    cut();
    ends[side].reset();
    ends[side].reset(new Exchange(setups[side], [this, side](const Json& e) { event(side, e); }));
  }
  void makeAsker() { make(0); }
  void makeKeeper() { make(1); }
  void policy(const std::vector<Place>& places, bool files = true) {
    Json all = Json::array();
    for (const Place& p : places) all.push(Json::object().set("id", p.id).set("name", p.name).set("path", p.path).set("read", p.read).set("write", p.write));
    const size_t before = events(0, "there").size();
    ends[1]->policy(Json::object().set("files", files).set("places", all));
    until([&] { return events(0, "there").size() > before || !connected(); }, 5000);
  }
  /** … and each knows of the other. */
  void connect() {
    cut();
    const size_t before = events(0, "there").size();
    {
      std::lock_guard<std::mutex> lock(m_);
      for (Way1& w : ways_) w = Way1();
      turn_++;
    }
    const int c1 = ends[1]->open(port(1), true, device, "Telefon", allowed), c0 = ends[0]->open(port(0), false, host);
    {
      std::lock_guard<std::mutex> lock(m_);
      channels_[0] = c0, channels_[1] = c1;
      open_ = true;
      flow(0);
      flow(1);
    }
    until([&] { return events(0, "there").size() > before || !connected(); }, 5000);
  }
  /** Gone, from one moment to the other. */
  void cut() {
    {
      std::lock_guard<std::mutex> lock(m_);
      if (!open_) return;
      open_ = false;
    }
    for (int side : {0, 1}) ends[side]->close(channels_[side]);
    settle();
  }
  /** All that was handed over before was looked at. */
  void settle() {
    for (auto& e : ends) on(e->loop(), [] {});
  }
  bool connected() {
    std::lock_guard<std::mutex> lock(m_);
    return open_;
  }
  void ask(const Json& r) {
    ends[0]->ask(r);
    on(ends[0]->loop(), [] {});
  }
  /** Straight to the keeper, as anybody could who does not keep to the rules. */
  void talkToKeeper(const Json& m) {
    const std::string s = m.dump();
    toKeeper(Bulk::Talk, Bytes(s.begin(), s.end()));
  }
  void dataToKeeper(Bytes b) { toKeeper(Bulk::Data, std::move(b)); }

  /* what was said */
  std::vector<Json> events(int side, const std::string& what) {
    std::lock_guard<std::mutex> lock(m_);
    std::vector<Json> v;
    for (const Json& e : events_[side])
      if (e["what"].str("") == what) v.push_back(e);
    return v;
  }
  void forgetEvents() {
    std::lock_guard<std::mutex> lock(m_);
    for (auto& e : events_) e.clear();
  }
  std::vector<Json> heard; // everything the keeper said (Talk), in order
  std::vector<Json> said() {
    std::lock_guard<std::mutex> lock(m_);
    return heard;
  }
  /** The newest a transfer was described by. */
  Json transfer(const std::string& id) {
    const auto lists = events(0, "transfers");
    if (lists.empty()) return Json();
    for (const Json& t : lists.back()["list"].items())
      if (t["id"].str("") == id) return t;
    return Json();
  }
  /** Begins one; its id. */
  std::string make1(Json r) {
    const double ask = ++asks_;
    this->ask(r.set("ask", ask));
    for (const char* what : {"made", "refused"})
      for (const Json& e : events(0, what))
        if (e["ask"].num() == ask) return e.has("id") ? e["id"].str() : "nem: " + e["no"].str();
    return "semmi";
  }
  std::string put(const std::vector<fs::path>& from, const Way& way = {}, const std::string& place = "p") {
    Json f = Json::array();
    for (const fs::path& p : from) f.push(narrow(p));
    return make1(Json::object().set("do", "put").set("from", f).set("place", place).set("way", wayOf(way)));
  }
  std::string get(const std::vector<std::string>& names, const fs::path& to, const Way& way = {}, const std::string& place = "p") {
    return make1(Json::object().set("do", "get").set("names", wayOf(names)).set("to", narrow(to)).set("place", place).set("way", wayOf(way)));
  }
  /** Waits until it stands like this; what it was last. */
  Json wait(const std::string& id, const std::vector<std::string>& states, double ms = 60000) {
    const double until = nowMs() + ms;
    Json t;
    for (;;) {
      t = transfer(id);
      for (const std::string& s : states)
        if (t["state"].str("") == s) return t;
      if (nowMs() > until) return t;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  bool until(const std::function<bool()>& yes, double ms = 20000) {
    const double end = nowMs() + ms;
    while (!yes())
      if (nowMs() > end) return false;
      else std::this_thread::sleep_for(std::chrono::milliseconds(3));
    return true;
  }
  /** The answers of one question, together. */
  Json answer(Json r, double ms = 20000) {
    const double ask = ++asks_;
    this->ask(r.set("ask", ask));
    Json rows = Json::array(), last;
    until([&] {
      for (const Json& e : events(0, "answer"))
        if (e["ask"].num() == ask && (e.has("end") || e.has("no"))) return true;
      return false;
    }, ms);
    for (const Json& e : events(0, "answer")) {
      if (e["ask"].num() != ask) continue;
      for (const Json& row : e["rows"].items()) rows.push(row);
      last = e;
    }
    Json a = Json::object().set("rows", rows);
    for (const auto& f : last.fields())
      if (f.first != "rows") a.set(f.first, f.second);
    return a;
  }

 private:
  void toKeeper(Bulk::Stream s, Bytes b) {
    std::lock_guard<std::mutex> lock(m_);
    ways_[0].waiting += b.size() + 4;
    ways_[0].others += b.size() + 4;
    ways_[0].queue.emplace_back(s, std::move(b));
    flow(0);
  }
  struct Way1 { // from one end to the other
    std::deque<std::pair<Bulk::Stream, Bytes>> queue;
    uint64_t others = 0; // (written by the test itself)
    uint64_t written = 0, waiting = 0, unreleased = 0, below = 0;
  };
  Wire::Out port(int side) {
    Wire::Out o;
    const int turn = turn_;
    o.write = [this, side, turn](int, Bulk::Stream s, Bytes r) {
      std::lock_guard<std::mutex> lock(m_);
      if (turn != turn_) return;
      Way1& w = ways_[side];
      w.written += r.size() + 4, w.waiting += r.size() + 4;
      w.queue.emplace_back(s, std::move(r));
      flow(side);
    };
    o.askRoom = [this, side, turn](int, size_t below) {
      std::lock_guard<std::mutex> lock(m_);
      if (turn != turn_) return;
      ways_[side].below = below;
      flow(side);
    };
    o.release = [this, side, turn](int, size_t n) {
      std::lock_guard<std::mutex> lock(m_);
      if (turn != turn_) return;
      ways_[1 - side].unreleased -= n;
      flow(1 - side);
    };
    return o;
  }
  /** (locked) Hands over what may go. */
  void flow(int from) {
    if (!open_) return;
    Way1& w = ways_[from];
    const int to = 1 - from;
    for (auto it = w.queue.begin(); it != w.queue.end();) {
      const bool isData = it->first == Bulk::Data;
      const size_t n = it->second.size();
      if (isData && w.unreleased + n > kWindow) break;
      w.waiting -= n + 4;
      if (isData) {
        w.unreleased += n;
        mostWaiting = std::max<size_t>(mostWaiting, w.unreleased);
        if (data[to] + n > cutAfter[to]) { // here it ends
          cutAfter[to] = ~0ull;
          open_ = false;
          for (int side : {0, 1}) ends[side]->loop().post([this, side, c = channels_[side]] { ends[side]->close(c); });
          return;
        }
        data[to] += n;
      } else if (from == 1) {
        heard.push_back(Json::parse(std::string(it->second.begin(), it->second.end())));
      }
      ends[to]->record(channels_[to], it->first, std::move(it->second));
      it = w.queue.erase(it);
    }
    if (w.below && w.waiting < w.below) {
      w.below = 0;
      ends[from]->room(channels_[from], w.written + w.others - w.waiting);
    }
  }
  void event(int side, const Json& e) {
    if (e["type"].str("") != "files") return; // (the clipboard's: clip_test)
    std::lock_guard<std::mutex> lock(m_);
    events_[side].push_back(e);
  }
  std::mutex m_;
  bool open_ = false;
  int channels_[2] = {}, turn_ = 0;
  Way1 ways_[2];
  std::vector<Json> events_[2];
  std::atomic<int> asks_{0};
};

/** Two folders: mine, and one of the other computer's that is allowed both ways. */
struct Two {
  Temp temp;
  fs::path mine = temp.at / wide("enyém"), theirs = temp.at / wide("másik"), notes0 = temp.at / "jegyzet-0", notes1 = temp.at / "jegyzet-1";
  std::unique_ptr<Pair> p;
  Two(const fs::path& in = fs::temp_directory_path()) : temp(in) {
    fs::create_directories(mine);
    fs::create_directories(theirs);
    p.reset(new Pair(narrow(notes0), narrow(notes1)));
    allow();
    p->connect();
  }
  void allow(bool read = true, bool write = true) { p->policy({Place{"p", "Közös", narrow(theirs), read, write}}); }
};

/** Emptied for the next round – when both ends have let go of it: on Windows nobody can remove a folder that is open. */
void anew(Two& two, const fs::path& p) {
  std::error_code e;
  CHECK(two.p->until([&] { return fs::remove_all(lengthy(p), e), !e; }, 5000), "nem engedték el: " + narrow(p.filename()) + " – " + e.message());
  fs::create_directories(p);
}

std::string stateOf(const Json& t) { return t["state"].str("semmi") + " (" + t["why"].str("") + "), " + std::to_string(int(t["done"].num(0))) + "/" + std::to_string(int(t["files"].num(0))) + ", hibás " + std::to_string(int(t["bad"].num(0))); }

/* ------------------------------------------------ all sizes, both ways */

void sizes() {
  Two two;
  std::vector<fs::path> files;
  std::vector<std::string> names;
  for (const uint64_t n : {uint64_t(0), uint64_t(1), uint64_t(kPieceLeast - 1), uint64_t(kPieceLeast), uint64_t(kPieceLeast + 1), uint64_t(kPieceMost - 1), uint64_t(kPieceMost), uint64_t(kPieceMost + 1),
                           uint64_t(3 * kPieceMost + 7), uint64_t(5000011)}) {
    names.push_back(std::to_string(n) + " bájt.bin");
    files.push_back(two.mine / wide(names.back()));
    make(files.back(), n, uint32_t(n));
  }
  fs::last_write_time(files[1], fs::file_time_type::clock::now() - std::chrono::hours(5000));
  const std::string put = two.p->put(files);
  Json t = two.p->wait(put, {"done", "failed", "paused", "asking"});
  CHECK(t["state"].str("") == "done" && t["done"].num() == 10 && t["safe"].str("x") == t["bytes"].str(""), "küldés: " + stateOf(t));
  CHECK(all(two.mine) == all(two.theirs), "a túloldalon más van");
  CHECK(std::abs(std::chrono::duration<double>(fs::last_write_time(files[1]) - fs::last_write_time(two.theirs / wide(names[1]))).count()) < 2, "a módosítás ideje nem ment át");
  const fs::path back = two.temp.at / "vissza";
  fs::create_directories(back);
  const std::string get = two.p->get(names, back);
  t = two.p->wait(get, {"done", "failed", "paused", "asking"});
  CHECK(t["state"].str("") == "done" && t["there"].str("") == narrow(two.theirs), "lekérés: " + stateOf(t));
  CHECK(all(back) == all(two.mine), "ami visszajött, más");
  CHECK(!halves(two.theirs) && !halves(back), "félkész fájl maradt");
  // the list to check it by, as shasum writes it
  two.p->ask(Json::object().set("do", "sums").set("id", get).set("to", narrow(two.temp.at / "lista.sha256")));
  std::ifstream list(two.temp.at / "lista.sha256");
  size_t lines = 0;
  for (std::string line; std::getline(list, line); lines++) CHECK(line.size() > 66 && line.substr(0, 64) == shaOf(back / wide(line.substr(66))), "az ellenőrző lista sora: " + line);
  CHECK(lines == 10, "az ellenőrző lista: " + std::to_string(lines) + " sor");
}

/** Folders in folders, empty ones, names of all kinds, a link that leads out. */
void trees() {
  Two two;
  const fs::path in = two.mine / wide("Családi képek");
  fs::path deep = in;
  fs::create_directories(in / wide("üres mappa") / wide("abban is üres"));
  for (int i = 0; i < 40; i++) fs::create_directory(lengthy(deep /= wide("mélyebb " + std::to_string(i))));
  make(lengthy(deep / wide("az alján.txt")), 1234);
  for (const char* n : {"árvíztűrő tükörfúrógép.txt", "ÁRVÍZTŰRŐ 2.txt", "日本語のファイル.txt", "😀 öröm.png", "Файл.txt", ".rejtett", "szóköz  kettő.txt", "pont. pont.txt", "#%&{}$!'@+`=.txt"}) make(in / wide(n), 100 + std::strlen(n), uint32_t(std::strlen(n)));
  make(two.temp.at / "titok.txt", 10);
#ifndef _WIN32
  fs::create_symlink(two.temp.at, in / "kifele");
  fs::create_symlink(two.temp.at / "titok.txt", in / "kifele-fajl");
  fs::permissions(in / wide("Файл.txt"), fs::perms::owner_exec, fs::perm_options::add);
#endif
  const std::string put = two.p->put({in});
  Json t = two.p->wait(put, {"done", "failed", "paused", "asking"});
  CHECK(t["state"].str("") == "done" && t["files"].num() == 10, "mappa küldése: " + stateOf(t));
  std::map<std::string, std::string> mine = all(two.mine), theirs = all(two.theirs);
#ifndef _WIN32
  CHECK(t["left"].num() == 2, "a két hivatkozásról nem szólt: " + std::to_string(int(t["left"].num())));
  CHECK(!fs::exists(fs::symlink_status(two.theirs / wide("Családi képek") / "kifele")) && !fs::exists(fs::symlink_status(two.theirs / wide("Családi képek") / "kifele-fajl")), "átment egy hivatkozás");
  for (auto it = mine.begin(); it != mine.end();) it = it->first.find("kifele") != std::string::npos ? mine.erase(it) : std::next(it);
  CHECK((fs::status(two.theirs / wide("Családi képek") / wide("Файл.txt")).permissions() & fs::perms::owner_exec) != fs::perms::none, "a futtatható fájl joga elveszett");
  CHECK((fs::status(two.theirs / wide("Családi képek") / ".rejtett").permissions() & fs::perms::owner_exec) == fs::perms::none, "futtatható lett, ami nem volt az");
#endif
  CHECK(mine == theirs, "a mappa másképp ért át: " + std::to_string(mine.size()) + " és " + std::to_string(theirs.size()));
  const fs::path back = two.temp.at / "vissza";
  fs::create_directories(back);
  t = two.p->wait(two.p->get({"Családi képek"}, back), {"done", "failed", "paused", "asking"});
  CHECK(t["state"].str("") == "done" && all(back) == theirs, "mappa lekérése: " + stateOf(t));
  // once more to the same place: the folders are there already, the files are asked about
  t = two.p->wait(two.p->put({in / wide("üres mappa")}, {"Családi képek"}), {"done", "failed", "paused", "asking"});
  CHECK(t["state"].str("") == "done" && t["files"].num() == 0, "üres mappa, ami már ott van: " + stateOf(t));
}

/* ------------------------------------------------ names that are taken */

void conflicts() {
  Two two;
  auto text = [](const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; };
  auto read = [](const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
  };
  for (const bool put : {true, false}) {
    const fs::path from = put ? two.mine : two.theirs, to = put ? two.theirs : two.temp.at / "ide";
    for (const fs::path& p : {two.mine, two.theirs, two.temp.at / "ide"}) anew(two, p);
    fs::create_directories(from / "m" / "belso");
    for (const char* n : {"a.txt", "b.txt", "c.txt", "d.txt", "uj.txt"}) text(from / "m" / n, std::string("új ") + n);
    text(from / "m" / "belso" / "e.txt", "új e");
    text(from / "m" / "akadaly", "új akadály");
    fs::create_directories(to / "m" / "akadaly"); // (a folder where a file is to go)
    for (const char* n : {"a.txt", "b.txt", "c.txt", "d.txt"}) text(to / "m" / n, std::string("régi ") + n);
    text(to / "m" / "belso", "fájl a mappa helyén");
    two.p->forgetEvents();
    const std::string id = put ? two.p->put({from / "m"}) : two.p->get({"m"}, to);
    Json t = two.p->wait(id, {"done", "failed", "paused", "asking"});
    CHECK(t["state"].str("") == "asking", std::string(put ? "küldés" : "lekérés") + ", foglalt nevek: " + stateOf(t));
    const auto asked = two.p->events(0, "ask");
    CHECK(asked.size() == 1 && asked[0]["count"].num() == 6 && !asked[0]["short"].b(), "a kérdés: " + (asked.empty() ? "nincs" : asked[0].dump()));
    two.p->ends[0]->ask(Json::object().set("do", "state")); // (a window opened later: the same question once more)
    CHECK(two.p->until([&] { return two.p->events(0, "ask").size() == 2; }, 5000) && two.p->events(0, "ask")[1].dump() == asked[0].dump(), "a kérdés kérésre újra");
    if (asked.empty()) continue;
    CHECK(read(to / "m" / "a.txt") == "régi a.txt" && !fs::exists(to / "m" / "uj.txt"), "döntés előtt már írt oda");
    Json one = Json::array();
    for (const Json& c : asked[0]["list"].items()) {
      const std::string path = c.items()[1].str(), why = c.items()[6].str();
      CHECK(why == (path == "m/belso" || path == "m/akadaly" ? "kind" : "same"), "az ok: " + path + " " + why);
      if (path == "m/a.txt") one.push(Json::array().push(c.items()[0]).push("replace"));
      if (path == "m/b.txt") one.push(Json::array().push(c.items()[0]).push("skip"));
      if (path == "m/c.txt") one.push(Json::array().push(c.items()[0]).push("both").push("másik név.txt"));
      if (path == "m/akadaly") one.push(Json::array().push(c.items()[0]).push("replace")); // (which it cannot)
    }
    two.p->ask(Json::object().set("do", "choose").set("id", id).set("rest", "both").set("one", one));
    t = two.p->wait(id, {"done", "failed", "paused"});
    CHECK(t["state"].str("") == "done" && t["skipped"].num() == 1 && t["done"].num() == 6, "a döntés után: " + stateOf(t));
    CHECK(read(to / "m" / "a.txt") == "új a.txt", "a csere nem történt meg");
    CHECK(read(to / "m" / "b.txt") == "régi b.txt" && !fs::exists(to / "m" / "b (2).txt"), "a kihagyott mégis jött");
    CHECK(read(to / "m" / "c.txt") == "régi c.txt" && read(to / "m" / wide("másik név.txt")) == "új c.txt", "az átnevezett");
    CHECK(read(to / "m" / "d.txt") == "régi d.txt" && read(to / "m" / "d (2).txt") == "új d.txt", "mindkettő megmarad");
    CHECK(read(to / "m" / "belso") == "fájl a mappa helyén" && read(to / "m" / "belso (2)" / "e.txt") == "új e", "mappa, aminek a helyén fájl van");
    CHECK(fs::is_directory(to / "m" / "akadaly") && read(to / "m" / "akadaly (2)") == "új akadály", "fájl, aminek a helyén mappa van");
    CHECK(read(to / "m" / "uj.txt") == "új uj.txt" && !halves(to), "a többi");
  }
  // two files that are one name to the disk: neither may take the other's place
  for (const fs::path& p : {two.mine, two.theirs}) anew(two, p);
  fs::create_directories(two.mine / "x");
  fs::create_directories(two.mine / "y");
  text(two.mine / "x" / "egy.txt", "az első");
  text(two.mine / "y" / "egy.txt", "a második");
  text(two.theirs / "egy.txt", "ami ott volt");
  const std::string id = two.p->put({two.mine / "x" / "egy.txt", two.mine / "y" / "egy.txt"});
  two.p->wait(id, {"asking", "failed", "done"});
  two.p->ask(Json::object().set("do", "choose").set("id", id).set("rest", "replace"));
  const Json t = two.p->wait(id, {"done", "failed", "paused"});
  CHECK(t["state"].str("") == "done" && read(two.theirs / "egy.txt") == "az első" && read(two.theirs / "egy (2).txt") == "a második", "két azonos nevű: " + stateOf(t));
}

/* ------------------------------------------------ breaks */

/** Cut at a part of the way, and on: what was safe does not go again, and what arrives is what was sent. */
void breaks() {
  Two two;
  const uint64_t size = 60000001;
  make(two.mine / "nagy.bin", size, 7);
  make(two.theirs / "onnan.bin", size, 8);
  const fs::path to = two.temp.at / "ide";
  for (const bool put : {true, false})
    for (const double part : {0.01, 0.5, 0.99}) {
      anew(two, to);
      fs::remove(two.theirs / "nagy.bin");
      const int at = put ? 1 : 0;
      two.p->data[at] = 0;
      two.p->cutAfter[at] = uint64_t(part * double(size));
      const std::string name = std::string(put ? "küldés" : "lekérés") + " megszakítva " + std::to_string(int(part * 100)) + " %-nál";
      const std::string id = put ? two.p->put({two.mine / "nagy.bin"}) : two.p->get({"onnan.bin"}, to);
      Json t = two.p->wait(id, {"waiting", "done", "failed", "paused"});
      CHECK(t["state"].str("") == "waiting" && t["why"].str("") == "offline", name + ": " + stateOf(t));
      const fs::path there = put ? two.theirs / "nagy.bin" : to / "onnan.bin";
      CHECK(!fs::exists(there) && halves(there.parent_path()) == 1, name + ": késznek látszik, ami nem az");
      const uint64_t safe = std::stoull(t["safe"].str("0")), first = two.p->data[at];
      CHECK(safe <= first, name + ": biztonságban " + std::to_string(safe) + ", de csak ennyi ért át: " + std::to_string(first));
      two.p->connect();
      t = two.p->wait(id, {"done", "failed", "paused"});
      CHECK(t["state"].str("") == "done" && shaOf(there) == shaOf(put ? two.mine / "nagy.bin" : two.theirs / "onnan.bin"), name + ", folytatva: " + stateOf(t));
      CHECK(two.p->data[at] <= size + size / 100, name + ": többet küldött újra, mint kellett (összesen " + std::to_string(two.p->data[at]) + ")");
      CHECK(!halves(two.theirs) && !halves(to), name + ": félkész maradt");
    }
}

/** The apps end (both, in the middle of it), and are started again. */
void restarts() {
  Two two;
  const uint64_t size = 50000003;
  make(two.mine / "nagy.bin", size, 3);
  for (int i = 0; i < 50; i++) make(two.mine / ("kicsi " + std::to_string(i)), 1000 + i, uint32_t(i));
  std::vector<fs::path> from;
  for (const auto& e : fs::directory_iterator(two.mine)) from.push_back(e.path());
  std::sort(from.begin(), from.end());
  two.p->cutAfter[1] = 30000000;
  const std::string id = two.p->put(from);
  Json t = two.p->wait(id, {"waiting", "done", "failed"});
  CHECK(t["state"].str("") == "waiting", "megszakadt: " + stateOf(t));
  two.p->forgetEvents();
  two.p->makeAsker(); // (the old ones are gone, only their notes are left)
  two.p->makeKeeper();
  two.allow();
  t = two.p->wait(id, {"paused"});
  CHECK(t["state"].str("") == "paused" && t["why"].str("") == "restart" && t["files"].num() == 51 && std::stoull(t["safe"].str("0")) > 0, "újraindítás után: " + stateOf(t));
  two.p->connect();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(two.p->transfer(id)["state"].str("") == "paused", "magától folytatta");
  two.p->ask(Json::object().set("do", "go").set("id", id));
  t = two.p->wait(id, {"done", "failed", "paused"});
  t = two.p->wait(id, {"done", "failed"});
  CHECK(t["state"].str("") == "done" && t["done"].num() == 51, "folytatva: " + stateOf(t));
  CHECK(all(two.mine) == all(two.theirs), "az újraindítás után más ért át");
  // it is remembered, and can be forgotten
  two.p->forgetEvents();
  two.p->makeAsker();
  t = two.p->wait(id, {"done"}, 3000);
  CHECK(t["state"].str("") == "done" && t["files"].num() == 51 && t["bytes"].str("") == std::to_string(size + 50 * 1000 + 49 * 25), "az előzményekben: " + stateOf(t));
  two.p->ask(Json::object().set("do", "forget").set("id", id));
  CHECK(two.p->until([&] { return two.p->transfer(id).isNull(); }, 3000) && fs::is_empty(two.notes0) && fs::is_empty(two.notes1), "az elfelejtett nyoma megmaradt");
  // the same the other way
  const fs::path to = two.temp.at / "ide";
  fs::create_directories(to);
  two.p->connect();
  two.p->data[0] = 0;
  two.p->cutAfter[0] = 30000000;
  std::vector<std::string> names;
  for (const fs::path& f : from) names.push_back(narrow(f.filename()));
  const std::string get = two.p->get(names, to);
  t = two.p->wait(get, {"waiting", "done", "failed"});
  CHECK(t["state"].str("") == "waiting", "lekérés megszakadt: " + stateOf(t));
  two.p->forgetEvents();
  two.p->makeAsker();
  two.p->connect();
  two.p->wait(get, {"paused"});
  two.p->ask(Json::object().set("do", "go").set("id", get));
  t = two.p->wait(get, {"done", "failed"});
  CHECK(t["state"].str("") == "done" && all(to) == all(two.theirs) && !halves(to), "lekérés folytatva: " + stateOf(t));
}

/** An app nobody is connected to: what it says of its transfers. */
struct Alone {
  std::mutex m;
  Json list;
  int told = 0;
  Exchange x; // (the last: it is gone before the others)
  explicit Alone(const Setup& s) : x(s, [this](const Json& e) {
    if (e["what"].str() != "transfers") return;
    std::lock_guard<std::mutex> lock(m);
    list = e["list"], told++;
  }) {}
  /** Asked, and answered: this one's state ("" – it does not know it). */
  std::string state(const std::string& id) {
    int before;
    {
      std::lock_guard<std::mutex> lock(m);
      before = told;
    }
    x.ask(Json::object().set("do", "state"));
    for (int i = 0; i < 500; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      std::lock_guard<std::mutex> lock(m);
      if (told == before) continue;
      for (const Json& t : list.items())
        if (t["id"].str("") == id) return t["state"].str("") + ":" + t["why"].str("");
      return "";
    }
    return "?";
  }
};

/** More windows of the app on one computer (on Windows each is a program), and the always-available agent: a transfer is one's
 *  at a time, and goes to the next one when that window is closed. */
void moreWindows() {
  Two two;
  make(two.mine / "nagy.bin", 50000003, 3);
  two.p->cutAfter[1] = 10000000;
  const std::string id = two.p->put({two.mine / "nagy.bin"});
  two.p->wait(id, {"waiting", "done", "failed"});
  Setup agents = two.p->setups[0];
  agents.asks = false;
  Alone second(two.p->setups[0]), agent(agents);
  CHECK(second.state(id).empty() && agent.state(id).empty(), "egy másik ablak futó átvitele: " + second.state(id) + ", " + agent.state(id));
  two.p->cut();
  two.p->ends[0].reset(); // (the window it was begun in is closed)
  CHECK(agent.state(id).empty() && second.state(id) == "paused:restart", "az ablak bezárása után a másiké: " + agent.state(id) + ", " + second.state(id));
  two.p->forgetEvents();
  two.p->makeAsker(); // (a new one: it stays with the one that has it)
  two.p->connect();
  two.p->ask(Json::object().set("do", "state"));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(two.p->transfer(id).isNull(), "egyszerre két ablaké");
  second.x.ask(Json::object().set("do", "cancel").set("id", id));
  CHECK(second.state(id) == "cancelled:", "megszakítva ott: " + second.state(id));
  two.p->ask(Json::object().set("do", "state"));
  const Json t = two.p->wait(id, {"cancelled"}, 3000);
  CHECK(t["state"].str("") == "cancelled", "az előzmény mindkettőben: " + stateOf(t));
}

/** Another file by the same name in the middle of it: nothing of the two is mixed. */
void changedSource() {
  for (const bool put : {true, false})
    for (const bool sly : {false, true}) { // (sly: the same size and the same time, only its beginning is other)
      Two two;
      const fs::path from = (put ? two.mine : two.theirs) / "valtozik.bin", to = put ? two.theirs : two.temp.at / "ide";
      fs::create_directories(to);
      make(from, 40000000, 1);
      const auto when = fs::last_write_time(from);
      two.p->cutAfter[put ? 1 : 0] = 30000000;
      const std::string id = put ? two.p->put({from}) : two.p->get({"valtozik.bin"}, to);
      Json t = two.p->wait(id, {"waiting", "done", "failed"});
      if (sly) {
        std::fstream f(from, std::ios::binary | std::ios::in | std::ios::out);
        f.write("mas", 3);
        f.close();
        fs::last_write_time(from, when);
      } else {
        make(from, 41000001, 2);
      }
      two.p->connect();
      t = two.p->wait(id, {"done", "failed", "paused"});
      const std::string name = std::string(put ? "küldés" : "lekérés") + (sly ? ", alattomosan más" : ", más fájl");
      CHECK(t["state"].str("") == "done" && shaOf(to / "valtozik.bin") == shaOf(from), name + ": " + stateOf(t));
      CHECK(t["safe"].str("") == std::to_string(fs::file_size(from)) && t["bytes"].str("") == t["safe"].str(""), name + ": a mérete " + t["bytes"].str(""));
    }
}

/* ------------------------------------------------ what is not allowed */

void rights() {
  Two two;
  make(two.mine / "nagy.bin", 80000000, 5);
  make(two.theirs / "onnan.bin", 80000000, 6);
  const fs::path to = two.temp.at / "ide";
  fs::create_directories(to);
  // taken back while it goes: at once, both ways
  two.p->setups[0].writing = two.p->setups[1].writing = [](size_t n) { std::this_thread::sleep_for(std::chrono::microseconds(n / 200)); };
  two.p->makeAsker();
  two.p->makeKeeper();
  two.allow();
  two.p->connect();
  for (const bool put : {true, false}) {
    const std::string id = put ? two.p->put({two.mine / "nagy.bin"}) : two.p->get({"onnan.bin"}, to);
    two.p->until([&] { return two.p->data[put ? 1 : 0] > 8000000; });
    two.allow(put, !put); // (only the other direction stays)
    const uint64_t then = two.p->data[put ? 1 : 0];
    Json t = two.p->wait(id, {"paused", "done", "failed"});
    CHECK(t["state"].str("") == "paused" && t["why"].str("") == "revoked", "visszavont engedély: " + stateOf(t));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(two.p->data[put ? 1 : 0] - then <= Pair::kWindow + (8u << 20), "a visszavonás után is ment: " + std::to_string(two.p->data[put ? 1 : 0] - then));
    CHECK(!fs::exists(put ? two.theirs / "nagy.bin" : to / "onnan.bin"), "a félkész késznek látszik");
    two.p->ask(Json::object().set("do", "go").set("id", id));
    t = two.p->wait(id, {"paused", "done", "failed"});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    t = two.p->wait(id, {"paused", "done", "failed"});
    CHECK(t["state"].str("") == "paused" && t["why"].str("") == "denied", "engedély nélkül folytatva: " + stateOf(t));
    two.allow();
    two.p->ask(Json::object().set("do", "go").set("id", id));
    t = two.p->wait(id, {"done", "failed"});
    CHECK(t["state"].str("") == "done", "az engedély visszaadása után: " + stateOf(t));
  }
  CHECK(shaOf(two.theirs / "nagy.bin") == shaOf(two.mine / "nagy.bin") && shaOf(to / "onnan.bin") == shaOf(two.theirs / "onnan.bin"), "a visszavonás után más ért át");
  // the device itself is not allowed any more
  two.p->policy({}, false);
  CHECK(two.p->put({two.mine / "nagy.bin"}) == "nem: off", "kikapcsolt fájlátvitelnél is elindult");
  CHECK(two.p->answer(Json::object().set("do", "list").set("place", "p").set("way", Json::array()))["no"].str("") == "off", "kikapcsolva is felsorolt");
}

/** Straight to the keeper, by somebody who does not keep to anything. */
void hostile() {
  Two two;
  make(two.theirs / "a.txt", 100);
  fs::create_directories(two.theirs / "mappa");
  make(two.temp.at / "titok.txt", 100);
#ifndef _WIN32
  fs::create_symlink(two.temp.at, two.theirs / "kifele");
  fs::create_symlink(two.temp.at / "titok.txt", two.theirs / "titok-link");
#endif
  const std::map<std::string, std::string> before = all(two.temp.at);
  auto way = [](const std::vector<std::string>& w) { return wayOf(w); };
  // out of the folder, by any kind of way
  double q = 1000;
  auto said = [&](const char* key, double n) {
    Json found;
    two.p->until([&] {
      for (const Json& m : two.p->said())
        if (m[key].num(-1) == n && (m.has("no") || m.has("end") || m.has("say"))) return found = m, true;
      return false;
    }, 3000);
    return found;
  };
  for (const Json& w : {way({".."}), way({"mappa", "..", ".."}), way({"/"}), way({"mappa/../.."}), way({"mappa\\..\\.."}), way({""}), way({"kifele"}), way({"titok-link"}), Json("mappa"), Json(3), Json::object().set("a", 1),
                        way(std::vector<std::string>(200, "mappa"))}) {
    two.p->talkToKeeper(Json::object().set("q", ++q).set("do", "list").set("place", "p").set("way", w));
    CHECK(said("q", q).has("no"), "felsorolta: " + w.dump().substr(0, 60));
    two.p->talkToKeeper(Json::object().set("q", ++q).set("do", "folder").set("place", "p").set("way", w).set("name", "itt jartam"));
    CHECK(said("q", q).has("no"), "mappát készített: " + w.dump().substr(0, 60));
    two.p->talkToKeeper(Json::object().set("q", ++q).set("do", "find").set("place", "p").set("way", w).set("text", ""));
    CHECK(said("q", q).has("no"), "keresett: " + w.dump().substr(0, 60));
    for (const char* what : {"put", "get"}) {
      two.p->talkToKeeper(Json::object().set("x", ++q).set("do", what).set("id", std::string(32, 'a')).set("place", "p").set("way", w));
      CHECK(said("x", q).has("no"), std::string(what) + " elindult: " + w.dump().substr(0, 60));
    }
  }
  for (const char* place : {"", "x", "p/..", "/"}) {
    two.p->talkToKeeper(Json::object().set("q", ++q).set("do", "list").set("place", place).set("way", Json::array()));
    CHECK(said("q", q)["no"].str("") == "denied", std::string("idegen hely: ") + place);
  }
  for (const char* name : {"..", "a/b", "../ki", ""}) {
    two.p->talkToKeeper(Json::object().set("q", ++q).set("do", "folder").set("place", "p").set("way", Json::array()).set("name", name));
    (void)said("q", q);
  }
  // (a name that cannot be one becomes one, in the same folder – and nowhere else)
  std::map<std::string, std::string> now = all(two.temp.at);
  for (const auto& b : before) now.erase(b.first);
  for (const auto& n : now) CHECK(n.first.rfind(narrow(fs::relative(two.theirs, two.temp.at)) + "/_", 0) == 0 || n.first.find("a_b") != std::string::npos || n.first.rfind("jegyzet", 0) == 0 || n.first.find(".._ki") != std::string::npos, "valahol máshol készült: " + n.first);
  // lists that are none
  for (const std::string& rows : {std::string("[[-1,\"..\",\"f\",\"1\",0]]"), std::string("[[-1,\"a/b\",\"f\",\"1\",0]]"), std::string("[[0,\"a\",\"f\",\"1\",0]]"), std::string("[[-1,\"a\",\"f\",\"1\",0],[0,\"b\",\"f\",\"1\",0]]"), std::string("[[-1,\"a\",\"f\",\"-1\",0]]"),
                                  std::string("[[-1,\"a\",\"l\",\"1\",0]]"), std::string("[[-2,\"a\",\"f\",\"1\",0]]"), std::string("[[0.5,\"a\",\"f\",\"1\",0]]"), std::string("[[-1,\"a\",\"f\",\"99999999999999999999\",0]]"), std::string("{\"a\":1}"), std::string("[1,2]")}) {
    two.p->talkToKeeper(Json::object().set("x", ++q).set("do", "put").set("id", std::string(31, 'b') + "0").set("place", "p").set("way", Json::array()));
    two.p->talkToKeeper(Json::object().set("x", q).set("rows", Json::parse(rows)));
    CHECK(said("x", q)["no"].str("") == "list", "elfogadott lista: " + rows);
  }
  // contents nobody asked for, or that do not fit
  auto rec = [](Rec what, uint32_t x, uint32_t i, const std::vector<uint64_t>& numbers, size_t more) {
    Bytes b(kRecHead + numbers.size() * 8 + more);
    b[0] = uint8_t(what);
    putU32(&b[4], x);
    putU32(&b[8], i);
    for (size_t k = 0; k < numbers.size(); k++) putU64(&b[kRecHead + k * 8], numbers[k]);
    return b;
  };
  const std::vector<std::vector<Bytes>> bad = {
      {rec(Rec::Begin, 0, 5, {0, 10, 0}, 0)},                                                   // not in the list
      {rec(Rec::Begin, 0, 1, {0, 10, 0}, 0)},                                                   // a folder
      {rec(Rec::Begin, 0, 0, {5, 10, 0}, 0)},                                                   // from a place that was not agreed on
      {rec(Rec::Begin, 0, 0, {11, 10, 0}, 0)}, {rec(Rec::Begin, 0, 0, {0, 10}, 0)},             // beyond its end; too short
      {rec(Rec::Begin, 0, 0, {0, 10, 0}, 0), rec(Rec::Piece, 0, 0, {1}, 5)},                    // a hole
      {rec(Rec::Begin, 0, 0, {0, 10, 0}, 0), rec(Rec::Piece, 0, 0, {0}, 11)},                   // more than there is
      {rec(Rec::Begin, 0, 0, {0, 10, 0}, 0), rec(Rec::Piece, 0, 0, {0}, 5), rec(Rec::End, 0, 0, {10}, 32)}, // over too early
      {rec(Rec::Begin, 0, 0, {0, 10, 0}, 0), rec(Rec::Begin, 0, 2, {0, 10, 0}, 0)},             // two at once
      {rec(Rec::Begin, 0, 2, {0, 10, 0}, 0)},                                                   // one that is left out
  };
  int n = 0;
  for (const auto& records : bad) {
    ++n;
    const std::string id = std::string(30, 'c') + (n < 10 ? "0" : "") + std::to_string(n);
    two.p->talkToKeeper(Json::object().set("x", ++q).set("do", "put").set("id", id).set("place", "p").set("way", Json::array()));
    two.p->talkToKeeper(Json::object().set("x", q).set("rows", Json::parse("[[-1,\"uj.txt\",\"f\",\"10\",0],[-1,\"m\",\"d\",\"0\",0],[-1,\"masik.txt\",\"f\",\"10\",0]]")));
    two.p->talkToKeeper(Json::object().set("x", q).set("do", "listed").set("items", 3));
    CHECK(said("x", q)["say"].str("") == "looked", "a rendes lista sem jó");
    two.p->talkToKeeper(Json::object().set("x", q).set("one", Json::parse(n == 10 ? "[[2,\"skip\"]]" : "[]")));
    two.p->talkToKeeper(Json::object().set("x", q).set("do", "go"));
    two.p->until([&] {
      for (const Json& m : two.p->said())
        if (m["x"].num(-1) == q && m["say"].str("") == "ready") return true;
      return false;
    }, 3000);
    for (Bytes b : records) {
      putU32(&b[4], uint32_t(q));
      two.p->dataToKeeper(std::move(b));
    }
    bool ended = two.p->until([&] {
      for (const Json& m : two.p->said())
        if (m["x"].num(-1) == q && m["no"].str("") == "rules") return true;
      return false;
    }, 3000);
    CHECK(ended, "elfogadta: " + std::to_string(n) + ". rossz tartalom");
    CHECK(!fs::exists(two.theirs / "uj.txt") && !fs::exists(two.theirs / "masik.txt"), "késznek mutatta: " + std::to_string(n));
  }
  for (int i = 1; i <= int(bad.size()); i++) two.p->talkToKeeper(Json::object().set("q", ++q).set("do", "forget").set("id", std::string(30, 'c') + (i < 10 ? "0" : "") + std::to_string(i)));
  CHECK(said("q", q)["end"].b(false) && !halves(two.theirs), "az elfelejtett átvitelekből maradt valami");
  // contents that are not what their hash says
  two.p->talkToKeeper(Json::object().set("x", ++q).set("do", "put").set("id", std::string(32, 'd')).set("place", "p").set("way", Json::array()));
  two.p->talkToKeeper(Json::object().set("x", q).set("rows", Json::parse("[[-1,\"hamis.txt\",\"f\",\"10\",0]]")));
  two.p->talkToKeeper(Json::object().set("x", q).set("do", "listed").set("items", 1));
  said("x", q);
  two.p->talkToKeeper(Json::object().set("x", q).set("do", "go"));
  two.p->until([&] { for (const Json& m : two.p->said()) if (m["x"].num(-1) == q && m["say"].str("") == "ready") return true; return false; }, 3000);
  two.p->dataToKeeper(rec(Rec::Begin, uint32_t(q), 0, {0, 10, 0}, 0));
  two.p->dataToKeeper(rec(Rec::Piece, uint32_t(q), 0, {0}, 10));
  two.p->dataToKeeper(rec(Rec::End, uint32_t(q), 0, {10}, 32));
  bool told = two.p->until([&] {
    for (const Json& m : two.p->said())
      if (m["x"].num(-1) == q && m["bad"].isArray()) return m["bad"].items()[1].str("") == "hash" && m["bad"].items()[2].b(false);
    return false;
  }, 3000);
  CHECK(told && !fs::exists(two.theirs / "hamis.txt") && !halves(two.theirs), "a hibás tartalom nevet kapott");
  // half a record, no JSON, nothing at all
  two.p->dataToKeeper(Bytes{1, 0, 0});
  two.p->dataToKeeper(Bytes(kRecHead, 0xFF));
  two.p->talkToKeeper(Json(5));
  two.p->talkToKeeper(Json::object().set("x", -1).set("do", "put"));
  two.p->talkToKeeper(Json::object().set("x", 1e30).set("do", "put"));
  CHECK(two.p->answer(Json::object().set("do", "list").set("place", "p").set("way", Json::array()))["end"].b(false), "utána már nem válaszol");
  // somebody else's transfer
  make(two.mine / "nagy.bin", 30000000, 9);
  two.p->cutAfter[1] = two.p->data[1] + 20000000;
  const std::string id = two.p->put({two.mine / "nagy.bin"});
  two.p->wait(id, {"waiting"});
  two.p->device = "eszkoz-2";
  two.p->connect();
  Json t = two.p->wait(id, {"done", "failed", "paused"});
  CHECK(t["state"].str("") == "paused" && t["why"].str("") == "other" && halves(two.theirs) == 1, "más eszköz folytatta: " + stateOf(t));
  two.p->talkToKeeper(Json::object().set("q", ++q).set("do", "forget").set("id", id));
  CHECK(said("q", q)["end"].b(false) && halves(two.theirs) == 1, "más eszköz eldobta");
  two.p->device = "eszkoz-1";
  two.p->connect();
  two.p->ask(Json::object().set("do", "go").set("id", id));
  two.p->until([&] { return two.p->transfer(id)["state"].str("") != "paused"; });
  t = two.p->wait(id, {"done", "failed", "paused"});
  CHECK(t["state"].str("") == "done" && shaOf(two.theirs / "nagy.bin") == shaOf(two.mine / "nagy.bin"), "a sajátja folytatta: " + stateOf(t));
}

/** A place where files may only come: its folders can be seen, no file of it. */
void oneWay() {
  Two two;
  make(two.theirs / "sajat.txt", 10);
  fs::create_directories(two.theirs / "mappa");
  two.allow(false, true);
  Json a = two.p->answer(Json::object().set("do", "list").set("place", "p").set("way", Json::array()));
  CHECK(a["end"].b(false) && a["rows"].size() == 1 && a["rows"].items()[0].items()[0].str() == "mappa", "csak befelé: " + a.dump());
  CHECK(two.p->answer(Json::object().set("do", "find").set("place", "p").set("way", Json::array()).set("text", "sajat"))["no"].str("") == "denied", "csak befelé, de keresni lehetett");
  CHECK(two.p->get({"sajat.txt"}, two.mine) == "nem: denied", "csak befelé, de kiadott egy fájlt");
  two.allow(true, false);
  make(two.mine / "a.txt", 10);
  CHECK(two.p->put({two.mine / "a.txt"}) == "nem: denied", "csak kifelé, de elfogadott egy fájlt");
  CHECK(two.p->answer(Json::object().set("do", "folder").set("place", "p").set("way", Json::array()).set("name", "új"))["no"].str("") == "denied" && !fs::exists(two.theirs / wide("új")), "csak kifelé, de mappát készített");
}

/* ------------------------------------------------ the disk */

void fullAndSlow() {
  Two two;
  make(two.mine / "nagy.bin", 40000000, 2);
  make(two.mine / "kicsi.bin", 1000, 3);
  // too little from the beginning: said before anything goes
  std::atomic<uint64_t> room{30000000};
  two.p->setups[1].freeBytes = [&](const disk::Dir&) { return std::optional<uint64_t>(room.load()); };
  two.p->makeKeeper();
  two.allow();
  two.p->connect();
  std::string id = two.p->put({two.mine / "nagy.bin"});
  Json t = two.p->wait(id, {"asking", "done", "failed", "paused"});
  const auto asked = two.p->events(0, "ask");
  CHECK(t["state"].str("") == "asking" && !asked.empty() && asked.back()["short"].b(false) && asked.back()["need"].str("") == "40000000" && asked.back()["free"].str("") == "30000000", "kevés hely: " + stateOf(t));
  CHECK(all(two.theirs).empty(), "a kevés hely ellenére írt");
  two.p->ask(Json::object().set("do", "choose").set("id", id)); // (still none: asked again)
  CHECK(two.p->until([&] { return two.p->events(0, "ask").size() == 2; }), "hely nélkül is elindult");
  room = uint64_t(1) << 40;
  two.p->ask(Json::object().set("do", "choose").set("id", id));
  t = two.p->wait(id, {"done", "failed", "paused"});
  CHECK(t["state"].str("") == "done", "van már hely: " + stateOf(t));
  fs::remove(two.theirs / "nagy.bin");
  // the disk fills while it goes (another program's): what is there stays, it goes on when there is room
  two.p->setups[1].writing = [&](size_t n) { std::this_thread::sleep_for(std::chrono::microseconds(n / 100)); };
  two.p->makeKeeper();
  two.allow();
  two.p->connect();
  two.p->cutAfter[1] = two.p->data[1] + 25000000;
  id = two.p->put({two.mine / "nagy.bin", two.mine / "kicsi.bin"});
  t = two.p->wait(id, {"waiting", "done", "failed"});
  room = 1000000;
  two.p->connect();
  t = two.p->wait(id, {"paused", "done", "failed"});
  CHECK(t["state"].str("") == "paused" && t["why"].str("") == "full" && std::stoull(t["safe"].str("0")) > 0, "betelt a lemez: " + stateOf(t));
  CHECK(!fs::exists(two.theirs / "nagy.bin") && halves(two.theirs) == 1, "a betelt lemezen");
  room = uint64_t(1) << 40;
  two.p->ask(Json::object().set("do", "go").set("id", id));
  t = two.p->wait(id, {"done", "failed"});
  CHECK(t["state"].str("") == "done" && all(two.mine) == all(two.theirs), "lett hely: " + stateOf(t));
  CHECK(two.p->mostWaiting <= Pair::kWindow, "lassú lemeznél a memóriában gyűlt: " + std::to_string(two.p->mostWaiting));
}

/* ------------------------------------------------ many at once */

void parallel() {
  Two two;
  const fs::path to = two.temp.at / "ide";
  fs::create_directories(to);
  std::vector<std::string> ids;
  for (int i = 0; i < 5; i++) {
    const std::string n = std::to_string(i);
    make(two.mine / ("oda " + n), i == 0 ? 120000000 : 3000000 + i, uint32_t(i));
    make(two.theirs / ("vissza " + n), i == 0 ? 120000000 : 3000000 + i, uint32_t(100 + i));
  }
  for (Setup& s : two.p->setups) s.writing = [](size_t n) { std::this_thread::sleep_for(std::chrono::microseconds(n / 100)); };
  two.p->makeAsker();
  two.p->makeKeeper();
  two.allow();
  two.p->connect();
  const double from = nowMs();
  for (int i = 0; i < 5; i++) {
    ids.push_back(two.p->put({two.mine / ("oda " + std::to_string(i))}));
    ids.push_back(two.p->get({"vissza " + std::to_string(i)}, to));
  }
  double small = 0;
  for (size_t i = 2; i < ids.size(); i++) {
    const Json t = two.p->wait(ids[i], {"done", "failed", "paused", "asking"});
    CHECK(t["state"].str("") == "done", "egyszerre: " + stateOf(t));
    small = nowMs() - from;
  }
  const bool bigGoes = two.p->transfer(ids[0])["state"].str("") != "done" || two.p->transfer(ids[1])["state"].str("") != "done";
  for (size_t i = 0; i < 2; i++) CHECK(two.p->wait(ids[i], {"done", "failed", "paused"})["state"].str("") == "done", "a két nagy");
  const double both = nowMs() - from;
  CHECK(bigGoes, "a kicsik megvárták a nagyokat");
  for (int i = 0; i < 5; i++) {
    const std::string n = std::to_string(i);
    CHECK(shaOf(two.theirs / ("oda " + n)) == shaOf(two.mine / ("oda " + n)) && shaOf(to / ("vissza " + n)) == shaOf(two.theirs / ("vissza " + n)), "egyszerre, tartalom " + n);
  }
  std::printf("egyszerre 5 oda és 5 vissza (2×132 MB): a kicsik %.1f s, mind %.1f s\n", small / 1000, both / 1000);
}

void small(int count) {
  Two two;
  fs::create_directories(two.mine / "sok");
  for (int i = 0; i < count; i++) {
    const fs::path in = two.mine / "sok" / ("mappa " + std::to_string(i % 100));
    if (i < 100) fs::create_directories(in);
    std::ofstream(in / wide("fájl " + std::to_string(i) + ".txt")) << "a(z) " << i << ". kis fájl tartalma";
  }
  for (const bool put : {true, false}) {
    const double from = nowMs();
    const std::string id = put ? two.p->put({two.mine / "sok"}) : two.p->get({"sok"}, two.temp.at / "ide");
    if (!put) break;
    const Json t = two.p->wait(id, {"done", "failed", "paused", "asking"}, 300000);
    CHECK(t["state"].str("") == "done" && t["done"].num() == count, "sok kis fájl: " + stateOf(t));
    std::printf("%d kis fájl: %.1f s\n", count, (nowMs() - from) / 1000);
  }
  CHECK(all(two.mine) == all(two.theirs), "a sok kis fájl közül más ért át");
}

/** What is over, or waits for the other computer, holds no folder: on Windows nobody could rename or remove it as long as the
 *  transfer is in the list. */
void letGo() {
  Two two;
  const fs::path to = two.temp.at / "ide";
  for (const fs::path& p : {two.mine / "m" / wide("belül"), two.theirs / "onnan" / wide("belül"), to}) fs::create_directories(p);
  make(two.mine / "m" / wide("belül") / "a.bin", 9000000, 1), make(two.mine / "m" / "b.txt", 10, 2);
  make(two.theirs / "onnan" / wide("belül") / "a.bin", 9000000, 3), make(two.theirs / "onnan" / "b.txt", 10, 4);
  two.p->settle();
  const size_t before = openNow();
  auto free = [&](const fs::path& p, size_t notes, const std::string& what) {
    const fs::path other = p.parent_path() / "mashogy";
    std::error_code e;
    CHECK(two.p->until([&] { return openNow() == (before ? before + notes : 0) && (fs::rename(p, other, e), !e); }, 5000),
          what + ": nyitva maradt (" + std::to_string(openNow()) + ", előtte " + std::to_string(before) + ") " + e.message());
    fs::rename(other, p, e);
  };
  Json t = two.p->wait(two.p->put({two.mine / "m"}), {"done", "failed", "paused", "asking"});
  CHECK(t["state"].str("") == "done", "oda: " + stateOf(t));
  free(two.mine / "m", 0, "ahonnan ment");
  free(two.theirs / "m", 0, "ahová ment");
  t = two.p->wait(two.p->get({"onnan"}, to), {"done", "failed", "paused", "asking"});
  CHECK(t["state"].str("") == "done", "vissza: " + stateOf(t));
  free(two.theirs / "onnan", 0, "ahonnan jött");
  free(to / "onnan", 0, "ahová jött");
  for (const bool put : {true, false}) { // (its notes stay open here: no other window of the app may take it)
    anew(two, put ? two.theirs / "m" : to);
    if (put) fs::remove(two.theirs / "m");
    two.p->cutAfter[put ? 1 : 0] = two.p->data[put ? 1 : 0] + 4000000;
    const std::string id = put ? two.p->put({two.mine / "m"}) : two.p->get({"onnan"}, to);
    t = two.p->wait(id, {"waiting", "done", "failed"});
    CHECK(t["state"].str("") == "waiting", "megszakadt: " + stateOf(t));
    free(put ? two.mine / "m" : two.theirs / "onnan", 1, std::string(put ? "oda" : "vissza") + ", megszakítva, a forrás");
    free(put ? two.theirs / "m" : to / "onnan", 1, std::string(put ? "oda" : "vissza") + ", megszakítva, a cél");
    two.p->connect();
    t = two.p->wait(id, {"done", "failed", "paused", "asking"});
    CHECK(t["state"].str("") == "done" && (put ? all(two.mine / "m") == all(two.theirs / "m") : all(to / "onnan") == all(two.theirs / "onnan")), "… és folytatva: " + stateOf(t));
  }
}

/* ------------------------------------------------ given up, forgotten */

void givenUp() {
  Two two;
  make(two.mine / "nagy.bin", 48000000, 5); // (more is left than may be on its way: a cancelled one must not be finished by that)
  make(two.mine / "elso.txt", 100, 5);
  make(two.theirs / "onnan.bin", 48000000, 6);
  const fs::path to = two.temp.at / "ide";
  fs::create_directories(to);
  two.p->setups[1].writing = [](size_t n) { std::this_thread::sleep_for(std::chrono::microseconds(n / 25)); };
  two.p->makeKeeper();
  two.allow();
  two.p->connect();
  for (int how = 0; how < 3; how++) { // while it goes; while there is no connection; one that comes from there
    const bool put = how < 2;
    fs::remove(two.theirs / "elso.txt");
    two.p->cutAfter[put ? 1 : 0] = two.p->data[put ? 1 : 0] + 10000000;
    const std::string id = put ? two.p->put({two.mine / "elso.txt", two.mine / "nagy.bin"}) : two.p->get({"onnan.bin"}, to);
    Json t = two.p->wait(id, {"waiting", "done", "failed"});
    CHECK(halves(put ? two.theirs : to) == 1, "nincs félkész, amit eldobhatna");
    if (how != 1) two.p->connect();
    if (how == 0) two.p->until([&] { return two.p->transfer(id)["state"].str("") == "moving"; });
    two.p->ask(Json::object().set("do", "cancel").set("id", id));
    if (how == 1) two.p->connect();
    t = two.p->wait(id, {"cancelled", "done", "failed"});
    CHECK(t["state"].str("") == "cancelled", "megszakítva: " + stateOf(t));
    CHECK(two.p->until([&] { return !halves(two.theirs) && !halves(to) && fs::is_empty(two.notes1); }), "a megszakított félkész fájlja ott maradt (" + std::to_string(how) + ")");
    if (put) CHECK(fs::exists(two.theirs / "elso.txt"), "ami kész volt, azt is elvitte");
    CHECK(!fs::exists(two.theirs / "nagy.bin") && !fs::exists(to / "onnan.bin"), "a megszakított mégis kész lett (" + std::to_string(how) + ")");
    CHECK(fs::exists(two.mine / "nagy.bin") && fs::exists(two.theirs / "onnan.bin"), "a forráshoz nyúlt (" + std::to_string(how) + ")");
  }
  // nobody comes back for it: after so many days the keeper removes it by itself
  two.p->connect();
  two.p->cutAfter[1] = two.p->data[1] + 10000000;
  two.p->wait(two.p->put({two.mine / "nagy.bin"}), {"waiting"});
  two.p->settle(); // (it has heard of the end, too)
  CHECK(halves(two.theirs) == 1 && !fs::is_empty(two.notes1), "előkészítés");
  for (const auto& e : fs::directory_iterator(two.notes1)) fs::last_write_time(e.path(), fs::file_time_type::clock::now() - std::chrono::hours(24 * 15));
  two.p->setups[1].cleanAfterMs = 100;
  two.p->makeKeeper();
  CHECK(two.p->until([&] { return !halves(two.theirs) && fs::is_empty(two.notes1); }, 10000), "a két hétnél régebbi félkész ott maradt");
}

/** What cannot be read is told, the rest goes; then only that is tried again. */
void someFail() {
#ifndef _WIN32
  Two two;
  fs::create_directories(two.mine / "m");
  for (const char* n : {"a.txt", "b.txt", "c.txt"}) make(two.mine / "m" / n, 5000, uint32_t(n[0]));
  fs::permissions(two.mine / "m" / "b.txt", fs::perms::none);
  const std::string id = two.p->put({two.mine / "m"});
  Json t = two.p->wait(id, {"done", "failed", "paused"});
  CHECK(t["state"].str("") == "failed" && t["why"].str("") == "some" && t["bad"].num() == 1 && t["done"].num() == 2, "egy olvashatatlan: " + stateOf(t));
  two.p->ask(Json::object().set("do", "details").set("id", id));
  const auto d = two.p->events(0, "details");
  CHECK(!d.empty() && d.back()["bad"].size() == 1 && d.back()["bad"].items()[0].items()[0].str("") == "m/b.txt" && d.back()["bad"].items()[0].items()[1].str("") == "denied", "a hiba részletei");
  fs::permissions(two.mine / "m" / "b.txt", fs::perms::owner_read | fs::perms::owner_write);
  const uint64_t before = two.p->data[1];
  two.p->makeAsker(); // (also after a new start)
  two.p->connect();
  two.p->until([&] { return !two.p->events(0, "there").empty() && two.p->transfer(id)["state"].str("") == "failed"; });
  two.p->ask(Json::object().set("do", "retry").set("id", id));
  two.p->until([&] { return two.p->transfer(id)["state"].str("") != "failed"; });
  t = two.p->wait(id, {"done", "failed", "paused"});
  CHECK(t["state"].str("") == "done" && t["done"].num() == 3 && all(two.mine) == all(two.theirs), "csak a hibás újra: " + stateOf(t));
  CHECK(two.p->data[1] - before < 6000, "a jók is újra mentek");
#endif
}

void questions() {
  Two two;
  fs::create_directories(two.theirs / wide("Képek") / "2026");
  make(two.theirs / wide("Képek") / "2026" / wide("Éves jelentés.pdf"), 10);
  make(two.theirs / ".rejtett", 1);
  make(two.theirs / "a.txt", 11);
  auto list = [](const Json& a) {
    std::string s;
    std::vector<std::string> names;
    for (const Json& r : a["rows"].items()) names.push_back(r.items()[0].str("") + ":" + r.items()[1].str("") + ":" + r.items()[2].str(""));
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) s += (s.empty() ? "" : ", ") + n;
    return s;
  };
  Json a = two.p->answer(Json::object().set("do", "list").set("place", "p").set("way", Json::array()));
  CHECK(list(a) == "Képek:d:0, a.txt:f:11" && a["path"].str("") == narrow(two.theirs) && a.has("free"), "a mappa: " + list(a));
  a = two.p->answer(Json::object().set("do", "list").set("place", "p").set("way", Json::array()).set("hidden", true));
  CHECK(list(a) == ".rejtett:f:1, Képek:d:0, a.txt:f:11", "a rejtettekkel: " + list(a));
  a = two.p->answer(Json::object().set("do", "find").set("place", "p").set("way", Json::array()).set("text", "JELENTES"));
  CHECK(a["rows"].size() == 1 && a["rows"].items()[0].items()[5].dump() == "[\"Képek\",\"2026\"]", "keresés ékezet nélkül: " + a.dump());
  a = two.p->answer(Json::object().set("do", "folder").set("place", "p").set("way", wayOf({"Képek"})).set("name", "új"));
  CHECK(a["end"].b(false) && fs::is_directory(two.theirs / wide("Képek") / wide("új")), "új mappa ott");
  CHECK(two.p->answer(Json::object().set("do", "folder").set("place", "p").set("way", wayOf({"Képek"})).set("name", "új"))["no"].str("") == "exists", "ami már van");
  CHECK(two.p->answer(Json::object().set("do", "list").set("place", "p").set("way", wayOf({"nincs"})))["no"].str("") == "missing", "nem létező mappa");
  // the same here
  make(two.mine / "itt.txt", 5);
  a = two.p->answer(Json::object().set("do", "list").set("here", narrow(two.mine)));
  CHECK(list(a) == "itt.txt:f:5", "a saját mappa: " + list(a));
  a = two.p->answer(Json::object().set("do", "find").set("here", narrow(two.temp.at)).set("text", "jelentes"));
  CHECK(a["rows"].size() == 1, "keresés itt: " + a.dump());
  a = two.p->answer(Json::object().set("do", "list").set("here", ""));
  bool drives = a["rows"].size() > 0;
  for (const Json& r : a["rows"].items()) drives &= r.items()[1].str("") == "v" && r.items().size() == 6 && !r.items()[5].str("").empty();
  CHECK(drives && a["end"].b(false) && a["path"].str("?").empty(), "ennek a gépnek a meghajtói: " + a.dump());
  // a window that is opened later hears of everything once more
  const size_t before = two.p->events(0, "there").size(), lists = two.p->events(0, "transfers").size(), hosts = two.p->events(1, "host").size();
  two.p->ends[0]->ask(Json::object().set("do", "state"));
  two.p->ends[1]->ask(Json::object().set("do", "state"));
  CHECK(two.p->until([&] { return two.p->events(0, "there").size() == before + 1 && two.p->events(0, "transfers").size() > lists && two.p->events(1, "host").size() > hosts; }, 5000), "az állapot kérésre újra");
  const auto there = two.p->events(0, "there");
  CHECK(!there.empty() && there.back()["os"].str("") == "windows" && there.back()["places"].size() == 1 && there.back()["places"].items()[0]["free"].isString(), "a másik gép bemutatkozása");
}

/* ------------------------------------------------ more than one computer at once */

/** A connection between two of them without anything lost, a window's worth on its way. */
class Straight {
 public:
  Straight(Exchange& asker, const std::string& host, Exchange& keeper, const std::string& device) {
    std::lock_guard<std::mutex> lock(m_); // (nothing goes before both numbers are known)
    end_[1] = {&keeper, 0}, end_[0] = {&asker, 0};
    end_[1].channel = keeper.open(port(1), true, device, "Telefon", true);
    end_[0].channel = asker.open(port(0), false, host);
  }
  ~Straight() {
    for (End& e : end_) e.app->close(e.channel);
  }

 private:
  struct End {
    Exchange* app = nullptr;
    int channel = 0;
    uint64_t written = 0, waiting = 0, below = 0; // (what this one wrote; of it, what the other end has not released)
  };
  Wire::Out port(int side) {
    Wire::Out o;
    o.write = [this, side](int, Bulk::Stream s, Bytes r) {
      std::lock_guard<std::mutex> lock(m_);
      end_[side].written += r.size() + 4;
      if (s == Bulk::Data) end_[side].waiting += r.size();
      end_[1 - side].app->record(end_[1 - side].channel, s, std::move(r));
    };
    o.askRoom = [this, side](int, size_t below) {
      std::lock_guard<std::mutex> lock(m_);
      end_[side].below = below;
      room(end_[side]);
    };
    o.release = [this, side](int, size_t n) {
      std::lock_guard<std::mutex> lock(m_);
      end_[1 - side].waiting -= n;
      room(end_[1 - side]);
    };
    return o;
  }
  void room(End& e) {
    if (!e.below || e.waiting > Pair::kWindow) return;
    e.below = 0;
    e.app->room(e.channel, e.written);
  }
  std::mutex m_;
  End end_[2];
};

/** One app here, two computers there – with a place of the same number, and files of the same names in it. */
void twoComputers() {
  Temp temp;
  struct Computer {
    fs::path files;
    std::unique_ptr<Exchange> app;
    std::unique_ptr<Straight> way;
  } there[2];
  std::mutex m;
  std::vector<Json> events;
  Setup mine;
  mine.notes = narrow(temp.at / "itt"), mine.os = "mac", mine.name = "Az enyém";
  std::atomic<int> slow[2] = {}; // (each one's disk: ms a record)
  for (int i : {0, 1}) {
    there[i].files = temp.at / ("gep" + std::to_string(i));
    fs::create_directories(there[i].files);
    Setup s;
    s.notes = narrow(temp.at / ("jegyzet" + std::to_string(i))), s.os = "windows", s.name = i ? "Játékgép" : "Irodai gép";
    s.writing = [&slow, i](size_t) { std::this_thread::sleep_for(std::chrono::milliseconds(slow[i].load())); };
    there[i].app.reset(new Exchange(s, [](const Json&) {}));
    there[i].app->policy(Json::object().set("files", true).set("places", Json::array().push(Json::object().set("id", "p").set("name", i ? "Játékok" : "Iratok").set("path", narrow(there[i].files)).set("read", true).set("write", true))));
  }
  std::unique_ptr<Exchange> app(new Exchange(mine, [&](const Json& e) {
    std::lock_guard<std::mutex> lock(m);
    events.push_back(e);
  }));
  auto find = [&](const char* what, const std::function<bool(const Json&)>& is) {
    std::lock_guard<std::mutex> lock(m);
    for (auto e = events.rbegin(); e != events.rend(); ++e)
      if ((*e)["what"].str() == what && is(*e)) return *e;
    return Json();
  };
  auto until = [](const std::function<bool()>& yes, double ms = 20000) {
    for (const double end = nowMs() + ms; !yes(); std::this_thread::sleep_for(std::chrono::milliseconds(3)))
      if (nowMs() > end) return false;
    return true;
  };
  double asks = 0;
  auto ask = [&](Json r, const std::vector<const char*>& answers) {
    const double n = ++asks;
    app->ask(r.set("ask", n));
    Json a;
    until([&] {
      for (const char* what : answers) {
        a = find(what, [&](const Json& e) { return e["ask"].num() == n && (std::strcmp(what, "answer") || e.has("end") || e.has("no")); });
        if (!a.isNull()) return true;
      }
      return false;
    });
    return a;
  };
  auto at = [&](const std::string& id) {
    const Json list = find("transfers", [](const Json&) { return true; });
    for (const Json& t : list["list"].items())
      if (t["id"].str("") == id) return t;
    return Json();
  };
  auto ends = [&](const std::string& id, const char* state) { return until([&] { return at(id)["state"].str("") == state; }, 60000); };
  auto connect = [&](int i) { there[i].way.reset(new Straight(*app, "gep-" + std::to_string(i), *there[i].app, "eszkoz-1")); };
  auto knows = [&](int i, bool yes) { return until([&] { return find("there", [&](const Json& e) { return e["host"].str("") == "gep-" + std::to_string(i); })["files"].b(false) == yes; }); };
  connect(0), connect(1);
  CHECK(knows(0, true) && knows(1, true), "mindkét gép bemutatkozott");

  // the same name on both: each gets its own
  make(temp.at / "itt.bin", 9000001, 7);
  make(there[0].files / wide("jelentés.txt"), 1000, 1), make(there[1].files / wide("jelentés.txt"), 2000, 2);
  Json l = ask(Json::object().set("do", "list").set("place", "p").set("way", Json::array()), {"answer"});
  CHECK(l["no"].str("") == "offline", "melyik gép? – ha kettő van, meg kell mondani: " + l.dump());
  for (int i : {0, 1}) {
    const std::string host = "gep-" + std::to_string(i);
    l = ask(Json::object().set("do", "list").set("host", host).set("place", "p").set("way", Json::array()), {"answer"});
    l = find("answer", [&](const Json& e) { return e["ask"].num() == asks && e["rows"].size(); });
    CHECK(l["rows"].size() == 1 && l["rows"].items()[0].items()[2].str("") == (i ? "2000" : "1000"), host + " mappája: " + l.dump());
    fs::create_directories(temp.at / ("onnan" + std::to_string(i)));
  }
  slow[0] = 40, slow[1] = 4; // (the first one is far from done when it leaves, however busy this computer is)
  std::string ids[2][2];
  const fs::path source[2] = {temp.at / "egy" / wide("közös.bin"), temp.at / wide("kettő") / wide("közös.bin")};
  for (int i : {0, 1}) {
    fs::create_directories(source[i].parent_path());
    make(source[i], 30000000 + uint64_t(i), 11 + uint32_t(i));
    const std::string host = "gep-" + std::to_string(i);
    ids[i][0] = ask(Json::object().set("do", "put").set("host", host).set("from", Json::array().push(narrow(source[i]))).set("place", "p").set("way", Json::array()), {"made", "refused"})["id"].str("");
    ids[i][1] = ask(Json::object().set("do", "get").set("host", host).set("names", wayOf({"jelentés.txt"})).set("place", "p").set("way", Json::array()).set("to", narrow(temp.at / ("onnan" + std::to_string(i)))), {"made", "refused"})["id"].str("");
  }
  // one of them leaves in the middle: the other one's goes on
  CHECK(until([&] { return number(at(ids[0][0])["safe"]).value_or(0) > 4000000 && number(at(ids[1][0])["safe"]).value_or(0) > 4000000; }), "mindkettő halad");
  there[0].way.reset();
  CHECK(ends(ids[0][0], "waiting") && at(ids[0][0])["why"].str("") == "offline" && at(ids[1][0])["why"].str("") != "offline", "csak az egyik szakadt meg: " + stateOf(at(ids[0][0])) + ", " + stateOf(at(ids[1][0])));
  slow[0] = slow[1] = 0;
  CHECK(ends(ids[1][0], "done"), "a másik közben kész: " + stateOf(at(ids[1][0])));
  CHECK(!fs::exists(there[0].files / wide("közös.bin")), "az elsőn még nem látszik");
  connect(0);
  CHECK(ends(ids[0][0], "done") && ends(ids[0][1], "done") && ends(ids[1][1], "done"), "az első is, miután visszajött: " + stateOf(at(ids[0][0])));
  for (int i : {0, 1}) {
    CHECK(shaOf(there[i].files / wide("közös.bin")) == shaOf(source[i]), "mindegyik gép a sajátját kapta");
    CHECK(shaOf(temp.at / ("onnan" + std::to_string(i)) / wide("jelentés.txt")) == shaOf(there[i].files / wide("jelentés.txt")), "… és mindegyikről a sajátja jött");
    CHECK(at(ids[i][0])["placeName"].str("") == (i ? "Játékok" : "Iratok") && at(ids[i][0])["hostName"].str("") == (i ? "Játékgép" : "Irodai gép"), "a neve is a saját gépé");
  }
  // one's owner takes it back: the other one's word stands
  there[1].app->policy(Json::object().set("files", false).set("places", Json::array()));
  CHECK(knows(1, false), "a második gépen kikapcsolták");
  CHECK(ask(Json::object().set("do", "put").set("host", "gep-1").set("from", Json::array().push(narrow(temp.at / "itt.bin"))).set("place", "p").set("way", Json::array()), {"made", "refused"})["no"].str("") == "off", "oda már nem");
  const std::string id = ask(Json::object().set("do", "put").set("host", "gep-0").set("from", Json::array().push(narrow(temp.at / "itt.bin"))).set("place", "p").set("way", Json::array()), {"made", "refused"})["id"].str("");
  CHECK(ends(id, "done") && shaOf(there[0].files / "itt.bin") == shaOf(temp.at / "itt.bin") && !fs::exists(there[1].files / "itt.bin"), "a másikra igen");
  // the same computer in a second connection (the app's window opened anew before the old one was gone)
  auto old = std::move(there[0].way);
  connect(0);
  make(temp.at / wide("még.bin"), 3000000, 9);
  const std::string more = ask(Json::object().set("do", "put").set("host", "gep-0").set("from", Json::array().push(narrow(temp.at / wide("még.bin")))).set("place", "p").set("way", Json::array()), {"made", "refused"})["id"].str("");
  old.reset();
  CHECK(ends(more, "done") && shaOf(there[0].files / wide("még.bin")) == shaOf(temp.at / wide("még.bin")), "a kapcsolat cseréje közben is egyszer, épen: " + stateOf(at(more)));
  // nothing said or told about a computer that is not there
  CHECK(ask(Json::object().set("do", "list").set("host", "gep-9").set("place", "p").set("way", Json::array()), {"answer"})["no"].str("") == "offline", "nem létező gép");
  for (Computer& c : there) c.way.reset();
}

/* ------------------------------------------------ files beyond 4 GiB */

/** A file of that size that takes little room: contents at its beginning, in the middle, around 4 GiB and at its end, holes
 *  between them. (What is made of it at the other end is written whole.) */
void makeWithHoles(const fs::path& p, uint64_t size) {
  { std::ofstream(p, std::ios::binary); }
  fs::resize_file(p, size);
  std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
  std::vector<uint32_t> b(4 * 1024 * 1024);
  const uint64_t some = b.size() * 4, four = uint64_t(4) << 30;
  for (const uint64_t at : {uint64_t(0), size / 2, four > some ? four - some / 2 : 0, size - some}) {
    if (at + some > size) continue;
    for (size_t i = 0; i < b.size(); i++) b[i] = uint32_t((at / 4 + i) * 2654435761u) ^ uint32_t(at >> 20);
    f.seekp(std::streamoff(at));
    f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(some));
  }
}

int big(const fs::path& in) {
  const uint64_t gib = uint64_t(1) << 30;
  for (const uint64_t size : {4 * gib, 4 * gib + 1, 5 * gib, 20 * gib}) {
    if (fs::space(in).available < size + 5 * gib) { // (so much is left free in any case: it may be the disk the system is on)
      std::printf("nem futott, kevés a hely: %.0f GiB kellene, %.1f GiB szabad\n", double(size) / double(gib) + 5, double(fs::space(in).available) / double(gib));
      continue;
    }
    Two two(in);
    makeWithHoles(two.mine / "nagy.bin", size);
    const std::string sha = shaOf(two.mine / "nagy.bin");
    two.p->cutAfter[1] = size - 100000000; // (cut near its end: beyond 4 GiB where there is one)
    const double from = nowMs();
    const std::string id = two.p->put({two.mine / "nagy.bin"});
    Json t = two.p->wait(id, {"waiting", "done", "failed", "paused"}, 300000);
    const double cut = nowMs();
    CHECK(t["state"].str("") == "waiting", "megszakítva: " + stateOf(t));
    two.p->connect();
    t = two.p->wait(id, {"done", "failed", "paused"}, 300000);
    CHECK(t["state"].str("") == "done" && fs::file_size(two.theirs / "nagy.bin") == size && shaOf(two.theirs / "nagy.bin") == sha, "nagy fájl: " + stateOf(t));
    std::printf("%llu bájt: %.1f s a megszakításig, %.1f s a folytatás (az eleje újra ellenőrizve)", (unsigned long long)size, (cut - from) / 1000, (nowMs() - cut) / 1000);
#ifndef _WIN32
    rusage used;
    getrusage(RUSAGE_SELF, &used);
#ifdef __APPLE__
    used.ru_maxrss /= 1024;
#endif
    std::printf(", legfeljebb %.0f MB memória a két oldalon együtt", double(used.ru_maxrss) / 1024);
#endif
    std::printf("\n");
    std::fflush(stdout);
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && !std::strcmp(argv[1], "big")) {
    big(fs::u8path(argv[2]));
  } else {
    const std::pair<const char*, std::function<void()>> parts[] = {{"sizes", sizes}, {"trees", trees}, {"conflicts", conflicts}, {"breaks", breaks}, {"restarts", restarts}, {"windows", moreWindows}, {"changed", changedSource}, {"rights", rights},
                                                                   {"hostile", hostile}, {"oneway", oneWay}, {"full", fullAndSlow}, {"parallel", parallel}, {"small", [] { small(2000); }}, {"let-go", letGo}, {"given-up", givenUp},
                                                                   {"some", someFail}, {"questions", questions}, {"computers", twoComputers}, {"many", [] { small(10000); }}};
    for (const auto& part : parts) {
      if (argc > 1 && std::strcmp(argv[1], part.first)) continue;
      if (argc < 2 && !std::strcmp(part.first, "many")) continue;
      const double from = nowMs();
      part.second();
      std::printf("%-10s %.1f s\n", part.first, (nowMs() - from) / 1000);
      std::fflush(stdout);
    }
  }
  std::printf("%d ellenőrzés, %d hiba\n", checks, failures);
  return failures ? 1 : 0;
}
