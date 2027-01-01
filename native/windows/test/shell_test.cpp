// The Windows app's own screens (shell.h), drawn and pressed where no Windows is: how each looks (pictures, given a folder
// for them), that nothing in them is cut or lies over something else, what a click does, and what the account and a room
// change meanwhile. A local simulation: the Windows around them is a stand-in (stand_in.h), the letters are the Mac's. How
// it is on Windows, only Windows shows: ScreenShare.exe --ui-shot.
//   windows_shell_test [FOLDER]
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "clock.h"
#include "stand_in.h"
#include "use.h"

using namespace ss;
using namespace ss::ui;

namespace {

void opened(TestShell& t, const std::string& type, const char* more) {
  Json e = Json::object().set("type", type);
  const Json m = Json::parse(more);
  for (const auto& [k, v] : m.fields()) e.set(k, v);
  t.sharingEvent(e);
}

const char* kAccount = R"js({"user":"anna","totp":true,"computer":"pc","device":"pc","passkeys":[],
  "devices":[{"id":"pc","name":"ANNA-PC","os":"windows","added":1764000000000,"seen":1767080000000,"approved":true},
             {"id":"mac","name":"Anna MacBookja","os":"mac","added":1764200000000,"seen":1767050000000,"approved":true},
             {"id":"tel","name":"Böngésző (Chrome, Android)","os":"web","added":1767000000000,"seen":1767070000000,"approved":false}],
  "computers":[{"id":"pc","name":"ANNA-PC","os":"windows","online":true,"approved":true,"always":true,"own":true,"rooms":[]},
               {"id":"mac","name":"Anna MacBookja","os":"mac","online":true,"approved":true,"always":true,"own":true,"rooms":[{"code":"abc123","kind":"remote"}]},
               {"id":"iroda","name":"Irodai gép","os":"windows","online":true,"approved":true,"always":true,"own":true,"locked":true,"rooms":[{"code":"zar333","kind":"remote"}]},
               {"id":"tv","name":"Nappali","os":"windows","online":true,"approved":true,"always":false,"own":false,"rooms":[{"code":"ghi789","kind":"screen"}]},
               {"id":"regi","name":"Régi laptop","os":"windows","online":false,"approved":true,"always":true,"own":true,"rooms":[]}],
  "rooms":[{"code":"ghi789","kind":"screen","permanent":true,"sharing":true,"live":true,"computer":"tv"},
           {"code":"own111","kind":"gaming","permanent":true,"sharing":false,"live":false,"computer":"pc"}]})js";

const char* kViewers = R"({"list":[
  {"id":"v7","n":1,"name":"Bence","state":"connected","path":"lan","fps":60,"kbps":18400,"rtt":2,"lat":9,"audio":"flac"},
  {"id":"v8","n":2,"name":"","state":"connected","path":"relay","fps":58,"kbps":12100,"rtt":41,"lat":64,"audio":"opus","guest":true,"droppedVideo":3,"droppedAudio":1},
  {"id":"v9","n":3,"name":"Nagymama tabletje","state":"unsupported","whyText":"a böngésző nem tud H.265 képet lejátszani"}]})";

const char* kChat = R"({"supported":true,"list":[
  {"id":"1","from":"h","name":"Megosztó","text":"Sziasztok! Két perc, és kezdjük.","at":1767080000000,"host":true,"mine":true},
  {"id":"2","from":"v7","name":"Bence","text":"Nálunk tökéletes a kép. A hang is jó, csak a tabletet kell még átállítanom, mert azon valamiért nem indul el.","at":1767080060000}]})";

void signIn(TestShell& t, const char* account = kAccount) {
  t.sent.clear();
  t.answer("account", "account-login", account);
}

/* ------------------------------------------------ the gate */

