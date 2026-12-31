// Screen Share native core – files and folders by their name in a folder that is open: never by a long path that somebody
// could turn elsewhere meanwhile. A link (a symbolic one, a Windows junction) is seen, told, and never gone through: so
// whoever is let into a folder does not get out of it.
//
// Two of it: disk_posix.cpp (each step from an open folder), disk_win.cpp (every folder on the way stays open, in a way
// that nobody can move or replace it).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ss::disk {

enum class Kind : uint8_t { File, Folder, Link, Other };

struct Entry {
  std::string name; // (UTF-8; on the Mac composed, as Windows has it)
  Kind kind = Kind::Other;
  uint64_t size = 0;
  int64_t modified = 0; // ms since 1970
  uint64_t id = 0;      // the file's own number: another file by the same name has another one
  bool hidden = false;
  bool runs = false; // a program, as its rights say (Windows knows it by its name instead)
};

/** What went wrong. */
enum class Error : uint8_t { None, Missing, Denied, Link, Exists, Full, Name, Busy, Big, NotFolder, NotFile, Io };
/** … as the other end and the app are told. */
inline const char* word(Error e) {
  switch (e) {
    case Error::None: return "";
    case Error::Missing: return "missing";
    case Error::Denied: return "denied";
    case Error::Link: return "link";
    case Error::Exists: return "exists";
    case Error::Full: return "full";
    case Error::Name: return "name";
    case Error::Busy: return "busy";
    case Error::Big: return "big";
    case Error::NotFolder: case Error::NotFile: return "kind";
    case Error::Io: break;
  }
  return "io";
}

class File {
 public:
  File();
  File(File&&) noexcept;
  File& operator=(File&&) noexcept;
  ~File();
  explicit operator bool() const { return bool(h_); }
  /** Up to n bytes from there; less only at its end; -1: error(). */
  long long read(uint8_t* to, size_t n, uint64_t at);
  bool write(const uint8_t* from, size_t n, uint64_t at);
  bool cut(uint64_t length);
  /** What was written is on the disk when this returns. */
  bool flush();
  bool look(Entry& e) const; // (without its name)
  bool setModified(int64_t ms);
  /** May be run by whoever may read it (nothing on Windows). */
  void setRuns();
  Error error() const { return error_; }

 private:
  friend class Dir;
  struct Handle;
  std::unique_ptr<Handle> h_;
  mutable Error error_ = Error::None;
};

class Dir {
 public:
  Dir();
  /** A folder by its whole path: whoever gives this chose it (a link on the way to it, or itself one, is gone through). */
  static Dir open(const std::string& path, Error& e);
  explicit operator bool() const { return bool(h_); }

  /* every name here is one name (names::single), else Error::Name */
  Dir folder(const std::string& name, Error& e) const;
  /** … made when there is none (made: whether it was). */
  Dir makeFolder(const std::string& name, Error& e, bool* made = nullptr) const;
  /** Everything in it, in no order; `each` says whether to go on. */
  Error list(const std::function<bool(const Entry&)>& each) const;
  Error look(const std::string& name, Entry& e) const;
  File read(const std::string& name, Error& e) const;
  /** A new one, hidden where a dot does not do that. While it is open nobody else can open it with these two (Error::Busy),
   *  no other program of ours either. */
  File create(const std::string& name, Error& e) const;
  /** One that is there, to go on with. */
  File reopen(const std::string& name, Error& e) const;
  /** Another name for a file of this folder, in one step. replace: in the place of the one that is there; else Error::Exists. */
  Error place(const std::string& from, const std::string& to, bool replace) const;
  Error removeFile(const std::string& name) const;
  /** Only when it is empty. */
  Error removeFolder(const std::string& name) const;

  std::optional<uint64_t> freeBytes() const;
  /** The biggest file that can be there (FAT32: 4 GiB less one byte); 0: no such limit. */
  uint64_t biggest() const;
  /** Where it is now, for people. */
  std::string path() const;

 private:
  struct Handle;
  std::shared_ptr<const Handle> h_;
};

/** What a computer's folders begin with: its drives. */
struct Root {
  std::string path, name; // "C:\\", "/", "/Volumes/Ruca"; as the system calls it ("" on Windows: it has no name)
  std::optional<uint64_t> free;
};
std::vector<Root> roots();

/** A path cut into the folder it is in and its name. */
bool split(const std::string& path, std::string& folder, std::string& name);

}  // namespace ss::disk
