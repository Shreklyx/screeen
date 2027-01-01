// The questions over the screens, the account, always-on access – and what a click does (shell.h).
#include "shell.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "account_words.h"
#include "bytes.h"
#include "channel.h"
#include "clock.h"
#include "power_words.h"
#include "room_code.h"
#include "text.h"

namespace ss::ui {

namespace {

size_t tokenHash(const std::string& token) { return std::hash<std::string>{}(token); }

/** What was typed is not left about in the memory. */
void wipe(std::wstring& s) {
  volatile wchar_t* p = s.data();
  for (size_t i = 0; i < s.size(); i++) p[i] = 0;
  s.clear();
}

std::wstring why(const std::string& code) { return widen(home::accountWhy(code)); }

/** … once more, what was wrong said before it. */
std::wstring again(const std::wstring& wrong, const std::wstring& text) { return wrong.empty() ? text : wrong + L"\n\n" + text; }

const Box kPasswordBox{Typed::Secret, L"a fiókod jelszava"}, kCodeBox{Typed::Number, L"hitelesítő kód: 6 számjegy"};

// (the menus' entries, each in its own)
enum { kFull = 1, kRemoveComputer, kStart };
enum { kTotp = 1, kPasskey, kPassword, kEverywhere };
enum { kDeleteRoom = 1 };

}  // namespace

std::wstring trimmed(const std::wstring& s) {
  const size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
  return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

/* ------------------------------------------------ questions */

void Shell::open(Modal m) {
  if (modal.open) {
    waiting_.push_back(std::move(m));
    return;
  }
  anim.set("modal", 0); // (it comes up from nothing)
  anim.set("modalScale", 0.88f);
  modal = std::move(m);
  modal.open = true;
  hover = pressed = resting = ID_NONE;
  questionOpens();
  for (size_t i = 0; i < modal.boxes.size() && i < kMostBoxes; i++) {
    cues[ID_MODAL_EDIT + int(i)] = modal.boxes[i].cue;
    askBox(ID_MODAL_EDIT + int(i), modal.boxes[i]);
  }
  relayout();   // (it may be taller than what is under it)
  placeBoxes(); // (the screen's text boxes would show over it)
  focusBox(modal.boxes.empty() ? ID_NONE : ID_MODAL_EDIT);
}

void Shell::ask(const std::wstring& title, const std::wstring& text, const std::wstring& ok, const std::wstring& cancel, bool danger, std::function<void()> action,
                std::function<void()> otherwise) {
  Modal m;
  m.title = title;
  m.text = text;
  m.ok = ok;
  m.cancel = cancel;
  m.danger = danger;
  if (action) m.action = [action](std::vector<std::wstring>) { action(); };
  m.otherwise = std::move(otherwise);
  open(std::move(m));
}

void Shell::askAll(const std::wstring& title, const std::wstring& text, std::vector<Box> boxes, const std::wstring& ok, bool danger,
                   std::function<void(std::vector<std::wstring>)> done, std::function<void()> otherwise) {
  Modal m;
  m.title = title;
  m.text = text;
  m.ok = ok;
  m.cancel = L"Mégse";
  m.danger = danger;
  m.boxes = std::move(boxes);
  m.action = std::move(done);
  m.otherwise = std::move(otherwise);
  open(std::move(m));
}

void Shell::say(const std::wstring& title, const std::wstring& text) { ask(title, text, L"Rendben", L"", false); }

void Shell::closeModal(bool confirmed) {
  if (!modal.open) return;
  Modal m = std::move(modal);
  modal = Modal();
  modal.title = m.title; // (it fades away with its words)
  modal.text = m.text;
  modal.ok = m.ok;
  modal.cancel = m.cancel;
  modal.danger = m.danger;
  modal.boxes = m.boxes;
  modal.picture = m.picture;
  modal.key = m.key;
  std::vector<std::wstring> typed;
  for (size_t i = 0; i < m.boxes.size() && i < kMostBoxes; i++) {
    if (confirmed) typed.push_back(boxText(ID_MODAL_EDIT + int(i)));
    setBox(ID_MODAL_EDIT + int(i), L"");
  }
  if (!m.boxes.empty()) focusBox(ID_NONE);
  placeBoxes(); // (the text boxes under it are back)
  if (confirmed && m.action) m.action(typed);
  if (!confirmed && m.otherwise) m.otherwise();
  for (std::wstring& t : typed) wipe(t);
  if (!modal.open && !waiting_.empty()) {
    Modal next = std::move(waiting_.front());
    waiting_.pop_front();
    open(std::move(next));
  }
  animate();
}

void Shell::requestGone(std::string Modal::*what, const std::string& id) {
  waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(), [&](const Modal& m) { return !(m.*what).empty() && (id.empty() || m.*what == id); }), waiting_.end());
  if (!modal.open || (modal.*what).empty() || (!id.empty() && modal.*what != id)) return;
  modal.action = nullptr; // (nobody to answer any more)
  modal.otherwise = nullptr;
  closeModal(false);
}

void Shell::dropRequests() {
  requestGone(&Modal::pairId, "");
  requestGone(&Modal::controlId, "");
}

/* ------------------------------------------------ home */

void Shell::openPane(int pane) {
  paneLeft();
  pane = std::clamp<int>(pane, kComputersPane, kProfilePane);
  paneBack = pane < tab;
  tab = pane;
  share = Share::Choices; // (sharing starts from what it is for)
  if (tab == kProfilePane) refreshAgent(), lookIntoPlaces();
  else keepNumber(L"HomeTab", tab);
  anim.set("pane", 0);
  anim.set("scroll", 0);
  scroll = scrollTarget = 0;
  hover = resting = ID_NONE;
  relayout();
  placeBoxes();
  if (account.isObject()) focusBox(tab == kRoomsPane ? ID_CODE : ID_NONE);
}

