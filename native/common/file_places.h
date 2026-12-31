// The folders of this computer that its owner lets the devices that come in use, and in which direction: chosen in the
// profile, kept in the app's settings as text, read there by the always-available agent (core/exchange.h: policy) – the same
// on the Mac and on Windows.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "crypto_core.h"
#include "json.h"
#include "names.h"

namespace ss::places {

inline constexpr size_t kMost = 40;

struct Place {
  std::string path, name; // name: as this computer calls it („Letöltések”)
  bool read = true, write = true; // files may be taken from there; put there
};

/** Which direction: what is chosen from (the index is what way() tells and setWay() takes). */
inline constexpr const char* kWays[] = {"Letöltés és feltöltés", "Csak letöltés innen", "Csak feltöltés ide"};
inline int way(const Place& p) { return p.read && p.write ? 0 : p.read ? 1 : 2; }
inline void setWay(Place& p, int way) { p.read = way != 2, p.write = way != 1; }

/* what the profile says of it */
inline constexpr const char* kView = "Nézés";
inline constexpr const char* kViewHint = "látják a képernyőt, és hallják a hangot";
inline constexpr const char* kControl = "Irányítás";
inline constexpr const char* kControlHint = "egér, billentyűzet és kontroller";
inline constexpr const char* kClip = "Vágólap";
inline constexpr const char* kClipHint = "közös azzal, aki éppen irányítja";
inline constexpr const char* kFiles = "Fájlátvitel";
inline constexpr const char* kFilesHint = "csak a lent megadott mappákban";
inline constexpr const char* kFolders = "Az eszközeid által elérhető mappák";
inline constexpr const char* kFoldersNote = "Más mappát nem érnek el. Meglévő fájlt csak kérdés után írhatnak felül. Vendég soha nem fér hozzá a fájljaidhoz.";
inline constexpr const char* kNoFolders = "Egyetlen mappa sincs megadva: így semmit sem lehet másolni.";
inline constexpr const char* kAdd = "Mappa hozzáadása…";

/** The path without a separator at its end ("/" and "C:\" stay). */
inline std::string plain(const std::string& path) {
  std::string p = path;
  while (p.size() > 1 && (p.back() == '/' || p.back() == '\\') && !(p.size() == 3 && p[1] == ':')) p.pop_back();
  return p;
}
/** As paths are compared: Windows takes small and big letters for the same. */
inline std::string key(const std::string& path) {
  std::string p = path;
  if (p.empty() || p[0] == '/') return plain(p);
  std::replace(p.begin(), p.end(), '/', '\\');
  return names::lowered(plain(p));
}
inline bool same(const std::string& a, const std::string& b) { return key(a) == key(b); }
/** Whether it is that folder, or somewhere in it. */
inline bool within(const std::string& path, const std::string& folder) {
  const std::string p = key(path), f = key(folder);
  if (p == f) return true;
  if (p.size() <= f.size() || p.compare(0, f.size(), f) != 0) return false;
  return f.back() == '/' || f.back() == '\\' || p[f.size()] == '/' || p[f.size()] == '\\';
}

/** What a transfer knows a folder by. Of its path: given back after it was taken away, it is the same one. */
inline std::string id(const std::string& path) {
  const std::string k = key(path);
  uint8_t hash[32];
  crypto::sha256(reinterpret_cast<const uint8_t*>(k.data()), k.size(), hash);
  char hex[17];
  for (int i = 0; i < 8; i++) std::snprintf(hex + 2 * i, 3, "%02x", hash[i]);
  return hex;
}

/** The last part of a path; of a drive, all of it. */
inline std::string last(const std::string& path) {
  const std::string p = plain(path);
  const size_t cut = p.find_last_of("/\\");
  return cut == std::string::npos || cut + 1 >= p.size() ? p : p.substr(cut + 1);
}

/** What they are called at the other end: two of one name are told apart by the folder they are in. */
inline std::vector<std::string> titles(const std::vector<Place>& all) {
  std::vector<std::string> t;
  for (const Place& p : all) {
    const std::string name = p.name.empty() ? last(p.path) : p.name;
    const bool twice = std::count_if(all.begin(), all.end(), [&](const Place& o) { return (o.name.empty() ? last(o.path) : o.name) == name; }) > 1;
    const std::string whole = plain(p.path);
    const size_t cut = whole.find_last_of("/\\");
    t.push_back(!twice || cut == std::string::npos || cut == 0 ? name : name + " (" + last(whole.substr(0, cut)) + ")");
  }
  return t;
}

/** As it is kept in the settings. */
inline std::string text(const std::vector<Place>& all) {
  Json j = Json::array();
  for (const Place& p : all) j.push(Json::object().set("path", p.path).set("name", p.name).set("read", p.read).set("write", p.write));
  return j.dump();
}
inline std::vector<Place> from(const std::string& text) {
  std::vector<Place> all;
  const Json kept = Json::parse(text);
  for (const Json& one : kept.items()) {
    Place p{one["path"].str(""), one["name"].str(""), one["read"].b(false), one["write"].b(false)};
    const bool whole = !p.path.empty() && (p.path[0] == '/' || p.path.compare(0, 2, "\\\\") == 0 || (p.path.size() > 2 && p.path[1] == ':'));
    if (!whole || (!p.read && !p.write) || all.size() >= kMost) continue;
    if (std::none_of(all.begin(), all.end(), [&](const Place& o) { return same(o.path, p.path); })) all.push_back(std::move(p));
  }
  return all;
}

/** One more. What speaks against it ("": it is there now). */
inline std::string add(std::vector<Place>& all, const Place& p) {
  if (all.size() >= kMost) return "Legfeljebb " + std::to_string(kMost) + " mappa adható meg.";
  for (const Place& o : all)
    if (same(o.path, p.path)) return "Ez a mappa már a listán van.";
  all.push_back(p);
  return "";
}

/** What an owner should think of before giving that folder ("": nothing special). home: the user's own folder. */
inline std::string risk(const std::string& path, const std::string& home) {
  if (same(path, home)) return "Ez a teljes saját mappád. Az alkalmazásaid adatai is benne vannak, köztük jelszavak és kulcsok lehetnek. Biztonságosabb csak azokat a mappákat megadni, amelyekre szükséged van.";
  if (within(home, path)) return "Ez a teljes meghajtó, vagy annak nagy része: az összes saját fájlod és az alkalmazásaid adatai is benne vannak, köztük jelszavak és kulcsok lehetnek.";
  if (!within(path, home)) return "";
  const std::string rest = key(path).substr(key(home).size());
  const std::string first = rest.substr(1, rest.find_first_of("/\\", 1) - 1);
  if (first == "Library" || first == "appdata" || first[0] == '.') return "Ebben a mappában alkalmazások adatai vannak, köztük jelszavak és kulcsok lehetnek.";
  return "";
}

/** What the exchange is told. */
inline Json policy(bool files, const std::vector<Place>& all) {
  const std::vector<std::string> name = titles(all);
  Json places = Json::array();
  for (size_t i = 0; i < all.size(); i++) places.push(Json::object().set("id", id(all[i].path)).set("name", name[i]).set("path", all[i].path).set("read", all[i].read).set("write", all[i].write));
  return Json::object().set("files", files).set("places", places);
}

}  // namespace ss::places
