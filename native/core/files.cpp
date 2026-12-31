#include "files.h"

#include <algorithm>
#include <cmath>

#include "clock.h"
#include "crypto.h"
#include "names.h"

namespace ss::files {

namespace {

// how much is given to the connection beforehand: what it carries in a quarter of a second
constexpr size_t kAheadLeast = 256 * 1024, kAheadMost = 4u << 20;
constexpr double kTurnMs = 6;           // so long at a time, then somebody else has a turn on this thread
constexpr double kNotesFlushMs = 2000;
constexpr size_t kMostFound = 2000;     // (nobody reads more of a search's results)

Bytes bytesOf(const std::string& s) { return Bytes(s.begin(), s.end()); }

}  // namespace

std::string randomHex(size_t bytes) {
  Bytes b(bytes);
  randomBytes(b.data(), b.size());
  return toHex(b.data(), b.size());
}

/* ------------------------------------------------ a wire */

void Wire::write(Bulk::Stream stream, Bytes record) {
  written_ += record.size() + 4;
  out_.write(channel, stream, std::move(record));
}

void Wire::talk(const Json& message) { write(Bulk::Talk, bytesOf(message.dump())); }

void Wire::talkAll(const Json& message, const char* key, const Json& rows) {
  const auto& all = rows.items();
  for (size_t at = 0; at < all.size();) {
    Json some = Json::array();
    for (size_t bytes = 0; at < all.size(); at++) {
      bytes += all[at].dump().size() + 1;
      if (bytes > kRowsBytes && some.size()) break;
      some.push(all[at]);
    }
    Json one = Json::object();
    for (const auto& f : message.fields()) one.set(f.first, f.second);
    talk(one.set(key, some));
  }
}

void Wire::add(uint32_t x, Source source) {
  sources_[x] = std::make_shared<Source>(std::move(source));
  again(); // (whoever adds it is in the middle of something)
}

void Wire::came(Bytes record) {
  in_.push_back(std::move(record));
  again();
}

/** Goes on when all that came meanwhile was looked at. */
void Wire::again() {
  if (again_) return;
  again_ = true;
  loop_.post([this, alive = std::weak_ptr<bool>(alive_)] {
    if (alive.expired()) return;
    again_ = false;
    turn();
  });
}

void Wire::turn() {
  const double until = nowMs() + kTurnMs;
  while (!in_.empty()) {
    const Bytes record = std::move(in_.front());
    in_.pop_front();
    take(record);
    out_.release(channel, record.size());
    if (nowMs() >= until) break;
  }
  if (!in_.empty()) again();
  pump();
}

void Wire::takeRest() {
  for (const double until = nowMs() + 250; !in_.empty() && nowMs() < until; in_.pop_front()) take(Bytes(std::move(in_.front())));
  in_.clear();
}

void Wire::pump() {
  const double until = nowMs() + kTurnMs;
  const size_t most = std::clamp(size_t(rate_ * 250), kAheadLeast, kAheadMost);
  const size_t piece = std::clamp(size_t(rate_ * 50), kPieceLeast, kPieceMost);
  while (!sources_.empty() && written_ - gone_ < most) {
    if (nowMs() >= until) return again();
    auto it = sources_.upper_bound(last_); // (each its turn: a small transfer does not wait for a big one's end)
    if (it == sources_.end()) it = sources_.begin();
    last_ = it->first;
    const std::shared_ptr<Source> source = it->second;
    Next next;
    const Sending::Step s = (*source)(piece, next);
    if (s == Sending::Step::Record) write(next.stream, std::move(next.record));
    if (s != Sending::Step::Over) continue;
    it = sources_.find(last_);
    if (it != sources_.end() && it->second == source) sources_.erase(it);
  }
  if (sources_.empty()) {
    flowing_ = false;
  } else if (!asked_) {
    asked_ = true;
    out_.askRoom(channel, most / 2);
  }
}

void Wire::room(uint64_t gone) {
  gone = std::min(gone, written_);
  const double now = nowMs();
  if (flowing_ && now > goneAt_ + 0.5) {
    const double rate = double(gone - gone_) / (now - goneAt_);
    rate_ = rate_ > 0 ? rate_ * 0.7 + rate * 0.3 : rate;
  }
  gone_ = gone;
  goneAt_ = now;
  flowing_ = true;
  asked_ = false;
  pump();
}

/* ------------------------------------------------ notes */

namespace {
disk::Dir notesFolder(const std::string& folder) {
  disk::Error e;
  if (folder.empty()) return disk::Dir();
  disk::Dir d = disk::Dir::open(folder, e);
  std::string in, name;
  if (!d && disk::split(folder, in, name)) d = disk::Dir::open(in, e).makeFolder(name, e);
  return d;
}
}  // namespace

std::unique_ptr<Notes> Notes::open(const std::string& folder, const std::string& name, bool* busy) {
  const disk::Dir d = notesFolder(folder);
  if (!d) return nullptr;
  disk::Error e;
  std::unique_ptr<Notes> n(new Notes);
  n->file_ = d.reopen(name, e);
  if (e == disk::Error::Missing) n->file_ = d.create(name, e);
  if (busy) *busy = e == disk::Error::Busy;
  disk::Entry there;
  if (!n->file_ || !n->file_.look(there)) return nullptr;
  n->at_ = there.size;
  uint8_t last = '\n';
  if (n->at_ && n->file_.read(&last, 1, n->at_ - 1) == 1 && last != '\n') { // (the app ended in the middle of a line)
    const uint8_t end = '\n';
    if (n->file_.write(&end, 1, n->at_)) n->at_++;
  }
  return n;
}

void Notes::add(const Json& line, bool now) {
  const std::string s = line.dump() + "\n";
  // (when it cannot be written, the transfer goes on; only a later start knows less of it)
  if (file_.write(reinterpret_cast<const uint8_t*>(s.data()), s.size(), at_)) at_ += s.size();
  if (!now && nowMs() - flushedAt_ < kNotesFlushMs) return;
  file_.flush();
  flushedAt_ = nowMs();
}

bool Notes::read(const std::string& folder, const std::string& name, const std::function<void(const Json&)>& each) {
  disk::Error e;
  const disk::Dir d = disk::Dir::open(folder, e);
  disk::File f = d ? d.read(name, e) : disk::File();
  if (!f) return false;
  std::string rest;
  Bytes b(256 * 1024);
  uint64_t at = 0;
  for (long long n; (n = f.read(b.data(), b.size(), at)) > 0; at += uint64_t(n)) {
    rest.append(reinterpret_cast<const char*>(b.data()), size_t(n));
    size_t from = 0;
    for (size_t to; (to = rest.find('\n', from)) != std::string::npos; from = to + 1) {
      const Json line = Json::parse(rest.substr(from, to - from));
      if (!line.isNull()) each(line);
    }
    rest.erase(0, from);
    if (rest.size() > (64u << 20)) return true; // (not ours)
  }
  return true;
}

Json Notes::last(const std::string& folder, const std::string& name) {
  disk::Error e;
  const disk::Dir d = disk::Dir::open(folder, e);
  disk::File f = d ? d.read(name, e) : disk::File();
  disk::Entry there;
  if (!f || !f.look(there)) return Json();
  std::string end(size_t(std::min<uint64_t>(there.size, 256 * 1024)), '\0');
  if (f.read(reinterpret_cast<uint8_t*>(&end[0]), end.size(), there.size - end.size()) != (long long)end.size()) return Json();
  while (!end.empty()) {
    const size_t to = end.rfind('\n');
    if (to == std::string::npos) return Json();
    const size_t from = to ? end.rfind('\n', to - 1) : std::string::npos;
    const Json line = Json::parse(end.substr(from == std::string::npos ? 0 : from + 1, to - (from == std::string::npos ? 0 : from + 1)));
    if (!line.isNull() || from == std::string::npos) return line;
    end.resize(from + 1);
  }
  return Json();
}

std::vector<disk::Entry> Notes::all(const std::string& folder, const std::string& ending) {
  std::vector<disk::Entry> found;
  disk::Error e;
  const disk::Dir d = folder.empty() ? disk::Dir() : disk::Dir::open(folder, e);
  if (d)
    d.list([&](const disk::Entry& one) {
      const std::string& n = one.name;
      if (one.kind == disk::Kind::File && n.size() > ending.size() && n.compare(n.size() - ending.size(), ending.size(), ending) == 0) found.push_back(one);
      return found.size() < 10000;
    });
  return found;
}

void Notes::remove(const std::string& folder, const std::string& name) {
  disk::Error e;
  if (const disk::Dir d = folder.empty() ? disk::Dir() : disk::Dir::open(folder, e)) d.removeFile(name);
}

bool Notes::rename(const std::string& folder, const std::string& from, const std::string& to) {
  disk::Error e;
  const disk::Dir d = folder.empty() ? disk::Dir() : disk::Dir::open(folder, e);
  return d && d.place(from, to, true) == disk::Error::None;
}

/* ------------------------------------------------ folders */

Json rowOf(const disk::Entry& e) {
  const char* kind = e.kind == disk::Kind::Folder ? "d" : e.kind == disk::Kind::File ? (e.runs ? "x" : "f") : e.kind == disk::Kind::Link ? "l" : "o";
  return Json::array().push(e.name).push(kind).push(text(e.size)).push(double(e.modified)).push(e.hidden);
}

Json wayOf(const Way& way) {
  Json a = Json::array();
  for (const std::string& name : way) a.push(name);
  return a;
}

disk::Dir step(disk::Dir from, const Way& way, disk::Error& e) {
  e = from ? disk::Error::None : disk::Error::Missing;
  for (const std::string& name : way) {
    if (e != disk::Error::None) break;
    from = from.folder(name, e);
  }
  return e == disk::Error::None ? from : disk::Dir();
}

bool below(const std::string& path, const std::string& top, Way& way) {
  constexpr bool windows = names::here() == names::System::Windows;
  auto cut = [&](const std::string& s) {
    Way all;
    std::string one;
    for (const char c : s + "/") {
      if (c != '/' && !(windows && c == '\\')) {
        one += c;
      } else if (!one.empty()) {
        all.push_back(std::move(one));
        one.clear();
      }
    }
    return all;
  };
  const Way p = cut(path), t = cut(top);
  if (path.empty() || top.empty() || p.size() < t.size()) return false;
  for (size_t i = 0; i < t.size(); i++)
    if (windows ? names::lowered(p[i]) != names::lowered(t[i]) : p[i] != t[i]) return false;
  way.assign(p.begin() + long(t.size()), p.end());
  return true;
}

Search::Search(disk::Dir top, const std::string& text, bool hidden) : top_(std::move(top)), text_(names::folded(text)), hidden_(hidden) { next_.push_back({}); }

bool Search::step(double ms, const std::function<void(const Way&, const disk::Entry&)>& found) {
  const double until = nowMs() + ms;
  while (!next_.empty() && found_ < kMostFound) {
    if (nowMs() >= until) return false;
    const Way way = std::move(next_.front());
    next_.pop_front();
    disk::Error e;
    const disk::Dir here = files::step(top_, way, e);
    if (e != disk::Error::None) continue;
    std::vector<disk::Entry> all;
    here.list([&](const disk::Entry& one) { return all.push_back(one), all.size() < kMostItems; });
    for (const disk::Entry& one : all) {
      if ((one.hidden && !hidden_) || names::isPartial(one.name) || one.kind == disk::Kind::Other) continue;
      if (names::folded(one.name).find(text_) != std::string::npos && found_++ < kMostFound) found(way, one);
      if (one.kind != disk::Kind::Folder || way.size() >= 100 || next_.size() >= kMostItems) continue;
      next_.push_back(way);
      next_.back().push_back(one.name);
    }
  }
  return true;
}

/* ------------------------------------------------ rows of numbers */

Json ranges(size_t n, const std::function<bool(size_t)>& has) {
  Json all = Json::array();
  for (size_t i = 0; i < n; i++) {
    if (!has(i)) continue;
    const size_t from = i;
    while (i + 1 < n && has(i + 1)) i++;
    all.push(Json::array().push(double(from)).push(double(i)));
  }
  return all;
}

bool eachIn(const Json& ranges, size_t n, const std::function<void(size_t)>& each) {
  if (!ranges.isArray()) return false;
  double before = -1;
  for (const Json& r : ranges.items()) {
    if (!r.isArray() || r.size() != 2) return false;
    const double from = r.items()[0].num(-1), to = r.items()[1].num(-1);
    if (!(from > before) || !(to >= from) || !(to < double(n)) || from != std::floor(from) || to != std::floor(to)) return false;
    before = to;
    for (size_t i = size_t(from); i <= size_t(to); i++) each(i);
  }
  return true;
}

}  // namespace ss::files