void Shell::openShare(Share step) {
  paneLeft();
  paneBack = step == Share::Choices || (step == Share::Games && share != Share::Choices);
  share = step;
  const int what = step == Share::Screen ? int(kScreenShare) : step == Share::RemoteDesktop ? int(kRemoteDesktop) : step == Share::RemoteGame ? int(kRemoteGame)
                   : step == Share::LocalGame ? int(kLocalGame) : kind;
  if (what != kind) {
    kind = what;
    keepNumber(L"Kind", kind);
  }
  showHid = false;
  if (gamingHost()) refreshDevices();
  shareErr.clear();
  anim.set("pane", 0);
  anim.set("scroll", 0);
  scroll = scrollTarget = 0;
  hover = resting = ID_NONE;
  relayout();
  placeBoxes();
  focusBox(ID_NONE);
}

void Shell::setError(std::wstring& where, const std::wstring& text, const char* animKey) {
  where = text;
  anim.set(animKey, 0);
  relayout();
}

void Shell::homeWith(const std::wstring& text) {
  stopToHome();
  if (account.isObject()) {
    if (tab != kRoomsPane) openPane(kRoomsPane);
    setError(joinErr, text, "joinErr");
  } else {
    setError(guestErr, text, "guestErr");
  }
}

void Shell::join() { joinTyped(boxText(ID_CODE)); }

void Shell::joinTyped(const std::wstring& typed) {
  const std::string room = roomcode::read(narrow(typed));
  if (room.size() >= 4) {
    joinErr.clear();
    return watch(room, false, false);
  }
  setError(joinErr, room.empty() ? L"Írd be a szobakódot, vagy illeszd be a linket." : L"Ez a kód túl rövid. Másold be újra a teljes kódot vagy linket.", "joinErr");
  shakeAt = nowMs();
  focusBox(ID_CODE);
}

/** A guest, without an account: only with a temporary invitation – its link, or its own code. */
void Shell::watchAsGuest() {
  const std::string room = roomcode::read(narrow(boxText(ID_GUEST_LINK)));
  if (roomcode::guest(room)) {
    guestErr.clear();
    return watch(room, false, false);
  }
  setError(guestErr, room.size() < 4 ? L"Illeszd be a linket, vagy írd be a kódot, amit a megosztótól kaptál."
                                     : L"Ez nem ideiglenes meghívó. Szobakóddal vagy sima linkkel csak fiókkal lehet nézni.", "guestErr");
  shakeAt = nowMs();
  focusBox(ID_GUEST_LINK);
}

int Shell::rowId(RowDoes what, const std::string& item) {
  const auto [it, fresh] = rowIds_.try_emplace({int(what), item}, kRowIds + int(rows_.size()));
  if (fresh) rows_.push_back({what, item});
  return it->second;
}

std::vector<home::Computer> Shell::computers() {
  const auto paired = listed(Keep::Computers);
  return home::computers(account, [&paired](const std::string& id) { return std::any_of(paired.begin(), paired.end(), [&](const auto& p) { return p.first == id; }); });
}

bool Shell::opensFull(const std::string& id) {
  const auto all = listed(Keep::FullScreen);
  return std::any_of(all.begin(), all.end(), [&](const auto& p) { return p.first == id; });
}

bool Shell::haveMouse() const {
  return hid.ok && std::any_of(hid.devices.begin(), hid.devices.end(), [](const LocalHidDevice& d) { return d.mouse && d.handle; });
}

void Shell::forgetPermanentRoom(const std::string& code) {
  if (code.empty()) return;
  for (const wchar_t* key : {L"PermanentRoom", L"LocalGamingRoom"})
    if (narrow(words(key)).rfind(code + ";", 0) == 0) keepWords(key, L"");
}

/* ------------------------------------------------ the gate */

void Shell::focusGate() {
  if (screen != Screen::Home || account.isObject() || accResuming || modal.open) return;
  focusBox(accCodeNeeded ? ID_ACC_CODE : boxText(ID_ACC_USER).empty() ? ID_ACC_USER : ID_ACC_PASS);
}

/** The gate's two ways in: 0 a new account, 1 signing in. */
void Shell::setGateTab(int which) {
  if (which == gateTab || accBusy) return;
  paneBack = which < gateTab;
  gateTab = which;
  accCodeNeeded = false;
  accErr.clear();
  cueBox(ID_ACC_PASS, which == 0 ? L"legalább 10 karakter" : L"jelszó");
  anim.set("pane", 0);
  hover = resting = ID_NONE;
  relayout();
  placeBoxes();
  focusGate();
}

void Shell::gateError(const std::wstring& text, int box) {
  setError(accErr, text, "accErr");
  shakeAt = nowMs();
  focusBox(box);
}

/** The gate's button: a new account, or signing in. */
void Shell::accountSubmit() {
  if (accBusy || accResuming) return;
  const bool create = gateTab == 0;
  std::wstring user = trimmed(boxText(ID_ACC_USER)), password = boxText(ID_ACC_PASS);
  for (wchar_t& c : user)
    if (c >= L'A' && c <= L'Z') c = wchar_t(c - L'A' + L'a');
  const bool named = user.size() >= 3 && user.size() <= 32 && user.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789._-") == std::wstring::npos;
  if (user.empty()) return gateError(L"Add meg a felhasználónevet.", ID_ACC_USER);
  if (create && !named) return gateError(L"Ez a név így nem jó: 3–32 jel legyen, ékezet és szóköz nélkül.", ID_ACC_USER);
  if (password.empty()) return gateError(L"Add meg a jelszót.", ID_ACC_PASS);
  if (create && password.size() < 10) return gateError(L"A jelszó legalább 10 karakter legyen.", ID_ACC_PASS);
  if (create && password != boxText(ID_ACC_AGAIN)) return gateError(L"A két jelszó nem egyezik.", ID_ACC_AGAIN);
  if (!create && accCodeNeeded && boxText(ID_ACC_CODE).size() != 6) return gateError(L"A kód 6 számjegy a hitelesítő alkalmazásból.", ID_ACC_CODE);
  setBox(ID_ACC_USER, user);
  keepWords(L"AccountUser", user);
  Json m = Json::object();
  m.set("t", create ? "account-register" : "account-login").set("user", narrow(user)).set("password", narrow(password)).set("label", "Windows – " + deviceName());
  if (!create && accCodeNeeded) m.set("code", narrow(boxText(ID_ACC_CODE)));
  wipe(password);
  registration = create ? m : Json();
  serverPasswordTried = false;
  askAccount(m);
}

