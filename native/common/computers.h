// The home screen's two lists, the same on the Mac and on Windows: the account's computers (Gépek) – what each is
// doing, what Nézés and Irányítás open, and when one of them opens nothing, why, and what helps – and the rooms
// they share (Szobák). What the server's list says becomes words here; the apps draw them. (The page does the
// same: public/account.js, cardOf.)
#pragma once

#include <string>
#include <vector>

#include "control_panel.h"
#include "json.h"

namespace ss::home {

constexpr size_t kMaxComputers = 20; // (the server keeps no more)

struct Room {
  std::string code, kind;
};

struct Computer {
  std::string id, name, os;
  bool own = false;           // the one this app runs on
  bool online = false;
  std::string state;          // "Windows · Elérhető"
  std::string help;           // why a button does nothing now, and what helps (empty: both work)
  std::string watch, control; // the rooms the two buttons open (empty: not now)
};

/** What a computer shares. Its always-available room and what its user shares can go on side by side; a server from
 *  before that tells one of them. */
inline std::vector<Room> roomsOf(const Json& c) {
  std::vector<Room> out;
  if (!c["online"].b(false)) return out;
  if (c["rooms"].isArray()) {
    for (const Json& r : c["rooms"].items())
      if (r["code"].isString()) out.push_back({r["code"].str(), r["kind"].str("screen")});
  } else if (c["room"].isString()) {
    out.push_back({c["room"].str(), c["kind"].str("screen")});
  }
  return out;
}

inline std::string systemName(const std::string& os) { return os == "mac" ? "Mac" : os == "windows" ? "Windows" : os; }

/** One computer of the account's list (`own`: this app's id in it). */
inline Computer computer(const Json& c, const std::string& own) {
  Computer out;
  out.id = c["id"].str("");
  out.name = c["name"].str("");
  out.os = c["os"].str("");
  out.own = !own.empty() && out.id == own;
  out.online = c["online"].b(false);
  std::string kind;
  for (const Room& r : roomsOf(c)) {
    if (panel::controlKind(r.kind) && out.control.empty()) out.control = out.watch = r.code, kind = r.kind;
    else if (out.watch.empty()) out.watch = r.code, kind = r.kind;
  }
  std::string what;
  if (out.own) {
    what = "Ez a gép";
    out.help = out.control.empty() ? "A többi eszközöd most nem éri el. Ehhez kapcsold be az állandó elérést." : "A többi eszközöd eléri.";
    out.watch.clear(); // (its own screen: nothing to open here)
    out.control.clear();
  } else if (!out.online) {
    what = "Offline";
    out.help = "Kapcsold be a gépet, és indítsd el rajta a Zeylut.";
  } else if (out.watch.empty()) {
    what = "Online";
    out.help = "Most nem érhető el innen. Kapcsold be rajta az állandó elérést, vagy indíts rajta megosztást.";
  } else if (out.control.empty()) {
    what = kind == "cinema" ? "Mozit vetít" : "Képernyőt oszt meg";
    out.help = "Most csak nézhető. Az irányításhoz kapcsold be rajta az állandó elérést.";
  } else {
    what = kind == "gaming" ? "Elérhető játékra" : "Elérhető";
  }
  const std::string system = systemName(out.os);
  out.state = system.empty() ? what : system + " · " + what;
  return out;
}

/** Gépek: every computer of the account, this one too. */
inline std::vector<Computer> computers(const Json& account) {
  std::vector<Computer> out;
  if (!account["computers"].isArray()) return out;
  for (const Json& c : account["computers"].items()) {
    if (out.size() >= kMaxComputers) break;
    out.push_back(computer(c, account["computer"].str("")));
  }
  return out;
}

struct OpenRoom {
  std::string code, title, state; // "ANNA-PC", "Képernyőmegosztás · csak nézés · kód: abc123"
  bool own = false;               // shared from this computer: nothing to go in to here
};

/** Szobák: what the account's computers share now. (A computer's own background connection is no room to go in to: that
 *  is under Gépek.) */
inline std::vector<OpenRoom> openRooms(const Json& account) {
  std::vector<OpenRoom> out;
  if (!account["computers"].isArray()) return out;
  const std::string own = account["computer"].str("");
  for (const Json& c : account["computers"].items())
    for (const Room& r : roomsOf(c))
      if (!panel::controlKind(r.kind))
        out.push_back({r.code, c["name"].str(""), std::string(r.kind == "cinema" ? "Mozi" : "Képernyőmegosztás") + " · csak nézés · kód: " + r.code,
                       !own.empty() && c["id"].str("") == own});
  return out;
}

/** The account's computer that shares this room (none: nullptr) – for its name, and what it runs. */
inline const Json* computerSharing(const Json& account, const std::string& code) {
  if (code.empty() || !account["computers"].isArray()) return nullptr;
  for (const Json& c : account["computers"].items())
    for (const Room& r : roomsOf(c))
      if (r.code == code) return &c;
  return nullptr;
}

}  // namespace ss::home
