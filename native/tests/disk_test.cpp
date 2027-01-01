// Files and folders by their name in an open folder (core/disk.h), and what a name may be (core/names.h): nothing leads out of
// the folder – no "..", no link, no junction, no stream of a Windows file –, a name is taken in one step, or not at all. In a
// folder of its own under the system's temporary one, which is removed at the end.
#include "disk.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "bytes.h"
#include "crypto.h"
#include "file_hash.h"
#include "names.h"

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace ss;
using disk::Dir;
using disk::Entry;
using disk::Error;
using disk::Kind;
namespace fs = std::filesystem;

namespace {

int checks = 0, failures = 0;
void check(bool ok, const std::string& what, int line) {
  ++checks;
  if (ok) return;
  ++failures;
  std::printf("HIBA (%d. sor): %s\n", line, what.c_str());
}
#define CHECK(ok, what) check((ok), (what), __LINE__)

fs::path wide(const std::string& s) { return fs::u8path(s); }
void put(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }
std::string get(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

/* ------------------------------------------------ names */

void someNames() {
  using names::System;
  for (const char* good : {"a", "kép.jpg", "árvíztűrő tükörfúrógép.txt", "日本語", "😀.png", ".rejtett", "a b", "..x", "x..", "-", "a'b\"c"}) CHECK(names::single(good), std::string("elutasított név: ") + good);
  for (const std::string& bad : {std::string(), std::string("."), std::string(".."), std::string("a/b"), std::string("a\\b"), std::string("/"), std::string("..\\x"), std::string("a\0b", 3), std::string("\xC3"), std::string("\xC0\xAF"),
                                 std::string("\xED\xA0\x80"), std::string("\xF4\x90\x80\x80"), std::string("\xE0\x80\xAF"), std::string("a\xFF"), std::string(256, 'x')})
    CHECK(!names::single(bad), "elfogadott név: " + bad.substr(0, 20));
  CHECK(names::single(std::string(255, 'x')), "a leghosszabb név");
  // what Windows does not have
  const std::map<std::string, std::string> fitting = {
      {"rendes név.txt", "rendes név.txt"}, {"a:b?.txt", "a_b_.txt"}, {"x. ", "x_"}, {"NUL", "_NUL"}, {"nul.txt", "_nul.txt"}, {"Com1.log", "_Com1.log"}, {"COM10.log", "COM10.log"}, {"LPT¹", "_LPT¹"},
      {"con .txt", "_con .txt"}, {"console.txt", "console.txt"}, {"<|>*\"", "_____"}, {"\x01\x1F", "__"}, {"...", "_"}, {"aux", "_aux"}, {"CONIN$", "_CONIN$"}, {"a\tb", "a_b"}};
  for (const auto& [name, to] : fitting) {
    CHECK(names::fitting(name, System::Windows) == to, name + " → " + names::fitting(name, System::Windows) + ", nem " + to);
    CHECK(names::fits(name, System::Windows) == (name == to), "fits: " + name);
    CHECK(names::fits(names::fitting(name, System::Windows), System::Windows), "az illesztett név sem jó: " + name);
  }
  CHECK(names::fitting("a:b?.txt", System::Mac) == "a:b?.txt" && names::fits("NUL", System::Mac), "a Macen ezek rendes nevek");
  for (const std::string& bad : {std::string(), std::string("."), std::string(".."), std::string("a/b"), std::string("../../x"), std::string("a\0b", 3), std::string(300, 'x') + ".tar.gz", "á" + std::string(260, 'e')})
    for (System s : {System::Windows, System::Mac, System::Other}) CHECK(names::single(names::fitting(bad, s)), "az illesztett név nem egy név: " + bad.substr(0, 20));
  const std::string longest = names::fitting(std::string(300, 'x') + ".jpeg", System::Mac);
  CHECK(longest.size() == 255 && longest.substr(250) == ".jpeg", "a hosszú név a végződését megtartja");
  CHECK(names::another("kép.jpg", 2) == "kép (2).jpg" && names::another("mentés.tar.gz", 3) == "mentés (3).tar.gz" && names::another(".rejtett", 2) == ".rejtett (2)" && names::another("Mappa", 12) == "Mappa (12)",
        "a következő szabad név");
  for (const std::string& n : {std::string(255, 'x'), std::string(250, 'x') + ".jpg", "á" + std::string(253, 'e'), "Az első mondat. " + std::string(230, 'y')}) {
    const std::string next = names::another(n, 4711);
    CHECK(names::single(next) && next != n && next.find(" (4711)") != std::string::npos, "a leghosszabb név következője: " + next);
  }
  CHECK(names::isPartial(names::partial("00112233445566778899aabbccddeeff", 7)) && names::single(names::partial(std::string(64, 'a'), ~0u)), "a félkész fájl neve");
  for (const char* n : {".zeylu-.resz", "zeylu-12-3.resz", ".zeylu-12-3.resz.txt", ".zeylu-valami-3.resz", ".zeylu-../../x-1.resz"}) CHECK(!names::isPartial(n), std::string("nem a mi félkész fájlunk: ") + n);
}

/* ------------------------------------------------ the hash */

void hash() {
  const std::pair<std::string, std::string> known[] = {{"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
                                                       {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
                                                       {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"}};
  for (const auto& [text, want] : known) {
    FileHash h;
    h.update(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    CHECK(FileHash::hex(h.digest()) == want && FileHash::hex(h.digest()) == want, "SHA-256(\"" + text + "\")");
  }
  // in pieces of any size, read and copied on the way: the same as at once, and as the core's own
  Bytes all(1000003);
  for (size_t i = 0; i < all.size(); i++) all[i] = uint8_t(i * 2654435761u >> 11);
  FileHash h, half;
  for (size_t at = 0, n = 1; at < all.size(); at += n, n = (n * 7 + 3) % 70000 + 1) {
    n = std::min(n, all.size() - at);
    h.update(&all[at], n);
    (void)h.digest();
    if (at < all.size() / 2) half = h;
  }
  uint8_t want[32];
  sha256(all.data(), all.size(), want);
  const FileHash::Digest d = h.digest();
  CHECK(!std::memcmp(d.data(), want, 32) && h.bytes() == all.size(), "darabonként ugyanaz");
  FileHash rest(half);
  rest.update(&all[size_t(half.bytes())], all.size() - size_t(half.bytes()));
  CHECK(rest.digest() == d && half.digest() != d, "másolatból folytatva ugyanaz, az eredeti nem változott");
  FileHash::Digest back;
  CHECK(FileHash::fromHex(FileHash::hex(d), back) && back == d && !FileHash::fromHex("xyz", back) && !FileHash::fromHex(std::string(64, 'g'), back), "kiírva és visszaolvasva");
  Bytes big(64 << 20, 7);
  const auto from = std::chrono::steady_clock::now();
  FileHash speed;
  speed.update(big.data(), big.size());
  (void)speed.digest();
  std::printf("SHA-256 itt: %.0f MB/s\n", 64 * 1.048576 / std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count());
}

/* ------------------------------------------------ the disk */

struct Temp {
  fs::path at;
  Temp() {
    at = fs::temp_directory_path() / ("zeylu-disk-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(at);
  }
  ~Temp() {
    std::error_code e;
    fs::remove_all(at, e);
  }
};

/** A link to a folder: a symbolic one, on Windows a junction (which anybody may make). */
bool linkTo(const fs::path& target, const fs::path& link) {
#ifdef _WIN32
  if (!CreateDirectoryW(link.c_str(), nullptr)) return false;
  const HANDLE h = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  const std::wstring name = L"\\??\\" + target.wstring();
  std::vector<uint8_t> b(16 + (name.size() + 2) * 2);
  auto put16 = [&](size_t at, size_t v) { b[at] = uint8_t(v), b[at + 1] = uint8_t(v >> 8); };
  const uint32_t tag = 0xA0000003; // IO_REPARSE_TAG_MOUNT_POINT
  std::memcpy(&b[0], &tag, 4);
  put16(4, b.size() - 8);
  put16(10, name.size() * 2);
  put16(12, name.size() * 2 + 2);
  std::memcpy(&b[16], name.data(), name.size() * 2);
  DWORD n = 0;
  const bool ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, b.data(), DWORD(b.size()), nullptr, 0, &n, nullptr);
  CloseHandle(h);
  return ok;
#else
  return !::symlink(target.c_str(), link.c_str());
#endif
}

void folders() {
  Temp temp;
  const fs::path in = temp.at / "bent", out = temp.at / "kint";
  fs::create_directories(in / wide("Képek") / "2026");
  fs::create_directories(out);
  put(out / "titok.txt", "kinti");
  put(in / "a.txt", "hello");
  put(in / wide("árvíztűrő 😀.txt"), "ékezet");
  put(in / ".rejtett", "");
  CHECK(linkTo(out, in / "ki"), "nem sikerült hivatkozást készíteni a próbához");

  Error e;
  const Dir root = Dir::open(in.u8string(), e);
  CHECK(root && e == Error::None, std::string("a mappa nem nyílt meg: ") + disk::word(e));
  if (!root) return;
  CHECK(!Dir::open((in / "nincs").u8string(), e) && e == Error::Missing, "nem létező mappa");
  CHECK(!Dir::open((in / "a.txt").u8string(), e) && e != Error::None, "egy fájl nem mappa");

  std::map<std::string, Entry> all;
  CHECK(root.list([&](const Entry& one) { return all[one.name] = one, true; }) == Error::None && all.size() == 5, "a mappa listája: " + std::to_string(all.size()));
  CHECK(all["a.txt"].kind == Kind::File && all["a.txt"].size == 5 && !all["a.txt"].hidden && all["Képek"].kind == Kind::Folder && all[".rejtett"].hidden, "a lista adatai");
  CHECK(all.count("árvíztűrő 😀.txt") == 1, "ékezetes név a listában");
  CHECK(all["ki"].kind == Kind::Link, "a hivatkozás hivatkozásnak látszik");
  int seen = 0;
  root.list([&](const Entry&) { return ++seen < 2; });
  CHECK(seen == 2, "a felsorolás megállítható");

  // no way out
  CHECK(!root.folder("ki", e) && e == Error::Link, std::string("átment a hivatkozáson: ") + disk::word(e));
  CHECK(!root.makeFolder("ki", e) && e == Error::Link, std::string("a hivatkozásba készített volna: ") + disk::word(e));
  for (const char* name : {"..", ".", "", "../kint", "ki/titok.txt", "ki\\titok.txt", "Képek/2026", "a.txt/"}) {
    Entry one;
    CHECK(!root.folder(name, e) && e == Error::Name, std::string("mappának elfogadta: ") + name);
    CHECK(!root.read(name, e) && e == Error::Name, std::string("fájlnak elfogadta: ") + name);
    CHECK(!root.create(name, e) && e == Error::Name, std::string("készített volna ilyet: ") + name);
    CHECK(root.look(name, one) == Error::Name && root.removeFile(name) == Error::Name && root.place("a.txt", name, true) == Error::Name, std::string("megnézte vagy elvitte volna: ") + name);
  }
  CHECK(!root.read("ki", e), "a hivatkozást fájlként olvasta");
#ifdef _WIN32
  CHECK(!root.create("a.txt:masik", e) && !root.read("a.txt:masik", e) && !root.create("NUL", e) && !root.create("x.", e) && !root.makeFolder("con", e), "Windowson nem fájlnév, mégis elfogadta");
#else
  CHECK(!::symlink("a.txt", (in / "fajl-hivatkozas").c_str()) && !root.read("fajl-hivatkozas", e) && e == Error::Link, "a fájlra mutató hivatkozást követte");
  CHECK(!root.reopen("fajl-hivatkozas", e) && root.place("a.txt", "fajl-hivatkozas", true) == Error::Link, "a hivatkozás helyére írt volna");
  CHECK(!::mkfifo((in / "cso").c_str(), 0600) && !root.read("cso", e) && e == Error::NotFile, "egy csövet fájlnak vett (vagy várt rá)");
#endif
  CHECK(get(out / "titok.txt") == "kinti" && std::distance(fs::directory_iterator(out), fs::directory_iterator()) == 1, "a kinti mappa megváltozott");

  // deeper, and from there
  const Dir pictures = root.folder("Képek", e), year = pictures.folder("2026", e);
  CHECK(pictures && year, "almappa");
  CHECK(year.path().size() > in.u8string().size() && year.path().find("2026") != std::string::npos, "a mappa helye: " + year.path());
  bool made = false;
  const Dir fresh = year.makeFolder("új mappa", e, &made);
  CHECK(fresh && made && fs::is_directory(in / wide("Képek") / "2026" / wide("új mappa")), "új mappa");
  CHECK(year.makeFolder("új mappa", e, &made) && !made, "a meglévő mappa jó");
  CHECK(!root.makeFolder("a.txt", e), "fájl helyén mappa");
  CHECK(year.freeBytes() && *year.freeBytes() > 0 && year.biggest() == 0, "szabad hely");
#ifdef _WIN32
  // (while it is open nobody puts another in its place)
  std::error_code moved;
  fs::rename(in / wide("Képek") / "2026", in / "mashova", moved);
  CHECK(bool(moved), "egy megnyitott mappát el lehetett vinni");
#else
  // (whatever its path means meanwhile, this one stays what it was)
  fs::rename(in / wide("Képek"), in / "mashova");
  CHECK(linkTo(out, in / wide("Képek")), "csere");
  CHECK(year.create("ide.txt", e) && fs::exists(in / "mashova" / "2026" / "ide.txt") && !fs::exists(out / "2026"), "a mappa kicserélt útján kijutott");
#endif
}

void files() {
  Temp temp;
  Error e;
  const Dir d = Dir::open(temp.at.u8string(), e);
  CHECK(bool(d), "a mappa nem nyílt meg");
  const std::string part = names::partial("0123456789abcdef0123456789abcdef", 3);
  Entry one;
  {
    disk::File f = d.create(part, e);
    CHECK(f && !d.create(part, e) && e == Error::Exists, "kétszer készült el ugyanaz");
    const std::string text = "0123456789";
    CHECK(f.write(reinterpret_cast<const uint8_t*>(text.data()), text.size(), 0) && f.write(reinterpret_cast<const uint8_t*>("XY"), 2, 4) && f.flush(), "írás");
    uint8_t b[32];
    CHECK(f.read(b, sizeof b, 0) == 10 && !std::memcmp(b, "0123XY6789", 10) && f.read(b, sizeof b, 8) == 2 && f.read(b, sizeof b, 10) == 0 && f.read(b, sizeof b, 99) == 0, "olvasás");
    CHECK(f.cut(6) && f.look(one) && one.size == 6 && one.kind == Kind::File && one.id, "levágás");
    CHECK(f.setModified(1700000000123) && f.look(one) && std::llabs(one.modified - 1700000000123) < 2000, "a módosítás ideje");
  }
  CHECK(d.look(part, one) == Error::None && one.hidden && one.size == 6, "a félkész fájl rejtett");
  put(temp.at / wide("kész.txt"), "a régi");
  CHECK(d.place(part, "kész.txt", false) == Error::Exists && get(temp.at / wide("kész.txt")) == "a régi", "felülírta a meglévőt");
  CHECK(d.place(part, "kész (2).txt", false) == Error::None && get(temp.at / wide("kész (2).txt")) == "0123XY" && d.look(part, one) == Error::Missing, "végleges név");
  CHECK(d.look("kész (2).txt", one) == Error::None && !one.hidden, "a kész fájl nem rejtett");
  {
    disk::File f = d.reopen("kész (2).txt", e);
    CHECK(f && f.write(reinterpret_cast<const uint8_t*>("!"), 1, 6), "folytatás");
  }
  CHECK(d.place("kész (2).txt", "kész.txt", true) == Error::None && get(temp.at / wide("kész.txt")) == "0123XY!", "csere kérésre");
  CHECK(d.place("nincs", "akárhova", false) == Error::Missing, "nem létező fájl");
  fs::create_directory(temp.at / "mappa");
  CHECK(d.place("kész.txt", "mappa", true) != Error::None && fs::is_directory(temp.at / "mappa") && fs::exists(temp.at / wide("kész.txt")), "mappa helyére fájlt tett");
  CHECK(!d.read("mappa", e) && !d.reopen("nincs", e) && e == Error::Missing, "mappa nem fájl");
  put(temp.at / "mappa" / "x", "1");
  CHECK(d.removeFolder("mappa") != Error::None && fs::exists(temp.at / "mappa" / "x"), "nem üres mappát törölt");
  CHECK(d.removeFile("kész.txt") == Error::None && d.removeFile("kész.txt") == Error::Missing, "törlés");
  // places beyond 4 GiB and 1 TiB (a hole in the file: it takes no room)
  {
    disk::File f = d.create("messze", e);
    const uint64_t away = (uint64_t(1) << 40) + 5;
    uint8_t b[4] = {};
    if (f && f.write(reinterpret_cast<const uint8_t*>("vége"), 4, away)) {
      CHECK(f.look(one) && one.size == away + 4 && f.read(b, 4, away) == 4 && !std::memcmp(b, "vége", 4), "1 TiB fölötti hely");
      uint8_t zero[3] = {1, 1, 1};
      CHECK(f.read(zero, 3, (uint64_t(1) << 32) - 1) == 3 && !zero[0] && !zero[1] && !zero[2], "4 GiB határán");
    } else {
      std::printf("(ezen a lemezen nem lehet 1 TiB fölé írni: %s)\n", disk::word(f.error()));
    }
  }
  d.removeFile("messze");
  std::string folder, name;
  CHECK(disk::split((temp.at / wide("ő.txt")).u8string(), folder, name) && name == "ő.txt" && Dir::open(folder, e), "út szétvágása");
  CHECK(disk::split(temp.at.u8string() + "/", folder, name) && name == temp.at.filename().u8string(), "mappa útja / jellel a végén");
#ifdef _WIN32
  CHECK(disk::split("C:\\x.txt", folder, name) && folder == "C:\\" && name == "x.txt" && !disk::split("C:\\", folder, name), "meghajtó gyökere");
#else
  CHECK(disk::split("/x.txt", folder, name) && folder == "/" && name == "x.txt" && !disk::split("/", folder, name), "a gyökér");
#endif
}

void deep() {
  Temp temp;
  Error e;
  std::vector<Dir> chain{Dir::open(temp.at.u8string(), e)};
  for (int i = 0; i < 60 && chain.back(); i++) chain.push_back(chain.back().makeFolder("egy hosszabb nevű almappa " + std::to_string(i), e));
  CHECK(chain.size() == 61 && chain.back(), std::string("60 szint mélyen: ") + disk::word(e));
  { // … and by its whole path, longer than the 260 letters that an ordinary one may have on Windows
    const std::string whole = chain[12].path();
    const Dir there = Dir::open(whole, e);
    Entry one;
    CHECK(whole.size() > 300 && there && there.look("egy hosszabb nevű almappa 12", one) == Error::None && one.kind == Kind::Folder && there.path() == whole, std::string("hosszú útvonal: ") + disk::word(e) + " " + whole);
  }
  disk::File f = chain.back().create("alján.txt", e);
  CHECK(bool(f), std::string("fájl az alján: ") + disk::word(e));
  int found = 0;
  chain.back().list([&](const Entry& one) { return found += one.name == "alján.txt", true; });
  CHECK(found == 1, "az alján lévő fájl a listában");
  f = disk::File();
  chain.back().removeFile("alján.txt");
  while (chain.size() > 1) { // (from below: a path this long is too long for the test's own clean-up)
    chain.pop_back();
    if (chain.back().removeFolder("egy hosszabb nevű almappa " + std::to_string(chain.size() - 1)) != Error::None) break;
  }
  CHECK(chain.size() == 1, "a mély mappák eltávolítása");
}

void drives() {
  const std::vector<disk::Root> all = disk::roots();
  size_t open = 0, room = 0;
  std::string names;
  for (const disk::Root& r : all) {
    disk::Error e;
    open += bool(Dir::open(r.path, e)), room += r.free && *r.free > 0;
    names += (names.empty() ? "" : ", ") + r.path;
  }
  std::printf("a gép meghajtói: %s\n", names.c_str());
#ifdef _WIN32
  CHECK(!all.empty() && all[0].path.size() == 3 && all[0].path.compare(1, 2, ":\\") == 0, "a meghajtók a betűjükkel kezdődnek");
#else
  CHECK(!all.empty() && all[0].path == "/", "az első a rendszeré");
#endif
  CHECK(open == all.size() && room > 0, "mindegyik nyitható, és tudni, mennyi a szabad hely");
}

}  // namespace

int main() {
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
#endif
  someNames();
  hash();
  folders();
  files();
  deep();
  drives();
  std::printf("%d ellenőrzés, %d hiba\n", checks, failures);
  return failures ? 1 : 0;
}