/** Signing in, a new account: the server's answer comes as an event. */
void Shell::askAccount(const Json& m) {
  accBusy = true;
  accErr.clear();
  sendAccount(m);
  relayout();
}

/** A server from before open registration: a new account there still takes its sharing password. */
void Shell::askServerPassword() {
  askAll(L"Ehhez a szerverhez még jelszó kell",
         L"A szerver régebbi: új fiókot csak a megosztási jelszavával enged létrehozni. Ezt most egyszer kell megadnod, utána a fiókoddal lépsz be.",
         {{Typed::Secret, L"megosztási jelszó"}}, L"Fiók létrehozása", false, [this](std::vector<std::wstring> typed) {
           if (!registration.isObject()) return;
           registration.set("hostPassword", narrow(typed[0]));
           askAccount(registration);
         }, [this] { registration = Json(); });
}

void Shell::resumeAccount() {
  std::string token = narrow(secret(L"AccountToken"));
  if (token.empty()) return;
  accToken = tokenHash(token);
  accResuming = true;
  sendAccount(Json::object().set("t", "account-resume").set("token", token));
}

/** Another account instead of the sign-in kept (its server may not even answer): that one is forgotten here. */
void Shell::dropKeptAccount() {
  dropAccount();
  accResuming = false;
  accWait.clear();
  accErr.clear();
  keepSecret(L"AccountToken", L"");
  setGateTab(1);
  accountChanged(false, false);
  focusGate();
}

/* ------------------------------------------------ the account */

void Shell::askSignedIn(const Json& m, AccountAnswer answer) {
  if (!account.isObject()) return answer(Json(), "account");
  asks_.push_back({m["t"].str(), std::move(answer)});
  sendAccount(m);
}

/** Signed in, signed out, or the account's lists changed: home shows it, and what was waiting for it starts. */
void Shell::accountChanged(bool was, bool fresh) {
  const bool in = account.isObject(), opened = in && !was, closed = !in && was;
  if (opened) {
    for (int box : {ID_ACC_PASS, ID_ACC_AGAIN, ID_ACC_CODE}) setBox(box, L"");
    accErr.clear();
    guestErr.clear();
    anim.set("pane", 0);
    if (fresh) { // (just signed in: the account's computers)
      tab = kComputersPane;
      keepNumber(L"HomeTab", tab);
    }
  }
  if (closed) {
    anim.set("pane", 0);
    share = Share::Choices;
    if (engine && !guest) stopToHome(); // (what the account opened ends with it; a guest's invitation does not)
  }
  relayout();
  placeBoxes();
  if (opened && screen == Screen::Home && !modal.open) focusBox(tab == kRoomsPane ? ID_CODE : ID_NONE);
  if (opened && afterSignIn) {
    std::function<void()> next = std::move(afterSignIn);
    afterSignIn = nullptr;
    next();
  }
  if (opened) offerAgentUpdate();
  animate();
}

