// (macOS, Linux: see disk.h)
#include "disk.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stdio.h>
#else
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE 1
#endif
#endif

#include "names.h"

namespace ss::disk {

namespace {

Error of(int e) {
  switch (e) {
    case 0: return Error::None;
    case ENOENT: return Error::Missing;
    case EACCES: case EPERM: case EROFS: return Error::Denied;
    case ELOOP: return Error::Link;
    case EEXIST: case ENOTEMPTY: return Error::Exists;
    case ENOSPC: case EDQUOT: return Error::Full;
    case ENAMETOOLONG: case EILSEQ: case EINVAL: return Error::Name;
    case EBUSY: case ETXTBSY: return Error::Busy;
    case EFBIG: return Error::Big;
    case ENOTDIR: return Error::NotFolder;
    case EISDIR: return Error::NotFile;
    default: return Error::Io;
  }
}

template <class F>
auto calling(F f) { // (a signal in the middle of a call is no reason to give up)
  decltype(f()) r;
  do r = f();
  while (r < 0 && errno == EINTR);
  return r;
}

void fill(const struct stat& s, Entry& e) {
  e.kind = S_ISREG(s.st_mode) ? Kind::File : S_ISDIR(s.st_mode) ? Kind::Folder : S_ISLNK(s.st_mode) ? Kind::Link : Kind::Other;
  e.size = e.kind == Kind::File ? uint64_t(s.st_size) : 0;
#ifdef __APPLE__
  e.modified = int64_t(s.st_mtimespec.tv_sec) * 1000 + s.st_mtimespec.tv_nsec / 1000000;
  e.hidden = s.st_flags & UF_HIDDEN;
#else
  e.modified = int64_t(s.st_mtim.tv_sec) * 1000 + s.st_mtim.tv_nsec / 1000000;
  e.hidden = false; // (there is only the name's dot here: the one who asks looks at that)
#endif
  e.id = uint64_t(s.st_ino);
  e.runs = e.kind == Kind::File && (s.st_mode & S_IXUSR);
}

/** The name as the other systems have it: "á" as one letter, not two (an older disk of a Mac keeps it as two). */
std::string composed(const char* name) {
  std::string s(name);
#ifdef __APPLE__
  bool plain = true;
  for (char c : s) plain = plain && static_cast<unsigned char>(c) < 0x80;
  if (plain) return s;
  CFMutableStringRef m = CFStringCreateMutable(nullptr, 0);
  CFStringRef from = CFStringCreateWithCString(nullptr, name, kCFStringEncodingUTF8);
  if (m && from) {
    CFStringAppend(m, from);
    CFStringNormalize(m, kCFStringNormalizationFormC);
    std::string b(size_t(CFStringGetMaximumSizeForEncoding(CFStringGetLength(m), kCFStringEncodingUTF8)) + 1, '\0');
    if (CFStringGetCString(m, &b[0], CFIndex(b.size()), kCFStringEncodingUTF8)) s = b.c_str();
  }
  if (from) CFRelease(from);
  if (m) CFRelease(m);
#endif
  return s;
}

}  // namespace

/* ---- a file */

struct File::Handle {
  int fd;
  explicit Handle(int f) : fd(f) {}
  ~Handle() { ::close(fd); }
};
File::File() = default;
File::File(File&&) noexcept = default;
File& File::operator=(File&&) noexcept = default;
File::~File() = default;

long long File::read(uint8_t* to, size_t n, uint64_t at) {
  size_t got = 0;
  while (h_ && got < n) {
    const ssize_t k = calling([&] { return ::pread(h_->fd, to + got, n - got, off_t(at + got)); });
    if (k < 0) {
      error_ = of(errno);
      return -1;
    }
    if (!k) break;
    got += size_t(k);
  }
  if (h_) return (long long)got;
  error_ = Error::Io;
  return -1;
}

bool File::write(const uint8_t* from, size_t n, uint64_t at) {
  while (h_ && n) {
    const ssize_t k = calling([&] { return ::pwrite(h_->fd, from, n, off_t(at)); });
    if (k <= 0) {
      error_ = k ? of(errno) : Error::Io;
      return false;
    }
    from += k, at += uint64_t(k), n -= size_t(k);
  }
  return bool(h_);
}

bool File::cut(uint64_t length) {
  if (h_ && !calling([&] { return ::ftruncate(h_->fd, off_t(length)); })) return true;
  error_ = of(errno);
  return false;
}

bool File::flush() {
  if (!h_) return false;
#ifdef __APPLE__ // (fsync alone leaves it in the drive's own memory, in any order)
  if (!calling([&] { return ::fcntl(h_->fd, F_BARRIERFSYNC); })) return true;
#endif
  if (!calling([&] { return ::fsync(h_->fd); }) || errno == EINVAL || errno == ENOTSUP) return true;
  error_ = of(errno);
  return false;
}

bool File::look(Entry& e) const {
  struct stat s;
  if (h_ && !::fstat(h_->fd, &s)) return fill(s, e), true;
  error_ = of(errno);
  return false;
}

bool File::setModified(int64_t ms) {
  if (ms < 0) ms = 0;
  struct timespec t[2] = {{0, UTIME_OMIT}, {time_t(ms / 1000), long(ms % 1000) * 1000000}};
  return h_ && !::futimens(h_->fd, t);
}

void File::setRuns() {
  struct stat s;
  if (h_ && !::fstat(h_->fd, &s)) (void)!::fchmod(h_->fd, (s.st_mode & 07777) | (s.st_mode & 0444) >> 2);
}

/* ---- a folder */

struct Dir::Handle {
  int fd;
  explicit Handle(int f) : fd(f) {}
  ~Handle() { ::close(fd); }
};
Dir::Dir() = default;

Dir Dir::open(const std::string& path, Error& e) {
  Dir d;
  const int fd = calling([&] { return ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); });
  e = fd < 0 ? of(errno) : Error::None;
  if (fd >= 0) d.h_ = std::make_shared<Handle>(fd);
  return d;
}

