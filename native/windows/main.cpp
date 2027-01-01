// Zeylu for Windows – native, without Electron or Chromium.
//
// First an account (the gate: a new one, or signing in) – nothing else shows until then. The only exception is a
// temporary invitation, which lets a guest watch. Home has three tabs: Gépek (the account's own computers), Szobák (a
// room's code or link) and Megosztás (what this computer shares, and who controls it) – with the profile beside them.
// Sharing: the room code and link, the viewers with their connection and latency. Watching: the picture fills the window
// (F / double click: full screen, S: statistics, M: mute); the control panel (Kezelőpult, K) at its left says which
// computer the mouse and the keyboard drive now, what is on, and when and why it was switched.
// About: a small window of its own, as on a Mac – the icon, the name, the version (build), the
// copyright, updates.
//
// The look is drawn with Direct2D (ui.cpp) and moves smoothly: screens cross-fade, buttons and switches ease. Only the
// text boxes are Windows controls, and the picture is the player's own swap chain. The screens themselves – what they
// show, and what a click on them does – are in shell*.cpp, their widgets in widgets.cpp: without any Windows in them, so
// they are tried on a Mac too. This file is what is Windows' own around them: the window and its text boxes, the
// registry, the capture and the players, the mouse and the keyboard, the always-available host.
//
// The session engine (native/core) does the networking; host.cpp captures and encodes,
// player.cpp / audio.cpp decode and play. Updates: update.cpp.

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dbt.h>
#include <commctrl.h>
#include <dpapi.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wtsapi32.h>
#include <wrl/client.h>

#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "audio.h"
#include "capture.h"
#include "channel.h"
#include "clock.h"
#include "computers.h"
#include "control_panel.h"
#include "bytes.h"
#include "engine.h"
#include "exchange.h"
#include "file_places.h"
#include "files_window.h"
#include "hid_keys.h"
#include "gpu.h"
#include "host.h"
#include "inject.h"
#include "local_hid.h"
#include "local_mouse.h"
#include "machine_win.h"
#include "pads_win.h"
#include "player.h"
#include "pointer.h"
#include "power_rules.h"
#include "power_words.h"
#include "room_code.h"
#include "service.h"
#include "shell.h"
#include "sound_json.h"
#include "start_window.h"
#include "starts.h"
#include "text.h"
#include "ui.h"
#include "update.h"
#include "view_mode.h"
#include "view_proof.h"
#include "widgets.h"
#include "win_parts.h"
#include "ws_bench.h"

#ifndef SS_VERSION
#define SS_VERSION "2.2.0"
#endif
#ifndef SS_BUILD
#define SS_BUILD "0"
#endif
#define WIDEN2(x) L##x
#define WIDEN(x) WIDEN2(x)

namespace ss {
std::unique_ptr<WebSocket> openWinHttpWebSocket(const std::string& url, WebSocketEvents events);
std::unique_ptr<WebSocket> openAppWebSocket(const std::string& url, WebSocketEvents events);
TlsFactory schannelTls();
}

using namespace ss;
using namespace ss::ui;

namespace {

const UINT WM_ENGINE = WM_APP + 1; // wParam: session, lParam: std::string* (an event as JSON)
const UINT WM_UPDATE = WM_APP + 2; // wParam: 1 asked for, 2 asked for but it could not be checked; lParam: UpdateInfo* (nullptr: no newer version)
const UINT WM_UPDATE_PROGRESS = WM_APP + 3;
const UINT WM_UPDATE_DONE = WM_APP + 4; // wParam: ok
const UINT WM_ACCOUNT = WM_APP + 7; // wParam: which connection (accountRun), lParam: std::string* (the account's event as JSON)
const UINT WM_AGENT_RELOAD = WM_APP + 23; // to the agent's window: its settings changed (it starts sharing again)
const UINT WM_AGENT_LOOK = WM_APP + 26;   // … what this computer can do around its own start is looked up anew (1: it is)
const UINT WM_AGENT_SETUP = WM_APP + 8; // wParam: what the setup (as an administrator) returned; lParam: 1 install, 0 remove
const UINT WM_CLOSE_FOR_UPDATE = WM_APP + 6; // from another window or the installer: end, an update replaces the app
const UINT WM_CLOSE_QUIT = WM_APP + 9;       // from this or another window: the app quits (asked there)
const UINT WM_ACCOUNT_KEPT = WM_APP + 10;    // from another window: somebody signed in there – this one's gate opens too
const UINT WM_FILES = WM_APP + 11;           // lParam: std::string* (what the exchange tells, as JSON)
const UINT WM_PLACES = WM_APP + 12;          // lParam: std::map<std::string, std::string>* (the folders given that cannot be opened, and why)
const UINT WM_LATER = WM_APP + 13;           // lParam: std::function<void()>* (what another thread wants done on the window's: later())

const UINT_PTR TIMER_TICK = 1, TIMER_ANIM = 3, TIMER_HID = 4, TIMER_MOUSE_TEST = 5;

// (a test build has names of its own for everything the computer knows an app by: core/channel.h)
const wchar_t* kSite = SS_PICK(L"https://mozizas.hu", L""); // (a test build: its own server's)
const wchar_t* kAppName = SS_PICK(L"Zeylu", L"Zeylu Teszt");
const wchar_t* kAgentName = SS_PICK(L"Zeylu – állandó elérés", L"Zeylu Teszt – állandó elérés");
const wchar_t* kWindowClass = SS_PICK(L"ScreenShare", L"ZeyluTeszt"); // (the installer closes the windows of this class)
const wchar_t* kAgentClass = SS_PICK(L"ScreeenAgent", L"ZeyluTesztAgent");
const wchar_t* kVersion = WIDEN(SS_VERSION);
const wchar_t* kBuild = WIDEN(SS_BUILD);
const wchar_t* kCopyright = L"Copyright © 2026 mozizas.hu.\nMinden jog fenntartva.";
const UINT kSysAbout = 0x1010, kSysNew = 0x1020; // "About" and "New window" in the window menu (Alt+Space)

/** One entry of the control panel's log, as shown (measured once). */
struct PanelLine {
  std::wstring time, text, detail;
  panel::Tone tone = panel::Tone::Off;
  float textH = 0, detailH = 0;
};

/** A small window over the picture for a few seconds: the chat's newest message, the last switch (showOver). */
struct Over {
  HWND wnd = nullptr;
  Canvas canvas;
  HDC dc = nullptr; // what it shows is in this
  SIZE size{};
  double shownAt = 0; // 0: not up
  double stays = 6000;
};

/** The app: its screens (Shell), and what is Windows' own around them. */
struct App : ss::ui::Shell {
  App() { server = kDefaultServer; } // (CI: a local server)

  HINSTANCE inst = nullptr;
  HWND wnd = nullptr, video = nullptr;
  UINT dpi = 96;
  HFONT editFont = nullptr;
  HBRUSH fieldBrush = nullptr;
  std::map<int, HWND> edits;  // the text boxes, by their ids
  std::map<int, RECT> placed; // … and where they are (pixels); -1: the picture
  double transitionStart = 0;
  bool animTimer = false, tracking = false, fitPosted = false;
  POINT anchor{}; // the compact window's top centre, where it goes back to after watching
  bool anchored = false;

  std::vector<Monitor> monitors;
  Monitor shared{};        // the one that is shared now
  bool spatial = false; // spatial sound for headphones (common/spatial.h)
  double nextMousePaint = 0;

  // remote control. Sharing: what presses the other device's input here; watching: the room's kind, our state
  std::unique_ptr<Injector> injector;
  long refusedSeen = 0;    // (what Windows did not take of it: how many, and when the last)
  double refusedAt = -1e9;
  std::string viewKind = "screen", viewControl = "off";
  std::string controlNote; // why control was refused or ended (shown in the bar)
  bool capturing = false;  // this device's keyboard and mouse go to the computer watched
  int viewPads = 0;        // the computer watched: its virtual game controllers (0: ours are not sent)
  int viewScreens = 1, viewScreen = 0; // … its screens, and the one we see (controlling it, we may change that)
  bool padHere = false;    // a controller is connected to this PC (asked now and then, never while capturing: it is slow)
  double padCheckedAt = -1e9;
  std::unique_ptr<PadReader> pads; // this PC's game controllers while capturing (XInput)
  bool ctrlHeld = false, altHeld = false;

  std::unique_ptr<HostPipeline> host;
  std::unique_ptr<VideoPlayer> player;
  std::unique_ptr<AudioPlayer> audioOut;
  std::atomic<int> session{0};
  std::string watchRoom;        // the room being watched, as given (code.key)
  bool picture = false, fullscreen = false, stats = false, muted = false, draggingVolume = false;
  bool fullWhenPicture = false; // that computer opens over the whole screen: once its picture is here
  float volume = 1.0f;
  WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
  LONG_PTR savedStyle = 0;
  std::wstring overlayText, viewInfo;
  Json viewStats;
  double soundSince = 0;     // connected to the sharer since then (sound::nowMs; 0: not),
  sound::Source soundFrom;   // … and what it says of its sound

  // watching: the control panel (Kezelőpult), left of the picture – its words and its log: common/control_panel.h
  panel::Panel panelState;
  panel::View panelView;
  std::vector<PanelLine> panelLog;
  int panelLogRevision = -1;
  bool panelOpen = false;
  float panelScroll = 0, panelScrollTarget = 0, panelHeight = 0;
  Rect panelList;          // its scrolled part (for the wheel)
  bool inRoom = false;     // the server let us in
  double guestUntil = 0;   // … with a temporary invitation: until then
  bool unpaired = false;   // that computer does not let this device in (yet)
  bool accessAsked = false, pairWhenIn = false;
  std::string pictureText; // the picture's numbers, in words
  double pictureDelay = -1, pictureWay = 0; // ms from the other screen to this one (below 0: not known), and of it the network
  // each switch is said over the picture for a few seconds, and while the other computer is driven a frame is round it
  Over note;
  int noteSwitch = 0;      // the switch it told last
  bool noteOfWay = false;  // … or how far that computer's restart is
  HWND frame = nullptr;
  RECT framed{};           // where the frame is now (on the screen)
  bool chatOpen = true;    // the chat at the right of the picture (kept)

  // files between this computer and the one that is watched (a control session)
  std::shared_ptr<Exchange> exchange; // this window's, from its first room on until it ends
  std::string filesHost;              // that computer's key ("": nothing of the kind)
  Json filesThere;                    // what it allows (exchange.h: there; null: not told yet)
  std::string filesNow;               // … what is on its way with it, in a few words
  int filesRunning = 0;
  std::set<std::string> filesAsked;   // the transfers whose question came up here already
  std::shared_ptr<FilesWindow> files; // the „Fájlok” window, while it is open
  bool placesTrying = false, placesAgain = false;
  std::string shotFolder;             // (--ui-shot: this computer's folder in it)
  std::shared_ptr<Exchange> exchangeNow();
  EngineConfig watching();
  void endFiles();

  // „Indítás és BIOS”: its windows, from the first time on that one is looked at; and the computer that is watched being
  // started again from here: this window stays, and is where its desktop comes back
  std::unique_ptr<Starts> starts;
  Json way;                           // how far that is (exchange.h: of)
  std::string viewText;               // what the engine says while there is no picture
  bool refused = false;               // … for good: this connection does not come back by itself
  std::vector<std::string> shotAsked; // (--ui-shot: what would have been asked of a computer)
  Starts& startsNow();

  Over pop;                // … closed: the newest message over the picture for a few seconds (in full screen too)

  // the account's connection (its sign-in kept encrypted, DPAPI, and resumed on every start)
  int accountRun = 0;      // (an engine let go is not heard any more)
  std::unique_ptr<Engine> accountEngine;

  UpdateInfo update;
  bool checking = false;
  std::wstring updateNote;

  // the About window (while it paints, the widgets draw there: Stage)
  HWND about = nullptr;
  bool aboutTimer = false, aboutTracking = false;

  // the room this window is in, kept in the registry (Rooms) while it is: after a crash, an update or
  // the computer restarting the app goes back into it (see restoreRooms)
  std::string savedCode, savedToken;
  bool savedHost = false;
  double savedAt = 0;
  bool keepRooms = false; // the app goes away but its room stays (the server keeps it 10 minutes)

  HWND edit(int id) const {
    const auto it = edits.find(id);
    return it == edits.end() ? nullptr : it->second;
  }
  void applyAccess();

  /* ---- what the screens ask of it (widgets.h, shell.h) */

  std::wstring boxText(int id) override;
  bool boxSecret(int id) override;
  void setBox(int id, const std::wstring& text) override;
  void cueBox(int id, const std::wstring& cue) override;
  void askBox(int id, const Box& box) override;
  void focusBox(int id) override;
  void placeBoxes() override;
  void relayout() override;
  void animate() override;
  void keepFrames();
  void show(Screen s) override;
  void setTitle(const std::wstring& what) override;
  void flash() override;
  int menu(const std::vector<MenuItem>& items, int under) override;
  void questionOpens() override;
  void paneLeft() override;
  int number(const wchar_t* name, int otherwise) override;
  void keepNumber(const wchar_t* name, int value) override;
  std::wstring words(const wchar_t* name) override;
  void keepWords(const wchar_t* name, const std::wstring& value) override;
  std::wstring secret(const wchar_t* name) override;
  void keepSecret(const wchar_t* name, const std::wstring& value) override;
  std::vector<std::pair<std::string, std::string>> listed(Keep what) override;
  void put(Keep what, const std::string& key, const std::string& name) override;
  void drop(Keep what, const std::string& key) override;
  void sendAccount(const Json& m) override;
  void dropAccount() override;
  void signedInHere() override;
  std::string deviceName() override;
  void startSharing(const std::string& code = "", const std::string& token = "") override;
  void watch(const std::string& room, bool control, bool full) override;
  void openStart(const std::string& computer) override;
  void stopToHome() override;
  void endSession() override;
  void rememberRoom(const std::string& code, bool host, const std::string& token) override;
  void forgetSaved() override;
  AgentNow agentNow() override;
  void setupAgent(bool install) override;
  void startAgent() override;
  void stopAgent() override;
  void agentTold() override;
  std::vector<places::Place> usualPlaces() override;
  std::string homeFolder() override;
  std::vector<places::Place> pickPlaces() override;
  void tryPlaces(const std::vector<std::string>& paths) override;
  void copy(const std::string& text) override;
  void openSite() override;
  void controlled() override;
  void chatCame(const ChatLine& m) override;
  bool chatShown() const override;
  void refreshDevices() override;
};

App g;

// (further down)
void startCapture();
void stopCapture(panel::Stop why);
void onRawInput(HRAWINPUT handle);
void updatePanel();
void tick();
void updateChildren();
void fitWindow();
void enterViewerWindow();
void leaveViewerWindow();
void toggleFullscreen();
void hidePop();
void showPop(const ChatLine& m);
void hideNote();
void showFiles();
void openDesktop(const std::string& computer);
void copyText(const std::string& text);
void openSiteFrom(HWND over);
std::vector<HWND> otherWindows();
EngineCallbacks callbacks(int session);
int px(float dips);

// Only one registration per usage is allowed per process. The host relinquishes
// the mouse before a viewer can start capture. No legacy messages are suppressed.
void stopLocalMouse() {
  if (g.mouse.mode != MouseMode::Off) {
    RAWINPUTDEVICE remove{1, 2, RIDEV_REMOVE, nullptr};
    RegisterRawInputDevices(&remove, 1, sizeof(remove));
    KillTimer(g.wnd, TIMER_MOUSE_TEST);
  }
  g.mouse = {};
  g.mouseError = false;
}

void startLocalMouse(MouseMode mode) {
  stopLocalMouse();
  if (g.capturing || g.shots || !g.gamingHost() || !g.haveMouse()) return;
  const bool probe = mode == MouseMode::Probe;
  if (probe) {
    if (g.screen != Screen::Home || g.tab != kSharePane || !g.showHid || GetForegroundWindow() != g.wnd) return;
  } else if (mode != MouseMode::Reclaim || g.screen != Screen::Hosting || !g.mousePriority ||
             g.sessionType() != SessionType::EsportGaming || g.controlId.empty()) return;
  if (!probe && g.injector) g.injector->presses.listen();
  RAWINPUTDEVICE mouse{1, 2, DWORD(probe ? 0 : RIDEV_INPUTSINK), g.wnd};
  if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse))) {
    g.mouseError = true;
    return;
  }
  g.mouse.mode = mode;
  g.nextMousePaint = 0;
  if (probe && !SetTimer(g.wnd, TIMER_MOUSE_TEST, 30000, nullptr)) {
    stopLocalMouse();
    g.mouseError = true;
  }
}

void syncMousePriority() {
  if (g.screen != Screen::Hosting) return;
  const bool enabled = g.mousePriority && !g.controlId.empty() && g.haveMouse();
  if (!enabled) stopLocalMouse();
  else if (g.mouse.mode != MouseMode::Reclaim) startLocalMouse(MouseMode::Reclaim);
}

void refreshLocalHid() {
  if (!g.gamingHost() || g.screen == Screen::Viewing || g.shots) return;
  g.hid = listLocalHid();
  if (g.mouse.mode == MouseMode::Probe) {
    if (!g.haveMouse()) stopLocalMouse();
    else if (g.mouse.source && !LocalMouse::known(g.hid, g.mouse.source)) g.mouse = LocalMouse{MouseMode::Probe};
  }
  syncMousePriority();
}

void onLocalMouse(HRAWINPUT input, bool foreground) {
  RAWINPUT ri{};
  UINT size = sizeof(ri);
  const UINT n = GetRawInputData(input, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER));
  if (n == UINT(-1) || n < sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE) ||
      ri.header.dwType != RIM_TYPEMOUSE) return;
  const auto& m = ri.data.mouse;
  const USHORT f = m.usButtonFlags;
  unsigned buttons = ((f & RI_MOUSE_LEFT_BUTTON_DOWN) ? 1u : 0u) |
                     ((f & RI_MOUSE_RIGHT_BUTTON_DOWN) ? 2u : 0u) |
                     ((f & RI_MOUSE_MIDDLE_BUTTON_DOWN) ? 4u : 0u) |
                     ((f & RI_MOUSE_BUTTON_4_DOWN) ? 8u : 0u) |
                     ((f & RI_MOUSE_BUTTON_5_DOWN) ? 16u : 0u);
  const bool marked = m.ulExtraInformation == Injector::kMark;
  // Without a device: a precision touchpad, or what the remote device pressed through us.
  std::uintptr_t device = reinterpret_cast<std::uintptr_t>(ri.header.hDevice);
  if (!device) {
    device = kTouchpadHandle;
    if (g.injector) buttons = g.injector->presses.others(buttons, marked);
  }
  const auto result = g.mouse.accept(g.hid, device, marked, foreground, m.lLastX, m.lLastY,
      (m.usFlags & MOUSE_MOVE_ABSOLUTE) != 0, buttons,
      (f & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL)) ? SHORT(m.usButtonData) : 0, (f & RI_MOUSE_HWHEEL) != 0);
  if (result == LocalMouse::Action::Revoke && g.engine && !g.controlId.empty()) {
    stopLocalMouse();
    g.engine->allowControl(g.controlId, false);
  } else if (result == LocalMouse::Action::Display && (buttons || f || nowMs() >= g.nextMousePaint)) {
    g.nextMousePaint = nowMs() + 33;
    InvalidateRect(g.wnd, nullptr, FALSE);
  }
}

int px(float dips) { return int(std::lround(dips * float(g.dpi) / 96.0f)); }
float dip(int pixels) { return float(pixels) * 96.0f / float(g.dpi); }

std::wstring toW(const std::string& s) { return widen(s); }

std::wstring getText(HWND h) {
  int n = GetWindowTextLengthW(h);
  std::wstring s(size_t(n) + 1, L'\0');
  GetWindowTextW(h, &s[0], n + 1);
  s.resize(size_t(n));
  return s;
}

void invalidate() { InvalidateRect(g.wnd, nullptr, FALSE); }

/** The About window shows the update state too: it is drawn anew when that changes. */
void refreshAbout() {
  if (g.about) InvalidateRect(g.about, nullptr, FALSE);
}

/* ------------------------------------------------ settings (HKCU\Software\ScreenShare) */

#define SS_KEY SS_PICK(L"Software\\ScreenShare", L"Software\\ZeyluTeszt")
const wchar_t* kKey = SS_KEY;

DWORD loadDword(const wchar_t* name, DWORD fallback) {
  DWORD v = 0, size = sizeof v;
  return RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : fallback;
}

void saveDword(const wchar_t* name, DWORD v) { RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_DWORD, &v, sizeof v); }

std::wstring loadString(const wchar_t* name) {
  std::wstring text(255, L'\0');
  for (int i = 0; i < 4; i++) { // (longer than thought – or made so by another window meanwhile: once more)
    DWORD size = DWORD((text.size() + 1) * sizeof(wchar_t));
    const LSTATUS r = RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_SZ, nullptr, &text[0], &size);
    if (r == ERROR_SUCCESS) return text.c_str();
    if (r != ERROR_MORE_DATA) break;
    text.assign(size / sizeof(wchar_t) + 1, L'\0');
  }
  return L"";
}

void saveString(const wchar_t* name, const std::wstring& v) {
  RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_SZ, v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t)));
}

/** Which server: the live one, or another that SS_SERVER tells (tests, troubleshooting). A test build remembers what it was
 *  told, or what was typed in: Windows starts its background part, which gets nothing told. */
std::string serverToUse() {
  const char* told = std::getenv("SS_SERVER");
  if (!kTestBuild) return told ? told : kDefaultServer;
  if (told) saveString(L"Server", widen(told));
  const std::string kept = narrow(loadString(L"Server"));
  return kept.empty() ? kDefaultServer : kept;
}

/* ---- the rooms this app is in: Rooms\<code> = "h<kind>|w;<process>;<time>;<token>" */

const std::wstring kRoomsName = std::wstring(SS_KEY) + L"\\Rooms";
const wchar_t* kRoomsKey = kRoomsName.c_str();
const long long kRoomKeepS = 600; // the server keeps a room this long for its sharer

struct SavedRoom {
  std::string code, token;
  bool host = false;
  int kind = -1; // legacy rooms used a bare 'h'
  DWORD pid = 0;
  long long at = 0;
};

void saveRoom(const std::string& code, bool host, const std::string& token) {
  std::wstring v = (host ? L"h" + std::to_wstring(g.kind) + L";" : L"w;") + std::to_wstring(GetCurrentProcessId()) + L";" + std::to_wstring((long long)std::time(nullptr)) + L";" + widen(token);
  RegSetKeyValueW(HKEY_CURRENT_USER, kRoomsKey, widen(code).c_str(), REG_SZ, v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t)));
}

void forgetRoom(const std::string& code) {
  if (!code.empty()) RegDeleteKeyValueW(HKEY_CURRENT_USER, kRoomsKey, widen(code).c_str());
}

std::vector<SavedRoom> savedRooms() {
  std::vector<SavedRoom> out;
  HKEY key;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kRoomsKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return out;
  for (DWORD i = 0;; i++) {
    wchar_t name[64], data[256] = {};
    DWORD nameLen = 64, dataLen = sizeof data - sizeof(wchar_t), type = 0;
    if (RegEnumValueW(key, i, name, &nameLen, nullptr, &type, reinterpret_cast<BYTE*>(data), &dataLen) != ERROR_SUCCESS) break;
    if (type != REG_SZ) continue;
    std::string v = narrow(data);
    SavedRoom r;
    r.code = narrow(name);
    size_t a = v.find(';'), b = a == std::string::npos ? a : v.find(';', a + 1), c = b == std::string::npos ? b : v.find(';', b + 1);
    if (c == std::string::npos) continue;
    r.host = v[0] == 'h';
    if (r.host && a > 1) {
      if (a != 2 || v[1] < '0' || v[1] > '9' || size_t(v[1] - '0') >= std::size(kKinds)) continue;
      r.kind = v[1] - '0';
    }
    r.pid = DWORD(std::strtoul(v.c_str() + a + 1, nullptr, 10));
    r.at = std::strtoll(v.c_str() + b + 1, nullptr, 10);
    r.token = v.substr(c + 1);
    out.push_back(r);
  }
  RegCloseKey(key);
  return out;
}

/** Is that process a window of this app, still running? */
bool ourProcess(DWORD pid) {
  if (pid == GetCurrentProcessId()) return true;
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return false;
  wchar_t path[MAX_PATH], self[MAX_PATH];
  DWORD n = MAX_PATH, code = 0;
  bool ours = QueryFullProcessImageNameW(h, 0, path, &n) && GetModuleFileNameW(nullptr, self, MAX_PATH) && _wcsicmp(path, self) == 0 && GetExitCodeProcess(h, &code) &&
              code == STILL_ACTIVE;
  CloseHandle(h);
  return ours;
}

/** A secret in the registry, encrypted for this Windows user (DPAPI): the account's sign-in, this computer's
 *  device key, the code typed on the Szobák tab. Empty: deleted. */
void saveSecret(const wchar_t* name, const std::wstring& pw) {
  if (pw.empty()) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, name);
    return;
  }
  DATA_BLOB in{DWORD(pw.size() * sizeof(wchar_t)), reinterpret_cast<BYTE*>(const_cast<wchar_t*>(pw.data()))}, out{};
  if (CryptProtectData(&in, L"Screen Share", nullptr, nullptr, nullptr, 0, &out)) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_BINARY, out.pbData, out.cbData);
    LocalFree(out.pbData);
  }
}

std::wstring loadSecret(const wchar_t* name) {
  BYTE buf[4096];
  DWORD size = sizeof buf;
  if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_BINARY, nullptr, buf, &size) != ERROR_SUCCESS) return L"";
  DATA_BLOB in{size, buf}, out{};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) return L"";
  std::wstring pw(reinterpret_cast<wchar_t*>(out.pbData), out.cbData / sizeof(wchar_t));
  LocalFree(out.pbData);
  return pw;
}

/* ---- remote control: this computer's device key (DPAPI, as the passwords) and the paired ones */

const std::wstring kPairedName = std::wstring(SS_KEY) + L"\\Paired", kComputersName = std::wstring(SS_KEY) + L"\\Computers";
const wchar_t* kPairedKey = kPairedName.c_str();       // sharing: the devices that may control this computer
const wchar_t* kComputersKey = kComputersName.c_str(); // watching: the computers this device may control
const std::wstring kFullScreenName = std::wstring(SS_KEY) + L"\\FullScreen";
const wchar_t* kFullScreenKey = kFullScreenName.c_str(); // … and those that open over the whole screen

/** Whether a secret is there at all (loadSecret: what of it this Windows user can read). */
bool secretThere(const wchar_t* name) {
  DWORD size = 0;
  return RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_BINARY, nullptr, nullptr, &size) == ERROR_SUCCESS;
}

std::string computerName() {
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
  DWORD n = DWORD(std::size(name));
  return GetComputerNameW(name, &n) ? narrow(name) : "Windows";
}

/** This computer's long-term device key: made once, kept encrypted for this Windows user. Where Windows does not keep it,
 *  one for this run only (deviceNotKept). */
DeviceIdentity deviceIdentity() {
  static uint8_t made[32];
  static bool have = false;
  uint8_t key[32];
  Bytes kept = base64Decode(narrow(loadSecret(L"DeviceKey")));
  bool keeps = kept.size() == 32;
  if (keeps) {
    std::memcpy(key, kept.data(), 32);
  } else {
    if (!have) randomBytes(made, 32);
    have = true;
    std::memcpy(key, made, 32);
    // (one that is there and cannot be read now is never written over: it is this computer – to the account, and to what is
    //  paired with it)
    if (!secretThere(L"DeviceKey")) {
      saveSecret(L"DeviceKey", widen(base64Encode(key, 32)));
      keeps = base64Decode(narrow(loadSecret(L"DeviceKey"))) == Bytes(key, key + 32);
    }
  }
  g.deviceNotKept = !keeps;
  DeviceIdentity d;
  d.key = X25519::fromSecret(key);
  d.name = computerName();
  SecureZeroMemory(key, sizeof key);
  if (!kept.empty()) SecureZeroMemory(kept.data(), kept.size());
  return d;
}

/** What this computer tells the account of itself: its place among the computers – and which device it is. (A key that is
 *  not kept would be another computer, and another device, at every start: then neither, except in CI. A sharing leaves the
 *  device to the app's own sign-in: it starts sooner.) */
void introduce(EngineConfig& cfg, bool device, bool anyway = false) {
  const DeviceIdentity me = deviceIdentity();
  if (g.deviceNotKept && !anyway) return;
  if (device) cfg.device = me;
  cfg.computerId = base64Encode(me.key.pub.data(), 32);
  cfg.computerName = me.name;
  cfg.computerOs = "windows";
}

/** A paired device's (or computer's) name; nullopt: not paired. (Any thread.) */
std::optional<std::string> pairedName(const wchar_t* where, const std::string& pub) {
  if (pub.size() != 44) return std::nullopt;
  wchar_t buf[128] = {};
  DWORD size = sizeof buf - sizeof(wchar_t);
  if (RegGetValueW(HKEY_CURRENT_USER, where, widen(pub).c_str(), RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return std::nullopt;
  return narrow(buf);
}

void keepPaired(const wchar_t* where, const std::string& pub, const std::string& name) {
  if (pub.size() != 44) return;
  size_t cut = std::min<size_t>(name.size(), 60);
  while (cut < name.size() && cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) cut--; // (not in the middle of a letter)
  std::wstring n = widen(name.substr(0, cut));
  RegSetKeyValueW(HKEY_CURRENT_USER, where, widen(pub).c_str(), REG_SZ, n.c_str(), DWORD((n.size() + 1) * sizeof(wchar_t)));
}

/** The version that keeps this computer available, when it is an earlier one than this app: the service runs a copy
 *  of its own, which an update of the app does not touch (empty: it is this version, or there is none). */
std::wstring olderAgent() {
  const std::wstring runs = svc::hostVersion();
  if (kTestBuild) { // (every test build has the same version: told apart by what it was made from)
    const std::wstring from = svc::hostSource();
    return !runs.empty() && from != widen(kSource) ? from.empty() ? runs : from : L"";
  }
  return !runs.empty() && feed::newer(SS_VERSION, narrow(runs)) ? runs : L"";
}

/* ---- what the screens keep: the settings, the secrets, the lists of devices */

int App::number(const wchar_t* name, int otherwise) { return int(loadDword(name, DWORD(otherwise))); }
void App::keepNumber(const wchar_t* name, int value) { saveDword(name, DWORD(value)); }
std::wstring App::words(const wchar_t* name) { return loadString(name); }
void App::keepWords(const wchar_t* name, const std::wstring& value) { saveString(name, value); }
std::wstring App::secret(const wchar_t* name) { return loadSecret(name); }
void App::keepSecret(const wchar_t* name, const std::wstring& value) { saveSecret(name, value); }

const wchar_t* listKey(Keep what) { return what == Keep::Paired ? kPairedKey : what == Keep::Computers ? kComputersKey : kFullScreenKey; }

std::vector<std::pair<std::string, std::string>> App::listed(Keep what) {
  std::vector<std::pair<std::string, std::string>> out;
  HKEY key;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, listKey(what), 0, KEY_READ, &key) != ERROR_SUCCESS) return out;
  for (DWORD i = 0;; i++) {
    wchar_t name[64], data[128] = {};
    DWORD nameLen = DWORD(std::size(name)), dataLen = sizeof data - sizeof(wchar_t), type = 0;
    const LSTATUS r = RegEnumValueW(key, i, name, &nameLen, nullptr, &type, reinterpret_cast<BYTE*>(data), &dataLen);
    if (r == ERROR_MORE_DATA) continue; // (too long to be one of ours)
    if (r != ERROR_SUCCESS) break;
    if (type == REG_SZ && nameLen == 44) out.push_back({narrow(name), narrow(data)});
  }
  RegCloseKey(key);
  return out;
}

void App::put(Keep what, const std::string& key, const std::string& name) { keepPaired(listKey(what), key, name); }
void App::drop(Keep what, const std::string& key) { RegDeleteKeyValueW(HKEY_CURRENT_USER, listKey(what), widen(key).c_str()); }

std::string App::deviceName() { return computerName(); }

/* ---- always-on access: the service (service.cpp), and the program it keeps running for this user (--agent) */

AgentNow App::agentNow() {
  if (shots) return agent; // (CI's pictures: made up)
  AgentNow now;
  now.on = loadDword(L"AgentEnabled", 0) != 0;
  const svc::State s = svc::query();
  now.service = s == svc::State::NotInstalled ? AgentNow::Service::Missing : s == svc::State::Running ? AgentNow::Service::Running : AgentNow::Service::Stopped;
  if (now.on && now.service != AgentNow::Service::Missing) now.old = olderAgent();
  now.there = FindWindowW(kAgentClass, nullptr) != nullptr;
  now.said = loadString(L"AgentState");
  return now;
}

/** The service set up – or its copy replaced by this version –, or removed: as an administrator (UAC asks). */
void App::setupAgent(bool install) {
  if (shots) return;
  const HWND to = wnd;
  std::thread([to, install] {
    PostMessageW(to, WM_AGENT_SETUP, WPARAM(svc::elevated(install ? L"--install-service" : L"--uninstall-service")), install ? 1 : 0);
  }).detach();
}

void App::startAgent() { svc::kick(); }

void App::stopAgent() {
  if (HWND a = FindWindowW(kAgentClass, nullptr)) PostMessageW(a, WM_CLOSE, 0, 0);
}

