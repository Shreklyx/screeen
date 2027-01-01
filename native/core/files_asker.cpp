// (see files.h) The computer that controls: what goes where, how each transfer stands, and the notes it goes on from.
#include <algorithm>
#include <cmath>

#include "clock.h"
#include "crypto.h"
#include "files.h"
#include "names.h"

namespace ss::files {

namespace {
constexpr double kTurnMs = 6, kTellMs = 250, kPaceMs = 10000;
constexpr size_t kAtOnce = 3;       // transfers each way; the others wait for their turn
constexpr size_t kMostAsked = 500;  // conflicts told one by one (the rest: their number)
constexpr size_t kMostOver = 100;   // … of those that are over, remembered
constexpr int kTries = 2;           // a file that changed while it was read is read again
const char kRuns[] = ".open", kOver[] = ".over";

Json of(const char* what) { return Json::object().set("type", "files").set("what", what); }
}  // namespace

const char* Asker::word(State s) {
  static const char* words[] = {"queue", "listing", "looking", "asking", "preparing", "moving", "ending", "waiting", "paused", "done", "failed", "cancelled"};
  return words[int(s)];
}

struct Asker::Transfer {
  enum Mark : uint8_t { Open, Here, Bad, Skip };
  std::string id, host, hostName;
  bool put = false; // to the other computer
  std::string place, placeName;
  Way way;
  std::string there, here;            // the folder there, as the keeper calls it; the one here (when files come)
  std::vector<std::string> what;      // what was chosen: whole paths here, or names in the folder there
  std::map<size_t, std::string> tops; // … the folder here that each of the list's first things is in
  Tree tree;
  size_t namesBytes = 0;
  std::vector<Walk::Left> left;
  size_t leftMore = 0;
  bool listed = false, begun = false;
  std::map<size_t, Choice> one; // what was decided, about all that was asked
  std::vector<uint8_t> mark;
  std::map<size_t, std::string> bad;
  std::optional<std::pair<size_t, uint64_t>> part;               // so much of this one is safe where it goes
  std::map<size_t, std::pair<std::string, std::string>> placing; // (from the notes: it was just getting its name)
  size_t files = 0, done = 0, skipped = 0, badBefore = 0;
  uint64_t bytes = 0, doneBytes = 0;
  State state = State::Queue;
  std::string why;
  double at = 0, ended = 0;
  bool whole = true; // (all of it is known; one that was over at the app's start: only what is shown)
  Json shown;        // … that
  std::unique_ptr<Notes> notes;
  // of this connection
  Wire* wire = nullptr;
  uint32_t x = 0;
  std::unique_ptr<Walk> walk;
  std::unique_ptr<Sending> sending;
  std::unique_ptr<Taking> taking;
  disk::Dir hereDir;
  std::vector<Taking::There> found, question;
  bool tooFull = false;
  uint64_t need = 0;            // (of the question: what is to come,
  std::optional<uint64_t> room; //  and what is free there)
  std::map<size_t, std::string> shas, sent; // of what went over; of all that was read here
  std::map<size_t, int> tries;
  struct Result {
    size_t i;
    std::string sha, name, why;
    bool again;
  };
  std::deque<Result> results;
  std::deque<std::pair<double, uint64_t>> pace;