void Shell::accountEvent(const Json& e) {
  const std::string type = e["type"].str(), to = e["to"].str("");
  // (what was asked for, signed in: its answer, told there when all of this is done)
  AccountAnswer answer;
  const auto asked = std::find_if(asks_.begin(), asks_.end(), [&](const AccountAsk& a) { return a.what == to; });
  if (asked != asks_.end()) {
    answer = std::move(asked->answer);
    asks_.erase(asked);
  }
  const bool was = account.isObject();
  bool fresh = false, wrongAtGate = false;
  if (type == "status") { // (the server cannot be reached: said while the sign-in waits for it)
    if (!accResuming) return;
    accWait = widen(e["text"].str(""));
  } else if (type == "account") {
    fresh = accBusy && e["user"].isString();
    accBusy = accResuming = accCodeNeeded = false;
    accErr.clear();
    accWait.clear();
    registration = Json();
    if (e["user"].isString()) {
      if (e["token"].isString()) {
        keepSecret(L"AccountToken", widen(e["token"].str()));
        accToken = tokenHash(e["token"].str());
      }
      keepSecret(L"Password", L""); // (the sharing password from before the accounts: the sign-in stands for it)
      Json kept = Json::object();   // (the token is not kept here: only encrypted)
      for (const char* k : {"user", "computers", "rooms", "computer", "devices", "device", "totp", "passkeys"}) kept.set(k, e[k]);
      account = kept;
      if (fresh) signedInHere();
    } else {
      account = Json();
      asks_.clear(); // (nobody is signed in to hear of them)
      answer = nullptr;
      const std::string kept = narrow(secret(L"AccountToken"));
      if (!kept.empty() && tokenHash(kept) != accToken) { // (signed in anew in another window meanwhile: this one goes on with that)
        resumeAccount();
        relayout();
        placeBoxes();
        return;
      }
      keepSecret(L"AccountToken", L"");
      setGateTab(1);
      accErr = widen(home::signedOutWhy(e["reason"].str(""), "Ezt a gépet"));
      anim.set("accErr", 0);
    }
  } else if (type == "computers") {
    if (account.isObject()) account.set("computers", e["list"]).set("rooms", e["rooms"]);
  } else if (type == "devices") {
    if (account.isObject()) account.set("devices", e["list"]).set("device", e["device"]);
  } else if (type == "room-deleted") {
    forgetPermanentRoom(e["code"].str(""));
  } else if (type == "account-error" && account.isObject()) {
    // (said where it was asked; one nobody waits for any more is not told)
  } else if (type == "account-error") {
    const std::string code = e["code"].str("");
    const bool wrong = e["wrong"].b(false), registering = registration.isObject();
    if (code == "offline" && accResuming) {
      accWait = L"Nem érem el a szervert. Újrapróbálom…"; // (the engine connects and resumes again by itself)
    } else if (code == "auth" && registering) {
      // a server from before open registration: with the password this app kept for it, else it is asked for
      const std::string kept = serverPasswordTried ? "" : narrow(secret(L"Password"));
      serverPasswordTried = true;
      if (!kept.empty()) {
        Json once = registration;
        return sendAccount(once.set("hostPassword", kept));
      }
      accBusy = false;
      setError(accErr, registration["hostPassword"].isString() ? L"Hibás megosztási jelszó." : L"", "accErr");
      return askServerPassword();
    } else {
      accBusy = accResuming = false;
      registration = Json();
      const bool codeAsked = code == "account-code" && !wrong;
      accCodeNeeded = accCodeNeeded || codeAsked;
      setError(accErr, codeAsked ? L"" : widen(home::gateWhy(code, registering)), "accErr");
      if (code == "account-auth" || wrong) shakeAt = nowMs();
      wrongAtGate = true;
    }
  }
  accountChanged(was, fresh);
  if (wrongAtGate || (type == "account" && !account.isObject())) focusGate();
  if (answer) answer(e, type == "account-error" ? e["code"].str("error") : "");
}

/** Asks the account for something that takes its password: once more while it is wrong, and what else went wrong is said. */
void Shell::askPassword(const std::wstring& title, const std::wstring& text, const std::wstring& ok, bool danger, const std::wstring& failed, const Json& m) {
  askAll(title, text, {kPasswordBox}, ok, danger, [=](std::vector<std::wstring> typed) {
    Json whole = m;
    whole.set("password", narrow(typed[0]));
    askSignedIn(whole, [=](const Json&, const std::string& code) {
      if (code == "account-auth") askPassword(title, L"Hibás jelszó. Próbáld újra.", ok, danger, failed, m);
      else if (!code.empty()) say(failed, why(code));
    });
  });
}

/* ---- Gépek, Eszközök */

/** What else there is to a computer. (Its start: a PC's – also when it is not there: it can be woken, and what it said last is
 *  kept.) Of this one only that: the others' reach is set in the profile. */
std::vector<MenuItem> Shell::computerMenu(const home::Computer& c) {
  const MenuItem start{kStart, widen(powerwords::kName) + L"…"};
  if (c.own) return {start};
  std::vector<MenuItem> all = {{kFull, L"Megnyitás teljes képernyőn", opensFull(c.id)}, {}, {kRemoveComputer, L"Eltávolítás a fiókból…"}};
  if (c.os == "windows") all.insert(all.begin(), {start, {}});
  return all;
}

void Shell::askRemoveComputer(const home::Computer& c) {
  const std::string id = c.id;
  ask(L"Eltávolítod a fiókból: " + widen(c.name) + L"?", L"A gép újra megjelenik, ha azon ismét belépnek ebbe a fiókba.", L"Eltávolítás", L"Mégse", true, [this, id] {
    askSignedIn(Json::object().set("t", "computer-remove").set("id", id), [this](const Json&, const std::string& code) {
      if (!code.empty()) say(L"Nem sikerült eltávolítani", why(code));
    });
  });
}

void Shell::approveDevice(const home::Device& d) {
  askPassword(L"Engedélyezed: " + widen(d.name) + L"?", L"Ezután irányíthatja a gépeidet, és más eszközt is engedélyezhet. Csak akkor engedélyezd, ha te léptél be rajta.",
              L"Engedélyezés", false, L"Nem sikerült engedélyezni", Json::object().set("t", "device-approve").set("id", d.id));
}

void Shell::removeDevice(const home::Device& d) {
  askPassword(L"Eltávolítod a fiókodból: " + widen(d.name) + L"?",
              d.here ? L"Ezen a gépen véget ér a belépés, és ami most fut, az is."
                     : L"Azonnal kijelentkezik, és ami rajta fut, az is véget ér. Csak új belépéssel és új jóváhagyással térhet vissza.",
              L"Eltávolítás", true, L"Nem sikerült eltávolítani", Json::object().set("t", "device-remove").set("id", d.id));
}

void Shell::askDeleteRoom(const std::string& code) {
  if (code.empty()) return;
  ask(L"Törlöd az állandó szobát?", L"A(z) " + widen(code) + L" kód és a szoba minden meghívója megszűnik. Ha éppen megosztasz benne, az is véget ér. Ezt nem lehet visszavonni.",
      L"Szoba törlése", L"Mégse", true, [this, code] {
        askSignedIn(Json::object().set("t", "room-delete").set("code", code), [this](const Json&, const std::string& code) {
          if (!code.empty()) say(L"Nem sikerült törölni a szobát", code == "notfound" ? L"Ez a szoba már nincs meg." : why(code));
        });
      });
}

