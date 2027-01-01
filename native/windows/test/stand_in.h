// The Windows app's screens with nothing of Windows around them: what the app does for them (its text boxes, menus, registry,
// the service, the capture) stands in here, and tells what it was asked. A local simulation, on a Mac.
#pragma once

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "shell.h"
#include "text.h"

namespace ss::ui {

struct TestShell : Shell {
  std::map<int, std::wstring> typed; // what is in the text boxes
  std::map<std::wstring, int> numbers;
  std::map<std::wstring, std::wstring> texts, secrets;
  std::map<Keep, std::vector<std::pair<std::string, std::string>>> lists;
  std::vector<Json> sent;       // to the account
  std::vector<std::string> did; // … and what else the app was asked to do
  std::vector<MenuItem> opened; // the last menu, and where
  int openedUnder = ID_NONE;
  std::wstring picks;           // the entry chosen in the next one, by its words (none: closed without)
  std::string clipboard;
  std::wstring title;
  int flashes = 0;
  AgentNow now;
  std::vector<places::Place> picked; // … the folders chosen in the next picker
  std::vector<std::string> tried;    // … and the ones looked into last
  double clock = 1000;

  /* ---- the app's part */

  std::wstring boxText(int id) override { return typed[id]; }
  bool boxSecret(int id) override {
    if (id >= ID_MODAL_EDIT && id <= ID_MODAL_EDIT3) return size_t(id - ID_MODAL_EDIT) < modal.boxes.size() && modal.boxes[size_t(id - ID_MODAL_EDIT)].kind == Typed::Secret;
    return id == ID_ACC_PASS || id == ID_ACC_AGAIN;
  }
  void setBox(int id, const std::wstring& text) override { typed[id] = text; }
  void cueBox(int id, const std::wstring& cue) override { cues[id] = cue; }
  void askBox(int id, const Box& box) override { typed[id] = box.text; }
  void focusBox(int id) override { focus = id; }
  void placeBoxes() override {}
  void relayout() override { contentHeight = screen == Screen::Viewing ? 0 : heightOf(screen); }
  void animate() override {}
  void show(Screen s) override {
    prev = screen;
    screen = s;
    relayout();
  }
  void setTitle(const std::wstring& what) override { title = what; }
  void flash() override { flashes++; }
  int menu(const std::vector<MenuItem>& items, int under) override {
    opened = items;
    openedUnder = under;
    const std::wstring words = std::move(picks);
    picks.clear();
    return words.empty() ? 0 : chosenIn(items, words);
  }
  int number(const wchar_t* name, int otherwise) override { return numbers.count(name) ? numbers[name] : otherwise; }
  void keepNumber(const wchar_t* name, int value) override { numbers[name] = value; }
  std::wstring words(const wchar_t* name) override { return texts.count(name) ? texts[name] : L""; }
  void keepWords(const wchar_t* name, const std::wstring& value) override { texts[name] = value; }
  std::wstring secret(const wchar_t* name) override { return secrets.count(name) ? secrets[name] : L""; }
  void keepSecret(const wchar_t* name, const std::wstring& value) override {
    if (value.empty()) secrets.erase(name);
    else secrets[name] = value;
  }
  std::vector<std::pair<std::string, std::string>> listed(Keep what) override { return lists[what]; }
  void put(Keep what, const std::string& key, const std::string& name) override {
    drop(what, key);
    lists[what].push_back({key, name});
  }
  void drop(Keep what, const std::string& key) override {
    auto& l = lists[what];
    l.erase(std::remove_if(l.begin(), l.end(), [&](const auto& p) { return p.first == key; }), l.end());
  }
  void sendAccount(const Json& m) override { sent.push_back(m); }
  void dropAccount() override { did.push_back("account dropped"); }
  std::string deviceName() override { return "ANNA-PC"; }
  void startSharing(const std::string& code, const std::string&) override {
    did.push_back("share " + std::to_string(kind) + (code.empty() ? "" : " " + code));
    show(Screen::Hosting);
  }
  void watch(const std::string& room, bool control, bool full) override {
    did.push_back("watch " + room + (control ? " control" : "") + (full ? " full" : ""));
    screen = Screen::Viewing;
  }
  void openStart(const std::string& computer) override { did.push_back("start " + (computer.empty() ? "here" : computer)); }
  void stopToHome() override {
    forgetSaved();
    endSession();
    setTitle(L"");
    show(Screen::Home);
  }
  void endSession() override {
    did.push_back("ended");
    dropRequests();
    viewers = Json::array();
    invites = Json::array();
    keptRoom = inviteOnly = guest = false;
    controlId.clear();
    controlBy.clear();
    pairingUntil = 0;
    engine.reset();
  }
  void rememberRoom(const std::string& code, bool host, const std::string&) override { did.push_back("remember " + code + (host ? " host" : "")); }
  void forgetSaved() override { did.push_back("forget"); }
  AgentNow agentNow() override { return now; }
  void setupAgent(bool install) override { did.push_back(install ? "service set up" : "service removed"); }
  void startAgent() override { did.push_back("agent started"); }
  void stopAgent() override { did.push_back("agent stopped"); }
  void agentTold() override { did.push_back("agent told"); }
  std::vector<places::Place> usualPlaces() override {
    return {{"C:\\Users\\Anna\\Downloads", "Letöltések"}, {"C:\\Users\\Anna\\Desktop", "Asztal"}, {"C:\\Users\\Anna\\Documents", "Dokumentumok"}};
  }
  std::string homeFolder() override { return "C:\\Users\\Anna"; }
  std::vector<places::Place> pickPlaces() override {
    did.push_back("folders picked");
    return std::exchange(picked, {});
  }
  void tryPlaces(const std::vector<std::string>& paths) override { tried = paths; }
  void copy(const std::string& text) override { clipboard = text; }
  void openSite() override { did.push_back("site"); }
  void refreshDevices() override {}

