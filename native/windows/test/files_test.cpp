// The Windows app's „Fájlok” window, without Windows and without files: what the exchange tells is played, the mouse and the
// keys are used on what is drawn, and what is asked for is looked at. A local simulation, on a Mac: the real window round it
// (its text boxes, menus, the clipboard, dragging) is files_window.cpp's, and only Windows shows that.
//   windows_files_test [FOLDER]   … and its pictures go into the folder
#include <cstdio>
#include <filesystem>
#include <functional>

#include "files_screen.h"
#include "use.h"

namespace ss::ui {
namespace {

std::vector<Json> asked;

struct TestFiles : FilesScreen {
  std::map<int, std::wstring> boxes;
  std::wstring title;
  std::string kept, openedFolder;
  std::vector<std::string> shown, clipboard, draggedOut;
  bool ours = false;   // what is on the clipboard was put there from here
  int copies = 0, flashes = 0, drags = 0;
  std::vector<MenuItem> opened;
  std::wstring picks;  // chosen in the next menu, by its words
  std::string folder;  // … in the folder picker
  std::function<void()> dragging;
  double clock = 1000;
  float W = kFirstW, H = kFirstH;
  float drawn = 0, contentHeight = 0; // (use.h looks at them: the main window scrolls)

  TestFiles() : FilesScreen("pc", "Irodai gép", "Anna gépe", "C:\\Users\\anna\\Downloads", [](const Json& r) { asked.push_back(r); }) { begin(); }

  std::wstring boxText(int id) override { return boxes[id]; }
  void setBox(int id, const std::wstring& text) override { boxes[id] = text; }
  void focusBox(int id) override { boxFocused(id); }
  void redraw() override {}
  double now() override { return clock; }
  void rename(const std::wstring& t) override { title = t; }
  void flash() override { flashes++; }
  int menu(const std::vector<MenuItem>& items, float x, float y) override {
    opened = items;
    check(x >= 0 && y >= 0 && x <= W && y <= H, "the menu opens on the window");
    const std::wstring words = std::exchange(picks, L"");
    for (const MenuItem& m : items)
      if (!words.empty() && m.enabled && m.text.substr(0, m.text.find(L'\t')) == words) return m.id;
    return 0;
  }
  std::vector<std::pair<std::wstring, std::string>> ownFolders() override { return {{L"Letöltések", "C:\\Users\\anna\\Downloads"}, {L"Asztal", "C:\\Users\\anna\\Desktop"}}; }
  std::string pickFolder(const std::string&) override { return folder; }
  void openFolder(const std::string& path) override { openedFolder = path; }
  void reveal(const std::vector<std::string>& paths) override { shown = paths; }
  void keepFolder(const std::string& path) override { kept = path; }
  void copyFiles(const std::vector<std::string>& paths) override { clipboard = paths, ours = true, copies++; }
  bool copiedHere() override { return ours; }
  std::vector<std::string> copiedFiles() override { return clipboard; }
  void drag(const std::vector<std::string>& paths) override {
    draggedOut = paths, drags++;
    if (dragging) dragging();
  }