/** What a list's button does – to what the list has under it now (gone meanwhile: nothing). */
void Shell::rowClicked(RowDoes what, const std::string& item) {
  const int id = rowId(what, item);
  switch (what) {
    case RowDoes::Watch:
    case RowDoes::Control:
    case RowDoes::ComputerMenu:
      for (const home::Computer& c : computers()) {
        if (c.id != item) continue;
        if (what == RowDoes::ComputerMenu) {
          const int chosen = menu(computerMenu(c), id);
          if (chosen == kStart) openStart(c.own ? "" : c.id);
          else if (chosen == kRemoveComputer) askRemoveComputer(c);
          else if (chosen == kFull && opensFull(c.id)) drop(Keep::FullScreen, c.id);
          else if (chosen == kFull) put(Keep::FullScreen, c.id, c.name);
        } else {
          // Nézés: nothing of ours goes there. Irányítás: control is asked for at once (the yes is that computer's)
          const bool control = what == RowDoes::Control;
          const std::string room = control ? c.control : c.watch;
          if (!room.empty()) watch(room, control, opensFull(c.id));
        }
        return;
      }
      return;
    case RowDoes::Enter: return watch(item, false, false);
    case RowDoes::RoomMenu:
      if (menu({{kDeleteRoom, L"Állandó szoba törlése…"}}, id) == kDeleteRoom) askDeleteRoom(item);
      return;
    case RowDoes::Approve:
    case RowDoes::RemoveDevice:
      for (const home::Device& d : home::devices(account))
        if (d.id == item) return what == RowDoes::Approve ? approveDevice(d) : removeDevice(d);
      return;
    case RowDoes::Unpair: return unpair(item);
    case RowDoes::PlaceWay: return placeWay(item, id);
    case RowDoes::PlaceOff: {
      std::vector<places::Place> all = agentPlaces();
      all.erase(std::remove_if(all.begin(), all.end(), [&](const places::Place& p) { return places::same(p.path, item); }), all.end());
      placeWhy.erase(item);
      return keepPlaces(all);
    }
  }
}

/* ---- Biztonság: the authenticator app, the password, signing out everywhere */

std::vector<MenuItem> Shell::securityMenu() {
  return {{kTotp, account["totp"].b(false) ? L"Hitelesítő kód kikapcsolása…" : L"Hitelesítő kód bekapcsolása…"},
          {kPasskey, L"Passkey a weblapon…"},
          {},
          {kPassword, L"Jelszó módosítása…"},
          {kEverywhere, L"Kijelentkezés minden eszközön…"}};
}

void Shell::securityClicked() {
  switch (menu(securityMenu(), B_SECURITY)) {
    case kTotp: return account["totp"].b(false) ? totpOff(L"") : totpOn();
    case kPasskey: return openSite();
    case kPassword: return changePassword(L"");
    case kEverywhere: return logoutEverywhere();
    default: return;
  }
}

/** The authenticator app gets its key, and the first code from it shows that it has it. */
void Shell::totpOn() {
  askSignedIn(Json::object().set("t", "account-totp"), [this](const Json& e, const std::string& code) {
    if (!code.empty()) say(L"Nem sikerült bekapcsolni a hitelesítő kódot", why(code));
    else totpAsk(e["secret"].str(""), e["uri"].str(""), L"");
  });
}

/** … the key to scan or to type, and the code. Where the account has no approved device yet, this computer becomes the
 *  first: that takes the password too. (Asked again with the same key while something was wrong.) */
void Shell::totpAsk(const std::string& secret, const std::string& uri, const std::wstring& wrong) {
  if (!account.isObject()) return;
  const bool first = account["devices"].isArray() && !home::someApproved(account);
  Modal m;
  m.title = L"Hitelesítő kód bekapcsolása";
  std::wstring text = L"Olvasd be a képet a hitelesítő alkalmazásoddal, vagy írd be a kulcsot, majd add meg az első kódot. A kulcsot csak most látod.";
  if (first) text += L" Add meg a jelszavadat is: ezzel ez a gép lesz az első jóváhagyott eszközöd.";
  m.text = again(wrong, text);
  m.ok = L"Bekapcsolás";
  m.cancel = L"Mégse";
  m.boxes = {kCodeBox};
  if (first) m.boxes.push_back(kPasswordBox);
  m.picture = qr::encode(uri);
  for (size_t i = 0; i < secret.size(); i++) {
    if (i && i % 4 == 0) m.key += L' ';
    m.key += wchar_t(secret[i]);
  }
  m.action = [=](std::vector<std::wstring> typed) {
    Json on = Json::object().set("t", "account-totp-on").set("code", narrow(typed[0]));
    if (typed.size() > 1) on.set("password", narrow(typed[1]));
    askSignedIn(on, [=](const Json&, const std::string& code) {
      if (code == "account-code" || code == "account-auth") totpAsk(secret, uri, why(code));
      else if (!code.empty()) say(L"Nem sikerült bekapcsolni a hitelesítő kódot", why(code));
    });
  };
  open(std::move(m));
}

void Shell::totpOff(const std::wstring& wrong) {
  askAll(L"Kikapcsolod a hitelesítő kódot?",
         again(wrong, L"Utána belépéskor elég a jelszavad. Egy új eszközödet pedig csak egy már jóváhagyott eszközödön vagy passkey-jel engedheted be."), {kPasswordBox, kCodeBox},
         L"Kikapcsolás", true, [this](std::vector<std::wstring> typed) {
           askSignedIn(Json::object().set("t", "account-totp-off").set("password", narrow(typed[0])).set("code", narrow(typed[1])), [this](const Json&, const std::string& code) {
             if (code == "account-code" || code == "account-auth") totpOff(why(code));
             else if (!code.empty()) say(L"Nem sikerült kikapcsolni a hitelesítő kódot", why(code));
           });
         });
}