/** Who may come in, and what they may do there: in force at once – in the background, in the other windows, in this one. */
void App::agentTold() {
  if (shots) return;
  if (HWND a = FindWindowW(kAgentClass, nullptr)) PostMessageW(a, WM_AGENT_RELOAD, 0, 0);
  for (HWND h : otherWindows()) PostMessageW(h, WM_AGENT_RELOAD, 0, 0);
  applyAccess();
}

std::vector<places::Place> App::usualPlaces() { return usualFolders(); }
std::string App::homeFolder() { return ui::homeFolder(); }

std::vector<places::Place> App::pickPlaces() {
  std::vector<places::Place> all;
  for (const std::string& path : pickFolders(wnd, L"Melyik mappát érhetik el az eszközeid? Minden, ami benne van, elérhető lesz nekik.", L"Hozzáadás", "", true)) all.push_back({path, folderName(path)});
  return all;
}

/** (Off this thread: a folder on another computer may take its time.) */
void App::tryPlaces(const std::vector<std::string>& paths) {
  if (shots) return;
  placesAgain = placesTrying;
  if (std::exchange(placesTrying, true)) return;
  const HWND to = wnd;
  std::thread([to, paths] {
    auto* why = new std::map<std::string, std::string>;
    for (const std::string& p : paths)
      if (const std::string w = tryFolder(p); !w.empty()) (*why)[p] = w;
    if (!PostMessageW(to, WM_PLACES, 0, LPARAM(why))) delete why;
  }).detach();
}

/** … on what this window shares to be controlled: whoever is here with what was taken back goes at once. */
void App::applyAccess() {
  if (screen != Screen::Hosting || !engine || !controlSession(sessionType())) return;
  engine->setOwnDevices(ownDevicesComeIn());
  engine->setUnattended(number(L"AgentUnattended", 1) != 0);
  engine->pairedChanged();
}

/** Somebody signed in here: the app's other windows open their gates, and the program in the background takes it up. */
void App::signedInHere() {
  if (shots) return;
  for (HWND h : otherWindows()) PostMessageW(h, WM_ACCOUNT_KEPT, 0, 0);
  if (HWND a = FindWindowW(kAgentClass, nullptr)) PostMessageW(a, WM_AGENT_RELOAD, 0, 0);
}

/* ---- the rest of what they ask for */

void App::copy(const std::string& text) { copyText(text); }
void App::openSite() { openSiteFrom(wnd); }
void App::controlled() { syncMousePriority(); }
void App::refreshDevices() { refreshLocalHid(); }

void App::chatCame(const ChatLine& m) {
  if (screen == Screen::Viewing && !chatOpen) {
    unread++;
    if (!modal.open) showPop(m);
  }
  flash();
}

bool App::chatShown() const { return screen == Screen::Hosting || (screen == Screen::Viewing && chatOpen); }

const float kChatW = 300; // the viewer's chat panel

/* ------------------------------------------------ the control panel (Kezelőpult), left of the picture */

const float kPanelW = 292;
const float kMinPictureW = 420; // (both side panels only where the picture stays at least this wide)

Color toneColor(panel::Tone t) {
  switch (t) {
    case panel::Tone::On: return cOk;
    case panel::Tone::Remote: return cRemote;
    case panel::Tone::Warn: return cYellow;
    case panel::Tone::Off: break;
  }
  return cMuted;
}

/** The panel's first action: the bar's button does the same. */
const panel::Action& firstAction() { return g.panelView.main.id.empty() ? g.panelView.second : g.panelView.main; }

Style actionStyle(const std::string& id) {
  return id == "back" ? Style::Remote : id == "start" || id == "ask" || id == "pair" ? Style::Primary : Style::Secondary;
}

/** Which computer is driven, what is on, the switch back, the log – and the ways out (the words: control_panel.h). */
void controlPanel(const Rect& p) {
  Canvas& c = C();
  const panel::View& v = g.panelView;
  c.verticalGradient(p, cWin1, cWin2);
  c.fillRect({p.right() - 1, p.y, 1, p.h}, rgb(0xFFFFFF, 0.08f));
  c.text(L"Kezelőpult", {p.x + 16, p.y, 160, 46}, 13, Semibold, cText);
  button(B_PANEL_CLOSE, {p.right() - 12 - 30, p.y + 8, 30, 30}, L"", Style::Ghost, true, Icon::Close);
  tip(B_PANEL_CLOSE, {p.right() - 12 - 30, p.y + 8, 30, 30}, L"Kezelőpult bezárása (K)");
  const float x = p.x + 12, w = p.w - 24, foot = 12 + 30 + 8 + 30 + 14;
  const Rect list{p.x, p.y + 46, p.w - 1, std::max(60.0f, p.h - 46 - foot)};
  g.panelList = list;

  // the scrolled part: its buttons answer only where they show
  const float most = std::max(0.0f, g.panelHeight - list.h);
  g.panelScrollTarget = std::clamp(g.panelScrollTarget, 0.0f, most);
  g.panelScroll = std::min(A().to("panelscroll", g.panelScrollTarget, 120), most);
  const size_t firstHit = g.hits.size();
  c.pushClip(list);
  const float top = list.y - g.panelScroll;
  float y = top;

  // which computer is driven: green – this one, orange – the other
  const float there = A().to("paneltone", v.tone == panel::Tone::Remote ? 1.0f : 0.0f, 200);
  const Color tone = mix(cOk, cRemote, there);
  const std::wstring title = toW(v.title), sub = toW(v.sub), last = toW(v.last);
  float th = 0, sh = 0, lh = 0;
  c.measure(title, 15, Bold, w - 24 - 34, &th);
  c.measure(sub, 12, Regular, w - 24, &sh);
  if (!last.empty()) c.measure(last, 11.5f, Regular, w - 24, &lh);
  const float head = std::max(26.0f, std::ceil(th));
  const Rect card{x, y, w, std::ceil(12 + head + 6 + sh + (last.empty() ? 0 : 6 + lh) + 12)};
  c.fillRound(card, 12, withAlpha(tone, 0.14f + 0.10f * there));
  c.strokeRound(card, 12, withAlpha(tone, 0.35f + 0.55f * there), 1);
  c.icon(v.tone == panel::Tone::Remote ? Icon::Monitor : Icon::Laptop, x + 12 + 12, y + 12 + head / 2, 23, tone, 1.9f);
  c.text(title, {x + 12 + 34, y + 12, w - 24 - 34, head}, 15, Bold, cText, Left, true, true);
  c.text(sub, {x + 12, y + 12 + head + 6, w - 24, sh + 2}, 12, Regular, cText, Left, false, true);
  if (!last.empty()) c.text(last, {x + 12, y + 12 + head + 6 + sh + 6, w - 24, lh + 2}, 11.5f, Regular, cMuted, Left, false, true);
  y += card.h + 10;
  if (!v.main.id.empty()) {
    button(B_PANEL_MAIN, {x, y, w, 32}, toW(v.main.label), actionStyle(v.main.id));
    y += 32 + 8;
  }
  if (!v.second.id.empty()) {
    button(B_PANEL_SECOND, {x, y, w, 28}, toW(v.second.label), Style::Secondary);
    y += 28 + 10;
  }
  if (!v.files.id.empty()) {
    button(B_PANEL_FILES, {x, y, w, 28}, toW(v.files.label), Style::Secondary, true, Icon::Folder);
    y += 28 + 10;
  }
  if (!v.power.id.empty()) {
    button(B_PANEL_START, {x, y, w, 28}, toW(v.power.label), Style::Secondary, true, Icon::Chip);
    y += 28 + 10;
  }

  // what is on and what is off
  static const std::map<std::string, Icon> icons = {{"remote", Icon::Monitor}, {"mouse", Icon::Mouse}, {"keyboard", Icon::Keyboard}, {"pad", Icon::Pad},
                                                    {"control", Icon::Shield}, {"files", Icon::Folder}, {"picture", Icon::Picture}, {"sound", Icon::Volume}, {"access", Icon::User}};
  const float tx = x + 42, tw = w - 42 - 12; // (the words, right of the icon)
  float total = 0;
  std::vector<float> details;
  for (const panel::Row& r : v.rows) {
    float dh = 0;
    if (!r.detail.empty()) c.measure(toW(r.detail), 11, Regular, tw, &dh);
    details.push_back(std::ceil(dh));
    total += 34 + (dh > 0 ? std::ceil(dh) + 1 : 0);
  }
  group({x, y, w, total});
  for (size_t i = 0; i < v.rows.size(); i++) {
    const panel::Row& r = v.rows[i];
    const Color col = toneColor(r.tone);
    if (i > 0) rowLine(x, y, w);
    auto it = icons.find(r.id);
    if (it != icons.end()) c.icon(r.id == "sound" && g.muted ? Icon::Mute : it->second, x + 23, y + 17, 15, col, 1.8f);
    const std::wstring name = toW(r.title);
    const float nw = c.measure(name, 12.5f, Semibold);
    c.text(name, {tx, y + 8, nw + 2, 18}, 12.5f, Semibold, cText);
    c.text(toW(r.state), {tx + nw + 8, y + 8, tw - nw - 8, 18}, 12, Semibold, col, Right);
    if (details[i] > 0) c.text(toW(r.detail), {tx, y + 27, tw, details[i] + 2}, 11, Regular, cMuted, Left, false, true);
    y += 34 + (details[i] > 0 ? details[i] + 1 : 0);
  }
  y += 14;

  // every switch: when and why (the newest first)
  c.text(L"Napló", {x + 4, y, w, 16}, 12, Semibold, cMuted);
  y += 16 + 6;
  const float lx = x + 4 + 58, lw = w - 8 - 58;
  for (PanelLine& l : g.panelLog) {
    if (l.textH <= 0) { // (measured once)
      c.measure(l.text, 11.5f, Semibold, lw, &l.textH);
      if (!l.detail.empty()) c.measure(l.detail, 11, Regular, lw, &l.detailH);
    }
    const float h = l.textH + (l.detailH > 0 ? l.detailH + 1 : 0);
    if (y + h > list.y && y < list.bottom()) {
      c.text(l.time, {x + 4, y, 58, 16}, 11, Medium, cMuted, Left, false);
      c.text(l.text, {lx, y, lw, l.textH + 2}, 11.5f, Semibold, l.tone == panel::Tone::Off ? cText : toneColor(l.tone), Left, false, true);
      if (l.detailH > 0) c.text(l.detail, {lx, y + l.textH + 1, lw, l.detailH + 2}, 11, Regular, cMuted, Left, false, true);
    }
    y += h + 6;
  }
  y += 4;
  c.popClip();
  g.panelHeight = y - top;
  for (size_t i = firstHit; i < g.hits.size(); i++) {
    Rect& r = g.hits[i].r;
    const float a = std::max(r.y, list.y), b = std::min(r.bottom(), list.bottom());
    r = {r.x, a, r.w, std::max(0.0f, b - a)};
  }
  if (g.panelHeight > list.h + 1) { // there is more: where we are in it
    const float bar = std::max(24.0f, list.h * list.h / g.panelHeight), at = (list.h - bar) * (most > 0 ? g.panelScroll / most : 0);
    c.fillRound({list.right() - 6, list.y + at, 3, bar}, 1.5f, rgb(0xFFFFFF, 0.22f));
  }

  // the ways out, always there: the room, the app
  c.fillRect({x, list.bottom(), w, 1}, rgb(0xFFFFFF, 0.07f));
  y = list.bottom() + 12;
  button(B_PANEL_LEAVE, {x, y, w, 30}, L"Kilépés a szobából", Style::Secondary);
  button(B_QUIT, {x, y + 38, w, 30}, L"Kilépés az appból", Style::Danger);
}

/** The viewer's chat, at the right of the picture. */
void chatPanel(const Rect& p) {
  Canvas& c = C();
  c.verticalGradient(p, cWin1, cWin2);
  c.fillRect({p.x, p.y, 1, p.h}, rgb(0xFFFFFF, 0.08f));
  c.text(L"Chat", {p.x + 16, p.y, 120, 46}, 13, Semibold, cText);
  button(B_CHAT_CLOSE, {p.right() - 12 - 30, p.y + 8, 30, 30}, L"", Style::Ghost, true, Icon::Close);
  tip(B_CHAT_CLOSE, {p.right() - 12 - 30, p.y + 8, 30, 30}, L"Chat bezárása (C)");
  float ih = g.chatInputHeight(p.w - 24);
  Rect list{p.x + 1, p.y + 46, p.w - 1, std::max(40.0f, p.h - 46 - ih - 24)};
  c.fillRect({p.x + 12, list.y - 1, p.w - 24, 1}, rgb(0xFFFFFF, 0.07f));
  g.chatMessages(list);
  c.fillRect({p.x + 12, list.bottom(), p.w - 24, 1}, rgb(0xFFFFFF, 0.07f));
  g.chatInput(p.x + 12, list.bottom() + 12, p.w - 24);
}

const float kBarH = 52;

/** The viewer's bar: where its parts are (the drawing and the volume drag use the same numbers). */
struct BarLayout {
  Rect panel, leave, full, volume, mute, spatial, more, chat, files, control, screen; // (0 wide: no room for it, or nothing to do)
  float textLeft, textRight;
};

BarLayout barLayout(float W) {
  const float control = g.inRoom && !firstAction().id.empty() ? buttonWidth(toW(firstAction().label)) : 0;
  BarLayout b;
  // a narrow window: first the headphones, then the new window, the volume's bar, and the files (the control panel has them,
  // too) make way for the room's name
  for (int less = 0;; less++) {
    b = {};
    b.panel = {12, 11, 34, 30};
    b.textLeft = 12 + 34 + 12;
    float right = W - 12;
    auto take = [&right](float w, float gap) {
      right -= w;
      Rect r{right, 11, w, 30};
      right -= gap;
      return r;
    };
    b.leave = take(94, 10);
    b.full = take(34, less < 3 ? 14 : 8);
    if (less < 3) {
      b.volume = take(96, 6);
      b.volume.y = kBarH / 2 - 2;
      b.volume.h = 4;
    }
    b.mute = take(34, 8);
    if (less < 1) b.spatial = take(34, 8);
    if (less < 2) b.more = take(34, 8);
    b.chat = take(34, 8);
    if (less < 4 && !g.panelView.files.id.empty()) b.files = take(34, 8);
    if (control > 0) b.control = take(control, 8);
    if (g.inRoom && g.viewControl == "granted" && g.viewScreens > 1) b.screen = take(66, 8);
    b.textRight = right - 12;
    if (less == 4 || b.textRight - b.textLeft >= 170) return b;
  }
}

float drawViewing(float W, float H) {
  Canvas& c = C();
  float barH = g.fullscreen ? 0 : kBarH;
  if (g.measuring) return H;
  // the picture between the control panel and the chat
  const float VX = g.panelOpen ? kPanelW : 0, VW = std::max(1.0f, W - VX - (g.chatOpen ? kChatW : 0));
  c.fillRect({VX, barH, VW, H - barH}, rgb(0x000000));
  if (!g.fullscreen) {
    BarLayout b = barLayout(W);
    c.verticalGradient({0, 0, W, barH}, cWin1, cWin2);
    c.fillRect({0, barH - 1, W, 1}, rgb(0xFFFFFF, 0.08f));
    button(B_PANEL, b.panel, L"", g.panelOpen ? Style::Secondary : Style::Ghost, true, Icon::Sliders);
    tip(B_PANEL, b.panel, g.panelOpen ? L"Kezelőpult bezárása (K)" : L"Kezelőpult (K)");
    button(B_LEAVE, b.leave, L"Kilépés", Style::Danger);
    button(B_FULL, b.full, L"", Style::Ghost, true, Icon::FullScreen);
    tip(B_FULL, b.full, L"Teljes képernyő (F)");
    if (b.more.w > 0) {
      button(B_NEW, b.more, L"", Style::Ghost, true, Icon::Plus);
      tip(B_NEW, b.more, L"Új ablak – még egy szoba nézése (Ctrl+N)");
    }
    button(B_CHAT, b.chat, L"", g.chatOpen ? Style::Secondary : Style::Ghost, true, Icon::Chat);
    tip(B_CHAT, b.chat, g.chatOpen ? L"Chat bezárása (C)" : L"Chat (C)");
    if (b.control.w > 0) { // (what the control panel's first button does)
      const panel::Action& a = firstAction();
      button(B_CONTROL, b.control, toW(a.label), actionStyle(a.id));
      tip(B_CONTROL, b.control, a.id == "pair" ? L"Ezt az eszközt párosítja a géppel (a gép tulajdonosa engedélyezi; a szoba linkjével)"
                                    : L"Vissza a saját gépedre bármikor: bal Ctrl + bal Alt");
    }
    if (b.screen.w > 0) {
      button(B_SCREEN, b.screen, std::to_wstring(g.viewScreen + 1) + L"/" + std::to_wstring(g.viewScreens), Style::Secondary, true, Icon::Monitor);
      tip(B_SCREEN, b.screen, L"A gép " + std::to_wstring(g.viewScreen + 1) + L". képernyőjét látod. Kattints a következőhöz.");
    }
    if (b.files.w > 0) {
      button(B_FILES, b.files, L"", g.files ? Style::Secondary : Style::Ghost, true, Icon::Folder);
      tip(B_FILES, b.files, L"Fájlok a két gép között" + (g.filesNow.empty() ? L"" : L": " + toW(g.filesNow)) + L" (Ctrl+J)");
      if (g.filesRunning) c.fillCircle(b.files.right() - 5, b.files.y + 6, 4, cAccent); // (something is on its way)
    }
    if (g.unread > 0 && !g.chatOpen) { // what came while it was closed
      std::wstring n = g.unread > 99 ? L"99+" : std::to_wstring(g.unread);
      float bw = std::max(17.0f, c.measure(n, 10.5f, Bold) + 9);
      Rect badge{b.chat.right() - bw + 5, b.chat.y - 4, bw, 17};
      c.fillRound(badge, 8.5f, cAccent);
      c.text(n, badge, 10.5f, Bold, cOnAccent, Center);
    }
    // volume: the icon mutes, the bar sets it
    if (b.volume.w > 0) {
      hit(B_VOLUME, {b.volume.x - 8, 12, b.volume.w + 16, 28});
      float vol = A().to("vol", g.muted ? 0.0f : g.volume, 90);
      float vh = A().to(key("h", B_VOLUME), g.hover == B_VOLUME || g.draggingVolume ? 1.0f : 0.0f, 120);
      c.fillRound(b.volume, 2, rgb(0xFFFFFF, 0.18f));
      c.fillRound({b.volume.x, b.volume.y, std::max(4.0f, b.volume.w * vol), b.volume.h}, 2, cAccent);
      c.fillCircle(b.volume.x + b.volume.w * vol, b.volume.cy(), 6 + 1.2f * vh, cWhite);
    }
    button(B_MUTE, b.mute, L"", Style::Ghost, true, g.muted ? Icon::Mute : Icon::Volume);
    tip(B_MUTE, b.mute, g.muted ? L"Hang vissza (M)" : L"Némítás (M)");
    if (b.spatial.w > 0) {
      button(B_SPATIAL, b.spatial, L"", g.spatial ? Style::Secondary : Style::Ghost, true, Icon::Headphones);
      tip(B_SPATIAL, b.spatial, g.spatial ? L"Térhatású hang kikapcsolása (H)" : L"Térhatású hang fejhallgatóhoz (H)");
    }
    dot(b.textLeft + 4, barH / 2, g.picture ? cOk : cWarn);
    std::wstring head = roomkey::invitePass(g.watchRoom) ? std::wstring(L"Ideiglenes nézés") : L"Szoba: " + g.roomCode;
    const float hx = b.textLeft + 18, hw = std::min(c.measure(head, 13, Semibold), std::max(0.0f, b.textRight - hx));
    c.text(head, {hx, 0, hw + 2, barH}, 13, Semibold, cText);
    if (b.textRight - (hx + hw + 14) > 40) c.text(g.viewInfo, {hx + hw + 14, 0, b.textRight - (hx + hw + 14), barH}, 12, Regular, cMuted);
  }
  if (g.panelOpen) controlPanel({0, barH, kPanelW, H - barH});
  if (g.chatOpen) chatPanel({W - kChatW, barH, kChatW, H - barH});
  if (!g.picture || g.transitioning || !g.player || !g.player->hasPicture()) {
    float cy = barH + (H - barH) / 2, pad = std::min(40.0f, VW * 0.08f);
    spinner(VX + VW / 2, cy - 28, 15, cMuted);
    c.text(g.overlayText, {VX + pad, cy + 2, VW - 2 * pad, 80}, 14, Medium, withAlpha(cText, 0.9f), Center, false, true);
  }
  return H;
}

/** The About window, like a Mac's: the icon, the name, the version (build), the copyright; updates
 *  and the site under them. */
void drawAboutWindow(float W, float H) {
  Canvas& c = C();
  c.verticalGradient({0, 0, W, H}, cWin1, cWin2);
  float y = 26;
  c.appIcon({std::floor(W / 2 - 38), y, 76, 76});
  y += 76 + 16;
  c.text(kAppName, {0, y, W, 24}, 17, Bold, cWhite, Center);
  y += 26;
  c.text(kTestBuild ? L"Forrás: " + (*kSource ? widen(kSource) : std::wstring(L"nincs megadva")) : std::wstring(L"Verzió ") + kVersion + L" (" + kBuild + L")",
         {0, y, W, 18}, 12, Regular, cMuted, Center);
  y += 30;
  float th = 0;
  c.measure(kCopyright, 11.5f, Regular, W - 56, &th);
  c.text(kCopyright, {28, y, W - 56, th + 4}, 11.5f, Regular, cFaint, Center, false, true);
  y += th + 22;
  Rect r{std::floor(W / 2 - 105), y, 210, 30};
  if (kTestBuild) {
    c.text(L"Tesztváltozat – nem frissíti magát", r, 12.5f, Regular, cMuted, Center);
  } else if (g.updating && g.updateProgress >= 0) {
    float k = A().to("updateBar", float(g.updateProgress) / 100.0f, 250);
    c.fillRound(r, r.h / 2, rgb(0xFFFFFF, 0.12f));
    c.fillRound({r.x, r.y, std::max(r.h, r.w * k), r.h}, r.h / 2, cAccent);
    c.text(L"Letöltés… " + std::to_wstring(g.updateProgress) + L"%", r, 12.5f, Semibold, cWhite, Center);
  } else if (!g.update.version.empty()) {
    button(B_UPDATE, r, g.updating ? L"Telepítés…" : L"Frissítés: " + toW(g.update.version), Style::Primary, true, Icon::Download, !g.updating);
  } else {
    button(B_CHECK, r, g.checking ? L"Keresés…" : L"Frissítések keresése", Style::Secondary, true, Icon::Refresh, !g.checking);
  }
  y += 30 + 10;
  c.text(g.updateNote, {0, y, W, 18}, 12, Regular, g.update.version.empty() ? cMuted : cOk, Center);
  y += 24;
  button(B_SITE, {std::floor(W / 2 - 70), y, 140, 28}, SS_PICK(L"mozizas.hu", L"Tesztoldal"), Style::Ghost, true, Icon::Link);
  y += 40;
  const wchar_t* credits = L"NVIDIA Video Codec SDK (MIT)";
  c.measure(credits, 10.5f, Regular, W - 40, &th);
  c.text(credits, {20, y, W - 40, th + 4}, 10.5f, Regular, cFaint, Center, false, true);
}

float drawScreen(Screen s, float W, float H) {
  switch (s) {
    case Screen::Home: return g.drawHome(W);
    case Screen::Hosting: return g.drawHosting(W);
    case Screen::Viewing: return drawViewing(W, H);
  }
  return H;
}

/* ------------------------------------------------ the window: as tall as what it shows (as the Mac's) */

const UINT WM_FIT = WM_APP + 5;

/** The compact window to the size of its content: its top centre stays (or goes back where it was
 *  before watching), and it stays on the screen. */
void fitWindow() {
  if (g.screen == Screen::Viewing || g.fullscreen || IsIconic(g.wnd) || IsZoomed(g.wnd)) return;
  RECT want{0, 0, px(Shell::widthOf(g.screen)), px(g.windowHeight())};
  AdjustWindowRectExForDpi(&want, DWORD(GetWindowLongPtrW(g.wnd, GWL_STYLE)), FALSE, DWORD(GetWindowLongPtrW(g.wnd, GWL_EXSTYLE)), g.dpi);
  int w = want.right - want.left, h = want.bottom - want.top;
  RECT cur;
  GetWindowRect(g.wnd, &cur);
  POINT top = g.anchored ? g.anchor : POINT{(cur.left + cur.right) / 2, cur.top};
  g.anchored = false;
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromPoint(top, MONITOR_DEFAULTTONEAREST), &mi);
  const RECT& wa = mi.rcWork;
  w = std::min<int>(w, wa.right - wa.left);
  h = std::min<int>(h, wa.bottom - wa.top);
  int x = std::clamp<int>(top.x - w / 2, wa.left, wa.right - w), y = std::clamp<int>(top.y, wa.top, wa.bottom - h);
  if (x == cur.left && y == cur.top && w == cur.right - cur.left && h == cur.bottom - cur.top) return;
  SetWindowPos(g.wnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

/** Watching: a large window that can be resized (as last time, or 16:9 on most of the screen). */
void enterViewerWindow() {
  RECT wr;
  GetWindowRect(g.wnd, &wr);
  g.anchor = {(wr.left + wr.right) / 2, wr.top};
  g.anchored = true;
  SetWindowLongPtrW(g.wnd, GWL_STYLE, GetWindowLongPtrW(g.wnd, GWL_STYLE) | WS_THICKFRAME | WS_MAXIMIZEBOX);
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(g.wnd, MONITOR_DEFAULTTONEAREST), &mi);
  const RECT& wa = mi.rcWork;
  int maxW = wa.right - wa.left, maxH = wa.bottom - wa.top;
  int w = int(loadDword(L"ViewerW", 0)), h = int(loadDword(L"ViewerH", 0));
  if (w < px(640) || h < px(400) || w > maxW || h > maxH) {
    w = std::min(px(1280), maxW * 86 / 100);
    h = w * 9 / 16 + px(kBarH) + GetSystemMetricsForDpi(SM_CYCAPTION, g.dpi);
    if (h > maxH * 86 / 100) {
      h = maxH * 86 / 100;
      w = (h - px(kBarH)) * 16 / 9;
    }
  }
  int x = std::clamp<int>((wr.left + wr.right) / 2 - w / 2, wa.left, wa.right - w), y = std::clamp<int>((wr.top + wr.bottom) / 2 - h / 2, wa.top, wa.bottom - h);
  SetWindowPos(g.wnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_FRAMECHANGED);
  if (loadDword(L"ViewerMax", 0)) ShowWindow(g.wnd, SW_MAXIMIZE);
}

/** Back from watching: the viewer's size is kept for next time, the window compact again. */
void leaveViewerWindow() {
  bool zoomed = IsZoomed(g.wnd) != FALSE;
  saveDword(L"ViewerMax", zoomed);
  if (zoomed) ShowWindow(g.wnd, SW_RESTORE);
  RECT wr;
  GetWindowRect(g.wnd, &wr);
  saveDword(L"ViewerW", DWORD(wr.right - wr.left));
  saveDword(L"ViewerH", DWORD(wr.bottom - wr.top));
  SetWindowLongPtrW(g.wnd, GWL_STYLE, GetWindowLongPtrW(g.wnd, GWL_STYLE) & ~(WS_THICKFRAME | WS_MAXIMIZEBOX));
  SetWindowPos(g.wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

/* ------------------------------------------------ the Windows controls: where they are, when shown */

void placeChild(int id, HWND h, bool visible) {
  RECT want = {0, 0, 0, 0};
  auto it = g.fieldRects.find(id);
  if (visible && it != g.fieldRects.end()) {
    const Rect& r = it->second;
    TEXTMETRICW tm{};
    HDC dc = GetDC(h);
    HGDIOBJ old = SelectObject(dc, g.editFont);
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(h, dc);
    int x = px(r.x + 8), w = px(r.w - 16), eh = tm.tmHeight + 2;
    int y = px(r.y - g.scroll + r.h / 2) - eh / 2;
    want = {x, y, x + w, y + eh};
  }
  RECT& was = g.placed[id];
  if (visible && !EqualRect(&was, &want)) {
    was = want;
    SetWindowPos(h, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top, SWP_NOZORDER | SWP_NOACTIVATE);
  }
  if ((IsWindowVisible(h) != FALSE) != visible) ShowWindow(h, visible ? SW_SHOWNA : SW_HIDE);
}

/** A window of ours over the picture, shown: right above the app's window, wherever that one is – not in front of another app's. */
void placeOver(HWND h, int x, int y, int w, int tall) {
  const HWND above = GetWindow(g.wnd, GW_HWNDPREV);
  SetWindowPos(h, above && above != h ? above : HWND_TOP, x, y, w, tall, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW | (above == h ? SWP_NOZORDER : 0));
}

/** What it shows, its place (where that changes) and how much of it is seen, to Windows in one call. */
void updateOver(Over& o, POINT* at, double seen) {
  POINT from{};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, BYTE(240 * seen), AC_SRC_ALPHA};
  UpdateLayeredWindow(o.wnd, nullptr, at, &o.size, o.dc, &from, 0, &blend, ULW_ALPHA);
}

/** Puts one up at a point of the app's window, drawn into a bitmap first. (Drawn onto the window itself, the first picture
 *  of a new one was lost now and then, and a black box stayed there; and until its WM_PAINT got its turn it told what it had
 *  told before.) */
void showOver(Over& o, POINT at, int w, int tall, const std::function<void(Canvas&)>& draw) {
  if (!o.dc) o.dc = CreateCompatibleDC(nullptr);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -tall;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* pixels = nullptr;
  const HBITMAP picture = CreateDIBSection(o.dc, &bi, DIB_RGB_COLORS, &pixels, nullptr, 0);
  if (!picture) return;
  DeleteObject(SelectObject(o.dc, picture)); // (the one before)
  o.size = {w, tall};
  if (!o.canvas.begin(o.dc, w, tall, float(g.dpi))) return;
  draw(o.canvas);
  o.canvas.end();
  ClientToScreen(g.wnd, &at);
  updateOver(o, &at, 1);
  placeOver(o.wnd, at.x, at.y, w, tall);
  o.shownAt = nowMs();
  SetTimer(o.wnd, 1, 16, nullptr);
}

void hideOver(Over& o) {
  o.shownAt = 0;
  if (!o.wnd) return;
  KillTimer(o.wnd, 1);
  ShowWindow(o.wnd, SW_HIDE);
}

/** Up for its seconds, then out over half a second: asked by its timer, and with each frame of the app's window. */
void fadeOver(Over& o) {
  const double over = nowMs() - o.shownAt - o.stays;
  if (o.shownAt == 0 || over < 0) return;
  if (over < 500) updateOver(o, nullptr, 1 - over / 500);
  else hideOver(o);
}

/** The orange frame round the picture while the other computer is driven: a window of its own that lets every click
 *  through, so the picture is neither covered nor drawn smaller. Not over a game in full screen: there the picture
 *  may go to the display without Windows putting it together first, and anything over it would end that. */
void placeFrame() {
  const bool show = g.capturing && !(g.viewKind == "gaming" && g.fullscreen) && IsWindowVisible(g.video) && !IsIconic(g.wnd);
  if (!show) {
    if (g.frame && IsWindowVisible(g.frame)) ShowWindow(g.frame, SW_HIDE);
    g.framed = {};
    return;
  }
  if (!g.frame) {
    g.frame = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"SSFrame", L"", WS_POPUP, 0, 0, 10, 10, g.wnd, nullptr, g.inst, nullptr);
    if (!g.frame) return;
    SetLayeredWindowAttributes(g.frame, 0, 255, LWA_ALPHA);
  }
  RECT at;
  GetWindowRect(g.video, &at);
  if (!EqualRect(&at, &g.framed) || !IsWindowVisible(g.frame)) {
    g.framed = at;
    const int w = at.right - at.left, h = at.bottom - at.top, t = px(3);
    const int r = g.fullscreen || IsZoomed(g.wnd) ? 0 : px(16); // (Windows 11 rounds the window's corners)
    HRGN ring = CreateRoundRectRgn(0, 0, w + 1, h + 1, r, r), hole = CreateRoundRectRgn(t, t, w - t + 1, h - t + 1, std::max(0, r - 2 * t), std::max(0, r - 2 * t));
    CombineRgn(ring, ring, hole, RGN_DIFF);
    DeleteObject(hole);
    SetWindowRgn(g.frame, ring, TRUE); // (the window's own from now on)
    placeOver(g.frame, at.left, at.top, w, h);
    const RECT all{0, 0, w, h};
    HDC dc = GetDC(g.frame); // (its colour now, as showOver)
    FillRect(dc, &all, HBRUSH(GetClassLongPtrW(g.frame, GCLP_HBRBACKGROUND)));
    ReleaseDC(g.frame, dc);
  }
}

