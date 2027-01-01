#include "clip.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "clock.h"
#include "disk.h"
#include "names.h"

namespace ss::clip {

using files::Wire;

namespace {

constexpr uint8_t kRec = 5;                    // (files' own records are 1 … 4: file_move.h)
constexpr size_t kRecHead = 20;                // what, n, 0, from where, how many in all
constexpr size_t kTalkMost = 48 * 1024;        // bigger: in records
constexpr size_t kHeadMost = 4u << 20;         // … whose message (files' names) is no bigger than this
constexpr size_t kMostFiles = 5000;            // more of them are chosen in the files' own window
constexpr uint32_t kSource = 0x80000000u;      // (among the wire's sources: a transfer's numbers are small)
constexpr uint64_t kMostDots = 100u * 1000000; // a picture's

const char* const kParts[] = {"text", "html", "rtf", "picture"};

uint32_t whole(const Json& j) { // (0: none)
  const double n = j.num(0);
  return n >= 1 && n <= 4294967295.0 && n == std::floor(n) ? uint32_t(n) : 0;
}
/** What is said to the other computer. (Not named as the namespace is: Microsoft's compiler takes that one in a lambda.) */
Json word(const char* what) { return Json::object().set("clip", what); }

/** As much of it as may go: what the least is lost with goes first. False: nothing of it. */
bool trim(Content& c) {
  if (c.size() > kMost) c.rtf.clear();
  if (c.size() > kMost && !c.text.empty()) c.picture.clear();
  if (c.size() > kMost) c.html.clear();
  return c.size() <= kMost;
}

/** What came from the other computer is what it says it is: text that is text, a picture that a system may look into. */
bool sound(const Content& c) {
  if (!names::utf8(c.text) || !names::utf8(c.html) || c.text.find('\0') != std::string::npos) return false;
  if (c.picture.empty()) return true;
  static const uint8_t png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
  if (c.picture.size() < 45 || std::memcmp(c.picture.data(), png, sizeof png)) return false;
  const uint64_t w = getU32(&c.picture[16]), h = getU32(&c.picture[20]);
  return w && h && w < 65536 && h < 65536 && w * h <= kMostDots;
}

}  // namespace

Json about(const Content& c) {
  Json a = Json::object();
  if (!c.files.empty()) return a.set("kind", "files").set("count", c.files.size());
  if (c.text.empty() && !c.picture.empty()) return a.set("kind", "image").set("width", getU32(&c.picture[16])).set("height", getU32(&c.picture[20])).set("bytes", c.picture.size());
  if (c.text.empty() && c.html.empty() && c.rtf.empty()) return a.set("kind", "other");
  size_t signs = 0;
  for (const char s : c.text) signs += (uint8_t(s) & 0xC0) != 0x80;
  return a.set("kind", "text").set("signs", signs).set("lines", 1 + std::count(c.text.begin(), c.text.end(), '\n')).set("rich", !c.html.empty() || !c.rtf.empty());
}

/* ------------------------------------------------ who is there, and what is on the board's thread */

struct Clip::Link {
  Wire& wire;
  const bool keeper; // (this computer is the controlled one)
  const std::string peer, name;
  // … of the one that controls
  bool on = false, driving = false;
  std::string why;
  uint32_t base = 0;               // the last that was copied there by its own apps, of what came
  uint32_t sent = 0, settled = 0;  // ours: the last that went; that it has answered for
  uint64_t sentNumber = 0;         // … and which one that was here
  Json went;                       // (about it)
  uint32_t paste = 0, fetch = 0;   // a paste that waits; what was asked for
  bool plain = false;
  std::vector<std::string> files;  // copied here, to be pasted there
  struct Theirs {                  // copied there, while nothing newer is on this clipboard
    Json groups;
    size_t count = 0;
    uint64_t bytes = 0, number = 0; // (number: of what stands for them on it)
  };
  std::optional<Theirs> theirs;
  // … of the one that is controlled
  uint32_t got = 0, last = 0;      // the last of its contents that is done with; that came
  uint32_t waits = 0, waitsFor = 0; // its paste, for which content
  bool waitsPlain = false, apart = false; // (apart: that one's user has switched it off there)
  // what is coming in records
  uint32_t coming = 0;
  size_t total = 0;
  Bytes in;
  uint32_t source = 0;             // (what is going out in records)
  Link(Wire& w, bool k, std::string p, std::string n) : wire(w), keeper(k), peer(std::move(p)), name(std::move(n)) {}
};

/** Only touched on the board's thread: what was seen there, and what is decided there. */
struct Clip::Desk {
  std::shared_ptr<Board> board;
  // the controlled computer
  uint64_t known = 0, seen = 0; // the number of what it has told of, or written itself; of a moment ago
  uint32_t own = 1;             // how much its own apps copied (what was there at first, and while somebody was there to be told)
  int tries = 0;
  // the one that controls, by the other one: what is here at this number is no newer than what that one has; the number when
  // it was driven last; and the last of that one's own that this clipboard has seen (what is read here now is newer than that)
  std::map<std::string, uint64_t> older, left;
  std::map<std::string, uint32_t> base;
  bool is(const std::map<std::string, uint64_t>& of, const std::string& peer, uint64_t number) const {
    const auto it = of.find(peer);
    return it != of.end() && it->second == number;
  }
  /** What came from the other computer, and is still there, goes. */
  void empty(uint64_t number) {
    if (board->number() != number || !board->write(Content())) return;
    const uint64_t now = board->number();
    if (known == number) known = seen = now;
    for (auto* of : {&older, &left})
      for (auto& one : *of)
        if (one.second == number) one.second = now;
  }
};

struct Clip::Fetch { // files that were copied there on their way to a folder of ours
  std::string host, name, path; // name: of the folder that is only for these; path: of the one in it that they come into
  uint64_t number = 0;          // of what stands for them on this clipboard
  size_t count = 0, asked = 0;  // asked: how many transfers they are
  std::map<std::string, bool> ids; // … and whether each has ended well
};

struct Clip::Back { // the way back from that thread, for as long as there is somebody
  std::mutex mu;
  Loop* loop;
};

struct Clip::Quick { // what decides whether a paste may go without more ado: for any thread
  struct One {
    std::string peer;
    bool shares = false, waits = false; // there is one clipboard for the two; something is on its way there
  };
  std::mutex mu;
  std::map<int, One> all; // (by the channel)
};

Clip::Clip(Loop& loop, files::Tell tell, Setup setup, Rest rest) : loop_(loop), tell_(std::move(tell)), setup_(std::move(setup)), rest_(std::move(rest)) {
  if (!setup_.board || !setup_.onBoard) return;
  desk_ = std::make_shared<Desk>();
  desk_->board = setup_.board;
  back_ = std::make_shared<Back>();
  back_->loop = &loop_;
  quick_ = std::make_shared<Quick>();
  if (!setup_.folder.empty())
    loop_.post([this, alive = std::weak_ptr<bool>(alive_)] { // (what was left there by an app that ended)
      if (!alive.expired()) tidy(int64_t(nowMs()) - 24 * 3600 * 1000);
    });
}

Clip::~Clip() {
  loop_.cancel(timer_);
  loop_.cancel(forget_);
  if (!back_) return;
  std::lock_guard<std::mutex> lock(back_->mu);
  back_->loop = nullptr;
}

void Clip::atBoard(std::function<Then(Desk&)> work) {
  setup_.onBoard([desk = desk_, back = back_, alive = std::weak_ptr<bool>(alive_), work = std::move(work)] {
    Then then = work(*desk);
    if (!then) return;
    std::lock_guard<std::mutex> lock(back->mu);
    if (back->loop)
      back->loop->post([alive, then = std::move(then)] {
        if (!alive.expired()) then();
      });
  });
}

Clip::Link* Clip::link(int channel) {
  const auto it = links_.find(channel);
  return it == links_.end() ? nullptr : it->second.get();
}

bool Clip::usable(const Link& l) const { return desk_ && use_ && l.on; }
bool Clip::shared(const Link& l) const { return desk_ && share_ && !l.apart && l.wire.channel == driver_; }

Json Clip::of(const Link& l, const char* what) const { return Json::object().set("type", "clip").set("what", what).set(l.keeper ? "device" : "host", l.peer); }

/** What the quick way goes by is kept up. */
void Clip::note(const Link& l) {
  if (!quick_ || l.keeper) return;
  std::lock_guard<std::mutex> lock(quick_->mu);
  quick_->all[l.wire.channel] = Quick::One{l.peer, usable(l), l.sent > l.settled || l.fetch != 0};
}

void Clip::opened(Wire& wire, bool keeper, const std::string& peer, const std::string& name) {
  links_[wire.channel].reset(new Link(wire, keeper, peer, name));
  if (keeper) return tellThere(wire.channel);
  if (!use_) wire.talk(word("use").set("on", false));
  note(*links_[wire.channel]);
}

void Clip::closed(int channel) {
  Link* l = link(channel);
  if (!l) return;
  if (l->keeper) controls(channel, false);
  else if (l->paste) over(*l, false, "closed");
  if (!l->keeper && l->coming) tell_(of(*l, "came").set("kind", "broken").set("kept", false));
  if (!l->keeper && fetch_ && fetch_->host == l->peer) fetched("closed");
  links_.erase(channel);
  if (!quick_) return;
  std::lock_guard<std::mutex> lock(quick_->mu);
  quick_->all.erase(channel);
}

/** A password does not stay on a clipboard it was only sent to. */
void Clip::forgetLater(uint64_t number) {
  loop_.cancel(forget_);
  forget_ = loop_.setTimer(setup_.hiddenMs, [this, number] {
    atBoard([number](Desk& d) -> Then { return d.empty(number), nullptr; });
  });
}

void Clip::ask(const Json& r) {
  if (r["use"].isBool()) return use(r["use"].b());
  for (const auto& l : links_) {
    if (l.second->keeper) continue;
    if (!r["get"].b(false)) {
      tell_(of(*l.second, "there").set("on", l.second->on).set("why", l.second->why));
    } else if (l.second->peer == r["host"].str("") && usable(*l.second)) {
      l.second->fetch = ++n_;
      note(*l.second);
      l.second->wire.talk(word("get").set("p", l.second->fetch));
    }
  }
}

/* ------------------------------------------------ the controlled computer: who may, and what is copied here */

void Clip::share(bool on) {
  if (on == share_) return;
  share_ = on;
  for (const auto& l : links_)
    if (l.second->keeper) tellThere(l.first);
}

void Clip::controls(int channel, bool yes) {
  if (yes == (driver_ == channel)) return;
  const int before = driver_;
  driver_ = yes ? channel : driver_ == channel ? -1 : driver_;
  if (before != driver_ && link(before)) tellThere(before);
  if (yes) tellThere(channel);
}

/** Whether it may now; and from now on it is told of what is copied here. What was there before is this computer's own. */
void Clip::tellThere(int channel) {
  Link* l = link(channel);
  if (!l) return;
  loop_.cancel(timer_);
  timer_ = 0;
  if (const Link* now = link(driver_); now && shared(*now)) timer_ = loop_.setTimer(setup_.tickMs, [this] { tick(); }, true);
  const bool on = shared(*l);
  if (l->waits && !on) l->wire.talk(word("ready").set("p", std::exchange(l->waits, 0)).set("no", "closed"));
  if (!on) l->in = Bytes(), l->coming = 0;
  tell_(of(*l, "with").set("name", l->name).set("on", on));
  if (!on) return l->wire.talk(word("there").set("on", false).set("why", !desk_ ? "none" : !share_ ? "off" : l->apart ? "yours" : "control"));
  atBoard([this, channel](Desk& d) -> Then {
    d.known = d.seen = d.board->number();
    return [this, channel, own = d.own] {
      Link* l = link(channel);
      if (l && shared(*l)) l->wire.talk(word("there").set("on", true).set("n", own));
    };
  });
}

void Clip::tick() {
  const Link* l = link(driver_);
  if (ticking_ || !l || !shared(*l)) return;
  ticking_ = true;
  atBoard([this, channel = driver_](Desk& d) -> Then {
    const Then done = [this] { ticking_ = false; };
    const uint64_t now = d.board->number();
    if (now == d.known || now != d.seen) return d.seen = now, d.tries = 0, done; // (nothing; or somebody is still at it)
    auto c = std::make_shared<Content>();
    if (!d.board->mayRead(false)) c->closed = true;
    else if (!d.board->read(*c)) {
      if (++d.tries < 20) return done;
      c->other = true;
    }
    if (const uint64_t after = d.board->number(); after != now) return d.seen = after, done;
    d.known = now, d.tries = 0;
    return [this, channel, c, n = ++d.own] {
      ticking_ = false;
      copied(channel, n, c, 0);
    };
  });
}

void Clip::copied(int channel, uint32_t n, std::shared_ptr<Content> c, uint32_t p) {
  Link* l = link(channel);
  if (!l || !shared(*l)) return;
  Json h = word("set").set("n", n);
  if (p) h.set("p", p);
  if (c->files.size() > kMostFiles) {
    c->files.clear();
    return send(*l, h.set("other", true).set("why", "many"), std::make_shared<Content>());
  }
  if (!c->files.empty()) { // (told as the owner's folders go, and only of those)
    std::map<std::pair<std::string, files::Way>, Json> in;
    size_t outside = 0, folders = 0, count = 0;
    uint64_t bytes = 0;
    for (const std::string& path : c->files) {
      const files::Where w = rest_.readable ? rest_.readable(channel, path) : files::Where();
      if (w.place.empty()) {
        outside++;
        continue;
      }
      count++, folders += w.folder, bytes += w.size;
      Json& names = in[{w.place, w.way}];
      names.push(w.name);
    }
    Json groups = Json::array();
    for (auto& g : in) groups.push(Json::array().push(g.first.first).push(files::wayOf(g.first.second)).push(std::move(g.second)));
    h.set("files", groups).set("count", count).set("folders", folders).set("bytes", files::text(bytes)).set("outside", outside);
    return send(*l, h, std::make_shared<Content>());
  }
  setup_.board->fit(*c);
  const bool big = !trim(*c);
  if (c->closed || big || !c->size()) return send(*l, h.set("other", true).set("why", c->closed ? "closed" : big ? "big" : ""), std::make_shared<Content>());
  if (c->hidden) h.set("hidden", true);
  send(*l, h, c);
}

/* ------------------------------------------------ a content on its way */

void Clip::send(Link& l, Json head, std::shared_ptr<Content> c) {
  l.wire.drop(std::exchange(l.source, 0)); // (an older one that is not there yet is of no use any more)
  if (c->size() <= kTalkMost && c->picture.empty()) {
    Json m = head;
    if (!c->text.empty()) m.set("text", c->text);
    if (!c->html.empty()) m.set("html", c->html);
    if (!c->rtf.empty()) m.set("rtf", c->rtf);
    if (m.dump().size() <= kTalkMost) return l.wire.talk(m);
  }
  struct Going {
    std::shared_ptr<Content> c;
    std::string head;
    uint8_t length[4];
    std::vector<std::pair<const uint8_t*, size_t>> parts;
    size_t total = 0, at = 0;
    void add(const void* p, size_t n) {
      if (n) parts.emplace_back(static_cast<const uint8_t*>(p), n), total += n;
    }
  };
  auto g = std::make_shared<Going>();
  g->c = c;
  Json parts = Json::array();
  const std::pair<const char*, size_t> sizes[] = {{kParts[0], c->text.size()}, {kParts[1], c->html.size()}, {kParts[2], c->rtf.size()}, {kParts[3], c->picture.size()}};
  for (const auto& s : sizes)
    if (s.second) parts.push(Json::array().push(s.first).push(files::text(s.second)));
  if (c->size()) l.wire.talk(word("coming").set("n", head["n"]).set("base", head["base"]).set("p", head["p"]));
  g->head = head.set("parts", parts).dump();
  putU32(g->length, uint32_t(g->head.size()));
  g->add(g->length, 4), g->add(g->head.data(), g->head.size());
  g->add(c->text.data(), c->text.size()), g->add(c->html.data(), c->html.size()), g->add(c->rtf.data(), c->rtf.size()), g->add(c->picture.data(), c->picture.size());
  const uint32_t n = whole(head["n"]);
  l.source = kSource | (n & ~kSource);
  l.wire.add(l.source, [g, n](size_t piece, Wire::Next& next) {
    if (g->at == g->total) return files::Sending::Step::Over;
    const size_t k = std::min(std::clamp(piece, files::kPieceLeast, files::kPieceMost), g->total - g->at);
    Bytes r(kRecHead + k);
    r[0] = kRec;
    putU32(&r[4], n), putU32(&r[12], uint32_t(g->at)), putU32(&r[16], uint32_t(g->total));
    size_t skip = g->at, to = 0;
    for (const auto& p : g->parts) {
      if (skip >= p.second) {
        skip -= p.second;
        continue;
      }
      const size_t some = std::min(p.second - skip, k - to);
      std::memcpy(&r[kRecHead + to], p.first + skip, some);
      to += some, skip = 0;
      if (to == k) break;
    }
    g->at += k;
    next.stream = Bulk::Data;
    next.record = std::move(r);
    return files::Sending::Step::Record;
  });
}

void Clip::came(int channel, const Bytes& r) {
  Link* l = link(channel);
  if (!l || r.size() <= kRecHead || (getU32(r.data()) & 0xFFFFFF) || getU32(&r[8])) return;
  auto drop = [&] { l->in = Bytes(), l->coming = 0; };
  if (l->keeper ? !shared(*l) : !usable(*l)) return drop();
  const uint32_t n = getU32(&r[4]);
  const size_t at = getU32(&r[12]), total = getU32(&r[16]), k = r.size() - kRecHead;
  if (!at) {
    drop();
    if (total < 6 || total > kMost + kHeadMost) return;
    l->coming = n, l->total = total;
    l->in.reserve(total);
  }
  if (!l->coming || n != l->coming || total != l->total || at != l->in.size() || k > total - at) return drop();
  l->in.insert(l->in.end(), r.begin() + kRecHead, r.end());
  if (l->in.size() < total) return;
  const Bytes in = std::move(l->in);
  drop();
  const size_t length = getU32(in.data());
  if (length > kHeadMost || 4 + length > total) return;
  const Json head = Json::parse(std::string(reinterpret_cast<const char*>(&in[4]), length));
  if (whole(head["n"]) != n) return;
  auto c = std::make_shared<Content>();
  size_t from = 4 + length;
  for (const Json& part : head["parts"].items()) {
    const std::string name = part.items().empty() ? "" : part.items()[0].str("");
    const uint64_t size = part.size() > 1 ? files::number(part.items()[1]).value_or(0) : 0;
    if (!size || size > total - from) return;
    const char* p = reinterpret_cast<const char*>(&in[from]);
    if (name == kParts[0]) c->text.assign(p, size);
    else if (name == kParts[1]) c->html.assign(p, size);
    else if (name == kParts[2]) c->rtf.assign(p, size);
    else if (name == kParts[3]) c->picture.assign(p, p + size);
    from += size;
  }
  if (from != total) return;
  arrived(*l, head, c);
}

/** All of one is here. */
void Clip::arrived(Link& l, const Json& head, std::shared_ptr<Content> c) {
  const int channel = l.wire.channel;
  const uint32_t n = whole(head["n"]);
  c->hidden = head["hidden"].b(false);
  const bool good = n && c->size() <= kMost && sound(*c);
  if (l.keeper) {
    if (!shared(l)) return l.wire.talk(word("no").set("n", n).set("why", "closed"));
    if (n <= l.last) return;
    l.last = n;
    auto answered = [this, channel, n](const std::string& no) {
      Link* l = link(channel);
      if (!l) return;
      l->got = std::max(l->got, n);
      l->wire.talk(no.empty() ? word("have").set("n", n) : word("no").set("n", n).set("why", no));
      if (!l->waits || l->waitsFor > l->got) return;
      // (what is there now is newer: that is pasted. Something else in its place is not)
      if (no.empty() || no == "newer") answer(*l);
      else l->wire.talk(word("ready").set("p", std::exchange(l->waits, 0)).set("no", no));
    };
    if (!good || !c->size()) return answered("rules");
    setup_.board->unfit(*c);
    return atBoard([this, answered, c, base = whole(head["base"])](Desk& d) -> Then {
      // (something was copied here meanwhile: that is the newer one)
      if (base != d.own || d.board->number() != d.known) return [answered] { answered("newer"); };
      const bool ok = d.board->write(*c);
      d.known = d.seen = d.board->number();
      return [this, answered, ok, hidden = c->hidden, number = d.known] {
        if (ok && hidden) forgetLater(number);
        answered(ok ? "" : "board");
      };
    });
  }
  const uint32_t p = whole(head["p"]);
  const bool asked = p && p == l.fetch;
  if (!good || (n <= l.base && !asked)) return;
  l.base = std::max(l.base, n);
  if (asked) l.fetch = 0;
  note(l);
  if (!usable(l)) { // (what is copied here from now on is newer than that all the same)
    if (desk_) atBoard([n, peer = l.peer](Desk& d) -> Then { return d.base[peer] = n, nullptr; });
    return;
  }
  Json e = of(l, "came");
  const bool files = head["files"].isArray(), other = !files && !c->size();
  l.theirs.reset();
  if (files) {
    e.set("kind", "files");
    for (const char* key : {"files", "count", "folders", "bytes", "outside"}) e.set(key, head[key]);
    c = std::make_shared<Content>();
    c->sign = true;
  } else {
    const Json what = about(*c);
    for (const auto& f : what.fields()) e.set(f.first, f.second);
    if (other) e.set("why", head["why"].str(""));
  }
  if (asked) e.set("asked", true);
  setup_.board->unfit(*c);
  atBoard([this, channel, c, e, n, asked, other, peer = l.peer, driving = l.driving](Desk& d) -> Then {
    d.base[peer] = n;
    bool kept = asked || driving || d.is(d.left, peer, d.board->number()); // (else something was copied here since: that is newer)
    if (kept) {
      if (!other) kept = d.board->write(*c);
      d.older[peer] = d.left[peer] = d.board->number();
    }
    return [this, channel, e, kept, hidden = c->hidden, number = d.board->number()] {
      if (kept && hidden) forgetLater(number);
      tell_(Json(e).set("kept", kept));
      Link* l = link(channel);
      if (!l || !kept || !e["files"].isArray()) return;
      l->theirs = Link::Theirs{e["files"], size_t(whole(e["count"])), files::number(e["bytes"]).value_or(0), number};
      if (!l->driving) fetch(*l);
    };
  });
}

/** A big one is on its way: what was there before is not pasted in its place meanwhile. */
void Clip::coming(Link& l, uint32_t n, uint32_t base) {
  if (l.keeper) {
    if (!shared(l) || n <= l.last) return;
    return atBoard([base](Desk& d) -> Then {
      if (base != d.own || d.board->number() != d.known) return nullptr;
      d.board->write(Content());
      d.known = d.seen = d.board->number();
      return nullptr;
    });
  }
  if (!usable(l) || n <= l.base) return;
  atBoard([peer = l.peer, driving = l.driving](Desk& d) -> Then {
    if (!driving && !d.is(d.left, peer, d.board->number())) return nullptr;
    d.board->write(Content());
    d.older[peer] = d.left[peer] = d.board->number();
    return nullptr;
  });
}

/* ------------------------------------------------ what is said */

void Clip::said(int channel, const Json& m) {
  Link* l = link(channel);
  if (!l) return;
  const std::string what = m["clip"].str("");
  const uint32_t n = whole(m["n"]), p = whole(m["p"]);
  if (what == "set") {
    auto c = std::make_shared<Content>();
    c->text = m["text"].str(""), c->html = m["html"].str(""), c->rtf = m["rtf"].str("");
    if (n > l->coming) l->in = Bytes(), l->coming = 0; // (an older one, half here)
    return arrived(*l, m, c);
  }
  if (what == "coming") return coming(*l, n, whole(m["base"]));
  if (l->keeper) {
    if (what == "use") {
      l->apart = !m["on"].b(true);
      return tellThere(channel);
    }
    if (what == "paste") {
      if (!p) return;
      if (!shared(*l)) return l->wire.talk(word("ready").set("p", p).set("no", "closed"));
      l->waits = p, l->waitsFor = n, l->waitsPlain = m["plain"].b(false);
      if (n <= l->got) answer(*l);
    } else if (what == "into") {
      auto say = [this, channel, p](Json m) {
        if (Link* l = link(channel)) l->wire.talk(m.set("p", p));
      };
      if (!shared(*l)) return say(word("into").set("no", "closed"));
      atBoard([this, say, channel](Desk& d) -> Then {
        return [this, say, channel, path = d.board->front()] {
          files::Where in;
          const char* no = path.empty() ? "front" : rest_.writable ? rest_.writable(channel, path, in) : "off";
          Json m = word("into").set("name", in.name);
          say(*no ? m.set("no", no) : m.set("place", in.place).set("way", files::wayOf(in.way)));
        };
      });
    } else if (what == "get") {
      if (!shared(*l)) return;
      atBoard([this, channel, p](Desk& d) -> Then {
        auto c = std::make_shared<Content>();
        const uint64_t now = d.board->number();
        if (!d.board->mayRead(true)) c->closed = true;
        else if (!d.board->read(*c)) c->other = true;
        if (now != d.known) d.own++;
        d.known = d.seen = now;
        return [this, channel, c, p, own = d.own] { copied(channel, own, c, p); };
      });
    }
    return;
  }
  if (what == "there") {
    l->on = m["on"].b(false), l->why = m["why"].str("");
    if (l->on) {
      l->base = n, l->settled = l->sent; // (what was on its way before is lost: it goes again)
      if (desk_) atBoard([peer = l->peer, n](Desk& d) -> Then { return d.base[peer] = n, nullptr; });
    }
    note(*l);
    if (!l->on && l->paste) over(*l, false, "closed");
    if (l->why == "off" && fetch_ && fetch_->host == l->peer) fetched("closed"); // (given back, or only another window's: it goes on)
    tell_(of(*l, "there").set("on", l->on).set("why", l->why));
    if (l->on && l->driving) driving(channel, true);
  } else if (what == "have" || what == "no") {
    settled(*l, n, what == "no" ? m["why"].str("rules") : "");
  } else if (what == "ready") {
    if (p && p == l->paste) over(*l, !m.has("no"), m["no"].str(""));
  } else if (what == "into") {
    if (!p || p != l->paste) return;
    Json e = of(*l, "into").set("kind", "files").set("count", l->files.size()).set("name", m["name"].str(""));
    if (m.has("no")) e.set("no", m["no"].str(""));
    else {
      files::Where to;
      to.place = m["place"].str(""), to.name = m["name"].str("");
      for (const Json& one : m["way"].items()) to.way.push_back(one.str(""));
      if (rest_.put) rest_.put(l->peer, l->files, to);
    }
    tell_(e);
    over(*l, false, "files");
  }
}

/** What the paste waited for is there. */
void Clip::answer(Link& l) {
  const int channel = l.wire.channel;
  const uint32_t p = std::exchange(l.waits, 0);
  if (!l.waitsPlain) return l.wire.talk(word("ready").set("p", p));
  atBoard([this, channel, p](Desk& d) -> Then { // … only as text
    auto c = std::make_shared<Content>();
    const uint64_t now = d.board->number();
    const char* no = !d.board->mayRead(true) ? "closed" : !d.board->read(*c) ? "board" : c->text.empty() ? "notext" : "";
    auto say = [this, channel, p](const char* no) {
      Link* l = link(channel);
      if (!l) return;
      Json m = word("ready").set("p", p);
      l->wire.talk(*no ? m.set("no", no) : m);
    };
    if (*no) return [say, no] { say(no); };
    const bool own = now != d.known; // (copied here just now, and not told yet)
    Content only;
    only.text = c->text, only.hidden = c->hidden;
    if (!d.board->write(only)) no = "board";
    d.known = d.seen = d.board->number();
    if (own) d.own++;
    return [this, say, no, own, channel, c, n = d.own] {
      if (own) copied(channel, n, c, 0);
      say(no);
    };
  });
}

/* ------------------------------------------------ the one that controls */

void Clip::use(bool on) {
  if (on == use_) return;
  use_ = on;
  for (const auto& one : links_) {
    Link& l = *one.second;
    if (l.keeper) continue;
    l.wire.talk(word("use").set("on", on));
    l.on = false, l.why = "yours"; // (until it answers)
    note(l);
    if (l.paste) over(l, true);
    if (!on && fetch_ && fetch_->host == l.peer) fetched("closed");
    tell_(of(l, "there").set("on", false).set("why", l.why));
  }
}

void Clip::driving(int channel, bool yes) {
  Link* l = link(channel);
  if (!l || l->keeper) return;
  l->driving = yes;
  if (!yes && desk_) {
    atBoard([peer = l->peer](Desk& d) -> Then { return d.left[peer] = d.board->number(), nullptr; });
    return fetch(*l);
  }
  if (!yes || !usable(*l)) return;
  look(*l, false, [this](Link& l, Look what) {
    if (what == Look::Files) tell_(of(l, "here").set("kind", "files").set("count", l.files.size()));
  });
}

/** What was seen at the board, for the loop's own thread. */
Clip::Then Clip::seen(int channel, Seen then, Look what) {
  return [this, channel, then, what] {
    if (Link* l = link(channel)) then(*l, what);
  };
}

void Clip::look(Link& l, bool pressed, Seen then) {
  std::optional<uint64_t> going;
  if (l.sent > l.settled) going = l.sentNumber;
  atBoard([this, channel = l.wire.channel, peer = l.peer, pressed, then, going](Desk& d) -> Then {
    const uint64_t now = d.board->number();
    if (d.is(d.older, peer, now)) return seen(channel, then, Look::Same);
    if (going && *going == now) return seen(channel, then, Look::Going);
    if (!d.board->mayRead(pressed)) return seen(channel, then, Look::Closed);
    auto c = std::make_shared<Content>();
    if (!d.board->read(*c)) return seen(channel, then, Look::Closed);
    return [this, channel, now, base = d.base[peer], c, pressed, then] {
      if (Link* l = link(channel)) taken(*l, now, base, c, pressed, then);
    };
  });
}

void Clip::taken(Link& l, uint64_t number, uint32_t base, std::shared_ptr<Content> c, bool pressed, const Seen& then) {
  if (!usable(l)) return then(l, Look::Nothing);
  if (!c->files.empty()) return l.files = c->files, then(l, Look::Files);
  if (c->closed) return then(l, Look::Closed);
  if (c->hidden && !pressed) return then(l, Look::Hidden);
  setup_.board->fit(*c);
  if (!trim(*c)) return then(l, Look::Big);
  if (!c->size()) return then(l, c->other ? Look::Other : Look::Nothing);
  l.sent = ++n_, l.sentNumber = number, l.went = about(*c);
  note(l);
  Json h = word("set").set("n", l.sent).set("base", base);
  if (c->hidden) h.set("hidden", true);
  send(l, h, c);
  then(l, Look::New);
}

void Clip::settled(Link& l, uint32_t n, const std::string& no) {
  if (n <= l.settled || n > l.sent) return;
  l.settled = n;
  note(l);
  if (n != l.sent) return;
  if (no.empty() || no == "newer")
    atBoard([peer = l.peer, number = l.sentNumber](Desk& d) -> Then {
      if (d.board->number() == number) d.older[peer] = number;
      return nullptr;
    });
  Json e = of(l, "went");
  for (const auto& f : l.went.fields()) e.set(f.first, f.second);
  if (!no.empty()) e.set("no", no);
  tell_(e);
}

void Clip::paste(int channel, uint32_t p, bool plain) {
  if (!p || !rest_.pasted) return;
  Quick::One l;
  if (quick_) {
    std::lock_guard<std::mutex> lock(quick_->mu);
    const auto it = quick_->all.find(channel);
    if (it != quick_->all.end()) l = it->second;
  }
  if (!l.shares) return rest_.pasted(channel, p, true, ""); // (each computer has its own clipboard: a paste is the other one's business)
  const auto slowly = [this, channel, p, plain, back = back_, alive = std::weak_ptr<bool>(alive_)] {
    std::lock_guard<std::mutex> lock(back->mu);
    if (back->loop)
      back->loop->post([=] {
        if (!alive.expired()) pasteSlowly(channel, p, plain);
      });
  };
  if (plain || l.waits) return slowly();
  setup_.onBoard([desk = desk_, back = back_, peer = l.peer, pasted = rest_.pasted, channel, p, slowly] {
    if (!desk->is(desk->older, peer, desk->board->number())) return slowly();
    std::lock_guard<std::mutex> lock(back->mu); // (it has all there is)
    if (back->loop) pasted(channel, p, true, "");
  });
}

void Clip::pasteSlowly(int channel, uint32_t p, bool plain) {
  Link* l = link(channel);
  if (!l || l->keeper) return;
  if (l->paste) over(*l, false, "again");
  l->paste = p, l->plain = plain;
  if (!usable(*l)) return over(*l, true);
  look(*l, true, [this, p](Link& l, Look what) {
    if (l.paste != p) return;
    switch (what) {
      case Look::Closed: return over(l, false, "closed-here");
      case Look::Big: return over(l, false, "big");
      case Look::Other: return over(l, false, "other"); // (what is there is older than that)
      case Look::Files: return l.wire.talk(word("into").set("p", p).set("count", l.files.size()));
      default: break;
    }
    if (!l.plain && l.settled >= l.sent) return over(l, true); // (it has all there is)
    l.wire.talk(word("paste").set("p", p).set("n", l.sent > l.settled ? l.sent : 0).set("plain", l.plain));
  });
}

/* ------------------------------------------------ files that were copied there, for this computer's own file manager */

namespace {
constexpr char kOurs[] = "paste", kShown[] = "V\xC3\xA1g\xC3\xB3lap"; // (the second one its user sees, as where they went)

/** A folder of ours with all that is in it. A link is taken off, not followed. */
void clear(const disk::Dir& in, const std::string& name, int deep = 0) {
  disk::Error e = disk::Error::None;
  if (deep < 100) {
    std::vector<disk::Entry> all;
    const disk::Dir d = in.folder(name, e);
    if (!d) return;
    d.list([&](const disk::Entry& x) { return all.push_back(x), true; });
    for (const disk::Entry& x : all) {
      if (x.kind == disk::Kind::Folder) clear(d, x.name, deep + 1);
      else d.removeFile(x.name);
    }
  }
  in.removeFolder(name);
}
}  // namespace

/** … and nobody will paste them any more. (The one that is on its way is never old.) */
void Clip::tidy(int64_t olderThan) {
  disk::Error e = disk::Error::None;
  const disk::Dir all = disk::Dir::open(setup_.folder, e), ours = all ? all.folder(kOurs, e) : disk::Dir();
  if (!ours) return;
  std::vector<std::string> old;
  ours.list([&](const disk::Entry& x) {
    if (x.kind == disk::Kind::Folder && x.modified < olderThan && (!fetch_ || x.name != fetch_->name)) old.push_back(x.name);
    return true;
  });
  for (const std::string& name : old) clear(ours, name);
}

/** Its user turns to this computer: a few small ones may be pasted here now. */
void Clip::fetch(Link& l) {
  if (!l.theirs || !rest_.get || setup_.folder.empty() || !usable(l)) return;
  const Link::Theirs t = *std::exchange(l.theirs, std::nullopt);
  if (!t.count || t.bytes > kFetchMost) return;
  if (fetch_) fetched("newer");
  disk::Error e = disk::Error::None;
  std::unique_ptr<Fetch> f(new Fetch);
  f->host = l.peer, f->name = files::randomHex(8), f->number = t.number, f->count = t.count;
  const disk::Dir all = disk::Dir::open(setup_.folder, e), ours = all ? all.makeFolder(kOurs, e) : disk::Dir();
  const disk::Dir one = ours ? ours.makeFolder(f->name, e) : disk::Dir(), in = one ? one.makeFolder(kShown, e) : disk::Dir();
  if (!in) return;
  f->path = in.path();
  std::vector<Json> groups;
  for (const Json& g : t.groups.items())
    if (g.size() == 3) groups.push_back(g);
  f->asked = groups.size();
  fetch_ = std::move(f);
  const std::string to = fetch_->path;
  for (const Json& g : groups) rest_.get(l.peer, g.items()[2], g.items()[0].str(""), g.items()[1], to);
}

void Clip::told(const Json& e) {
  if (!fetch_ || e["type"].str("") != "files") return;
  const std::string what = e["what"].str("");
  const char* no = "";
  if (what == "made" && e["ask"].str("") == "paste") {
    fetch_->ids[e["id"].str("")] = false;
  } else if (what == "refused" && e["ask"].str("") == "paste") {
    no = "failed";
  } else if (what == "transfers" && !fetch_->ids.empty()) {
    for (const Json& t : e["list"].items()) {
      const auto it = fetch_->ids.find(t["id"].str(""));
      if (it == fetch_->ids.end()) continue;
      const std::string state = t["state"].str("");
      it->second = state == "done";
      if (files::number(t["bytes"]).value_or(0) > kFetchMost) no = "big"; // (a folder: how much is in it, is known only now)
      else if (state == "failed" || state == "cancelled" || state == "paused" || state == "asking") no = "failed";
    }
  }
  bool all = fetch_->ids.size() == fetch_->asked;
  for (const auto& one : fetch_->ids) all = all && one.second;
  if (*no || all) // (not from within what tells it)
    loop_.post([this, no = std::string(no), name = fetch_->name, alive = std::weak_ptr<bool>(alive_)] {
      if (!alive.expired() && fetch_ && fetch_->name == name) fetched(no);
    });
}

/** They are all here – or they are not going to be. */
void Clip::fetched(const std::string& no) {
  const std::shared_ptr<Fetch> f = std::move(fetch_);
  auto over = [this, f](const std::string& no) {
    if (!no.empty()) {
      disk::Error e = disk::Error::None;
      const disk::Dir all = disk::Dir::open(setup_.folder, e), ours = all ? all.folder(kOurs, e) : disk::Dir();
      if (ours) clear(ours, f->name);
    }
    Json m = Json::object().set("type", "clip").set("what", "fetched").set("host", f->host).set("kind", "files").set("count", f->count);
    tell_(no.empty() ? m : m.set("no", no));
  };
  if (!no.empty()) {
    for (const auto& one : f->ids)
      if (!one.second && rest_.drop) rest_.drop(one.first);
    return over(no);
  }
  auto c = std::make_shared<Content>();
  disk::Error e = disk::Error::None;
#ifdef _WIN32
  constexpr char kIn = '\\';
#else
  constexpr char kIn = '/';
#endif
  if (const disk::Dir in = disk::Dir::open(f->path, e)) in.list([&](const disk::Entry& x) { return c->files.push_back(f->path + kIn + x.name), true; });
  std::sort(c->files.begin(), c->files.end());
  if (c->files.empty()) return over("failed");
  atBoard([c, f, over](Desk& d) -> Then {
    // (something else was copied meanwhile: that is what is pasted)
    std::string no = d.board->number() != f->number ? "newer" : d.board->write(*c) ? "" : "board";
    if (no.empty()) {
      const uint64_t now = d.board->number();
      for (auto* of : {&d.older, &d.left})
        for (auto& one : *of)
          if (one.second == f->number) one.second = now;
      if (d.known == f->number) d.known = d.seen = now;
    }
    return [over, no] { over(no); };
  });
  tidy(int64_t(nowMs()) - 3600 * 1000);
}

void Clip::pasteOver(int channel, uint32_t p) {
  Link* l = link(channel);
  if (l && l->paste == p) l->paste = 0;
}

void Clip::over(Link& l, bool go, const std::string& why) {
  const uint32_t p = std::exchange(l.paste, 0);
  if (p && rest_.pasted) rest_.pasted(l.wire.channel, p, go, why);
}

}  // namespace ss::clip