Dir Dir::folder(const std::string& name, Error& e) const {
  Dir d;
  if (!h_ || !names::single(name)) return e = h_ ? Error::Name : Error::Missing, d;
  const int fd = calling([&] { return ::openat(h_->fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); });
  e = fd < 0 ? of(errno) : Error::None;
  if (fd >= 0) {
    d.h_ = std::make_shared<Handle>(fd);
  } else if (e == Error::NotFolder) { // (Linux says this of a link too)
    Entry there;
    if (look(name, there) == Error::None && there.kind == Kind::Link) e = Error::Link;
  }
  return d;
}

Dir Dir::makeFolder(const std::string& name, Error& e, bool* made) const {
  if (made) *made = false;
  if (!h_ || !names::single(name)) return e = h_ ? Error::Name : Error::Missing, Dir();
  const bool now = !calling([&] { return ::mkdirat(h_->fd, name.c_str(), 0777); }); // (as the user's umask lets it)
  if (!now && errno != EEXIST) return e = of(errno), Dir();
  if (made) *made = now;
  return folder(name, e);
}

Error Dir::list(const std::function<bool(const Entry&)>& each) const {
  if (!h_) return Error::Missing;
  const int own = calling([&] { return ::openat(h_->fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC); });
  if (own < 0) return of(errno);
  DIR* d = ::fdopendir(own);
  if (!d) {
    ::close(own);
    return Error::Io;
  }
  Error e = Error::None;
  for (;;) {
    errno = 0;
    const dirent* one = ::readdir(d);
    if (!one) {
      if (errno) e = of(errno);
      break;
    }
    if (!::strcmp(one->d_name, ".") || !::strcmp(one->d_name, "..")) continue;
    struct stat s;
    if (::fstatat(own, one->d_name, &s, AT_SYMLINK_NOFOLLOW)) continue; // (gone meanwhile)
    Entry entry;
    fill(s, entry);
    entry.name = composed(one->d_name);
    entry.hidden = entry.hidden || one->d_name[0] == '.';
    if (!names::utf8(entry.name)) entry.kind = Kind::Other; // (nobody else could say this name)
    if (!each(entry)) break;
  }
  ::closedir(d);
  return e;
}