void Shell::changePassword(const std::wstring& wrong) {
  askAll(L"Jelszó módosítása", again(wrong, L"Minden más eszközödön véget ér a belépés: ott az új jelszóval kell újra belépned. Ezen a gépen belépve maradsz."),
         {{Typed::Secret, L"a mostani jelszavad"}, {Typed::Secret, L"az új jelszó: legalább 10 karakter"}, {Typed::Secret, L"az új jelszó még egyszer"}}, L"Módosítás", false,
         [this](std::vector<std::wstring> typed) {
           if (typed[1].size() < 10 || typed[1].size() > 128) return changePassword(L"Az új jelszó legalább 10 karakter legyen.");
           if (typed[1] != typed[2]) return changePassword(L"A két új jelszó nem egyezik.");
           askSignedIn(Json::object().set("t", "account-password").set("password", narrow(typed[0])).set("newPassword", narrow(typed[1])).set("label", "Windows – " + deviceName()),
                       [this](const Json&, const std::string& code) {
                         if (code == "account-auth") changePassword(why(code));
                         else if (!code.empty()) say(L"Nem sikerült módosítani a jelszót", why(code));
                         else say(L"Új jelszavad van", L"A többi eszközödön ezzel kell újra belépned.");
                       });
         });
}

void Shell::logoutEverywhere() {
  askPassword(L"Kijelentkezel mindenhol?", L"Minden eszközön kijelentkezel, ezen is. Ami most fut, az véget ér. Utána a jelszavaddal lépsz be újra.", L"Kijelentkezés mindenhol", true,
              L"Nem sikerült mindenhol kijelentkezni", Json::object().set("t", "account-revoke-sessions"));
}

void Shell::askLogout() {
  ask(L"Kijelentkezel a fiókból?", L"Amíg újra be nem lépsz, innen nem oszthatsz meg, nem nézhetsz és nem irányíthatsz semmit. Ami most fut, az véget ér.", L"Kijelentkezés", L"Mégse",
      false, [this] {
        askSignedIn(Json::object().set("t", "account-logout"), [this](const Json&, const std::string& code) {
          if (!code.empty()) say(L"Nem sikerült kijelentkezni", why(code));
        });
      });
}

/* ------------------------------------------------ always-on access */

/** … and what is said of it: its own words only while it is there to say them. */
void Shell::refreshAgent() {
  agentCheckedAt = nowMs();
  agent = agentNow();
  using Service = AgentNow::Service;
  if (!agent.on) agent.said = L"Kikapcsolva: a gép csak akkor érhető el, amikor megosztasz.";
  else if (agent.service == Service::Missing) agent.said = L"A háttérszolgáltatás nincs telepítve – kapcsold ki és be újra.";
  else if (agent.service == Service::Stopped) agent.said = L"A háttérszolgáltatás nem fut.";
  else if (!agent.there) agent.said = L"Indul…";
  else if (agent.said.empty()) agent.said = L"Fut.";
  if (!placeWhy.empty()) lookIntoPlaces(); // (there again meanwhile, perhaps)
}

/** It was never on here: turning it on then lets the account's own devices in at once, as it says. (Where it was on before
 *  they existed, that is the owner's own choice: the switch says what changes.) */
bool Shell::agentFirstTime() { return number(L"OwnDevices", -1) < 0 && words(L"AgentRoom").empty() && listed(Keep::Paired).empty(); }

/** Bekapcsolás: the service (set up once, as an administrator: UAC asks), then on for this user. */
void Shell::agentTurnOn() {
  agentOwnToo_ = agentFirstTime();
  if (agent.service == AgentNow::Service::Running && agent.old.empty()) return agentSetUp(true, 0);
  ask(L"Bekapcsolod az állandó elérést?",
      std::wstring(L"Ezután ez a gép az app megnyitása nélkül is elérhető, amíg be vagy lépve a Windowsba. ") +
          (agentOwnToo_ || ownDevicesComeIn() ? L"A fiókodban jóváhagyott eszközeid párosítás nélkül érik el. " : L"Csak azok az eszközök érik el, amelyeket ezzel a géppel párosítottál. ") +
          L"Ehhez egy háttérszolgáltatás kell, amit a Windows rendszergazdai engedéllyel telepít. Bármikor kikapcsolhatod itt vagy a tálcaikonon.",
      L"Telepítés", L"Mégse", false, [this] {
        agentBusy = true;
        relayout();
        setupAgent(true);
      });
}

void Shell::agentTurnOff() {
  keepNumber(L"AgentEnabled", 0);
  stopAgent();
  refreshAgent();
  relayout();
  if (agent.service == AgentNow::Service::Missing) return;
  ask(L"Kikapcsolva", L"Ez a gép most már csak akkor érhető el, amikor megosztasz. A háttérszolgáltatást is eltávolítsam? (Ehhez a Windows rendszergazdai engedélyt kér.)",
      L"Eltávolítás", L"Maradjon", false, [this] {
        agentBusy = true;
        relayout();
        setupAgent(false);
      });
}

void Shell::agentToggle() {
  if (agentBusy) return;
  refreshAgent();
  agent.on ? agentTurnOff() : agentTurnOn();
}

void Shell::agentSetUp(bool install, unsigned long code) {
  agentBusy = false;
  if (install && code == 0) {
    if (agentOwnToo_) keepNumber(L"OwnDevices", 1); // (as the note under it says)
    keepNumber(L"AgentEnabled", 1);
    startAgent();
  } else if (code != 0) {
    setError(accErr, code == 1223 ? L"Nem kaptam rendszergazdai engedélyt, ezért a háttérszolgáltatás nem változott."
                                  : L"A háttérszolgáltatás beállítása nem sikerült (hibakód " + std::to_wstring(code) + L").", "accErr");
  }
  agentOwnToo_ = false;
  refreshAgent();
  relayout();
}