void gate() {
  TestShell t;
  t.relayout();
  look(t, "belepes-uj");
  check(press(t, L"Fiók létrehozása") && t.accErr == L"Add meg a felhasználónevet." && t.focus == ID_ACC_USER && t.sent.empty(), "a new account needs a name");
  type(t, ID_ACC_USER, L" Anna ");
  type(t, ID_ACC_PASS, L"jelszo-12345");
  type(t, ID_ACC_AGAIN, L"jelszo-1234");
  press(t, L"Fiók létrehozása");
  check(t.accErr == L"A két jelszó nem egyezik." && t.focus == ID_ACC_AGAIN, "… the same password twice");
  look(t, "belepes-uj-hiba");
  type(t, ID_ACC_AGAIN, L"jelszo-12345");
  press(t, L"Fiók létrehozása");
  const Json m = t.asked();
  check(m["t"].str() == "account-register" && m["user"].str() == "anna" && m["password"].str() == "jelszo-12345" && m["label"].str() == "Windows – ANNA-PC" && t.accBusy, "the new account is asked for");
  check(!press(t, L"Létrehozás…"), "… once");
  // a server from before open registration: its password, once
  t.answer("account-error", "account-register", R"({"code":"auth"})");
  check(t.modal.open && t.boxShown(ID_MODAL_EDIT) && !t.boxShown(ID_ACC_USER), "an older server's password is asked for, over the gate");
  type(t, ID_MODAL_EDIT, L"szerver");
  t.enter(ID_MODAL_EDIT);
  check(t.asked()["hostPassword"].str() == "szerver" && !t.modal.open, "… and goes with the same request");
  t.answer("account-error", "account-register", R"({"code":"account-exists"})");
  check(!t.accErr.empty() && !t.accBusy, "… what was wrong is under the button: " + narrow(t.accErr));

  press(t, L"Van már fiókom");
  check(t.gateTab == 1 && t.accErr.empty() && t.focus == ID_ACC_PASS && !t.boxShown(ID_ACC_AGAIN), "signing in: name and password");
  look(t, "belepes");
  t.enter(ID_ACC_PASS);
  check(t.asked()["t"].str() == "account-login", "Enter signs in");
  t.answer("account-error", "account-login", R"({"code":"account-auth"})");
  check(t.shakeAt > 0 && !t.accErr.empty(), "a wrong password shakes it: " + narrow(t.accErr));
  t.enter(ID_ACC_PASS);
  t.asked();
  t.answer("account-error", "account-login", R"({"code":"account-code"})");
  check(t.accCodeNeeded && t.accErr.empty() && t.focus == ID_ACC_CODE && t.boxShown(ID_ACC_CODE), "the password was right: the code is asked for");
  look(t, "belepes-kod");
  type(t, ID_ACC_CODE, L"123456");
  t.enter(ID_ACC_CODE);
  check(t.asked()["code"].str() == "123456", "… and sent");
  t.answer("account", "account-login", (std::string(kAccount).substr(0, strlen(kAccount) - 1) + R"(,"token":"t0ken"})").c_str());
  check(t.account.isObject() && t.tab == kComputersPane && t.secrets[L"AccountToken"] == L"t0ken" && !t.account["token"].isString(), "signed in: the computers; the token is kept encrypted, and nowhere else");
  check(t.typed[ID_ACC_PASS].empty() && t.typed[ID_ACC_CODE].empty(), "… the password is not left in its box");

  // a guest: only with a temporary invitation
  TestShell g;
  g.relayout();
  type(g, ID_GUEST_LINK, L"abc123");
  press(g, L"Megnézem");
  check(!g.guestErr.empty() && g.did.empty(), "a guest does not come in with a room's code: " + narrow(g.guestErr));
  type(g, ID_GUEST_LINK, L"K7X2P-Q9M4T");
  press(g, L"Megnézem");
  check(g.has("watch k7x2pq9m4t"), "… but with an invitation's");

  // the sign-in from last time
  TestShell r;
  r.secrets[L"AccountToken"] = L"regi";
  r.resumeAccount();
  check(r.asked()["token"].str() == "regi" && r.accResuming && !r.boxShown(ID_ACC_USER), "the kept sign-in is taken up");
  r.answer("status", "", R"({"text":"Nem érem el a szervert. Újrapróbálom…","kind":"error"})");
  look(r, "belepes-varakozas");
  press(r, L"Belépés másik fiókkal");
  check(!r.accResuming && r.secrets.empty() && r.has("account dropped") && r.boxShown(ID_ACC_USER), "another account instead");
  r.secrets[L"AccountToken"] = L"lejart";
  r.resumeAccount();
  r.answer("account", "account-resume", R"({"user":null,"reason":"device-removed"})");
  check(!r.accErr.empty() && r.secrets.empty() && r.gateTab == 1, "one that ended says why: " + narrow(r.accErr));
  look(r, "belepes-vege");
}

/* ------------------------------------------------ Gépek */

