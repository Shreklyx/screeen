// Screen Share native core – what goes from one computer to another: a list of files and folders. Each knows the folder it is
// in by that one's place in the list, always an earlier one – so a list from outside cannot say anything but a tree, and none
// of its names can lead out of where it is put (names::single).
//
// On the wire (and in the notes of a transfer) a row is [folder's place or -1, name, kind, "size", modified]; the kind: "f" a
// file, "x" one that is a program by its rights, "d" a folder. Numbers that may pass 2^53 are text.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "disk.h"
#include "json.h"

namespace ss::files {

struct Item {
  int64_t in = -1; // the folder it is in: its place in the list (-1: at the top)
  std::string name;
  bool folder = false;
  uint64_t size = 0;
  int64_t modified = 0;
  bool runs = false;
};
using List = std::vector<Item>;

// (a transfer has no limit of its own on bytes; its list has one, or a hostile end would fill the memory with names)
constexpr size_t kMostItems = 1000000, kMostNames = 128u << 20;
constexpr size_t kRowsBytes = 48 * 1024; // of rows in one message

std::string text(uint64_t n);
/** A whole number from text or a JSON number; nothing when it is neither. */
std::optional<uint64_t> number(const Json& j);

Json row(const Item& i);
/** The rows from `at` on that fit into one message; `at` moves on. */
Json rows(const List& list, size_t& at);
/** Adds what a message brought; false: not a list as above, or too long. */
bool add(List& list, size_t& namesBytes, const Json& rows);

/** Its way from the top: "Képek/2026/a.jpg". */
std::string pathOf(const List& list, size_t index);

/** A list and where its top items really are: each step from an open folder. */
class Tree {
 public:
  List items;
  std::map<int64_t, disk::Dir> tops; // of the items at the top: the folder each is in
  /** The folder an item is in. */
  disk::Dir folderOf(size_t index, disk::Error& e);
  /** None of them is open any more (on Windows nobody could rename or remove it until then). */
  void letGo() { tops.clear(), lately_.clear(); }

 private:
  disk::Dir open(int64_t folder, disk::Error& e, int depth);
  std::vector<std::pair<int64_t, disk::Dir>> lately_; // (files of one folder come one after the other)
};

/** Everything in some folders, listed little by little (somebody may want to stop it, or to ask something else). */
class Walk {
 public:
  /** One of the things chosen: in an open folder, by its name. What it is now is looked up; false: it is not there. */
  bool add(const disk::Dir& in, const std::string& name, disk::Error& e);
  /** Goes on for about so long; true: that is all of it. */
  bool step(double ms);
  Tree tree;
  uint64_t bytes = 0;
  size_t files = 0;
  /** What is not taken, and why: a link (it would lead elsewhere), a device, a folder that may not be read. */
  struct Left {
    std::string path;
    std::string why;
  };
  std::vector<Left> left;
  size_t leftMore = 0; // (only the first thousand are told by name)
  bool tooMany = false;
  void leave(const std::string& path, const char* why);

 private:
  size_t next_ = 0, names_ = 0;
};

/** The hash of what arrived, all of it: of the lines "<sha256>  <path>" in the paths' order (as shasum writes them). Both ends
 *  make it for themselves. */
std::string summary(const List& list, const std::map<size_t, std::string>& hashes);

}  // namespace ss::files