void updateChildren() {
  for (const auto& [id, h] : g.edits) placeChild(id, h, g.boxShown(id));
  // (the picture's window only once a frame is on it: before that a new swap chain shows whatever was there. A question is
  //  drawn on the app's window, under it: so it makes way meanwhile)
  const bool video = g.screen == Screen::Viewing && g.picture && !g.transitioning && !g.modal.open && g.player && g.player->hasPicture();
  if (video) {
    RECT rc;
    GetClientRect(g.wnd, &rc);
    const int left = g.panelOpen ? px(kPanelW) : 0, top = g.fullscreen ? 0 : px(kBarH);
    RECT want = {left, top, std::max<LONG>(left + 1, rc.right - (g.chatOpen ? px(kChatW) : 0)), std::max<LONG>(top + 1, rc.bottom)};
    RECT& was = g.placed[-1];
    if (!EqualRect(&was, &want)) {
      was = want;
      SetWindowPos(g.video, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top, SWP_NOZORDER | SWP_NOACTIVATE);
      if (g.player) g.player->resized();
    }
  }
  if ((IsWindowVisible(g.video) != FALSE) != video) {
    ShowWindow(g.video, video ? SW_SHOWNA : SW_HIDE);
    if (video) g.player->resized(); // (its last picture once more: a still screen may send no other for a while)
  }
  placeFrame();
}

/* ---- the text boxes, for the screens */

std::wstring App::boxText(int id) { return edit(id) ? getText(edit(id)) : L""; }

bool App::boxSecret(int id) { return edit(id) && SendMessageW(edit(id), EM_GETPASSWORDCHAR, 0, 0) != 0; }

void App::setBox(int id, const std::wstring& text) {
  if (HWND h = edit(id)) SetWindowTextW(h, text.c_str());
}

void App::cueBox(int id, const std::wstring& cue) {
  cues[id] = cue; // (the text box keeps a pointer to it)
  if (HWND h = edit(id)) SendMessageW(h, EM_SETCUEBANNER, TRUE, LPARAM(cues[id].c_str()));
}

void App::askBox(int id, const Box& box) {
  HWND h = edit(id);
  if (!h) return;
  const LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE), numbers = ES_NUMBER;
  SetWindowLongPtrW(h, GWL_STYLE, box.kind == Typed::Number ? style | numbers : style & ~numbers);
  SendMessageW(h, EM_SETPASSWORDCHAR, box.kind == Typed::Secret ? 0x25CF : 0, 0); // (●)
  SendMessageW(h, EM_LIMITTEXT, box.kind == Typed::Number ? 12 : box.kind == Typed::Secret ? 128 : 300, 0);
  cueBox(id, box.cue);
  SetWindowTextW(h, box.text.c_str());
}

void App::focusBox(int id) {
  if (id == ID_NONE) {
    SetFocus(wnd);
  } else if (HWND h = edit(id)) {
    SetFocus(h);
    SendMessageW(h, EM_SETSEL, 0, -1);
  }
}

void App::placeBoxes() { updateChildren(); }

/* ---- the window, for the screens */

/** After something that changes the layout (a tab, an error, a viewer): measured and fitted now. */
void App::relayout() {
  if (screen != Screen::Viewing) {
    contentHeight = heightOf(screen);
    fitWindow();
  }
  animate();
}

/** Frames keep coming while something moves: each asked for by a timer, never by the one before it. (A window that asks for
 *  its next paint while it paints always has one due, and Windows hands out no timer of any window of ours before that: the
 *  seconds of a wait, the search in „Fájlok”, a note's end all stood still until the movement was over.) */
void App::keepFrames() {
  if (animTimer) return;
  animTimer = true;
  SetTimer(wnd, TIMER_ANIM, 15, nullptr);
}

void App::animate() {
  keepFrames();
  invalidate();
}

void App::show(Screen s) {
  if (s == screen) return;
  stopLocalMouse();
  const bool fromViewer = screen == Screen::Viewing;
  prev = screen;
  screen = s;
  transitioning = true;
  transitionStart = nowMs();
  scroll = scrollTarget = 0;
  anim.set("scroll", 0);
  hover = pressed = resting = ID_NONE;
  if (s == Screen::Viewing) {
    enterViewerWindow();
  } else {
    if (fromViewer) leaveViewerWindow();
    contentHeight = heightOf(s);
    fitWindow();
  }
  updateChildren();
  if (s != Screen::Home) SetFocus(wnd);
  animate();
}

/** The title (on the taskbar, Alt+Tab): which room this window shows. */
void App::setTitle(const std::wstring& what) { SetWindowTextW(wnd, what.empty() ? kAppName : (what + L" – " + kAppName).c_str()); }

/** The taskbar button blinks until the window is looked at. */
void App::flash() {
  if (GetForegroundWindow() == wnd) return;
  FLASHWINFO f{sizeof f, wnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
  FlashWindowEx(&f);
}

/** What is pressed now is for the question, not for the other computer; nothing lies over it. */
void App::questionOpens() {
  if (mouse.mode == MouseMode::Probe) stopLocalMouse();
  stopCapture(panel::Stop::Button);
  hidePop();
  hideNote();
}

void App::paneLeft() {
  if (screen == Screen::Home) stopLocalMouse(); // (the mouse trial is of the pane it was started in)
}

int App::menu(const std::vector<MenuItem>& items, int under) {
  Rect r{};
  const auto at = controlRects.find(under);
  if (at != controlRects.end()) r = at->second.offset(0, -scroll);
  POINT p{px(r.x), px(r.bottom() + 3)};
  ClientToScreen(wnd, &p);
  pressed = hover = resting = ID_NONE;
  animate();
  return openMenu(wnd, items, p);
}

/* ------------------------------------------------ painting */

void paint() {
  Canvas& c = C();
  if (!c.begin(g.wnd, float(g.dpi))) return;
  A().frame(nowMs());
  g.clearPlaces();
  g.chatList = g.panelList = {};
  float W = c.width(), H = c.height();
  float t = 1;
  if (g.transitioning) {
    t = easeOut(float((A().now() - g.transitionStart) / 240.0));
    if (t >= 1.0f) g.transitioning = false;
  }
  if (g.screen == Screen::Viewing && !g.transitioning) c.clear(rgb(0x000000));
  else c.verticalGradient({0, 0, W, H}, cWin1, cWin2);
  if (g.transitioning) {
    // the screens cross-fade: the old one rises and fades, the new one comes up
    c.pushAlpha(1 - t);
    c.pushScale(1 - 0.03f * t, W / 2, H / 2);
    c.pushTranslate(0, -10 * t);
    drawScreen(g.prev, W, H);
    c.popTranslate();
    c.popScale();
    c.popAlpha();
    c.pushAlpha(t);
    c.pushScale(1 + 0.025f * (1 - t), W / 2, H / 2);
    c.pushTranslate(0, 12 * (1 - t));
    g.contentHeight = drawScreen(g.screen, W, H);
    c.popTranslate();
    c.popScale();
    c.popAlpha();
    A().keepGoing();
  } else {
    // the scroll position (when the content is taller than the screen): eased, kept within it
    float maxScroll = std::max(0.0f, g.contentHeight - H);
    g.scrollTarget = std::clamp(g.scrollTarget, 0.0f, maxScroll);
    g.scroll = A().to("scroll", g.scrollTarget, 120);
    c.pushTranslate(0, -g.scroll);
    g.contentHeight = drawScreen(g.screen, W, H);
    c.popTranslate();
    if (g.screen != Screen::Viewing) g.scrolled(g.scroll);
  }
  g.drawModal(W, H);
  drawTip(W, H);
  if (g.screen == Screen::Viewing && g.picture && g.player && !g.player->hasPicture()) A().keepGoing(); // until the first frame shows
  c.end();
  updateChildren();
  // the compact window follows its content (once the cross-fade is over)
  if (!g.transitioning && g.screen != Screen::Viewing && !g.fitPosted && (std::fabs(g.windowHeight() - H) > 0.75f || std::fabs(Shell::widthOf(g.screen) - W) > 0.75f)) {
    g.fitPosted = true;
    PostMessageW(g.wnd, WM_FIT, 0, 0);
  }
  if (A().active()) {
    g.keepFrames();
  } else if (g.animTimer) {
    KillTimer(g.wnd, TIMER_ANIM);
    g.animTimer = false;
  }
  fadeOver(g.pop);
  fadeOver(g.note);
}

/* ------------------------------------------------ more windows: each its own process, a little offset */

/** Another window (to watch one more room – on its Szobák tab): this program once more, near this window.
 *  `restore`: that window goes back into this kept room. */
void newWindow(bool watch = true, const std::string& restore = "", const std::string& desktop = "") {
  // (a computer's key comes from the server: only what cannot end an argument goes on the command line)
  if (desktop.size() > 200 || !std::all_of(desktop.begin(), desktop.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '+' || c == '/' || c == '=' || c == '.'; })) return;
  wchar_t exe[MAX_PATH];
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
  RECT wr;
  GetWindowRect(g.wnd, &wr);
  std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --from " + std::to_wstring(wr.left) + L" " + std::to_wstring(wr.top) + (watch ? L" --watch" : L"");
  if (!restore.empty()) cmd += L" --restore " + widen(restore);
  if (!desktop.empty()) cmd += L" --desktop " + widen(desktop);
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

/** The other Zeylu windows (other processes of this program). */
std::vector<HWND> otherWindows() {
  std::vector<HWND> out;
  EnumWindows(
      [](HWND h, LPARAM lp) -> BOOL {
        wchar_t cls[32];
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() && GetClassNameW(h, cls, 32) && std::wstring(cls) == kWindowClass) reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
        return TRUE;
      },
      LPARAM(&out));
  return out;
}

/** The taskbar button's menu (right click): Új ablak. */
void setJumpList() {
  using Microsoft::WRL::ComPtr;
  wchar_t exe[MAX_PATH];
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
  ComPtr<ICustomDestinationList> list;
  ComPtr<IObjectCollection> tasks;
  ComPtr<IShellLinkW> link;
  ComPtr<IPropertyStore> props;
  ComPtr<IObjectArray> removed, array;
  UINT slots = 0;
  if (FAILED(CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list))) ||
      FAILED(CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tasks))) ||
      FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&props)) ||
      FAILED(list->BeginList(&slots, IID_PPV_ARGS(&removed))))
    return;
  link->SetPath(exe);
  link->SetArguments(L"--watch");
  link->SetIconLocation(exe, 0);
  link->SetDescription(L"Még egy ablak – például egy másik szoba nézéséhez");
  // the task's name (PKEY_Title)
  const PROPERTYKEY title = {{0xF29F85E0, 0x4FF9, 0x1068, {0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9}}, 2};
  PROPVARIANT v;
  PropVariantInit(&v);
  v.vt = VT_LPWSTR;
  const wchar_t* name = L"Új ablak";
  size_t bytes = (wcslen(name) + 1) * sizeof(wchar_t);
  v.pwszVal = static_cast<wchar_t*>(CoTaskMemAlloc(bytes));
  if (!v.pwszVal) return;
  std::memcpy(v.pwszVal, name, bytes);
  props->SetValue(title, v);
  props->Commit();
  PropVariantClear(&v);
  if (SUCCEEDED(tasks->AddObject(link.Get())) && SUCCEEDED(tasks.As(&array)) && SUCCEEDED(list->AddUserTasks(array.Get()))) list->CommitList();
  else list->AbortList();
}

/** With the panel closed: the newest message over the picture's bottom left for a few seconds. */
void hidePop() { hideOver(g.pop); }

void showPop(const ChatLine& m) {
  if (IsIconic(g.wnd)) return;
  if (!g.pop.wnd) g.pop.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"SSChatPop", L"", WS_POPUP, 0, 0, 10, 10, g.wnd, nullptr, g.inst, nullptr);
  if (!g.pop.wnd) return;
  // as wide as it needs (at most 380), the text wrapped under the name
  Canvas& fonts = g.pop.canvas;
  float w = std::min(380.0f, std::max(fonts.measure(m.text, 13.5f, Regular), fonts.measure(m.name, 12.5f, Semibold)) + 30), th = 0;
  fonts.measure(m.text, 13.5f, Regular, w - 28, &th);
  RECT rc;
  GetClientRect(g.wnd, &rc);
  int pw = px(w), ph = px(th + 40);
  showOver(g.pop, {(g.panelOpen ? px(kPanelW) : 0) + px(16), rc.bottom - px(18) - ph}, pw, ph, [&m](Canvas& c) {
    const float W = c.width(), H = c.height();
    c.fillRound({0, 0, W, H}, 10, rgb(0x1E1E23));
    c.strokeRound({0, 0, W, H}, 10, rgb(0xFFFFFF, 0.14f), 1);
    c.text(m.name, {14, 9, W - 28, 18}, 12.5f, Semibold, m.host ? cAccent : nameColor(m.from));
    c.text(m.text, {14, 28, W - 28, H - 34}, 13.5f, Regular, cText, Left, false, true);
  });
}

LRESULT CALLBACK popProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

/* ------------------------------------------------ the control panel (what it does) */

/** Over the top of the picture for a few seconds (only to read: the clicks go through it) … */
void hideNote() { hideOver(g.note); }

void showNote(const std::wstring& title, const std::wstring& sub, const Color& ink, Icon icon, int seconds = 6) {
  if (IsIconic(g.wnd) || g.screen != Screen::Viewing) return;
  g.noteOfWay = false;
  g.note.stays = seconds * 1000.0;
  if (!g.note.wnd)
    g.note.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"SSNote", L"", WS_POPUP, 0, 0, 10, 10, g.wnd, nullptr, g.inst, nullptr);
  if (!g.note.wnd) return;
  RECT rc;
  GetClientRect(g.wnd, &rc);
  const float left = g.panelOpen ? kPanelW : 0, room = dip(rc.right) - left - (g.chatOpen ? kChatW : 0);
  Canvas& fonts = g.note.canvas;
  const float most = std::clamp(room - 24 - 72, 120.0f, 440.0f);
  float th = 0, sh = 0;
  const float tw = fonts.measure(title, 14, Semibold, most, &th), sw = fonts.measure(sub, 12, Regular, most, &sh);
  const int w = px(std::ceil(std::min(most, std::max(tw, sw))) + 72), h = px(std::ceil(th + sh) + 2 + 22);
  showOver(g.note, {px(left + room / 2) - w / 2, (g.fullscreen ? 0 : px(kBarH)) + px(16)}, w, h, [&](Canvas& c) {
    const float W = c.width(), H = c.height();
    c.fillRound({0, 0, W, H}, 16, rgb(0x1E1E23));
    c.strokeRound({0, 0, W, H}, 16, withAlpha(ink, 0.6f), 1);
    c.icon(icon, 28, H / 2, 24, ink, 1.9f);
    c.text(title, {50, 11, W - 70, th + 2}, 14, Semibold, ink, Left, false, true);
    c.text(sub, {50, 11 + th + 2, W - 70, H - th - 20}, 12, Regular, cText, Left, false, true);
  });
}

/** … the last switch. */
void showNote() {
  const panel::Tone tone = g.panelView.tone;
  showNote(toW(g.panelView.title), toW(g.panelState.switchText()), toneColor(tone), tone == panel::Tone::Remote ? Icon::Monitor : Icon::Laptop);
}

LRESULT CALLBACK noteProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_TIMER:
      fadeOver(g.note);
      return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    default: return DefWindowProcW(h, msg, wp, lp);
  }
}

/** What the account's list knows of the computer that shares the room watched (its name, its system). */
std::string remoteKnown(const char* what) {
  const Json* c = home::computerWatched(g.account, roomcode::only(g.watchRoom), g.filesHost);
  return c ? (*c)[what].str("") : "";
}

/** … and what it runs: it told that itself, where it lets this device in. */
std::string remoteOs() {
  const std::string os = g.filesThere["os"].str("");
  return os.empty() ? remoteKnown("os") : os;
}

/** Is a game controller connected to this PC? Asked every few seconds; while capturing its own reader knows. */
void refreshPad(bool now = false) {
  if (!panel::controlKind(g.viewKind)) return;
  if (g.pads) { // (its first round of asking takes a moment)
    if (nowMs() - g.padCheckedAt > 1000) g.padHere = g.pads->connected() != 0;
    return;
  }
  if (g.capturing || (!now && nowMs() - g.padCheckedAt < 3000)) return;
  g.padCheckedAt = nowMs();
  g.padHere = PadReader::any();
}

panel::Input panelInput() {
  const bool gaming = g.viewKind == "gaming";
  panel::Input in;
  in.kind = g.inRoom ? g.viewKind : "";
  in.keys = "bal Ctrl + bal Alt";
  in.remote = remoteKnown("name");
  in.picture = g.picture;
  in.pictureText = g.picture ? g.pictureText : narrow(g.overlayText.c_str());
  in.delayMs = g.pictureDelay;
  in.wayMs = g.pictureWay;
  in.window = !g.fullscreen;
  sound::Here heard;
  heard.since = g.soundSince;
  heard.muted = in.muted = g.muted || g.volume <= 0;
  heard.source = g.soundFrom;
  if (g.audioOut) {
    heard.flow = g.audioOut->flow();
    heard.output = g.audioOut->output();
  }
  in.sound = sound::tell(heard, sound::nowMs());
  in.unpaired = g.unpaired;
  in.known = !g.filesHost.empty();
  in.start = !g.filesHost.empty() && remoteOs() == "windows";
  in.waiting = g.unpaired && home::waitsForYes(g.account, roomcode::only(g.watchRoom));
  in.control = g.viewControl;
  in.note = g.controlNote;
  in.capturing = g.capturing;
  in.mouseText = gaming ? "Nyers jel, gyorsítás nélkül" : "A mutató helye a képen";
  in.keyboardText = "Nyers jel";
  in.pad = g.padHere;
  in.remotePads = g.viewPads;
  if (!g.filesHost.empty()) {
    const bool on = g.filesThere["files"].b(false);
    in.files = !g.filesThere.isObject() ? "offline" : on && !g.filesThere["places"].size() ? "none" : on ? "on" : g.filesThere["why"].str("offline");
    in.filesText = in.files == "on" ? g.filesNow : filewords::noFiles(in.files);
  }
  in.guest = g.guest;
  in.guestUntil = g.guestUntil;
  in.user = g.account.isObject() ? g.account["user"].str("") : "";
  return in;
}

/** What changed goes into the panel and its log, the bar's button, the frame, the note over the picture. */
void updatePanel() {
  if (g.screen != Screen::Viewing) return;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  const panel::Input in = panelInput();
  if (g.inRoom) {
    g.panelState.update(in, now);
    g.panelView = g.panelState.view();
  } else {
    g.panelView = g.panelState.describe(in, now);
  }
  if (g.panelLogRevision != g.panelState.revision()) {
    g.panelLogRevision = g.panelState.revision();
    g.panelLog.clear();
    for (const panel::Entry& e : g.panelState.log()) {
      PanelLine l;
      l.time = toW(panel::clockText(e.at));
      l.text = toW(e.text);
      l.detail = toW(e.detail);
      l.tone = e.tone;
      g.panelLog.push_back(l);
    }
  }
  placeFrame();
  if (g.panelState.switches() != g.noteSwitch) {
    g.noteSwitch = g.panelState.switches();
    if (g.noteSwitch) showNote();
  }
  invalidate();
}

/** The picture gets narrower or wider: drawn and placed at once. */
void panelsMoved() {
  hideNote();
  g.placed.erase(-1);
  invalidate();
  UpdateWindow(g.wnd);
  g.animate();
}

/** Both side panels only where the picture keeps a usable width: one of them makes way (until it is opened again). */
void keepPictureWide(bool panelStays) {
  RECT rc;
  GetClientRect(g.wnd, &rc);
  if (!g.panelOpen || !g.chatOpen || dip(rc.right) - kPanelW - kChatW >= kMinPictureW) return;
  (panelStays ? g.chatOpen : g.panelOpen) = false;
}

/** The control panel on or off; kept for the rooms to control and for those to watch apart. */
void setPanelOpen(bool open) {
  if (g.screen != Screen::Viewing) return;
  saveDword(panel::controlKind(g.viewKind) ? L"PanelOpenControl" : L"PanelOpenWatch", open);
  g.panelOpen = open;
  if (open) {
    keepPictureWide(true);
    hidePop();
    updatePanel();
  }
  panelsMoved();
}

/** The viewer's chat panel on or off (kept); open, it is ready to type in. */
void setChatOpen(bool open, bool focus = true) {
  g.chatOpen = open;
  saveDword(L"ChatOpen", open);
  if (open) {
    g.unread = 0;
    g.chatBackTarget = 0;
    hidePop();
    keepPictureWide(false);
  }
  panelsMoved();
  if (open && focus) SetFocus(g.edit(ID_CHAT));
  else if (!open) SetFocus(g.wnd);
}

/** The name in the chat: kept, and told to the room (empty: the server's – Megosztó, Néző 3…). */
void commitName() {
  std::wstring n = getText(g.edit(ID_NAME));
  size_t a = n.find_first_not_of(L" \t"), b = n.find_last_not_of(L" \t");
  n = a == std::wstring::npos ? L"" : n.substr(a, std::min<size_t>(b - a + 1, 24));
  if (n == loadString(L"ChatName")) return;
  saveString(L"ChatName", n);
  if (g.engine && !n.empty()) g.engine->setName(narrow(n.c_str()));
}

EngineCallbacks callbacks(int session) {
  EngineCallbacks cb;
  HWND wnd = g.wnd;
  cb.event = [wnd, session](const Json& e) { PostMessageW(wnd, WM_ENGINE, WPARAM(session), LPARAM(new std::string(e.dump()))); };
  return cb;
}

/** Why the picture did not start, in words where the person can do something about it (else the code). */
std::string hostErrorText(const std::string& code) {
  if (code == "hdr-display")
    return "a kijelzőn be van kapcsolva a HDR. A megosztás egyelőre csak SDR képet visz veszteségmentesen: kapcsold ki "
           "a HDR-t (Gépház → Rendszer → Kijelző → HDR használata), és indítsd újra a megosztást.";
  if (code == "lossless-frame-too-large")
    return "a képernyő túl nagy a veszteségmentes képhez (legfeljebb kb. 16 millió pixel): válassz egy H.265-ös minőséget "
           "(pl. 4K · 60 FPS).";
  if (code == "hevc-encoder-unavailable")
    return "ezen a gépen nem indul H.265 kódoló. Frissítsd a videokártya illesztőprogramját, vagy válaszd a veszteségmentes "
           "minőséget (Eredeti RGB).";
  if (code == "hevc-encode-failed") return "a H.265 kódoló leállt. Indítsd újra a megosztást.";
  return code;
}

/** This window's room into the registry – and again now and then (how fresh it is says whether the
 *  server still keeps it). */
void App::rememberRoom(const std::string& code, bool host, const std::string& token) {
  if (!savedCode.empty() && savedCode != code) forgetRoom(savedCode);
  savedCode = code;
  savedHost = host;
  savedToken = token;
  savedAt = nowMs();
  saveRoom(code, host, token);
}

/** Done with the room (ended, left): the app does not go back into it. */
void App::forgetSaved() {
  forgetRoom(savedCode);
  savedCode.clear();
  savedToken.clear();
  restoring = false;
}

void App::endSession() {
  stopLocalMouse();
  mousePriority = false;
  session++;
  hidePop();
  if (host) host->stop();       // no more frames to the engine
  if (player) player->detach(); // its decoding thread calls the engine no more
  stopCapture(panel::Stop::Left);
  engine.reset();               // says goodbye to the server; no more callbacks after this
  injector.reset();             // (after the engine: it lets go of what it held there first)
  refusedSeen = 0;
  refusedAt = -1e9;
  controlId.clear();
  controlBy.clear();
  pairingUntil = 0;
  inputRefused = dismissing = keptRoom = fullWhenPicture = false;
  hostedCode.clear();
  invites = Json::array();
  inviteOnly = false;
  dropRequests(); // (nobody is left to answer)
  viewKind = "screen";
  viewControl = "off";
  viewPads = viewScreen = 0;
  viewScreens = 1;
  controlNote.clear();
  host.reset();
  player.reset();
  audioOut.reset();
  picture = false;
  // what the control panel told was this room's
  inRoom = guest = unpaired = pairWhenIn = accessAsked = false;
  guestUntil = 0;
  pictureText.clear();
  pictureDelay = -1;
  soundSince = 0;
  soundFrom = {};
  endFiles();
  panelState.clear();
  noteSwitch = 0;
  panelScroll = panelScrollTarget = 0;
  hideNote();
  placeFrame();
}

/* ------------------------------------------------ the account's connection (what comes of it: Shell::accountEvent) */

/** The app's own connection for the account: this computer is one of its devices. */
void startAccount() {
  if (g.accountEngine) return;
  EngineConfig cfg;
  cfg.server = g.server;
  cfg.webSocket = openAppWebSocket;
  introduce(cfg, true);
  EngineCallbacks cb;
  HWND wnd = g.wnd;
  const int run = ++g.accountRun;
  cb.event = [wnd, run](const Json& e) { PostMessageW(wnd, WM_ACCOUNT, WPARAM(run), LPARAM(new std::string(e.dump()))); };
  g.accountEngine.reset(new Engine(cfg, cb));
}

void App::sendAccount(const Json& m) {
  if (shots) return; // (the trial of the screens asks no server)
  startAccount();
  accountEngine->account(m);
}

void App::dropAccount() {
  ++accountRun;
  accountEngine.reset();
}

/* ------------------------------------------------ sharing, watching */

/** Sharing, as the account that is signed in; `code` / `token`: going back into that room (kept by the server for its
 *  sharer: the same code and link). */
void App::startSharing(const std::string& code, const std::string& token) {
  if (!account.isObject()) return; // (the gate)
  std::string resumeAt = code, resumeWith = token; // (copies: ending the session before may change where they came from)
  if (monitor < 0 || monitor >= int(monitors.size())) {
    if (!resumeAt.empty()) forgetSaved();
    setError(shareErr, L"Nem találok képernyőt.", "shareErr");
    return;
  }
  saveDword(L"Quality4", DWORD(quality));
  saveDword(L"Lossless", lossless);
  saveDword(L"Monitor", DWORD(monitor));
  saveDword(L"Audio", audio);
  saveDword(L"Permanent", permanent);
  saveDword(L"Kind", DWORD(kind));
  // the permanent room this computer made: taken back (unticked: once more, and it becomes a normal room)
  const std::string kept = narrow(loadString(permanentRoomKey()));
  const size_t semi = kept.find(';');
  if (resumeAt.empty() && semi != std::string::npos) {
    resumeAt = kept.substr(0, semi);
    resumeWith = kept.substr(semi + 1);
  }
  if (!permanent) saveString(permanentRoomKey(), L"");
  shareErr.clear();
  endSession();
  const int run = ++session;
  EngineConfig cfg;
  cfg.server = server;
  cfg.webSocket = openAppWebSocket;
  // the room is the account's – this computer's, listed under Szobák with it
  cfg.accountToken = narrow(loadSecret(L"AccountToken"));
  introduce(cfg, false);
  const Quality& q = currentQuality();
  cfg.hevcDecode = VideoPlayer::hevcSupported();
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  cfg.losslessVideo = q.lossless;
  cfg.hardware = false;
  cfg.encoderName = q.lossless ? "SLP1 RGB lossless" : "H.265 HEVC";
  EngineCallbacks cb = callbacks(run);
  showHid = false;
  refreshLocalHid();
  cfg.sessionType = sessionType();
  shared = monitors[size_t(monitor)];
  const RECT screenAt = shared.rect;
  if (controlSession(sessionType())) {
    // remote desktop, a remote game: this computer's device key; who comes in – the devices paired with it, and the
    // account's approved ones where its owner chose so –, and whether they control it without a question each time. Their
    // input is pressed here
    cfg.device = deviceIdentity();
    cfg.pairedDevice = [](const std::string& pub) { return pairedName(kPairedKey, pub); };
    cfg.ownDevices = ownDevicesComeIn();
    cfg.unattendedControl = number(L"AgentUnattended", 1) != 0;
    injector.reset(new Injector(screenAt));
    Injector* to = injector.get();
    cb.input = [to](const input::Event& e) { to->apply(e); };
    cb.inputPads = [to] { return to->prepare(); }; // (the virtual devices, where installed)
    cb.keyRepeat = [] { return Injector::keyRepeat(); };
    cb.doubleClick = [] { return int(GetDoubleClickTime()); };
    cfg.textInput = true;
  }
  // the pipeline exists before the engine can call it
  auto pipe = std::make_shared<HostPipeline*>(nullptr);
  cb.streaming = [pipe](bool on) { if (*pipe) (*pipe)->setStreaming(on); };
  cb.keyframe = [pipe] { if (*pipe) (*pipe)->keyframe(); };
  cb.bitrate = [pipe](double bps) { if (*pipe) (*pipe)->setBitrate(bps); };
  engine.reset(new Engine(cfg, cb));
  host.reset(new HostPipeline(*engine));
  *pipe = host.get();
  HostPipeline::Options o;
  o.monitor = screenAt;
  o.maxWidth = q.w;
  o.maxHeight = q.h;
  o.fps = q.fps;
  o.audio = audio;
  o.lossless = q.lossless;
  host->start(o);
  live = true;
  viewers = Json::array();
  roomCode.clear();
  roomLink.clear();
  statusText = L"Kapcsolódás a szerverhez…";
  statusKind.clear();
  info.clear();
  setTitle(L"Megosztás");
  resetChat();
  show(Screen::Hosting);
  engine->setName(narrow(loadString(L"ChatName")));
  engine->setRoomOptions(permanent, ""); // (no entry password, and the one from before goes: accounts and invitations now)
  engine->host("", resumeAt, resumeWith);
}

/** Files between two of the account's computers, and their own start. asks: this one's user may copy from here, too (the program
 *  in the background only does what its owner's other devices ask for). What it tells goes to that window, as text. notes: the
 *  folder where it keeps what it is doing. machine: this computer, where its owner's devices may start it again. */
std::shared_ptr<Exchange> makeExchange(bool asks, HWND to, UINT message, const std::string& notes, power::Machine machine = {}) {
  files::Setup s;
  s.notes = notes;
  s.os = "windows";
  s.name = computerName();
  s.asks = asks;
  power::Setup start;
  start.machine = std::move(machine);
  return std::make_shared<Exchange>(s, [to, message](const Json& e) {
    auto* text = new std::string(e.dump());
    if (!PostMessageW(to, message, 0, LPARAM(text))) delete text;
  }, clip::Setup{}, std::move(start));
}

/** The always-available one's service, as the look-up of this computer has it (common/power_rules.h). */
std::string serviceNow() {
  const svc::State s = svc::query();
  return s == svc::State::Running || s == svc::State::Starting ? "running" : s == svc::State::NotInstalled ? "none" : s == svc::State::Unknown ? "" : "stopped";
}

/** This window's, from the first time on that it is needed. */
std::shared_ptr<Exchange> App::exchangeNow() {
  if (!exchange) exchange = makeExchange(true, wnd, WM_FILES, shots ? "" : filesNotes());
  return exchange;
}

/** Whatever watches: this window with its picture, and the quiet connections of „Indítás és BIOS”. */
EngineConfig App::watching() {
  EngineConfig cfg;
  cfg.server = server;
  cfg.webSocket = openAppWebSocket;
  cfg.accountToken = narrow(loadSecret(L"AccountToken")); // (an account's control room lets in its own devices)
  cfg.hevcDecode = VideoPlayer::hevcSupported();
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  // the room decides whether it is a control room; there only our paired computers (and pairing with the link) – or the
  // account's own, where both are approved ones and that computer wants them
  cfg.followRoomKind = true;
  cfg.device = deviceIdentity();
  cfg.ownDevices = true;
  cfg.pairedDevice = [](const std::string& pub) { return pairedName(kComputersKey, pub); };
  cfg.exchange = exchangeNow(); // (files and its own start, in a control session)
  return cfg;
}

/** Into a room: only to watch it, or asking for control at once; `full`: over the whole screen, once its picture is here. */
void App::watch(const std::string& given, bool control, bool full) {
  const std::string room = given; // (a copy: ending the session before may change where it came from)
  if (room.size() < 4) return;
  joinErr.clear();
  endSession();
  const int run = ++session;
  player.reset(new VideoPlayer(video));
  audioOut.reset(new AudioPlayer());
  audioOut->setVolume(muted ? 0.0f : volume);
  audioOut->setSpatial(spatial);
  EngineCallbacks cb = callbacks(run);
  VideoPlayer* pictures = player.get();
  AudioPlayer* sounds = audioOut.get();
  cb.media = [pictures, sounds](const MediaMeta& m, const uint8_t* d, size_t n) {
    if (m.stream == 0) pictures->push(d, n, m.key, m.capture);
    else sounds->push(m.sub, d, n, m.ts);
  };
  engine.reset(new Engine(watching(), cb));
  Engine* from = engine.get();
  pictures->clockOffset = [from] { return from->clockOffset(); };
  pictures->needKeyframe = [from] { from->requestKeyframe(); };
  picture = false;
  fullWhenPicture = full;
  overlayText = L"Csatlakozás a szobához…";
  roomCode = toW(roomcode::only(room));
  watchRoom = room;
  guest = roomcode::guest(room);
  viewInfo.clear();
  panelOpen = false; // (the kind of the room decides: joined)
  chatOpen = loadDword(L"ChatOpen", 1) != 0;
  // (a typed invitation is the guest's own, not the room's code: not shown about)
  setTitle(roomkey::invitePass(room) ? std::wstring(L"Ideiglenes nézés") : L"Szoba " + roomCode);
  resetChat();
  show(Screen::Viewing);
  updatePanel();
  engine->setName(narrow(loadString(L"ChatName")));
  engine->join(room);
  if (control) engine->requestControl(true);
}

