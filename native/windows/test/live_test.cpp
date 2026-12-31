// The Windows app's screens (shell.h) on a real server, with the app's real engine: what they ask of the account and of a
// room, and what they make of the answers – a new account, a device that waits for a yes and gets it, another one let in and
// taken off, the authenticator app, a computer of the account's controlled and watched, a permanent room with an invitation
// to type, another password. The account's other devices are played by ss-cli. A local simulation: the Windows around the
// screens is a stand-in (stand_in.h), nothing of this computer is captured or controlled.
//   windows_live_test SERVER [FOLDER]        (see native/tests/windows_screens_session.sh)
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

#include "bytes.h"
#include "clock.h"
#include "crypto.h"
#include "engine.h"
#include "net.h"
#include "stand_in.h"
#include "use.h"
#include "websocket.h"

using namespace ss;
using namespace ss::ui;

namespace {

std::string server;

/** The screens, with the app's connections behind them (main.cpp: startAccount, App::startSharing, App::watch). */
struct LiveShell : TestShell {
  const X25519 key = X25519::generate();
  std::unique_ptr<Engine> accountEngine;
  int accountRun = 0, session = 0;
  std::mutex mu; // what the engines' threads leave here
  std::vector<std::pair<int, std::string>> ofAccount, ofRoom;
  // watching: what the room said
  bool inRoom = false, picture = false, unpaired = false;
  std::string control = "off", joinError, why;

  ~LiveShell() {
    engine.reset();
    accountEngine.reset();
  }

  DeviceIdentity me() const {
    DeviceIdentity d;
    d.key = key;
    d.name = "ANNA-PC";
    return d;
  }
  std::string id() const { return base64Encode(key.pub.data(), 32); }
  EngineConfig config() const {
    EngineConfig cfg;
    cfg.server = ::server;
    cfg.webSocket = openPlainWebSocket;
    return cfg;
  }

  void sendAccount(const Json& m) override {
    if (!accountEngine) {
      EngineConfig cfg = config();
      cfg.device = me();
      cfg.computerId = id();
      cfg.computerName = "ANNA-PC";
      cfg.computerOs = "windows";
      EngineCallbacks cb;
      const int run = ++accountRun;
      cb.event = [this, run](const Json& e) {
        std::lock_guard<std::mutex> l(mu);
        ofAccount.push_back({run, e.dump()});
      };
      accountEngine.reset(new Engine(cfg, cb));
    }
    accountEngine->account(m);
  }
  void dropAccount() override {
    ++accountRun;
    accountEngine.reset();
  }

  std::vector<std::pair<std::string, std::string>> listed(Keep what) override {
    std::lock_guard<std::mutex> l(mu);
    return lists[what];
  }
  std::function<std::optional<std::string>(const std::string&)> known(Keep what) {
    return [this, what](const std::string& pub) -> std::optional<std::string> {
      for (const auto& [k, name] : listed(what))
        if (k == pub) return name;
      return std::nullopt;
    };
  }
  EngineCallbacks callbacks() {
    EngineCallbacks cb;
    const int run = ++session;
    cb.event = [this, run](const Json& e) {
      std::lock_guard<std::mutex> l(mu);
      ofRoom.push_back({run, e.dump()});
    };
    return cb;
  }

  void startSharing(const std::string& code, const std::string& token) override {
    std::string at = code, with = token;
    const std::string kept = narrow(words(permanentRoomKey()));
    const size_t semi = kept.find(';');
    if (at.empty() && semi != std::string::npos) {
      at = kept.substr(0, semi);
      with = kept.substr(semi + 1);
    }
    endSession();
    EngineConfig cfg = config();
    cfg.accountToken = narrow(secret(L"AccountToken"));
    cfg.computerId = id();
    cfg.computerName = "ANNA-PC";
    cfg.computerOs = "windows";
    cfg.sessionType = sessionType();
    EngineCallbacks cb = callbacks();
    engine.reset(new Engine(cfg, cb));
    live = true;
    roomCode.clear();
    roomLink.clear();
    show(Screen::Hosting);
    engine->setRoomOptions(permanent, "");
    engine->host("", at, with);
  }
  void watch(const std::string& room, bool asks, bool full) override {
    endSession();
    TestShell::watch(room, asks, full);
    EngineConfig cfg = config();
    cfg.accountToken = narrow(secret(L"AccountToken"));
    cfg.hevcDecode = cfg.opusDecode = cfg.followRoomKind = cfg.ownDevices = true;
    cfg.device = me();
    cfg.pairedDevice = known(Keep::Computers);
    EngineCallbacks cb = callbacks();
    cb.media = [](const MediaMeta&, const uint8_t*, size_t) {};
    engine.reset(new Engine(cfg, cb));
    watchRoom = room;
    engine->join(room);
    if (asks) engine->requestControl(true);
  }
  std::string watchRoom;
  void endSession() override {
    ++session;
    TestShell::endSession(); // (its engine with it)
    inRoom = picture = unpaired = guest = false;
    control = "off";
    joinError.clear();
    why.clear();
  }

