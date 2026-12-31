#include "file_list.h"

#include <algorithm>
#include <charconv>
#include <cmath>

#include "clock.h"
#include "file_hash.h"
#include "names.h"

namespace ss::files {

std::string text(uint64_t n) { return std::to_string(n); }

std::optional<uint64_t> number(const Json& j) {
  if (j.isNumber()) {
    const double d = j.num();
    if (d >= 0 && d <= 9007199254740992.0 && std::floor(d) == d) return uint64_t(d);
    return std::nullopt;
  }
  if (!j.isString()) return std::nullopt;
  const std::string& s = j.str();
  uint64_t n = 0;
  const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
  if (s.empty() || r.ec != std::errc() || r.ptr != s.data() + s.size()) return std::nullopt;
  return n;
}

Json row(const Item& i) {
  Json r = Json::array();
  r.push(double(i.in)).push(i.name).push(i.folder ? "d" : i.runs ? "x" : "f").push(text(i.size)).push(double(i.modified));
  return r;
}

Json rows(const List& list, size_t& at) {
  Json all = Json::array();
  for (size_t bytes = 0; at < list.size(); at++) {
    Json r = row(list[at]);
    bytes += r.dump().size() + 1;
    if (bytes > kRowsBytes && all.size()) break;
    all.push(std::move(r));
  }
  return all;
}

bool add(List& list, size_t& namesBytes, const Json& rows) {
  if (!rows.isArray()) return false;
  for (const Json& r : rows.items()) {
    if (!r.isArray() || r.size() != 5) return false;
    const auto& c = r.items();
    Item i;
    const double in = c[0].num(-2);
    const std::string kind = c[2].str("");
    const std::optional<uint64_t> size = number(c[3]);
    i.name = c[1].str("");
    i.folder = kind == "d";
    i.runs = kind == "x";
    if (!size || (kind != "f" && kind != "x" && kind != "d") || !names::single(i.name) || !(in >= -1) || in != std::floor(in) || in >= double(list.size())) return false;
    i.in = int64_t(in);
    if (i.in >= 0 && !list[size_t(i.in)].folder) return false;
    i.size = i.folder ? 0 : *size;
    i.modified = int64_t(std::clamp(c[4].num(0), 0.0, 9e15));
    namesBytes += i.name.size();
    if (list.size() >= kMostItems || namesBytes > kMostNames) return false;
    list.push_back(std::move(i));
  }
  return true;
}

std::string pathOf(const List& list, size_t index) {
  std::string p;
  for (int64_t i = int64_t(index); i >= 0 && size_t(i) < list.size(); i = list[size_t(i)].in) p = p.empty() ? list[size_t(i)].name : list[size_t(i)].name + "/" + p;
  return p;
}

/* ---- a tree */

disk::Dir Tree::folderOf(size_t index, disk::Error& e) {
  if (index >= items.size()) return e = disk::Error::Missing, disk::Dir();
  const Item& i = items[index];
  if (i.in >= 0) return open(i.in, e, 0);
  auto top = tops.find(int64_t(index));
  e = top == tops.end() ? disk::Error::Missing : disk::Error::None;
  return top == tops.end() ? disk::Dir() : top->second;
}

disk::Dir Tree::open(int64_t folder, disk::Error& e, int depth) {
  for (auto& l : lately_)
    if (l.first == folder) return e = disk::Error::None, l.second;
  if (depth > 1000) return e = disk::Error::Name, disk::Dir(); // (no file system goes that deep)
  const Item& i = items[size_t(folder)];
  disk::Dir before;
  if (i.in >= 0) {
    before = open(i.in, e, depth + 1);
  } else {
    auto top = tops.find(folder);
    e = top == tops.end() ? disk::Error::Missing : disk::Error::None;
    if (top != tops.end()) before = top->second;
  }
  if (e != disk::Error::None) return disk::Dir();
  disk::Dir d = before.folder(i.name, e);
  if (e != disk::Error::None) return disk::Dir();
  if (lately_.size() >= 16) lately_.erase(lately_.begin());
  lately_.emplace_back(folder, d);
  return d;
}

/* ---- a walk */

void Walk::leave(const std::string& path, const char* why) {
  if (left.size() < 1000) left.push_back({path, why});
  else leftMore++;
}

bool Walk::add(const disk::Dir& in, const std::string& name, disk::Error& e) {
  disk::Entry there;
  e = in.look(name, there);
  if (e != disk::Error::None) return leave(name, disk::word(e)), false;
  if (there.kind != disk::Kind::File && there.kind != disk::Kind::Folder) {
    e = there.kind == disk::Kind::Link ? disk::Error::Link : disk::Error::NotFile;
    leave(name, disk::word(e));
    return false;
  }
  const bool folder = there.kind == disk::Kind::Folder;
  tree.tops[int64_t(tree.items.size())] = in;
  tree.items.push_back({-1, name, folder, there.size, there.modified, there.runs});
  names_ += name.size();
  bytes += there.size;
  files += !folder;
  return true;
}

bool Walk::step(double ms) {
  const double until = nowMs() + ms;
  for (; next_ < tree.items.size() && !tooMany; next_++) {
    if (!tree.items[next_].folder) continue;
    if (nowMs() >= until) return false;
    disk::Error e;
    const disk::Dir in = tree.folderOf(next_, e);
    const disk::Dir here = e == disk::Error::None ? in.folder(tree.items[next_].name, e) : disk::Dir();
    std::vector<disk::Entry> found;
    if (e == disk::Error::None)
      e = here.list([&](const disk::Entry& one) {
        found.push_back(one);
        return found.size() + tree.items.size() <= kMostItems;
      });
    if (e != disk::Error::None) leave(pathOf(tree.items, next_), disk::word(e));
    std::sort(found.begin(), found.end(), [](const disk::Entry& a, const disk::Entry& b) { return a.name < b.name; });
    for (disk::Entry& one : found) {
      const bool folder = one.kind == disk::Kind::Folder;
      if (names::isPartial(one.name)) continue; // (somebody else's, half here)
      if ((one.kind != disk::Kind::File && !folder) || !names::single(one.name)) {
        leave(pathOf(tree.items, next_) + "/" + one.name, one.kind == disk::Kind::Link ? "link" : names::single(one.name) ? "kind" : "name");
        continue;
      }
      names_ += one.name.size();
      if (tree.items.size() >= kMostItems || names_ > kMostNames) {
        tooMany = true;
        break;
      }
      bytes += one.size;
      files += !folder;
      tree.items.push_back({int64_t(next_), std::move(one.name), folder, one.size, one.modified, one.runs});
    }
  }
  return true;
}

std::string summary(const List& list, const std::map<size_t, std::string>& hashes) {
  std::vector<std::pair<std::string, const std::string*>> lines;
  lines.reserve(hashes.size());
  for (const auto& h : hashes) lines.emplace_back(pathOf(list, h.first), &h.second);
  std::sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  FileHash all;
  for (const auto& l : lines) {
    const std::string line = *l.second + "  " + l.first + "\n";
    all.update(reinterpret_cast<const uint8_t*>(line.data()), line.size());
  }
  return FileHash::hex(all.digest());
}

}  // namespace ss::files