void App::stopToHome() {
  if (fullscreen) toggleFullscreen();
  forgetSaved();
  endSession();
  setTitle(L"");
  show(Screen::Home);
}

/** Back into a kept room: sharing it again (with its token – the same code and link), or watching it. */
void restoreInto(const SavedRoom& r) {
  g.restoring = true;
  g.savedCode = r.code; // (gone, it is forgotten)
  g.savedHost = r.host;
  g.savedToken = r.token;
  if (r.host) g.startSharing(r.code, r.token);
  else g.watch(r.code, false, false);
}

/** The rooms this app was in when it went away – a crash, an update, the computer restarting, the
 *  sharer's window closed (each kept 10 minutes by the server): back into them, the sharing in this
 *  window, each room watched in a window of its own. Not the ones another window is in; and without an
 *  account only those watched as a guest (the others wait for the sign-in). */
void restoreRooms() {
  long long now = std::time(nullptr);
  std::vector<SavedRoom> todo;
  for (const SavedRoom& r : savedRooms()) {
    if (now - r.at > kRoomKeepS || r.code.size() < 4) {
      forgetRoom(r.code);
      continue;
    }
    if (!g.account.isObject() && (r.host || !roomcode::guest(r.code))) continue;
    if (!ourProcess(r.pid)) todo.push_back(r);
  }
  std::stable_sort(todo.begin(), todo.end(), [](const SavedRoom& a, const SavedRoom& b) { return a.host > b.host; });
  bool here = g.screen != Screen::Home, shared = g.screen == Screen::Hosting;
  for (const SavedRoom& r : todo) {
    if (r.host && (shared || here)) { // (one sharing at a time, and only this window can take it back)
      forgetRoom(r.code);
      continue;
    }
    shared = shared || r.host;
    if (!here) {
      here = true;
      // Another window may have selected a different type since we started.
      // Keep the original room's control permissions on a restart.
      if (r.host && r.kind >= 0) g.kind = r.kind;
      saveRoom(r.code, r.host, r.token); // (this window has it now)
      restoreInto(r);
    } else {
      newWindow(true, r.code);
    }
  }
}

/* ------------------------------------------------ remote control: this device's keyboard and mouse there */

// Only while the computer watched gave us control and the picture was clicked. Remote desktop: the pointer's
// place on the picture; gaming: the mouse's raw motion, the pointer held over the picture. Ctrl+Alt (both, left)
// gives them back to this computer, as does another window, leaving, or losing control. Nothing is hooked
// system-wide: Windows' own keys (Ctrl+Alt+Del, Win+L, Alt+Tab) stay this computer's.

/** The picture inside the video window (letterboxed as the player draws it), in the video window's pixels. */
RECT pictureRect() {
  RECT r{};
  GetClientRect(g.video, &r);
  VideoPlayer::Stats st = g.player ? g.player->stats() : VideoPlayer::Stats{};
  const int ww = r.right, wh = r.bottom;
  if (st.width <= 0 || st.height <= 0 || ww <= 0 || wh <= 0) return r;
  const double k = std::min(double(ww) / st.width, double(wh) / st.height);
  const int dw = std::max(1, int(std::lround(st.width * k))), dh = std::max(1, int(std::lround(st.height * k)));
  const int x0 = (ww - std::min(dw, ww)) / 2, y0 = (wh - std::min(dh, wh)) / 2;
  return {x0, y0, x0 + dw, y0 + dh};
}

void sendRemote(const input::Event& e) {
  if (g.engine) g.engine->sendInput(&e, 1);
}

/** Where our pointer is on the other computer's picture, as that computer is told it. False: it is beside the picture. */
bool placeOnPicture(input::Event& e) {
  POINT pt;
  if (!GetCursorPos(&pt)) return false;
  ScreenToClient(g.video, &pt);
  const RECT pr = pictureRect();
  if (pt.x < pr.left || pt.x >= pr.right || pt.y < pr.top || pt.y >= pr.bottom) return false;
  const VideoPlayer::Stats st = g.player ? g.player->stats() : VideoPlayer::Stats{};
  const int w = pr.right - pr.left, h = pr.bottom - pr.top, theirW = st.width > 0 ? st.width : w, theirH = st.height > 0 ? st.height : h;
  e.type = input::kMoveAbs;
  e.a = pointer::toWire(pointer::pixelUnder(pt.x - pr.left, w, theirW), theirW);
  e.b = pointer::toWire(pointer::pixelUnder(pt.y - pr.top, h, theirH), theirH);
  return true;
}

/** Theirs is where ours is, at once: control began, or the picture changed its size under it. */
void tellPlaceNow() {
  if (input::Event at; g.capturing && g.viewKind != "gaming" && placeOnPicture(at)) sendRemote(at);
}

/** The other computer's pointer is in its picture: over it ours is hidden while we drive it, and over the whole screen of a
 *  room where one can only watch. (A game hides it by itself: startCapture.) */
bool arrowHidden() {
  view::Pointer p;
  input::Event at;
  p.front = GetForegroundWindow() == g.wnd && !g.modal.open;
  p.picture = g.picture;
  p.driving = g.capturing;
  p.full = g.fullscreen && g.viewControl != "granted";
  p.over = true; // (asked for the video's own window only)
  p.onPicture = placeOnPicture(at);
  return view::arrowHidden(p);
}

/** … at once, without waiting for the mouse to move. */
void refreshArrow() {
  POINT pt;
  if (g.video && GetCursorPos(&pt) && WindowFromPoint(pt) == g.video) SetCursor(arrowHidden() ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
}

void startCapture() {
  if (g.capturing || g.viewControl != "granted" || !g.video) return;
  stopLocalMouse();
  RAWINPUTDEVICE rid[2] = {{0x01, 0x02, 0, g.wnd}, {0x01, 0x06, 0, g.wnd}}; // the mouse, the keyboard (while we have the focus)
  if (!RegisterRawInputDevices(rid, 2, sizeof(RAWINPUTDEVICE))) return;
  g.capturing = true;
  g.ctrlHeld = g.altHeld = false;
  if (g.viewKind == "gaming") {
    RECT pr = pictureRect();
    MapWindowPoints(g.video, nullptr, reinterpret_cast<POINT*>(&pr), 2);
    // Do not trap the local pointer if Windows refuses the requested clip.
    if (!ClipCursor(&pr)) {
      g.capturing = false;
      RAWINPUTDEVICE remove[2] = {{0x01, 0x02, RIDEV_REMOVE, nullptr}, {0x01, 0x06, RIDEV_REMOVE, nullptr}};
      RegisterRawInputDevices(remove, 2, sizeof(RAWINPUTDEVICE));
      return;
    }
    while (ShowCursor(FALSE) >= 0) {}
  }
  g.padCheckedAt = nowMs();
  if (g.viewPads > 0) { // its game controllers too, where that computer has virtual ones
    Engine* engine = g.engine.get(); // (stopCapture comes before the engine goes: endSession)
    g.pads = std::make_unique<PadReader>([engine](const input::Event& e) { if (engine) engine->sendInput(&e, 1); });
    if (!g.pads->start()) g.pads.reset();
  }
  tellPlaceNow();
  refreshArrow();
  updatePanel();
  tick(); // (the bar tells it too: now, not at the next second)
  g.relayout();
}

void stopCapture(panel::Stop why) {
  if (!g.capturing) return;
  g.capturing = false;
  if (g.pads) g.pads->stop(); // (before the release below: nothing from them after it)
  g.pads.reset();
  RAWINPUTDEVICE rid[2] = {{0x01, 0x02, RIDEV_REMOVE, nullptr}, {0x01, 0x06, RIDEV_REMOVE, nullptr}};
  RegisterRawInputDevices(rid, 2, sizeof(RAWINPUTDEVICE));
  // Desktop control never clips the pointer, and hides it over the picture only (arrowHidden). Do not change
  // the global ShowCursor counter unless gaming mode changed it.
  if (g.viewKind == "gaming") {
    ClipCursor(nullptr);
    while (ShowCursor(TRUE) < 0) {}
  }
  refreshArrow();
  input::Event none; // nothing held any more: the computer lets go of every key and button
  none.type = input::kState;
  sendRemote(none);
  g.panelState.stopping(why);
  updatePanel();
  tick();
  g.relayout();
}

/** Pairing proves both sides with the room's link: in with the code alone (from a list), it is asked for. */
void pairHere() {
  if (g.watchRoom.find('.') != std::string::npos) return g.engine->requestPairing();
  g.askAll(L"Párosítás a másik géppel", toW(panel::pairingHelp(remoteKnown("os"))), {{Typed::Text, L"a szoba teljes linkje"}}, L"Párosítás", false, [](std::vector<std::wstring> typed) {
    const std::string room = roomcode::read(narrow(typed[0]));
    if (room.find('.') == std::string::npos) return g.say(L"Ehhez a teljes link kell", L"A szobakód önmagában nem elég. Másold ki a másik gépen a teljes linket, és azt illeszd be.");
    g.watch(room, false, false);
    g.pairWhenIn = true;
  });
}

/* ---- files between this computer and the one that is watched */

/** That connection is over: its window goes, what is on its way waits for the next one. */
void App::endFiles() {
  if (files) files->close();
  files.reset();
  filesHost.clear();
  filesThere = Json();
  filesNow.clear();
  filesRunning = 0;
  filesAsked.clear();
  way = Json();
  viewText.clear();
  refused = false;
  if (starts) starts->settle(account, filesHost); // (one that is looked at there gets a connection of its own)
}

/** The „Fájlok” window of this connection: one, wherever it is opened from. */
void showFiles() {
  if (g.filesHost.empty() || !g.exchange) return;
  if (g.files) return g.files->show();
  std::string here = g.shots ? g.shotFolder : narrow(loadString(L"FilesHere"));
  const DWORD kind = here.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(widen(here).c_str());
  if (kind == INVALID_FILE_ATTRIBUTES || !(kind & FILE_ATTRIBUTE_DIRECTORY)) {
    const std::vector<places::Place> usual = usualFolders();
    here = usual.empty() ? ui::homeFolder() : usual.front().path;
  }
  FilesWindow::Setup s;
  s.inst = g.inst;
  s.beside = g.wnd;
  s.host = g.filesHost;
  s.name = g.filesThere["name"].str("");
  if (s.name.empty()) s.name = remoteKnown("name");
  s.own = computerName();
  s.home = here;
  s.ask = [](const Json& r) { if (g.exchange) g.exchange->ask(r); };
  s.onFolder = [](const std::string& path) { if (!g.shots && onThisComputer(path)) saveString(L"FilesHere", widen(path)); };
  s.onClosed = [] {
    g.files.reset();
    g.animate();
  };
  g.files = FilesWindow::open(std::move(s));
  g.animate();
}

/* ---- „Indítás és BIOS” of the account's computers */

/** What another thread wants done on the window's. */
void later(HWND to, std::function<void()> what) {
  auto* f = new std::function<void()>(std::move(what));
  if (!PostMessageW(to, WM_LATER, 0, LPARAM(f))) delete f;
}

double wallMs() { return double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }

/** This computer is looked at (nothing is changed on it): by the program in the background, if that runs and knows how – its
 *  service can add to what it finds –, else right here. Off this thread: it may take seconds. */
void lookHere() {
  std::thread([to = g.wnd, notes = filesNotes()] {
    Json report;
    const double asked = wallMs();
    DWORD_PTR knows = 0;
    const HWND agent = FindWindowW(kAgentClass, nullptr);
    if (agent && SendMessageTimeoutW(agent, WM_AGENT_LOOK, 0, 0, SMTO_ABORTIFHUNG, 2000, &knows) && knows == 1)
      for (int i = 0; i < 100 && !report.isObject(); i++) { // (20 s at most)
        Sleep(200);
        const Json now = power::kept(notes)["report"];
        if (now["facts"]["at"].num(0) >= asked) report = now;
      }
    if (!report.isObject()) {
      const Json facts = machine::facts(serviceNow(), nullptr).set("at", wallMs()), trials = power::kept(notes)["report"]["trials"];
      report = Json::object().set("facts", facts).set("trials", trials).set("rows", power::rows(facts, trials));
    }
    later(to, [text = report.dump()] {
      if (g.starts) g.starts->looked(Json::object().set("report", Json::parse(text)));
    });
  }).detach();
}

Starts& App::startsNow() {
  if (starts) return *starts;
  Starts::Setup s;
  s.window = [](Starts::Does does, std::function<void()> closed) -> std::shared_ptr<StartScreen> {
    StartWindow::Setup w;
    w.inst = g.inst;
    w.beside = g.wnd;
    w.does = std::move(does);
    w.onClosed = std::move(closed);
    return StartWindow::make(std::move(w));
  };
  s.computers = [] { return g.computers(); };
  s.connect = [](const std::string& room, power::Links::Says says) -> std::shared_ptr<void> {
    if (g.shots) return nullptr;
    return power::quietly(g.watching(), room, [to = g.wnd, says = std::move(says)](const std::string& why) { later(to, [says, why] { says(why); }); });
  };
  s.ask = [](const Json& request) {
    if (g.shots) g.shotAsked.push_back(request.dump());
    else g.exchangeNow()->ask(request);
  };
  s.desktop = openDesktop;
  s.here = computerName();
  s.kept = [] { return g.shots ? Json::object() : power::kept(filesNotes()); };
  s.look = [] { if (!g.shots) lookHere(); };
  starts = std::make_unique<Starts>(std::move(s));
  starts->settle(account, filesHost);
  return *starts;
}

void App::openStart(const std::string& computer) { startsNow().open(computer); }

/** The desktop of one of the account's computers: in this window if it is here or this one is free, else in a new one. */
void openDesktop(const std::string& computer) {
  for (const home::Computer& c : g.computers()) {
    if (c.id != computer) continue;
    if (g.filesHost != computer && (g.screen != Screen::Home || g.modal.open)) return newWindow(true, "", computer);
    if (g.filesHost != computer && !c.control.empty()) g.watch(c.control, true, g.opensFull(c.id));
    if (IsIconic(g.wnd)) ShowWindow(g.wnd, SW_RESTORE);
    SetForegroundWindow(g.wnd);
    return;
  }
}

/** What the picture's place says while there is none: how far that computer's restart is, else the engine's words. */
void showWaiting() {
  if (g.picture) return;
  const std::string way = g.refused ? "" : powerwords::overPicture(g.way);
  if (!way.empty() && g.noteOfWay) hideNote(); // (the same is said below it now)
  if (!way.empty() || !g.viewText.empty()) g.overlayText = toW(way.empty() ? g.viewText : way);
  g.animate();
}

/** The computer that is watched is started again from here: how far that is. */
void wayTold(const Json& way) {
  const std::string was = g.way["state"].str("");
  g.way = way;
  if (was == g.way["state"].str("")) return;
  showWaiting();
  updatePanel();
  const powerwords::Note n = powerwords::noteOf(was, g.way);
  if (n.title.empty() || g.screen != Screen::Viewing) return;
  const bool good = n.tone == "good", bad = n.tone == "bad";
  showNote(toW(n.title), toW(n.text), good ? cOk : bad ? cYellow : cRemote, good ? Icon::Check : bad ? Icon::Warning : Icon::Refresh, n.seconds);
  g.noteOfWay = true;
}

void startEvent(const Json& e) {
  if (e["what"].str("") != "of") return;
  if (g.starts) g.starts->told(e);
  if (!g.filesHost.empty() && e["host"].str("") == g.filesHost) wayTold(e["way"]);
}

/** What the exchange tells: what is about this window's connection – and of any computer's own start. */
void filesEvent(const Json& e) {
  if (e["type"].str("") == "power") return startEvent(e);
  if (g.filesHost.empty()) return;
  const std::string what = e["what"].str("");
  const bool ours = e["host"].str("") == g.filesHost;
  if (what == "there" && ours) {
    g.filesThere = e;
    updatePanel();
  } else if (what == "transfers") {
    int running = 0;
    const std::string now = filepanel::Panel::summaryOf(e, g.filesHost, &running);
    if (running != g.filesRunning || now != g.filesNow) {
      g.filesRunning = running;
      g.filesNow = now;
      updatePanel();
    }
  } else if (what == "ask" && ours && g.filesAsked.insert(e["id"].str("")).second && !g.files) {
    // its window was closed meanwhile: the question comes up in it – but not while this computer's mouse and keyboard are there
    if (!g.capturing) return showFiles(); // (it asks for everything that was told by itself)
    showNote(L"Egy fájlátvitel a válaszodra vár", L"Gyere vissza ehhez a géphez (bal Ctrl + bal Alt), és nyomd meg a Ctrl+J-t: a Fájlok ablakban válaszolhatsz.", cYellow, Icon::Folder);
  }
  if (const std::shared_ptr<FilesWindow> files = g.files) files->event(e);
}

/** Files are still on their way: nothing is lost by leaving, but they stop. Asked first. */
void leaving(const wchar_t* title, const wchar_t* ok, std::function<void()> then) {
  if (!g.filesRunning) return then();
  if (g.modal.open) g.closeModal(false);
  g.ask(title, toW(filewords::leaving(g.filesRunning)), ok, L"Mégse", false, std::move(then));
}

void leavePressed() {
  const int session = g.session;
  leaving(L"Bontod a kapcsolatot?", L"Bontás", [session] {
    if (session == g.session) g.stopToHome();
  });
}

/** The control panel's buttons – and the bar's. */
void panelAction(const std::string what) { // (a copy: the panel changes meanwhile)
  if (what == "back") return stopCapture(panel::Stop::Button);
  if (!g.engine) return;
  if (what == "start") {
    SetFocus(g.wnd);
    startCapture();
  } else if (what == "ask") {
    g.engine->requestControl(true);
  } else if (what == "cancel" || what == "give-up") {
    stopCapture(panel::Stop::Button);
    g.panelState.givingUp();
    g.engine->requestControl(false);
  } else if (what == "pair") {
    pairHere();
  }
}

/** The whole app ends: this window, and the others. What is shared waits 10 minutes for the app, as when its window is
 *  closed; the rooms watched are left. (The always-available host is apart: its icon by the clock turns it off.) */
void quitApp(bool sure = false) {
  const std::vector<HWND> others = otherWindows();
  if (!sure && (!others.empty() || g.filesRunning)) {
    std::wstring text = others.empty() ? L"" : L"A többi Zeylu-ablak is bezárul, és ami bennük fut, az véget ér. Egy futó megosztás szobája 10 percig megmarad.";
    if (g.filesRunning) text += (text.empty() ? L"" : L"\n\n") + toW(filewords::leaving(g.filesRunning));
    g.ask(L"Kilépsz az appból?", text, L"Kilépés", L"Mégse", false, [] { quitApp(true); });
    return;
  }
  for (HWND h : others) PostMessageW(h, WM_CLOSE_QUIT, 0, 0);
  PostMessageW(g.wnd, WM_CLOSE_QUIT, 0, 0);
}

void onRawInput(HRAWINPUT handle) {
  UINT size = 0;
  if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 ||
      size < sizeof(RAWINPUTHEADER) || size > 65536) return;
  std::vector<BYTE> storage(size + alignof(RAWINPUT));
  BYTE* buf = reinterpret_cast<BYTE*>((reinterpret_cast<uintptr_t>(storage.data()) + alignof(RAWINPUT) - 1) &
                                      ~(uintptr_t(alignof(RAWINPUT) - 1)));
  if (GetRawInputData(handle, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == UINT(-1)) return;
  const RAWINPUT& ri = *reinterpret_cast<const RAWINPUT*>(buf);
  input::Event e;
  if (ri.header.dwType == RIM_TYPEKEYBOARD) {
    const RAWKEYBOARD& k = ri.data.keyboard;
    if (k.ExtraInformation == Injector::kMark || k.VKey == 0xFF) return; // (our own presses; Windows' fake Shift)
    const bool down = !(k.Flags & RI_KEY_BREAK);
    const unsigned vk = (k.Flags & RI_KEY_E1) || k.VKey == VK_PAUSE ? VK_PAUSE : k.VKey == VK_NUMLOCK ? VK_NUMLOCK : 0;
    const uint8_t usage = keys::usageFromWindows(k.MakeCode, (k.Flags & RI_KEY_E0) != 0, vk);
    if (!usage) return;
    if (usage == 0xE0) g.ctrlHeld = down;
    if (usage == 0xE2) g.altHeld = down;
    if (g.ctrlHeld && g.altHeld) return stopCapture(panel::Stop::Keys); // (both: back to this computer)
    e.type = input::kKey;
    e.a = usage;
    e.b = down;
    return sendRemote(e);
  }
  if (ri.header.dwType != RIM_TYPEMOUSE) return;
  const RAWMOUSE& m = ri.data.mouse;
  if (m.ulExtraInformation == Injector::kMark) return;
  bool inside = true;
  if (g.viewKind == "gaming") {
    if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE) && (m.lLastX || m.lLastY)) {
      e.type = input::kMoveRel;
      // Preserve every raw mouse count, even when a high-DPI device reports
      // a delta larger than the signed 16-bit network event can carry.
      int64_t dx = m.lLastX, dy = m.lLastY;
      while (dx || dy) {
        e.a = int32_t(std::clamp<int64_t>(dx, -32768, 32767));
        e.b = int32_t(std::clamp<int64_t>(dy, -32768, 32767));
        sendRemote(e);
        dx -= e.a;
        dy -= e.b;
      }
    }
  } else {
    // the pointer's place on the picture: when it moved, and before a button or the wheel (that computer's own mouse may have
    // moved its pointer since)
    inside = placeOnPicture(e);
    if (inside && (m.lLastX || m.lLastY || (m.usFlags & MOUSE_MOVE_ABSOLUTE) || m.usButtonFlags)) sendRemote(e);
  }
  const USHORT f = m.usButtonFlags;
  const struct { USHORT down, up; input::Button b; } buttons[] = {
      {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP, input::kLeft},
      {RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_UP, input::kRight},
      {RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP, input::kMiddle},
      {RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP, input::kBack},
      {RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP, input::kForward},
  };
  for (const auto& b : buttons) {
    // (a press outside the picture is this window's own – a release always goes, so nothing stays down there)
    if ((f & b.down) && inside) { e.type = input::kButton; e.a = b.b; e.b = 1; sendRemote(e); }
    if (f & b.up) { e.type = input::kButton; e.a = b.b; e.b = 0; sendRemote(e); }
  }
  if ((f & RI_MOUSE_WHEEL) && inside) { e.type = input::kWheel; e.a = SHORT(m.usButtonData); e.b = 0; sendRemote(e); }
  if ((f & RI_MOUSE_HWHEEL) && inside) { e.type = input::kWheel; e.a = 0; e.b = SHORT(m.usButtonData); sendRemote(e); }
}

/* ------------------------------------------------ engine events (UI thread) */

/** What the room's engine says while watching. (While sharing: Shell::sharingEvent.) */
void viewingEvent(const Json& e) {
  const std::string type = e["type"].str();
  if (type == "view-state") {
    const bool picture = e["picture"].b(false);
    g.viewText = e["text"].str("");
    g.unpaired = e["unpaired"].b(false);
    if (!picture && g.picture) stopCapture(panel::Stop::Picture);
    g.picture = picture;
    showWaiting();
    updatePanel(); // (the picture that cannot be controlled any more is said first)
    if (picture && g.fullWhenPicture) {
      g.fullWhenPicture = false;
      if (!g.fullscreen) toggleFullscreen();
    }
  } else if (type == "view-stats") {
    g.viewStats = e;
  } else if (type == "view-link") {
    g.soundSince = e["up"].b(false) ? sound::nowMs() : 0;
    updatePanel();
  } else if (type == "sound") {
    g.soundFrom = sound::sourceFrom(e);
    updatePanel();
  } else if (type == "paired") {
    const std::string name = e["name"].str("Számítógép");
    g.put(Keep::Computers, e["pub"].str(), name);
    g.overlayText = L"Párosítva ezzel: " + toW(name) + L" (kód: " + toW(e["code"].str("")) + L"). Csatlakozás…";
  } else if (type == "pair-error") {
    const std::string why = e["why"].str("");
    g.overlayText = why == "insecure"    ? L"A párosításhoz a szoba teljes linkje kell. Nyomd meg újra a Párosítás gombot, és illeszd be."
                  : why == "closed"      ? L"A másik gépen most nincs nyitva a párosítás. Ott válaszd az Eszköz párosítása lehetőséget, majd itt kérd újra a párosítást."
                  : why == "unsupported" ? L"Ez a szoba nem távoli asztal – itt nincs párosítás."
                                         : L"A gép tulajdonosa nem engedélyezte a párosítást.";
  } else if (type == "control") {
    g.viewControl = e["state"].str("off");
    if (g.viewControl == "granted") {
      g.viewPads = int(e["pads"].num(0));
      g.viewScreens = int(e["screens"].num(1));
      g.viewScreen = int(e["screen"].num(0));
    }
    // why control was refused or ended (before the capture stops: the panel's log tells it)
    const std::string why = e["why"].str("");
    g.controlNote = why == "unsupported"       ? "Ezt a gépet nem lehet távolról vezérelni, csak nézni (régebbi Zeylu fut rajta)"
                  : why == "disabled"          ? "Ez a gép most csak nézhető: a tulajdonosa kikapcsolta rajta az irányítást"
                  : why == "view"              ? "A gép tulajdonosa most nem engedi a képernyő nézését, így irányítani sem lehet"
                  : why == "permission"        ? "A Mac tulajdonosa még nem adott Kisegítő hozzáférést a Zeylunak, addig nem lehet vezérelni"
                  : why == "locked"            ? "A gép képernyője zárolva: amíg fel nem oldják, senki nem vezérelheti"
                  : why == "timeout"           ? "Az irányítási kérés lejárt. Próbáld újra."
                  : why == "busy"              ? "Erről az eszközről már van függőben lévő irányítási kérés."
                  : g.viewControl == "denied"  ? "A gép tulajdonosa most nem engedte a vezérlést"
                  : g.viewControl == "granted" ? ""
                                               : g.controlNote;
    if (g.viewControl != "granted") stopCapture(panel::Stop::Taken);
    tick();
    g.relayout();
  } else if (type == "files-with") {
    if (g.filesHost == e["host"].str("")) return;
    g.filesHost = e["host"].str("");
    if (g.exchange) g.exchange->ask(Json::object().set("do", "state")); // (what was going on with it before)
    if (g.starts) g.starts->settle(g.account, g.filesHost);
    updatePanel();
  } else if (type == "screens") {
    g.viewScreens = int(e["screens"].num(1));
    g.viewScreen = int(e["screen"].num(0));
    g.relayout();
  } else if (type == "joined") {
    const std::string kind = e["kind"].str("screen"), code = e["code"].str("");
    const bool control = panel::controlKind(kind), first = !g.inRoom || panel::controlKind(g.viewKind) != control;
    if (g.viewKind != kind) stopCapture(panel::Stop::None);
    g.viewKind = kind;
    g.inRoom = true;
    g.refused = false;
    g.guest = e["guest"].b(false);
    g.guestUntil = e["inviteExpires"].num(0);
    if (roomkey::invitePass(code)) g.forgetSaved(); // (a guest's own code is not written down anywhere)
    else g.rememberRoom(code, false, "");
    g.restoring = false;
    if (first) { // (open where there is something to control, unless it was closed there before)
      refreshPad(true);
      g.panelOpen = loadDword(control ? L"PanelOpenControl" : L"PanelOpenWatch", control) != 0;
      keepPictureWide(control);
      g.placed.erase(-1);
    }
    updatePanel();
    if (g.pairWhenIn && g.engine) g.engine->requestPairing();
    g.pairWhenIn = false;
  } else if (type == "join-error") {
    const std::string code = e["code"].str("");
    g.refused = code == "device" || code == "owner";
    if (code == "access") {
      // an older app's room with an entry password, or an invitation with a number code: asked here
      const bool invited = e["invite"].b(false), wrong = g.accessAsked;
      const int session = g.session;
      g.accessAsked = true;
      g.askAll(wrong ? (invited ? L"Hibás kód" : L"Hibás jelszó") : invited ? L"A meghívóhoz kód tartozik" : L"A szobához jelszó tartozik",
               invited ? L"Írd be a számkódot, amit a megosztótól kaptál." : L"Írd be a jelszót, amit a megosztótól kaptál.",
               {{invited ? Typed::Number : Typed::Secret, invited ? L"számkód" : L"jelszó", L""}}, L"Belépés", false,
               [session](std::vector<std::wstring> typed) {
                 if (session == g.session && g.engine) g.engine->setAccess(narrow(typed[0]));
               },
               [session] {
                 if (session == g.session) g.stopToHome();
               });
    } else if (code == "invite") {
      // an invitation that is not good (any more), or a room that takes only those: not tried again
      g.homeWith(roomkey::invitePass(g.watchRoom) ? L"Ez az ideiglenes kód nem jó, lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól."
                 : g.guest                        ? L"Ez a meghívó lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól."
                                                  : L"Ebbe a szobába most csak ideiglenes meghívóval lehet belépni.");
    } else if (code == "account") {
      g.homeWith(L"A szerver nem fogadta el a belépésedet. Jelentkezz ki a profilodnál, majd lépj be újra.");
    } else if (code == "notfound" && g.restoring) {
      g.homeWith(L"A szoba (" + toW(roomcode::only(g.savedCode)) + L"), amit néztél, közben bezárult.");
    } // (anything else: the picture's place says it – view-state)
  } else if (type == "closed") {
    stopCapture(panel::Stop::Picture);
    g.refused = true;
    g.picture = false;
    updatePanel();
    g.forgetSaved(); // (the sharer ended it – or put us out: the overlay says which)
  }
}

void onEngineEvent(const Json& e) {
  if (g.screen == Screen::Hosting) g.sharingEvent(e);
  else if (g.screen == Screen::Viewing && !g.chatEvent(e)) viewingEvent(e);
  g.animate();
}

void tick() {
  if (!g.savedCode.empty() && nowMs() - g.savedAt > 20000) g.rememberRoom(g.savedCode, g.savedHost, g.savedToken);
  if (!g.chatNote.empty() && g.chatNoteAt > 0 && nowMs() - g.chatNoteAt > 6000) {
    g.chatNote.clear();
    g.relayout();
  }
  if (g.screen == Screen::Hosting && g.host) {
    HostPipeline::Info i = g.host->info();
    std::string s;
    if (!i.error.empty()) {
      s = "A kép nem indult el: " + hostErrorText(i.error);
    } else if (i.width) {
      char b[160];
      std::snprintf(b, sizeof b, "Kép: %d×%d · %s%s", i.width, i.height, i.encoder.c_str(), i.hardware ? " (videókártya)" : "");
      s = b;
      if (i.fps > 0) {
        std::snprintf(b, sizeof b, " · %.0f FPS · %.1f ms/kép", i.fps, i.encodeMs);
        s += b;
      }
      if (!i.note.empty()) s += " · " + i.note;
    } else {
      s = "A kép indul…";
    }
    s += " · " + sound::ownText(i.sound.source, i.sound.layout, i.sound.output, i.sound.other);
    g.info = toW(s);
    // what Windows did not take of the other device's input: said while it is so, and it goes once it is taken again
    const long refused = g.injector ? g.injector->refused() : 0;
    if (refused != g.refusedSeen) g.refusedAt = nowMs();
    g.refusedSeen = refused;
    const bool now = nowMs() - g.refusedAt < 10000, over = g.pairingUntil > 0 && nowMs() >= g.pairingUntil;
    if (now != g.inputRefused || over) {
      g.inputRefused = now;
      if (over) g.pairingUntil = 0;
      g.relayout();
    }
    invalidate();
  } else if (g.screen == Screen::Home && g.tab == kProfilePane && g.account.isObject() && nowMs() - g.agentCheckedAt > 3000) {
    g.relayout(); // (what keeps this computer available: looked at again)
  } else if (g.screen == Screen::Viewing && g.player) {
    VideoPlayer::Stats st = g.player->stats();
    if (g.engine && st.latencyMs >= 0) g.engine->reportLatency(st.latencyMs, st.fps);
    const Json& v = g.viewStats;
    std::string s;
    g.pictureText.clear();
    g.pictureDelay = g.picture ? st.latencyMs : -1;
    g.pictureWay = v["rtt"].num(0) / 2;
    if (g.picture && st.width) {
      char b[200];
      std::snprintf(b, sizeof b, "%d×%d · %.0f FPS", st.width, st.height, st.fps);
      s = b;
      if (st.latencyMs >= 0) s += " · késés " + std::to_string(int(std::lround(st.latencyMs))) + " ms";
      if (v["path"].isString()) s += " · " + narrow(pathName(v["path"].str()).c_str());
      g.pictureText = s; // (the control panel's)
      if (g.stats) {
        if (g.audioOut) s += " · " + g.audioOut->status();
        if (v["kbps"].isNumber()) {
          std::snprintf(b, sizeof b, " · %.1f Mbit/s", v["kbps"].num() / 1000);
          s += b;
        }
        if (v["rtt"].isNumber()) s += " · RTT " + std::to_string(int(std::lround(v["rtt"].num()))) + " ms";
        if (v["loss"].isNumber()) {
          std::snprintf(b, sizeof b, " · veszteség %.1f%%", v["loss"].num());
          s += b;
        }
        s += std::string(" · dekódolás: ") + (st.hardware ? "videókártya" : "processzor");
        if (v["encoder"].isString()) s += " · küldő: " + v["encoder"].str();
      } else {
        s += " · S: részletek";
      }
    } else {
      s = "Várakozás a képre…";
    }
    if (const std::string& trouble = g.panelState.soundTrouble(); !trouble.empty()) s += " · " + trouble + (g.panelOpen ? "" : " (K: miért)");
    // which computer is driven, first; how, and what else is on, is in the control panel
    if (g.capturing) s = "A távoli gépet irányítod · vissza: bal Ctrl + bal Alt · " + s;
    else if (g.viewControl == "granted" && g.picture) s = "Irányítás: kattints a képre · " + s;
    else if (g.picture && v["localGaming"].b(false)) s = "Helyi játék · csak nézés · " + s;
    else if (!g.controlNote.empty()) s = g.controlNote + " · " + s;
    refreshPad();
    updatePanel();
    g.viewInfo = toW(s);
    invalidate();
  }
}

