// The Windows app's own screens: the gate, the three tabs (Gépek, Szobák, Megosztás) with the profile beside them, the
// sharing window, and the questions over them – what they show, and what a click on them does. What only Windows can do (its
// text boxes, menus and registry, the capture, the service) is asked of the app around them: main.cpp's App puts it in. So
// the tests can put stand-ins there, and draw and press all of this on a Mac too (test/shell_test.mm).
//
// shell.cpp: the questions, the account and the clicks; shell_home.cpp: the gate and the panes; shell_sharing.cpp: the
// sharing window.
#pragma once

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "computers.h"
#include "control_panel.h"
#include "engine.h"
#include "file_places.h"
#include "json.h"
#include "local_hid.h"
#include "local_mouse.h"
#include "qr.h"
#include "widgets.h"

namespace ss::ui {

// the compact screens (home, sharing): their content's width, and the space around it
inline constexpr float kHomeW = 420, kHostW = 440, kSide = 30, kTopPad = 24, kBottomPad = 26;

enum class Screen { Home, Hosting, Viewing };
/** Home, signed in: one of the three tabs, or the profile beside them. */
enum Pane { kComputersPane, kRoomsPane, kSharePane, kProfilePane };
/** Megosztás: the choices, a game's two, and what was chosen, with its settings. */
enum class Share { Choices, Games, Screen, RemoteDesktop, RemoteGame, LocalGame };

// what can be clicked (and the text boxes)
enum Id {
  ID_CODE = 100, ID_CHAT, ID_NAME, ID_MODAL_EDIT, ID_MODAL_EDIT2, ID_MODAL_EDIT3, ID_ACC_USER, ID_ACC_PASS, ID_ACC_AGAIN, ID_ACC_CODE, ID_GUEST_LINK,
  B_SHARE = 200, B_JOIN, B_AUDIO, B_UPDATE, B_ABOUT, B_COPY, B_PAUSE, B_STOP, B_FULL, B_LEAVE, B_VOLUME, B_MUTE,
  B_CHECK, B_SITE, B_SERVER, B_MODAL_OK, B_MODAL_CANCEL, B_MONITOR, B_QUALITY, B_NEW, B_CHAT, B_CHAT_SEND, B_CHAT_CLOSE, B_PERMANENT, B_SPATIAL, B_LOSSLESS,
  B_PAIR, B_TAKE_CONTROL, B_CONTROL, B_SCREEN, B_INVITE, B_ACC_LOGIN, B_ACC_LOGOUT,
  B_LOCAL_HID, B_MOUSE_TEST, B_MOUSE_PRIORITY,
  B_TAB0, B_TAB1, B_TAB2, B_PROFILE,                      // the panes, in their order
  B_FOR_SCREEN, B_FOR_REMOTE, B_FOR_GAMES, B_FOR_REMOTE_GAME, B_FOR_LOCAL_GAME, B_SHARE_BACK, // what the sharing is for
  B_SECURITY, B_DEVICES, B_OWN_SETUP, B_ALWAYS_SETUP, B_TOTP, // the profile: Biztonság; and the ways there
  B_AGENT, B_AGENT_UNATTENDED, B_AGENT_UPDATE, B_OWN_DEVICES, B_AGENT_VIEW, B_AGENT_CONTROL, B_AGENT_FILES, B_PLACE_ADD, // … and always-on access
  B_GATE_NEW, B_GATE_HAVE, B_GATE_OTHER, B_GUEST,         // the gate: a new account, one made before, another than the one kept; a guest
  B_DISMISS, B_DELETE_ROOM,                               // sharing: everyone out; the permanent room given up
  B_PANEL, B_PANEL_CLOSE, B_PANEL_MAIN, B_PANEL_SECOND, B_PANEL_FILES, B_PANEL_LEAVE, B_QUIT, // the control panel
  B_FILES,                                                // … and the bar's own way to the files
  B_PANEL_START, B_OWN_START,                             // „Indítás és BIOS”: of the computer that is watched; of this one
  kRowIds = 10000, // (from here on: a list's buttons, by what they are about – Shell::rowId)
};
constexpr size_t kMostBoxes = 3; // (a question's: ID_MODAL_EDIT …)

/** What a button in a list is about: the computer, the room, the device or the folder itself, not the row it is in – the list may
 *  change between the press and the click. */
enum class RowDoes { Watch, Control, ComputerMenu, Enter, RoomMenu, Approve, RemoveDevice, Unpair, PlaceWay, PlaceOff };

/** What the sharing is for (the settings and the kept rooms know it by its place here). */
struct Kind {
  SessionType type;
  const wchar_t* name;  // (the window's title)
  const wchar_t* title; // set up …
  const wchar_t* who;   // … with who controls, in a sentence
  const wchar_t* badge; // while it goes on
};
inline const Kind kKinds[] = {
    {SessionType::ScreenShare, L"Képernyőmegosztás", L"Képernyőmegosztás", L"Te használod a gépet, a többiek nézik.", L"Képernyőmegosztás"},
    {SessionType::Cinema, L"Mozi", L"Képernyőmegosztás", L"Te használod a gépet, a többiek nézik.", L"Képernyőmegosztás"}, // (rooms made before 2.3)
    {SessionType::RemoteDesktop, L"Távoli asztal", L"Távoli asztal", L"Az engedélyezett eszközről használhatod ezt a gépet.", L"Távoli asztal"},
    {SessionType::EsportGaming, L"Távoli játék", L"Távoli játék", L"A távoli játékos irányít, kis késésű hanggal.", L"Távoli játék"},
    {SessionType::LocalGaming, L"Helyi játék", L"Helyi játék – csak nézés", L"Te játszol ezen a gépen. A nézők látják és hallják, de az egeret és a kontrollert nem vehetik át.",
     L"Helyi játék, csak nézés"},
};
enum : int { kScreenShare, kCinema, kRemoteDesktop, kRemoteGame, kLocalGame };

struct Quality {
  const wchar_t* name;  // in the pop-up
  const wchar_t* hint;  // under the settings
  int w, h, fps;
  bool lossless = false; // the lossless picture (SLP1) instead of H.265
};
// the lossless picture: its own switch on the share screen ("Veszteségmentes kép"), always the original size
inline const Quality kLosslessQuality = {L"Eredeti RGB · 60 FPS", L"Veszteségmentes kép (SLP1): eredeti méret, minden képpont pontos. Gyors hálózat kell hozzá, a hálózat az FPS-t korlátozhatja. A nézőnek is az asztali alkalmazás vagy egy WebAssemblyt futtató böngésző kell.", 0, 0, 60, true};
// the H.265 (HEVC) qualities
inline const Quality kQualities[] = {
    {L"4K · 60 FPS", L"Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 3840, 2160, 60},
    {L"4K · 120 FPS", L"Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 3840, 2160, 120},
    {L"1440p · 60 FPS", L"Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 2560, 1440, 60},
    {L"1440p · 120 FPS", L"Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 2560, 1440, 120},
    {L"1080p · 60 FPS", L"Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 1920, 1080, 60},
    {L"1080p · 120 FPS", L"Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 1920, 1080, 120},
    {L"720p · 60 FPS", L"Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 1280, 720, 60},
    {L"Eredeti", L"A képernyő saját felbontása, H.265 HEVC, 60 FPS.", 0, 0, 60},
};
// H.265 is the default: with nothing saved, the screen's own size in H.265
inline const int kDefaultQuality = int(std::size(kQualities)) - 1;

// Temporary read-only invitations: who (how many guests, how many at a time, a numeric access code) and how
// long (the server checks them). A lifetime of 0: until the sharer ends the session; -1: the sharer types it.
struct InviteKind { const wchar_t* name; int uses, viewers; bool numeric; };
inline const InviteKind kInviteKinds[] = {
  {L"Új meghívó: 1 vendég, egyszer használható", 1, 1, false},
  {L"Új meghívó számkóddal: 1 vendég, egyszer használható", 1, 1, true},
  {L"Új meghívó: bárki a linkkel (egyszerre 5)", 0, 5, false},
};
struct InviteLifetime { const wchar_t* name; int ttl; };
inline const InviteLifetime kInviteLifetimes[] = {
  {L"5 percig", 300}, {L"15 percig", 900}, {L"30 percig", 1800}, {L"1 óráig", 3600}, {L"24 óráig", 86400},
  {L"Egyéni…", -1}, {L"Amíg be nem fejezem a megosztást", 0},
};

/** One message of the room's chat, as shown. */
struct ChatLine {
  std::wstring name, text, time;
  std::string from;
  bool mine = false, host = false;
  float h = 0, hw = 0; // its height at the width hw (measured once)
};
ChatLine chatLine(const Json& m);
/** A colour of its own for each writer – the website's. */
Color nameColor(const std::string& from);
/** How a viewer is reached, in words ("lan": "helyi hálózat"). */
std::wstring pathName(const std::string& path);

enum class Typed { Number, Text, Secret };
/** A text box in a question. */
struct Box {
  Typed kind = Typed::Text;
  std::wstring cue, text; // what an empty one says; what is in it at first
};

/** This computer's lists of devices, by their keys: those that may come in here, those this one may go in to, and those
 *  that open over the whole screen. */
enum class Keep { Paired, Computers, FullScreen };

/** The always-available host, as it is now. */
struct AgentNow {
  enum class Service { Missing, Stopped, Running };
  bool on = false; // for this Windows user
  Service service = Service::Missing;
  bool there = false;     // the program in the background runs
  std::wstring said;      // what it says of itself
  std::wstring old;       // the earlier version it still is after an update of the app (empty: this one)
};

using MouseMode = LocalMouse::Mode;

struct Shell : Stage {
  Screen screen = Screen::Home, prev = Screen::Home;
  int tab = kComputersPane; // (one of Pane)
  Share share = Share::Choices;
  bool paneBack = false; // the pane comes in from the left
  double shakeAt = 0;    // when the pane shakes (once the screens have crossed over)
  float scroll = 0, scrollTarget = 0, contentHeight = 0;
  bool shots = false;    // (CI's pictures: no update check, no questions of its own)
  std::string server;

  // the account: the app's own sign-in; this computer is then among its computers (Gépek), its rooms the account's.
  // Until there is one, the gate
  int gateTab = 0;             // 0 a new account, 1 signing in
  bool accResuming = false;    // the sign-in kept from last time: the server has not answered yet
  std::wstring accWait;        // … and why not
  Json registration;           // a new account asked for (a server from before open registration wants its password too)
  bool serverPasswordTried = false;
  size_t accToken = 0;         // which sign-in this window uses (a hash of its token)
  std::function<void()> afterSignIn; // what waits for an account: a room link, the rooms the app was in
  Json account;                // signed in: {user, computers, rooms, computer, devices, device, totp, passkeys}; null: signed out
  bool accCodeNeeded = false;  // the password was right: the authenticator code now
  bool accBusy = false;
  bool deviceNotKept = false;  // this computer's key is there but cannot be read: it is no device of the account now
  std::wstring accErr, guestErr, shareErr, joinErr;

  // always-on access
  AgentNow agent;
  bool agentBusy = false; // (being set up or removed: UAC)
  double agentCheckedAt = -1e9;
  std::map<std::string, std::string> placeWhy; // the folders given that cannot be opened now, and why (disk::word)

  // what is shared, and how
  std::vector<std::wstring> screens; // the monitors' names
  int monitor = 0, quality = kDefaultQuality;
  bool audio = true;
  bool lossless = false;  // the picture: lossless (SLP1) instead of H.265 – the sharer's switch
  bool permanent = false; // a permanent room: always the same code (the server keeps it, also after it starts again)
  int kind = kScreenShare; // kKinds: what the sharing is for
  LocalHidList hid;
  bool showHid = false;
  LocalMouse mouse;
  bool mousePriority = false, mouseError = false;

  // the sharing window
  std::unique_ptr<Engine> engine; // (watching: that room's)
  bool live = true;
  std::wstring roomCode, statusText, info;
  std::string roomLink, statusKind;
  std::string hostedCode;
  bool keptRoom = false;    // the room is the permanent one: its code stays when the sharing ends
  Json viewers = Json::array();
  Json invites = Json::array(); // the room's temporary invitations (the server's list)
  bool inviteOnly = false;
  bool dismissing = false;  // everyone out was asked for: the server has not answered yet
  double copiedAt = -1e9, inviteCopiedAt = -1e9;
  std::string controlId;    // who controls this computer
  std::wstring controlBy;
  double pairingUntil = 0;
  bool inputRefused = false; // (Windows takes no input of ours now: an administrator's window)
  bool guest = false;       // watching: with a temporary invitation
  bool restoring = false;   // this session goes back into a kept room (gone: home, with a note)

  // the room's chat (sharing and watching)
  std::vector<ChatLine> chat;
  std::wstring chatNote;    // a note under the box …
  double chatNoteAt = 0;    // … since when (0: until the next one)
  std::wstring chatPending; // sent, not back from the server yet
  int unread = 0;           // came while the watching window's chat was closed
  float chatBackTarget = 0; // scrolled back from the newest (DIPs)
  Rect chatList;            // where the messages are on the window (for the wheel)

  // an update of the app
  std::string updateVersion;
  bool updating = false;
  int updateProgress = -1;

  // a question or a note over the screen (instead of a system message box)
  struct Modal {
    bool open = false;
    std::wstring title, text, ok, cancel;
    bool danger = false;
    std::vector<Box> boxes;          // at most kMostBoxes
    std::optional<qr::Code> picture; // to be scanned …
    std::wstring key;                // … or typed there
    std::string pairId;              // the request to be paired it asks about …
    std::string controlId;           // … or the one to control this computer ("": another question)
    std::string prompt;
    std::function<void(std::vector<std::wstring>)> action;
    std::function<void()> otherwise;
  } modal;

  /* ---- what the app around it does */

  // the text boxes (they are Windows' own)
  virtual void setBox(int id, const std::wstring& text) = 0;
  virtual void cueBox(int id, const std::wstring& cue) = 0;
  virtual void askBox(int id, const Box& box) = 0; // a question's: what may be typed in it
  virtual void focusBox(int id) = 0;               // … all of it chosen; ID_NONE: none of them
  virtual void placeBoxes() = 0;                   // shown where they are drawn, the others hidden (boxShown)
  // the window
  virtual void relayout() = 0;                     // its content changed: measured, and drawn
  virtual void animate() = 0;
  virtual void show(Screen s) = 0;
  virtual void setTitle(const std::wstring& what) = 0;
  virtual void flash() = 0;                        // (nobody looks at it: the taskbar button blinks)
  virtual int menu(const std::vector<MenuItem>& items, int under) = 0; // the id chosen (0: none); it opens under that control
  virtual void questionOpens() {}                  // (what is pressed now is for it)
  virtual void paneLeft() {}                       // another pane, or another step of the same
  // what is kept: the settings, the secrets (encrypted for this Windows user), the lists of devices
  virtual int number(const wchar_t* name, int otherwise) = 0;
  virtual void keepNumber(const wchar_t* name, int value) = 0;
  virtual std::wstring words(const wchar_t* name) = 0;
  virtual void keepWords(const wchar_t* name, const std::wstring& value) = 0;
  virtual std::wstring secret(const wchar_t* name) = 0;
  virtual void keepSecret(const wchar_t* name, const std::wstring& value) = 0;
  virtual std::vector<std::pair<std::string, std::string>> listed(Keep what) = 0; // {key, name}
  virtual void put(Keep what, const std::string& key, const std::string& name) = 0;
  virtual void drop(Keep what, const std::string& key) = 0;
  // the account's connection
  virtual void sendAccount(const Json& m) = 0;     // (starts it first; the answers come to accountEvent)
  virtual void dropAccount() = 0;                  // … and it is not heard any more
  virtual void signedInHere() {}                   // (the app's other windows take it up)
  virtual std::string deviceName() = 0;
  // the rooms
  virtual void startSharing(const std::string& code = "", const std::string& token = "") = 0;
  virtual void watch(const std::string& room, bool control, bool full) = 0;
  virtual void openStart(const std::string& computer) = 0; // „Indítás és BIOS” of one of the account's ("": of this one)
  virtual void stopToHome() = 0;
  virtual void endSession() = 0;
  virtual void rememberRoom(const std::string& code, bool host, const std::string& token) = 0;
  virtual void forgetSaved() = 0;
  // always-on access
  virtual AgentNow agentNow() = 0;
  virtual void setupAgent(bool install) = 0;       // as an administrator (UAC asks); agentSetUp says what came of it
  virtual void startAgent() = 0;                   // its service starts it now
  virtual void stopAgent() = 0;
  virtual void agentTold() = 0;                    // its settings changed: in force at once
  // … and the folders of this computer that those devices may use
  virtual std::vector<places::Place> usualPlaces() = 0;             // Letöltések, Asztal, Dokumentumok: until its owner chose
  virtual std::string homeFolder() = 0;
  virtual std::vector<places::Place> pickPlaces() = 0;              // chosen now (none: closed without)
  virtual void tryPlaces(const std::vector<std::string>& paths) = 0; // whether each can be opened: placesTried says so
  // the rest
  virtual void copy(const std::string& text) = 0;
  virtual void openSite() = 0;
  virtual void controlled() {}                     // who controls this computer changed
  virtual void chatCame(const ChatLine&) {}        // somebody wrote
  virtual bool chatShown() const { return screen == Screen::Hosting; }
  virtual void refreshDevices() {}                 // the mice and keyboards connected here (hid)

  /* ---- drawing: each returns where its content ends */

  float drawHome(float W);
  float drawHosting(float W);
  void drawModal(float W, float H);
  /** How wide and how tall a compact screen is (laid out, not drawn). */
  static float widthOf(Screen s) { return (s == Screen::Hosting ? kHostW : kHomeW) + 2 * kSide; }
  float heightOf(Screen s);
  /** How tall the compact window is: its content, or the question over it. */
  float windowHeight();
  /** Whether a text box is on the screen now. (While the screens cross over, or a question is over them, none of theirs.) */
  bool boxShown(int id) const;
  bool asking() const override { return modal.open; }
  /** The messages in r, the newest at the bottom; the box to write in and the name under them. */
  void chatMessages(const Rect& r);
  float chatInputHeight(float w);
  void chatInput(float x, float y, float w);

  /* ---- what happens */

  /** A click on what is drawn here; false: another part's button. */
  bool click(int id);
  /** Enter in a text box; false: not one of these. */
  bool enter(int id);

  void ask(const std::wstring& title, const std::wstring& text, const std::wstring& ok, const std::wstring& cancel, bool danger, std::function<void()> action = nullptr,
           std::function<void()> otherwise = nullptr);
  /** A question with text boxes: `done` gets what was typed. */
  void askAll(const std::wstring& title, const std::wstring& text, std::vector<Box> boxes, const std::wstring& ok, bool danger,
              std::function<void(std::vector<std::wstring>)> done, std::function<void()> otherwise = nullptr);
  /** Something went wrong (or is done): what, and why. */
  void say(const std::wstring& title, const std::wstring& why);
  void open(Modal m); // (one after the other: another question waits until this one is answered)
  void closeModal(bool confirmed);
  /** The requests of the room's devices (to be paired, to control): the room ends, nobody is left to answer. */
  void dropRequests();

  void openPane(int pane);
  void openShare(Share step);
  void setGateTab(int which);
  void focusGate();
  void setError(std::wstring& where, const std::wstring& text, const char* animKey);
  /** Home, with what went wrong under the field it is about. */
  void homeWith(const std::wstring& text);
  void join();
  void joinTyped(const std::wstring& typed);

  /** What the account's connection says. */
  void accountEvent(const Json& e);
  /** The sign-in kept, if there is one: at the start, or when another window signed in. */
  void resumeAccount();
  /** One request, signed in: the answer comes once the lists say so too (`why`: the code of what was wrong, "": done). */
  using AccountAnswer = std::function<void(const Json& e, const std::string& why)>;
  void askSignedIn(const Json& m, AccountAnswer answer);

  void refreshAgent();
  void offerAgentUpdate();
  /** What setupAgent came to (`code`: ERROR_CANCELLED – 1223 –: nobody said yes). */
  void agentSetUp(bool install, unsigned long code);

  /** What the room's engine says while sharing (false: nothing of this window's), and of its chat – watching too. */
  bool sharingEvent(const Json& e);
  bool chatEvent(const Json& e);
  void sendChat();
  void setChatNote(const std::wstring& text, bool lasting = false);
  void resetChat();

  std::vector<home::Computer> computers();
  bool opensFull(const std::string& id);
  const Quality& currentQuality() const { return lossless ? kLosslessQuality : kQualities[size_t(quality)]; }
  SessionType sessionType() const { return kKinds[size_t(kind)].type; }
  bool gamingHost() const { return gamingSession(sessionType()); }
  bool haveMouse() const;
  const wchar_t* permanentRoomKey() const { return sessionType() == SessionType::LocalGaming ? L"LocalGamingRoom" : L"PermanentRoom"; }
  void forgetPermanentRoom(const std::string& code);
  bool ownDevicesComeIn() { return number(L"OwnDevices", 0) != 0; }
  /** What the devices that come in may do, apart from each other: see the screen (and hear it), control it – that only with
   *  it –, copy files, in these folders. */
  bool agentViewOn() { return number(L"AgentView", 1) != 0; }
  bool agentControlOn() { return agentViewOn() && number(L"AgentControl", 1) != 0; }
  bool agentFilesOn() { return number(L"AgentFiles", 0) != 0; }
  std::vector<places::Place> agentPlaces();
  void lookIntoPlaces();
  void placesTried(const std::map<std::string, std::string>& why);

  int rowId(RowDoes what, const std::string& item);

  /* ---- the menus, as they open */
  std::vector<MenuItem> securityMenu();
  std::vector<MenuItem> computerMenu(const home::Computer& c);
  std::vector<MenuItem> inviteMenu();
  void inviteChosen(int id);

 private:
  // shell_home.cpp
  struct QuestionSize {
    float w = 0, h = 0, title = 0, text = 0; // (the title's and the text's height in it)
  };
  QuestionSize questionSize(float W);
  float gatePane(float x, float y, float w);
  float computersPane(float x, float y, float w);
  float roomsPane(float x, float y, float w);
  float sharePane(float x, float y, float w);
  float shareSetup(float x, float y, float w);
  float profilePane(float x, float y, float w);
  float notice(float x, float y, float w);
  float deviceList(float x, float y, float w);
  float agentRows(float x, float y, float w);
  float placeRows(float x, float y, float w);
  float localDevices(float x, float y, float w);
  std::vector<RowButton> deviceButtons(const home::Device& d);
  // shell_sharing.cpp
  void viewerRow(const Json& v, const Rect& r);
  float controlRows(float x, float y, float w);
  float inviteRow(float x, float y, float w);
  void sharingEnded(const std::wstring& why);
  std::wstring deviceIn(const Json& e) const;
  // shell.cpp
  void rowClicked(RowDoes what, const std::string& item);
  void accountChanged(bool was, bool fresh);
  void askAccount(const Json& m);
  void accountSubmit();
  void gateError(const std::wstring& text, int box);
  void askServerPassword();
  void dropKeptAccount();
  void watchAsGuest();
  void askPassword(const std::wstring& title, const std::wstring& text, const std::wstring& ok, bool danger, const std::wstring& failed, const Json& m);
  void securityClicked();
  void totpOn();
  void totpAsk(const std::string& secret, const std::string& uri, const std::wstring& wrong);
  void totpOff(const std::wstring& wrong);
  void changePassword(const std::wstring& wrong);
  void logoutEverywhere();
  void askLogout();
  void askDeleteRoom(const std::string& code);
  void approveDevice(const home::Device& d);
  void removeDevice(const home::Device& d);
  void askRemoveComputer(const home::Computer& c);
  void unpair(const std::string& key);
  void agentToggle();
  void agentTurnOn();
  void agentTurnOff();
  bool agentFirstTime();
  void ownDevicesClicked();
  void keepPlaces(const std::vector<places::Place>& all);
  void addPlaces(std::vector<places::Place> more);
  void placeWay(const std::string& path, int under);
  void askStop();
  void askDismiss();
  void askInviteMinutes(const InviteKind& k);
  void choose(int id);
  void requestGone(std::string Modal::*what, const std::string& id);

  struct AccountAsk {
    std::string what;
    AccountAnswer answer;
  };
  std::deque<AccountAsk> asks_;
  std::deque<Modal> waiting_; // the questions after the open one
  bool agentOwnToo_ = false;  // turned on for the first time: the account's own devices come in with it
  std::map<std::pair<int, std::string>, int> rowIds_;
  std::vector<std::pair<RowDoes, std::string>> rows_;
};

/** Without the spaces (and line ends) around it – a pasted link may bring some. */
std::wstring trimmed(const std::wstring& s);

}  // namespace ss::ui