  /** As it is once nothing moves. */
  void draw(float scale = 1, float wider = 1) {
    for (int i = 0; i < 70; i++) {
      clock += 40;
      anim.frame(clock);
      canvas.begin(W, H, 0.1f, wider);
      FilesScreen::draw(W, H);
      canvas.end();
      if (!anim.active()) break;
    }
    clock += 40;
    anim.frame(clock);
    canvas.begin(W, H, scale, wider);
    FilesScreen::draw(W, H);
    canvas.end();
  }
  void press(float x, float y, Mods m = {}, int clicks = 1) {
    moved(x, y);
    down(x, y, m, clicks);
    up(x, y);
  }
  bool click(int id) {
    for (const Hit& h : hits)
      if (h.id == id) return press(h.r.cx(), h.r.cy()), true;
    return false;
  }
  /** Where these words were drawn last. */
  Rect at(const std::wstring& words, bool there) const {
    for (const auto& [text, r] : canvas.said())
      if (text == words && (r.x > W / 2) == there) return r;
    return {-10, -10, 0, 0};
  }
  /** A row pressed. */
  void row(const std::wstring& name, bool there, Mods m = {}, int clicks = 1) {
    draw();
    const Rect r = at(name, there);
    check(r.x >= 0, "the row is there: " + narrow(name));
    press(r.x + 8, r.cy(), m, clicks);
  }
};

/** What was asked for since the last time, without the numbers. */
std::string took() {
  std::string all;
  for (const Json& r : asked) {
    Json one = Json::object();
    for (const auto& k : r.fields())
      if (k.first != "ask" && k.first != "hidden") one.set(k.first, k.second);
    all += (all.empty() ? "" : " ") + one.dump();
  }
  asked.clear();
  return all;
}

void run() {
  long number = -1; // (the last request's)
  auto last = [&]() {
    for (const Json& r : asked)
      if (r.has("ask")) number = long(r["ask"].num());
  };
  TestFiles w;
  auto tell = [&](const std::string& json) { w.event(Json::parse(json).set("type", "files")); };
  auto answered = [&](long ask, const std::string& rows, const std::string& rest = "") {
    tell("{\"what\":\"answer\",\"ask\":" + std::to_string(ask) + ",\"rows\":" + rows + ",\"end\":true" + rest + "}");
  };
  auto asks = [&]() { return last(), took(); };
  auto names = [&](bool there) {
    std::string all;
    for (const size_t i : w.chosen(there)) all += (all.empty() ? "" : " ") + w.panel.side(there).rows[i].name;
    return all;
  };
  const std::string home = R"(C:\Users\anna\Downloads)", listHome = R"({"do":"list","here":"C:\\Users\\anna\\Downloads"})";

  /* ---- the two folders */

  check(w.title == L"Fájlok – Irodai gép" && reads(w, L"Irodai gép") && reads(w, L"Ez a gép: Anna gépe"), "both computers are named, and the window too");
  check(asks() == listHome + R"( {"do":"state"})", "this computer's folder is asked for, and what the other one allows");
  check(reads(w, L"Most nincs kapcsolat ezzel a géppel.") && reads(w, L"Még nem másoltál semmit") && reads(w, L"Betöltés…"), "nothing there yet: said");
  look(w, "win-fajlok-0-ures");
  answered(1, R"([["Nyaralás","d","0",1798664700000,false],["számla.pdf","f","182000",1798699980000,false],["előadás.pptx","f","48000000",1798600000000,false],[".rejtett","f","12",1798600000000,true],["régi hivatkozás","l","0",1798600000000,false],["telepítő.exe","x","734003200",1798500000000,false]])",
           R"(,"path":"C:\\Users\\anna\\Downloads","free":"11800000000")");
  check(reads(w, L"48 MB") && reads(w, L"Szabad hely: 11,8 GB") && reads(w, L"6 elem") && w.panel.side(false).rows[0].name == "Nyaralás", "a folder's list: folders first, sizes, the room that is left");
  tell(R"({"what":"there","host":"pc","files":true,"os":"mac","name":"IRODAI-MAC","places":[{"id":"d","name":"Letöltések","path":"/Users/anna/Letöltések","read":true,"write":true,"free":"512000000000"},{"id":"k","name":"Közös képek","path":"/Volumes/Képek","read":true,"write":false,"free":"64000000000"}]})");
  check(reads(w, L"oda és vissza") && reads(w, L"csak onnan ide") && reads(w, L"IRODAI-MAC") && w.title == L"Fájlok – IRODAI-MAC", "the folders its owner allows, and which way");
  took();
  w.row(L"számla.pdf", false);
  w.row(L"telepítő.exe", false, {true, false, false});
  check(names(false) == "számla.pdf telepítő.exe" && reads(w, L"6 elem · 2 kijelölve (734 MB)"), "pressed, and pressed with Ctrl: both are chosen");
  check(!press(w, L"Másolás a másik gépre") && took().empty() && reads(w, L"Nyiss meg egy mappát a másik gépen."), "no folder is open there: nothing can be copied yet, and it says why");
  look(w, "win-fajlok-1-mappak");
  w.row(L"Letöltések", true);
  check(names(true) == "Letöltések" && took().empty(), "one press only chooses");
  w.key(VkReturn, {});
  check(asks() == R"({"do":"list","host":"pc","place":"d","way":[]})", "Enter opens a folder");
  answered(number, R"([["Munka","d","0",1798664700000,false],["jelentés.docx","f","20480",1798699980000,false],["zene.flac","f","31000000",1798699980000,false]])", R"(,"path":"/Users/anna/Letöltések","free":"511000000000")");
  check(names(true).empty() && reads(w, L"Ide: IRODAI-MAC: Letöltések") && reads(w, L"Ide: Ez a gép: C:\\Users\\anna\\Downloads"), "… and by the buttons it can be read from where to where");
  look(w, "win-fajlok-2-ket-oldal");
  check(press(w, L"Másolás a másik gépre") && took() == R"({"do":"put","from":["C:\\Users\\anna\\Downloads\\számla.pdf","C:\\Users\\anna\\Downloads\\telepítő.exe"],"host":"pc","place":"d","way":[]})", "the chosen files are asked for with that folder");
  check(!press(w, L"Másolás erre a gépre") && took().empty(), "nothing chosen there: that button does nothing");

  /* ---- choosing */

  w.row(L"Méret", false);
  check(names(false) == "telepítő.exe számla.pdf" && w.panel.side(false).rows[1].name == "telepítő.exe", "ordered by size, the largest first: the same files stay chosen");
  w.row(L"Név", false);
  w.row(L"előadás.pptx", false);
  check(names(false) == "előadás.pptx", "a press chooses one only");
  w.key(VkEnd, {false, true, false});
  check(names(false) == "előadás.pptx régi hivatkozás számla.pdf telepítő.exe", "Shift+End: all to the last one");
  w.key(VkUp, {false, true, false});
  check(names(false) == "előadás.pptx régi hivatkozás számla.pdf", "… and one back");
  w.key(VkHome, {});
  check(names(false) == "Nyaralás", "Home: the first one only");
  w.typed(L'S');
  w.typed(L'z');
  check(names(false) == "számla.pdf", "letters lead to the next name that begins so");
  w.clock += 2000;
  w.typed(L'E');
  check(names(false) == "előadás.pptx", "… a pause begins a new word; accents and capitals do not matter");
  w.key('A', {true, false, false});
  check(w.chosen(false).size() == 6, "Ctrl+A: everything");
  w.row(L"számla.pdf", false);
  check(names(false) == "számla.pdf", "a press on one of the chosen ones leaves that alone");
  w.key(VkDown, {true, false, false});
  w.key(VkSpace, {true, false, false});
  check(names(false) == "számla.pdf telepítő.exe", "Ctrl+Down, Ctrl+Space: another one, without the mouse");
  w.draw();
  w.press(200, w.at(L"telepítő.exe", false).bottom() + 60);
  check(names(false).empty(), "a press beside the rows: none");

  // a file is never started from here
  took();
  w.row(L"telepítő.exe", false, {}, 2);
  w.key(VkReturn, {});
  check(took().empty() && names(false) == "telepítő.exe", "a program pressed twice, or Enter on it: nothing is opened or started");
  w.row(L"Nyaralás", false, {}, 2);
  check(asks() == R"({"do":"list","here":"C:\\Users\\anna\\Downloads\\Nyaralás"})", "a folder pressed twice is opened");
  check(names(false).empty() && !press(w, L"Másolás a másik gépre"), "… and until its list comes nothing of the old one can be chosen or copied");
  answered(number, R"([["2026","d","0",1798664700000,false]])", R"(,"path":"C:\\Users\\anna\\Downloads\\Nyaralás","free":"11800000000")");
  check(w.kept == home + "\\Nyaralás", "the folder that is open is remembered for the next time");
  w.key(VkBack, {});
  check(asks() == listHome, "Backspace: the folder above");
  answered(number, R"([["Nyaralás","d","0",1798664700000,false],["számla.pdf","f","182000",1798699980000,false],["hiv","l","0",0,false]])", R"(,"path":"C:\\Users\\anna\\Downloads","free":"11800000000")");
  check(names(false) == "Nyaralás", "… where the one that was left is chosen");
  check(press(w, L"anna") && asks() == R"({"do":"list","here":"C:\\Users\\anna"})", "a part of the way leads back there");
  answered(number, R"([["Downloads","d","0",1798664700000,false]])", R"(,"path":"C:\\Users\\anna","free":"11800000000")");
  w.key(VkReturn, {});
  asks();
  answered(number, R"([["Nyaralás","d","0",1798664700000,false],["számla.pdf","f","182000",1798699980000,false],["hiv","l","0",0,false]])", R"(,"path":"C:\\Users\\anna\\Downloads","free":"11800000000")");

  /* ---- copy and paste */

  w.row(L"számla.pdf", false);
  w.key('C', {true, false, false});
  check(w.copies == 1 && w.clipboard == std::vector<std::string>{home + "\\számla.pdf"} && reads(w, L"1 elem kijelölve."), "copied here: Windows' file manager could paste it, too");
  w.key(VkTab, {});
  w.key('V', {true, false, false});
  check(took() == R"({"do":"put","from":["C:\\Users\\anna\\Downloads\\számla.pdf"],"host":"pc","place":"d","way":[]})", "… Tab to the other list, pasted there: a transfer");
  w.row(L"Munka", true);
  w.row(L"jelentés.docx", true, {false, true, false});
  w.key('C', {true, false, false});
  check(w.copies == 2 && w.clipboard.empty(), "the other computer's files are not on the clipboard: no name, no path, no content");
  w.key(VkTab, {false, true, false});
  w.key('V', {true, false, false});
  check(took() == R"({"do":"get","host":"pc","names":["Munka","jelentés.docx"],"place":"d","to":"C:\\Users\\anna\\Downloads","way":[]})", "… pasted here: a transfer to this computer");
  w.key(VkTab, {});
  w.key('V', {true, false, false});
  check(took().empty() && reads(w, L"Nincs másolt fájl. Jelölj ki egyet ennek a gépnek az oldalán"), "… not onto the computer it is on");
  look(w, "win-fajlok-3-uzenet");
  w.clock += 11000;
  w.tick();
  check(!reads(w, L"Nincs másolt fájl.") && !w.waits(), "… said for a while");
  w.ours = false, w.clipboard = {"D:\\kép 1.png"};
  w.key(VkTab, {false, true, false});
  w.key('V', {true, false, false});
  check(took().empty() && reads(w, L"Nincs másolt fájl a másik gépről."), "copied elsewhere since: that is the last one now, the old one is not pasted late");
  w.key(VkTab, {});
  w.key('V', {true, false, false});
  check(took() == R"({"do":"put","from":["D:\\kép 1.png"],"host":"pc","place":"d","way":[]})", "… and it goes to the other computer");
  w.clipboard.clear();
  w.key('V', {true, false, false});
  check(took().empty(), "a text on the clipboard is no file");

  /* ---- the menus */

  w.draw();
  w.picks = L"Megjelenítés a Fájlkezelőben";
  Rect r = w.at(L"számla.pdf", false);
  w.rightClick(r.x + 5, r.cy());
  check(w.opened.size() == 7 && w.shown == std::vector<std::string>{home + "\\számla.pdf"}, "right click on a file: what can be done with it, here with where it is");
  w.draw();
  r = w.at(L"zene.flac", true);
  w.picks = L"Másolás erre a gépre";
  w.rightClick(r.x + 5, r.cy());
  check(names(true) == "zene.flac" && took() == R"({"do":"get","host":"pc","names":["zene.flac"],"place":"d","to":"C:\\Users\\anna\\Downloads","way":[]})", "… on one of the other's: it is chosen, and copied here");
  w.rightClick(r.x + 5, r.bottom() + 40);
  check(w.opened.size() == 3 && names(true).empty(), "… beside the rows: only what can be done in the folder");
  w.picks = L"Asztal";
  check(pressIcon(w, L"Más mappák, további lehetőségek") && w.opened.size() == 7 && w.opened[0].checked && asks() == R"({"do":"list","here":"C:\\Users\\anna\\Desktop"})", "the usual folders, one press away");
  answered(number, "[]", R"(,"path":"C:\\Users\\anna\\Desktop","free":"11800000000")");
  check(reads(w, L"Üres mappa."), "an empty folder is told");
  w.picks = L"Meghajtók";
  pressIcon(w, L"Más mappák, további lehetőségek");
  check(asks() == R"({"do":"list","here":""})", "the drives");
  answered(number, R"([["Windows","v","11800000000",0,false,"C:\\"],["Adatok","v","",0,false,"D:\\"]])", R"(,"path":"")");
  look(w, "win-fajlok-4-meghajtok");
  check(reads(w, L"11,8 GB szabad") && !reads(w, L"0 bájt szabad") && !reads(w, L"Szabad hely: 0 bájt"), "… with their room – and none made up for the one that cannot say it");
  w.picks = L"Másik mappa…";
  w.folder = home;
  pressIcon(w, L"Más mappák, további lehetőségek");
  check(asks() == listHome, "any other folder of this computer");
  answered(number, R"([["Nyaralás","d","0",1798664700000,false],["számla.pdf","f","182000",1798699980000,false],["hiv","l","0",0,false]])", R"(,"path":"C:\\Users\\anna\\Downloads","free":"11800000000")");

  /* ---- dragging */

  bool there = false, here = false;
  auto dragFrom = [&](const std::wstring& name, bool side) {
    w.draw();
    const Rect at = w.at(name, side);
    w.moved(at.x + 8, at.cy());
    w.down(at.x + 8, at.cy(), {}, 1);
    w.moved(at.x + 11, at.cy());
    const int before = w.drags;
    w.moved(at.x + 20, at.cy() + 4);
    return w.drags > before;
  };
  w.dragging = [&] { there = w.takes(700, 200, false), here = w.takes(200, 200, false); };
  check(!dragFrom(L"hiv", false), "a link cannot be dragged: it is not copied");
  check(dragFrom(L"számla.pdf", false) && w.draggedOut == std::vector<std::string>{home + "\\számla.pdf"} && there && !here && took().empty(), "dragged out of this computer's list: the file itself; the other side takes it, its own does not; let go nowhere: nothing");
  w.dragging = [&] {
    w.takes(700, 200, false);
    look(w, "win-fajlok-5-huzas");
    w.dropped(700, 200, {});
  };
  dragFrom(L"számla.pdf", false);
  check(took() == R"({"do":"put","from":["C:\\Users\\anna\\Downloads\\számla.pdf"],"host":"pc","place":"d","way":[]})", "… let go there: copied, never moved");
  w.dragging = [&] { w.dropped(200, 200, {}); };
  check(dragFrom(L"zene.flac", true) && w.draggedOut.empty() && took() == R"({"do":"get","host":"pc","names":["zene.flac"],"place":"d","to":"C:\\Users\\anna\\Downloads","way":[]})", "the other way: only a mark for this window is dragged");
  w.dragging = nullptr;
  check(!w.takes(200, 200, true) && w.takes(700, 200, true), "from Windows' file manager: not onto this computer's own list, but onto the other's");
  w.dropped(700, 200, {"E:\\film.mkv", "E:\\Képek"});
  check(took() == R"({"do":"put","from":["E:\\film.mkv","E:\\Képek"],"host":"pc","place":"d","way":[]})", "… sent there");

  /* ---- a new folder, a search, hidden files */

  check(pressIcon(w, L"Új mappa… (Ctrl+Shift+N)") && w.asking() && reads(w, L"Itt: Ez a gép: C:\\Users\\anna\\Downloads"), "a new folder: asked for its name, and said where");
  look(w, "win-fajlok-6-uj-mappa");
  check(w.boxShown(ID_FILE_NAME) && !w.boxShown(ID_FIND_HERE) && w.focus == ID_FILE_NAME, "… only its box is there, and has the keys");
  w.boxes[ID_FILE_NAME] = L"  ";
  w.boxKey(ID_FILE_NAME, VkReturn, {});
  check(w.asking() && took().empty(), "… a name of nothing is none");
  w.boxes[ID_FILE_NAME] = L" Új képek ";
  w.boxKey(ID_FILE_NAME, VkReturn, {});
  check(!w.asking() && asks() == R"({"do":"folder","here":"C:\\Users\\anna\\Downloads","name":"Új képek"})", "… made there");
  answered(number, "[]", R"(,"name":"Új képek")");
  asks();
  answered(number, R"([["Nyaralás","d","0",1798664700000,false],["Új képek","d","0",1798699980000,false],["számla.pdf","f","182000",1798699980000,false]])", R"(,"path":"C:\\Users\\anna\\Downloads","free":"11800000000")");
  w.row(L"számla.pdf", false);
  w.key('H', {true, false, false});
  check(asked.size() == 1 && asked[0]["hidden"].b(false), "hidden files with Ctrl+H");
  asks();
  answered(number, R"([["Nyaralás","d","0",1798664700000,false],["Új képek","d","0",1798699980000,false],["számla.pdf","f","182000",1798699980000,false]])", R"(,"path":"C:\\Users\\anna\\Downloads","free":"11800000000")");
  w.key('F', {true, false, false});
  check(w.focus == ID_FIND_HERE, "Ctrl+F: the search box of that list");
  w.boxes[ID_FIND_HERE] = L"nyar";
  w.boxChanged(ID_FIND_HERE);
  w.tick();
  check(took().empty() && w.waits(), "… typed: not looked for with every letter");
  w.clock += 400;
  w.tick();
  check(asks() == R"({"do":"find","here":"C:\\Users\\anna\\Downloads","text":"nyar"})", "… but once they stop coming");
  answered(number, R"([["nyár.jpg","f","3100000",1798699980000,false,["Nyaralás","2026"]]])");
  check(reads(w, L"Nyaralás / 2026"), "… what it finds is told with the folder it is in");
  w.row(L"nyár.jpg", false);
  look(w, "win-fajlok-7-kereses");
  check(press(w, L"Másolás a másik gépre") && took() == R"({"do":"put","from":["C:\\Users\\anna\\Downloads\\Nyaralás\\2026\\nyár.jpg"],"host":"pc","place":"d","way":[]})", "… and copied from there");
  w.key(VkEscape, {});
  check(asks() == listHome && w.boxes[ID_FIND_HERE].empty(), "Esc: the folder again");
  answered(number, R"([["Nyaralás","d","0",1798664700000,false],["Új képek","d","0",1798699980000,false],["számla.pdf","f","182000",1798699980000,false]])", R"(,"path":"C:\\Users\\anna\\Downloads","free":"11800000000")");

  /* ---- what is on its way */

  const std::string four = R"({"what":"transfers","list":[
      {"id":"egy","put":true,"name":"Nyaralás","more":1,"host":"pc","hostName":"IRODAI-MAC","placeName":"Letöltések","here":"","way":["Munka"],"state":"moving","why":"","files":412,"done":127,"bytes":"3400000000","safe":"1200000000","rate":48000000,"leftMs":46000},
      {"id":"ketto","put":false,"name":"zene.flac","more":0,"host":"pc","hostName":"IRODAI-MAC","placeName":"Letöltések","here":"C:\\Users\\anna\\Downloads","way":[],"state":"waiting","why":"offline","files":1,"done":0,"bytes":"31000000","safe":"0"},
      {"id":"harom","put":false,"name":"jelentés.docx","more":0,"host":"pc","hostName":"IRODAI-MAC","placeName":"Letöltések","here":"C:\\Users\\anna\\Downloads","way":[],"state":"done","why":"","files":1,"done":1,"bytes":"20480","safe":"20480","ended":1798699980000},
      {"id":"negy","put":true,"name":"Fotók","more":0,"host":"pc","hostName":"IRODAI-MAC","placeName":"Letöltések","here":"","way":[],"state":"failed","why":"some","files":20,"done":18,"bad":2,"left":1,"bytes":"90000000","safe":"80000000","ended":1798664700000}]})";
  tell(four);
  w.H = 960; // (all four can be seen)
  w.draw();
  w.moved(400, 960 - 216);
  check(w.cursor() == FilesScreen::Cursor::Split, "the line over the transfers can be taken hold of");
  w.down(400, 960 - 216, {}, 1);
  w.moved(400, 960 - 470);
  w.up(400, 960 - 470);
  check(reads(w, L"2 átvitel, 34%") && reads(w, L"Nyaralás és még 1 elem") && reads(w, L"Ez a gép → IRODAI-MAC: Letöltések / Munka") && reads(w, L"1,2 GB / 3,4 GB a lemezen · 127 / 412 fájl · 48 MB/s"),
        "a transfer: from where to where, how much is safely there, how fast, how long");
  check(reads(w, L"Vár: Nincs kapcsolat a másik géppel.") && reads(w, L"Kész, ellenőrizve: 1 fájl") && reads(w, L"2 fájl nem jött át, 18 igen."), "… what it waits for; what was checked; what did not come");
  look(w, "win-fajlok-8-atvitelek");
  took();
  check(press(w, L"Szünet") && press(w, L"A hibásak újra") && press(w, L"Mappa megnyitása") && took() == R"({"do":"pause","id":"egy"} {"do":"retry","id":"negy"})" && w.openedFolder == home,
        "paused; only the failed ones again; the folder is opened, not the file");
  check(press(w, L"Megszakítás") && took().empty() && reads(w, L"Az eddig átvitt 1,2 GB félkész rész törlődik. Az eredeti fájlok megmaradnak."), "given up: it is said first what is lost with it");
  look(w, "win-fajlok-9-megszakitas");
  check(press(w, L"Mégse") && !w.asking() && took().empty(), "… Mégse: it goes on");
  press(w, L"Megszakítás");
  w.key(VkEscape, {});
  check(!w.asking() && took().empty(), "… and with Esc");
  press(w, L"Megszakítás");
  check(press(w, L"Megszakítás") && took() == R"({"do":"cancel","id":"egy"})", "… Megszakítás: given up");
  check(press(w, L"Megszakítás", 1) && took() == R"({"do":"cancel","id":"ketto"})" && !w.asking(), "nothing of it is there yet: given up at once");
  check(press(w, L"Részletek…"), "what did not come can be asked");
  took();
  tell(R"({"what":"details","id":"negy","bad":[["Fotók/1.jpg","busy"],["Fotók/2.jpg","changed"]],"left":[["Fotók/link","link"]],"leftMore":0})");
  check(reads(w, L"Ami nem jött át: Fotók") && reads(w, L"Egy másik program használja."), "which ones did not come, and why");
  look(w, "win-fajlok-10-reszletek");
  check(press(w, L"Rendben") && !w.asking(), "… read");
  w.key(VkTab, {});
  w.key(VkTab, {});
  w.picks = L"Szünet";
  w.key(VkReturn, {});
  check(took() == R"({"do":"pause","id":"egy"})", "the transfers with the keys: Tab, Enter, what to do");
  check(press(w, L"Befejezettek eltávolítása") && took() == R"({"do":"forget","id":"harom"} {"do":"forget","id":"negy"})", "what is over leaves the list");
  w.H = FilesScreen::kFirstH;

  /* ---- names that are taken there */

  const std::string asking = R"({"what":"transfers","list":[{"id":"egy","put":true,"name":"Nyaralás","more":0,"host":"pc","hostName":"IRODAI-MAC","placeName":"Letöltések","here":"","way":[],"state":"asking","files":4,"bytes":"400","safe":"0"}]})";
  const std::string question = R"({"what":"ask","host":"pc","id":"egy","put":true,"name":"Nyaralás","more":0,"need":"400","free":"5000000","short":false,"count":3,"list":[[1,"Nyaralás/a.jpg","3200000",1798699980000,"3100000",1798664700000,"same"],[2,"Nyaralás/b.jpg","100",1798699980000,"100",0,"same"],[3,"Nyaralás/c.jpg","100",0,"100",0,"same"]]})";
  tell(asking);
  w.active = false;
  tell(question);
  check(w.flashes == 1 && reads(w, L"„a.jpg” már van a másik gépen") && reads(w, L"Jön: 3,2 MB, 2026. 12. 31.") && reads(w, L"Ott van: 3,1 MB"), "a name that is taken there: asked, with both files' size and time; nobody looks: the taskbar says so");
  w.active = true;
  look(w, "win-fajlok-11-kerdes");
  check(press(w, L"Átnevezés") && w.focus == ID_FILE_NAME && w.boxes[ID_FILE_NAME] == L"a.jpg", "… renamed: the name can be typed");
  look(w, "win-fajlok-12-atnevezes");
  w.boxes[ID_FILE_NAME] = L"a/b.jpg";
  w.boxKey(ID_FILE_NAME, VkReturn, {});
  check(w.asking() && reads(w, L"„a.jpg” már van") && reads(w, L"Ilyen név nem adható") && took().empty(), "… a name that cannot be: said, and asked again");
  look(w, "win-fajlok-13-rossz-nev");
  press(w, L"Átnevezés");
  w.boxes[ID_FILE_NAME] = L"nyár.jpg";
  w.boxKey(ID_FILE_NAME, VkReturn, {});
  check(w.asking() && reads(w, L"„b.jpg” már van") && took().empty(), "… then the next one");
  check(press(w, L"Felülírás") && press(w, widen(w.panel.question()->forRest())), "… and all the others the same way");
  w.key(VkReturn, {});
  check(!w.asking() && took() == R"({"do":"choose","id":"egy","one":[[1,"both","nyár.jpg"],[2,"replace"]],"rest":"replace"})", "… told at once");
  tell(question);
  w.key(VkDown, {});
  w.key(VkDown, {});
  w.key(VkSpace, {});
  check(w.asking() && took().empty(), "with the keys, too: the next way, and for the others");
  check(press(w, L"Később") && !w.asking() && took().empty(), "Később: it waits");
  tell(asking);
  check(!w.asking(), "… and does not come up again by itself");
  check(press(w, L"Választás…") && w.asking(), "… only when its button is pressed");
  tell(R"({"what":"transfers","list":[{"id":"egy","put":true,"name":"Nyaralás","host":"pc","state":"cancelled","files":4,"bytes":"400","safe":"0"}]})");
  check(!w.asking() && took() == R"({"do":"list","host":"pc","place":"d","way":[]})", "answered in another window meanwhile: this one's question goes, and the folder there is looked at again");
  tell(asking);
  tell(R"({"what":"ask","host":"pc","id":"egy","put":false,"name":"Nyaralás","more":0,"need":"50000000000","free":"11800000000","short":true,"count":0,"list":[]})");
  check(reads(w, L"Nincs elég szabad hely") && reads(w, L"50 GB kellene, és 11,8 GB a szabad") && reads(w, L"Újra megnézem"), "no room: how much it needs, before anything is written");
  look(w, "win-fajlok-14-nincs-hely");
  check(press(w, L"Az átvitel megszakítása") && took() == R"({"do":"cancel","id":"egy"})" && !w.asking(), "… given up");

  /* ---- many, and long ones */

  w.row(L"számla.pdf", false);
  w.key(VkF5, {});
  asks();
  std::string many = "[";
  for (int i = 0; i < 400; i++) many += std::string(i ? "," : "") + "[\"Irat " + std::to_string(1000 + i) + " – beolvasva a nagyon hosszú nevű irattárból (végleges).pdf\",\"f\",\"" + std::to_string(1000000 + i) + "\",1798699980000,false]";
  answered(number, many + "]", R"(,"path":"C:\\Users\\anna\\Downloads\\Munka\\2026\\Szerződések és mellékletek\\Beszkennelt iratok, negyedik negyedév","free":"11800000000")");
  look(w, "win-fajlok-15-sok");
  w.key(VkEnd, {});
  check(reads(w, L"400 elem · 1 kijelölve (1 MB)") && reads(w, L"Irat 1399"), "End: the last of four hundred is chosen, and scrolled to");
  bool seen = false;
  for (const auto& [text, at] : w.canvas.said()) seen = seen || (text.find(L"Irat 1399") == 0 && text.find(L"…") != std::wstring::npos && text.find(L".pdf") == text.size() - 4);
  check(seen, "… its name short in the middle: the beginning and what kind it is stay");
  w.wheel(200, 250, 200);
  w.draw();
  check(!reads(w, L"Irat 1399") && reads(w, L"Irat 1000"), "the wheel: back to the first");
  w.key(VkPageDown, {});
  w.key(VkPageDown, {});
  check(w.chosen(false).size() == 1 && w.chosen(false)[0] > 380, "Page Down goes on from where the keys are");
  const Rect list{14, 118, 479, 0};
  w.wheel(200, 250, 200);
  w.draw();
  w.moved(list.right() - 6, 160);
  w.down(list.right() - 6, 160, {}, 1);
  w.moved(list.right() - 6, 900);
  w.up(list.right() - 6, 900);
  check(reads(w, L"Irat 1399"), "the scroll bar's thumb pulled down: the end");
  w.moved(200, 200);
  w.draw();
  w.clock += 700;
  w.draw();
  check(w.tips.count(w.resting) && w.tips[w.resting].find(L"(végleges).pdf") != std::wstring::npos, "the mouse rests on a name that is cut: the whole of it");
  look(w, "win-fajlok-16-vege");

  /* ---- the rights are taken back; small windows */

  tell(R"({"what":"there","host":"pc","files":false,"why":"off","places":[]})");
  check(reads(w, L"Ezen a gépen nincs engedélyezve a fájlátvitel.") && !press(w, L"Másolás a másik gépre") && w.panel.side(true).rows.empty() && !w.boxShown(ID_FIND_THERE), "its owner switches it off: said, its files are gone from here");
  look(w, "win-fajlok-17-kikapcsolva");
  tell(R"({"what":"there","host":"pc","files":true,"places":[{"id":"d","name":"Letöltések","read":true,"write":true}]})");
  w.W = FilesScreen::kLeastW, w.H = FilesScreen::kLeastH;
  tell(four);
  look(w, "win-fajlok-18-kicsi-ablak");
  tell(asking);
  tell(question);
  look(w, "win-fajlok-19-kicsi-kerdes");
  tell(R"({"what":"transfers","list":[]})");
  std::string bad = "[";
  for (int i = 0; i < 60; i++) bad += std::string(i ? "," : "") + "[\"Fotók/egy elég hosszú nevű mappa/kép " + std::to_string(i) + ".jpg\",\"busy\"]";
  tell(four);
  press(w, L"Részletek…");
  if (!w.asking()) w.event(Json::parse("{\"type\":\"files\",\"what\":\"details\",\"id\":\"negy\",\"bad\":" + bad + "],\"left\":[],\"leftMore\":0}"));
  look(w, "win-fajlok-20-hosszu-lista");
  w.key(VkPageDown, {});
  check(!reads(w, L"kép 0.jpg"), "a long list of them can be scrolled");
}

}  // namespace
}  // namespace ss::ui

int main(int argc, char** argv) {
  if (argc > 1) {
    ss::ui::pictures = argv[1];
    std::filesystem::create_directories(argv[1]);
  }
  ss::ui::run();
  printf("%s\n", ss::ui::failures ? "FAILED" : "all passed");
  return ss::ui::failures ? 1 : 0;
}