Error Dir::look(const std::string& name, Entry& entry) const {
  if (!h_ || !names::single(name)) return h_ ? Error::Name : Error::Missing;
  struct stat s;
  if (::fstatat(h_->fd, name.c_str(), &s, AT_SYMLINK_NOFOLLOW)) return of(errno);
  fill(s, entry);
  entry.name = name;
  entry.hidden = entry.hidden || name[0] == '.';
  return Error::None;
}

namespace {
/** Only a real file: no link, no device, no pipe (which would wait for ever – hence O_NONBLOCK). */
int openFile(int dir, const std::string& name, int how, Error& e) {
  if (!names::single(name)) return e = Error::Name, -1;
  const int fd = calling([&] { return ::openat(dir, name.c_str(), how | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0666); });
  if (fd < 0) return e = of(errno), -1;
  struct stat s;
  if (::fstat(fd, &s) || !S_ISREG(s.st_mode)) {
    ::close(fd);
    return e = Error::NotFile, -1;
  }
  e = Error::None;
  return fd;
}

/** … to be written, by one program at a time. (A file system that knows no locks: then without.) */
int openToWrite(int dir, const std::string& name, int how, Error& e) {
  const int fd = openFile(dir, name, how, e);
  if (fd < 0 || !calling([&] { return ::flock(fd, LOCK_EX | LOCK_NB); }) || errno != EWOULDBLOCK) return fd;
  ::close(fd);
  return e = Error::Busy, -1;
}
}  // namespace

File Dir::read(const std::string& name, Error& e) const {
  File f;
  const int fd = h_ ? openFile(h_->fd, name, O_RDONLY, e) : (e = Error::Missing, -1);
  if (fd < 0) return f;
  f.h_.reset(new File::Handle(fd));
#ifdef __APPLE__
  ::fcntl(fd, F_RDAHEAD, 1);
#endif
  return f;
}

File Dir::create(const std::string& name, Error& e) const {
  File f;
  const int fd = h_ ? openToWrite(h_->fd, name, O_RDWR | O_CREAT | O_EXCL, e) : (e = Error::Missing, -1);
  if (fd >= 0) f.h_.reset(new File::Handle(fd));
  return f;
}

File Dir::reopen(const std::string& name, Error& e) const {
  File f;
  const int fd = h_ ? openToWrite(h_->fd, name, O_RDWR, e) : (e = Error::Missing, -1);
  if (fd >= 0) f.h_.reset(new File::Handle(fd));
  return f;
}

Error Dir::place(const std::string& from, const std::string& to, bool replace) const {
  if (!h_ || !names::single(from) || !names::single(to)) return h_ ? Error::Name : Error::Missing;
  const int d = h_->fd;
  if (replace) {
    // (a folder, or a link to somewhere, is no file to be replaced)
    struct stat s;
    if (!::fstatat(d, to.c_str(), &s, AT_SYMLINK_NOFOLLOW) && !S_ISREG(s.st_mode)) return S_ISLNK(s.st_mode) ? Error::Link : Error::NotFile;
    return calling([&] { return ::renameat(d, from.c_str(), d, to.c_str()); }) ? of(errno) : Error::None;
  }
#ifdef __APPLE__
  const int r = calling([&] { return ::renameatx_np(d, from.c_str(), d, to.c_str(), RENAME_EXCL); });
  const bool unable = r && (errno == ENOTSUP || errno == EINVAL);
#else
  const int r = calling([&] { return int(::syscall(SYS_renameat2, d, from.c_str(), d, to.c_str(), RENAME_NOREPLACE)); });
  const bool unable = r && (errno == ENOSYS || errno == EINVAL);
#endif
  if (!r) return Error::None;
  if (!unable) return of(errno);
  // (a disk that cannot: the name is taken by an empty file first, which nobody else can do at the same time)
  const int mine = calling([&] { return ::openat(d, to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666); });
  if (mine < 0) return of(errno);
  ::close(mine);
  if (!calling([&] { return ::renameat(d, from.c_str(), d, to.c_str()); })) return Error::None;
  const Error e = of(errno);
  ::unlinkat(d, to.c_str(), 0);
  return e;
}

