#include "file_move.h"

#include <algorithm>
#include <cstring>

#include "clock.h"
#include "names.h"

namespace ss::files {

namespace {

constexpr uint64_t kFlushBytes = 64u << 20; // what is written is brought to the disk after so much,
constexpr double kFlushMs = 1000;           // … or so long
constexpr size_t kCheckPiece = 1 << 20;

void head(Bytes& b, Rec what, uint32_t x, size_t index, size_t more) {
  b.resize(kRecHead + more);
  putU32(&b[0], uint32_t(what) << 24);
  putU32(&b[4], x);
  putU32(&b[8], uint32_t(index));
}

}  // namespace

bool readHead(const uint8_t* d, size_t n, Head& h) {
  if (n < kRecHead || d[0] < 1 || d[0] > 4 || (getU32(d) & 0xFFFFFF)) return false;
  h = Head{Rec(d[0]), getU32(d + 4), getU32(d + 8)};
  return true;
}

uint64_t reserve(uint64_t freeBytes) { return std::min<uint64_t>(256u << 20, freeBytes / 20); }

/* ------------------------------------------------ the sender's */

Sending::Step Sending::giveUp(const char* why, Bytes& record) {
  file_ = disk::File();
  head(record, Rec::GiveUp, x_, index_, std::strlen(why));
  std::memcpy(&record[kRecHead], why, std::strlen(why));
  if (gaveUp) gaveUp(index_, why);
  return Step::Record;
}

void Sending::skip(size_t index) {
  if (file_ && index_ == index) file_ = disk::File();
  queue_.erase(std::remove(queue_.begin(), queue_.end(), index), queue_.end());
}

Sending::Step Sending::next(size_t piece, Bytes& record) {
  if (!file_) {
    if (queue_.empty()) return Step::Over;
    index_ = queue_.front();
    queue_.pop_front();
    if (index_ >= tree_.items.size() || tree_.items[index_].folder) return Step::Again;
    disk::Error e;
    const disk::Dir in = tree_.folderOf(index_, e);
    if (e == disk::Error::None) file_ = in.read(tree_.items[index_].name, e);
    if (e == disk::Error::None && !file_.look(was_)) e = disk::Error::Io;
    if (e != disk::Error::None) return giveUp(disk::word(e), record);
    Item& i = tree_.items[index_];
    if (was_.size != i.size || was_.modified != i.modified) {
      if (part_ && part_->index == index_) part_.reset(); // (what is there is of another file)
      i.size = was_.size;
      i.modified = was_.modified;
      if (other) other(index_, i.size, i.modified);
    }
    hash_ = FileHash();
    at_ = 0;
    begun_ = false;
    checkTo_ = part_ && part_->index == index_ && part_->length <= was_.size ? part_->length : 0;
  }
  if (!begun_) {
    if (at_ < checkTo_) { // is what they have the beginning of this file?
      Bytes b(size_t(std::min<uint64_t>(kCheckPiece, checkTo_ - at_)));
      if (file_.read(b.data(), b.size(), at_) != (long long)b.size()) return giveUp("changed", record);
      hash_.update(b.data(), b.size());
      at_ += b.size();
      if (at_ < checkTo_) return Step::Again;
    }
    if (checkTo_ && hash_.digest() != part_->sha) {
      hash_ = FileHash();
      at_ = 0;
    }
    if (part_ && part_->index == index_) part_.reset();
    begun_ = true;
    head(record, Rec::Begin, x_, index_, 24);
    putU64(&record[kRecHead], at_);
    putU64(&record[kRecHead + 8], was_.size);
    putU64(&record[kRecHead + 16], uint64_t(was_.modified));
    return Step::Record;
  }
  if (at_ < was_.size) {
    const size_t n = size_t(std::min<uint64_t>(std::clamp(piece, kPieceLeast, kPieceMost), was_.size - at_));
    head(record, Rec::Piece, x_, index_, 8 + n);
    putU64(&record[kRecHead], at_);
    const long long got = file_.read(&record[kPieceHead], n, at_);
    if (got < 0) return giveUp(disk::word(file_.error()), record);
    if (size_t(got) != n) return giveUp("changed", record); // (shorter by now)
    hash_.update(&record[kPieceHead], n);
    at_ += n;
    return Step::Record;
  }
  disk::Entry now;
  if (!file_.look(now) || now.size != was_.size || now.modified != was_.modified) return giveUp("changed", record);
  head(record, Rec::End, x_, index_, 40);
  putU64(&record[kRecHead], was_.size);
  const FileHash::Digest d = hash_.digest();
  std::memcpy(&record[kRecHead + 8], d.data(), d.size());
  file_ = disk::File();
  if (sent) sent(index_, FileHash::hex(d));
  return Step::Record;
}

/* ------------------------------------------------ the receiver's: where things go */

std::string Taking::nameOf(size_t index) const {
  auto f = folderNames_.find(index);
  if (f != folderNames_.end()) return f->second;
  auto c = one_.find(index);
  const std::string& name = c != one_.end() && !c->second.name.empty() ? c->second.name : list_[index].name;
  return names::fitting(name, names::here());
}

std::vector<std::string> Taking::wayTo(size_t index) const {
  std::vector<std::string> way;
  if (index < list_.size())
    for (int64_t i = list_[index].in; i >= 0; i = list_[size_t(i)].in) way.push_back(nameOf(size_t(i)));
  std::reverse(way.begin(), way.end());
  return way;
}

bool Taking::skipped(size_t index) const {
  for (int64_t i = int64_t(index); i >= 0; i = list_[size_t(i)].in) {
    auto c = one_.find(size_t(i));
    if (c != one_.end() && c->second.same == Same::Skip) return true;
  }
  return false;
}

/** The folder an item goes into. */
disk::Dir Taking::folderOf(size_t index, bool make, disk::Error& e) {
  const int64_t in = list_[index].in;
  e = disk::Error::None;
  if (in < 0) return top_;
  for (auto& l : lately_)
    if (l.first == in) return l.second;
  if (lost_.count(size_t(in))) return e = disk::Error::NotFolder, disk::Dir();
  std::vector<size_t> way; // (no recursion: a list from outside may be as deep as it likes)
  for (int64_t i = in; i >= 0; i = list_[size_t(i)].in) way.push_back(size_t(i));
  disk::Dir d = top_;
  for (size_t k = way.size(); k-- && e == disk::Error::None;) {
    const std::string name = nameOf(way[k]);
    disk::Dir next = make ? d.makeFolder(name, e) : d.folder(name, e);
    d = next;
  }
  if (e != disk::Error::None) return disk::Dir();
  if (lately_.size() >= 8) lately_.erase(lately_.begin());
  lately_.emplace_back(in, d);
  return d;
}

void Taking::isHere(size_t index) {
  here_.resize(list_.size());
  if (index < here_.size()) here_[index] = true;
}

bool Taking::look(double ms, std::vector<There>& found) {
  here_.resize(list_.size());
  const double until = nowMs() + ms;
  const uint64_t most = top_.biggest();
  for (; looked_ < list_.size(); looked_++) {
    if (looked_ % 64 == 0 && nowMs() >= until) return false;
    const Item& i = list_[looked_];
    if (here_[looked_]) continue;
    if (most && i.size > most) {
      found.push_back({looked_, i.size, i.modified, "big"});
      continue;
    }
    disk::Error e;
    const disk::Dir in = folderOf(looked_, false, e);
    if (e != disk::Error::None) continue; // (the folder is not there yet: nothing in it either)
    disk::Entry there;
    if (in.look(nameOf(looked_), there) != disk::Error::None) continue;
    if (i.folder ? there.kind == disk::Kind::Folder : false) continue; // (what is in it comes into the one that is there)
    found.push_back({looked_, there.size, there.modified, !i.folder && there.kind == disk::Kind::File ? "same" : "kind"});
  }
  looked_ = 0;
  lately_.clear();
  return true;
}

bool Taking::makeFolders(double ms) {
  const double until = nowMs() + ms;
  for (; made_ < list_.size(); made_++) {
    if (!list_[made_].folder || skipped(made_)) continue;
    if (nowMs() >= until) return false;
    disk::Error e;
    const disk::Dir in = folderOf(made_, true, e);
    if (e == disk::Error::None) {
      std::string name = nameOf(made_);
      disk::Entry there;
      // (something else is there by that name: another one, and everything in it goes there)
      for (unsigned n = 2; in.look(name, there) == disk::Error::None && there.kind != disk::Kind::Folder && n < 10000; n++) name = names::another(nameOf(made_), n);
      const std::string wanted = nameOf(made_);
      (void)in.makeFolder(name, e);
      if (e == disk::Error::None && name != wanted) folderNames_[made_] = name;
    }
    if (e != disk::Error::None) {
      lost_.insert(made_);
      if (bad) bad(made_, disk::word(e), false);
    }
  }
  return true;
}

/* ------------------------------------------------ … what is here from before */

bool Taking::have(size_t index, uint64_t most, double ms, Part& part) {
  part = Part{index, 0, {}};
  if (index >= list_.size() || list_[index].folder) return true;
  if (!reading_) {
    close();
    disk::Error e;
    folder_ = folderOf(index, false, e);
    if (e == disk::Error::None) file_ = folder_.reopen(names::partial(id_, uint32_t(index)), e);
    disk::Entry there;
    if (e != disk::Error::None || !file_.look(there) || !there.size || !most) return close(), true;
    index_ = index;
    size_ = std::min(there.size, most); // (what is beyond was never told to be safe)
    at_ = 0;
    hash_ = FileHash();
    reading_ = true;
  }
  const double until = nowMs() + ms;
  Bytes b(kCheckPiece);
  while (at_ < size_) {
    if (nowMs() >= until) return false;
    const size_t n = size_t(std::min<uint64_t>(b.size(), size_ - at_));
    if (file_.read(b.data(), n, at_) != (long long)n) {
      reading_ = false;
      return close(), true;
    }
    hash_.update(b.data(), n);
    at_ += n;
  }
  reading_ = false;
  if (!file_.cut(size_)) return close(), true;
  flushed_ = size_;
  flushedAt_ = nowMs();
  part.length = size_;
  part.sha = hash_.digest();
  return true; // (it stays open: the sender goes on from here, or from the start)
}

/* ------------------------------------------------ … what comes */

std::optional<std::pair<size_t, uint64_t>> Taking::now() const {
  if (!file_) return std::nullopt;
  return std::make_pair(index_, at_);
}

bool Taking::flush(bool always) {
  if (at_ == flushed_ || (!always && at_ - flushed_ < kFlushBytes && nowMs() - flushedAt_ < kFlushMs)) return true;
  if (!file_.flush()) return false;
  flushed_ = at_;
  flushedAt_ = nowMs();
  if (safe) safe(index_, at_);
  return true;
}

void Taking::close() {
  if (file_ && !reading_) flush(true);
  file_ = disk::File();
  reading_ = false;
}

void Taking::drop(size_t index) {
  if (index >= list_.size()) return;
  if (file_ && index_ == index) {
    reading_ = false;
    file_ = disk::File();
  }
  disk::Error e;
  const disk::Dir in = folderOf(index, false, e);
  if (e == disk::Error::None) in.removeFile(names::partial(id_, uint32_t(index)));
}

void Taking::fail(const char* why, bool again, bool keep) {
  const size_t index = index_;
  if (keep) close();
  else drop(index);
  file_ = disk::File();
  if (bad) bad(index, why, again);
}

bool Taking::take(const Head& h, const uint8_t* body, size_t n) {
  if (h.index >= list_.size() || list_[h.index].folder) return false;
  if (h.what == Rec::GiveUp) {
    if (file_ && index_ != h.index) return false;
    std::string why(reinterpret_cast<const char*>(body), std::min<size_t>(n, 16));
    index_ = h.index;
    const bool changed = why == "changed";
    const char* known = "io";
    for (const char* w : {"changed", "missing", "denied", "link", "name", "busy", "kind"})
      if (why == w) known = w;
    fail(known, changed, false);
    return true;
  }
  if (h.what == Rec::Begin) {
    if (n != 24) return false;
    const uint64_t from = getU64(body), size = getU64(body + 8);
    const int64_t modified = int64_t(getU64(body + 16));
    if (from > size || size > uint64_t(INT64_MAX) || (file_ && index_ != h.index) || reading_) return false;
    here_.resize(list_.size());
    if (here_[h.index] || skipped(h.index)) return false; // (nobody asked for it)
    if (from ? !file_ || index_ != h.index || at_ != from : false) return false; // (it goes on from what it was told is here)
    if (began) began(h.index, size, modified);
    index_ = h.index;
    size_ = size;
    modified_ = modified;
    if (!from) {
      drop(h.index);
      hash_ = FileHash();
      at_ = flushed_ = 0;
      flushedAt_ = nowMs();
      disk::Error e;
      folder_ = folderOf(h.index, true, e);
      const uint64_t most = e == disk::Error::None ? folder_.biggest() : 0;
      if (most && size > most) e = disk::Error::Big;
      if (e == disk::Error::None && !roomFor(size)) e = disk::Error::Full;
      if (e == disk::Error::None) file_ = folder_.create(names::partial(id_, h.index), e);
      if (e != disk::Error::None) {
        fail(disk::word(e), false, false);
        return true;
      }
    } else if (!roomFor(size - from)) {
      fail("full", false, true);
    }
    return true;
  }
  if (!file_ || index_ != h.index) return true; // (it failed here: what is still on its way is of no use)
  if (h.what == Rec::Piece) {
    if (n < 9 || getU64(body) != at_ || n - 8 > size_ - at_) return false;
    if (!file_.write(body + 8, n - 8, at_)) {
      const disk::Error e = file_.error();
      fail(disk::word(e), false, e == disk::Error::Full); // (no room: what is here stays, it goes on when there is some)
      return true;
    }
    hash_.update(body + 8, n - 8);
    at_ += n - 8;
    if (!flush(false)) fail(disk::word(file_.error()), false, false);
    return true;
  }
  if (n != 40 || getU64(body) != size_ || at_ != size_) return false;
  FileHash::Digest sha;
  std::memcpy(sha.data(), body + 8, sha.size());
  finish(sha);
  return true;
}

bool Taking::roomFor(uint64_t more) const {
  const std::optional<uint64_t> room = freeBytes ? freeBytes(folder_) : folder_.freeBytes();
  return !room || (*room >= more && *room - more >= reserve(*room));
}

/** All of it is here: is it what was sent, is it on the disk – then, and only then, it gets its name. */
void Taking::finish(const FileHash::Digest& sha) {
  if (hash_.digest() != sha) return fail("hash", true, false);
  disk::Entry there;
  if (!file_.look(there) || there.size != size_) return fail("io", true, false);
  if (list_[index_].runs) file_.setRuns();
  file_.setModified(modified_);
  flushed_ = at_ ? flushed_ : 1; // (an empty file too)
  if (!flush(true)) return fail(disk::word(file_.error()), false, false);
  file_ = disk::File();
  const std::string part = names::partial(id_, uint32_t(index_)), wanted = nameOf(index_);
  auto c = one_.find(index_);
  const std::string hex = FileHash::hex(sha);
  // in the place of the one that is there: only when somebody said so of this one, and never of what this transfer brought
  bool replace = c != one_.end() && c->second.same == Same::Replace;
  if (replace && folder_.look(wanted, there) == disk::Error::None && placed_.count(there.id)) replace = false;
  std::string name = wanted;
  auto put = [&](bool over) {
    if (placing) placing(index_, hex, name);
    return folder_.place(part, name, over);
  };
  disk::Error e = put(replace);
  if (replace && (e == disk::Error::NotFile || e == disk::Error::Link)) e = disk::Error::Exists; // (a folder is there by now)
  // (one by that name came meanwhile, or both stay: the next free one – never over something nobody was asked about)
  for (unsigned n = 2; e == disk::Error::Exists && n < 100000; n++) {
    name = names::another(wanted, n);
    e = put(false);
  }
  if (e != disk::Error::None) return fail(disk::word(e), false, true);
  if (!one_.empty() && folder_.look(name, there) == disk::Error::None) placed_.insert(there.id);
  here_[index_] = true;
  if (done) done(index_, hex, name);
}

}  // namespace ss::files
