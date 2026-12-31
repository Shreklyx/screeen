// Screen Share native core – one transfer's two halves: the files of a list read and sent, piece by piece; and taken, written
// and given their names. Neither knows a connection or a thread: what they make and take are records of bulk.h's Data stream,
// in order:
//
//   what (1), 3 zeros, the transfer's number (4), the file's place in the list (4), then
//   Begin   from where (8), the file's size (8), when it was modified (8, ms since 1970)
//   Piece   its place in the file (8), the bytes
//   End     the size (8), the SHA-256 of all of it (32)
//   GiveUp  why (a word): this file does not come (any more)
//
// What arrives is written beside where it goes to, under a name of ours. It gets its own name when it is as long as it
// should be and its SHA-256 is what the sender read – never before; a file that is there already stays whole until then.
//
// Going on after a break: the receiver tells how much it has and the SHA-256 of that. The sender reads as much of its file:
// the same – it goes on from there, both hashes with it; not the same (the file is another one by now) – from the start.
#pragma once

#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "bytes.h"
#include "disk.h"
#include "file_hash.h"
#include "file_list.h"

namespace ss::files {

enum class Rec : uint8_t { Begin = 1, Piece = 2, End = 3, GiveUp = 4 };
constexpr size_t kRecHead = 12, kPieceHead = kRecHead + 8;
constexpr size_t kPieceMost = 256 * 1024, kPieceLeast = 16 * 1024;

struct Head {
  Rec what;
  uint32_t x, index;
};
bool readHead(const uint8_t* d, size_t n, Head& h);

/** What the receiver has of a file already. */
struct Part {
  size_t index = 0;
  uint64_t length = 0;
  FileHash::Digest sha{};
};

/* ------------------------------------------------ the sender's */

class Sending {
 public:
  Sending(uint32_t x, Tree& tree) : x_(x), tree_(tree) {}
  void add(size_t index) { queue_.push_back(index); }
  void goOnFrom(const Part& p) { part_ = p; }
  enum class Step { Record, Again, Over }; // a record was made; not yet (it is reading: ask again at once); nothing more to send
  Step next(size_t piece, Bytes& record);
  /** The other end cannot keep this one: nothing more of it is read. */
  void skip(size_t index);
  /** A file is not what the list said: its size is another one now. */
  std::function<void(size_t index, uint64_t size, int64_t modified)> other;
  /** … cannot be read, or changed while it was read. */
  std::function<void(size_t index, const char* why)> gaveUp;
  /** All of it was read: its SHA-256. */
  std::function<void(size_t index, const std::string& sha)> sent;
  /** What it reads now (the list's size when none). */
  size_t now() const { return file_ ? index_ : tree_.items.size(); }

 private:
  Step giveUp(const char* why, Bytes& record);
  uint32_t x_;
  Tree& tree_;
  std::deque<size_t> queue_;
  std::optional<Part> part_;
  // the file that is open
  disk::File file_;
  size_t index_ = 0;
  disk::Entry was_; // … as it was when it was opened
  FileHash hash_;
  uint64_t at_ = 0, checkTo_ = 0; // (checkTo_: it reads what the receiver has, up to there)
  bool begun_ = false;
};

/* ------------------------------------------------ the receiver's */

enum class Same : uint8_t { Both, Replace, Skip }; // when there is one by that name: beside it by another name, in its place, not at all
struct Choice {
  Same same = Same::Both;
  std::string name; // Both: this name (""; or taken too: the next free one)
};

class Taking {
 public:
  /** id: the transfer's own (hex: its files' names until they are whole). */
  Taking(std::string id, const List& list, disk::Dir top) : id_(std::move(id)), list_(list), top_(std::move(top)) {}

  /* what is there already */
  struct There {
    size_t index;
    uint64_t size;
    int64_t modified;
    std::string why; // "same": a file by that name; "kind": something else is there (it cannot be replaced); "big"; "name"
  };
  /** Looks for so long; true: at all of it. (Not at what isHere.) */
  bool look(double ms, std::vector<There>& found);
  /** This one came before (an earlier connection's): it does not come again. */
  void isHere(size_t index);

  /** What somebody decided. Of all else both stay: also of what came there meanwhile, and when two files of this same
   *  transfer have one name here. */
  void choose(std::map<size_t, Choice> one) { one_ = std::move(one); }
  /** Is it left out (by itself, or with the folder it is in)? */
  bool skipped(size_t index) const;
  /** The folders, the empty ones too. True: all are there (or told by `bad`). */
  bool makeFolders(double ms);

  /** What is here of a file from before, at most so much. Reads it, for so long at a time; true: `part` says it (length 0:
   *  nothing that could be used). */
  bool have(size_t index, uint64_t most, double ms, Part& part);

  /** A record of the sender's; false: it does not keep to the rules. */
  bool take(const Head& h, const uint8_t* body, size_t n);

  std::function<void(size_t index, uint64_t size, int64_t modified)> began; // (as the file is now, whatever the list said)
  std::function<void(size_t index, uint64_t place)> safe;                   // so much of it is on the disk
  std::function<void(size_t index, const std::string& sha, const std::string& name)> placing; // it is whole and right, and gets this name now
  std::function<void(size_t index, const std::string& sha, const std::string& name)> done;
  /** It did not come, or could not be kept. again: from the start it may still. */
  std::function<void(size_t index, const char* why, bool again)> bad;

  /** Keeps what is here of the open file, for later (a pause, a break, the end). */
  void close();
  /** … or removes it. */
  void drop(size_t index);
  /** The folders an item is in, from the top, as they are called here. */
  std::vector<std::string> wayTo(size_t index) const;
  /** The file coming in and how much of it is written. */
  std::optional<std::pair<size_t, uint64_t>> now() const;
  /** How much room there is (tests: as if). */
  std::function<std::optional<uint64_t>(const disk::Dir&)> freeBytes;

 private:
  disk::Dir folderOf(size_t index, bool make, disk::Error& e);
  std::string nameOf(size_t index) const;
  void fail(const char* why, bool again, bool keep);
  void finish(const FileHash::Digest& sha);
  bool flush(bool always);
  bool roomFor(uint64_t more) const;

  std::string id_;
  const List& list_;
  disk::Dir top_;
  std::map<size_t, Choice> one_;
  std::map<size_t, std::string> folderNames_; // folders that got another name than the list's
  std::set<size_t> lost_;                     // folders that could not be made
  std::set<uint64_t> placed_;                 // (the numbers of the files put here, while any is to replace one)
  std::vector<bool> here_;                    // what is done with: it does not come again
  size_t looked_ = 0, made_ = 0;
  std::vector<std::pair<int64_t, disk::Dir>> lately_;
  // the file that is open
  disk::File file_;
  disk::Dir folder_;
  size_t index_ = 0;
  uint64_t size_ = 0, at_ = 0, flushed_ = 0;
  int64_t modified_ = 0;
  double flushedAt_ = 0;
  FileHash hash_;
  // `have`: a file being read again
  bool reading_ = false;
};

/** So much is left free on a disk: a full one stops everything else on the computer too. */
uint64_t reserve(uint64_t freeBytes);

}  // namespace ss::files