/* ------------------------------------------------ full screen */

void toggleFullscreen() {
  if (g.screen != Screen::Viewing) return;
  if (!g.fullscreen) {
    GetWindowPlacement(g.wnd, &g.placement);
    g.savedStyle = GetWindowLongPtrW(g.wnd, GWL_STYLE);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(g.wnd, MONITOR_DEFAULTTONEAREST), &mi);
    SetWindowLongPtrW(g.wnd, GWL_STYLE, (g.savedStyle & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    g.fullscreen = true;
    SetWindowPos(g.wnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
  } else {
    g.fullscreen = false;
    SetWindowLongPtrW(g.wnd, GWL_STYLE, g.savedStyle);
    SetWindowPlacement(g.wnd, &g.placement);
    SetWindowPos(g.wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
  }
  updateChildren();
  invalidate();
  tellPlaceNow();
  refreshArrow();
}

void setMuted(bool muted) {
  g.muted = muted;
  if (g.audioOut) g.audioOut->setVolume(muted ? 0.0f : g.volume);
  updatePanel();
  g.animate();
}

/** Spatial sound for headphones: the shared sound's channels as speakers around the head (kept). */
void setSpatial(bool on) {
  g.spatial = on;
  saveDword(L"Spatial", on);
  if (g.audioOut) g.audioOut->setSpatial(on);
  g.animate();
}

void setVolumeAt(float x) {
  RECT rc;
  GetClientRect(g.wnd, &rc);
  Rect bar = barLayout(dip(rc.right)).volume;
  if (bar.w <= 0) return; // (the window became too narrow for it)
  g.volume = std::clamp((x - bar.x) / bar.w, 0.0f, 1.0f);
  saveDword(L"Volume", DWORD(std::lround(g.volume * 100)));
  setMuted(false);
}

/** The website – a test build's is its own server's. */
void openSiteFrom(HWND over) { ShellExecuteW(over, L"open", kTestBuild ? widen(g.server).c_str() : kSite, nullptr, nullptr, SW_SHOWNORMAL); }

/** (a test build) Another server: another account too, so the app starts anew with it. */
void askServer() {
  g.askAll(L"Melyik kiszolgálóhoz csatlakozzon?",
           L"A saját tesztkiszolgálód címe, például 192.168.1.20:8080. Ott másik fiókod van, ezért a tesztváltozat újraindul, és be kell lépned.",
           {{Typed::Text, L"127.0.0.1:8080", widen(g.server)}}, L"Átállítás", false, [](std::vector<std::wstring> typed) {
             const std::string to = serverAddress(narrow(typed[0]));
             if (to.empty()) return g.say(L"Ez nem egy kiszolgáló címe", L"Így add meg: gépnév vagy IP-cím, utána kettőspont és a port. Például 192.168.1.20:8080.");
             if (to == g.server) return;
             saveString(L"Server", widen(to));
             saveSecret(L"AccountToken", L"");
             SetEnvironmentVariableW(L"SS_SERVER", nullptr); // (the new window would get the earlier one told)
             newWindow(false);
             PostMessageW(g.wnd, WM_CLOSE, 0, 0);
           });
}

/* ------------------------------------------------ updates */

void checkUpdatesLater() {
  if (kTestBuild) return; // (the updates are the released app's)
  HWND wnd = g.wnd;
  std::thread([wnd] {
    Sleep(5000);
    for (;;) {
      UpdateInfo u;
      if (checkForUpdate(SS_VERSION, u) == feed::State::Available) {
        PostMessageW(wnd, WM_UPDATE, 0, LPARAM(new UpdateInfo(u)));
        return;
      }
      Sleep(3 * 3600 * 1000);
    }
  }).detach();
}

void checkUpdatesNow() {
  if (g.checking) return;
  g.checking = true;
  g.updateNote.clear();
  refreshAbout();
  HWND wnd = g.wnd;
  std::thread([wnd] {
    UpdateInfo u;
    const feed::State s = checkForUpdate(SS_VERSION, u);
    PostMessageW(wnd, WM_UPDATE, s == feed::State::Unknown ? 2 : 1, LPARAM(s == feed::State::Available ? new UpdateInfo(u) : nullptr));
  }).detach();
  g.animate();
}

void installUpdate(bool othersAsked = false) {
  if (g.updating || g.update.version.empty()) return;
  if (!othersAsked && !otherWindows().empty()) { // the new version replaces the program: the other windows close
    g.ask(L"Frissítés", L"A frissítéshez a többi Zeylu-ablak is bezárul – a bennük futó nézés vagy megosztás véget ér.", L"Frissítés", L"Mégse", false, [] {
      for (HWND h : otherWindows()) PostMessageW(h, WM_CLOSE_FOR_UPDATE, 0, 0);
      installUpdate(true);
    });
    return;
  }
  g.updating = true;
  g.updateProgress = 0;
  HWND wnd = g.wnd;
  UpdateInfo u = g.update;
  std::thread([wnd, u] {
    bool ok = downloadAndInstall(u, [wnd](int pct) { PostMessageW(wnd, WM_UPDATE_PROGRESS, WPARAM(pct), 0); });
    PostMessageW(wnd, WM_UPDATE_DONE, ok, 0);
  }).detach();
  refreshAbout();
  g.animate();
}

/* ------------------------------------------------ the About window */

const float kAboutW = 320, kAboutH = 384;

void showAbout() {
  if (g.about) {
    SetForegroundWindow(g.about);
    return;
  }
  UINT dpi = GetDpiForWindow(g.wnd);
  DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
  RECT r{0, 0, MulDiv(int(kAboutW), int(dpi), 96), MulDiv(int(kAboutH), int(dpi), 96)};
  AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_DLGMODALFRAME, dpi);
  int w = r.right - r.left, h = r.bottom - r.top;
  RECT owner;
  GetWindowRect(g.wnd, &owner);
  int x = (owner.left + owner.right) / 2 - w / 2, y = owner.top + (owner.bottom - owner.top) * 2 / 5 - h / 2;
  g.aboutAnim = Anims();
  g.aboutHover = g.aboutPressed = ID_NONE;
  g.about = CreateWindowExW(WS_EX_DLGMODALFRAME, L"SSAbout", L"A Zeylu névjegye", style, x, std::max<int>(int(owner.top), y), w, h, g.wnd, nullptr, g.inst, nullptr);
  if (!g.about) return;
  styleTitleBar(g.about);
  ShowWindow(g.about, SW_SHOW);
}

void paintAbout() {
  Canvas& c = g.aboutCanvas;
  if (!c.begin(g.about, float(GetDpiForWindow(g.about)))) return;
  // the widgets draw into this window: its canvas, its animations, its buttons, its hover (Stage)
  g.paintingAbout = true;
  g.aboutAnim.frame(nowMs());
  g.aboutHits.clear();
  drawAboutWindow(c.width(), c.height());
  c.end();
  g.paintingAbout = false;
  if (g.aboutAnim.active() != g.aboutTimer) {
    g.aboutTimer = g.aboutAnim.active();
    if (g.aboutTimer) SetTimer(g.about, TIMER_ANIM, 15, nullptr);
    else KillTimer(g.about, TIMER_ANIM);
  }
}

int aboutHitAt(LPARAM lp) {
  float k = 96.0f / float(GetDpiForWindow(g.about));
  float x = float(GET_X_LPARAM(lp)) * k, y = float(GET_Y_LPARAM(lp)) * k;
  for (auto it = g.aboutHits.rbegin(); it != g.aboutHits.rend(); ++it)
    if (it->r.contains(x, y)) return it->id;
  return ID_NONE;
}

LRESULT CALLBACK aboutProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(h, &ps);
      paintAbout();
      EndPaint(h, &ps);
      return 0;
    }
    case WM_TIMER: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_MOUSEMOVE: {
      if (!g.aboutTracking) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        g.aboutTracking = true;
      }
      int id = aboutHitAt(lp);
      if (id != g.aboutHover) {
        g.aboutHover = id;
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      g.aboutTracking = false;
      g.aboutHover = ID_NONE;
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT) {
        SetCursor(LoadCursorW(nullptr, g.aboutHover != ID_NONE ? IDC_HAND : IDC_ARROW));
        return TRUE;
      }
      return DefWindowProcW(h, msg, wp, lp);
    case WM_LBUTTONDOWN:
      g.aboutPressed = aboutHitAt(lp);
      SetCapture(h);
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_LBUTTONUP: {
      ReleaseCapture();
      int id = aboutHitAt(lp), was = g.aboutPressed;
      g.aboutPressed = ID_NONE;
      if (id != ID_NONE && id == was) {
        if (id == B_CHECK) checkUpdatesNow();
        else if (id == B_UPDATE) installUpdate();
        else if (id == B_SITE) openSiteFrom(h);
      }
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    }
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE || wp == VK_RETURN) DestroyWindow(h);
      return 0;
    case WM_DPICHANGED: {
      const RECT* r = reinterpret_cast<const RECT*>(lp);
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    }
    case WM_DESTROY:
      g.about = nullptr;
      g.aboutTimer = g.aboutTracking = false;
      g.aboutHits.clear();
      return 0;
    default:
      return DefWindowProcW(h, msg, wp, lp);
  }
}

/* ------------------------------------------------ input */

void copyText(const std::string& text) {
  if (text.empty() || !OpenClipboard(g.wnd)) return;
  std::wstring t = toW(text);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
  std::memcpy(GlobalLock(mem), t.c_str(), (t.size() + 1) * sizeof(wchar_t));
  GlobalUnlock(mem);
  EmptyClipboard();
  SetClipboardData(CF_UNICODETEXT, mem);
  CloseClipboard();
}

/* ------------------------------------------------ clicks */

/** The screens' own buttons are theirs (Shell::click); here the window's, the picture's and the control panel's. */
void onClick(int id) {
  if (!g.click(id)) switch (id) {
    case B_NEW: newWindow(); break;
    case B_ABOUT: showAbout(); break;
    case B_UPDATE: installUpdate(); break;
    case B_CHECK: checkUpdatesNow(); break;
    case B_SITE: openSiteFrom(g.wnd); break;
    case B_SERVER: askServer(); break;
    case B_LOCAL_HID:
      g.showHid = !g.showHid;
      if (g.showHid) refreshLocalHid();
      else if (g.screen == Screen::Home) stopLocalMouse();
      g.relayout();
      break;
    case B_MOUSE_TEST:
      if (g.screen != Screen::Home || !g.showHid) break;
      if (g.mouse.mode == MouseMode::Probe) stopLocalMouse();
      else {
        SetFocus(g.wnd);
        refreshLocalHid();
        startLocalMouse(MouseMode::Probe);
      }
      g.relayout();
      break;
    case B_MOUSE_PRIORITY:
      if (g.screen != Screen::Hosting || !g.controlId.empty() || g.sessionType() != SessionType::EsportGaming) break;
      g.mousePriority = !g.mousePriority;
      syncMousePriority();
      g.relayout();
      break;
    case B_CHAT: setChatOpen(!g.chatOpen); break;
    case B_CHAT_CLOSE: setChatOpen(false); break;
    case B_CONTROL: panelAction(firstAction().id); break;
    case B_SCREEN: if (g.engine && g.viewScreens > 1) g.engine->chooseScreen((g.viewScreen + 1) % g.viewScreens); break;
    case B_PANEL_MAIN: panelAction(g.panelView.main.id); break;
    case B_PANEL_SECOND: panelAction(g.panelView.second.id); break;
    case B_PANEL_FILES:
    case B_FILES: showFiles(); break;
    case B_PANEL_START: g.openStart(g.filesHost); break;
    case B_PANEL: setPanelOpen(!g.panelOpen); break;
    case B_PANEL_CLOSE: setPanelOpen(false); break;
    case B_PANEL_LEAVE:
    case B_LEAVE: leavePressed(); break;
    case B_QUIT: quitApp(); break;
    case B_FULL: toggleFullscreen(); break;
    case B_MUTE: setMuted(!g.muted); break;
    case B_SPATIAL: setSpatial(!g.spatial); break;
  }
  g.animate();
}

/* ------------------------------------------------ window procedures */

LRESULT CALLBACK videoProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_LBUTTONDBLCLK:
      if (!g.capturing) toggleFullscreen(); // (driven, the double click is the other computer's)
      return 0;
    case WM_LBUTTONDOWN:
      SetFocus(g.wnd);
      if (g.viewControl == "granted") startCapture();
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) != HTCLIENT || !arrowHidden()) return DefWindowProcW(h, msg, wp, lp);
      SetCursor(nullptr);
      return TRUE;
    case WM_ERASEBKGND: return 1; // the swap chain draws
    default: return DefWindowProcW(h, msg, wp, lp);
  }
}

/** The text boxes: Enter starts what the box is for; the focus ring follows them. */
LRESULT CALLBACK editProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
  const int box = int(id);
  if (msg == WM_GETDLGCODE) { // (Enter and Escape are for the box: IsDialogMessage would take them)
    const MSG* m = reinterpret_cast<const MSG*>(lp);
    const LRESULT code = DefSubclassProc(h, msg, wp, lp);
    return m && m->message == WM_KEYDOWN && (m->wParam == VK_RETURN || m->wParam == VK_ESCAPE) ? code | DLGC_WANTMESSAGE : code;
  }
  if (msg == WM_KEYDOWN && wp == VK_RETURN) {
    if (!g.enter(box) && box == ID_NAME) SetFocus(g.edit(ID_CHAT)); // (keeps the name: it loses the focus)
    return 0;
  }
  if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
    if (box >= ID_MODAL_EDIT && box <= ID_MODAL_EDIT3) g.closeModal(false);
    else if (box == ID_CHAT || box == ID_NAME) SetFocus(g.wnd); // back to the picture's keys (F, M, S, C, K)
    return 0;
  }
  if (msg == WM_CHAR && (wp == VK_RETURN || wp == 10 || wp == VK_ESCAPE)) return 0; // no beep
  if (msg == WM_KILLFOCUS && box == ID_NAME) commitName();
  if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
    if (msg == WM_SETFOCUS) {
      g.focus = box;
      stopCapture(panel::Stop::Button); // (what is typed here is not for the other computer)
    } else if (g.focus == box) {
      g.focus = ID_NONE;
    }
    g.animate();
  }
  if (msg == WM_NCDESTROY) RemoveWindowSubclass(h, editProc, id);
  return DefSubclassProc(h, msg, wp, lp);
}

void makeEdit(int id, DWORD style, int limit, const std::wstring& text, const std::wstring& cue) {
  HWND h = CreateWindowExW(0, L"EDIT", text.c_str(), WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | style, 0, 0, 10, 10, g.wnd, reinterpret_cast<HMENU>(intptr_t(id)), g.inst,
                           nullptr);
  SendMessageW(h, WM_SETFONT, WPARAM(g.editFont), TRUE);
  SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
  if (limit > 0) SendMessageW(h, EM_LIMITTEXT, WPARAM(limit), 0);
  SetWindowSubclass(h, editProc, UINT_PTR(id), 0);
  g.edits[id] = h;
  g.cueBox(id, cue);
}

void makeEditFont() {
  HFONT old = g.editFont;
  g.editFont = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                           L"Segoe UI");
  for (const auto& [id, h] : g.edits) SendMessageW(h, WM_SETFONT, WPARAM(g.editFont), TRUE);
  if (old) DeleteObject(old);
  g.placed.clear();
}

/** The screens there are now; the chosen one stays chosen where it still is (one plugged in may change their order). */
void listScreens() {
  const bool had = g.monitor >= 0 && g.monitor < int(g.monitors.size());
  const std::wstring was = had ? g.monitors[size_t(g.monitor)].device : std::wstring();
  g.monitors = listMonitors();
  g.screens.clear();
  for (const Monitor& m : g.monitors) g.screens.push_back(m.name);
  const int last = std::max(0, int(g.monitors.size()) - 1);
  g.monitor = std::min(int(std::min<DWORD>(loadDword(L"Monitor", 0), 64)), last);
  if (!had) return;
  for (size_t i = 0; i < g.monitors.size(); i++)
    if (g.monitors[i].device == was) g.monitor = int(i);
}

/** The desktop changed: the screen that is shared may have another size or place now – its picture and the pointer's follow. */
void followShared() {
  if (g.screen != Screen::Hosting || !g.host) return;
  for (const Monitor& m : g.monitors)
    if (m.device == g.shared.device && !EqualRect(&m.rect, &g.shared.rect)) {
      g.shared = m;
      if (g.injector) g.injector->setMonitor(m.rect);
      g.host->show(m.rect);
    }
}

void createControls() {
  makeEditFont();
  g.fieldBrush = CreateSolidBrush(kFieldGdi);
  // the Szobák tab keeps the code typed in it – after a restart too (a link holds the room's key: encrypted for this
  // Windows user)
  makeEdit(ID_CODE, 0, 0, loadSecret(L"WatchCode"), L"abc123 vagy link");
  makeEdit(ID_CHAT, 0, 500, L"", L"Üzenet…");
  makeEdit(ID_NAME, 0, 24, loadString(L"ChatName"), L"a neved a chatben");
  // the gate: signing in where an account's name is known, else a new account
  g.gateTab = loadString(L"AccountUser").empty() ? 0 : 1;
  makeEdit(ID_ACC_USER, 0, 32, loadString(L"AccountUser"), L"pl. anna");
  makeEdit(ID_ACC_PASS, ES_PASSWORD, 128, L"", g.gateTab == 0 ? L"legalább 10 karakter" : L"jelszó");
  makeEdit(ID_ACC_AGAIN, ES_PASSWORD, 128, L"", L"még egyszer");
  makeEdit(ID_ACC_CODE, ES_NUMBER, 6, L"", L"6 számjegy");
  makeEdit(ID_GUEST_LINK, 0, 0, L"", L"ideiglenes link vagy kód");
  for (int i = 0; i < int(kMostBoxes); i++) makeEdit(ID_MODAL_EDIT + i, 0, 0, L"", L"");
  // the rooms' passwords from before the accounts: not used any more
  saveSecret(L"RoomAccess", L"");
  saveSecret(L"WatchAccess", L"");
  RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, L"Remember");
  g.chatOpen = loadDword(L"ChatOpen", 1) != 0;
  g.video = CreateWindowExW(0, L"SSVideo", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, g.wnd, nullptr, g.inst, nullptr);
  g.audio = loadDword(L"Audio", 1) != 0;
  g.permanent = loadDword(L"Permanent", 0) != 0;
  g.spatial = loadDword(L"Spatial", 0) != 0;
  // Quality4 + Lossless: now. Before: Quality3 (its first entry was the lossless picture, the rest
  // these H.265 qualities) and Quality2 (all H.265; its first one, "Eredeti RGB", is "Eredeti" now)
  const DWORD none = 0xFFFFFFFF;
  const DWORD q4 = loadDword(L"Quality4", none), q3 = loadDword(L"Quality3", none), q2 = loadDword(L"Quality2", none);
  const DWORD old = q3 != none ? q3 : q2;
  g.lossless = loadDword(L"Lossless", q3 == 0 ? 1 : 0) != 0;
  const DWORD q = q4 != none ? q4 : old != none && old > 0 ? old - 1 : DWORD(kDefaultQuality);
  g.quality = int(std::min<DWORD>(q, DWORD(std::size(kQualities) - 1)));
  g.kind = int(std::min<DWORD>(loadDword(L"Kind", 0), DWORD(std::size(kKinds) - 1)));
  if (g.kind == kCinema) g.kind = kScreenShare; // (it was only another name of it)
  refreshLocalHid();
  listScreens();
  g.volume = float(std::min<DWORD>(loadDword(L"Volume", 100), 100)) / 100.0f;
  g.tab = int(std::min<DWORD>(loadDword(L"HomeTab", 0), DWORD(kSharePane)));
}

/** The bubble over the picture; a click opens the chat. */
LRESULT CALLBACK popProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_TIMER:
      fadeOver(g.pop);
      return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
      hidePop();
      setChatOpen(true);
      return 0;
    default: return DefWindowProcW(h, msg, wp, lp);
  }
}

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      g.wnd = h;
      g.dpi = GetDpiForWindow(h);
      createControls();
      if (!g.shots) g.resumeAccount();
      if (HMENU sys = GetSystemMenu(h, FALSE)) {
        AppendMenuW(sys, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sys, MF_STRING, kSysNew, L"Új ablak\tCtrl+N");
        AppendMenuW(sys, MF_STRING, kSysAbout, SS_PICK(L"A Zeylu névjegye", L"A Zeylu Teszt névjegye"));
      }
      SetTimer(h, TIMER_TICK, 1000, nullptr);
      if (!g.shots) checkUpdatesLater();
      return 0;
    case WM_DPICHANGED: {
      g.dpi = HIWORD(wp);
      makeEditFont();
      const RECT* r = reinterpret_cast<const RECT*>(lp);
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      g.relayout();
      return 0;
    }
    case WM_SIZE:
      g.placed.erase(-1);
      hidePop(); // (it was placed for the old size)
      hideNote();
      if (g.screen == Screen::Viewing && wp != SIZE_MINIMIZED) keepPictureWide(panel::controlKind(g.viewKind));
      invalidate();
      return 0;
    case WM_MOVE: // (what lies over the picture are windows of their own)
      hidePop();
      hideNote();
      placeFrame();
      return 0;
    case WM_FIT:
      g.fitPosted = false;
      fitWindow();
      return 0;
    case WM_CLOSE_FOR_UPDATE:
      g.keepRooms = true; // (the new version goes back into the room)
      DestroyWindow(h);
      return 0;
    case WM_CLOSE_QUIT:
      if (g.screen == Screen::Hosting) g.keepRooms = true; // (the viewers wait there 10 minutes, as when its window is closed)
      else g.forgetSaved();
      DestroyWindow(h);
      return 0;
    case WM_ACCOUNT_KEPT:
      if (!g.account.isObject() && !g.accBusy && !g.accResuming) {
        g.resumeAccount();
        g.relayout();
        updateChildren();
      }
      return 0;
    case WM_GETMINMAXINFO: {
      if (g.screen == Screen::Viewing) reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {px(640), px(400)};
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(h, &ps);
      paint();
      EndPaint(h, &ps);
      return 0;
    }
    case WM_CTLCOLOREDIT:
      SetBkColor(HDC(wp), kFieldGdi);
      SetTextColor(HDC(wp), kTextGdi);
      return LRESULT(g.fieldBrush);
    case WM_MOUSEMOVE: {
      float x = dip(GET_X_LPARAM(lp)), y = dip(GET_Y_LPARAM(lp));
      if (!g.tracking) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        g.tracking = true;
      }
      if (g.draggingVolume) setVolumeAt(x);
      if (g.point(x, y)) g.animate();
      return 0;
    }
    case WM_MOUSELEAVE:
      g.tracking = false;
      if (g.point(-1, -1)) g.animate();
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT && HWND(wp) == h) {
        SetCursor(LoadCursorW(nullptr, g.hover != ID_NONE ? IDC_HAND : IDC_ARROW));
        return TRUE;
      }
      return DefWindowProcW(h, msg, wp, lp);
    case WM_LBUTTONDOWN: {
      float x = dip(GET_X_LPARAM(lp)), y = dip(GET_Y_LPARAM(lp));
      g.pressed = g.hitAt(x, y);
      if (g.pressed == B_MONITOR || g.pressed == B_QUALITY) { // a pop-up's menu opens on the press
        SetFocus(h);
        onClick(g.pressed);
        return 0;
      }
      if (g.pressed == ID_NONE) SetFocus(h); // a click beside the text boxes takes the focus from them
      SetCapture(h);
      if (g.pressed == B_VOLUME) {
        g.draggingVolume = true;
        setVolumeAt(x);
      }
      g.animate();
      return 0;
    }
    case WM_LBUTTONUP: {
      ReleaseCapture();
      float x = dip(GET_X_LPARAM(lp)), y = dip(GET_Y_LPARAM(lp));
      int id = g.hitAt(x, y), was = g.pressed;
      g.pressed = ID_NONE;
      g.draggingVolume = false;
      if (id != ID_NONE && id == was && id != B_VOLUME) onClick(id);
      g.animate();
      return 0;
    }
    case WM_MOUSEWHEEL: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(h, &pt);
      float d = float(GET_WHEEL_DELTA_WPARAM(wp)) / 120.0f * 64.0f;
      if (g.chatList.contains(dip(pt.x), dip(pt.y))) g.chatBackTarget = std::max(0.0f, g.chatBackTarget + d); // the chat: back and forth
      else if (g.panelList.contains(dip(pt.x), dip(pt.y))) g.panelScrollTarget = std::max(0.0f, g.panelScrollTarget - d);
      else g.scrollTarget = std::max(0.0f, g.scrollTarget - d);
      g.animate();
      return 0;
    }
    case WM_INPUT:
      if (g.capturing) onRawInput(HRAWINPUT(lp));
      else if (g.mouse.mode != MouseMode::Off)
        onLocalMouse(HRAWINPUT(lp), GET_RAWINPUT_CODE_WPARAM(wp) == RIM_INPUT);
      return DefWindowProcW(h, msg, wp, lp);
    case WM_DEVICECHANGE:
      if (wp == DBT_DEVNODES_CHANGED && g.gamingHost() && g.screen != Screen::Viewing)
        SetTimer(h, TIMER_HID, 450, nullptr);
      return DefWindowProcW(h, msg, wp, lp);
    case WM_ACTIVATE:
      if (LOWORD(wp) == WA_INACTIVE) {
        if (g.mouse.mode == MouseMode::Probe) { stopLocalMouse(); invalidate(); }
        stopCapture(panel::Stop::Window);
      }
      else if (g.gamingHost() && g.screen != Screen::Viewing) SetTimer(h, TIMER_HID, 200, nullptr);
      return DefWindowProcW(h, msg, wp, lp);
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_SYSCHAR:
    case WM_KEYUP:
    case WM_CHAR:
      if (g.capturing) return 0; // (Alt+F4 and the rest: the remote computer's)
      return DefWindowProcW(h, msg, wp, lp);
    case WM_KEYDOWN:
      if (g.capturing) return 0;
      if (g.modal.open) {
        if (wp == VK_ESCAPE) g.closeModal(false);
        // (a device's request comes up on its own, maybe while somebody is typing: only its button says yes)
        else if (wp == VK_RETURN && g.modal.pairId.empty() && g.modal.controlId.empty()) g.closeModal(true);
        return 0;
      }
      if (g.screen == Screen::Viewing && !(lp & (1 << 30))) { // (held down: once)
        if (wp == 'F' || (wp == VK_ESCAPE && g.fullscreen)) toggleFullscreen();
        else if (wp == 'S') {
          g.stats = !g.stats;
          tick();
        } else if (wp == 'M') setMuted(!g.muted);
        else if (wp == 'H') setSpatial(!g.spatial);
        else if (wp == 'C') setChatOpen(!g.chatOpen);
        else if (wp == 'K') setPanelOpen(!g.panelOpen);
      }
      return 0;
    case WM_TIMER:
      if (wp == TIMER_TICK) tick();
      if (wp == TIMER_ANIM) invalidate();
      if (wp == TIMER_MOUSE_TEST && g.mouse.mode == MouseMode::Probe) { stopLocalMouse(); invalidate(); }
      if (wp == TIMER_HID) {
        KillTimer(h, TIMER_HID);
        refreshLocalHid();
        if (g.gamingHost() && g.screen != Screen::Viewing) g.relayout();
      }
      return 0;
    case WM_AGENT_SETUP:
      g.agentSetUp(lp == 1, DWORD(wp));
      return 0;
    case WM_AGENT_RELOAD: // (another window of this app changed who may come in here)
      g.applyAccess();
      if (g.screen != Screen::Viewing) g.relayout();
      return 0;
    case WM_DISPLAYCHANGE: // (a screen plugged in or out, turned, or in another size: what can be shared, and what is)
      listScreens();
      followShared();
      if (g.screen != Screen::Hosting) g.relayout();
      return DefWindowProcW(h, msg, wp, lp);
    case WM_ACCOUNT: {
      std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
      if (int(wp) == g.accountRun) {
        g.accountEvent(Json::parse(*text));
        if (g.starts) g.starts->settle(g.account, g.filesHost);
        updatePanel(); // (the room's owner, and what waits for a yes, are of the account)
      }
      SecureZeroMemory(text->data(), text->size()); // (a new sign-in's token was in it)
      return 0;
    }
    case WM_ENGINE: {
      std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
      if (int(wp) == g.session) onEngineEvent(Json::parse(*text));
      return 0;
    }
    case WM_FILES: {
      const std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
      filesEvent(Json::parse(*text));
      return 0;
    }
    case WM_LATER: {
      const std::unique_ptr<std::function<void()>> what(reinterpret_cast<std::function<void()>*>(lp));
      (*what)();
      return 0;
    }
    case WM_PLACES: {
      const std::unique_ptr<std::map<std::string, std::string>> why(reinterpret_cast<std::map<std::string, std::string>*>(lp));
      g.placesTrying = false;
      if (std::exchange(g.placesAgain, false)) g.lookIntoPlaces(); // (the list changed meanwhile)
      else g.placesTried(*why);
      return 0;
    }
    case WM_UPDATE: {
      std::unique_ptr<UpdateInfo> u(reinterpret_cast<UpdateInfo*>(lp));
      if (wp) g.checking = false;
      if (u) {
        g.update = *u;
        g.updateVersion = u->version;
        g.updateNote = L"Új verzió érhető el.";
        if (g.screen == Screen::Home) g.relayout();
      } else {
        g.updateNote = wp == 2 ? L"Nem sikerült ellenőrizni. Próbáld újra." : L"Ez a legújabb verzió.";
      }
      refreshAbout();
      g.animate();
      return 0;
    }
    case WM_UPDATE_PROGRESS:
      g.updateProgress = int(wp);
      refreshAbout();
      g.animate();
      return 0;
    case WM_UPDATE_DONE:
      if (wp) {
        DestroyWindow(h); // the installer starts the new version
      } else {
        g.updating = false;
        g.updateProgress = -1;
        g.updateNote = L"A frissítés nem sikerült, ez a verzió maradt. Próbáld újra.";
        refreshAbout();
        g.animate();
      }
      return 0;
    case WM_COMMAND:
      // the code on the Szobák tab: kept as it is typed (see createControls) – but not a guest's own, which is good for once;
      // and what was wrong with the one before goes
      if (HIWORD(wp) == EN_CHANGE && (LOWORD(wp) == ID_CODE || LOWORD(wp) == ID_GUEST_LINK)) {
        const bool code = LOWORD(wp) == ID_CODE;
        const std::wstring typed = getText(HWND(lp));
        if (code) saveSecret(L"WatchCode", roomcode::guest(roomcode::read(narrow(typed))) ? L"" : typed);
        std::wstring& wrong = code ? g.joinErr : g.guestErr;
        if (!wrong.empty()) {
          wrong.clear();
          g.relayout();
        }
        return 0;
      }
      return DefWindowProcW(h, msg, wp, lp);
    case WM_SYSCOMMAND:
      if ((wp & 0xFFF0) == kSysAbout) {
        showAbout();
        return 0;
      }
      if ((wp & 0xFFF0) == kSysNew) {
        newWindow();
        return 0;
      }
      return DefWindowProcW(h, msg, wp, lp);
    case WM_CLOSE:
      if (g.screen == Screen::Hosting) {
        if (g.modal.open) g.closeModal(false);
        g.ask(L"Bezárod?", L"A szoba 10 percig megmarad, a nézők várnak benne: ha addig újra elindítod a Zeylu appot, ugyanott folytatódik a megosztás. "
                         L"Végleg a Megosztás vége gombbal zárhatod be.",
            L"Bezárás", L"Mégse", false, [h] {
              g.keepRooms = true;
              DestroyWindow(h);
            });
        return 0;
      }
      leaving(L"Bezárod?", L"Bezárás", [h] {
        g.forgetSaved(); // (a viewer's window closed: leaving the room)
        DestroyWindow(h);
      });
      return 0;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      // the computer shuts down or restarts: the room stays, the app goes back into it when it starts
      if (wp) {
        g.keepRooms = true;
        if (g.engine) g.engine->keepRoom();
        g.endSession(); // (whoever watches hears of it now: Windows ends the program without a word once this has returned)
        Sleep(150);
      }
      return 0;
    case WM_DESTROY:
      if (g.keepRooms && g.engine) g.engine->keepRoom(); // (the room is not closed: the app will be back)
      g.starts.reset();
      g.endSession();
      g.exchange.reset(); // (what is on its way is written down; it goes on in the next connection)
      Sleep(150); // the goodbye to the server leaves before the process ends
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(h, msg, wp, lp);
  }
}

/* ------------------------------------------------ dark menus (the pop-ups', the window menu) */

