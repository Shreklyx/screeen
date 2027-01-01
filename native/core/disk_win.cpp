// (Windows: see disk.h) A folder is held open without FILE_SHARE_DELETE, and so is every one before it that was gone through
// here: until it is let go, nobody can rename it, delete it or put a junction in its place – what is reached by its path is
// what was looked at. Paths begin with \\?\ : no length limit, and no name means anything else than itself.
#include "disk.h"

#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <cwchar>

#include "names.h"

namespace ss::disk {

namespace {

constexpr DWORD kSurrogate = 0x20000000; // (a reparse point that stands for something elsewhere: a link, a junction)
constexpr int64_t kEpoch = 116444736000000000; // 1970 in FILETIME's 100 ns

Error of(DWORD e) {
  switch (e) {
    case ERROR_SUCCESS: return Error::None;
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_BAD_NETPATH: case ERROR_NOT_READY: return Error::Missing;
    case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: case ERROR_PRIVILEGE_NOT_HELD: return Error::Denied;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_USER_MAPPED_FILE: return Error::Busy;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: case ERROR_DISK_QUOTA_EXCEEDED: return Error::Full;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: case ERROR_DIR_NOT_EMPTY: return Error::Exists;
    case ERROR_INVALID_NAME: case ERROR_FILENAME_EXCED_RANGE: case ERROR_NO_UNICODE_TRANSLATION: return Error::Name;
    case ERROR_FILE_TOO_LARGE: return Error::Big;
    case ERROR_DIRECTORY: return Error::NotFolder;
    default: return Error::Io;
  }
}

bool wide(const std::string& s, std::wstring& w) {
  const int n = s.empty() ? 0 : MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
  w.assign(size_t(n), L'\0');
  return n > 0 && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), &w[0], n) == n;
}
bool narrow(const std::wstring& w, std::string& s) {
  const int n = w.empty() ? 0 : WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  s.assign(size_t(n), '\0');
  return n > 0 && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), &s[0], n, nullptr, nullptr) == n;
}

int64_t ms(const FILETIME& t) { return (int64_t(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) - kEpoch) / 10000; }

void fill(DWORD attributes, DWORD tag, uint64_t size, const FILETIME& written, Entry& e) {
  const bool link = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && (tag & kSurrogate);
  e.kind = link ? Kind::Link : attributes & FILE_ATTRIBUTE_DIRECTORY ? Kind::Folder : attributes & FILE_ATTRIBUTE_DEVICE ? Kind::Other : Kind::File;
  e.size = e.kind == Kind::File ? size : 0;
  e.modified = ms(written);
  e.hidden = attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
}

bool fill(HANDLE h, Entry& e) {
  BY_HANDLE_FILE_INFORMATION i;
  FILE_ATTRIBUTE_TAG_INFO t = {};
  if (!GetFileInformationByHandle(h, &i)) return false;
  if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &t, sizeof t)) t.ReparseTag = i.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ? kSurrogate : 0;
  fill(i.dwFileAttributes, t.ReparseTag, uint64_t(i.nFileSizeHigh) << 32 | i.nFileSizeLow, i.ftLastWriteTime, e);
  e.id = uint64_t(i.nFileIndexHigh) << 32 | i.nFileIndexLow;
  return true;
}

/** One name that a path can end in: nothing that means a stream of a file, or many names. */
bool usable(const std::string& name, std::wstring& w) {
  return names::single(name) && name.find_first_of("<>:\"|?*") == std::string::npos && std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20; }) && wide(name, w);
}

struct Closer {
  HANDLE h;
  ~Closer() {
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
  }
};

}  // namespace

/* ---- a file */

struct File::Handle {
  HANDLE h;
  explicit Handle(HANDLE f) : h(f) {}
  ~Handle() { CloseHandle(h); }
};
File::File() = default;
File::File(File&&) noexcept = default;
File& File::operator=(File&&) noexcept = default;
File::~File() = default;