void computers() {
  TestShell t;
  signIn(t);
  look(t, "gepek");
  check(press(t, L"Irányítás") && t.has("watch abc123 control"), "Irányítás goes to that computer's room, and asks for control");
  t.stopToHome();
  t.did.clear();
  check(press(t, L"Nézés") && t.has("watch abc123"), "Nézés only watches");
  t.stopToHome();
  t.picks = L"Megnyitás teljes képernyőn";
  check(pressIcon(t, L"További műveletek", 1) && t.opensFull("mac"), "a computer can open over the whole screen");
  check(t.opened.size() == 3, "(a Mac: nothing of a PC's start in its menu)");
  t.did.clear();
  press(t, L"Nézés");
  check(t.has("watch abc123 full"), "… and does");
  t.stopToHome();
  t.picks = L"Megnyitás teljes képernyőn";
  pressIcon(t, L"További műveletek", 1);
  check(!t.opensFull("mac") && !t.opened.empty() && t.opened[0].checked, "… until it is taken back");
  // „Indítás és BIOS”: of every PC – one that is off may be woken –, and of this one
  t.did.clear();
  t.picks = L"Indítás és BIOS…";
  check(pressIcon(t, L"További műveletek", 2) && t.has("start iroda") && t.opened.size() == 5, "a PC's start and its firmware, from its row");
  t.picks = L"Indítás és BIOS…";
  check(pressIcon(t, L"További műveletek", 4) && t.has("start regi"), "… one that is not there, too");
  t.picks = L"Indítás és BIOS…";
  check(pressIcon(t, L"További műveletek") && t.has("start here") && t.opened.size() == 1, "… and this one, looked at right here");
  t.did.clear();
  check(pressIcon(t, L"További műveletek", 2) && t.did.empty(), "a menu closed without choosing does nothing");
  // the one that is off: it says why
  t.draw();
  int off = 0;
  for (const auto& [id, text] : t.tips) off += text.find(L"Kapcsold be a gépet") != std::wstring::npos && t.hitAt(t.tipRects[id].cx(), t.tipRects[id].cy()) == ID_NONE;
  check(off == 2, "a computer that is off: neither button is one, and both say what helps");

  t.picks = L"Eltávolítás a fiókból…";
  pressIcon(t, L"További műveletek", 4);
  check(t.modal.open && t.modal.title == L"Eltávolítod a fiókból: Régi laptop?" && t.sent.empty(), "a computer is removed after a yes: " + narrow(t.modal.title));
  look(t, "gepek-eltavolitas");
  press(t, L"Eltávolítás");
  check(t.asked()["id"].str() == "regi" && !t.modal.open, "… then");
  t.answer("computers", "computer-remove", R"({"list":[{"id":"pc","name":"ANNA-PC","os":"windows","online":true,"approved":true}],"rooms":[]})");
  check(!reads(t, L"Régi laptop") && !reads(t, L"Nappali") && reads(t, L"Másik géped itt jelenik meg"), "the list follows the server");

  // the device that waits
  signIn(t);
  check(press(t, L"Engedélyezés") && t.modal.open && t.modal.title.find(L"Böngésző (Chrome, Android)") != std::wstring::npos, "a new device is allowed right there");
  type(t, ID_MODAL_EDIT, L"rossz");
  t.enter(ID_MODAL_EDIT);
  Json m = t.asked();
  check(m["t"].str() == "device-approve" && m["id"].str() == "tel" && m["password"].str() == "rossz" && t.typed[ID_MODAL_EDIT].empty(), "… with the password, which is not left in the box");
  t.answer("account-error", "device-approve", R"({"code":"account-auth"})");
  check(t.modal.open && t.modal.text.find(L"Hibás jelszó") == 0, "a wrong one is asked for again");
  look(t, "gepek-engedelyezes");
  press(t, L"Mégse");
  check(!t.modal.open && t.sent.empty(), "… or not");

  // this device is the one that waits; and the first of an account
  TestShell w;
  signIn(w, R"({"user":"anna","totp":false,"computer":"pc","device":"pc","passkeys":[],"rooms":[],
    "devices":[{"id":"pc","name":"ANNA-PC","os":"windows","added":1767080000000,"seen":1767080000000,"approved":false}],
    "computers":[{"id":"pc","name":"ANNA-PC","os":"windows","online":true,"approved":false}]})");
  look(w, "gepek-elso-eszkoz");
  check(press(w, L"Hitelesítő kód bekapcsolása…") && w.asked()["t"].str() == "account-totp", "an account with no approved device: the authenticator is offered right there");
  w.answer("account-totp", "account-totp", R"({"secret":"JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP","uri":"otpauth://totp/Zeylu%3Aanna?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Zeylu&digits=6&period=30"})");
  check(w.modal.open && w.modal.picture && w.modal.boxes.size() == 2 && w.modal.key == L"JBSW Y3DP EHPK 3PXP JBSW Y3DP EHPK 3PXP", "… its picture, its key, the first code and the password");
  look(w, "hitelesito-kod");
  type(w, ID_MODAL_EDIT, L"111111");
  w.enter(ID_MODAL_EDIT);
  check(w.focus == ID_MODAL_EDIT2 && w.modal.open, "Enter goes to the next box");
  type(w, ID_MODAL_EDIT2, L"jelszo-12345");
  w.enter(ID_MODAL_EDIT2);
  m = w.asked();
  check(m["t"].str() == "account-totp-on" && m["code"].str() == "111111" && m["password"].str() == "jelszo-12345", "… and then it is turned on");
  w.answer("account-error", "account-totp-on", R"({"code":"account-code","wrong":true})");
  check(w.modal.open && w.modal.picture && !w.modal.key.empty(), "a wrong code: the same key once more");
  press(w, L"Mégse");
  for (int i = 0; i < 3; i++) w.draw();
  check(!w.modal.picture && w.modal.key.empty() && w.modal.text.empty(), "the key is kept nowhere once the question is gone");
  // several wait: to the devices
  TestShell s;
  signIn(s, R"({"user":"anna","totp":true,"computer":"pc","device":"pc","passkeys":[],"rooms":[],"computers":[],
    "devices":[{"id":"pc","name":"ANNA-PC","os":"windows","approved":true},{"id":"a","name":"Laptop","os":"windows","approved":false},{"id":"b","name":"Telefon","os":"web","approved":false}]})");
  look(s, "gepek-ketto-var");
  press(s, L"Eszközök");
  check(s.tab == kProfilePane, "two devices wait: the notice opens the list of them");
}

/* ------------------------------------------------ Szobák */