/** Windows' own menus in the dark: uxtheme's SetPreferredAppMode (ordinal 135 – not documented, but
 *  what the system's own apps use; from Windows 10 1903, before which 135 was something else). */
void darkMenus() {
  typedef LONG(WINAPI * GetVersionFn)(OSVERSIONINFOW*);
  typedef int(WINAPI * SetModeFn)(int);
  typedef void(WINAPI * FlushFn)();
  GetVersionFn version = nullptr;
  SetModeFn setMode = nullptr;
  FlushFn flush = nullptr;
  FARPROC p = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
  std::memcpy(&version, &p, sizeof version);
  OSVERSIONINFOW v{};
  v.dwOSVersionInfoSize = sizeof v;
  if (!version || version(&v) != 0 || v.dwBuildNumber < 18362) return;
  HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!ux) return;
  p = GetProcAddress(ux, MAKEINTRESOURCEA(135));
  std::memcpy(&setMode, &p, sizeof setMode);
  p = GetProcAddress(ux, MAKEINTRESOURCEA(136));
  std::memcpy(&flush, &p, sizeof flush);
  if (setMode) setMode(2); // ForceDark
  if (flush) flush();
}

/** The compact window in the middle of its screen, a little above (as the Mac's). */
void centerWindow() {
  RECT want{0, 0, px(Shell::widthOf(g.screen)), px(g.windowHeight())};
  AdjustWindowRectExForDpi(&want, DWORD(GetWindowLongPtrW(g.wnd, GWL_STYLE)), FALSE, DWORD(GetWindowLongPtrW(g.wnd, GWL_EXSTYLE)), g.dpi);
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(g.wnd, MONITOR_DEFAULTTOPRIMARY), &mi);
  const RECT& wa = mi.rcWork;
  int w = std::min<int>(want.right - want.left, wa.right - wa.left), h = std::min<int>(want.bottom - want.top, wa.bottom - wa.top);
  SetWindowPos(g.wnd, nullptr, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 3, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* ------------------------------------------------ screenshots (CI): every screen drawn and saved */

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

bool savePng(HDC dc, HBITMAP bmp, int w, int h, const std::wstring& path) {
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  std::vector<BYTE> pixels(size_t(w) * size_t(h) * 4);
  if (!GetDIBits(dc, bmp, 0, UINT(h), pixels.data(), &bi, DIB_RGB_COLORS)) return false;
  for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
  using Microsoft::WRL::ComPtr;
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> enc;
  ComPtr<IWICBitmapFrameEncode> frame;
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && SUCCEEDED(wic->CreateStream(&stream)) &&
         SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) && SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
         SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
         SUCCEEDED(frame->SetSize(UINT(w), UINT(h))) && SUCCEEDED(frame->SetPixelFormat(&format)) && IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA) &&
         SUCCEEDED(frame->WritePixels(UINT(h), UINT(w) * 4, UINT(pixels.size()), pixels.data())) && SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
}

/** The app's window as it is on the screen, with the windows over it: the frame, the note, the chat's bubble. */
bool shootScreen(const std::wstring& path) {
  RECT r;
  if (FAILED(DwmGetWindowAttribute(g.wnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) GetWindowRect(g.wnd, &r);
  const int w = r.right - r.left, h = r.bottom - r.top;
  if (w <= 0 || h <= 0) return false;
  HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
  HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
  HGDIOBJ old = SelectObject(mem, bmp);
  bool ok = BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT) != FALSE;
  SelectObject(mem, old);
  ok = savePng(mem, bmp, w, h, path) && ok;
  DeleteObject(bmp);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  return ok;
}

/** The window as Windows composes it (the title bar, what Direct2D drew, the text boxes) into a PNG. */
bool shoot(HWND h, const std::wstring& path) {
  RECT wr, vis;
  GetWindowRect(h, &wr);
  if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof vis))) vis = wr; // (without the invisible borders)
  int w = wr.right - wr.left, hh = wr.bottom - wr.top, cw = vis.right - vis.left, ch = vis.bottom - vis.top;
  if (w <= 0 || hh <= 0 || cw <= 0 || ch <= 0) return false;
  HDC screen = GetDC(nullptr);
  HDC whole = CreateCompatibleDC(screen), part = CreateCompatibleDC(screen);
  HBITMAP wb = CreateCompatibleBitmap(screen, w, hh), pb = CreateCompatibleBitmap(screen, cw, ch);
  HGDIOBJ o1 = SelectObject(whole, wb), o2 = SelectObject(part, pb);
  bool ok = PrintWindow(h, whole, PW_RENDERFULLCONTENT) != FALSE;
  BitBlt(part, 0, 0, cw, ch, whole, vis.left - wr.left, vis.top - wr.top, SRCCOPY);
  SelectObject(whole, o1);
  SelectObject(part, o2);
  ok = savePng(part, pb, cw, ch, path) && ok;
  DeleteObject(wb);
  DeleteObject(pb);
  DeleteDC(whole);
  DeleteDC(part);
  ReleaseDC(nullptr, screen);
  return ok;
}

/** A message to whom it belongs. The viewer's keys (F, S, M, H, C, K…) and a question's go to the window, whichever child
 *  has the focus – except what is typed into a text box. */
void dispatch(MSG& msg) {
  const bool ours = msg.hwnd == g.wnd || IsChild(g.wnd, msg.hwnd);
  if (msg.message == WM_KEYDOWN && ours) {
    const int box = msg.hwnd == g.wnd ? int(ID_NONE) : GetDlgCtrlID(msg.hwnd);
    const bool typing = g.modal.open ? box >= ID_MODAL_EDIT && box <= ID_MODAL_EDIT3 : box == ID_CHAT || box == ID_NAME;
    if (msg.wParam == 'N' && (GetKeyState(VK_CONTROL) & 0x8000) && !g.modal.open && !g.capturing && g.account.isObject()) {
      newWindow(); // Ctrl+N: another window
      return;
    }
    if (msg.wParam == 'J' && (GetKeyState(VK_CONTROL) & 0x8000) && !g.modal.open && !g.capturing && g.screen == Screen::Viewing) {
      showFiles(); // Ctrl+J: the files of the two computers
      return;
    }
    if (!typing && (g.modal.open || g.screen == Screen::Viewing)) {
      SendMessageW(g.wnd, WM_KEYDOWN, msg.wParam, msg.lParam);
      return;
    }
  }
  if (IsDialogMessageW(g.wnd, &msg)) return; // Tab between the text boxes
  TranslateMessage(&msg);
  DispatchMessageW(&msg);
}

void pumpFor(double ms) {
  double end = nowMs() + ms;
  MSG m;
  while (nowMs() < end) { // (the clock checked after each message: there may always be one more)
    if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      dispatch(m);
    } else {
      Sleep(5);
    }
  }
}

/** Keys pressed, as the keyboard's: to the box that has the focus. */
void pressKeys(std::initializer_list<int> keys) {
  for (int k : keys) {
    const LPARAM scan = LPARAM(MapVirtualKeyW(UINT(k), MAPVK_VK_TO_VSC)) << 16 | 1;
    PostMessageW(GetFocus(), WM_KEYDOWN, WPARAM(k), scan);
    PostMessageW(GetFocus(), WM_KEYUP, WPARAM(k), scan | LPARAM(0xC0000000));
    pumpFor(40); // (Enter may move the focus)
  }
}

bool grabScreen(const RECT& r, std::vector<BYTE>& pixels);

/** Is there something in this colour in a small window over the picture, on the screen, now? (No message is handled
 *  meanwhile: what its WM_PAINT or a timer would do later does not count.) */
bool overShows(const Over& o, const Color& want) {
  Sleep(100); // (Windows puts the screen together at its next frame)
  RECT r;
  std::vector<BYTE> p;
  if (!o.wnd || !IsWindowVisible(o.wnd) || !GetWindowRect(o.wnd, &r) || !grabScreen(r, p)) return false;
  int n = 0;
  for (size_t i = 0; i + 3 < p.size(); i += 4) // B, G, R, A
    if (std::abs(p[i + 2] - want.r * 255) < 40 && std::abs(p[i + 1] - want.g * 255) < 40 && std::abs(p[i] - want.b * 255) < 40) n++;
  return n > 60;
}

/** Made up, for the trial below: an account with its devices, its computers and its rooms. */
const char* kShotAccount = R"js({"type":"account","to":"account-login","user":"anna","totp":true,"computer":"pc","device":"pc","passkeys":[],
  "devices":[{"id":"pc","name":"DESKTOP-ANNA","os":"windows","added":1764000000000,"seen":1767080000000,"approved":true},
             {"id":"mac","name":"MacBook","os":"mac","added":1764200000000,"seen":1767050000000,"approved":true},
             {"id":"tel","name":"Böngésző (Chrome, Android)","os":"web","added":1767000000000,"seen":1767070000000,"approved":false}],
  "computers":[{"id":"pc","name":"DESKTOP-ANNA","os":"windows","online":true,"approved":true,"always":true,"own":true,"rooms":[]},
               {"id":"mac","name":"MacBook","os":"mac","online":true,"approved":true,"always":true,"own":true,"rooms":[{"code":"x7k2pd","kind":"remote"}]},
               {"id":"iroda","name":"Irodai gép","os":"windows","online":true,"approved":true,"always":true,"own":true,"locked":true,"rooms":[{"code":"zar333","kind":"remote"}]},
               {"id":"tv","name":"Nappali gép","os":"windows","online":true,"approved":true,"always":false,"own":false,"rooms":[{"code":"h3m8ws","kind":"screen"}]},
               {"id":"regi","name":"Régi laptop","os":"windows","online":false,"approved":true,"always":true,"own":true,"rooms":[]}],
  "rooms":[{"code":"h3m8ws","kind":"screen","permanent":true,"sharing":true,"live":true,"computer":"tv"},
           {"code":"own111","kind":"gaming","permanent":true,"sharing":false,"live":false,"computer":"pc"}]})js";

/** What is on the clipboard (or in a drag) as files, the way another program reads it. */
std::vector<std::wstring> filesIn(IDataObject* data) {
  std::vector<std::wstring> all;
  FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  STGMEDIUM m{};
  if (!data || FAILED(data->GetData(&f, &m))) return all;
  const HDROP drop = HDROP(m.hGlobal);
  const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
  for (UINT i = 0; i < n; i++) {
    std::wstring path(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
    path.resize(DragQueryFileW(drop, i, &path[0], UINT(path.size())));
    all.push_back(path);
  }
  ReleaseStgMedium(&m);
  return all;
}

/** … of the „Fájlok” window: a real one, with this computer's side real too (a folder made here); the other computer is
 *  made up. While control of it is given, nothing captured. */
void filesShots(const std::function<void(const wchar_t*, HWND)>& snap, const std::function<void(const char*, bool)>& check) {
  wchar_t temp[MAX_PATH + 1] = {};
  GetTempPathW(MAX_PATH, temp);
  const std::wstring top = std::wstring(temp) + L"Zeylu-kepek-" + std::to_wstring(GetCurrentProcessId()), sub = top + L"\\Nyaralás 2026", one = top + L"\\számla.pdf", two = top + L"\\előadás.pptx";
  CreateDirectoryW(top.c_str(), nullptr);
  CreateDirectoryW(sub.c_str(), nullptr);
  auto make = [](const std::wstring& path, size_t bytes) {
    const std::string part(bytes, 'x');
    if (FILE* f = _wfopen(path.c_str(), L"wb")) {
      std::fwrite(part.data(), 1, part.size(), f);
      std::fclose(f);
    }
  };
  make(one, 182000);
  make(two, 1500000);
  wchar_t whole[MAX_PATH + 1] = {}; // (the temporary folder's name may be a short one)
  g.shotFolder = narrow(GetLongPathNameW(top.c_str(), whole, MAX_PATH) ? whole : top.c_str());
  auto told = [](const char* json) { filesEvent(Json::parse(json).set("type", "files")); };
  auto until = [](const std::function<bool()>& there) {
    for (const double end = nowMs() + 5000; nowMs() < end && !there();) pumpFor(50);
    return there();
  };
  auto shown = [](int id) { return std::any_of(g.hits.begin(), g.hits.end(), [id](const Hit& h) { return h.id == id; }); };
  auto names = [] {
    std::string all;
    if (g.files)
      for (const filepanel::Row& r : g.files->panel.side(false).rows) all += (all.empty() ? "" : "|") + r.name;
    return all;
  };
  g.exchange = makeExchange(true, g.wnd, WM_FILES, "");
  viewingEvent(Json::object().set("type", "files-with").set("host", "irodai"));
  updatePanel();
  pumpFor(300);
  check("files: a button in the bar and on the panel", shown(B_FILES) && shown(B_PANEL_FILES) && g.panelView.files.id == "files");
  onClick(B_FILES);
  const HWND w = g.files ? g.files->handle() : nullptr;
  check("files: their own window, in front", w && IsWindowVisible(w) && GetForegroundWindow() == w);
  if (!w) return;
  check("files: this computer's folder, as it is on the disk", until([&] { return names() == "Nyaralás 2026|előadás.pptx|számla.pdf"; }));
  told(R"js({"what":"there","host":"irodai","files":true,"os":"windows","name":"Irodai gép","places":[
    {"id":"p","name":"Közös","path":"D:\\Közös","read":true,"write":true,"free":"512000000000"},{"id":"k","name":"Képek","path":"D:\\Képek","read":true,"write":false,"free":"512000000000"}]})js");
  snap(L"10e-files", w);
  // typed in its text boxes; the keys of the lists
  g.files->focusBox(ID_FIND_HERE);
  pressKeys({'S', 'Z', VK_OEM_MINUS, VK_BACK});
  const bool found = until([&] { return names() == "számla.pdf"; });
  check(("files: a name typed is looked for in the folder (\"" + narrow(g.files->boxText(ID_FIND_HERE)) + "\": " + names() + ")").c_str(), g.files->boxText(ID_FIND_HERE) == L"sz" && found);
  snap(L"10f-files-search", w);
  pressKeys({VK_ESCAPE});
  check("files: Escape: the folder again, the keys are the list's", until([&] { return names() == "Nyaralás 2026|előadás.pptx|számla.pdf"; }) && g.files->boxText(ID_FIND_HERE).empty() && GetFocus() == w);
  pressKeys({VK_END});
  check("files: End: the last one is chosen", g.files->chosen(false) == std::vector<size_t>{2});
  // the clipboard, as the File Explorer reads and fills it
  const std::wstring kept = widen(g.shotFolder) + L"\\számla.pdf";
  g.files->copyFiles({narrow(kept)});
  Microsoft::WRL::ComPtr<IDataObject> clip;
  check("files: copied, any other program finds the file on the clipboard", SUCCEEDED(OleGetClipboard(&clip)) && filesIn(clip.Get()) == std::vector<std::wstring>{kept} && g.files->copiedHere());
  check("files: … and so does this window", g.files->copiedFiles() == std::vector<std::string>{narrow(kept)});
  clip.Reset();
  copyText("más");
  check("files: other words copied since: not ours any more", !g.files->copiedHere() && g.files->copiedFiles().empty());
  // what is on its way, and a question about it
  const char* moving = R"js({"what":"transfers","list":[
    {"id":"a","put":true,"name":"Nyaralás 2026","more":1,"host":"irodai","hostName":"Irodai gép","placeName":"Közös","here":"","way":[],"state":"moving","why":"","files":412,"done":127,"bytes":"3400000000","safe":"1200000000","rate":48000000,"leftMs":46000},
    {"id":"b","put":false,"name":"számla.pdf","more":0,"host":"irodai","hostName":"Irodai gép","placeName":"Közös","here":"C:\\Users\\Anna\\Downloads","way":[],"state":"done","why":"","files":1,"done":1,"bytes":"182000","safe":"182000","ended":1798699980000}]})js";
  told(moving);
  snap(L"10g-files-running", w);
  check("files: on their way: counted", g.filesRunning == 1 && !g.filesNow.empty());
  const char* taken = R"js({"what":"ask","host":"irodai","id":"a","put":true,"name":"Nyaralás 2026","more":0,"need":"400","free":"5000000","short":false,"count":2,
    "list":[[1,"Nyaralás 2026/tó.jpg","3200000",1798699980000,"3100000",1798664700000,"same"],[2,"Nyaralás 2026/hegy.jpg","100",1798699980000,"100",0,"same"]]})js";
  told(R"js({"what":"transfers","list":[{"id":"a","put":true,"name":"Nyaralás 2026","more":0,"host":"irodai","hostName":"Irodai gép","placeName":"Közös","here":"","way":[],"state":"asking","files":2,"bytes":"3200100","safe":"0"}]})js");
  told(taken);
  snap(L"10h-files-question", w);
  // closed by its user; the question comes back by itself, unless the other computer is driven
  PostMessageW(w, WM_CLOSE, 0, 0);
  check("files: closed", until([] { return !g.files; }) && !IsWindow(w));
  told(R"js({"what":"ask","host":"irodai","id":"c","put":true,"name":"terv.pdf","more":0,"need":"100","free":"5000000","short":false,"count":1,"list":[[1,"terv.pdf","100",1798699980000,"100",0,"same"]]})js");
  check("files: a question opens the window again", g.files && IsWindowVisible(g.files->handle()));
  if (g.files) PostMessageW(g.files->handle(), WM_CLOSE, 0, 0);
  until([] { return !g.files; });
  SetForegroundWindow(g.wnd);
  pumpFor(200);
  g.capturing = true;
  told(R"js({"what":"ask","host":"irodai","id":"d","put":true,"name":"rajz.pdf","more":0,"need":"100","free":"5000000","short":false,"count":1,"list":[[1,"rajz.pdf","100",1798699980000,"100",0,"same"]]})js");
  check("files: driving the other computer, only a note over the picture", !g.files && overShows(g.note, cYellow));
  g.capturing = false;
  hideNote();
  // leaving while something is on its way
  pumpFor(300); // (the window opened again asked what there is: that is over)
  told(moving);
  if (g.filesRunning) onClick(B_LEAVE);
  check("files: leaving asks first", g.modal.open && g.modal.title == L"Bontod a kapcsolatot?" && g.screen == Screen::Viewing);
  snap(L"10i-files-leaving", g.wnd);
  g.closeModal(false);
  g.endFiles();
  g.exchange.reset();
  updatePanel();
  pumpFor(200);
  check("files: gone with their connection", !shown(B_FILES) && !shown(B_PANEL_FILES));
  DeleteFileW(one.c_str());
  DeleteFileW(two.c_str());
  RemoveDirectoryW(sub.c_str());
  RemoveDirectoryW(top.c_str());
}

/** … of the „Indítás és BIOS” windows: real ones. The account's other computer in them is made up, and nothing is asked of any;
 *  this one is really looked at, which changes nothing on it. */
void startShots(const std::function<void(const wchar_t*, HWND)>& snap, const std::function<void(const char*, bool)>& check) {
  auto window = [](const char* of) { return g.starts ? std::dynamic_pointer_cast<StartWindow>(g.starts->windowOf(of)) : nullptr; };
  auto shown = [](const Stage& s, int id) { return std::any_of(s.hits.begin(), s.hits.end(), [id](const Hit& h) { return h.id == id; }); };
  auto until = [](double ms, const std::function<bool()>& there) {
    for (const double end = nowMs() + ms; nowMs() < end && !there();) pumpFor(50);
    return there();
  };
  auto press = [](const std::shared_ptr<StartWindow>& w, int id) { // (as the mouse's messages come)
    if (!w) return;
    for (const Hit& h : w->hits) {
      if (h.id != id) continue;
      const float k = float(GetDpiForWindow(w->handle())) / 96;
      const LPARAM at = MAKELPARAM(int(h.r.cx() * k), int(h.r.cy() * k));
      const HWND wnd = w->handle();
      SendMessageW(wnd, WM_MOUSEMOVE, 0, at);
      SendMessageW(wnd, WM_LBUTTONDOWN, MK_LBUTTON, at);
      SendMessageW(wnd, WM_LBUTTONUP, 0, at);
      pumpFor(250);
      return;
    }
  };
  auto asked = [] { // (what the windows asked for since)
    std::string all;
    for (const std::string& one : std::exchange(g.shotAsked, {}))
      if (const Json r = Json::parse(one); r.has("check") || r.has("restart") || r.has("done") || r.has("wake")) all += (all.empty() ? "" : " ") + (r.has("restart") ? "restart=" + r["restart"].str("") : r.has("check") ? std::string("check") : r.has("wake") ? "wake" : "done");
    return all;
  };
  const double now = wallMs();
  Json facts = Json::parse(R"js({"biosDate":"05/12/2026","biosMaker":"LENOVO","biosVersion":"M3GKT42A","board":"3185","boardMaker":"LENOVO","body":"desktop","boot":"uefi","console":{"amt":false,"controller":false},
    "firmware":true,"maker":"LENOVO","model":"11T5S00000","nets":[{"armed":true,"can":true,"kind":"wire","mac":"A4:BB:6D:01:02:03","name":"Ethernet","up":true,"v4":["192.168.1.0/24"]}],
    "power":{"fast":true,"hiber":true,"s0ix":false,"s3":true,"s4":true},"right":true,"secure":true,"service":"running","version":"ThinkCentre M70s"})js");
  facts.set("at", now - 60e3);
  Json of = Json::parse(R"js({"type":"power","what":"of","host":"iroda","open":true,"can":true,"os":"windows","name":"Irodai gép","locked":false,"checking":false})js");
  of.set("report", Json::object().set("facts", facts).set("trials", Json::object()).set("rows", power::rows(facts, Json::object())));
  auto told = [&](const char* state, Json times) {
    if (*state) of.set("way", Json::object().set("how", "windows").set("state", state).set("why", "").set("times", std::move(times)));
    filesEvent(of);
  };
  auto at = [&](const char* state, double ms) { return Json::array().push(state).push(ms); };

  viewingEvent(Json::object().set("type", "files-with").set("host", "iroda"));
  filesEvent(Json::parse(R"js({"type":"files","what":"there","host":"iroda","files":false,"os":"windows","name":"Irodai gép"})js"));
  pumpFor(200);
  check("start: a button on the panel of a PC that is watched", shown(g, B_PANEL_START));
  onClick(B_PANEL_START);
  const std::shared_ptr<StartWindow> w = window("iroda");
  check("start: a window of its own, in front", w && IsWindowVisible(w->handle()) && GetForegroundWindow() == w->handle());
  if (!w) return;
  told("", Json());
  snap(L"10j-start", w->handle());
  asked();
  pressKeys({VK_TAB, VK_RETURN});
  check("start: looked at again, with the keys", asked() == "check");
  press(w, S_RESTART);
  snap(L"10k-start-question", w->handle());
  pressKeys({VK_RETURN, VK_SPACE});
  check("start: a restart is asked about first, and a key pressed for something else is no answer", shown(*w, S_YES) && shown(*w, S_NO) && asked().empty());
  press(w, S_NO);
  check("start: … Mégse: nothing is asked of the computer", !shown(*w, S_YES) && asked().empty());
  press(w, S_RESTART);
  press(w, S_YES);
  check("start: … and once, when it is said", asked() == "restart=windows");
  // followed in the window that watches it: the note, then the picture's place, then the picture again
  g.picture = true;
  told("sent", Json::array().push(at("sent", now)));
  SetForegroundWindow(g.wnd);
  told("going", Json::array().push(at("sent", now)).push(at("going", now + 900)));
  check("start: accepted: said over the picture", overShows(g.note, cRemote) && g.noteOfWay);
  viewingEvent(Json::parse(R"js({"type":"view-state","picture":false,"text":"Várakozás a megosztóra…"})js"));
  told("gone", Json::array().push(at("sent", now)).push(at("going", now + 900)).push(at("gone", now + 9000)));
  check("start: gone: said in the picture's place, and the note is no longer over it", g.overlayText.find(L"magától visszajön") != std::wstring::npos && !IsWindowVisible(g.note.wnd));
  snap(L"10l-start-gone", g.wnd);
  check("start: … its button stays", shown(g, B_PANEL_START));
  told("back", Json::array().push(at("sent", now)).push(at("going", now + 900)).push(at("gone", now + 9000)).push(at("back", now + 80000)));
  viewingEvent(Json::parse(R"js({"type":"view-state","picture":true,"text":""})js"));
  told("seen", Json::array().push(at("sent", now)).push(at("going", now + 900)).push(at("gone", now + 9000)).push(at("back", now + 80000)).push(at("seen", now + 99000)));
  check("start: its desktop is here again: said", overShows(g.note, cOk));
  snap(L"10m-start-back", w->handle());
  check("start: the steps can be put away", shown(*w, S_DONE));
  PostMessageW(w->handle(), WM_CLOSE, 0, 0);
  check("start: closed", until(3000, [&] { return !window("iroda"); }) && !w->handle());
  // this computer itself
  g.openStart("");
  const std::shared_ptr<StartWindow> own = window("");
  lookHere();
  check("start: this computer, looked at right here", own && until(40000, [&] { return own->page().rows.size() == 8; }) && !shown(*own, S_RESTART) && !shown(*own, S_FIRMWARE));
  if (own) snap(L"10n-start-own", own->handle());
  g.starts.reset();
  check("start: with the app's end its windows go", own && !own->handle() && asked().empty());
  hideNote();
  g.endFiles();
  SetForegroundWindow(g.wnd);
  updatePanel();
  pumpFor(200);
}

/** --ui-shot <folder>: each screen as it looks with made-up content, saved as a PNG, and whether
 *  Direct2D drew it (a frame it refuses – a resource of another factory, say – fails: exit 1) – and what
 *  has to hold on them: without an account only the gate, what is typed goes where it is typed. */