long long File::read(uint8_t* to, size_t n, uint64_t at) {
  size_t got = 0;
  while (h_ && got < n) {
    OVERLAPPED where = {};
    where.Offset = DWORD(at + got);
    where.OffsetHigh = DWORD((at + got) >> 32);
    DWORD k = 0;
    if (!ReadFile(h_->h, to + got, DWORD(std::min<size_t>(n - got, 1u << 30)), &k, &where)) {
      if (GetLastError() == ERROR_HANDLE_EOF) break;
      error_ = of(GetLastError());
      return -1;
    }
    if (!k) break;
    got += k;
  }
  if (h_) return (long long)got;
  error_ = Error::Io;
  return -1;
}

bool File::write(const uint8_t* from, size_t n, uint64_t at) {
  while (h_ && n) {
    OVERLAPPED where = {};
    where.Offset = DWORD(at);
    where.OffsetHigh = DWORD(at >> 32);
    DWORD k = 0;
    if (!WriteFile(h_->h, from, DWORD(std::min<size_t>(n, 1u << 30)), &k, &where) || !k) {
      error_ = k ? Error::Io : of(GetLastError());
      if (error_ == Error::None) error_ = Error::Io;
      return false;
    }
    from += k, at += k, n -= k;
  }
  return bool(h_);
}

bool File::cut(uint64_t length) {
  FILE_END_OF_FILE_INFO i;
  i.EndOfFile.QuadPart = LONGLONG(length);
  if (h_ && SetFileInformationByHandle(h_->h, FileEndOfFileInfo, &i, sizeof i)) return true;
  error_ = of(GetLastError());
  return false;
}

bool File::flush() {
  if (h_ && FlushFileBuffers(h_->h)) return true;
  error_ = of(GetLastError());
  return false;
}

bool File::look(Entry& e) const {
  if (h_ && fill(h_->h, e)) return true;
  error_ = of(GetLastError());
  return false;
}

bool File::setModified(int64_t when) {
  const uint64_t t = uint64_t(std::max<int64_t>(when, 0) * 10000 + kEpoch);
  FILETIME f;
  f.dwLowDateTime = DWORD(t);
  f.dwHighDateTime = DWORD(t >> 32);
  return h_ && SetFileTime(h_->h, nullptr, nullptr, &f);
}

void File::setRuns() {}

/* ---- a folder */

struct Dir::Handle {
  HANDLE h;
  std::wstring path;                    // \\?\C:\…
  std::shared_ptr<const Handle> before; // (kept open as long as this one)
  Handle(HANDLE handle, std::wstring p, std::shared_ptr<const Handle> b) : h(handle), path(std::move(p)), before(std::move(b)) {}
  ~Handle() { CloseHandle(h); }
  std::wstring with(const std::wstring& name) const { return path.back() == L'\\' ? path + name : path + L'\\' + name; }
};
Dir::Dir() = default;

namespace {
constexpr DWORD kFolder = FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE, kPinned = FILE_SHARE_READ | FILE_SHARE_WRITE;
constexpr DWORD kAnybody = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
}

/** One that is too long for an ordinary path: made plain (after the sign no name in it has a meaning of its own), then signed. */
static std::wstring signedPath(const std::wstring& w) {
  if (w.size() < 248 || w.compare(0, 4, L"\\\\?\\") == 0 || w.compare(0, 4, L"\\\\.\\") == 0) return w;
  std::wstring whole(w.size() + MAX_PATH, L'\0');
  const DWORD n = GetFullPathNameW(w.c_str(), DWORD(whole.size()), &whole[0], nullptr);
  if (!n || n >= whole.size()) return w;
  whole.resize(n);
  return whole.compare(0, 2, L"\\\\") == 0 ? L"\\\\?\\UNC\\" + whole.substr(2) : L"\\\\?\\" + whole;
}