Error Dir::removeFile(const std::string& name) const {
  if (!h_ || !names::single(name)) return h_ ? Error::Name : Error::Missing;
  return ::unlinkat(h_->fd, name.c_str(), 0) ? of(errno) : Error::None;
}

Error Dir::removeFolder(const std::string& name) const {
  if (!h_ || !names::single(name)) return h_ ? Error::Name : Error::Missing;
  return ::unlinkat(h_->fd, name.c_str(), AT_REMOVEDIR) ? of(errno) : Error::None;
}

std::optional<uint64_t> Dir::freeBytes() const {
#ifdef __APPLE__
  struct statfs s;
  if (!h_ || ::fstatfs(h_->fd, &s)) return std::nullopt;
  return uint64_t(s.f_bavail) * uint64_t(s.f_bsize);
#else
  struct statvfs s;
  if (!h_ || ::fstatvfs(h_->fd, &s)) return std::nullopt;
  return uint64_t(s.f_bavail) * uint64_t(s.f_frsize);
#endif
}

uint64_t Dir::biggest() const {
  constexpr uint64_t kFat = 0xFFFFFFFFull;
#ifdef __APPLE__
  struct statfs s;
  return h_ && !::fstatfs(h_->fd, &s) && !::strcmp(s.f_fstypename, "msdos") ? kFat : 0;
#else
  struct statfs s;
  return h_ && !::fstatfs(h_->fd, &s) && s.f_type == 0x4d44 ? kFat : 0;
#endif
}

std::string Dir::path() const {
  if (!h_) return "";
#ifdef __APPLE__
  char p[MAXPATHLEN] = {};
  return ::fcntl(h_->fd, F_GETPATH, p) ? "" : composed(p);
#else
  char p[PATH_MAX] = {};
  const std::string link = "/proc/self/fd/" + std::to_string(h_->fd);
  return ::readlink(link.c_str(), p, sizeof p - 1) < 0 ? "" : p;
#endif
}

std::vector<Root> roots() {
  std::vector<Root> all = {{"/", "", std::nullopt}};
#ifdef __APPLE__
  // (the system's own disk is there too: a link to "/", which says its name)
  if (DIR* d = ::opendir("/Volumes")) {
    while (const dirent* one = ::readdir(d)) {
      const std::string name = one->d_name, path = "/Volumes/" + name;
      struct stat s;
      char to[PATH_MAX];
      if (name[0] == '.' || ::lstat(path.c_str(), &s)) continue;
      if (S_ISLNK(s.st_mode)) {
        const ssize_t n = ::readlink(path.c_str(), to, sizeof to);
        if (n == 1 && to[0] == '/') all[0].name = composed(name.c_str());
      } else if (S_ISDIR(s.st_mode)) {
        struct statfs f;
        if (!::statfs(path.c_str(), &f) && path == f.f_mntonname) all.push_back({path, composed(name.c_str()), std::nullopt});
      }
    }
    ::closedir(d);
  }
#endif
  for (Root& r : all) {
    Error e;
    if (const Dir d = Dir::open(r.path, e)) r.free = d.freeBytes();
  }
  return all;
}

bool split(const std::string& path, std::string& folder, std::string& name) {
  std::string p = path;
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  const size_t cut = p.rfind('/');
  if (cut == std::string::npos || cut + 1 == p.size()) return false;
  folder = cut ? p.substr(0, cut) : "/";
  name = composed(p.c_str() + cut + 1);
  return names::single(name);
}

}  // namespace ss::disk