int uiShots(const std::wstring& dir) {
  CreateDirectoryW(dir.c_str(), nullptr);
  double hold = 900; // (SS_SHOT_HOLD: longer, for a screenshot from outside, as under Wine)
  if (const char* e = std::getenv("SS_SHOT_HOLD")) hold = std::max(100.0, std::atof(e));
  std::string report;
  bool failed = false;
  auto snap = [&](const wchar_t* name, HWND h) {
    pumpFor(hold);
    bool saved = h && shoot(h, dir + L"\\" + name + L".png");
    const Canvas* on = h && h == g.about ? &g.aboutCanvas : g.files && h == g.files->handle() ? &g.files->canvas : &g.canvas;
    for (const char* of : {"iroda", ""})
      if (const auto w = g.starts ? std::dynamic_pointer_cast<StartWindow>(g.starts->windowOf(of)) : nullptr; w && h == w->handle()) on = &w->canvas;
    HRESULT drawn = on->lastResult();
    char line[200];
    std::snprintf(line, sizeof line, "%s: %s, drawn 0x%08lX\n", narrow(name).c_str(), saved ? "saved" : "not saved", static_cast<unsigned long>(drawn));
    report += line;
    if (FAILED(drawn)) failed = true;
  };
  auto check = [&](const char* what, bool ok) {
    report += std::string(ok ? "ok      " : "FAILED  ") + what + "\n";
    if (!ok) failed = true;
  };
  auto shown = [](int id) { return std::any_of(g.hits.begin(), g.hits.end(), [id](const Hit& h) { return h.id == id; }); };
  auto boxed = [](int id) { return IsWindowVisible(g.edit(id)) != FALSE; };
  auto type = [](int id, const wchar_t* text) { SetWindowTextW(g.edit(id), text); };

  // the gate: a new account
  SetForegroundWindow(g.wnd);
  snap(L"1-gate-new", g.wnd);
  check("signed out: only the gate", shown(B_ACC_LOGIN) && shown(B_GATE_HAVE) && shown(B_GUEST) && !shown(B_FOR_SCREEN) && !shown(B_JOIN) && !shown(B_TAB0) && !shown(B_TAB1) &&
                                         !shown(B_TAB2) && !shown(B_PROFILE) && !shown(B_NEW) && !boxed(ID_CODE));
  g.startSharing();
  check("signed out: no sharing", g.screen == Screen::Home && !g.engine);
  type(ID_ACC_USER, L"");
  SetFocus(g.edit(ID_ACC_USER));
  pressKeys({'A', 'N', 'N', 'A', VK_RETURN});
  check("the name typed, Enter goes to the password", g.boxText(ID_ACC_USER) == L"anna" && GetFocus() == g.edit(ID_ACC_PASS));
  pressKeys({'R', 'O', 'V', 'I', 'D', VK_RETURN, VK_RETURN});
  check("a short password is refused here", !g.accErr.empty() && !g.accBusy && !g.accountEngine);
  snap(L"2-gate-error", g.wnd);
  type(ID_GUEST_LINK, L"x7k2pd");
  onClick(B_GUEST);
  check("a guest needs an invitation", !g.guestErr.empty() && g.screen == Screen::Home && !g.engine);
  snap(L"2b-gate-guest-error", g.wnd);
  pressKeys({VK_BACK});
  check("… and what was wrong goes as it is typed again", g.guestErr.empty());
  type(ID_GUEST_LINK, L"");
  // signing in, with the authenticator's code; the kept sign-in while the server does not answer
  g.setGateTab(1);
  type(ID_ACC_PASS, L"jelszo-12345");
  g.accCodeNeeded = true;
  g.relayout();
  updateChildren();
  snap(L"3-gate-code", g.wnd);
  g.accCodeNeeded = false;
  g.accResuming = true;
  g.accWait = L"Nem érem el a szervert. Újrapróbálom…";
  g.relayout();
  updateChildren();
  snap(L"3b-gate-wait", g.wnd);
  g.accResuming = false;
  g.accWait.clear();
  // signed in: Gépek – the account's computers, watched or controlled
  g.accBusy = true;
  g.accountEvent(Json::parse(kShotAccount));
  snap(L"4-computers", g.wnd);
  auto row = [&](RowDoes what, const char* item) { return shown(g.rowId(what, item)); };
  check("signed in: the computers, and the ways to the other tabs", g.tab == kComputersPane && shown(B_TAB1) && shown(B_TAB2) && shown(B_PROFILE) && shown(B_NEW) &&
                                                                       !shown(B_ACC_LOGIN) && !shown(B_GUEST) && g.boxText(ID_ACC_PASS).empty());
  check("watching and controlling apart, only where each can be", row(RowDoes::Watch, "mac") && row(RowDoes::Control, "mac") && row(RowDoes::Watch, "tv") &&
                                                                      !row(RowDoes::Control, "tv") && !row(RowDoes::Control, "pc") && !row(RowDoes::Watch, "regi"));
  // Szobák: a code or a link
  onClick(B_TAB1);
  type(ID_CODE, L"");
  SetFocus(g.edit(ID_CODE));
  pressKeys({'X', '7', VK_RETURN});
  check("a code too short: said there, nothing starts", boxed(ID_CODE) && !g.joinErr.empty() && g.screen == Screen::Home && !g.engine && GetFocus() == g.edit(ID_CODE));
  snap(L"5-rooms", g.wnd);
  type(ID_CODE, L"");
  check("… and gone with it", g.joinErr.empty() && loadSecret(L"WatchCode").empty());
  // Megosztás: what it is for, then its settings
  const bool wasLossless = g.lossless;
  const int wasKind = g.kind;
  onClick(B_TAB2);
  snap(L"6-share", g.wnd);
  check("sharing: what it is for, first", shown(B_FOR_SCREEN) && shown(B_FOR_REMOTE) && shown(B_FOR_GAMES) && !shown(B_SHARE) && !boxed(ID_CODE));
  onClick(B_FOR_GAMES);
  snap(L"6b-share-games", g.wnd);
  check("a game: who plays", shown(B_FOR_REMOTE_GAME) && shown(B_FOR_LOCAL_GAME));
  onClick(B_FOR_LOCAL_GAME);
  snap(L"6c-share-local-game", g.wnd);
  check("played here: nobody gets the mouse", g.sessionType() == SessionType::LocalGaming && shown(B_SHARE));
  onClick(B_SHARE_BACK);
  onClick(B_SHARE_BACK);
  onClick(B_FOR_REMOTE);
  g.lossless = true; // the picture switch on: lossless, the quality list greyed out
  g.relayout();
  snap(L"6d-share-remote", g.wnd);
  check("the remote desktop's settings", g.sessionType() == SessionType::RemoteDesktop && shown(B_SHARE) && shown(B_MONITOR) && !shown(B_QUALITY));
  g.lossless = wasLossless;
  onClick(B_SHARE_BACK);
  onClick(B_FOR_SCREEN);
  g.setError(g.shareErr, L"A szerver megtelt, próbáld később.", "shareErr");
  snap(L"6e-share-error", g.wnd);
  g.shareErr.clear();
  // the profile: the devices; always available, and the app was updated: the service's copy is still the earlier version
  AgentNow now;
  now.on = now.there = true;
  now.service = AgentNow::Service::Running;
  now.said = L"Elérhető: a fiókod eszközei a Gépek fülön látják";
  g.agent = now;
  onClick(B_PROFILE);
  pumpFor(300);
  check("always available, this version: no word of an update", shown(B_AGENT) && shown(B_OWN_DEVICES) && shown(B_AGENT_CONTROL) && !shown(B_AGENT_UPDATE));
  check("a new device waits for a yes there", row(RowDoes::Approve, "tel") && !row(RowDoes::Approve, "mac") && row(RowDoes::RemoveDevice, "mac"));
  snap(L"7-profile", g.wnd);
  g.agent.old = L"2.2.100";
  g.relayout();
  snap(L"7b-profile-agent-old", g.wnd);
  check("always available, still the earlier version: said, with a button to update it", shown(B_AGENT_UPDATE) && shown(B_AGENT));
  g.agent = AgentNow{};
  g.relayout();
  snap(L"7c-profile-agent-off", g.wnd);
  check("… and off", shown(B_AGENT) && !shown(B_OWN_DEVICES));
  // a question with a text box: its password
  onClick(g.rowId(RowDoes::Approve, "tel"));
  snap(L"7d-question-password", g.wnd);
  check("a device is let in with the password: hidden as it is typed", g.modal.open && boxed(ID_MODAL_EDIT) && !boxed(ID_MODAL_EDIT2) && g.boxSecret(ID_MODAL_EDIT) &&
                                                                          GetFocus() == g.edit(ID_MODAL_EDIT) && shown(B_MODAL_OK) && !shown(B_AGENT));
  pressKeys({'X', 'Y', VK_ESCAPE});
  check("Escape: no, and nothing typed stays", !g.modal.open && g.boxText(ID_MODAL_EDIT).empty() && !boxed(ID_MODAL_EDIT));
  onClick(B_TAB0);
  // sharing, with two viewers
  g.live = true;
  g.kind = kScreenShare;
  g.roomLink = std::string(kDefaultServer) + "/#x7k2pd";
  g.show(Screen::Hosting);
  g.sharingEvent(Json::parse(R"js({"type":"status","text":"Kapcsolódva. A nézők a linkkel vagy a kóddal csatlakozhatnak.","kind":"ok"})js"));
  g.roomCode = L"x7k2pd";
  g.info = L"Kép: 2560×1440 · SLP1 RGB lossless · 60 FPS · 2,1 ms/kép · hang: sztereó";
  g.sharingEvent(Json::parse(R"js({"type":"viewers","list":[{"id":"a","n":1,"name":"Anna","state":"connected","path":"lan","fps":60,"kbps":18400,"rtt":3,"lat":21},
                                  {"id":"b","n":2,"state":"connecting"}]})js"));
  double at = double(std::time(nullptr)) * 1000;
  auto said = [&](const char* from, const char* name, const char* text, bool mine, double ago) {
    Json m = Json::object();
    m.set("from", from).set("name", name).set("text", text).set("mine", mine).set("host", std::string(from) == "host").set("at", at - ago * 60000);
    g.chat.push_back(chatLine(m));
  };
  said("v1", "Anna", "Hali! Mehet a film?", false, 3);
  said("host", "Tamás", "Mindjárt indul, hozom a popcornt 🍿", true, 2);
  said("v2", "Béla", "Itt vagyok én is. Szép a kép, semmi késés!", false, 1);
  snap(L"8-hosting", g.wnd);
  check("sharing: the temporary viewing's menu has its place", shown(B_INVITE) && g.controlRects.count(B_INVITE) != 0 && shown(B_DISMISS) && shown(B_STOP));
  SetFocus(g.edit(ID_CHAT));
  pressKeys({'S', 'Z', 'I', 'A', VK_RETURN});
  check("sharing: the chat typed, Enter sends it", g.boxText(ID_CHAT) == L"szia" && !g.chatNote.empty()); // (no room here: said under the box)
  type(ID_CHAT, L"");
  g.setChatNote(L"");
  onClick(B_STOP);
  snap(L"8b-question", g.wnd);
  check("a question hides the text boxes", g.modal.open && !boxed(ID_CHAT) && shown(B_MODAL_OK) && !shown(B_STOP));
  g.closeModal(false);
  g.sharingEvent(Json::parse(R"js({"type":"viewers","list":[]})js"));
  g.statusKind.clear();
  g.statusText = L"Kapcsolódás a szerverhez…";
  g.relayout();
  snap(L"8c-hosting-empty", g.wnd);
  // this computer controlled: nobody yet, the pairing open; asked for; then somebody
  g.kind = kRemoteDesktop;
  g.statusKind = "ok";
  g.statusText = L"Kapcsolódva.";
  g.pairingUntil = nowMs() + 120000;
  g.relayout();
  snap(L"8d-hosting-pairing", g.wnd);
  g.pairingUntil = 0;
  g.sharingEvent(Json::parse(R"js({"type":"control-request","id":"a","n":1,"name":"Anna","device":"MacBook","prompt":"p1"})js"));
  snap(L"8e-hosting-control-asked", g.wnd);
  pressKeys({VK_RETURN});
  check("control is asked for by name, and Enter does not say yes", g.modal.open && g.modal.controlId == "a" && g.modal.text.find(L"MacBook") != std::wstring::npos);
  g.closeModal(false);
  g.sharingEvent(Json::parse(R"js({"type":"control","id":"a","on":true,"n":1,"name":"Anna","device":"MacBook"})js"));
  snap(L"8f-hosting-controlled", g.wnd);
  check("controlled: by whom, and a button to take it back", g.controlBy == L"MacBook" && shown(B_TAKE_CONTROL));
  g.sharingEvent(Json::parse(R"js({"type":"control","id":"a","on":false})js"));
  g.kind = wasKind;

  // watching: the control panel of a computer that can be controlled
  g.overlayText = L"Csatlakozás a szobához…";
  g.viewInfo = L"Várakozás a képre…";
  g.watchRoom = "x7k2pd";
  g.viewKind = "remote";
  g.chatOpen = false;
  g.show(Screen::Viewing);
  updatePanel();
  snap(L"9-viewing-joining", g.wnd);
  g.inRoom = true;
  g.picture = true;
  g.pictureText = "1920×1080 · 60 FPS · késés 9 ms · helyi hálózat";
  g.viewInfo = L"1920×1080 · 60 FPS · késés 9 ms · helyi hálózat · S: részletek";
  setPanelOpen(true);
  snap(L"10-panel-ask", g.wnd);
  check("in a control room: the panel, its buttons, the bar's", shown(B_PANEL_MAIN) && shown(B_CONTROL) && shown(B_PANEL_LEAVE) && shown(B_QUIT) && g.panelView.main.id == "ask");
  g.viewControl = "granted";
  g.viewScreens = 2;
  updatePanel();
  snap(L"10b-panel-here", g.wnd);
  check("control given: the switch to the other computer", g.panelView.main.id == "start" && g.panelView.second.id == "give-up");
  check("it has two screens: the button that changes them", shown(B_SCREEN));
  g.viewScreens = 1;
  g.capturing = true;
  updatePanel();
  const bool toldThere = overShows(g.note, cRemote) && !overShows(g.note, cOk);
  pumpFor(600);
  shootScreen(dir + L"\\10c-panel-there.png"); // (with the note over the picture)
  check("driven: the way back first, the note over the picture", g.panelView.main.id == "back" && shown(B_PANEL_MAIN) && shown(B_PANEL_SECOND) && toldThere);
  stopCapture(panel::Stop::Keys);
  check("back: the note tells it at once", overShows(g.note, cOk) && !overShows(g.note, cRemote));
  snap(L"10d-panel-back", g.wnd);
  // the desktop active (a click on it), the app's window still in sight: the switch back is told over the picture then too
  auto leaveApp = [] {
    SetForegroundWindow(GetShellWindow());
    pumpFor(300);
  };
  hideNote();
  leaveApp();
  showNote();
  check("another window active: the note is over the picture", overShows(g.note, cOk));
  int seen = 0;
  for (int i = 0; i < 10; i++) { // a new window each time: its very first picture
    DestroyWindow(g.note.wnd);
    g.note.wnd = nullptr;
    showNote();
    if (overShows(g.note, cOk)) seen++;
    pumpFor(50);
  }
  check(("a new window's first picture is seen: " + std::to_string(seen) + " of 10").c_str(), seen == 10);
  check("back: the log tells why", !g.capturing && g.panelLog.size() >= 3 && g.panelLog.front().detail.find(L"megnyomtad") != std::wstring::npos);
  // no picture has come yet, its circle turns: every window's timers get their turn beside it
  static int turns;
  turns = 0;
  g.animate();
  const UINT_PTR beside = SetTimer(nullptr, 0, 50, [](HWND, UINT, UINT_PTR, DWORD) { turns++; });
  for (const double end = nowMs() + 3000; nowMs() < end && turns < 4;) pumpFor(50); // (some 60 ms each, where a frame is drawn quickly)
  KillTimer(nullptr, beside);
  check(("waiting for the picture: a timer gets its turn beside the circle, " + std::to_string(turns) + " times").c_str(), g.animTimer && turns >= 4);
  filesShots(snap, check);
  startShots(snap, check);
  // what is typed in the chat is not a shortcut of the viewer's; without a text box it is
  setChatOpen(true);
  g.panelOpen = true;
  updatePanel();
  SetFocus(g.edit(ID_CHAT));
  const bool muted = g.muted;
  pressKeys({'F', 'M', 'S', 'K', 'C'});
  check("watching: the chat can be typed in", g.boxText(ID_CHAT) == L"fmskc" && !g.fullscreen && g.muted == muted && g.panelOpen && g.chatOpen);
  type(ID_CHAT, L"");
  pressKeys({VK_ESCAPE});
  check("Escape gives the keys back to the picture", GetFocus() == g.wnd);
  pressKeys({'K'});
  check("K closes the control panel", !g.panelOpen);
  // held down: the keyboard repeats it, the viewer does it once
  const bool stats = g.stats;
  for (int i = 0; i < 4; ++i) PostMessageW(g.wnd, WM_KEYDOWN, 'S', LPARAM(MapVirtualKeyW('S', MAPVK_VK_TO_VSC)) << 16 | 1 | (i ? 1 << 30 : 0));
  pumpFor(60);
  check("a letter held down: once", g.stats != stats);
  g.stats = stats;
  // a computer not paired yet: its link is asked for
  setChatOpen(false);
  g.picture = false;
  g.unpaired = true;
  g.viewControl = "off";
  g.overlayText = L"Ezt az eszközt még nem párosították ezzel a géppel.";
  g.panelOpen = true;
  updatePanel();
  snap(L"11-panel-unpaired", g.wnd);
  check("not paired: the pairing first", g.panelView.main.id == "pair");
  pairHere();
  snap(L"11b-pairing-link", g.wnd);
  pressKeys({'X', '7', 'K', VK_RETURN});
  check("a question can be typed in, Enter says yes", g.modal.open && g.modal.boxes.empty() && g.boxText(ID_MODAL_EDIT).empty());
  g.closeModal(false);
  // a guest, watching only; a game driven; a narrow window
  g.unpaired = false;
  g.picture = true;
  g.viewKind = "screen";
  g.guest = true;
  g.guestUntil = at + 45 * 60000;
  g.watchRoom = "h3m8ws~vendeg";
  updatePanel();
  snap(L"12-panel-guest", g.wnd);
  check("a guest only watches", g.panelView.main.id.empty() && !shown(B_CONTROL) && !shown(B_PANEL_MAIN));
  g.guest = false;
  g.guestUntil = 0;
  g.viewKind = "gaming";
  g.viewControl = "granted";
  g.watchRoom = "x7k2pd";
  updatePanel();
  SetWindowPos(g.wnd, nullptr, 0, 0, px(660), px(520), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  snap(L"13-narrow", g.wnd);
  SetWindowPos(g.wnd, nullptr, 0, 0, px(1000), px(620), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  g.panelOpen = false;
  // the chat beside the picture, and over it while it is closed
  for (ChatLine& m : g.chat) m.mine = false;
  said("v3", "Cili", "Ez már a nézők chatje – itt is látszik, ki mit írt.", true, 0);
  setChatOpen(true, false);
  snap(L"14-viewing-chat", g.wnd);
  setChatOpen(false);
  g.unread = 2;
  leaveApp();
  showPop(g.chat.back());
  check("another window active: a new message shows over the picture at once", overShows(g.pop, cText));
  snap(L"14b-viewing-chat-closed", g.wnd);
  shootScreen(dir + L"\\14c-chat-bubble.png"); // (with the message over the picture)
  hidePop();
  g.unread = 0;
  g.chat.clear();
  g.picture = false;
  // signed out meanwhile: the gate again
  g.show(Screen::Home);
  g.accountEvent(Json::parse(R"js({"type":"account","user":null,"reason":"signed-out"})js"));
  pumpFor(400);
  check("signed out again: only the gate", shown(B_ACC_LOGIN) && !shown(B_TAB1) && !shown(B_PROFILE) && !shown(B_NEW) && !g.accErr.empty());
  showAbout();
  snap(L"15-about", g.about);
  quitApp();
  pumpFor(400);
  check("the app quits", !IsWindow(g.wnd));
  if (FILE* f = _wfopen((dir + L"\\ui-check.txt").c_str(), L"w")) {
    std::fputs(report.c_str(), f);
    std::fclose(f);
  }
  return failed ? 1 : 0;
}

/** What a part of the screen shows (as Windows composed it: what a person sees there). */
bool grabScreen(const RECT& r, std::vector<BYTE>& pixels) {
  int w = r.right - r.left, h = r.bottom - r.top;
  if (w <= 0 || h <= 0) return false;
  HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
  HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
  HGDIOBJ old = SelectObject(mem, bmp);
  bool ok = BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT) != FALSE;
  SelectObject(mem, old);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  pixels.assign(size_t(w) * size_t(h) * 4, 0);
  ok = ok && GetDIBits(mem, bmp, 0, UINT(h), pixels.data(), &bi, DIB_RGB_COLORS);
  DeleteObject(bmp);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  return ok;
}

/** --ui-watch <server> <code> <folder> (CI): the app watches a room as a person would – its window,
 *  the video in it – and the screen there is looked at: the exit code says whether the picture
 *  shows (the test stream's colour bars, each where it belongs), the window is saved to look at. */
int uiWatch(const std::string& server, const std::string& code, const std::wstring& dir) {
  CreateDirectoryW(dir.c_str(), nullptr);
  g.server = server;
  g.watch(code, false, false);
  double until = nowMs() + 25000;
  while (nowMs() < until && !(g.picture && g.player && g.player->hasPicture())) pumpFor(100);
  bool pictured = g.player && g.player->hasPicture();
  pumpFor(2500); // more frames; the fade-in over
  // the chat: a message to the room comes back as ours (through the server, the engine, the window)
  bool chatted = false;
  if (g.engine) {
    g.engine->sendChat("Szia a Windows appból! 👋");
    double chatUntil = nowMs() + 5000;
    while (nowMs() < chatUntil && !chatted) {
      pumpFor(100);
      for (const ChatLine& m : g.chat) chatted = chatted || (m.mine && m.text == L"Szia a Windows appból! 👋");
    }
  }
  SetWindowPos(g.wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
  SetForegroundWindow(g.wnd);
  pumpFor(600);
  // … and typed, as a person does: the keys are the chat's, not the viewer's shortcuts
  bool typed = false;
  setChatOpen(true);
  pressKeys({'S', 'Z', 'I', 'A', VK_RETURN});
  for (double typeUntil = nowMs() + 5000; nowMs() < typeUntil && !typed;) {
    pumpFor(100);
    for (const ChatLine& m : g.chat) typed = typed || (m.mine && m.text == L"szia");
  }
  SetFocus(g.wnd);
  // the video's area: its own window (the chat panel is beside it), on the screen
  RECT vr;
  GetWindowRect(g.video, &vr);
  RECT area{vr.left + 8, vr.top + 8, vr.right - 8, vr.bottom - 8};
  std::vector<BYTE> pixels;
  bool grabbed = grabScreen(area, pixels);
  size_t bright = 0, total = pixels.size() / 4;
  for (size_t i = 0; i < pixels.size(); i += 4) bright += std::max({pixels[i], pixels[i + 1], pixels[i + 2]}) > 60 ? 1 : 0;
  double share = total ? double(bright) / double(total) : 0;
  // bright is not enough (one colour all over passed): the test stream's six bars – red, green, yellow,
  // blue, magenta, cyan – must be there, each by the median of its column's lower part (things move
  // over them), found in the picture's box (around it the letterbox's black)
  int bars = 0;
  int w = area.right - area.left, h = area.bottom - area.top;
  if (grabbed && w > 0 && h > 0) {
    auto at = [&](int x, int y) { return &pixels[(size_t(y) * size_t(w) + size_t(x)) * 4]; }; // B, G, R, A
    auto lit = [&](int x, int y) { const BYTE* p = at(x, y); return std::max({p[0], p[1], p[2]}) > 40; };
    int x0 = 0, x1 = w - 1, y0 = 0, y1 = h - 1;
    while (x0 < x1 && !lit(x0, h / 2)) x0++;
    while (x1 > x0 && !lit(x1, h / 2)) x1--;
    while (y0 < y1 && !lit(w / 2, y0)) y0++;
    while (y1 > y0 && !lit(w / 2, y1)) y1--;
    static const int kBars[6][3] = {{255, 0, 0}, {0, 255, 0}, {255, 255, 0}, {0, 0, 255}, {255, 0, 255}, {0, 255, 255}};
    for (int b = 0; b < 6; b++) {
      int x = x0 + (x1 - x0) * (2 * b + 1) / 12, c[3][28];
      for (int k = 0; k < 28; k++) {
        const BYTE* p = at(x, y0 + (y1 - y0) * (k + 12) / 40);
        c[0][k] = p[2];
        c[1][k] = p[1];
        c[2][k] = p[0];
      }
      int off = 0;
      for (int i = 0; i < 3; i++) {
        std::nth_element(c[i], c[i] + 14, c[i] + 28);
        off = std::max(off, std::abs(c[i][14] - kBars[b][i]));
      }
      if (off < 80) bars++;
    }
  }
  shoot(g.wnd, dir + L"\\watch.png");
  // the control panel beside the picture, as in a room to control (this one is not: nothing goes there): this
  // computer driven, then the other one – an orange frame round the picture, on the screen –, and back
  auto framedEdges = [] {
    RECT v;
    GetWindowRect(g.video, &v);
    std::vector<BYTE> p;
    if (!IsWindowVisible(g.video) || !grabScreen(v, p)) return -1;
    const int vw = v.right - v.left, vh = v.bottom - v.top;
    const POINT edge[4] = {{vw / 2, 1}, {vw / 2, vh - 2}, {1, vh / 2}, {vw - 2, vh / 2}};
    int n = 0;
    for (const POINT& e : edge) {
      const BYTE* c = &p[(size_t(e.y) * size_t(vw) + size_t(e.x)) * 4]; // B, G, R, A
      if (std::abs(c[2] - 0xFF) < 24 && std::abs(c[1] - 0x9F) < 24 && std::abs(c[0] - 0x0A) < 24) n++;
    }
    return n;
  };
  g.viewKind = "remote";
  g.viewControl = "granted";
  setPanelOpen(true);
  pumpFor(900);
  shootScreen(dir + L"\\watch-panel-here.png");
  const int before = framedEdges();
  auto barSays = [](const wchar_t* text) { return g.viewInfo.rfind(text, 0) == 0; };
  // Our arrow over that picture (1: seen): there while it is only watched, gone at once when it is driven – the other
  // computer's own one is in the picture –, and back before the mouse moves. (Where Windows lets the pointer be put there,
  // and no other window lies over it.)
  RECT over;
  GetWindowRect(g.video, &over);
  const POINT middle{(over.left + over.right) / 2, (over.top + over.bottom) / 2};
  POINT was{}, at{};
  GetCursorPos(&was);
  SetCursorPos(middle.x, middle.y);
  pumpFor(100);
  const bool pointed = GetCursorPos(&at) && at.x == middle.x && at.y == middle.y && WindowFromPoint(at) == g.video && GetForegroundWindow() == g.wnd;
  auto arrow = [] { return GetCursor() ? 1 : 0; };
  const int arrowWatching = arrow();
  startCapture();
  const int arrowDriving = arrow();
  const bool captured = g.capturing, barThere = barSays(L"A távoli gépet irányítod"), noteThere = overShows(g.note, cRemote);
  const int atOnce = framedEdges();
  pumpFor(700);
  const int during = framedEdges();
  shootScreen(dir + L"\\watch-panel-there.png");
  stopCapture(panel::Stop::Button);
  const int arrowBack = arrow();
  SetCursorPos(was.x, was.y);
  const bool barBack = barSays(L"Irányítás: kattints a képre"), noteBack = overShows(g.note, cOk) && !overShows(g.note, cRemote);
  pumpFor(300);
  const int after = framedEdges();
  shootScreen(dir + L"\\watch-panel-back.png");
  const bool paneled = captured && before == 0 && atOnce == 4 && during == 4 && after == 0 && barThere && barBack && noteThere && noteBack;
  VideoPlayer::Stats st = g.player ? g.player->stats() : VideoPlayer::Stats{};
  char report[600];
  std::snprintf(report, sizeof report,
                "our arrow over the picture %d/%d/%d (%s), picture %d, shown %d, grabbed %d, bright %.3f, bars %d/6, chat %d, typed %d, driven %d with the frame at %d/%d/%d/%d edges, the bar %d/%d and the note %d/%d telling it at once, %dx%d, %.0f FPS, decoding %s, latency %.1f ms\n",
                arrowWatching, arrowDriving, arrowBack, !pointed ? "not tried: the pointer could not be put there" : arrowWatching && !arrowDriving && arrowBack ? "right" : "WRONG",
                g.picture ? 1 : 0, pictured ? 1 : 0, grabbed ? 1 : 0, share, bars, chatted ? 1 : 0, typed ? 1 : 0, captured ? 1 : 0, before, atOnce, during, after, barThere ? 1 : 0, barBack ? 1 : 0, noteThere ? 1 : 0, noteBack ? 1 : 0, st.width, st.height, st.fps,
                st.hardware ? "GPU" : "CPU", st.latencyMs);
  if (FILE* f = _wfopen((dir + L"\\ui-watch.txt").c_str(), L"w")) {
    std::fputs(report, f);
    std::fclose(f);
  }
  g.forgetSaved(); // (a test room: not one to go back into)
  g.endSession();
  DestroyWindow(g.wnd);
  return pictured && share > 0.3 && bars >= 5 && chatted && typed && paneled ? 0 : 1;
}

/* ------------------------------------------------ the always-available host (--agent)
 *
 * Started by the service (service.cpp) in the signed-in user's session, as that user, when they turned "Állandó elérés"
 * on (Profil): no window, an icon in the notification area that always shows what it is doing, and stops it at once.
 * It shares the main screen as a remote desktop in the account's permanent room – this computer under Gépek –, where only
 * the devices paired with this computer come in, and (where its owner chose so) the account's own approved ones.
 * A locked screen: nobody controls it (the system's secure desktop is never touched). Exit 0: it is not wanted
 * here (off, quit from its menu) – the service starts it again only at the next sign-in. */

const UINT WM_AGENT_ENGINE = WM_APP + 20, WM_AGENT_TRAY = WM_APP + 21, WM_AGENT_STOP = WM_APP + 22, WM_AGENT_SCREEN = WM_APP + 24,
           WM_AGENT_FILES = WM_APP + 25; // (lParam: std::string*, what its exchange tells)
const int kAgentMenuOpen = 1, kAgentMenuOff = 2, kAgentMenuQuit = 3, kAgentMenuTake = 4, kAgentMenuDismiss = 5, kAgentMenuDevices = 6,
          kAgentMenuFiles = 100; // (and from here on: the transfers, each to be stopped)
const UINT_PTR TIMER_AGENT_RETRY = 1, TIMER_AGENT_TOKEN = 2;

struct Agent {
  HWND wnd = nullptr;
  bool smoke = false;          // CI (--smoke-agent): its token from a file, nothing written to the registry
  FILE* log = nullptr;
  std::string server, smokeToken, smokeRoom;
  std::unique_ptr<Engine> engine;
  std::unique_ptr<HostPipeline> host;
  std::unique_ptr<Injector> injector;
  std::vector<Monitor> monitors; // this computer's screens: who controls it may choose from them …
  size_t monitor = 0;            // … and the one that is shared
  int session = 0;
  std::string token;           // the account's sign-in it runs with …
  std::string refused;         // … and one the server did not take: not tried again (a new one is, once the app has it)
  std::wstring state;          // what the icon says
  std::string code;            // the room's code
  bool connected = false;      // … and the server is there
  bool locked = false, trayOn = false;
  Json account;                // {user, devices, device}: whether a new device waits for a yes
  Json viewers = Json::array();
  std::string controlId;       // who controls this computer
  std::wstring controlBy;
  std::shared_ptr<Exchange> exchange; // files, for the devices that come in: in the folders the owner chose, while that is on
  Json moving;                        // … what they do with them now (exchange.h: host)
  std::string smokeFiles;             // (CI: the folder that may be used)
  std::string askId, askPrompt; // the request to control that is asked about now
  HWND question = nullptr;     // … and its window
  UINT taskbarCreated = 0;
  int exitCode = 0;
};
Agent agent;

void agentLog(const std::string& s) {
  if (!agent.log) return;
  std::fprintf(agent.log, "%s\n", s.c_str());
  std::fflush(agent.log);
}

void agentTray(DWORD op, const std::wstring& balloon = L"") {
  NOTIFYICONDATAW nid{sizeof nid};
  nid.hWnd = agent.wnd;
  nid.uID = 1;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  nid.uCallbackMessage = WM_AGENT_TRAY;
  nid.hIcon = LoadIconW(g.inst, MAKEINTRESOURCEW(1));
  std::wstring tip = std::wstring(kAgentName) + L"\n" + agent.state;
  wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
  if (!balloon.empty()) {
    nid.uFlags |= NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, kAppName, _TRUNCATE);
    wcsncpy_s(nid.szInfo, balloon.c_str(), _TRUNCATE);
  }
  if (op == NIM_ADD) {
    agent.trayOn = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    agentLog(std::string("TRAY ") + (agent.trayOn ? "ok" : "failed"));
  } else if (agent.trayOn) {
    Shell_NotifyIconW(op, &nid);
  }
}

/** What it is doing: on the icon, in the app's profile (AgentState) and, for CI, in the log. */
void agentState(const std::wstring& s, const std::wstring& balloon = L"") {
  const bool changed = s != agent.state;
  if (!changed && balloon.empty()) return;
  agent.state = s;
  agentTray(NIM_MODIFY, balloon);
  if (!changed) return;
  if (!agent.smoke) {
    saveString(L"AgentState", s);
    saveDword(L"AgentStateAt", DWORD(std::time(nullptr)));
  }
  agentLog("STATE " + narrow(s));
}

std::string agentToken() { return agent.smoke ? agent.smokeToken : narrow(loadSecret(L"AccountToken")); }

/** The question about control cannot be answered any more: it closes (and what it says then is no answer). */
void agentControlClosed() {
  agent.askId.clear();
  agent.askPrompt.clear();
  if (agent.question) PostMessageW(agent.question, TDM_CLICK_BUTTON, IDNO, 0);
}

void agentStop() {
  if (agent.host) agent.host->stop();
  agent.session++;
  agent.engine.reset();
  agentControlClosed();
  agent.injector.reset();
  agent.host.reset();
  agent.code.clear();
  agent.connected = false;
  agent.controlId.clear();
  agent.controlBy.clear();
  agent.viewers = Json::array();
  agent.account = Json();
}

bool agentScreenLocked() {
  // the desktop that takes input now: not ours (Winlogon's, a secure desktop) while the screen is locked
  HDESK d = OpenInputDesktop(0, FALSE, GENERIC_READ);
  if (!d) return true;
  wchar_t name[64] = {};
  DWORD n = 0;
  bool ours = GetUserObjectInformationW(d, UOI_NAME, name, sizeof name - sizeof(wchar_t), &n) && _wcsicmp(name, L"Default") == 0;
  CloseDesktop(d);
  return !ours;
}

/** Its desktop cannot be shown, or it can again: who controls it waits, who had it start again hears how far that is. */
void agentLocked(bool yes) {
  agent.locked = yes;
  if (agent.engine) agent.engine->setControlLocked(yes);
  if (agent.exchange) agent.exchange->locked(yes);
}

/** Which folders, and which direction – in force at once, for what is on its way, too. */
void agentTellPlaces() {
  if (!agent.exchange) return;
  std::vector<places::Place> all;
  if (agent.smoke) all.push_back({agent.smokeFiles, "Próba"});
  else all = g.agentPlaces();
  agent.exchange->policy(places::policy(agent.smoke || g.agentFilesOn(), all));
}

void agentStart() {
  KillTimer(agent.wnd, TIMER_AGENT_RETRY);
  agentStop();
  if (kTestBuild && !agent.smoke) agent.server = serverToUse(); // (it may have been changed in the app, with the account)
  agent.token = agentToken();
  if (!agent.token.empty() && agent.token == agent.refused) { // (only a new one is tried)
    agent.token.clear();
    return;
  }
  if (agent.token.empty()) return agentState(L"Szünetel: lépj be a fiókodba a Zeylu appban");
  const DeviceIdentity me = deviceIdentity();
  if (g.deviceNotKept && !agent.smoke) { // (nobody could know this computer again)
    agent.token.clear();
    return agentState(L"Szünetel: a Windows nem őrzi meg ennek a gépnek a kulcsát, ezért nem tudja igazolni magát");
  }
  agent.monitors = listMonitors();
  agent.monitor = 0; // (the main screen)
  if (agent.monitors.empty()) {
    agentState(L"Nem találok képernyőt – újrapróbálom");
    SetTimer(agent.wnd, TIMER_AGENT_RETRY, 15000, nullptr);
    return;
  }
  const RECT screen = agent.monitors[0].rect;
  int session = ++agent.session;
  EngineConfig cfg;
  cfg.server = agent.server;
  cfg.webSocket = openAppWebSocket;
  cfg.accountToken = agent.token;
  introduce(cfg, true, agent.smoke);
  cfg.hevcDecode = VideoPlayer::hevcSupported();
  cfg.opusDecode = true;
  cfg.losslessVideo = false;
  cfg.hardware = false;
  cfg.encoderName = "H.265 HEVC";
  cfg.sessionType = SessionType::RemoteDesktop;
  cfg.alwaysOn = true;
  cfg.pairedDevice = [](const std::string& pub) { return pairedName(kPairedKey, pub); };
  // what the owner chose (Profil): the account's own devices without pairing; whether those that come in see the screen,
  // control it, copy files – and at once, or only after a yes at this computer
  cfg.ownDevices = !agent.smoke && loadDword(L"OwnDevices", 0) != 0;
  cfg.viewingAllowed = agent.smoke || g.agentViewOn();
  cfg.controlAllowed = agent.smoke || loadDword(L"AgentControl", 1) != 0;
  cfg.exchange = agent.exchange;
  cfg.unattendedControl = agent.smoke || loadDword(L"AgentUnattended", 1) != 0;
  cfg.textInput = true;
  EngineCallbacks cb;
  HWND wnd = agent.wnd;
  cb.event = [wnd, session](const Json& e) { PostMessageW(wnd, WM_AGENT_ENGINE, WPARAM(session), LPARAM(new std::string(e.dump()))); };
  agent.injector.reset(new Injector(screen));
  Injector* injector = agent.injector.get();
  cb.input = [injector](const input::Event& e) { injector->apply(e); };
  cb.inputPads = [injector] { return injector->prepare(); }; // (the virtual devices, where installed)
  cb.keyRepeat = [] { return Injector::keyRepeat(); };
  cb.doubleClick = [] { return int(GetDoubleClickTime()); };
  // this computer is shared as a whole here: who controls it looks at another of its screens when it wants to
  cb.screen = [wnd, session](int n) { PostMessageW(wnd, WM_AGENT_SCREEN, WPARAM(session), LPARAM(n)); };
  auto host = std::make_shared<HostPipeline*>(nullptr);
  cb.streaming = [host](bool on) { if (*host) (*host)->setStreaming(on); };
  cb.keyframe = [host] { if (*host) (*host)->keyframe(); };
  cb.bitrate = [host](double bps) { if (*host) (*host)->setBitrate(bps); };
  agent.engine.reset(new Engine(cfg, cb));
  agent.host.reset(new HostPipeline(*agent.engine));
  *host = agent.host.get();
  HostPipeline::Options o;
  o.monitor = screen;
  o.fps = 60;
  o.audio = true;
  agent.host->start(o);
  agent.engine->setScreens(int(agent.monitors.size()), 0);
  // the account's permanent room: the same code every time (kept), no entry password (the account's own devices)
  std::string room = agent.smoke ? agent.smokeRoom : narrow(loadString(L"AgentRoom"));
  size_t semi = room.find(';');
  agent.engine->setName(me.name);
  agent.engine->setRoomOptions(true, "");
  agent.engine->host("", semi == std::string::npos ? "" : room.substr(0, semi), semi == std::string::npos ? "" : room.substr(semi + 1));
  agentLocked(agentScreenLocked());
  agentState(L"Kapcsolódás a szerverhez…");
}

/** This screen from now on: its picture, and the places of the pointer. */
void agentShowScreen(size_t n) {
  if (!agent.engine || !agent.host || n >= agent.monitors.size()) return;
  agent.monitor = n;
  agentLog("SCREEN " + std::to_string(n + 1) + "/" + std::to_string(agent.monitors.size()));
  if (agent.injector) agent.injector->setMonitor(agent.monitors[n].rect);
  agent.host->show(agent.monitors[n].rect);
  agent.engine->setScreens(int(agent.monitors.size()), int(n));
}

/** A screen came, went, was turned, or has another size. The shared one goes on; one that is gone gives its place to the
 *  main one. */
