// (see files.h) The computer whose files it is about: what may be asked of it, and what it does.
#include <algorithm>
#include <cmath>

#include "clock.h"
#include "files.h"
#include "names.h"

namespace ss::files {

namespace {
constexpr double kTurnMs = 6;
constexpr size_t kMostJobs = 32, kMostSearches = 4, kMostWay = 100, kMostRows = 200000;
constexpr double kTellMs = 400, kCleanMs = 6 * 3600 * 1000.0;
const char kEnding[] = ".in"; // (the notes about what comes in)

bool goodId(const std::string& id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace

Policy Policy::from(const Json& j) {
  Policy p;
  p.files = j["files"].b(false);
  for (const Json& one : j["places"].items()) {
    Place at{one["id"].str(""), one["name"].str(""), one["path"].str(""), one["read"].b(false), one["write"].b(false)};
    if (!at.id.empty() && !at.path.empty()) p.places.push_back(std::move(at));
  }
  return p;
}

struct Keeper::Job {
  enum class Phase { Rows, Looking, Choice, Preparing, Moving, Names, Walking, Told };
  Phase phase = Phase::Rows;
  uint32_t x = 0;
  std::string id;
  bool put = false;
  std::string place;
  disk::Dir top;
  std::string path;
  double at = nowMs(), toldAt = 0;
  Tree tree;
  size_t namesBytes = 0;
  std::map<size_t, std::string> shas; // of what went over in this connection
  size_t files = 0, done = 0;
  uint64_t bytes = 0, doneBytes = 0, now = 0;
  std::vector<Json> ranges; // (that came before they could be looked at)
  // what comes here
  std::unique_ptr<Taking> taking;
  std::vector<Taking::There> found;
  std::map<size_t, Choice> one;
  std::optional<std::pair<size_t, uint64_t>> part;
  std::unique_ptr<Notes> notes;
  bool failed = false; // (one of them at least)
  // what goes from here
  std::unique_ptr<Walk> walk;
  std::unique_ptr<Sending> sending;

  void count() {
    files = 0, bytes = 0;
    for (const Item& i : tree.items) files += !i.folder, bytes += i.size;
  }
};

struct Keeper::Caller {
  Wire& wire;
  std::string device, name;
  bool allowed;
  std::map<uint32_t, std::unique_ptr<Job>> jobs;
  std::map<double, std::unique_ptr<Search>> searches;
  Caller(Wire& w, std::string d, std::string n, bool a) : wire(w), device(std::move(d)), name(std::move(n)), allowed(a) {}
};

Keeper::Keeper(Loop& loop, Tell tell, Setup setup) : loop_(loop), tell_(std::move(tell)), setup_(std::move(setup)) {
  if (setup_.notes.empty()) return;
  cleanTimer_ = loop_.setTimer(setup_.cleanAfterMs, [this] {
    clean();
    cleanTimer_ = loop_.setTimer(kCleanMs, [this] { clean(); }, true);
  });
}

Keeper::~Keeper() {
  loop_.cancel(cleanTimer_);
  for (auto& c : callers_)
    for (auto& j : c.second->jobs)
      if (j.second->taking) j.second->taking->close();
}

/* ------------------------------------------------ who may what */

const Place* Keeper::place(const std::string& id) const {
  for (const Place& p : policy_.places)
    if (p.id == id) return &p;
  return nullptr;
}

/** A folder of a place that is allowed for this – now. */
disk::Dir Keeper::folder(const Json& where, const Json& way, Right right, const char*& no) const {
  const Place* p = place(where.str(""));
  if (!p || (right == Right::Read && !p->read) || (right == Right::Write && !p->write) || (!p->read && !p->write)) return no = "denied", disk::Dir();
  if ((!way.isArray() && !way.isNull()) || way.size() > kMostWay) return no = "name", disk::Dir();
  Way names;
  for (const Json& one : way.items()) names.push_back(one.str(""));
  disk::Error e;
  disk::Dir d = disk::Dir::open(p->path, e);
  if (e == disk::Error::None) d = files::step(d, names, e); // (each a name, or it ends here: disk.h)
  if (e != disk::Error::None) no = disk::word(e);
  return e == disk::Error::None ? d : disk::Dir();
}

const char* Keeper::find(int channel, const std::string& path, Right right, disk::Dir& there, Where& at) const {
  const auto c = callers_.find(channel);
  if (c == callers_.end() || !c->second->allowed) return "control";
  if (!policy_.files) return "off";
  const char* no = "outside";
  for (const Place& p : policy_.places) {
    Way way;
    disk::Error e;
    disk::Dir d = disk::Dir::open(p.path, e); // (the owner's own; what it is called there may be told in two ways: a drive's letter, its server)
    if (!d || (!below(path, p.path, way) && !below(path, d.path(), way)) || way.size() > kMostWay) continue;
    if (!at.place.empty() && way.size() >= at.way.size()) continue; // (the nearest one)
    if (!(right == Right::Read ? p.read : p.write)) {
      if (at.place.empty()) no = "denied";
      continue;
    }
    d = files::step(d, way, e); // (no link on the way: disk.h)
    if (!d) {
      if (at.place.empty()) no = disk::word(e);
      continue;
    }
    at.place = p.id, at.way = std::move(way), at.name = at.way.empty() ? p.name : at.way.back();
    there = std::move(d);
  }
  return at.place.empty() ? no : "";
}

Where Keeper::readable(int channel, const std::string& path) const {
  std::string in, name;
  Where at;
  disk::Dir d;
  disk::Entry e;
  if (!disk::split(path, in, name) || *find(channel, in, Right::Read, d, at)) return Where();
  if (d.look(name, e) != disk::Error::None || (e.kind != disk::Kind::File && e.kind != disk::Kind::Folder)) return Where();
  at.name = name, at.folder = e.kind == disk::Kind::Folder, at.size = at.folder ? 0 : e.size;
  return at;
}

const char* Keeper::writable(int channel, const std::string& path, Where& at) const {
  disk::Dir d;
  const char* no = find(channel, path, Right::Write, d, at);
  std::string in;
  if (*no) disk::split(path, in, at.name); // (what is not one: only what it is called)
  at.folder = true;
  return no;
}

Json Keeper::hello(const Caller& c) const {
  Json places = Json::array();
  const bool yes = policy_.files && c.allowed;
  if (yes)
    for (const Place& p : policy_.places) {
      Json one = Json::object().set("id", p.id).set("name", p.name).set("path", p.path).set("read", p.read).set("write", p.write);
      disk::Error e;
      const disk::Dir d = disk::Dir::open(p.path, e);
      if (!d) one.set("no", disk::word(e));
      if (const auto room = d ? (setup_.freeBytes ? setup_.freeBytes(d) : d.freeBytes()) : std::nullopt) one.set("free", text(*room));
      if (const uint64_t most = d.biggest()) one.set("most", text(most));
      places.push(std::move(one));
    }
  Json h = Json::object().set("hello", 1).set("os", setup_.os).set("name", setup_.name).set("files", yes).set("places", places);
  if (!yes) h.set("why", policy_.files ? "control" : "off");
  return h;
}

void Keeper::policy(Policy p) {
  policy_ = std::move(p);
  for (auto& c : callers_) check(*c.second);
}

void Keeper::opened(Wire& wire, const std::string& device, const std::string& name, bool allowed) {
  callers_[wire.channel].reset(new Caller(wire, device, name, allowed));
}

void Keeper::allowed(int channel, bool yes) {
  auto it = callers_.find(channel);
  if (it == callers_.end() || it->second->allowed == yes) return;
  it->second->allowed = yes;
  check(*it->second);
}

/** What is allowed is something else now: what is not any more ends at once. */
void Keeper::check(Caller& c) {
  std::vector<uint32_t> gone;
  for (const auto& j : c.jobs) {
    const Place* p = place(j.second->place);
    if (!policy_.files || !c.allowed || !p || !(j.second->put ? p->write : p->read)) gone.push_back(j.first);
  }
  for (const uint32_t x : gone) end(c, x, "revoked");
  if (!policy_.files || !c.allowed) c.searches.clear();
  c.wire.talk(hello(c));
}

void Keeper::closed(int channel) {
  auto it = callers_.find(channel);
  if (it == callers_.end()) return;
  while (!it->second->jobs.empty()) end(*it->second, it->second->jobs.begin()->first, nullptr);
  callers_.erase(it);
}

void Keeper::stop(const std::string& id) {
  for (auto& c : callers_)
    for (auto& j : c.second->jobs)
      if (j.second->id == id) return end(*c.second, j.first, "stopped");
}

/* ------------------------------------------------ what comes */

void Keeper::came(int channel, const Bytes& record) {
  auto it = callers_.find(channel);
  Head h;
  if (it == callers_.end() || !readHead(record.data(), record.size(), h)) return;
  Caller& c = *it->second;
  auto j = c.jobs.find(h.x); // (what still comes of one that is over is of no use)
  if (j == c.jobs.end() || j->second->phase != Job::Phase::Moving || !j->second->taking) return;
  if (setup_.writing) setup_.writing(record.size());
  if (!j->second->taking->take(h, record.data() + kRecHead, record.size() - kRecHead)) end(c, h.x, "rules");
}

void Keeper::said(int channel, const Json& m) {
  auto it = callers_.find(channel);
  if (it == callers_.end()) return;
  Caller& c = *it->second;
  if (m["q"].isNumber()) question(c, m);
  else if (m["x"].isNumber()) transfer(c, m);
  else if (m.has("hello")) c.wire.talk(hello(c));
}

void Keeper::question(Caller& c, const Json& m) {
  const double q = m["q"].num();
  const std::string& what = m["do"].str();
  const Json re = Json::object().set("q", q);
  auto no = [&](const char* why) { c.wire.talk(Json::object().set("q", q).set("no", why)); };
  if (what == "stop") return void(c.searches.erase(q));
  if (what == "forget") { // (also when nothing is allowed any more: it only removes what is half here)
    const std::string id = m["id"].str("");
    if (!goodId(id)) return no("name");
    for (auto& j : c.jobs)
      if (j.second->id == id) {
        end(c, j.first, nullptr);
        break;
      }
    bool own = false;
    Notes::read(setup_.notes, id + kEnding, [&](const Json& line) { own = own || (line.has("id") && line["from"].str("") == c.device); });
    if (own) removeHalf(id + kEnding);
    return c.wire.talk(Json::object().set("q", q).set("end", true));
  }
  if (!policy_.files || !c.allowed) return no(policy_.files ? "control" : "off");
  const char* why = "";
  const disk::Dir d = folder(m["place"], m["way"], what == "folder" ? Right::Write : what == "find" ? Right::Read : Right::Any, why);
  if (!d) return no(why);
  if (what == "folder") {
    disk::Error e;
    bool made = false;
    const std::string name = names::fitting(m["name"].str(""), names::here());
    (void)d.makeFolder(name, e, &made);
    if (e != disk::Error::None || !made) return no(e == disk::Error::None ? "exists" : disk::word(e));
    return c.wire.talk(Json::object().set("q", q).set("end", true).set("name", name));
  }
  if (what == "find") {
    if (c.searches.size() >= kMostSearches) return no("many");
    c.searches[q].reset(new Search(d, m["text"].str(""), m["hidden"].b(false)));
    return again();
  }
  if (what != "list") return no("rules");
  const Place* p = place(m["place"].str());
  const bool hidden = m["hidden"].b(false);
  Json rows = Json::array();
  const disk::Error e = d.list([&](const disk::Entry& one) {
    // (where files may only come: its folders, so that one can choose where to)
    if ((one.hidden && !hidden) || names::isPartial(one.name) || (!p->read && one.kind != disk::Kind::Folder)) return true;
    rows.push(rowOf(one));
    return rows.size() < kMostRows;
  });
  if (e != disk::Error::None) return no(disk::word(e));
  c.wire.talkAll(re, "rows", rows);
  Json last = Json::object().set("q", q).set("end", true).set("path", d.path());
  if (const auto room = setup_.freeBytes ? setup_.freeBytes(d) : d.freeBytes()) last.set("free", text(*room));
  if (rows.size() >= kMostRows) last.set("more", true);
  c.wire.talk(last);
}

void Keeper::transfer(Caller& c, const Json& m) {
  const double given = m["x"].num();
  if (!(given >= 0) || given > 4294967295.0 || given != std::floor(given)) return;
  const auto x = uint32_t(given);
  const std::string& what = m["do"].str();
  if (what == "put" || what == "get") return begin(c, x, m);
  auto it = c.jobs.find(x);
  if (it == c.jobs.end()) return; // (it is over here; the other end was told, or knows)
  Job& j = *it->second;
  using P = Job::Phase;
  if (what == "leave") return end(c, x, nullptr);
  if (m.has("rows")) {
    if (j.phase != P::Rows || !add(j.tree.items, j.namesBytes, m["rows"])) end(c, x, "list");
    return;
  }
  if (m.has("have") || m.has("want")) {
    if (j.ranges.size() > 10000) return end(c, x, "list");
    return j.ranges.push_back(m[m.has("have") ? "have" : "want"]);
  }
  if (what == "listed" && j.phase == P::Rows) return listed(c, j, m);
  if (m.has("names") && j.phase == P::Names) {
    for (const Json& one : m["names"].items()) {
      disk::Error e;
      j.walk->add(j.top, one.str(""), e);
    }
    if (j.walk->tree.items.size() > kMostItems) end(c, x, "many");
    return;
  }
  if (what == "walk" && j.phase == P::Names) {
    j.phase = P::Walking;
    return again();
  }
  if (m.has("one") && j.phase == P::Choice) {
    for (const Json& one : m["one"].items()) {
      const std::optional<uint64_t> i = one.isArray() && one.size() ? number(one.items()[0]) : std::nullopt;
      if (!i || *i >= j.tree.items.size() || one.size() < 2) return end(c, x, "rules");
      const std::string how = one.items()[1].str(""), name = one.size() > 2 ? one.items()[2].str("") : "";
      j.one[size_t(*i)] = Choice{how == "skip" ? Same::Skip : how == "replace" ? Same::Replace : Same::Both, names::single(name) ? name : ""};
    }
    return;
  }
  if (what == "go" && j.phase == P::Choice) {
    j.taking->choose(std::move(j.one));
    j.phase = P::Preparing;
    return again();
  }
  if (what == "give" && j.phase == P::Told) return give(c, j, m);
  if ((what == "again" || what == "skip") && j.sending) {
    const std::optional<uint64_t> i = number(m["i"]);
    if (!i || *i >= j.tree.items.size() || j.tree.items[size_t(*i)].folder) return end(c, x, "rules");
    if (j.shas.erase(size_t(*i))) j.done--, j.doneBytes -= std::min(j.doneBytes, j.tree.items[size_t(*i)].size);
    j.sending->skip(size_t(*i));
    if (what == "again") {
      j.sending->add(size_t(*i));
      send(c, j);
    }
    return;
  }
  if (what == "end" && j.phase == P::Moving) {
    c.wire.talk(Json::object().set("x", x).set("say", "end").set("files", double(j.shas.size())).set("sha", summary(j.tree.items, j.shas)));
    j.notes.reset();
    const std::string notes = j.put ? j.id + kEnding : "";
    const bool half = j.failed;
    end(c, x, nullptr);
    if (half) removeHalf(notes);
    else if (!notes.empty()) Notes::remove(setup_.notes, notes);
  }
}

/* ------------------------------------------------ a transfer */

void Keeper::begin(Caller& c, uint32_t x, const Json& m) {
  auto no = [&](const char* why) { c.wire.talk(Json::object().set("x", x).set("no", why)); };
  if (!policy_.files || !c.allowed) return no(policy_.files ? "control" : "off");
  const std::string id = m["id"].str("");
  if (!goodId(id) || c.jobs.count(x)) return no("rules");
  if (c.jobs.size() >= kMostJobs) return no("many");
  // the same one, on a connection that is not known to be gone yet: it goes on here
  for (auto& other : callers_) {
    uint32_t before = 0;
    bool runs = false;
    for (const auto& job : other.second->jobs)
      if (job.second->id == id) runs = true, before = job.first;
    if (runs && other.second->device != c.device) return no("other");
    if (runs) end(*other.second, before, nullptr);
  }
  const bool put = m["do"].str() == "put";
  const char* why = "";
  const disk::Dir top = folder(m["place"], m["way"], put ? Right::Write : Right::Read, why);
  if (!top) return no(why);
  std::unique_ptr<Job> j(new Job);
  j->x = x;
  j->id = id;
  j->put = put;
  j->place = m["place"].str();
  j->top = top;
  j->path = top.path();
  if (!put && !m["again"].b(false)) {
    j->phase = Job::Phase::Names;
    j->walk.reset(new Walk);
  }
  c.jobs[x] = std::move(j);
  changed();
}

/** The list is here. */
void Keeper::listed(Caller& c, Job& j, const Json& m) {
  const uint32_t x = j.x;
  const List& items = j.tree.items;
  if (m["items"].num(-1) != double(items.size())) return end(c, x, "list");
  j.count();
  if (!j.put) { // (what was asked for before, once more: each is looked at when its turn comes)
    for (size_t i = 0; i < items.size(); i++)
      if (items[i].in < 0) j.tree.tops[int64_t(i)] = j.top;
    j.phase = Job::Phase::Told;
    return c.wire.talk(Json::object().set("x", x).set("say", "listed").set("items", double(items.size())).set("path", j.path));
  }
  std::vector<bool> have(items.size());
  for (const Json& r : j.ranges)
    if (!eachIn(r, items.size(), [&](size_t i) { have[i] = true; })) return end(c, x, "list");
  j.ranges.clear();
  const std::string notes = j.id + kEnding;
  bool busy = false;
  j.notes = Notes::open(setup_.notes, notes, &busy);
  if (busy) return end(c, x, "busy"); // (the computer's other program has it, on a connection it does not know to be gone yet)
  // what is known here of an earlier connection: files that are done, though the other end may not have heard it, and how much
  // of the last one is safe
  struct Known {
    std::string sha, name;
    bool done = false;
  };
  std::map<size_t, Known> known;
  std::string from, path;
  Notes::read(setup_.notes, notes, [&](const Json& line) {
    if (line.has("id")) from = line["from"].str(""), path = line["path"].str("");
    const std::optional<uint64_t> i = line["i"].isNull() ? std::nullopt : number(line["i"]);
    if (!i || *i >= items.size() || items[size_t(*i)].folder) return;
    if (line.has("way")) j.part.reset(); // (another one begins, or this one again)
    if (line.has("safe")) j.part = std::make_pair(size_t(*i), number(line["safe"]).value_or(0));
    Known& k = known[size_t(*i)];
    if (line.has("sha")) k.sha = line["sha"].str(""), k.name = line["name"].str("");
    if (line["done"].b(false)) k.done = true;
  });
  // (another device's: it is not told more, and nothing of it is touched. Or that place is another folder by now)
  if (!path.empty() && from != c.device) return end(c, x, "other");
  if (!path.empty() && path != j.path) return end(c, x, "place");
  if (j.part && (have[j.part->first] || known[j.part->first].done)) j.part.reset();
  j.taking.reset(new Taking(j.id, items, j.top));
  Taking& t = *j.taking;
  t.freeBytes = setup_.freeBytes;
  for (size_t i = 0; i < items.size(); i++) {
    if (items[i].folder) continue;
    if (have[i]) {
      t.isHere(i);
      j.done++, j.doneBytes += items[i].size;
    }
  }
  for (const auto& k : known) {
    if (have[k.first] || items[k.first].folder || k.second.sha.empty()) continue;
    bool there = k.second.done;
    if (!there) { // (it was just getting its name)
      disk::Error e;
      disk::Entry one;
      const disk::Dir in = files::step(j.top, t.wayTo(k.first), e);
      there = in && in.look(k.second.name, one) == disk::Error::None && one.kind == disk::Kind::File && one.size == items[k.first].size &&
              in.look(names::partial(j.id, uint32_t(k.first)), one) == disk::Error::Missing;
    }
    if (!there) continue;
    t.isHere(k.first);
    j.done++, j.doneBytes += items[k.first].size;
    c.wire.talk(Json::object().set("x", x).set("done", Json::array().push(double(k.first)).push(k.second.sha).push(k.second.name)));
  }
  if (j.notes && path.empty()) j.notes->add(Json::object().set("id", j.id).set("from", c.device).set("name", c.name).set("path", j.path).set("at", nowMs()));
  Wire* w = &c.wire;
  Job* job = &j;
  t.began = [this, job](size_t i, uint64_t size, int64_t modified) {
    Item& item = job->tree.items[i];
    job->bytes += size - item.size;
    item.size = size;
    item.modified = modified;
    if (job->notes) job->notes->add(Json::object().set("i", double(i)).set("way", wayOf(job->taking->wayTo(i))));
    changed();
  };
  t.safe = [this, job, w, x](size_t i, uint64_t at) {
    job->now = at;
    if (job->notes) job->notes->add(Json::object().set("i", double(i)).set("safe", text(at)));
    w->talk(Json::object().set("x", x).set("safe", Json::array().push(double(i)).push(text(at))));
    changed();
  };
  t.placing = [job](size_t i, const std::string& sha, const std::string& name) {
    if (job->notes) job->notes->add(Json::object().set("i", double(i)).set("sha", sha).set("name", name));
  };
  t.done = [this, job, w, x](size_t i, const std::string& sha, const std::string& name) {
    job->shas[i] = sha;
    job->done++, job->doneBytes += job->tree.items[i].size, job->now = 0;
    if (job->notes) job->notes->add(Json::object().set("i", double(i)).set("done", true));
    w->talk(Json::object().set("x", x).set("done", Json::array().push(double(i)).push(sha).push(name)));
    changed();
  };
  t.bad = [this, job, w, x](size_t i, const char* why, bool again) {
    job->now = 0;
    job->failed = true;
    w->talk(Json::object().set("x", x).set("bad", Json::array().push(double(i)).push(why).push(again)));
    changed();
  };
  j.phase = Job::Phase::Looking;
  again();
  changed();
}

/** What it asks for goes, the one that is partly there first. */
void Keeper::give(Caller& c, Job& j, const Json& m) {
  std::optional<Part> part;
  if (m["part"].isArray() && m["part"].size() == 3) {
    const std::optional<uint64_t> i = number(m["part"].items()[0]), at = number(m["part"].items()[1]);
    Part p;
    if (i && at && *i < j.tree.items.size() && FileHash::fromHex(m["part"].items()[2].str(""), p.sha)) {
      p.index = size_t(*i), p.length = *at;
      part = p;
    }
  }
  j.sending.reset(new Sending(j.x, j.tree));
  Job* job = &j;
  j.sending->other = [this, job](size_t i, uint64_t, int64_t) { (void)i, job->count(), changed(); };
  j.sending->sent = [this, job](size_t i, const std::string& sha) {
    job->shas[i] = sha;
    job->done++, job->doneBytes += job->tree.items[i].size;
    changed();
  };
  if (part) j.sending->goOnFrom(*part), j.sending->add(part->index);
  bool good = true;
  for (const Json& r : j.ranges)
    good = good && eachIn(r, j.tree.items.size(), [&](size_t i) {
             if (!j.tree.items[i].folder && (!part || part->index != i)) j.sending->add(i);
           });
  j.ranges.clear();
  if (!good) return end(c, j.x, "list");
  j.phase = Job::Phase::Moving;
  send(c, j);
  changed();
}

void Keeper::send(Caller& c, Job& j) {
  if (!c.wire.has(j.x)) c.wire.add(j.x, [&j](size_t piece, Wire::Next& n) { return j.sending->next(piece, n.record); });
}

bool Keeper::step(Caller& c, Job& j) {
  const uint32_t x = j.x;
  using P = Job::Phase;
  if (j.phase == P::Walking) {
    const bool all = j.walk->step(kTurnMs);
    if (j.walk->tooMany) return end(c, x, "many"), false;
    if (!all) {
      if (nowMs() - j.toldAt > kTellMs) {
        j.toldAt = nowMs();
        c.wire.talk(Json::object().set("x", x).set("found", double(j.walk->files)).set("bytes", text(j.walk->bytes)));
      }
      return true;
    }
    j.tree = std::move(j.walk->tree);
    j.count();
    Json left = Json::array();
    for (const Walk::Left& l : j.walk->left) left.push(Json::array().push(l.path).push(l.why));
    c.wire.talkAll(Json::object().set("x", x).set("more", double(j.walk->leftMore)), "left", left);
    j.walk.reset();
    j.phase = P::Told;
    c.wire.add(x, [job = &j, w = &c.wire, x, at = size_t(0)](size_t, Wire::Next& n) mutable {
      if (at >= job->tree.items.size()) {
        w->talk(Json::object().set("x", x).set("say", "listed").set("items", double(at)).set("path", job->path));
        return Sending::Step::Over;
      }
      const std::string s = Json::object().set("x", x).set("rows", rows(job->tree.items, at)).dump();
      n.stream = Bulk::Talk;
      n.record.assign(s.begin(), s.end());
      return Sending::Step::Record;
    });
    changed();
    return false;
  }
  if (j.phase == P::Looking) {
    if (!j.taking->look(kTurnMs, j.found)) return true;
    Json same = Json::array();
    for (const Taking::There& f : j.found) same.push(Json::array().push(double(f.index)).push(text(f.size)).push(double(f.modified)).push(f.why));
    j.found.clear();
    c.wire.talkAll(Json::object().set("x", x), "same", same);
    Json last = Json::object().set("x", x).set("say", "looked").set("path", j.path);
    if (const auto room = setup_.freeBytes ? setup_.freeBytes(j.top) : j.top.freeBytes()) last.set("free", text(*room));
    if (const uint64_t most = j.top.biggest()) last.set("most", text(most));
    if (j.part) last.set("part", Json::array().push(double(j.part->first)).push(text(j.part->second)));
    j.phase = P::Choice;
    c.wire.talk(last);
    return false;
  }
  if (j.phase == P::Preparing) {
    if (!j.taking->makeFolders(kTurnMs)) return true;
    Json ready = Json::object().set("x", x).set("say", "ready");
    if (j.part) {
      Part p;
      if (!j.taking->have(j.part->first, j.part->second, kTurnMs, p)) return true;
      if (p.length) ready.set("part", Json::array().push(double(p.index)).push(text(p.length)).push(FileHash::hex(p.sha)));
      j.part.reset();
    }
    j.phase = P::Moving;
    c.wire.talk(ready);
    return false;
  }
  return false;
}

void Keeper::end(Caller& c, uint32_t x, const char* why) {
  auto it = c.jobs.find(x);
  if (it == c.jobs.end()) return;
  const std::unique_ptr<Job> j = std::move(it->second);
  c.jobs.erase(it);
  c.wire.drop(x);
  if (j->taking) j->taking->close();
  if (why) c.wire.talk(Json::object().set("x", x).set("no", why));
  changed();
}

/* ------------------------------------------------ its turn */

void Keeper::again() {
  if (turning_) return;
  turning_ = true;
  loop_.post([this, alive = std::weak_ptr<bool>(alive_)] {
    if (alive.expired()) return;
    turning_ = false;
    turn();
  });
}

void Keeper::turn() {
  bool more = false;
  for (auto& kv : callers_) {
    Caller& c = *kv.second;
    std::vector<uint32_t> xs;
    for (const auto& j : c.jobs) xs.push_back(j.first);
    for (const uint32_t x : xs) {
      auto j = c.jobs.find(x);
      if (j != c.jobs.end()) more |= step(c, *j->second);
    }
    for (auto s = c.searches.begin(); s != c.searches.end();) {
      Json rows = Json::array();
      const bool all = s->second->step(kTurnMs, [&](const Way& way, const disk::Entry& one) { rows.push(rowOf(one).push(wayOf(way))); });
      c.wire.talkAll(Json::object().set("q", s->first), "rows", rows);
      if (all) c.wire.talk(Json::object().set("q", s->first).set("end", true));
      else more = true;
      s = all ? c.searches.erase(s) : std::next(s);
    }
  }
  if (more) again();
}

/* ------------------------------------------------ what its owner sees */

void Keeper::changed() {
  if (telling_) return;
  telling_ = true;
  loop_.setTimer(kTellMs, [this, alive = std::weak_ptr<bool>(alive_)] {
    if (alive.expired()) return;
    telling_ = false;
    tellApp();
  });
}

void Keeper::tellApp() {
  Json list = Json::array();
  for (const auto& c : callers_)
    for (const auto& kv : c.second->jobs) {
      const Job& j = *kv.second;
      if (j.phase != Job::Phase::Moving) continue;
      list.push(Json::object()
                    .set("id", j.id)
                    .set("device", c.second->name)
                    .set("put", j.put)
                    .set("name", j.tree.items.empty() ? "" : j.tree.items.front().name)
                    .set("path", j.path)
                    .set("files", double(j.files))
                    .set("done", double(j.done))
                    .set("bytes", text(j.bytes))
                    .set("safe", text(j.doneBytes + j.now))
                    .set("at", j.at));
    }
  tell_(Json::object().set("type", "files").set("what", "host").set("list", list));
}

/* ------------------------------------------------ what nobody came back for */

void Keeper::clean() {
  const double old = nowMs() - setup_.keepDays * 86400000;
  for (const disk::Entry& one : Notes::all(setup_.notes, kEnding)) {
    if (double(one.modified) > old) continue;
    const std::string id = one.name.substr(0, one.name.size() - (sizeof kEnding - 1));
    bool busy = false;
    for (const auto& c : callers_)
      for (const auto& j : c.second->jobs) busy = busy || j.second->id == id;
    if (!busy) removeHalf(one.name);
  }
}

/** The files that are half here of this transfer (only ours, by our name for them), then its notes. */
void Keeper::removeHalf(const std::string& notes) {
  std::string id, path;
  std::map<size_t, Way> half;
  Notes::read(setup_.notes, notes, [&](const Json& line) {
    if (line.has("id")) id = line["id"].str(""), path = line["path"].str("");
    const std::optional<uint64_t> i = line["i"].isNull() ? std::nullopt : number(line["i"]);
    if (!i) return;
    if (line["done"].b(false)) half.erase(size_t(*i));
    if (!line.has("way")) return;
    Way way;
    for (const Json& name : line["way"].items()) way.push_back(name.str(""));
    half[size_t(*i)] = way;
  });
  disk::Error e;
  const disk::Dir top = goodId(id) ? disk::Dir::open(path, e) : disk::Dir();
  for (const auto& h : half)
    if (const disk::Dir in = top ? files::step(top, h.second, e) : disk::Dir()) in.removeFile(names::partial(id, uint32_t(h.first)));
  Notes::remove(setup_.notes, notes);
}

}  // namespace ss::files