Dir Dir::open(const std::string& path, Error& e) {
  Dir d;
  std::wstring w;
  if (!wide(path, w)) return e = Error::Name, d;
  std::replace(w.begin(), w.end(), L'/', L'\\');
  if (w.size() == 2 && w[1] == L':') w += L'\\'; // (C: alone would be wherever the program is on it)
  const HANDLE h = CreateFileW(signedPath(w).c_str(), kFolder, kPinned, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (h == INVALID_HANDLE_VALUE) return e = of(GetLastError()), d;
  // where that really is, whatever links led there
  std::wstring real(MAX_PATH, L'\0');
  DWORD n = 0;
  for (const DWORD how : {VOLUME_NAME_DOS, VOLUME_NAME_GUID}) {
    n = GetFinalPathNameByHandleW(h, &real[0], DWORD(real.size()), how);
    if (n > real.size()) {
      real.resize(n);
      n = GetFinalPathNameByHandleW(h, &real[0], DWORD(real.size()), how);
    }
    if (n) break;
  }
  Entry there;
  if (!n || n >= real.size() + 1 || !fill(h, there) || there.kind != Kind::Folder) {
    e = n ? Error::NotFolder : of(GetLastError());
    CloseHandle(h);
    return d;
  }
  real.resize(n);
  d.h_ = std::make_shared<Handle>(h, real, nullptr);
  return e = Error::None, d;
}

Dir Dir::folder(const std::string& name, Error& e) const {
  Dir d;
  std::wstring w;
  if (!h_ || !usable(name, w)) return e = h_ ? Error::Name : Error::Missing, d;
  const std::wstring path = h_->with(w);
  const HANDLE h = CreateFileW(path.c_str(), kFolder, kPinned, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (h == INVALID_HANDLE_VALUE) return e = of(GetLastError()), d;
  Entry there;
  e = !fill(h, there) ? of(GetLastError()) : there.kind == Kind::Link ? Error::Link : there.kind != Kind::Folder ? Error::NotFolder : Error::None;
  if (e != Error::None) return CloseHandle(h), d;
  d.h_ = std::make_shared<Handle>(h, path, h_);
  return d;
}

Dir Dir::makeFolder(const std::string& name, Error& e, bool* made) const {
  if (made) *made = false;
  std::wstring w;
  if (!h_ || !names::fits(name, names::System::Windows) || !usable(name, w)) return e = h_ ? Error::Name : Error::Missing, Dir();
  const bool now = CreateDirectoryW(h_->with(w).c_str(), nullptr);
  if (!now && GetLastError() != ERROR_ALREADY_EXISTS) return e = of(GetLastError()), Dir();
  if (made) *made = now;
  return folder(name, e);
}

Error Dir::list(const std::function<bool(const Entry&)>& each) const {
  if (!h_) return Error::Missing;
  WIN32_FIND_DATAW f;
  const HANDLE h = FindFirstFileExW(h_->with(L"*").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
  if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? Error::None : of(GetLastError());
  Error e = Error::None;
  do {
    if (!std::wcscmp(f.cFileName, L".") || !std::wcscmp(f.cFileName, L"..")) continue;
    Entry entry;
    fill(f.dwFileAttributes, f.dwReserved0, uint64_t(f.nFileSizeHigh) << 32 | f.nFileSizeLow, f.ftLastWriteTime, entry);
    if (!narrow(f.cFileName, entry.name)) { // (half a letter: nobody else could say this name)
      entry.name = "?";
      entry.kind = Kind::Other;
    }
    entry.hidden = entry.hidden || entry.name[0] == '.';
    if (!each(entry)) break;
  } while (FindNextFileW(h, &f) || (GetLastError() != ERROR_NO_MORE_FILES && (e = of(GetLastError()), false)));
  FindClose(h);
  return e;
}

Error Dir::look(const std::string& name, Entry& entry) const {
  std::wstring w;
  if (!h_ || !usable(name, w)) return h_ ? Error::Name : Error::Missing;
  const Closer c{CreateFileW(h_->with(w).c_str(), FILE_READ_ATTRIBUTES, kAnybody, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
  if (c.h == INVALID_HANDLE_VALUE || !fill(c.h, entry)) return of(GetLastError());
  entry.name = name;
  entry.hidden = entry.hidden || name[0] == '.';
  return Error::None;
}

namespace {
/** Whether both are one file. */
bool same(HANDLE a, HANDLE b) {
  BY_HANDLE_FILE_INFORMATION x, y;
  return GetFileInformationByHandle(a, &x) && GetFileInformationByHandle(b, &y) && x.dwVolumeSerialNumber == y.dwVolumeSerialNumber && x.nFileIndexHigh == y.nFileIndexHigh &&
         x.nFileIndexLow == y.nFileIndexLow;
}

/** Only a real file: what is opened is what was looked at, nothing that was put in its place in between. (Not opened as the
 *  reparse point it may be: a file that is only in the cloud comes down when it is read.) */
HANDLE openFile(const std::wstring& path, DWORD how, DWORD share, DWORD flags, Error& e) {
  const Closer c{CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
  Entry there;
  e = c.h == INVALID_HANDLE_VALUE || !fill(c.h, there) ? of(GetLastError())
      : there.kind == Kind::Link                       ? Error::Link
      : there.kind != Kind::File                       ? Error::NotFile
                                                       : Error::None;
  if (e != Error::None) return INVALID_HANDLE_VALUE;
  const HANDLE h = CreateFileW(path.c_str(), how, share, nullptr, OPEN_EXISTING, flags, nullptr);
  if (h == INVALID_HANDLE_VALUE) return e = of(GetLastError()), h;
  if (same(c.h, h)) return h;
  CloseHandle(h);
  return e = Error::Busy, INVALID_HANDLE_VALUE;
}
}  // namespace

static File none(Error& e, Error why) { return e = why, File(); }

File Dir::read(const std::string& name, Error& e) const {
  File f;
  std::wstring w;
  if (!h_ || !usable(name, w)) return none(e, h_ ? Error::Name : Error::Missing);
  // (another program may go on writing it: whether it changed is looked at when it has been read)
  const HANDLE h = openFile(h_->with(w), GENERIC_READ, kAnybody, FILE_FLAG_SEQUENTIAL_SCAN, e);
  if (h != INVALID_HANDLE_VALUE) f.h_.reset(new File::Handle(h));
  return f;
}

File Dir::create(const std::string& name, Error& e) const {
  File f;
  std::wstring w;
  if (!h_ || !names::fits(name, names::System::Windows) || !usable(name, w)) return none(e, h_ ? Error::Name : Error::Missing);
  const HANDLE h = CreateFileW(h_->with(w).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (h == INVALID_HANDLE_VALUE) return none(e, of(GetLastError()));
  f.h_.reset(new File::Handle(h));
  e = Error::None;
  return f;
}

File Dir::reopen(const std::string& name, Error& e) const {
  File f;
  std::wstring w;
  if (!h_ || !usable(name, w)) return none(e, h_ ? Error::Name : Error::Missing);
  const HANDLE h = openFile(h_->with(w), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, FILE_FLAG_OPEN_REPARSE_POINT, e);
  if (h != INVALID_HANDLE_VALUE) f.h_.reset(new File::Handle(h));
  return f;
}

Error Dir::place(const std::string& from, const std::string& to, bool replace) const {
  std::wstring a, b;
  if (!h_ || !usable(from, a) || !names::fits(to, names::System::Windows) || !usable(to, b)) return h_ ? Error::Name : Error::Missing;
  const std::wstring source = h_->with(a), target = h_->with(b);
  Entry there;
  if (replace && look(to, there) == Error::None && there.kind != Kind::File) return there.kind == Kind::Link ? Error::Link : Error::NotFile;
  const DWORD was = GetFileAttributesW(source.c_str());
  if (was == INVALID_FILE_ATTRIBUTES) return of(GetLastError());
  SetFileAttributesW(source.c_str(), FILE_ATTRIBUTE_NORMAL); // (it was hidden until now)
  // (a virus scanner may be looking at it just now, or another window of the app reading the one it replaces: only for a moment)
  DWORD e = ERROR_SUCCESS;
  for (const DWORD rest : {DWORD(1), DWORD(10), DWORD(20), DWORD(40), DWORD(80), DWORD(0)}) {
    if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0))) return Error::None;
    e = GetLastError();
    if (!rest || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED)) break;
    Sleep(rest);
  }
  SetFileAttributesW(source.c_str(), was);
  return of(e);
}

Error Dir::removeFile(const std::string& name) const {
  std::wstring w;
  if (!h_ || !usable(name, w)) return h_ ? Error::Name : Error::Missing;
  return DeleteFileW(h_->with(w).c_str()) ? Error::None : of(GetLastError());
}

Error Dir::removeFolder(const std::string& name) const {
  std::wstring w;
  if (!h_ || !usable(name, w)) return h_ ? Error::Name : Error::Missing;
  return RemoveDirectoryW(h_->with(w).c_str()) ? Error::None : of(GetLastError());
}

std::optional<uint64_t> Dir::freeBytes() const {
  ULARGE_INTEGER mine;
  if (!h_ || !GetDiskFreeSpaceExW(h_->with(L"").c_str(), &mine, nullptr, nullptr)) return std::nullopt;
  return uint64_t(mine.QuadPart);
}

uint64_t Dir::biggest() const {
  wchar_t kind[MAX_PATH + 1] = {};
  if (!h_ || !GetVolumeInformationByHandleW(h_->h, nullptr, 0, nullptr, nullptr, nullptr, kind, MAX_PATH)) return 0;
  return !std::wcscmp(kind, L"FAT32") || !std::wcscmp(kind, L"FAT") ? 0xFFFFFFFFull : 0;
}

std::string Dir::path() const {
  if (!h_) return "";
  std::wstring w = h_->path;
  if (w.compare(0, 8, L"\\\\?\\UNC\\") == 0) w = L"\\\\" + w.substr(8);
  else if (w.compare(0, 4, L"\\\\?\\") == 0 && w.size() > 5 && w[5] == L':') w = w.substr(4);
  std::string s;
  narrow(w, s);
  return s;
}

std::vector<Root> roots() {
  std::vector<Root> all;
  const DWORD there = GetLogicalDrives();
  // (an empty card reader must not ask for a card)
  DWORD before = 0;
  SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &before);
  for (int i = 0; i < 26; i++) {
    if (!(there & (1u << i))) continue;
    const wchar_t root[] = {wchar_t(L'A' + i), L':', L'\\', 0};
    wchar_t label[MAX_PATH + 1] = {};
    if (GetDriveTypeW(root) == DRIVE_NO_ROOT_DIR || !GetVolumeInformationW(root, label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0)) continue;
    Root r;
    narrow(root, r.path);
    narrow(label, r.name);
    ULARGE_INTEGER mine;
    if (GetDiskFreeSpaceExW(root, &mine, nullptr, nullptr)) r.free = uint64_t(mine.QuadPart);
    all.push_back(r);
  }
  SetThreadErrorMode(before, nullptr);
  return all;
}

bool split(const std::string& path, std::string& folder, std::string& name) {
  std::string p = path;
  std::replace(p.begin(), p.end(), '/', '\\');
  while (p.size() > 3 && p.back() == '\\') p.pop_back();
  const size_t cut = p.rfind('\\');
  if (cut == std::string::npos || cut + 1 == p.size()) return false;
  folder = p.substr(0, cut + (cut == 2 && p[1] == ':' ? 1 : 0)); // (C:\ is a folder, C: is not)
  name = p.substr(cut + 1);
  return names::single(name);
}

}  // namespace ss::disk