/** Once after an update of the app: what keeps this computer available is still the earlier version – asked, not only shown
 *  in the profile, or the other devices would go on reaching the old one. */
void Shell::offerAgentUpdate() {
  if (shots || screen != Screen::Home || modal.open || agentBusy || number(L"AgentEnabled", 0) == 0) return;
  const std::wstring version = widen(SS_VERSION);
  if (words(L"AgentAsked") == version) return;
  refreshAgent();
  if (agent.service == AgentNow::Service::Missing || agent.old.empty()) return;
  keepWords(L"AgentAsked", version);
  ask(L"Az állandó elérést is frissítsem?",
      L"Az app már az új verzió, de amin át ezt a gépet a többi eszközödről mindig eléred, az még a régi (" + agent.old +
          L"). A cseréjéhez a Windows rendszergazdai engedélyt kér: ezt a gép előtt ülve tudod megadni. Később a profilodban is megteheted.",
      L"Frissítés", L"Később", false, [this] {
        openPane(kProfilePane);
        agentBusy = true;
        relayout();
        setupAgent(true);
      });
}

/** The account's own devices without pairing: turned on after what changes with it is said, off at once. */
void Shell::ownDevicesClicked() {
  if (ownDevicesComeIn()) {
    keepNumber(L"OwnDevices", 0);
    agentTold(); // (who is here only through the account goes now)
    return relayout();
  }
  ask(L"Beengeded a saját eszközeidet párosítás nélkül?",
      L"Ami változik: eddig minden eszközt egyszer párosítottál ezzel a géppel, és mindkét képernyőn ugyanazt a kódot láttad. Ezután a fiókodban jóváhagyott eszközök e nélkül is elérik. "
      L"Hogy melyek ezek, azt a szerver mondja meg ennek a gépnek.\n\nAmi nem változik: a kapcsolat két vége közt minden titkosított, és egy új eszköz csak akkor juthat be, ha egy már "
      L"jóváhagyott eszközödön engedélyezed. Bármelyiket bármikor eltávolíthatod: Profil, Eszközök.",
      L"Bekapcsolás", L"Mégse", false, [this] {
        keepNumber(L"OwnDevices", 1);
        agentTold();
        relayout();
      });
}

/* ---- the folders that those devices may use: nothing kept, the usual ones – and only while files are on at all */

std::vector<places::Place> Shell::agentPlaces() {
  const std::wstring kept = words(L"AgentPlaces");
  return kept.empty() ? usualPlaces() : places::from(narrow(kept));
}

/** In force at once: what is on its way elsewhere stops now. */
void Shell::keepPlaces(const std::vector<places::Place>& all) {
  keepWords(L"AgentPlaces", widen(places::text(all)));
  agentTold();
  relayout();
}

void Shell::lookIntoPlaces() {
  if (!agentFilesOn()) return;
  std::vector<std::string> paths;
  for (const places::Place& p : agentPlaces()) paths.push_back(p.path);
  if (!paths.empty()) tryPlaces(paths);
}

void Shell::placesTried(const std::map<std::string, std::string>& why) {
  if (placeWhy == why) return;
  placeWhy = why;
  relayout();
}

/** Its direction, chosen from a menu under it. */
void Shell::placeWay(const std::string& path, int under) {
  std::vector<places::Place> all = agentPlaces();
  const auto it = std::find_if(all.begin(), all.end(), [&](const places::Place& p) { return places::same(p.path, path); });
  if (it == all.end()) return;
  std::vector<MenuItem> items;
  for (int i = 0; i < int(std::size(places::kWays)); i++) items.push_back({i + 1, widen(places::kWays[i]), places::way(*it) == i});
  const int chosen = menu(items, under) - 1;
  if (chosen < 0 || chosen == places::way(*it)) return;
  places::setWay(*it, chosen);
  keepPlaces(all);
}

/** One after the other: what an owner should think of before giving one is asked first. */
void Shell::addPlaces(std::vector<places::Place> more) {
  if (more.empty()) return;
  const places::Place one = more.front();
  more.erase(more.begin());
  const auto next = [this, more] { addPlaces(more); };
  const auto add = [this, one, next] {
    std::vector<places::Place> all = agentPlaces();
    if (const std::string why = places::add(all, one); !why.empty()) return ask(L"Ezt a mappát nem adtuk hozzá", widen(why), L"Rendben", L"", false, next, next);
    keepPlaces(all);
    lookIntoPlaces();
    next();
  };
  const std::string risk = places::risk(one.path, homeFolder());
  if (risk.empty()) return add();
  ask(L"Biztosan ezt a mappát adod meg? " + widen(one.name), widen(risk), L"Hozzáadás", L"Mégse", true, add, next);
}

void Shell::unpair(const std::string& key) {
  std::string name;
  for (const auto& p : listed(Keep::Paired))
    if (p.first == key) name = p.second;
  if (name.empty()) return;
  ask(L"Megszünteted a párosítást: " + widen(name) + L"?",
      ownDevicesComeIn() ? L"Ha éppen kapcsolódik, azonnal kilép. Ha a fiókodban jóváhagyott eszköz, párosítás nélkül továbbra is bejuthat: azt az Eszközök alatt távolíthatod el."
                         : L"Ha éppen kapcsolódik, azonnal kilép. Csak új párosítással térhet vissza.",
      L"Megszüntetés", L"Mégse", true, [this, key] {
        drop(Keep::Paired, key);
        agentTold(); // (it lets that one go)
        relayout();
      });
}

/* ------------------------------------------------ clicks */