  uint64_t safe() const { return doneBytes + (part ? part->second : 0); }
  bool toCome(size_t i) const { return mark[i] == Open && !tree.items[i].folder; }
  void count() {
    files = skipped = 0, bytes = 0;
    mark.resize(tree.items.size());
    for (size_t i = 0; i < tree.items.size(); i++) {
      if (tree.items[i].folder) continue;
      files++;
      if (mark[i] == Skip) skipped++;
      else bytes += tree.items[i].size;
    }
  }
  /** Marks what is left out: by itself, or with the folder it is in. */
  void leaveOut() {
    std::vector<bool> out(tree.items.size());
    for (size_t i = 0; i < out.size(); i++) {
      auto c = one.find(i);
      out[i] = (c != one.end() && c->second.same == Same::Skip) || (tree.items[i].in >= 0 && out[size_t(tree.items[i].in)]);
      if (out[i] && toCome(i)) mark[i] = Skip;
    }
    count();
  }
  void note(const Json& line, bool now = false) {
    if (notes) notes->add(line, now);
  }
};

Asker::Asker(Loop& loop, Tell tell, Setup setup) : loop_(loop), tell_(std::move(tell)), setup_(std::move(setup)) {
  look();
  changed();
}

Asker::~Asker() {
  for (auto& t : all_)
    if (t->taking) t->taking->close();
}

/* ------------------------------------------------ the connections */

void Asker::opened(Wire& wire, const std::string& host) {
  look();
  peers_[wire.channel] = Peer{&wire, host, Json()};
  wire.talk(Json::object().set("hello", 1).set("os", setup_.os).set("name", setup_.name));
}

void Asker::closed(int channel) {
  auto it = peers_.find(channel);
  if (it == peers_.end()) return;
  const std::string host = it->second.host;
  for (auto& t : all_) {
    if (!active(t->state) || t->wire != it->second.wire) continue;
    t->wire = nullptr;
    if (t->state == State::Asking) { // (the question stays; when it is answered there may be a connection again)
      const std::vector<Taking::There> question = t->question;
      suspend(*t, State::Asking, "");
      t->question = question;
    } else {
      suspend(*t, State::Waiting, "offline");
    }
  }
  peers_.erase(it);
  tell_(of("there").set("host", host).set("files", false).set("why", "offline"));
}

Asker::Peer* Asker::peer(const std::string& host) {
  Peer* found = nullptr; // (the newest)
  for (auto& p : peers_)
    if ((host.empty() ? peers_.size() == 1 : p.second.host == host) && (!found || !p.second.hello.isNull())) found = &p.second;
  return found;
}

Asker::Transfer* Asker::find(const std::string& id) {
  for (auto& t : all_)
    if (t->id == id) return t.get();
  return nullptr;
}

Asker::Transfer* Asker::byNumber(int channel, double x) {
  for (auto& t : all_)
    if (t->x && double(t->x) == x && t->wire && t->wire->channel == channel) return t.get();
  return nullptr;
}

void Asker::said(int channel, const Json& m) {
  auto it = peers_.find(channel);
  if (it == peers_.end()) return;
  Peer& p = it->second;
  if (m.has("hello")) {
    p.hello = m;
    tellThere(p);
    std::vector<std::string> now;
    for (const auto& f : toForget_)
      if (f.second == p.host) now.push_back(f.first);
    for (const std::string& id : now) forget(id);
    return again();
  }
  if (m["q"].isNumber()) {
    if (m["q"].num() == 0) return; // (ours: nobody waits for it)
    Json a = of("answer").set("ask", m["q"]);
    for (const char* key : {"rows", "end", "no", "path", "free", "name", "more"})
      if (m.has(key)) a.set(key, m[key]);
    return tell_(a);
  }
  if (Transfer* t = byNumber(channel, m["x"].num(-1))) onTransfer(*t, m);
}

void Asker::tellThere(const Peer& p) {
  Json e = of("there").set("host", p.host);
  for (const char* key : {"files", "why", "os", "name", "places"})
    if (p.hello.has(key)) e.set(key, p.hello[key]);
  tell_(e);
}

void Asker::came(int channel, const Bytes& record) {
  Head h;
  Transfer* t = readHead(record.data(), record.size(), h) ? byNumber(channel, h.x) : nullptr;
  if (!t || !t->taking || t->state != State::Moving) return;
  if (setup_.writing) setup_.writing(record.size());
  if (!t->taking->take(h, record.data() + kRecHead, record.size() - kRecHead)) finish(*t, State::Failed, "rules");
  else settle(*t);
}

/* ------------------------------------------------ what the app asks */

void Asker::ask(const Json& r) {
  const std::string& what = r["do"].str();
  if (r.has("here") && !r.has("place")) return local(r);
  if (what == "list" || what == "find" || what == "folder" || what == "stop") {
    Peer* p = peer(r["host"].str(""));
    if (!p || p->hello.isNull()) return what == "stop" ? void() : tell_(of("answer").set("ask", r["ask"]).set("no", "offline"));
    Json m = Json::object().set("q", r["ask"]).set("do", what);
    for (const char* key : {"place", "way", "hidden", "text", "name"})
      if (r.has(key)) m.set(key, r[key]);
    return p->wire->talk(m);
  }
  if (what == "put" || what == "get") return make(r);
  if (what == "state") { // (a window that was opened later: everything that was told is told again)
    look();
    for (const auto& p : peers_)
      if (!p.second.hello.isNull()) tellThere(p.second);
    tellApp();
    for (const auto& t : all_)
      if (t->state == State::Asking) asks(*t);
    return;
  }
  Transfer* t = find(r["id"].str(""));
  if (!t) return;
  if (what == "choose") return choose(*t, r);
  if (what == "pause" && !over(t->state)) return suspend(*t, State::Paused, "user");
  if (what == "cancel" && !over(t->state)) return cancel(*t);
  if (what == "go" && t->state == State::Paused) {
    t->state = State::Queue;
    t->why.clear();
    changed();
    return again();
  }
  if (what == "retry" && t->state == State::Failed) { // only what did not come
    if (!t->whole && !loadAll(*t, kOver)) return forgetHere(*t);
    t->notes.reset();
    Notes::rename(setup_.notes, t->id + kOver, t->id + kRuns);
    t->notes = Notes::open(setup_.notes, t->id + kRuns);
    t->note(Json::object().set("again", true));
    for (const auto& b : t->bad) t->mark[b.first] = Transfer::Open;
    t->bad.clear();
    t->ended = 0;
    t->state = State::Queue;
    t->why.clear();
    changed();
    return again();
  }
  if (what == "forget" && over(t->state)) {
    Notes::remove(setup_.notes, t->id + kOver);
    return forgetHere(*t);
  }
  if (what == "details" || what == "sums") {
    Transfer full;
    full.id = t->id;
    const Transfer* f = t;
    if (!t->whole) {
      if (!loadAll(full, kOver)) return;
      f = &full;
    }
    if (what == "details") {
      Json bad = Json::array(), left = Json::array();
      for (const auto& b : f->bad)
        if (bad.size() < 1000) bad.push(Json::array().push(pathOf(f->tree.items, b.first)).push(b.second));
      for (const Walk::Left& l : f->left) left.push(Json::array().push(l.path).push(l.why));
      return tell_(of("details").set("id", t->id).set("bad", bad).set("left", left).set("leftMore", double(f->leftMore)));
    }
    // every file that arrived, by its name there, as shasum writes and checks it
    std::vector<std::string> lines;
    Notes::read(setup_.notes, t->id + (over(t->state) ? kOver : kRuns), [&](const Json& line) {
      const std::optional<uint64_t> i = line["i"].isNull() ? std::nullopt : number(line["i"]);
      if (!i || *i >= f->tree.items.size() || line["done"].str("").size() != 64) return;
      const int64_t in = f->tree.items[size_t(*i)].in;
      const std::string name = line["name"].str(f->tree.items[size_t(*i)].name);
      lines.push_back(line["done"].str() + "  " + (in < 0 ? name : pathOf(f->tree.items, size_t(in)) + "/" + name) + "\n");
    });
    std::sort(lines.begin(), lines.end(), [](const std::string& a, const std::string& b) { return a.compare(64, std::string::npos, b, 64, std::string::npos) < 0; });
    std::string in, name, all;
    for (const std::string& l : lines) all += l;
    disk::Error e = disk::Error::Name;
    if (disk::split(r["to"].str(""), in, name)) {
      const disk::Dir d = disk::Dir::open(in, e);
      const std::string part = names::partial(randomHex(16), 0);
      disk::File file = d ? d.create(part, e) : disk::File();
      if (file && (!file.write(reinterpret_cast<const uint8_t*>(all.data()), all.size(), 0) || !file.flush())) e = file.error();
      const bool made = bool(file);
      file = disk::File();
      if (e == disk::Error::None) e = d.place(part, name, true);
      if (e != disk::Error::None && made) d.removeFile(part);
    }
    tell_(of("sums").set("id", t->id).set("to", r["to"]).set("files", double(lines.size())).set("no", disk::word(e)));
  }
}

/** Out of the list. (Its notes are gone already: another window goes on with it, or it was to be so.) */
void Asker::forgetHere(Transfer& t) {
  all_.erase(std::remove_if(all_.begin(), all_.end(), [&](const auto& one) { return one.get() == &t; }), all_.end());
  changed();
}

/** The same questions about this computer's own folders (by their path): nobody else is asked. */
void Asker::local(const Json& r) {
  const std::string& what = r["do"].str();
  const int ask = int(r["ask"].num());
  auto answer = [&](Json a) { tell_(a.set("type", "files").set("what", "answer").set("ask", ask)); };
  if (what == "stop") return void(searches_.erase(ask));
  if (what == "list" && r["here"].str("").empty()) { // (the drives)
    Json rows = Json::array();
    for (const disk::Root& root : disk::roots()) rows.push(Json::array().push(root.name).push("v").push(root.free ? text(*root.free) : "").push(0).push(false).push(root.path));
    return answer(Json::object().set("rows", rows).set("end", true).set("path", ""));
  }
  disk::Error e;
  const disk::Dir d = disk::Dir::open(r["here"].str(""), e);
  if (!d) return answer(Json::object().set("no", disk::word(e)));
  if (what == "find") {
    searches_[ask].reset(new Search(d, r["text"].str(""), r["hidden"].b(false)));
    return again();
  }
  if (what == "folder") {
    bool made = false;
    const std::string name = names::fitting(r["name"].str(""), names::here());
    (void)d.makeFolder(name, e, &made);
    if (e != disk::Error::None || !made) return answer(Json::object().set("no", e == disk::Error::None ? "exists" : disk::word(e)));
    return answer(Json::object().set("end", true).set("name", name));
  }
  if (what != "list") return;
  Json rows = Json::array();
  e = d.list([&](const disk::Entry& one) {
    if ((!one.hidden || r["hidden"].b(false)) && !names::isPartial(one.name)) rows.push(rowOf(one));
    return rows.size() < 200000;
  });
  if (e != disk::Error::None) return answer(Json::object().set("no", disk::word(e)));
  Json a = Json::object().set("rows", rows).set("end", true).set("path", d.path());
  if (const auto room = d.freeBytes()) a.set("free", text(*room));
  answer(a);
}

void Asker::make(const Json& r) {
  const bool put = r["do"].str() == "put";
  std::unique_ptr<Transfer> t(new Transfer);
  t->id = randomHex(16);
  t->put = put;
  t->place = r["place"].str("");
  const Peer* to = peer(r["host"].str(""));
  if (to) {
    t->host = to->host;
    t->hostName = to->hello["name"].str("");
    for (const Json& p : to->hello["places"].items())
      if (p["id"].str("") == t->place) t->placeName = p["name"].str("");
  }
  for (const Json& name : r["way"].items()) t->way.push_back(name.str(""));
  for (const Json& one : r[put ? "from" : "names"].items()) t->what.push_back(one.str(""));
  t->here = put ? "" : r["to"].str("");
  t->at = nowMs();
  const char* no = !to ? "offline" : t->what.empty() || (!put && t->here.empty()) ? "missing" : mayNot(*t);
  if (*no) return tell_(of("refused").set("ask", r["ask"]).set("no", no));
  t->notes = Notes::open(setup_.notes, t->id + kRuns);
  t->note(Json::object()
              .set("id", t->id)
              .set("put", put)
              .set("host", t->host)
              .set("hostName", t->hostName)
              .set("place", t->place)
              .set("placeName", t->placeName)
              .set("way", wayOf(t->way))
              .set("what", wayOf(t->what))
              .set("here", t->here)
              .set("at", t->at),
          true);
  tell_(of("made").set("ask", r["ask"]).set("id", t->id));
  prune(); // (here, where nobody holds one of them)
  all_.push_back(std::move(t));
  changed();
  again();
}

/* ------------------------------------------------ whose turn it is */

const char* Asker::mayNot(const Transfer& t) {
  const Peer* to = t.host.empty() ? nullptr : peer(t.host);
  if (!to || to->hello.isNull()) return "offline";
  if (!to->hello["files"].b(false)) return to->hello["why"].str("") == "control" ? "control" : "off";
  for (const Json& p : to->hello["places"].items())
    if (p["id"].str("") == t.place) return p[t.put ? "write" : "read"].b(false) ? "" : "denied";
  return "denied";
}

void Asker::schedule() {
  size_t busy[2] = {};
  for (const auto& t : all_)
    if (active(t->state) && t->state != State::Asking) busy[t->put]++;
  for (size_t k = 0; k < all_.size(); k++) {
    Transfer& t = *all_[k];
    if (t.state != State::Queue && t.state != State::Waiting) continue;
    const std::string no = t.put && !t.listed ? "" : mayNot(t); // (what goes from here is listed without anybody)
    const State before = t.state;
    const std::string whyBefore = t.why;
    if (no == "denied" || no == "off" || no == "control") {
      suspend(t, State::Paused, no);
      continue;
    }
    if (!no.empty()) {
      t.state = State::Waiting, t.why = no;
    } else if (busy[t.put] >= kAtOnce) {
      t.state = State::Queue, t.why = "queue";
    } else {
      busy[t.put]++;
      t.why.clear();
      start(t);
    }
    if (t.state != before || t.why != whyBefore) changed();
  }
}

void Asker::again() {
  if (turning_) return;
  turning_ = true;
  loop_.post([this, alive = std::weak_ptr<bool>(alive_)] {
    if (alive.expired()) return;
    turning_ = false;
    turn();
  });
}

void Asker::turn() {
  schedule();
  bool more = false;
  for (size_t k = 0; k < all_.size(); k++) more |= step(*all_[k]);
  for (auto s = searches_.begin(); s != searches_.end();) {
    Json rows = Json::array();
    const bool end = s->second->step(kTurnMs, [&](const Way& way, const disk::Entry& one) { rows.push(rowOf(one).push(wayOf(way))); });
    if (rows.size() || end) {
      Json a = of("answer").set("ask", s->first).set("rows", rows);
      if (end) a.set("end", true);
      tell_(a);
    }
    more |= !end;
    s = end ? searches_.erase(s) : std::next(s);
  }
  if (more) again();
}

/* ------------------------------------------------ a transfer, from its beginning – or from where it was */

void Asker::start(Transfer& t) {
  t.pace.clear();
  t.shas.clear();
  t.sent.clear();
  t.tries.clear();
  t.found.clear();
  t.results.clear();
  if (!t.put || t.listed) t.wire = peer(t.host)->wire;
  if (t.put) startPut(t);
  else startGet(t);
  changed();
}

void Asker::startPut(Transfer& t) {
  std::map<std::string, disk::Dir> folders; // (many files of one folder: opened once)
  auto folder = [&](const std::string& path, disk::Error& e) {
    auto f = folders.find(path);
    if (f == folders.end()) f = folders.emplace(path, disk::Dir::open(path, e)).first;
    else e = f->second ? disk::Error::None : disk::Error::Missing;
    return f->second;
  };
  if (!t.listed) {
    t.state = State::Listing;
    t.walk.reset(new Walk);
    for (const std::string& path : t.what) {
      std::string in, name;
      disk::Error e = disk::Error::Name;
      const disk::Dir d = disk::split(path, in, name) ? folder(in, e) : disk::Dir();
      const size_t at = t.walk->tree.items.size();
      if (!d) t.walk->leave(path, disk::word(e));
      else if (t.walk->add(d, name, e)) t.tops[at] = in;
    }
    return again();
  }
  t.x = ++nextX_;
  t.state = State::Looking;
  for (const auto& top : t.tops) { // (they may be somewhere else by now: opened again)
    disk::Error e;
    const disk::Dir d = folder(top.second, e);
    if (d) t.tree.tops[int64_t(top.first)] = d;
    else t.tree.tops.erase(int64_t(top.first));
  }
  t.wire->talk(Json::object().set("x", double(t.x)).set("do", "put").set("id", t.id).set("place", t.place).set("way", wayOf(t.way)));
  sendList(t);
}

void Asker::startGet(Transfer& t) {
  t.x = ++nextX_;
  t.state = t.listed ? State::Looking : State::Listing;
  Json m = Json::object().set("x", double(t.x)).set("do", "get").set("id", t.id).set("place", t.place).set("way", wayOf(t.way));
  if (t.listed) m.set("again", true);
  t.wire->talk(m);
  if (t.listed) return sendList(t);
  t.tree = Tree();
  t.namesBytes = 0;
  t.left.clear();
  t.wire->talkAll(Json::object().set("x", double(t.x)), "names", wayOf(t.what));
  t.wire->talk(Json::object().set("x", double(t.x)).set("do", "walk"));
}

/** The whole list, as fast as it goes; then what is known of it. */
void Asker::sendList(Transfer& t) {
  t.wire->add(t.x, [&t, x = double(t.x), at = size_t(0)](size_t, Wire::Next& n) mutable {
    const List& items = t.tree.items;
    if (at < items.size()) {
      const std::string s = Json::object().set("x", x).set("rows", rows(items, at)).dump();
      n.stream = Bulk::Talk;
      n.record.assign(s.begin(), s.end());
      return Sending::Step::Record;
    }
    const Json last = Json::object().set("x", x).set("do", "listed").set("items", double(items.size()));
    if (t.put) t.wire->talkAll(Json::object().set("x", x), "have", ranges(items.size(), [&](size_t i) { return !items[i].folder && t.mark[i] != Transfer::Open; }));
    t.wire->talk(last);
    return Sending::Step::Over;
  });
}

/** What there is of it is known from now on: it is written down, and does not change with the folder it came from. */
void Asker::listed(Transfer& t) {
  t.listed = true;
  t.count();
  if (!t.notes) return;
  for (size_t at = 0; at < t.tree.items.size();) t.note(Json::object().set("rows", rows(t.tree.items, at)));
  Json left = Json::array(), tops = Json::array();
  for (const Walk::Left& l : t.left) left.push(Json::array().push(l.path).push(l.why));
  for (const auto& top : t.tops) tops.push(Json::array().push(double(top.first)).push(top.second));
  t.note(Json::object().set("listed", double(t.tree.items.size())).set("left", left).set("leftMore", double(t.leftMore)).set("tops", tops).set("there", t.there), true);
}

bool Asker::step(Transfer& t) {
  if (t.state == State::Listing && t.walk) {
    const bool all = t.walk->step(kTurnMs);
    t.files = t.walk->files, t.bytes = t.walk->bytes;
    changed();
    if (t.walk->tooMany) return finish(t, State::Failed, "many"), false;
    if (!all) return true;
    t.tree = std::move(t.walk->tree);
    t.left = std::move(t.walk->left);
    t.leftMore = t.walk->leftMore;
    t.walk.reset();
    if (t.tree.items.empty()) return finish(t, State::Failed, t.left.empty() ? "missing" : t.left.front().why), false;
    listed(t);
    t.state = State::Queue;
    return true;
  }
  if (t.put || !t.taking) return false;
  if (t.state == State::Looking) {
    if (!t.taking->look(kTurnMs, t.found)) return true;
    looked(t, setup_.freeBytes ? setup_.freeBytes(t.hereDir) : t.hereDir.freeBytes());
    return t.state == State::Preparing;
  }
  if (t.state == State::Preparing) {
    if (!t.taking->makeFolders(kTurnMs)) return true;
    std::optional<Part> part;
    if (t.part) {
      Part p;
      if (!t.taking->have(t.part->first, t.part->second, kTurnMs, p)) return true;
      if (p.length) part = p;
      else t.part.reset();
    }
    move(t, part);
    settle(t); // (folders that could not be made)
  }
  return false;
}

/** The folder here that it comes into: what is there of it, and of others by the same names? */
bool Asker::lookHere(Transfer& t) {
  disk::Error e;
  t.hereDir = disk::Dir::open(t.here, e);
  if (!t.hereDir) return suspend(t, State::Paused, "here"), false;
  t.state = State::Looking;
  t.taking.reset(new Taking(t.id, t.tree.items, t.hereDir));
  Taking& k = *t.taking;
  k.freeBytes = setup_.freeBytes;
  for (const auto& p : t.placing) { // it was just getting its name when the app ended
    if (p.first >= t.mark.size() || !t.toCome(p.first)) continue;
    disk::Entry one;
    const disk::Dir in = files::step(t.hereDir, k.wayTo(p.first), e);
    if (in && in.look(p.second.second, one) == disk::Error::None && one.kind == disk::Kind::File && one.size == t.tree.items[p.first].size &&
        in.look(names::partial(t.id, uint32_t(p.first)), one) == disk::Error::Missing)
      fileDone(t, p.first, p.second.first, p.second.second);
  }
  t.placing.clear();
  for (size_t i = 0; i < t.mark.size(); i++)
    if (!t.tree.items[i].folder && t.mark[i] != Transfer::Open) k.isHere(i);
  Transfer* to = &t;
  k.began = [this, to](size_t i, uint64_t size, int64_t modified) {
    Item& item = to->tree.items[i];
    if (item.size != size || item.modified != modified) to->note(Json::object().set("i", double(i)).set("size", text(size)).set("modified", double(modified)));
    to->bytes += size - item.size;
    item.size = size;
    item.modified = modified;
    changed();
  };
  k.safe = [this, to](size_t i, uint64_t at) {
    to->part = std::make_pair(i, at);
    to->note(Json::object().set("i", double(i)).set("safe", text(at)));
    changed();
  };
  k.placing = [to](size_t i, const std::string& sha, const std::string& name) { to->note(Json::object().set("i", double(i)).set("as", name).set("sha", sha)); };
  k.done = [to](size_t i, const std::string& sha, const std::string& name) { to->results.push_back({i, sha, name, "", false}); };
  k.bad = [to](size_t i, const char* why, bool more) { to->results.push_back({i, "", "", why, more}); };
  again();
  return true;
}

/* ------------------------------------------------ what is taken where it goes */

/** It is known what is there. New things to decide are asked about – before it begins; later both stay. */
void Asker::looked(Transfer& t, std::optional<uint64_t> room) {
  t.question.clear();
  uint64_t need = 0;
  for (size_t i = 0; i < t.mark.size(); i++)
    if (t.toCome(i)) need += t.tree.items[i].size;
  if (t.part) need -= std::min(need, t.part->second);
  for (const Taking::There& f : t.found) {
    const bool big = f.why == "big";
    if (f.index >= t.mark.size() || (!t.tree.items[f.index].folder && !t.toCome(f.index)) || (!big && t.one.count(f.index))) continue;
    if (big) need -= std::min(need, t.tree.items[f.index].size);
    if (!t.begun) {
      t.question.push_back(f);
    } else if (big) {
      fileBad(t, f.index, "big", false);
    } else {
      t.one[f.index] = Choice();
      t.note(Json::object().set("one", Json::array().push(Json::array().push(double(f.index)).push("both"))));
    }
  }
  t.found.clear();
  t.tooFull = room && (*room < need || *room - need < reserve(*room));
  if (t.begun && t.tooFull) return suspend(t, State::Paused, "full");
  if (t.question.empty() && !t.tooFull) return go(t);
  t.state = State::Asking;
  t.need = need;
  t.room = room;
  asks(t);
  changed();
}

void Asker::asks(const Transfer& t) {
  Json list = Json::array();
  for (const Taking::There& f : t.question) {
    if (list.size() >= kMostAsked) break;
    const Item& i = t.tree.items[f.index];
    list.push(Json::array().push(double(f.index)).push(pathOf(t.tree.items, f.index)).push(text(i.size)).push(double(i.modified)).push(text(f.size)).push(double(f.modified)).push(f.why));
  }
  Json q = describe(t).set("type", "files").set("what", "ask").set("list", list).set("count", double(t.question.size())).set("need", text(t.need)).set("short", t.tooFull);
  if (t.room) q.set("free", text(*t.room));
  tell_(q);
}

void Asker::choose(Transfer& t, const Json& r) {
  if (t.state != State::Asking) return;
  auto same = [](const std::string& s) { return s == "skip" ? Same::Skip : s == "replace" ? Same::Replace : Same::Both; };
  std::map<size_t, Choice> own;
  for (const Json& one : r["one"].items()) {
    const std::optional<uint64_t> i = one.isArray() && one.size() >= 2 ? number(one.items()[0]) : std::nullopt;
    const std::string name = one.size() > 2 ? one.items()[2].str("") : "";
    if (i) own[size_t(*i)] = Choice{same(one.items()[1].str("")), names::single(name) ? name : ""};
  }
  Json said = Json::array();
  std::vector<size_t> tooBig;
  for (const Taking::There& f : t.question) {
    if (f.why == "big") {
      tooBig.push_back(f.index);
      continue;
    }
    auto o = own.find(f.index);
    Choice c = o != own.end() ? o->second : Choice{same(r["rest"].str("")), ""};
    if (f.why != "same" && c.same == Same::Replace) c.same = Same::Both; // (only a file takes a file's place)
    t.one[f.index] = c;
    Json row = Json::array().push(double(f.index)).push(c.same == Same::Skip ? "skip" : c.same == Same::Replace ? "replace" : "both");
    if (!c.name.empty()) row.push(c.name);
    said.push(row);
  }
  t.question.clear();
  t.note(Json::object().set("one", said), true);
  for (const size_t i : tooBig) fileBad(t, i, "big", false);
  if (t.x && !t.tooFull) return go(t);
  suspend(t, State::Queue, ""); // (there was no room: it is looked at again)
  again();
}

/** All is decided. */
void Asker::go(Transfer& t) {
  t.leaveOut();
  t.state = State::Preparing;
  changed();
  if (!t.put) {
    t.taking->choose(t.one);
    return again();
  }
  Json said = Json::array();
  for (const auto& o : t.one) {
    Json row = Json::array().push(double(o.first)).push(o.second.same == Same::Skip ? "skip" : o.second.same == Same::Replace ? "replace" : "both");
    if (!o.second.name.empty()) row.push(o.second.name);
    said.push(row);
  }
  t.wire->talkAll(Json::object().set("x", double(t.x)), "one", said);
  t.wire->talk(Json::object().set("x", double(t.x)).set("do", "go"));
}

/** The files. */
void Asker::move(Transfer& t, const std::optional<Part>& part) {
  t.state = State::Moving;
  if (!t.begun) t.note(Json::object().set("begun", true));
  t.begun = true;
  if (!t.put) {
    t.wire->talkAll(Json::object().set("x", double(t.x)), "want", ranges(t.mark.size(), [&](size_t i) { return t.toCome(i); }));
    Json give = Json::object().set("x", double(t.x)).set("do", "give");
    if (part) give.set("part", Json::array().push(double(part->index)).push(text(part->length)).push(FileHash::hex(part->sha)));
    t.wire->talk(give);
  } else {
    t.part.reset();
    if (part) t.part = std::make_pair(part->index, part->length);
    Transfer* of = &t;
    t.sending.reset(new Sending(t.x, t.tree));
    t.sending->other = [this, of](size_t i, uint64_t size, int64_t modified) {
      of->note(Json::object().set("i", double(i)).set("size", text(size)).set("modified", double(modified)));
      of->count();
      changed();
    };
    t.sending->sent = [of](size_t i, const std::string& sha) { of->sent[i] = sha; };
    if (part) t.sending->goOnFrom(*part), t.sending->add(part->index);
    for (size_t i = 0; i < t.mark.size(); i++)
      if (t.toCome(i) && (!part || part->index != i)) t.sending->add(i);
    send(t);
  }
  changed();
  allMarked(t);
}

void Asker::send(Transfer& t) {
  if (!t.wire->has(t.x)) t.wire->add(t.x, [of = &t](size_t piece, Wire::Next& n) { return of->sending->next(piece, n.record); });
}

/* ------------------------------------------------ what the other end says of it */

void Asker::onTransfer(Transfer& t, const Json& m) {
  if (m.has("no")) {
    const std::string why = m["no"].str("");
    t.wire->drop(t.x);
    t.x = 0; // (it is over there: nothing more is said about it)
    return suspend(t, State::Paused, why);
  }
  auto index = [&](const Json& of) -> std::optional<size_t> {
    const std::optional<uint64_t> i = of.isArray() && of.size() ? number(of.items()[0]) : std::nullopt;
    if (!i || *i >= t.tree.items.size() || t.mark.size() != t.tree.items.size()) return std::nullopt;
    return size_t(*i);
  };
  if (m.has("found")) {
    t.files = size_t(std::max(0.0, m["found"].num()));
    t.bytes = number(m["bytes"]).value_or(0);
    return changed();
  }
  if (m.has("rows")) {
    if (t.put || t.state != State::Listing || !add(t.tree.items, t.namesBytes, m["rows"])) finish(t, State::Failed, "list");
    return;
  }
  if (m.has("left")) {
    for (const Json& l : m["left"].items())
      if (l.isArray() && l.size() == 2 && t.left.size() < 1000) t.left.push_back({l.items()[0].str(""), l.items()[1].str("")});
    t.leftMore = size_t(std::max(0.0, m["more"].num()));
    return;
  }
  if (m.has("same") && t.put && t.state == State::Looking) {
    for (const Json& s : m["same"].items()) {
      const std::optional<size_t> i = index(s);
      if (i && s.size() == 4) t.found.push_back({*i, number(s.items()[1]).value_or(0), int64_t(s.items()[2].num()), s.items()[3].str("")});
    }
    return;
  }
  if (t.put && m.has("safe")) {
    const std::optional<size_t> i = index(m["safe"]);
    const std::optional<uint64_t> at = i && m["safe"].size() == 2 ? number(m["safe"].items()[1]) : std::nullopt;
    if (!at || !t.toCome(*i)) return;
    t.part = std::make_pair(*i, std::min(*at, t.tree.items[*i].size));
    t.note(Json::object().set("i", double(*i)).set("safe", text(t.part->second)));
    return changed();
  }
  if (t.put && m.has("done")) {
    const std::optional<size_t> i = index(m["done"]);
    if (i && m["done"].size() == 3) fileDone(t, *i, m["done"].items()[1].str(""), m["done"].items()[2].str(""));
    return;
  }
  if (t.put && m.has("bad")) {
    const std::optional<size_t> i = index(m["bad"]);
    if (i && m["bad"].size() == 3) {
      fileBad(t, *i, m["bad"].items()[1].str("io"), m["bad"].items()[2].b(false));
      if (t.state == State::Moving) allMarked(t);
    }
    return;
  }
  const std::string& say = m["say"].str();
  if (say == "listed" && !t.put) {
    const std::string path = m["path"].str("");
    if (t.state == State::Listing) {
      // (only what was asked for)
      const std::set<std::string> asked(t.what.begin(), t.what.end());
      for (const Item& i : t.tree.items)
        if (i.in < 0 && !asked.count(i.name)) return finish(t, State::Failed, "list");
      if (m["items"].num(-1) != double(t.tree.items.size())) return finish(t, State::Failed, "list");
      if (t.tree.items.empty()) return finish(t, State::Failed, t.left.empty() ? "missing" : t.left.front().why);
      t.there = path;
      listed(t);
    } else if (t.state != State::Looking) {
      return;
    } else if (path != t.there) {
      return suspend(t, State::Paused, "place"); // (that place is another folder by now)
    }
    lookHere(t);
  } else if (say == "looked" && t.put && t.state == State::Looking) {
    const std::string path = m["path"].str("");
    if (t.begun && !t.there.empty() && path != t.there) return suspend(t, State::Paused, "place");
    if (t.there != path) t.note(Json::object().set("there", path));
    t.there = path;
    t.part.reset(); // (the other end knows how much it has)
    if (const std::optional<size_t> i = index(m["part"])) t.part = std::make_pair(*i, m["part"].size() == 2 ? number(m["part"].items()[1]).value_or(0) : 0);
    looked(t, m.has("free") ? number(m["free"]) : std::nullopt);
  } else if (say == "ready" && t.put && t.state == State::Preparing) {
    std::optional<Part> part;
    const Json& p = m["part"];
    const std::optional<size_t> i = index(p);
    if (i && p.size() == 3) {
      Part of;
      const std::optional<uint64_t> length = number(p.items()[1]);
      if (length && FileHash::fromHex(p.items()[2].str(""), of.sha) && t.toCome(*i)) {
        of.index = *i, of.length = *length;
        part = of;
      }
    }
    move(t, part);
  } else if (say == "end" && t.state == State::Ending) {
    const bool equal = m["files"].num(-1) == double(t.shas.size()) && m["sha"].str("") == summary(t.tree.items, t.shas);
    finish(t, equal && t.bad.empty() ? State::Done : State::Failed, !equal ? "sums" : t.bad.empty() ? "" : "some");
  }
}

void Asker::fileDone(Transfer& t, size_t i, const std::string& sha, const std::string& name) {
  if (i >= t.mark.size() || !t.toCome(i)) return;
  if (t.put && t.sent.count(i) && t.sent[i] != sha) return fileBad(t, i, "hash", true);
  t.mark[i] = Transfer::Here;
  t.done++;
  t.doneBytes += t.tree.items[i].size;
  if (t.part && t.part->first == i) t.part.reset();
  if (t.state == State::Moving && (!t.put || t.sent.count(i))) t.shas[i] = sha;
  Json line = Json::object().set("i", double(i)).set("done", sha);
  if (name != t.tree.items[i].name) line.set("name", name);
  t.note(line);
  changed();
  if (t.state == State::Moving) allMarked(t);
}

void Asker::fileBad(Transfer& t, size_t i, const std::string& why, bool more) {
  if (i >= t.mark.size()) return;
  if (t.tree.items[i].folder) { // (it could not be made: nothing in it can come either; each of those is told by itself)
    t.note(Json::object().set("i", double(i)).set("bad", why));
    return;
  }
  if (!t.toCome(i)) return;
  if (why == "full" && t.state == State::Moving) return suspend(t, State::Paused, "full"); // (what is there stays: it goes on from there when there is room)
  if (t.part && t.part->first == i) t.part.reset();
  t.shas.erase(i);
  const bool once = more && t.tries[i]++ < kTries;
  if (t.put && t.sending) {
    t.sending->skip(i);
    if (once) t.sending->add(i), send(t);
  } else if (!t.put && t.x && t.state == State::Moving) {
    t.wire->talk(Json::object().set("x", double(t.x)).set("do", once ? "again" : "skip").set("i", double(i)));
  }
  if (once) return;
  t.mark[i] = Transfer::Bad;
  t.bad[i] = why;
  t.note(Json::object().set("i", double(i)).set("bad", why));
  changed();
}

void Asker::settle(Transfer& t) {
  while (!t.results.empty() && t.state == State::Moving) {
    const Transfer::Result r = t.results.front();
    t.results.pop_front();
    if (r.why.empty()) fileDone(t, r.i, r.sha, r.name);
    else fileBad(t, r.i, r.why, r.again);
  }
  t.results.clear();
  if (t.state == State::Moving) allMarked(t);
}

void Asker::allMarked(Transfer& t) {
  if (t.done + t.skipped + t.bad.size() < t.files) return;
  t.state = State::Ending;
  t.wire->talk(Json::object().set("x", double(t.x)).set("do", "end").set("files", double(t.shas.size())).set("sha", summary(t.tree.items, t.shas)));
  changed();
}

/* ------------------------------------------------ not now; over */

void Asker::suspend(Transfer& t, State s, const std::string& why) {
  if (t.taking) t.taking->close();
  t.taking.reset();
  t.sending.reset();
  t.walk.reset();
  t.hereDir = disk::Dir();
  t.tree.letGo(); // (opened again when it goes on: startPut)
  if (t.wire && t.x) {
    t.wire->drop(t.x);
    t.wire->talk(Json::object().set("x", double(t.x)).set("do", "leave"));
  }
  t.wire = nullptr;
  t.x = 0;
  t.results.clear();
  t.found.clear();
  t.question.clear();
  if (s == State::Paused && (t.state != s || t.why != why)) t.note(Json::object().set("paused", why), true);
  t.state = s;
  t.why = why;
  changed();
  again(); // (somebody else's turn may have come)
}

void Asker::finish(Transfer& t, State s, const std::string& why) {
  if (!t.put && !t.bad.empty() && t.whole) { // what stayed half here of those that failed
    disk::Error e;
    Taking k(t.id, t.tree.items, disk::Dir::open(t.here, e));
    k.choose(t.one);
    if (t.taking) t.taking->close();
    if (e == disk::Error::None)
      for (const auto& b : t.bad) k.drop(b.first);
  }
  suspend(t, s, why);
  t.ended = nowMs();
  t.pace.clear();
  t.note(Json::object().set("over", describe(t)), true);
  t.notes.reset();
  Notes::rename(setup_.notes, t.id + kRuns, t.id + kOver);
}

/** What is there already stays; what is half there goes. */
void Asker::cancel(Transfer& t) {
  suspend(t, State::Paused, "user");
  if (t.put && t.listed) {
    toForget_[t.id] = t.host;
  } else if (t.part) {
    disk::Error e;
    Taking k(t.id, t.tree.items, disk::Dir::open(t.here, e));
    k.choose(t.one);
    if (e == disk::Error::None) k.drop(t.part->first);
    t.part.reset();
  }
  finish(t, State::Cancelled, "");
  if (t.put && t.listed) forget(t.id);
}

/** Tells the keeper that this one does not go on, if it can be told now. */
void Asker::forget(const std::string& id) {
  auto it = toForget_.find(id);
  Peer* to = it == toForget_.end() ? nullptr : peer(it->second);
  if (!to || to->hello.isNull()) return;
  toForget_.erase(it);
  to->wire->talk(Json::object().set("q", 0).set("do", "forget").set("id", id));
  Transfer* t = find(id);
  if (!t) return;
  if (const std::unique_ptr<Notes> n = Notes::open(setup_.notes, id + kOver)) n->add(Json::object().set("over", describe(*t)), true);
}

/* ------------------------------------------------ from the notes */

bool Asker::loadAll(Transfer& t, const std::string& ending) const {
  bool good = true;
  const bool there = Notes::read(setup_.notes, t.id + ending, [&](const Json& l) {
    if (l.has("id")) {
      t.put = l["put"].b(false);
      t.host = l["host"].str("");
      t.hostName = l["hostName"].str("");
      t.place = l["place"].str("");
      t.placeName = l["placeName"].str("");
      t.way.clear();
      t.what.clear();
      for (const Json& n : l["way"].items()) t.way.push_back(n.str(""));
      for (const Json& n : l["what"].items()) t.what.push_back(n.str(""));
      t.here = l["here"].str("");
      t.at = l["at"].num(0);
    } else if (l.has("rows")) {
      good = good && add(t.tree.items, t.namesBytes, l["rows"]);
    } else if (l.has("listed")) {
      good = good && l["listed"].num(-1) == double(t.tree.items.size());
      t.listed = good;
      t.mark.assign(t.tree.items.size(), Transfer::Open);
      for (const Json& one : l["left"].items())
        if (one.size() == 2) t.left.push_back({one.items()[0].str(""), one.items()[1].str("")});
      for (const Json& one : l["tops"].items())
        if (one.size() == 2) t.tops[size_t(one.items()[0].num())] = one.items()[1].str("");
      t.leftMore = size_t(l["leftMore"].num(0));
      t.there = l["there"].str("");
    } else if (l.has("there")) {
      t.there = l["there"].str("");
    } else if (l.has("one")) {
      for (const Json& one : l["one"].items())
        if (one.size() >= 2) t.one[size_t(one.items()[0].num())] = Choice{one.items()[1].str("") == "skip" ? Same::Skip : one.items()[1].str("") == "replace" ? Same::Replace : Same::Both, one.size() > 2 ? one.items()[2].str("") : ""};
    } else if (l.has("begun")) {
      t.begun = true;
    } else if (l.has("again")) {
      for (const auto& b : t.bad)
        if (b.first < t.mark.size()) t.mark[b.first] = Transfer::Open;
      t.bad.clear();
    } else if (l.has("paused")) {
      t.why = l["paused"].str("");
    } else if (l.has("over")) {
      t.ended = l["over"]["ended"].num(0);
    } else if (l["i"].isNumber()) {
      const auto i = size_t(l["i"].num());
      if (i >= t.mark.size() || t.tree.items[i].folder) return;
      if (l.has("size")) t.tree.items[i].size = number(l["size"]).value_or(0), t.tree.items[i].modified = int64_t(l["modified"].num());
      if (l.has("safe")) t.part = std::make_pair(i, number(l["safe"]).value_or(0));
      if (l.has("as")) t.placing[i] = {l["sha"].str(""), l["as"].str("")};
      if (l.has("done") || l.has("bad")) {
        t.mark[i] = l.has("done") ? Transfer::Here : Transfer::Bad;
        if (l.has("bad")) t.bad[i] = l["bad"].str("");
        if (t.part && t.part->first == i) t.part.reset();
        t.placing.erase(i);
      }
    }
  });
  if (!there || !good || t.what.empty()) return false;
  if (t.listed) t.leaveOut();
  t.done = 0, t.doneBytes = 0;
  for (size_t i = 0; i < t.mark.size(); i++)
    if (t.mark[i] == Transfer::Here) t.done++, t.doneBytes += t.tree.items[i].size;
  return t.whole = true;
}

/** What the notes know and we do not: at the start, and later what another window began that is closed by now. */
void Asker::look() {
  if (!setup_.asks) return;
  const size_t before = all_.size();
  for (const disk::Entry& one : Notes::all(setup_.notes, kRuns)) {
    std::unique_ptr<Transfer> t(new Transfer);
    t->id = one.name.substr(0, one.name.size() - (sizeof kRuns - 1));
    if (find(t->id)) continue;
    t->notes = Notes::open(setup_.notes, one.name); // (nothing: it belongs to a window that is there)
    if (!t->notes || !loadAll(*t, kRuns)) continue;
    t->state = State::Paused;
    if (t->why.empty() || t->why == "offline") t->why = "restart";
    all_.push_back(std::move(t));
  }
  for (const disk::Entry& one : Notes::all(setup_.notes, kOver)) {
    if (find(one.name.substr(0, one.name.size() - (sizeof kOver - 1)))) continue;
    const Json last = Notes::last(setup_.notes, one.name)["over"];
    if (!last.isObject()) continue;
    std::unique_ptr<Transfer> t(new Transfer);
    t->id = one.name.substr(0, one.name.size() - (sizeof kOver - 1));
    t->whole = false;
    t->shown = last;
    t->put = last["put"].b(false);
    t->host = last["host"].str("");
    t->at = last["at"].num(0);
    t->ended = last["ended"].num(0);
    t->why = last["why"].str("");
    t->state = last["state"].str("") == "done" ? State::Done : last["state"].str("") == "failed" ? State::Failed : State::Cancelled;
    if (last["forget"].b(false)) toForget_[t->id] = t->host;
    all_.push_back(std::move(t));
  }
  if (all_.size() == before) return;
  std::sort(all_.begin(), all_.end(), [](const auto& a, const auto& b) { return a->at < b->at; });
  prune();
  changed();
}

void Asker::prune() {
  size_t n = 0;
  for (const auto& t : all_) n += over(t->state);
  for (auto it = all_.begin(); it != all_.end() && n > kMostOver;) {
    if (!over((*it)->state) || toForget_.count((*it)->id)) {
      ++it;
      continue;
    }
    Notes::remove(setup_.notes, (*it)->id + kOver);
    it = all_.erase(it);
    n--;
  }
}

/* ------------------------------------------------ what is shown of them */

Json Asker::describe(const Transfer& t) const {
  if (!t.whole) return t.shown;
  Json d = Json::object();
  size_t tops = 0;
  std::string name;
  for (const Item& i : t.tree.items) {
    if (i.in >= 0) break; // (what was chosen comes first)
    if (!tops++) name = i.name;
  }
  if (!tops && !t.what.empty()) {
    std::string in;
    tops = t.what.size();
    if (!t.put || !disk::split(t.what[0], in, name)) name = t.what[0];
  }
  d.set("id", t.id).set("put", t.put).set("name", name).set("more", double(tops ? tops - 1 : 0)).set("state", word(t.state)).set("why", t.why);
  d.set("host", t.host).set("hostName", t.hostName).set("placeName", t.placeName).set("there", t.there).set("here", t.here).set("way", wayOf(t.way));
  d.set("files", double(t.files)).set("done", double(t.done)).set("bad", double(t.bad.size())).set("skipped", double(t.skipped)).set("left", double(t.left.size() + t.leftMore));
  d.set("bytes", text(t.bytes)).set("safe", text(t.safe())).set("at", t.at);
  if (t.ended) d.set("ended", t.ended);
  if (toForget_.count(t.id)) d.set("forget", true);
  size_t now = t.tree.items.size();
  if (t.sending) now = t.sending->now();
  if (t.taking && t.taking->now()) now = t.taking->now()->first;
  if (now < t.tree.items.size()) d.set("now", pathOf(t.tree.items, now));
  if (t.pace.size() > 1 && t.state == State::Moving) {
    const double ms = t.pace.back().first - t.pace.front().first, bytes = double(t.pace.back().second - t.pace.front().second);
    if (ms >= 1000 && t.pace.back().second > t.pace.front().second) d.set("rate", std::round(bytes / ms * 1000)).set("leftMs", std::round(double(t.bytes - std::min(t.bytes, t.safe())) / (bytes / ms)));
  }
  return d;
}

void Asker::changed() {
  if (telling_) return;
  telling_ = true;
  loop_.setTimer(kTellMs, [this, alive = std::weak_ptr<bool>(alive_)] {
    if (alive.expired()) return;
    telling_ = false;
    tellApp();
  });
}

void Asker::tellApp() {
  Json list = Json::array();
  const double now = nowMs();
  bool moving = false;
  for (auto& t : all_) {
    if (t->state == State::Moving) {
      moving = true;
      if (!t->pace.empty() && t->pace.back().second > t->safe()) t->pace.clear(); // (from the start again)
      t->pace.emplace_back(now, t->safe());
      while (t->pace.size() > 2 && now - t->pace.front().first > kPaceMs) t->pace.pop_front();
    }
    list.push(describe(*t));
  }
  tell_(of("transfers").set("list", list));
  if (moving) changed(); // (the speed, also when nothing comes)
}

}  // namespace ss::files