void rooms() {
  TestShell t;
  signIn(t);
  press(t, L"Szobák");
  check(t.tab == kRoomsPane && t.numbers[L"HomeTab"] == kRoomsPane && t.focus == ID_CODE && t.boxShown(ID_CODE), "Szobák is kept as the last tab, its box ready");
  look(t, "szobak");
  press(t, L"Belépés");
  check(t.joinErr == L"Írd be a szobakódot, vagy illeszd be a linket.", "an empty box says what goes in it");
  look(t, "szobak-hiba");
  type(t, ID_CODE, L"https://pelda.hu/#abc123.abcdefghijklmnopqrstuvwxyz");
  t.enter(ID_CODE);
  check(t.has("watch abc123.abcdefghijklmnopqrstuvwxyz") && t.joinErr.empty(), "a link opens its room, with its key");
  t.stopToHome();
  type(t, ID_CODE, L"k7x2p q9m4t");
  t.enter(ID_CODE);
  check(t.has("watch k7x2pq9m4t"), "… and an invitation's code");
  t.stopToHome();
  t.did.clear();
  check(press(t, L"Belépés", 1) && t.has("watch ghi789"), "a room of the account's by its button");
  t.stopToHome();
  t.picks = L"Állandó szoba törlése…";
  pressIcon(t, L"További műveletek");
  check(t.modal.open && t.modal.danger, "a permanent room is given up after a yes");
  look(t, "szobak-torles");
  t.texts[L"PermanentRoom"] = L"ghi789;tok";
  press(t, L"Szoba törlése");
  check(t.asked()["code"].str() == "ghi789", "… then");
  t.answer("room-deleted", "room-delete", R"({"code":"ghi789"})");
  check(t.texts[L"PermanentRoom"].empty(), "… and this computer forgets it too");
  t.homeWith(L"A szoba (abc123), amit néztél, közben bezárult.");
  check(t.tab == kRoomsPane && reads(t, L"közben bezárult"), "what went wrong while watching is under the code");
}

/* ------------------------------------------------ Megosztás */

void sharing() {
  TestShell t;
  t.screens = {L"1. kijelző (2560×1440, fő)", L"2. kijelző (1920×1080)"};
  t.hid.ok = true;
  t.hid.devices.resize(3);
  t.hid.devices[0].mouse = true;
  t.hid.devices[0].handle = 1;
  t.hid.devices[0].name = L"Logitech G Pro";
  t.hid.devices[1].name = L"HID billentyűzet";
  t.hid.devices[2].mouse = t.hid.devices[2].touchpad = true;
  t.hid.devices[2].handle = 3;
  t.hid.devices[2].name = L"Precíziós érintőpad";
  signIn(t);
  press(t, L"Megosztás");
  look(t, "megosztas");
  press(t, L"Képernyőmegosztás");
  check(t.share == Share::Screen && t.kind == kScreenShare, "first only what it is for, then how");
  look(t, "megosztas-kepernyo");
  t.picks = L"2. kijelző (1920×1080)";
  press(t, L"1. kijelző (2560×1440, fő)");
  t.picks = L"1080p · 120 FPS";
  press(t, L"Eredeti");
  check(t.monitor == 1 && t.quality == 5 && t.numbers[L"Quality4"] == 5, "the monitor and the quality, from their menus");
  press(t, L"Veszteségmentes kép");
  check(t.lossless && !press(t, L"Eredeti RGB · 60 FPS"), "the lossless picture has one quality");
  look(t, "megosztas-vesztesegmentes");
  press(t, L"Veszteségmentes kép");
  press(t, L"Állandó szoba");
  press(t, L"Indítás");
  check(t.permanent && t.has("share 0"), "one button starts it");
  t.stopToHome();

  press(t, L"Vissza");
  press(t, L"Távoli asztal");
  look(t, "megosztas-tavoli-asztal");
  check(press(t, L"Saját eszközeim párosítás nélkül") && t.modal.open && !t.ownDevicesComeIn(), "the own devices without pairing: first what changes with it");
  look(t, "sajat-eszkozok-kerdes");
  press(t, L"Bekapcsolás");
  check(t.ownDevicesComeIn() && t.has("agent told"), "… then it is on, the background access knows it too");
  press(t, L"Kérdés nélkül irányíthatják");
  check(t.numbers[L"AgentUnattended"] == 0, "asking each time can be chosen");
  look(t, "megosztas-tavoli-asztal-sajat");
  press(t, L"Vissza");
  press(t, L"Játék");
  look(t, "megosztas-jatek");
  press(t, L"Távoli játék");
  check(t.kind == kRemoteGame && t.numbers[L"Kind"] == kRemoteGame, "a game somebody plays from afar");
  look(t, "megosztas-tavoli-jatek");
  press(t, L"Vissza");
  check(t.share == Share::Games, "back goes one step");
  press(t, L"Helyi játék – csak nézés");
  t.showHid = true;
  look(t, "megosztas-helyi-jatek");
  press(t, L"Vissza");
  press(t, L"Vissza");
  check(t.share == Share::Choices, "… and one more");
}

/* ------------------------------------------------ what the devices that come in may do, and which folders they reach */