  /* ---- the test's */

  static int chosenIn(const std::vector<MenuItem>& items, const std::wstring& words) {
    for (const MenuItem& m : items) {
      if (m.text == words && m.id && m.enabled) return m.id;
      if (const int in = chosenIn(m.sub, words)) return in;
    }
    return 0;
  }
  bool has(const std::string& what) const { return std::find(did.begin(), did.end(), what) != did.end(); }
  /** What was asked of the account last (and it is taken off the list). */
  Json asked() {
    if (sent.empty()) return Json();
    Json m = sent.back();
    sent.pop_back();
    return m;
  }
  /** The server's answer to it. */
  void answer(const char* type, const std::string& to, const char* more = "{}") {
    Json e = Json::object().set("type", type).set("to", to);
    const Json m = Json::parse(more);
    for (const auto& [k, v] : m.fields()) e.set(k, v);
    accountEvent(e);
  }

  /** The window as it is once nothing moves: as tall as its content (or `height`), `scale` pixels to a unit. */
  void draw(float scale = 1, float wider = 1, float height = 0) {
    const float W = widthOf(screen);
    canvas.begin(W, 10, 1, wider); // (what is measured is these letters)
    canvas.end();
    contentHeight = heightOf(screen);
    const float H = height > 0 ? height : windowHeight();
    for (int i = 0; i < 70; i++) { // (the springs come to rest, unseen and small)
      clock += 40;
      anim.frame(clock);
      if (i < 69) {
        measuring = false;
        frame(W, H, 0.1f, wider);
        if (!anim.active()) break;
      }
    }
    clock += 40;
    anim.frame(clock);
    frame(W, H, scale, wider);
  }
  float drawn = 0; // how tall that was

 private:
  void frame(float W, float H, float scale, float wider) {
    clearPlaces();
    fieldRects.clear();
    canvas.begin(W, H, scale, wider);
    canvas.verticalGradient({0, 0, W, H}, cWin1, cWin2);
    scroll = scrollTarget = std::clamp(scrollTarget, 0.0f, std::max(0.0f, contentHeight - H));
    canvas.pushTranslate(0, -scroll);
    drawn = screen == Screen::Hosting ? drawHosting(W) : drawHome(W);
    canvas.popTranslate();
    scrolled(scroll);
    drawModal(W, H);
    drawTip(W, H);
    canvas.end();
  }
};

}  // namespace ss::ui