void agentScreensChanged() {
  std::vector<Monitor> now = listMonitors();
  if (!agent.engine || !agent.host || now.empty()) return; // (none: all of them are off, they come back)
  const Monitor before = agent.monitor < agent.monitors.size() ? agent.monitors[agent.monitor] : Monitor{};
  size_t at = 0;
  for (size_t i = 0; i < now.size(); ++i)
    if (now[i].device == before.device) at = i;
  const bool same = now[at].device == before.device && EqualRect(&now[at].rect, &before.rect);
  agent.monitors = std::move(now);
  agent.monitor = at;
  if (!same) return agentShowScreen(at);
  agent.engine->setScreens(int(agent.monitors.size()), int(at));
}

/** The account's sign-in is no good (any more): nothing is shared until the app signs in again. What the app keeps is the
 *  app's, and is never taken away here – only not tried again while it is the same. */
void agentSignedOut(const std::string& why) {
  agentStop();
  agent.refused = agent.token;
  agent.token.clear();
  agentState(why == "device-removed" ? L"Szünetel: ezt a gépet eltávolították a fiókodból – lépj be újra a Zeylu appban"
             : why == "signed-out"   ? L"Szünetel: kijelentkeztél a fiókodból – lépj be újra a Zeylu appban"
                                     : L"Szünetel: a belépésed lejárt – lépj be újra a Zeylu appban",
             L"Az állandó elérés szünetel: lépj be újra a Zeylu appban.");
}

std::wstring agentOnlineAs() {
  if (agent.locked) return L"Elérhető, a képernyő zárolva";
  if (!agent.controlId.empty()) return agent.controlBy + L" irányítja ezt a gépet";
  return toW(home::lookedAt(agent.viewers, agent.smoke || g.agentViewOn()));
}

/** … and files go on whatever else there is: said beside it. */
std::wstring agentOnline() { return agentOnlineAs() + (agent.moving["list"].size() ? L" · fájlmásolás folyik" : L""); }

void agentFilesEvent(const Json& e) {
  if (e["what"].str("") != "host") return;
  const bool was = agent.moving["list"].size() > 0;
  agent.moving = e;
  if (was != (agent.moving["list"].size() > 0)) agentLog(std::string("FILES ") + (was ? "end" : "begin"));
  if (agent.connected) agentState(agentOnline());
}

/** The question's window: over everything, and gone by itself once it cannot be answered. */
HRESULT CALLBACK agentAskProc(HWND h, UINT msg, WPARAM wp, LPARAM, LONG_PTR) {
  if (msg == TDN_CREATED) {
    agent.question = h;
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(h);
  } else if (msg == TDN_TIMER) { // (wp: how long it is up, ms)
    if (agent.askId.empty() || double(wp) >= kControlAnswerMs) agentControlClosed();
  } else if (msg == TDN_DESTROYED) {
    agent.question = nullptr;
  }
  return S_OK;
}

/** The owner wants to be asked: whoever is at this computer says yes or no. */
void agentAskControl(const Json& e) {
  const std::string id = e["id"].str(), prompt = e["prompt"].str("");
  if (!agent.askId.empty() || agent.question) { // (one question at a time: this one asks again if it still wants it)
    if (agent.engine) agent.engine->allowControl(id, false, prompt);
    return;
  }
  agent.askId = id;
  agent.askPrompt = prompt;
  const std::wstring title = toW(home::deviceName(e)) + L" szeretné irányítani ezt a gépet";
  const wchar_t* text = L"Ha engeded, az egerét és a billentyűzetét ez a gép úgy kapja, mintha itt nyomnák. Az óra melletti ikonnál bármikor visszaveheted az irányítást.";
  int answer = IDNO;
  typedef HRESULT(WINAPI * AskFn)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
  AskFn askWindow = nullptr;
  if (HMODULE controls = LoadLibraryW(L"comctl32.dll")) { // (its version 6 by the manifest; never freed: the app uses it)
    const FARPROC p = GetProcAddress(controls, "TaskDialogIndirect");
    std::memcpy(&askWindow, &p, sizeof askWindow);
  }
  if (askWindow) {
    const TASKDIALOG_BUTTON buttons[] = {{IDYES, L"Engedem"}, {IDNO, L"Nem"}};
    TASKDIALOGCONFIG c{};
    c.cbSize = sizeof c;
    c.hInstance = g.inst;
    c.dwFlags = TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
    c.pszWindowTitle = kAgentName;
    c.pszMainInstruction = title.c_str();
    c.pszContent = text;
    c.cButtons = UINT(std::size(buttons));
    c.pButtons = buttons;
    c.nDefaultButton = IDNO; // (it comes up on its own, maybe while somebody is typing)
    c.pfCallback = agentAskProc;
    if (FAILED(askWindow(&c, &answer, nullptr, nullptr))) answer = IDNO;
    agent.question = nullptr;
  } else {
    answer = MessageBoxW(nullptr, (title + L".\n\n" + text).c_str(), kAgentName, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND);
  }
  if (agent.askId != id || agent.askPrompt != prompt) return; // (over meanwhile: nothing pressed is an answer any more)
  agent.askId.clear();
  agent.askPrompt.clear();
  agentLog(std::string("CONTROL-ANSWER ") + (answer == IDYES ? "yes" : "no"));
  if (agent.engine) agent.engine->allowControl(id, answer == IDYES, prompt);
}

/** Waits, then starts again. */
void agentRetry(const std::wstring& why, UINT ms) {
  agentStop();
  agentState(why);
  SetTimer(agent.wnd, TIMER_AGENT_RETRY, ms, nullptr);
}

void agentEvent(const Json& e) {
  const std::string type = e["type"].str();
  if (type == "hosted") {
    agent.code = e["code"].str();
    agent.connected = true;
    const std::string room = agent.code + ";" + e["token"].str("");
    if (agent.smoke) agent.smokeRoom = room;
    else if (narrow(loadString(L"AgentRoom")) != room) saveString(L"AgentRoom", widen(room));
    agentLog("ROOM " + agent.code);
    agentState(agentOnline());
  } else if (type == "host-error") {
    const std::string c = e["code"].str("");
    agentLog("HOST-ERROR " + c);
    if (c == "auth" || c == "account") return agentSignedOut(""); // (auth: a server from before open registration)
    agentRetry(L"Nem érem el a szervert – újrapróbálom", c == "rate" ? 60000 : 15000);
  } else if (type == "account") {
    if (!e["user"].isString()) {
      agentLog("ACCOUNT - " + e["reason"].str(""));
      return agentSignedOut(e["reason"].str(""));
    }
    agentLog("ACCOUNT " + e["user"].str());
    agent.account = Json::object().set("user", e["user"]).set("devices", e["devices"]).set("device", e["device"]);
  } else if (type == "devices") {
    agent.account = Json::object().set("user", agent.account["user"]).set("devices", e["list"]).set("device", e["device"]);
  } else if (type == "closed") {
    const std::string why = e["reason"].str("");
    agentLog("CLOSED " + why);
    if (why == "replaced") return agentRetry(L"Szünetel: a Zeylu egy másik példánya teszi elérhetővé ezt a gépet", 60000);
    // (deleted in the account, or the server gave it up: a new one, with another code)
    if (agent.smoke) agent.smokeRoom.clear();
    else saveString(L"AgentRoom", L"");
    agentRetry(L"Újrakapcsolódom a szerverhez…", 5000);
  } else if (type == "status") {
    const bool gone = e["offline"].b(false);
    if (!gone && (e["kind"].str("") != "ok" || agent.code.empty())) return;
    agent.connected = !gone;
    agentState(gone ? L"Nincs kapcsolat a szerverrel – újrakapcsolódom" : agentOnline());
  } else if (type == "viewers") {
    agent.viewers = Json::array();
    for (const Json& v : e["list"].items())
      if (v["state"].str("") == "connected") agent.viewers.push(v);
    if (agent.connected) agentState(agentOnline());
  } else if (type == "dismissed") {
    const bool ok = e["ok"].b(false);
    agentLog(std::string("DISMISSED ") + (ok ? "ok" : "failed"));
    if (!ok) agentStart(); // (the room closes and opens again: nobody is left in it)
  } else if (type == "control") {
    const std::string id = e["id"].str("");
    if (e["on"].b(false)) {
      agent.controlId = id;
      agent.controlBy = toW(home::deviceName(e));
      agentLog("CONTROL on");
      agentState(agentOnline(), agent.controlBy + L" átvette a gép irányítását.");
    } else {
      if (id == agent.controlId) {
        agent.controlId.clear();
        agent.controlBy.clear();
      }
      agentLog("CONTROL off " + e["why"].str(""));
      if (agent.connected) agentState(agentOnline());
    }
  } else if (type == "control-request") {
    agentAskControl(e);
  } else if (type == "control-closed") {
    agentLog("CONTROL-CLOSED");
    if (!agent.askId.empty() && e["prompt"].str("") == agent.askPrompt) agentControlClosed();
  } else if (type == "control-locked") {
    agentLog(std::string("LOCKED ") + (e["locked"].b(false) ? "on" : "off"));
  }
}

/** The app the user installed (it says where it is), else this copy. */
void agentOpenApp(const wchar_t* with) {
  std::wstring app = loadString(L"AppPath");
  if (app.empty() || GetFileAttributesW(app.c_str()) == INVALID_FILE_ATTRIBUTES) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    app = self;
  }
  ShellExecuteW(nullptr, L"open", app.c_str(), with, nullptr, SW_SHOWNORMAL);
}

void agentMenu() {
  std::vector<MenuItem> items = {{0, agent.state, false, false}, {}};
  if (!agent.controlId.empty()) items.push_back({kAgentMenuTake, L"Irányítás visszavétele"});
  if (agent.viewers.size()) items.push_back({kAgentMenuDismiss, L"Kapcsolat bontása"});
  std::vector<std::string> moving; // what is copied now, each with a way to stop it
  for (const Json& h : agent.moving["list"].items()) {
    if (moving.size() >= 5) break;
    items.push_back({0, toW(filewords::hostRoute(h) + "  (" + filewords::hostLine(h) + ")"), false, false});
    items.push_back({kAgentMenuFiles + int(moving.size()), L"Átvitel leállítása"});
    moving.push_back(h["id"].str(""));
  }
  size_t waiting = 0;
  if (home::canApprove(agent.account))
    for (const home::Device& d : home::devices(agent.account)) waiting += d.approved ? 0 : 1;
  if (waiting) items.push_back({kAgentMenuDevices, waiting == 1 ? std::wstring(L"Új eszköz vár a jóváhagyásodra…") : std::to_wstring(waiting) + L" új eszköz vár a jóváhagyásodra…"});
  if (items.size() > 2) items.push_back({});
  items.push_back({kAgentMenuOpen, L"A Zeylu megnyitása"});
  items.push_back({kAgentMenuOff, L"Állandó elérés kikapcsolása"});
  items.push_back({kAgentMenuQuit, L"Kilépés (a következő bejelentkezésig)"});
  HMENU m = makeMenu(items);
  POINT pt;
  GetCursorPos(&pt);
  SetForegroundWindow(agent.wnd);
  const std::string controller = agent.controlId;
  const int chosen = int(TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, agent.wnd, nullptr));
  DestroyMenu(m);
  if (chosen == kAgentMenuTake && agent.engine) agent.engine->allowControl(controller, false);
  else if (chosen == kAgentMenuDismiss && agent.engine) agent.engine->dismissViewers();
  else if (chosen == kAgentMenuDevices) agentOpenApp(L"--profile");
  else if (chosen >= kAgentMenuFiles && agent.exchange) agent.exchange->stop(moving[size_t(chosen - kAgentMenuFiles)]);
  else if (chosen == kAgentMenuOpen) agentOpenApp(nullptr);
  if (chosen == kAgentMenuOff) saveDword(L"AgentEnabled", 0);
  if (chosen == kAgentMenuOff || chosen == kAgentMenuQuit) DestroyWindow(agent.wnd);
}

/** The app changed something: another sign-in (or none), or who may come in and what they may do. */
void agentReload() {
  if (agent.smoke) return;
  agentTellPlaces();
  const std::string now = agentToken();
  if (!agent.engine || now != agent.token) {
    if (now.empty() || now != agent.refused) agentStart();
    return;
  }
  agent.engine->setOwnDevices(loadDword(L"OwnDevices", 0) != 0);
  agent.engine->setViewingAllowed(g.agentViewOn());
  agent.engine->setControlAllowed(loadDword(L"AgentControl", 1) != 0);
  agent.engine->setUnattended(loadDword(L"AgentUnattended", 1) != 0);
  agent.engine->pairedChanged();
  if (agent.connected) agentState(agentOnline());
}

LRESULT CALLBACK agentProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_AGENT_ENGINE) {
    std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
    if (int(wp) == agent.session) agentEvent(Json::parse(*text));
    return 0;
  }
  if (msg == WM_AGENT_FILES) {
    const std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
    agentFilesEvent(Json::parse(*text));
    return 0;
  }
  if (msg == WM_AGENT_SCREEN) {
    if (int(wp) == agent.session) agentShowScreen(size_t(lp));
    return 0;
  }
  if (msg == WM_AGENT_TRAY) {
    const UINT ev = LOWORD(lp);
    if (ev == WM_CONTEXTMENU || ev == WM_RBUTTONUP || ev == NIN_SELECT || ev == NIN_KEYSELECT) agentMenu();
    return 0;
  }
  if (agent.taskbarCreated && msg == agent.taskbarCreated) { // (Explorer started again: the icon again)
    agentTray(NIM_ADD);
    return 0;
  }
  switch (msg) {
    case WM_WTSSESSION_CHANGE:
      if (wp == WTS_SESSION_LOCK || wp == WTS_CONSOLE_DISCONNECT || wp == WTS_REMOTE_CONNECT) agentLocked(true);
      else if (wp == WTS_SESSION_UNLOCK || wp == WTS_CONSOLE_CONNECT) agentLocked(agentScreenLocked());
      else return 0;
      if (agent.connected) agentState(agentOnline());
      return 0;
    case WM_TIMER:
      if (wp == TIMER_AGENT_RETRY) {
        KillTimer(wnd, TIMER_AGENT_RETRY);
        agentStart();
      } else if (wp == TIMER_AGENT_TOKEN) {
        const std::string now = agentToken(); // (another sign-in in the app, or none: that window may not have told it)
        if (now != agent.token && (now.empty() || now != agent.refused)) agentStart();
      }
      return 0;
    case WM_AGENT_RELOAD:
      agentReload();
      return 0;
    case WM_AGENT_LOOK:
      if (!agent.exchange || agent.smoke) return 0;
      agent.exchange->ask(Json::object().set("do", "power").set("look", true));
      return 1;
    case WM_DISPLAYCHANGE:
      agentScreensChanged();
      return 0;
    case WM_ENDSESSION: // (Windows shuts down, starts again, or this user signs out: it ends the program once this has returned)
      if (!wp) return 0;
      agentStop(); // whoever watches hears of it now, not when nothing has come for a while
      Sleep(150);
      return 0;
    case WM_AGENT_STOP: // the service ends it (it is stopping, or another user is at the screen)
    case WM_CLOSE:
      DestroyWindow(wnd);
      return 0;
    case WM_DESTROY:
      agentStop();
      agent.exchange.reset();
      agentTray(NIM_DELETE);
      if (!agent.smoke) saveString(L"AgentState", L"");
      WTSUnRegisterSessionNotification(wnd);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(wnd, msg, wp, lp);
}

/** --agent [--desk <name>] (from the service) and --smoke-agent <server> <token file> <seconds> <log> [a folder for files] (CI). */
int runAgent(int argc, wchar_t** argv) {
  agent.smoke = (argc == 6 || argc == 7) && std::wstring(argv[1]) == L"--smoke-agent";
  agent.server = g.server;
  if (agent.smoke) {
    agent.server = narrow(argv[2]);
    FILE* t = _wfopen(argv[3], L"r");
    char buf[256] = {};
    if (t) {
      if (!std::fgets(buf, sizeof buf, t)) buf[0] = 0;
      std::fclose(t);
    }
    agent.smokeToken = buf;
    while (!agent.smokeToken.empty() && (agent.smokeToken.back() == '\n' || agent.smokeToken.back() == '\r')) agent.smokeToken.pop_back();
    SecureZeroMemory(buf, sizeof buf);
    agent.log = _wfopen(argv[5], L"w");
    if (argc == 7) agent.smokeFiles = narrow(argv[6]);
  } else {
    // one for each user's session; only for whoever turned it on
    HANDLE one = CreateMutexW(nullptr, TRUE, SS_PICK(L"Local\\ScreeenAgent", L"Local\\ZeyluTesztAgent"));
    if (!one || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    if (loadDword(L"AgentEnabled", 0) == 0) return 0;
    SetProcessShutdownParameters(0x100, 0); // (when Windows starts again it asks this one last: until then it can tell how far that is)
  }
  WNDCLASSEXW wc{sizeof wc};
  wc.lpfnWndProc = agentProc;
  wc.hInstance = g.inst;
  wc.lpszClassName = kAgentClass;
  RegisterClassExW(&wc);
  agent.wnd = CreateWindowExW(0, kAgentClass, kAgentName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, g.inst, nullptr);
  if (!agent.wnd) return 1;
  agent.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
  WTSRegisterSessionNotification(agent.wnd, NOTIFY_FOR_THIS_SESSION);
  agentTray(NIM_ADD);
  agentLog("DEVICE " + base64Encode(deviceIdentity().key.pub.data(), 32));
  agentState(L"Indul…");
  if (!agent.smoke || !agent.smokeFiles.empty()) {
    power::Machine pc;
    if (!agent.smoke) pc = machine::here(serviceNow, std::make_shared<desk::Client>(argc == 4 ? argv[3] : L""));
    agent.exchange = makeExchange(false, agent.wnd, WM_AGENT_FILES, agent.smoke ? "" : filesNotes(), std::move(pc));
    agentTellPlaces();
  }
  // the service's signal to end (set when it stops, or when another user is at the screen)
  if (HANDLE stop = OpenEventW(SYNCHRONIZE, FALSE, svc::kStopEvent)) {
    HWND wnd = agent.wnd;
    std::thread([stop, wnd] {
      WaitForSingleObject(stop, INFINITE);
      PostMessageW(wnd, WM_AGENT_STOP, 0, 0);
      CloseHandle(stop);
    }).detach();
  }
  agentStart();
  if (!agent.smoke) SetTimer(agent.wnd, TIMER_AGENT_TOKEN, 30000, nullptr);
  if (agent.smoke) SetTimer(agent.wnd, 99, UINT(_wtoi(argv[4])) * 1000, [](HWND w, UINT, UINT_PTR, DWORD) { DestroyWindow(w); });
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  if (agent.log) {
    std::fprintf(agent.log, "END\n");
    std::fclose(agent.log);
  }
  return agent.exitCode;
}

/* ------------------------------------------------ smoke tests (CI): the real pipeline, no UI */

// --smoke-host <server> <password> <seconds> <log>: captures, encodes and shares the main screen
// --smoke-view <server> <code> <seconds> <log>: watches a room and decodes what arrives
int smoke(int argc, wchar_t** argv) {
  std::string mode = narrow(argv[1]), server = narrow(argv[2]), secret = narrow(argv[3]);
  int seconds = _wtoi(argv[4]);
  FILE* log = _wfopen(argv[5], L"w");
  auto line = [log](const std::string& s) {
    std::fprintf(log, "%s\n", s.c_str());
    std::fflush(log);
  };
  EngineConfig cfg;
  cfg.server = server;
  cfg.webSocket = openAppWebSocket;
  cfg.hevcDecode = VideoPlayer::hevcSupported();
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  cfg.forceTcp = GetEnvironmentVariableA("SS_FORCE_TCP", nullptr, 0) > 0; // (CI: the WebSocket path, as to a browser)
  EngineCallbacks cb;
  cb.event = [&](const Json& e) {
    if (e["type"].str() == "hosted") line("CODE " + e["code"].str());
    if (e["type"].str() != "viewers") line("EVENT " + e.dump());
  };
  Json result = Json::object();
  if (mode == "--smoke-host") {
    const bool lossless = GetEnvironmentVariableA("SS_LOSSLESS", nullptr, 0) > 0; // (CI: the lossless picture)
    cfg.losslessVideo = lossless; cfg.hardware = false; cfg.encoderName = lossless ? "SLP1 RGB lossless" : "H.265 HEVC";
    HostPipeline* hostPtr = nullptr;
    cb.streaming = [&](bool on) { if (hostPtr) hostPtr->setStreaming(on); };
    cb.keyframe = [&] { if (hostPtr) hostPtr->keyframe(); };
    cb.bitrate = [&](double bps) { if (hostPtr) hostPtr->setBitrate(bps); };
    Engine engine(cfg, cb);
    HostPipeline host(engine);
    hostPtr = &host;
    std::vector<Monitor> mons = listMonitors();
    HostPipeline::Options o;
    if (!mons.empty()) o.monitor = mons[0].rect;
    o.audio = true;
    o.fps = 30;
    o.lossless = lossless;
    host.start(o);
    engine.host(secret);
    Sleep(DWORD(seconds) * 1000);
    HostPipeline::Info i = host.info();
    result.set("encoder", i.encoder).set("hardware", i.hardware).set("width", i.width).set("height", i.height).set("fps", i.fps).set("encodeMs", i.encodeMs);
    result.set("error", i.error).set("audio", i.sound.layout).set("sound", sound::nameOf(i.sound.source.state)).set("audioError", i.sound.source.why ? sound::sourceText(i.sound.source.why, true) : "").set("monitors", int(mons.size()));
    host.stop();
    hostPtr = nullptr;
  } else {
    HWND wnd = CreateWindowExW(0, L"SSVideo", L"smoke", WS_OVERLAPPEDWINDOW, 0, 0, 640, 360, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ShowWindow(wnd, SW_SHOWNOACTIVATE);
    VideoPlayer player(wnd);
    AudioPlayer audio;
    std::atomic<int> frames{0}, sounds{0};
    std::mutex told; // what the engine says, on its own thread
    sound::Here heard;
    SoundWatch watch;
    cb.event = [&, said = cb.event](const Json& e) {
      {
        std::lock_guard<std::mutex> l(told);
        if (e["type"].str() == "view-link") heard.since = e["up"].b(false) ? sound::nowMs() : 0;
        if (e["type"].str() == "sound") heard.source = sound::sourceFrom(e);
      }
      said(e);
    };
    cb.media = [&](const MediaMeta& m, const uint8_t* d, size_t n) {
      if (m.stream == 0) {
        frames++;
        player.push(d, n, m.key, m.capture);
      } else {
        sounds++;
        audio.push(m.sub, d, n, m.ts);
      }
    };
    Engine engine(cfg, cb);
    player.clockOffset = [&] { return engine.clockOffset(); };
    player.needKeyframe = [&] { engine.requestKeyframe(); };
    engine.join(secret);
    double best = 0;
    VideoPlayer::Stats st;
    for (int t = 0; t < seconds * 10; t++) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
      Sleep(100);
      st = player.stats();
      best = std::max(best, st.fps);
      std::lock_guard<std::mutex> l(told);
      heard.flow = audio.flow();
      heard.output = audio.output();
      watch.look(heard, sound::nowMs());
    }
    // all of the run, not its best second; and whether the sound was heard, not only received
    result.set("pace", toJson(player.pace())).set("sound", watch.result());
    result.set("received", frames.load()).set("audioPackets", sounds.load()).set("shownFps", best).set("width", st.width).set("height", st.height);
    result.set("hardwareDecode", st.hardware).set("latencyMs", st.latencyMs);
    DestroyWindow(wnd);
  }
  line("RESULT " + result.dump());
  std::fclose(log);
  return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int showCmd) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  MFStartup(MF_VERSION, MFSTARTUP_LITE);
  netInit();
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  timeBeginPeriod(1); // 1 ms timers: the capture, the network loop and the animations wake on time
  INITCOMMONCONTROLSEX icc{sizeof icc, ICC_WIN95_CLASSES | ICC_BAR_CLASSES};
  InitCommonControlsEx(&icc);
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
  g.inst = inst;
  HICON icon = LoadIconW(inst, MAKEINTRESOURCEW(1));
  WNDCLASSEXW wc{sizeof wc};
  wc.lpfnWndProc = wndProc;
  wc.hInstance = inst;
  wc.hIcon = icon;
  wc.hIconSm = icon;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = CreateSolidBrush(kBgGdi);
  wc.lpszClassName = kWindowClass;
  RegisterClassExW(&wc);
  WNDCLASSEXW vc{sizeof vc};
  vc.style = CS_DBLCLKS;
  vc.lpfnWndProc = videoProc;
  vc.hInstance = inst;
  vc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  vc.lpszClassName = L"SSVideo";
  RegisterClassExW(&vc);
  WNDCLASSEXW ac{sizeof ac};
  ac.lpfnWndProc = aboutProc;
  ac.hInstance = inst;
  ac.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  ac.hbrBackground = CreateSolidBrush(kBgGdi);
  ac.lpszClassName = L"SSAbout";
  RegisterClassExW(&ac);
  WNDCLASSEXW pc{sizeof pc};
  pc.lpfnWndProc = popProc;
  pc.hInstance = inst;
  pc.hCursor = LoadCursorW(nullptr, IDC_HAND);
  pc.lpszClassName = L"SSChatPop";
  RegisterClassExW(&pc);
  WNDCLASSEXW nc{sizeof nc}; // the control panel's note over the picture
  nc.lpfnWndProc = noteProc;
  nc.hInstance = inst;
  nc.lpszClassName = L"SSNote";
  RegisterClassExW(&nc);
  WNDCLASSEXW fc{sizeof fc}; // the frame round it: one colour, cut to a ring
  fc.lpfnWndProc = DefWindowProcW;
  fc.hInstance = inst;
  fc.hbrBackground = CreateSolidBrush(RGB(0xFF, 0x9F, 0x0A));
  fc.lpszClassName = L"SSFrame";
  RegisterClassExW(&fc);
  if (argc == 6 && (std::wstring(argv[1]) == L"--smoke-host" || std::wstring(argv[1]) == L"--smoke-view")) return smoke(argc, argv);
  if (argc == 4 && std::wstring(argv[1]) == L"--tls-check") { // CI: our TLS to host:443 – trusted or refused
    std::string host = narrow(argv[2]);
    netInit();
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    bool ok = false;
    if (getaddrinfo(host.c_str(), "443", &hints, &res) == 0 && res) {
      SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      if (s != INVALID_SOCKET && connect(s, res->ai_addr, int(res->ai_addrlen)) == 0) ok = schannelTls()()->handshake(uintptr_t(s), host);
      if (s != INVALID_SOCKET) closesocket(s);
      freeaddrinfo(res);
    }
    if (FILE* log = _wfopen(argv[3], L"w")) {
      std::fprintf(log, "TLS %s %s\n", host.c_str(), ok ? "trusted" : "refused");
      std::fclose(log);
    }
    return ok ? 0 : 1;
  }
  if (argc == 4 && (std::wstring(argv[1]) == L"--ws-bench" || std::wstring(argv[1]) == L"--ws-bench-own")) {
    // CI: round trips through WinHTTP's WebSocket – or our own over the system's TLS (direct mode's)
    FILE* log = _wfopen(argv[3], L"w");
    if (!log) return 1;
    WebSocketFactory own = [](const std::string& url, WebSocketEvents ev) { return openOwnWebSocket(url, std::move(ev), schannelTls()); };
    bool ours = std::wstring(argv[1]) == L"--ws-bench-own";
    std::fprintf(log, "BENCH %s\n", wsBench(ours ? own : WebSocketFactory(openWinHttpWebSocket), narrow(argv[2]), 240).dump().c_str());
    std::fclose(log);
    return 0;
  }
  g.server = serverToUse();
  // the always-available host: the service (its manager starts it), its setup (as an administrator), its agent
  if (argc == 2 && std::wstring(argv[1]) == L"--service") return svc::run();
  if (argc == 2 && std::wstring(argv[1]) == L"--install-service") return svc::install();
  if (argc == 2 && std::wstring(argv[1]) == L"--uninstall-service") return svc::uninstall();
  if (argc == 3 && std::wstring(argv[1]) == L"--agent-copy") { // CI: the version the service runs, next to this one
    FILE* log = _wfopen(argv[2], L"w");
    if (!log) return 1;
    const std::wstring runs = svc::hostVersion();
    std::fprintf(log, "COPY %s %s\n", runs.empty() ? "-" : narrow(runs).c_str(), runs.empty() ? "none" : olderAgent().empty() ? "current" : "older");
    std::fclose(log);
    return 0;
  }
  if (argc == 3 && std::wstring(argv[1]) == L"--machine") { // what this computer can do around its own start: looked up, nothing changed
    const Json facts = machine::facts(serviceNow(), nullptr);
    FILE* log = _wfopen(argv[2], L"wb");
    if (!log) return 1;
    std::fprintf(log, "%s\n", Json::object().set("facts", facts).set("rows", power::rows(facts, Json::object())).dump().c_str());
    std::fclose(log);
    return 0;
  }
  if (((argc == 2 || (argc == 4 && std::wstring(argv[2]) == L"--desk")) && std::wstring(argv[1]) == L"--agent") || ((argc == 6 || argc == 7) && std::wstring(argv[1]) == L"--smoke-agent")) {
    int code = runAgent(argc, argv);
    timeEndPeriod(1);
    MFShutdown();
    CoUninitialize();
    return code;
  }
  g.shots = (argc == 3 && std::wstring(argv[1]) == L"--ui-shot") || (argc == 5 && std::wstring(argv[1]) == L"--ui-watch");
  {
    // where the user's own app is (the agent's menu opens it) – not the service's copy
    wchar_t self[MAX_PATH];
    if (!g.shots && GetModuleFileNameW(nullptr, self, MAX_PATH) && _wcsicmp(self, svc::hostExe().c_str()) != 0) saveString(L"AppPath", self);
  }
  darkMenus();
  // compact (as the Mac's): as tall as the home screen, not resized by hand; watching makes it large
  HWND wnd = CreateWindowExW(0, kWindowClass, kAppName, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                             480, 640, nullptr, nullptr, inst, nullptr);
  styleTitleBar(wnd);
  g.contentHeight = g.heightOf(Screen::Home);
  centerWindow();
  if (g.shots) {
    ShowWindow(wnd, SW_SHOW);
    UpdateWindow(wnd);
    int result = argc == 5 ? uiWatch(narrow(argv[2]), narrow(argv[3]), argv[4]) : uiShots(argv[2]);
    timeEndPeriod(1);
    MFShutdown();
    CoUninitialize();
    return result;
  }
  // the command line: --from <x> <y> (another window's corner: this one goes near it), --watch
  // (the Szobák tab), --profile, a room link (screenshare://abc123, or the code)
  std::wstring link, restore, desktop;
  bool watch = false, from = false, profile = false;
  POINT at{};
  for (int i = 1; i < argc; i++) {
    std::wstring a = argv[i];
    if (a == L"--from" && i + 2 < argc) {
      at = {_wtoi(argv[i + 1]), _wtoi(argv[i + 2])};
      from = true;
      i += 2;
    } else if (a == L"--restore" && i + 1 < argc) { // (a kept room to go back into: see restoreRooms)
      restore = argv[++i];
    } else if (a == L"--desktop" && i + 1 < argc) { // (one of the account's computers, to be driven: see openDesktop)
      desktop = argv[++i];
    } else if (a == L"--watch") {
      watch = true;
    } else if (a == L"--profile") { // (from the background's icon: a new device waits for a yes)
      profile = true;
    } else if (!a.empty() && a[0] != L'-' && a[0] != L'/') {
      link = a;
    }
  }
  if (!from) { // (started from the taskbar's menu or a link while another window is open: near that one)
    std::vector<HWND> others = otherWindows();
    RECT r;
    if (!others.empty() && GetWindowRect(others.front(), &r)) {
      at = {r.left, r.top};
      from = true;
    }
  }
  if (from) {
    at.x += 32;
    at.y += 32;
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi);
    RECT r;
    GetWindowRect(wnd, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    SetWindowPos(wnd, nullptr, std::clamp<int>(at.x, mi.rcWork.left, std::max<int>(mi.rcWork.left, mi.rcWork.right - w)),
                 std::clamp<int>(at.y, mi.rcWork.top, std::max<int>(mi.rcWork.top, mi.rcWork.bottom - h)), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  }
  if (watch) {
    g.tab = kRoomsPane;
    g.contentHeight = g.heightOf(Screen::Home);
    fitWindow();
  }
  ShowWindow(wnd, showCmd);
  UpdateWindow(wnd);
  setJumpList();
  g.focusGate();
  if (!link.empty()) {
    const std::string room = roomcode::read(narrow(link));
    if (roomcode::guest(room)) g.watch(room, false, false);
    else if (room.size() >= 4) g.afterSignIn = [room] { g.watch(room, false, false); };
  } else if (!restore.empty()) {
    SavedRoom r;
    r.code = roomcode::read(narrow(restore));
    auto back = [r] {
      saveRoom(r.code, false, "");
      restoreInto(r);
    };
    if (roomcode::guest(r.code)) back();
    else if (r.code.size() >= 4) g.afterSignIn = back;
  } else if (!desktop.empty()) {
    g.afterSignIn = [which = narrow(desktop)] { openDesktop(which); };
  } else if (profile) {
    g.afterSignIn = [] { g.openPane(kProfilePane); };
  } else if (argc == 1) { // (started on its own: the rooms it was in, if they are still kept)
    restoreRooms();
    g.afterSignIn = [] { restoreRooms(); };
  }
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) dispatch(msg);
  timeEndPeriod(1);
  MFShutdown();
  CoUninitialize();
  return 0;
}