void folders(TestShell& t) {
  auto flip = [&t](const wchar_t* which) { // (each in force at once)
    t.did.clear();
    return press(t, which) && t.has("agent told");
  };
  auto kept = [&t] { return places::from(narrow(t.texts[L"AgentPlaces"])); };
  check(reads(t, L"Kérdés nélkül") && !reads(t, L"Az eszközeid által elérhető mappák") && !t.agentFilesOn(), "always-on access: seeing and driving are on, files are not until its owner turns them on");
  check(flip(L"Irányítás") && t.numbers[L"AgentControl"] == 0 && !reads(t, L"Kérdés nélkül"), "only to be watched: at once, and there is nothing to ask about then");
  check(flip(L"Irányítás") && t.agentControlOn() && reads(t, L"Kérdés nélkül"), "… and driven again");
  check(flip(L"Nézés") && t.numbers[L"AgentView"] == 0 && !t.agentControlOn() && t.numbers[L"AgentControl"] == 1, "not even watched: nobody drives what they cannot see");
  check(!press(t, L"Irányítás") && !reads(t, L"Kérdés nélkül"), "… that switch waits for the other");
  look(t, "allando-eleres-nezes-nelkul");
  t.tried.clear();
  check(flip(L"Fájlátvitel") && t.agentFilesOn() && t.tried.size() == 3 && reads(t, L"Kérdés nélkül"), "files alone: the usual three folders, looked into; and whether they are asked for each time");
  check(t.texts[L"AgentPlaces"].empty() && reads(t, L"Letöltések") && reads(t, L"C:\\Users\\Anna\\Downloads") && reads(t, L"Asztal") && reads(t, L"Dokumentumok"), "… each with its path");
  look(t, "allando-eleres-mappak");
  t.picks = L"Csak letöltés innen";
  check(flip(L"Letöltés és feltöltés") && t.opened.size() == 3 && t.opened[0].checked && kept().size() == 3 && kept()[0].read && !kept()[0].write && kept()[1].write, "a direction for each, from its menu");
  t.did.clear();
  check(press(t, L"Letöltés és feltöltés") && !t.has("agent told"), "… closed without a choice: nothing");
  t.placesTried({{"C:\\Users\\Anna\\Desktop", "denied"}, {"C:\\Users\\Anna\\Documents", "missing"}});
  check(reads(t, L"A Windows nem engedi megnyitni ezt a mappát.") && reads(t, L"Ez a mappa most nincs meg."), "one that cannot be opened says why");
  look(t, "allando-eleres-mappak-baj");
  t.did.clear();
  check(pressIcon(t, L"Mappa elvétele: Dokumentumok") && t.has("agent told") && kept().size() == 2 && !reads(t, L"Ez a mappa most nincs meg."), "one is taken back");

  t.picked = {{"D:\\Filmek", "Filmek"}};
  t.tried.clear();
  check(flip(L"Mappa hozzáadása…") && !t.modal.open && kept().size() == 3 && kept()[2].path == "D:\\Filmek" && t.tried.size() == 3, "another is given, and looked into");
  t.picked = {{"C:\\Users\\Anna", "Anna"}, {"d:\\filmek\\", "filmek"}, {"E:\\", "Adatok (E:)"}};
  press(t, L"Mappa hozzáadása…");
  check(t.modal.open && t.modal.title == L"Biztosan ezt a mappát adod meg? Anna" && t.modal.text.find(L"jelszavak és kulcsok") != std::wstring::npos && kept().size() == 3, "all that is its owner's own: asked first, with why");
  look(t, "allando-eleres-mappa-biztosan");
  press(t, L"Mégse");
  check(t.modal.open && t.modal.title == L"Ezt a mappát nem adtuk hozzá" && t.modal.text.find(L"már a listán van") != std::wstring::npos, "… not that one; the next is there already, however it is written");
  press(t, L"Rendben");
  check(!t.modal.open && kept().size() == 4 && kept()[3].path == "E:\\", "… and the third is given");
  t.picked = {{"C:\\Users\\Anna\\AppData\\Roaming", "Roaming"}};
  press(t, L"Mappa hozzáadása…");
  check(t.modal.open && t.modal.text.find(L"alkalmazások adatai") != std::wstring::npos, "where programs keep their data: asked, too");
  check(press(t, L"Hozzáadás") && kept().size() == 5, "… and given to who means it");
  t.did.clear();
  press(t, L"Mappa hozzáadása…");
  check(t.has("folders picked") && !t.has("agent told") && !t.modal.open, "the picker closed without a choice: nothing");
  look(t, "allando-eleres-mappak-tobb");
  for (const wchar_t* one : {L"Mappa elvétele: Letöltések", L"Mappa elvétele: Asztal", L"Mappa elvétele: Filmek", L"Mappa elvétele: Adatok (E:)", L"Mappa elvétele: Roaming"}) pressIcon(t, one);
  check(kept().empty() && !t.texts[L"AgentPlaces"].empty() && t.agentPlaces().empty() && reads(t, L"Egyetlen mappa sincs megadva: így semmit sem lehet másolni."), "all taken back: none, not the usual ones again");
  look(t, "allando-eleres-nincs-mappa");
  check(flip(L"Fájlátvitel") && !t.agentFilesOn() && !reads(t, L"Az eszközeid által elérhető mappák"), "files off again: at once");
  check(flip(L"Nézés") && t.agentControlOn(), "… and to be seen again: driven too, as before");
}

/* ------------------------------------------------ the profile */