  /** What came meanwhile, on the screens' own thread as in the app. */
  void take() {
    std::vector<std::pair<int, std::string>> a, r;
    {
      std::lock_guard<std::mutex> l(mu);
      a.swap(ofAccount);
      r.swap(ofRoom);
    }
    for (const auto& [run, text] : a)
      if (run == accountRun) accountEvent(Json::parse(text));
    for (const auto& [run, text] : r) {
      if (run != session) continue;
      const Json e = Json::parse(text);
      if (screen == Screen::Hosting) {
        sharingEvent(e);
        continue;
      }
      if (screen != Screen::Viewing || chatEvent(e)) continue;
      const std::string type = e["type"].str();
      if (type == "joined") {
        inRoom = true;
        guest = e["guest"].b(false);
      } else if (type == "view-state") {
        picture = e["picture"].b(false);
        unpaired = e["unpaired"].b(false);
      } else if (type == "control") {
        control = e["state"].str("off");
        why = e["why"].str("");
      } else if (type == "join-error") {
        joinError = e["code"].str("");
      }
    }
  }
};

template <class F>
bool wait(LiveShell& t, double seconds, F done) {
  const double until = nowMs() + seconds * 1000;
  do {
    t.take();
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  } while (nowMs() < until);
  return false;
}

/* ---- the account's other devices (SS_CLI, in SS_DIR: the script's own folder) */

std::string dir() { return std::getenv("SS_DIR"); }
std::string quoted(const std::string& s) { return "'" + s + "'"; } // (what goes there has no ' in it)
/** ss-cli with these words, its lines in SS_DIR/log; `stays`: it goes on by itself (the script ends it). */
void cli(const std::string& log, const std::vector<std::string>& words, bool stays = false) {
  std::string line = "cd " + quoted(dir()) + "; " + quoted(std::getenv("SS_CLI"));
  for (const std::string& w : words) line += " " + quoted(w);
  line += " > " + quoted(log) + " 2>&1";
  if (stays) line += " & echo $! >> pids"; // (cd is done by then: "&" takes only ss-cli)
  if (std::system(line.c_str()) != 0 && !stays) printf("      (%s: it did not end well)\n", log.c_str());
}
std::string logOf(const std::string& log) {
  std::ifstream f(dir() + "/" + log);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}
std::string after(const std::string& log, const std::string& word) { // (what follows "WORD " at the start of a line)
  std::istringstream s(logOf(log));
  for (std::string line; std::getline(s, line);)
    if (line.rfind(word + " ", 0) == 0) return line.substr(word.size() + 1);
  return "";
}

/** What an authenticator app shows for this key, now or `steps` half minutes away (each code is good once). */
std::wstring codeOf(const std::wstring& shownKey, int steps = 0) {
  Bytes key;
  uint32_t bits = 0;
  int have = 0;
  for (wchar_t c : shownKey) {
    const int v = c >= L'A' && c <= L'Z' ? c - L'A' : c >= L'2' && c <= L'7' ? c - L'2' + 26 : -1;
    if (v < 0) continue;
    bits = bits << 5 | uint32_t(v);
    if ((have += 5) < 8) continue;
    key.push_back(uint8_t(bits >> (have -= 8)));
  }
  const uint64_t step = uint64_t(std::time(nullptr) / 30 + steps);
  uint8_t at[8], mac[20];
  for (int i = 0; i < 8; i++) at[i] = uint8_t(step >> (56 - 8 * i));
  hmacSha1(key.data(), key.size(), at, 8, mac);
  const int o = mac[19] & 15;
  const uint32_t n = (uint32_t(mac[o] & 0x7f) << 24 | uint32_t(mac[o + 1]) << 16 | uint32_t(mac[o + 2]) << 8 | mac[o + 3]) % 1000000;
  char text[8];
  snprintf(text, sizeof text, "%06u", n);
  return widen(text);
}

/** The gate filled in: a new account, or signing in. */
void form(LiveShell& t, bool registering, const std::wstring& user, const std::wstring& pw) {
  if ((t.gateTab == 0) != registering) press(t, registering ? L"Fiók létrehozása" : L"Van már fiókom");
  type(t, ID_ACC_USER, user);
  type(t, ID_ACC_PASS, pw);
  if (registering) type(t, ID_ACC_AGAIN, pw);
  t.enter(registering ? ID_ACC_AGAIN : ID_ACC_PASS);
}
bool chosen(LiveShell& t, const std::wstring& entry) { // (of the profile's menu of settings)
  t.picks = entry;
  return press(t, L"Beállítás…");
}

void all() {
  LiveShell t;
  t.screens = {L"Képernyő (1920×1080)"};
  t.relayout();
  const std::vector<std::string> asPc = {"account", "--server", server, "--token-file", "pc.token", "--device-key", "pc.key", "--device-name", "Irodai gép", "--seconds", "1"};
  auto with = [&](std::vector<std::string> more) {
    std::vector<std::string> w = asPc;
    w.insert(w.end(), more.begin(), more.end());
    return w;
  };
  auto waits = [&] { return reads(t, L"jóváhagyásra vár"); };

  // an account of its own
  const std::wstring bela = L"bela-" + widen(std::to_string(std::time(nullptr) % 1000000));
  form(t, true, bela, L"jelszo-67890");
  check(wait(t, 10, [&] { return t.account.isObject() && reads(t, L"Ez a gép"); }) && t.tab == kComputersPane, "a new account, with no sharing password: in, at its computers, this one is the first");
  check(t.secrets[L"AccountToken"].size() > 20 && t.typed[ID_ACC_PASS].empty(), "its sign-in is kept, its password is not");
  check(wait(t, 5, [&] { return home::approved(t.account, t.id()); }), "whoever makes the account made it on an approved device");
  t.openPane(kProfilePane);
  look(t, "elo-1-uj-fiok");
  press(t, L"Kijelentkezés");
  check(t.modal.open && t.modal.title == L"Kijelentkezel a fiókból?", "(asked first)");
  t.closeModal(true);
  check(wait(t, 10, [&] { return !t.account.isObject(); }) && t.secrets[L"AccountToken"].empty(), "signed out: the gate, nothing kept");
  form(t, true, bela, L"jelszo-67890");
  check(wait(t, 10, [&] { return t.accErr.find(L"már foglalt") != std::wstring::npos; }), "the same name again: taken");
  form(t, false, L"anna", L"rossz-jelszo-1");
  check(wait(t, 10, [&] { return t.accErr.find(L"Hibás felhasználónév vagy jelszó.") != std::wstring::npos; }) && !t.account.isObject(), "a wrong password: still outside");
  form(t, false, L"anna", L"jelszo-12345");
  check(wait(t, 10, [&] { return t.account.isObject() && reads(t, L"Irodai gép"); }), "signed in: the account's other computer is there");
  check(waits() && !reads(t, L"Engedélyezés"), "… with the password alone: this one waits for a yes, which is not given here");
  look(t, "elo-2-var");

  check(!press(t, L"Irányítás") && !press(t, L"Nézés") && t.screen == Screen::Home && reads(t, L"Engedélyezd egy már jóváhagyott eszközödön"), "… until then neither button is one, and what helps is said");
  // … and that is not only the button's word: its computer does not let it in either
  const Json* pc = nullptr;
  for (const Json& c : t.account["computers"].items())
    if (c["name"].str("") == "Irodai gép") pc = &c;
  const std::string its = pc ? (*pc)["room"].str("") : "";
  t.watch(its, true, false);
  check(wait(t, 10, [&] { return t.unpaired || !t.joinError.empty(); }) && !t.picture && t.control != "granted", "asked all the same: that computer does not let this one in");
  t.stopToHome();

  // the yes comes from the computer that has one; another device of the account gets it from here
  cli("approve.log", with({"--approve", t.id() + ":jelszo-12345"}));
  check(wait(t, 5, [&] { return !waits(); }), "approved there: the notice is gone here at once");
  press(t, L"Irányítás");
  check(wait(t, 15, [&] { return t.inRoom && t.picture && t.control == "granted"; }), "its computer now: one button, nothing to pair – the picture is here, and it can be controlled");
  t.stopToHome();
  press(t, L"Nézés");
  check(wait(t, 15, [&] { return t.picture; }), "Nézés: the picture is here");
  wait(t, 1.2, [&] { return t.control != "off"; });
  check(t.control == "off", "… and control was not even asked for");
  t.stopToHome();

  cli("phone.log", {"account", "--server", server, "--login", "anna:jelszo-12345", "--device-key", "phone.key", "--device-name", "Béla telefonja", "--token-file", "phone.token", "--seconds", "1"});
  check(wait(t, 5, [&] { return reads(t, L"Új eszköz lépett be a fiókodba") && reads(t, L"Béla telefonja") && reads(t, L"Engedélyezés"); }), "a new sign-in elsewhere: said above the computers, with what settles it");
  look(t, "elo-3-uj-eszkoz");
  press(t, L"Engedélyezés");
  type(t, ID_MODAL_EDIT, L"rossz-jelszo-1");
  t.enter(ID_MODAL_EDIT);
  check(wait(t, 5, [&] { return t.modal.open && t.modal.text.find(L"Hibás jelszó") == 0; }), "a wrong password: asked for again");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  t.enter(ID_MODAL_EDIT);
  check(wait(t, 5, [&] { return !waits(); }), "… the right one lets it in");
  t.openPane(kProfilePane);
  look(t, "elo-4-eszkozok");
  check(home::devices(t.account).size() == 3 && reads(t, L"Béla telefonja") && reads(t, L"Irodai gép"), "the profile lists the account's three devices");
  for (size_t i = 0; i < 4 && !(t.modal.open && t.modal.title.find(L"Béla telefonja") != std::wstring::npos); i++) {
    if (t.modal.open) press(t, L"Mégse");
    press(t, L"Eltávolítás…", i);
  }
  check(t.modal.open, "(the phone's button)");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  t.enter(ID_MODAL_EDIT);
  check(wait(t, 5, [&] { return home::devices(t.account).size() == 2 && !reads(t, L"Béla telefonja"); }), "taken off: gone from the list");

  // the authenticator app
  chosen(t, L"Hitelesítő kód bekapcsolása…");
  check(wait(t, 10, [&] { return t.modal.open && t.modal.picture.has_value(); }) && !t.modal.key.empty(), "the authenticator: its picture and its key");
  const std::wstring key = t.modal.key;
  type(t, ID_MODAL_EDIT, L"000000");
  t.enter(ID_MODAL_EDIT);
  check(wait(t, 5, [&] { return t.modal.open && t.modal.text.find(L"Hibás kód") != std::wstring::npos; }) && t.modal.key == key, "a wrong code is asked for again, with the same key");
  type(t, ID_MODAL_EDIT, codeOf(key, -1));
  t.enter(ID_MODAL_EDIT);
  check(wait(t, 5, [&] { return t.account["totp"].b(false); }) && reads(t, L"hitelesítő kód: be"), "the right one turns it on");
  chosen(t, L"Hitelesítő kód kikapcsolása…");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  type(t, ID_MODAL_EDIT2, codeOf(key));
  t.enter(ID_MODAL_EDIT2);
  check(wait(t, 5, [&] { return !t.account["totp"].b(true); }) && reads(t, L"hitelesítő kód: ki"), "… and off again, with the password and a code");

  // a sharing (of nothing: no picture is taken) in the permanent room, with an invitation that can be typed
  t.openPane(kSharePane);
  press(t, L"Képernyőmegosztás");
  t.click(B_PERMANENT);
  t.startSharing("", "");
  check(wait(t, 10, [&] { return t.roomCode.size() == 6 && t.keptRoom; }) && reads(t, L"Állandó szoba törlése…"), "sharing in the permanent room: it can be given up right there");
  const std::wstring room = t.roomCode;
  t.numbers[L"InviteShort"] = 1;
  t.picks = L"1 óráig";
  check(press(t, L"Meghívó…"), "(the invitation's menu)");
  check(wait(t, 10, [&] { return t.modal.open && t.modal.text.find(L"Most látod utoljára") != std::wstring::npos; }), "an invitation with a code to type: shown once, as it is told on");
  look(t, "elo-5-meghivo");
  std::string pass;
  for (size_t i = 0; i + 11 <= t.modal.text.size() && pass.empty(); i++) {
    const std::wstring eleven = t.modal.text.substr(i, 11);
    std::string letters;
    for (wchar_t c : eleven)
      if (c != L'-') letters += char(c);
    if (eleven[5] == L'-' && letters.size() == 10 && roomkey::invitePass(letters)) pass = letters;
  }
  check(!pass.empty() && t.clipboard.find("#" + narrow(room)) != std::string::npos, "… its link is on the (test's own) clipboard");
  t.closeModal(true);
  cli("guest.log", {"view", "--server", server, "--code", pass, "--name", "Vendég Vera", "--seconds", "20"}, true);
  check(wait(t, 15, [&] { return reads(t, L"Vendég Vera"); }), "with that code alone, and no account: the guest is in");
  look(t, "elo-6-megosztas");
  press(t, L"Állandó szoba törlése…");
  check(t.modal.open && t.modal.text.find(room) != std::wstring::npos, "(asked, with its code)");
  t.closeModal(true);
  check(wait(t, 10, [&] { return t.screen == Screen::Home && t.shareErr.find(L"A szobát törölték") != std::wstring::npos; }), "the permanent room given up from there: the sharing is over, and says why");
  check(wait(t, 5, [&] { return logOf("guest.log").find("\"reason\":\"deleted\"") != std::string::npos; }), "… the guest hears it too");
  check(t.texts[t.permanentRoomKey()].empty(), "… and this computer does not want it back");

  // somebody else's room, by a typed code: from Szobák, and – without an account – at the gate
  cli("host.log", {"host", "--server", server, "--account-token-file", "pc.token", "--device-key", "pc.key", "--kind", "screen", "--pattern", "--invite", "600:5:5::short", "--seconds", "60"}, true);
  check(wait(t, 10, [&] { return !after("host.log", "PASS").empty(); }), "(a room with such an invitation)");
  std::wstring told = widen(home::passText(after("host.log", "PASS")));
  std::transform(told.begin(), told.end(), told.begin(), [](wchar_t c) { return c >= L'a' && c <= L'z' ? wchar_t(c - 32) : c; });
  t.openPane(kRoomsPane);
  type(t, ID_CODE, told);
  t.enter(ID_CODE);
  check(wait(t, 15, [&] { return t.picture && t.guest; }), "a code told on the phone, typed under Szobák: the picture is here");
  t.stopToHome();
  t.openPane(kProfilePane);
  press(t, L"Kijelentkezés");
  t.closeModal(true);
  check(wait(t, 10, [&] { return !t.account.isObject(); }), "(signed out)");
  type(t, ID_GUEST_LINK, told);
  t.enter(ID_GUEST_LINK);
  check(wait(t, 15, [&] { return t.picture && t.guest; }), "… and at the gate, without an account: the same, as a guest");
  t.stopToHome();
  type(t, ID_GUEST_LINK, L"k7x2p-q9m4t");
  t.enter(ID_GUEST_LINK);
  check(wait(t, 15, [&] { return t.joinError == "invite"; }), "a code that nobody made: not in");
  t.stopToHome();
  form(t, false, L"anna", L"jelszo-12345");
  check(wait(t, 10, [&] { return t.account.isObject(); }) && home::approved(t.account, t.id()), "(signed in again: this device's yes is kept)");

  // the password: the others are out, this one stays in – with a sign-in of its own
  t.openPane(kProfilePane);
  const std::wstring before = t.secrets[L"AccountToken"];
  chosen(t, L"Jelszó módosítása…");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  type(t, ID_MODAL_EDIT2, L"uj-jelszo-67890");
  type(t, ID_MODAL_EDIT3, L"uj-jelszo-67890");
  t.enter(ID_MODAL_EDIT3);
  check(wait(t, 10, [&] { return t.modal.open && t.modal.title == L"Új jelszavad van"; }), "another password: it is that now");
  t.closeModal(true);
  check(t.account.isObject() && t.secrets[L"AccountToken"].size() > 20 && t.secrets[L"AccountToken"] != before, "… this one stays signed in, with a new sign-in kept");
  cli("pc-out.log", asPc);
  check(logOf("pc-out.log").find("ACCOUNT - expired") != std::string::npos, "… the other computer has to sign in again");
  chosen(t, L"Kijelentkezés minden eszközön…");
  type(t, ID_MODAL_EDIT, L"uj-jelszo-67890");
  t.enter(ID_MODAL_EDIT);
  check(wait(t, 10, [&] { return !t.account.isObject(); }) && t.secrets[L"AccountToken"].empty() && !t.accErr.empty(), "signed out everywhere: here too, nothing kept, and it says so: " + narrow(t.accErr));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2 || !std::getenv("SS_CLI") || !std::getenv("SS_DIR")) {
    puts("windows_live_test SERVER [FOLDER], from native/tests/windows_screens_session.sh");
    return 2;
  }
  netInit();
  server = argv[1];
  if (argc > 2) {
    pictures = argv[2];
    std::filesystem::create_directories(pictures);
  }
  all();
  printf(failures ? "%d failed\n" : "all fine\n", failures);
  return failures ? 1 : 0;
}
