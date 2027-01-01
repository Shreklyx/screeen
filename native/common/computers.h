// The home screen's lists, the same on the Mac and on Windows: the account's computers (Gépek) – what each is doing,
// what Nézés and Irányítás open, and when one of them opens nothing, why, and what helps –, the rooms the account opened
// (Szobák), and the devices it is signed in on (Eszközök). What the server says becomes words here; the apps draw them.
// (The page says the same – public/account.js, `words` –, and test/fixtures/home-words.json holds both to it.)
#pragma once

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "control_panel.h"
#include "json.h"

namespace ss::home {

constexpr size_t kMaxComputers = 20; // (the server keeps no more)

/** Whether this device is paired with the computer of this key (that computer lets it in whatever the account says). */
using Paired = std::function<bool(const std::string& id)>;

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

inline std::string systemName(const std::string& os) {
  return os == "mac" ? "Mac" : os == "windows" ? "Windows" : os == "linux" ? "Linux" : os == "web" ? "Böngésző" : os;
}

/** One of the account's devices as the server lists it (none: nullptr). */
inline const Json* deviceIn(const Json& account, const std::string& id) {
  if (id.empty() || !account["devices"].isArray()) return nullptr;
  for (const Json& d : account["devices"].items())
    if (d["id"].str("") == id) return &d;
  return nullptr;
}
inline bool approved(const Json& account, const std::string& id) {
  const Json* d = deviceIn(account, id);
  return d && (*d)["approved"].b(false);
}
/** This device is an approved one: it may approve the others. */
inline bool canApprove(const Json& account) { return approved(account, account["device"].str("")); }
/** The account has an approved device: a new one waits for its yes. (None: an account from before the devices – there
 *  only pairing opens a computer.) */
inline bool someApproved(const Json& account) {
  if (!account["devices"].isArray()) return false;
  const auto& list = account["devices"].items();
  return std::any_of(list.begin(), list.end(), [](const Json& d) { return d["approved"].b(false); });
}

/** One computer of the account's list. */
inline Computer computer(const Json& c, const Json& account, const Paired& paired = nullptr) {
  Computer out;
  out.id = c["id"].str("");
  out.name = c["name"].str("");
  out.os = c["os"].str("");
  const std::string own = account["computer"].str("");
  out.own = !own.empty() && out.id == own;
  out.online = c["online"].b(false);
  std::string control, shown, kind, shownKind; // (the room that can be controlled, and the one that is only watched)
  for (const Room& r : roomsOf(c)) {
    if (panel::controlKind(r.kind)) { if (control.empty()) control = r.code, kind = r.kind; }
    else if (shown.empty()) shown = r.code, shownKind = r.kind;
  }
  const bool mac = out.os == "mac", old = !account["devices"].isArray(); // (old: a server from before the devices)
  const std::string needs = c["needs"].str(""), busy = c["busy"].str("");
  std::string what;
  if (out.own) {
    what = "Ez a gép";
    out.help = !busy.empty()                                            ? "Most " + busy + " irányítja."
               : control.empty()                                          ? "A többi eszközöd most nem éri el. Ehhez kapcsold be az állandó elérést."
               : old || (c["own"].b(false) && c["approved"].b(false)) ? "A többi eszközöd eléri."
               : c["own"].b(false)                                    ? "Csak a párosított eszközeid érik el, amíg ezt a gépet jóvá nem hagyod: Profil, Eszközök."
                                                                      : "Csak a párosított eszközeid érik el.";
  } else if (!out.online) {
    what = "Offline";
    out.help = "Kapcsold be a gépet, és indítsd el rajta a Zeylut.";
  } else if (needs == "capture") {
    what = "Engedélyre vár";
    out.help = mac ? "Engedélyezd rajta a képernyőfelvételt: Rendszerbeállítások, Adatvédelem és biztonság." : "Engedélyezd rajta a képernyő felvételét.";
  } else if (control.empty()) {
    out.watch = shown;
    if (c["always"].b(false)) {
      what = "Kapcsolódik…";
      out.help = "A gép most kapcsolódik. Néhány másodperc múlva elérhető.";
    } else if (shown.empty()) {
      what = "Online";
      out.help = "Most nem érhető el innen. Kapcsold be rajta az állandó elérést, vagy indíts rajta megosztást.";
    } else {
      what = shownKind == "cinema" ? "Mozit vetít" : "Képernyőt oszt meg";
      out.help = "Most csak nézhető. Az irányításhoz kapcsold be rajta az állandó elérést.";
    }
  } else {
    what = kind == "gaming" ? "Elérhető játékra" : "Elérhető";
    // who gets in there: a paired device always; the others of the account when it wants them, and both are approved ones
    const bool known = old || (paired && paired(out.id)), wants = c["own"].b(false), some = someApproved(account), here = canApprove(account);
    if (!known && wants && some && !c["approved"].b(false)) {
      what = "Engedélyre vár";
      out.help = here ? "Hagyd jóvá ezt a gépet: Profil, Eszközök. Utána innen egy kattintással eléred."
                      : "Ez az eszköz és az a gép is jóváhagyásra vár. Engedélyezd őket egy már jóváhagyott eszközödön: Profil, Eszközök.";
      out.watch = shown;
    } else if (!known && wants && some && !here) {
      out.help = "Ez az eszköz még jóváhagyásra vár. Engedélyezd egy már jóváhagyott eszközödön: Profil, Eszközök.";
      out.watch = shown;
    } else {
      out.watch = control;
      if (c["locked"].b(false)) {
        what = "Zárolva";
        out.help = "A képernyője zárolva van. Irányítani a feloldása után lehet.";
      } else if (needs == "input") {
        what = "Csak nézhető";
        out.help = mac ? "Az irányításhoz engedélyezd rajta a Kisegítő lehetőségeket: Rendszerbeállítások, Adatvédelem és biztonság." : "Ez a gép most nem tud bemenetet fogadni.";
      } else {
        out.control = control;
        if (!busy.empty()) {
          what = "Foglalt – " + busy + " irányítja";
          out.help = "Ha innen irányítod, átveszed tőle.";
        } else if (!known && !c["approved"].b(false) && !deviceIn(account, out.id)) { // (its app is from before the devices)
          out.help = "Frissítsd rajta a Zeylut, és lépj be rajta újra – vagy párosítsd egyszer a teljes linkjével.";
        } else if (!known && !wants) {
          out.help = "Csak párosított eszközt enged be. Párosítsd egyszer a teljes linkjével, vagy kapcsold be rajta a saját eszközeid elérését.";
        } else if (!known && !some) {
          out.help = "A fiókodban még nincs jóváhagyott eszköz, ezért párosítsd egyszer a teljes linkjével.";
        }
      }
    }
  }
  const std::string system = systemName(out.os);
  out.state = system.empty() ? what : system + " · " + what;
  return out;
}

/** Gépek: every computer of the account, this one too. */
inline std::vector<Computer> computers(const Json& account, const Paired& paired = nullptr) {
  std::vector<Computer> out;
  if (!account["computers"].isArray()) return out;
  for (const Json& c : account["computers"].items()) {
    if (out.size() >= kMaxComputers) break;
    out.push_back(computer(c, account, paired));
  }
  return out;
}

struct OpenRoom {
  std::string code, title, state; // "ANNA-PC", "Képernyőmegosztás · csak nézés · kód: abc123"
  bool own = false;               // shared from this computer: nothing to go in to here
  bool sharing = true;            // … now (a permanent one waits for its sharer)
  bool permanent = false;         // its code stays, until the account gives it up
};

/** Szobák: the rooms the account opened – what is shared now, and the permanent ones. (A computer's own background
 *  connection is no room to go in to: that is under Gépek.) */
inline std::vector<OpenRoom> openRooms(const Json& account) {
  std::vector<OpenRoom> out;
  const std::string own = account["computer"].str("");
  const auto kindName = [](const std::string& kind) { return std::string(kind == "cinema" ? "Mozi" : "Képernyőmegosztás"); };
  if (account["rooms"].isArray()) {
    for (const Json& r : account["rooms"].items()) {
      if (!r["code"].isString()) continue;
      OpenRoom o;
      o.code = r["code"].str();
      o.sharing = r["sharing"].b(false);
      o.permanent = r["permanent"].b(false);
      o.own = o.sharing && !own.empty() && r["computer"].str("") == own;
      std::string name;
      if (account["computers"].isArray())
        for (const Json& c : account["computers"].items())
          if (c["id"].str("") == r["computer"].str("-")) name = c["name"].str("");
      o.title = !o.sharing ? "Állandó szoba" : !name.empty() ? name : "Böngészőből megosztva";
      o.state = (!o.sharing      ? std::string("Most nincs adás")
                 : o.permanent ? std::string("Állandó szoba") + (r["live"].b(false) ? " · csak nézés" : " · szünetel")
                               : kindName(r["kind"].str("")) + (r["live"].b(false) ? " · csak nézés" : " · szünetel")) + " · kód: " + o.code;
      out.push_back(o);
    }
    return out;
  }
  if (!account["computers"].isArray()) return out;
  for (const Json& c : account["computers"].items())
    for (const Room& r : roomsOf(c))
      if (!panel::controlKind(r.kind)) {
        OpenRoom o;
        o.code = r.code;
        o.title = c["name"].str("");
        o.state = kindName(r.kind) + " · csak nézés · kód: " + r.code;
        o.own = !own.empty() && c["id"].str("") == own;
        out.push_back(o);
      }
  return out;
}

struct Device {
  std::string id, name, state; // "Windows · Jóváhagyva"
  bool here = false;           // the one this app runs on
  bool approved = false;
  double added = 0, seen = 0;  // (ms since 1970)
};

/** Eszközök: this one, then those that wait for a yes, then the others – the last used first. */
inline std::vector<Device> devices(const Json& account) {
  std::vector<Device> out;
  if (!account["devices"].isArray()) return out;
  const std::string here = account["device"].str("");
  for (const Json& d : account["devices"].items()) {
    Device x;
    x.id = d["id"].str("");
    x.name = d["name"].str("");
    x.here = !here.empty() && x.id == here;
    x.approved = d["approved"].b(false);
    x.added = d["added"].num(0);
    x.seen = d["seen"].num(0);
    const std::string system = systemName(d["os"].str(""));
    x.state = (system.empty() ? "" : system + " · ") + (x.here ? "Ez az eszköz · " : "") + (x.approved ? "Jóváhagyva" : "Jóváhagyásra vár");
    out.push_back(x);
  }
  std::stable_sort(out.begin(), out.end(), [](const Device& a, const Device& b) {
    if (a.here != b.here) return a.here;
    if (a.approved != b.approved) return !a.approved;
    return a.seen > b.seen;
  });
  return out;
}

/** Who is connected to this computer, as the engine lists its viewers: the device's own name, kept where it was let in – not
 *  the one its user writes in the chat. */
inline std::string deviceName(const Json& viewer) {
  const std::string device = viewer["device"].str(""), name = viewer["name"].str("");
  return !device.empty() ? device : !name.empty() ? name : "Egy eszköz";
}

/** What an always-available computer says of itself while nobody controls it. viewers: those who are in now; seen: its owner
 *  lets its screen be seen. */
inline std::string lookedAt(const Json& viewers, bool seen) {
  std::vector<std::string> watch, rest; // (… and those who only look at something else of it: power.h)
  for (const Json& v : viewers.items()) (seen && !v["quiet"].b(false) ? watch : rest).push_back(deviceName(v));
  const std::vector<std::string>& who = watch.empty() ? rest : watch;
  if (who.empty()) return "Elérhető: a fiókod eszközei a Gépek fülön látják";
  const bool one = who.size() == 1;
  const std::string names = one ? who[0] : std::to_string(who.size()) + " eszköz";
  if (!watch.empty()) return "Elérhető – most " + names + " nézi";
  return "Elérhető – " + names + " kapcsolódott, a képernyőt nem " + (seen ? one ? "nézi" : "nézik" : one ? "látja" : "látják");
}

/** What the owner has to know about the devices, above the lists (empty: nothing). */
inline std::string deviceNotice(const Json& account) {
  const auto list = devices(account);
  if (!account["devices"].isArray()) return "";
  if (!someApproved(account))
    return "A fiókodban még nincs jóváhagyott eszköz, ezért a gépeidet csak párosítás után irányíthatod. Kapcsold be itt a hitelesítő kódot (Profil, Biztonság): ezzel ez lesz az első jóváhagyott eszközöd.";
  if (!canApprove(account))
    return "Ez az eszköz még jóváhagyásra vár, addig innen nem irányíthatod a gépeidet. Engedélyezd egy már jóváhagyott eszközödön: Profil, Eszközök.";
  std::string names;
  int waiting = 0;
  for (const Device& d : list)
    if (!d.approved) names += (waiting++ ? ", " : "") + d.name;
  if (!waiting) return "";
  return (waiting == 1 ? "Új eszköz lépett be a fiókodba, és jóváhagyásra vár: " : std::to_string(waiting) + " új eszköz lépett be a fiókodba, és jóváhagyásra vár: ") + names +
         ". Ha nem te vagy az, távolítsd el, és változtass jelszót.";
}

/** The account's computer that shares this room (none: nullptr) – for its name, and what it runs. */
inline const Json* computerSharing(const Json& account, const std::string& code) {
  if (code.empty() || !account["computers"].isArray()) return nullptr;
  for (const Json& c : account["computers"].items())
    for (const Room& r : roomsOf(c))
      if (r.code == code) return &c;
  return nullptr;
}

/** The one that is watched in this room – or, while it shares nothing (it starts again, its network is away), the one it is
 *  known to be: `id`, its device. (none: nullptr) */
inline const Json* computerWatched(const Json& account, const std::string& code, const std::string& id) {
  if (const Json* c = computerSharing(account, code)) return c;
  if (id.empty() || !account["computers"].isArray()) return nullptr;
  for (const Json& c : account["computers"].items())
    if (c["id"].str("") == id) return &c;
  return nullptr;
}

/** This device only waits for a yes in the account: the computer that shares this room would let it in then. (Paired with
 *  it, it gets in all the same.) */
inline bool waitsForYes(const Json& account, const std::string& code) {
  const Json* c = computerSharing(account, code);
  return c && (*c)["own"].b(false) && someApproved(account) && !canApprove(account);
}

/** A temporary invitation's own code, as it is told on: "k7x2p-q9m4t". */
inline std::string passText(const std::string& pass) { return pass.size() == 10 ? pass.substr(0, 5) + "-" + pass.substr(5) : pass; }

}  // namespace ss::home