void profile() {
  TestShell t;
  signIn(t);
  check(pressIcon(t, L"Profil és beállítások") && t.tab == kProfilePane, "the profile is beside the tabs");
  look(t, "profil");
  t.picks = L"Hitelesítő kód kikapcsolása…";
  press(t, L"Beállítás…");
  check(t.modal.open && t.modal.boxes.size() == 2, "the authenticator is turned off with the password and a code");
  look(t, "profil-kod-ki");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  type(t, ID_MODAL_EDIT2, L"222222");
  t.enter(ID_MODAL_EDIT2);
  check(t.asked()["t"].str() == "account-totp-off", "… then");
  t.answer("account-error", "account-totp-off", R"({"code":"account-code","wrong":true})");
  check(t.modal.open && t.modal.text.find(L"\n\nUtána") != std::wstring::npos, "a wrong code is asked for again");
  press(t, L"Mégse");

  t.picks = L"Jelszó módosítása…";
  press(t, L"Beállítás…");
  look(t, "profil-jelszo");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  type(t, ID_MODAL_EDIT2, L"uj-jelszo-1");
  type(t, ID_MODAL_EDIT3, L"uj-jelszo-2");
  t.enter(ID_MODAL_EDIT3);
  check(t.sent.empty() && t.modal.open && t.modal.text.find(L"nem egyezik") != std::wstring::npos, "a new password twice the same");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  type(t, ID_MODAL_EDIT2, L"uj-jelszo-1");
  type(t, ID_MODAL_EDIT3, L"uj-jelszo-1");
  press(t, L"Módosítás");
  const Json m = t.asked();
  check(m["newPassword"].str() == "uj-jelszo-1" && m["password"].str() == "jelszo-12345", "… goes to the server");
  t.answer("account", "account-password", kAccount);
  check(t.modal.open && t.modal.title == L"Új jelszavad van" && t.modal.cancel.empty(), "… and it says so");
  look(t, "profil-uj-jelszo");
  press(t, L"Rendben");
  t.picks = L"Passkey a weblapon…";
  press(t, L"Beállítás…");
  check(t.has("site"), "a passkey is made on the website");
  t.picks = L"Kijelentkezés minden eszközön…";
  press(t, L"Beállítás…");
  type(t, ID_MODAL_EDIT, L"jelszo-12345");
  t.enter(ID_MODAL_EDIT);
  check(t.asked()["t"].str() == "account-revoke-sessions", "signing out everywhere takes the password");
  t.answer("account-error", "account-revoke-sessions", R"({"code":"timeout"})");
  check(t.modal.open && t.modal.title == L"Nem sikerült mindenhol kijelentkezni", "… and no answer is said too: " + narrow(t.modal.text));
  press(t, L"Rendben");

  // the devices
  press(t, L"Eltávolítás…", 2);
  check(t.modal.open && t.modal.title.find(L"Anna MacBookja") != std::wstring::npos, "a device is removed: " + narrow(t.modal.title));
  press(t, L"Mégse");

  // always-on access: the first time
  check(reads(t, L"Kikapcsolva: a gép csak akkor érhető el"), "always-on access is off, and says so");
  press(t, L"Bekapcsolás");
  check(t.modal.open && t.modal.text.find(L"párosítás nélkül érik el") != std::wstring::npos, "always-on access says what it brings");
  look(t, "allando-eleres-kerdes");
  press(t, L"Telepítés");
  check(t.has("service set up") && t.agentBusy, "… then Windows asks");
  look(t, "allando-eleres-telepites");
  t.agentSetUp(true, 1223);
  check(!t.agentBusy && t.accErr.find(L"Nem kaptam rendszergazdai engedélyt") == 0 && t.number(L"AgentEnabled", 0) == 0, "nobody said yes: nothing changed, and it says so");
  look(t, "allando-eleres-nem-engedte");
  t.accErr.clear();
  press(t, L"Bekapcsolás");
  press(t, L"Telepítés");
  t.now = {true, AgentNow::Service::Running, true, L"elérhető a fiókodból", L""};
  t.agentSetUp(true, 0);
  check(t.numbers[L"AgentEnabled"] == 1 && t.ownDevicesComeIn() && t.has("agent started"), "a yes: it is on, for the account's own devices too");
  t.lists[Keep::Paired] = {{"k1", "Telefon"}, {"k2", "Anna régi laptopja"}};
  look(t, "allando-eleres-be");
  auto told = [&t](AgentNow::Service service, bool there, const wchar_t* words) {
    t.now.service = service;
    t.now.there = there;
    t.agentCheckedAt = -1e9;
    return reads(t, words);
  };
  check(told(AgentNow::Service::Missing, false, L"nincs telepítve") && told(AgentNow::Service::Stopped, false, L"szolgáltatás nem fut") && told(AgentNow::Service::Running, false, L"Indul…") &&
            told(AgentNow::Service::Running, true, L"elérhető a fiókodból"),
        "what it said last is told only while it is there to say it");
  folders(t);
  press(t, L"Megszüntetés…");
  check(t.modal.open && t.modal.title == L"Megszünteted a párosítást: Anna régi laptopja?", "a pairing is taken back alone: " + narrow(t.modal.title));
  press(t, L"Megszüntetés");
  check(t.lists[Keep::Paired].size() == 1 && t.lists[Keep::Paired][0].first == "k1", "… that one");
  t.now.old = L"2.2.150";
  t.agentCheckedAt = -1e9;
  look(t, "allando-eleres-regi");
  t.did.clear();
  press(t, L"Frissítés");
  check(t.has("service set up") && t.agentBusy, "an earlier version of it is changed from there");
  t.agentSetUp(true, 0);
  t.now.old.clear();
  press(t, L"Kikapcsolás");
  check(t.numbers[L"AgentEnabled"] == 0 && t.has("agent stopped") && t.modal.open && t.modal.cancel == L"Maradjon", "turned off at once; the service goes too, if wanted");
  press(t, L"Maradjon");

  // the key of this computer could not be kept
  t.deviceNotKept = true;
  look(t, "profil-kulcs-nelkul");
  t.deviceNotKept = false;
  press(t, L"Kijelentkezés");
  press(t, L"Kijelentkezés");
  check(t.asked()["t"].str() == "account-logout", "signing out after a yes");
  t.answer("account", "account-logout", R"({"user":null,"reason":"signed-out"})");
  check(!t.account.isObject() && !reads(t, L"Eszközök") && t.boxShown(ID_ACC_USER), "… and nothing of the account is left on the screen");
}