/** A pop-up's menu, under it: the choice is kept. */
void Shell::choose(int id) {
  std::vector<MenuItem> items;
  if (id == B_MONITOR) {
    for (size_t i = 0; i < screens.size(); i++) items.push_back({int(i) + 1, screens[i], int(i) == monitor});
  } else {
    for (size_t i = 0; i < std::size(kQualities); i++) items.push_back({int(i) + 1, kQualities[i].name, int(i) == quality});
  }
  const int chosen = menu(items, id) - 1;
  if (chosen < 0) return;
  (id == B_MONITOR ? monitor : quality) = chosen;
  keepNumber(id == B_MONITOR ? L"Monitor" : L"Quality4", chosen);
  relayout(); // (another hint)
}

bool Shell::enter(int id) {
  if (id >= ID_MODAL_EDIT && id <= ID_MODAL_EDIT3) {
    const size_t next = size_t(id - ID_MODAL_EDIT) + 1;
    if (next < modal.boxes.size()) focusBox(ID_MODAL_EDIT + int(next));
    else closeModal(true);
    return true;
  }
  switch (id) {
    case ID_CODE: join(); return true;
    case ID_ACC_USER: focusBox(ID_ACC_PASS); return true;
    case ID_ACC_PASS:
      if (gateTab == 0) focusBox(ID_ACC_AGAIN);
      else accountSubmit();
      return true;
    case ID_ACC_AGAIN:
    case ID_ACC_CODE: accountSubmit(); return true;
    case ID_GUEST_LINK: watchAsGuest(); return true;
    case ID_CHAT: sendChat(); return true;
    default: return false;
  }
}

bool Shell::click(int id) {
  if (id >= kRowIds) {
    const size_t i = size_t(id - kRowIds);
    if (i < rows_.size()) {
      const auto row = rows_[i]; // (a copy: its question may add more)
      rowClicked(row.first, row.second);
    }
    animate();
    return true;
  }
  switch (id) {
    case B_TAB0:
    case B_TAB1:
    case B_TAB2: openPane(id - B_TAB0); break;
    case B_PROFILE: openPane(tab == kProfilePane ? kComputersPane : kProfilePane); break;
    case B_OWN_START: openStart(""); break;
    case B_DEVICES:
    case B_OWN_SETUP:
    case B_ALWAYS_SETUP: openPane(kProfilePane); break;
    case B_JOIN: join(); break;
    // the gate
    case B_ACC_LOGIN: accountSubmit(); break;
    case B_GATE_NEW: setGateTab(0); break;
    case B_GATE_HAVE: setGateTab(1); break;
    case B_GATE_OTHER: dropKeptAccount(); break;
    case B_GUEST: watchAsGuest(); break;
    // the profile
    case B_ACC_LOGOUT: askLogout(); break;
    case B_SECURITY: securityClicked(); break;
    case B_TOTP: totpOn(); break;
    case B_AGENT: agentToggle(); break;
    case B_AGENT_UPDATE:
      if (agentBusy) break;
      agentBusy = true;
      relayout();
      setupAgent(true);
      break;
    case B_OWN_DEVICES: ownDevicesClicked(); break;
    case B_AGENT_VIEW: // (off: the picture, the sound and the control end now, for everyone; files go on by their own switch)
      keepNumber(L"AgentView", !agentViewOn());
      agentTold();
      relayout();
      break;
    case B_AGENT_CONTROL:
      keepNumber(L"AgentControl", number(L"AgentControl", 1) == 0);
      agentTold();
      relayout();
      break;
    case B_AGENT_FILES: // (off: what is on its way stops now)
      keepNumber(L"AgentFiles", !agentFilesOn());
      agentTold();
      relayout();
      lookIntoPlaces();
      break;
    case B_PLACE_ADD: addPlaces(pickPlaces()); break;
    case B_AGENT_UNATTENDED:
      keepNumber(L"AgentUnattended", number(L"AgentUnattended", 1) == 0);
      agentTold();
      break;
    // sharing: what for, and how
    case B_FOR_SCREEN: openShare(Share::Screen); break;
    case B_FOR_REMOTE: openShare(Share::RemoteDesktop); break;
    case B_FOR_GAMES: openShare(Share::Games); break;
    case B_FOR_REMOTE_GAME: openShare(Share::RemoteGame); break;
    case B_FOR_LOCAL_GAME: openShare(Share::LocalGame); break;
    case B_SHARE_BACK: openShare(share == Share::RemoteGame || share == Share::LocalGame ? Share::Games : Share::Choices); break;
    case B_MONITOR:
    case B_QUALITY: choose(id); break;
    case B_AUDIO: audio = !audio; break;
    case B_LOSSLESS:
      lossless = !lossless;
      keepNumber(L"Lossless", lossless);
      relayout();
      break;
    case B_PERMANENT: permanent = !permanent; break;
    case B_SHARE: startSharing(); break;
    // … while it goes on
    case B_COPY:
      if (roomLink.empty()) break;
      copy(roomLink);
      copiedAt = nowMs();
      break;
    case B_INVITE:
      if (engine) inviteChosen(menu(inviteMenu(), B_INVITE));
      break;
    case B_PAUSE:
      live = !live;
      if (engine) engine->setLive(live);
      break;
    case B_STOP: askStop(); break;
    case B_DISMISS: askDismiss(); break;
    case B_DELETE_ROOM:
      if (keptRoom) askDeleteRoom(hostedCode);
      break;
    case B_PAIR:
      if (!engine) break;
      engine->allowPairing(120);
      pairingUntil = nowMs() + 120000;
      relayout();
      break;
    case B_TAKE_CONTROL:
      if (engine && !controlId.empty()) engine->allowControl(controlId, false);
      break;
    case B_CHAT_SEND: sendChat(); break;
    // the question over them
    case B_MODAL_OK: closeModal(true); break;
    case B_MODAL_CANCEL: closeModal(false); break;
    default: return false;
  }
  animate();
  return true;
}

}  // namespace ss::ui