/* ------------------------------------------------ the sharing window */

void hosting() {
  TestShell t;
  t.screens = {L"1. kijelző (2560×1440, fő)"};
  signIn(t);
  t.show(Screen::Hosting);
  t.statusText = L"Kapcsolódás a szerverhez…";
  look(t, "ablak-indul");
  opened(t, "status", R"({"text":"Kapcsolódva. A nézők a linkkel vagy a kóddal csatlakozhatnak.","kind":"ok"})"); // (the engine's words)
  opened(t, "hosted", R"({"code":"abc123","link":"https://pelda.hu/#abc123.abcdefghijklmnopqrstuvwxyz","token":"tok","permanent":true})");
  check(t.has("remember abc123 host") && t.texts[L"PermanentRoom"] == L"abc123;tok" && t.title == L"Megosztás · abc123", "the room: kept to come back to, the permanent one with its token");
  t.info = L"Kép: 2560×1440 · NVENC (hardveres) · 60 FPS · 2.1 ms/kép · hang: 5.1";
  look(t, "ablak-ures");
  opened(t, "viewers", kViewers);
  opened(t, "chat-history", kChat);
  opened(t, "invites", R"({"only":true,"list":[{"id":"i1","label":"","expires":1767090000000,"uses":1,"watching":0,"short":true},{"id":"i2","label":"Bence","session":true,"uses":null,"watching":2,"numeric":true}]})");
  look(t, "ablak-nezok");
  press(t, L"Link másolása");
  check(t.clipboard == "https://pelda.hu/#abc123.abcdefghijklmnopqrstuvwxyz", "the link goes to the clipboard");
  t.setChatNote(L"Nincs kapcsolat a szobával – az üzenet nem ment el.");
  look(t, "ablak-chat-hiba");
  press(t, L"Szünet");
  check(!t.live && reads(t, L"SZÜNETEL · Képernyőmegosztás"), "a pause");
  press(t, L"Folytatás");

  // the invitations' menu
  const std::vector<MenuItem> menu = t.inviteMenu();
  int invitations = 0, revocable = 0;
  for (const MenuItem& i : menu) {
    invitations += i.sub.size() == std::size(kInviteLifetimes);
    revocable += i.text.rfind(L"Visszavonás: ", 0) == 0;
    if (i.text.rfind(L"Visszavonás: ", 0) == 0) printf("      %s\n", narrow(i.text).c_str());
  }
  check(invitations == 3 && revocable == 2 && !menu[0].enabled, "invitations: three kinds with their lifetimes, and each one there can be taken back");
  opened(t, "invite", R"({"link":"https://pelda.hu/#abc123.k~t","pass":"k7x2pq9m4t","code":"123456"})");
  check(t.clipboard == "https://pelda.hu/#abc123.k~t" && t.modal.open && t.modal.text.find(L"k7x2p-q9m4t") != std::wstring::npos && t.modal.text.find(L"123456") != std::wstring::npos,
        "a new one: its link on the clipboard, its codes shown once");
  look(t, "meghivo-kesz");
  press(t, L"Rendben");

  // the longest of the engine's news
  opened(t, "status", R"({"text":"A szerver nem tudta menteni a szoba beállításait. A korábbi beállítások maradtak érvényben. Ellenőrizd a szerver adattárát.","kind":"warn"})");
  look(t, "ablak-szerver-hiba");
  opened(t, "status", R"js({"text":"Megszakadt a kapcsolat a szerverrel, újracsatlakozás… (a nézők látnak tovább)","kind":"warn","offline":true})js");
  look(t, "ablak-ujracsatlakozas");

  // everyone out; ending it
  press(t, L"Minden néző kiléptetése");
  look(t, "ablak-kileptetes");
  press(t, L"Mégse");
  press(t, L"Állandó szoba törlése…");
  check(t.modal.open && t.modal.text.find(L"abc123") != std::wstring::npos, "the permanent room can be given up from here");
  press(t, L"Mégse");
  press(t, L"Megosztás vége");
  check(t.modal.open && t.modal.text.find(L"Az állandó szoba kódja megmarad.") != std::wstring::npos, "ending it: the permanent room stays");
  look(t, "ablak-vege");
  press(t, L"Befejezés");
  check(t.screen == Screen::Home && t.viewers.size() == 0, "… then home");

  // what the server ends
  t.show(Screen::Hosting);
  t.kind = kRemoteDesktop;
  opened(t, "hosted", R"({"code":"abc123","link":"l","token":"tok","permanent":true})");
  opened(t, "closed", R"({"reason":"deleted"})");
  check(t.screen == Screen::Home && t.tab == kSharePane && t.share == Share::RemoteDesktop && t.texts[L"PermanentRoom"].empty() && reads(t, L"A szobát törölték"), "the room was given up elsewhere: home, where it was set up, with why");
  look(t, "megosztas-vege-hiba");
  t.show(Screen::Hosting);
  t.did.clear();
  opened(t, "host-error", R"({"code":"storage"})");
  check(!t.has("forget") && t.has("ended") && t.shareErr.find(L"A szerver nem tudta menteni") == 0, "a full disk at the server: the kept room is not forgotten");
}

/* ------------------------------------------------ remote desktop: who comes in, who controls */

void control() {
  TestShell t;
  signIn(t);
  t.kind = kRemoteDesktop;
  t.show(Screen::Hosting);
  opened(t, "hosted", R"({"code":"abc123","link":"https://pelda.hu/#abc123.abcdefghijklmnopqrstuvwxyz","token":"tok","permanent":false})");
  opened(t, "viewers", R"({"list":[{"id":"v1","n":1,"name":"Anna MacBookja","device":"Anna MacBookja","own":true,"state":"connected","path":"lan","fps":60,"kbps":20100,"rtt":1,"lat":8}]})");
  look(t, "tavoli-asztal");
  opened(t, "control", R"({"id":"v1","on":true,"device":"Anna MacBookja"})");
  check(t.controlBy == L"Anna MacBookja" && reads(t, L"Anna MacBookja irányítja"), "who controls this computer is said by name");
  look(t, "tavoli-asztal-iranyitjak");
  opened(t, "control", R"({"id":"v1","on":false})");
  check(reads(t, L"Senki nem irányítja"), "… until it ends");

  // questions: one after the other, and gone when nobody waits for the answer
  opened(t, "control-request", R"({"id":"v1","n":1,"device":"Anna MacBookja","prompt":"p1"})");
  check(t.modal.open && t.modal.text.find(L"„Anna MacBookja”") == 0 && t.flashes == 1, "a device asks to control it");
  look(t, "tavoli-asztal-keres");
  opened(t, "pair-request", R"({"id":"q1","name":"Telefon","pub":"k","code":"402 117"})");
  check(t.modal.controlId == "v1", "another question waits for its turn");
  opened(t, "control-closed", R"({"id":"v1","prompt":"p1"})");
  check(t.modal.open && t.modal.pairId == "q1" && t.modal.text.find(L"402 117") != std::wstring::npos, "the first one's device gave up: its question goes, the other is asked");
  look(t, "parositas-keres");
  opened(t, "pair-closed", R"({"id":"q1","why":"expired"})");
  check(t.modal.open && t.modal.title == L"Nem jött létre a párosítás" && t.modal.pairId.empty(), "… its time is over: a note instead");
  press(t, L"Rendben");
  opened(t, "paired", R"({"pub":"k9","name":"Telefon","code":"1"})");
  check(t.lists[Keep::Paired].size() == 1, "a paired device is kept");
  opened(t, "control-request", R"({"id":"v1","device":"Anna MacBookja","prompt":"p2"})");
  t.stopToHome();
  check(!t.modal.open, "the room ends: its question with it");

  // a remote game: the local mouse first
  t.kind = kRemoteGame;
  t.show(Screen::Hosting);
  t.hid.ok = true;
  t.hid.devices.resize(1);
  t.hid.devices[0].mouse = true;
  t.hid.devices[0].handle = 1;
  t.hid.devices[0].name = L"Logitech G Pro";
  opened(t, "hosted", R"({"code":"abc123","link":"https://pelda.hu/#abc123.abcdefghijklmnopqrstuvwxyz","token":"tok"})");
  look(t, "tavoli-jatek");
}

/* ------------------------------------------------ another account state meanwhile, a longer list than the window */

void rest() {
  TestShell t;
  signIn(t);
  t.updateVersion = "2.2.160";
  look(t, "frissites");
  t.updating = true;
  t.updateProgress = 40;
  look(t, "frissites-letoltes");
  t.updating = false;
  t.updateProgress = -1;
  t.updateVersion.clear();
  // scrolled in a low window: what is clicked is what is seen
  t.openPane(kProfilePane);
  t.scrollTarget = 1e6f;
  t.draw(2, 1, 460);
  if (!pictures.empty()) t.canvas.save(pictures + "/gorgetve.png");
  bool on = false;
  for (const auto& [text, r] : t.canvas.said()) on = on || (text == L"Bekapcsolás" && t.hitAt(r.cx(), r.cy()) == B_AGENT);
  check(on && t.scroll > 0, "scrolled: the places to click go with the picture");
  t.openPane(kComputersPane);
  check(t.scrollTarget == 0, "another pane starts at its top");

  // a tip
  t.draw();
  for (const auto& [id, r] : t.tipRects)
    if (t.tips[id] == L"Profil és beállítások") {
      t.point(r.cx(), r.cy());
      break;
    }
  t.draw(2);
  if (!pictures.empty()) t.canvas.save(pictures + "/sugo.png");
  check(std::any_of(t.canvas.said().begin(), t.canvas.said().end(), [](const auto& s) { return s.first == L"Profil és beállítások"; }), "the mouse rests on an icon: it says what it is");

  // a sharing goes on while the sign-in ends elsewhere
  t.show(Screen::Hosting);
  t.answer("account", "", R"({"user":null,"reason":"device-removed"})");
  check(!t.account.isObject(), "signed out from another device");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) {
    pictures = argv[1];
    std::filesystem::create_directories(pictures);
  }
  gate();
  computers();
  rooms();
  sharing();
  profile();
  hosting();
  control();
  rest();
  printf(failures ? "%d failed\n" : "all fine\n", failures);
  return failures ? 1 : 0;
}
