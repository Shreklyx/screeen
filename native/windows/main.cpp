// Screen Share for Windows – native, without Electron or Chromium.
//
// Home: share the screen (sharing password, which screen, quality, system sound) or watch a room
// (code or link). Sharing: the room code and link, the viewers with their connection and latency.
// Watching: the picture fills the window (F / double click: full screen, S: statistics, M: mute).
// About: a small window of its own, as on a Mac – the icon, the name, the version (build), the
// copyright, updates. The server is always mozizas.hu.
//
// The look is drawn with Direct2D (ui.cpp) – cards, chips, switches, a spinner – and moves smoothly:
// screens cross-fade, buttons and switches ease. Only the text boxes are Windows controls, and the
// picture is the player's own swap chain.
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
#include <string>
#include <thread>
#include <vector>

#include "audio.h"
#include "capture.h"
#include "clock.h"
#include "bytes.h"
#include "engine.h"
#include "hid_keys.h"
#include "gpu.h"
#include "host.h"
#include "inject.h"
#include "local_hid.h"
#include "local_mouse.h"
#include "pads_win.h"
#include "player.h"
#include "service.h"
#include "ui.h"
#include "update.h"
#include "ws_bench.h"

#ifndef SS_VERSION
#define SS_VERSION "2.1.0"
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
const UINT WM_UPDATE = WM_APP + 2; // wParam: 1 asked for; lParam: UpdateInfo* (nullptr: no newer version)
const UINT WM_UPDATE_PROGRESS = WM_APP + 3;
const UINT WM_UPDATE_DONE = WM_APP + 4; // wParam: ok
const UINT WM_ACCOUNT = WM_APP + 7; // lParam: std::string* (the account's event as JSON)
const UINT WM_AGENT_RELOAD = WM_APP + 23; // to the agent's window: its settings changed (it starts sharing again)
const UINT WM_AGENT_SETUP = WM_APP + 8; // wParam: what the setup (as an administrator) returned; lParam: 1 install, 0 remove
const UINT WM_CLOSE_FOR_UPDATE = WM_APP + 6; // from another window or the installer: end, an update replaces the app

const UINT_PTR TIMER_TICK = 1, TIMER_ANIM = 3, TIMER_HID = 4, TIMER_MOUSE_TEST = 5;

const char* kServer = "https://mozizas.hu";
const wchar_t* kSite = L"https://mozizas.hu";
const wchar_t* kVersion = WIDEN(SS_VERSION);
const wchar_t* kBuild = WIDEN(SS_BUILD);
const wchar_t* kCopyright = L"Copyright © 2026 mozizas.hu.\nMinden jog fenntartva.";
const UINT kSysAbout = 0x1010, kSysNew = 0x1020; // "About" and "New window" in the window menu (Alt+Space)

// the palette: grey and white glass (as the website) – a dark grey ground, whitish glass on it, white
// light on the edges; what is chosen or pressed is white with dark text on it
const Color cWin1 = rgb(0x2E2E32), cWin2 = rgb(0x222225), cText = rgb(0xF2F2F5), cMuted = rgb(0xA6A6AD), cFaint = rgb(0x77777F),
            cAccent = rgb(0xEDEDF2), cField = rgb(0x1B1B1E), cOk = rgb(0x32D74B), cWarn = rgb(0xFF9F0A), cErr = rgb(0xFF6961),
            cWhite = rgb(0xFFFFFF), cOnAccent = rgb(0x18181B);
const COLORREF kFieldGdi = RGB(0x1B, 0x1B, 0x1E), kTextGdi = RGB(0xF2, 0xF2, 0xF5), kBgGdi = RGB(0x2E, 0x2E, 0x32);

// the compact screens (home, sharing): their content's width, and the space around it
const float kHomeW = 420, kHostW = 440, kSide = 30, kTopPad = 24, kBottomPad = 26;

enum class Screen { Home, Hosting, Viewing };

// what can be clicked (and the text boxes)
enum Id {
  ID_NONE = 0,
  ID_PASSWORD = 100, ID_CODE, ID_CHAT, ID_NAME, ID_ACCESS, ID_JOIN_ACCESS, ID_MODAL_EDIT, ID_ACC_USER, ID_ACC_PASS, ID_ACC_CODE,
  B_SHARE = 200, B_JOIN, B_REMEMBER, B_AUDIO, B_UPDATE, B_ABOUT, B_COPY, B_PAUSE, B_STOP, B_FULL, B_LEAVE, B_VOLUME, B_MUTE,
  B_CHECK, B_SITE, B_MODAL_OK, B_MODAL_CANCEL, B_TAB0, B_TAB1, B_MONITOR, B_QUALITY, B_NEW, B_CHAT, B_CHAT_SEND, B_CHAT_CLOSE, B_PERMANENT, B_SPATIAL, B_LOSSLESS,
  B_KIND, B_PAIR, B_TAKE_CONTROL, B_CONTROL, B_PAIR_VIEW, B_INVITE, B_TAB2, B_ACC_LOGIN, B_ACC_LOGOUT, B_AGENT, B_AGENT_UNATTENDED,
  B_LOCAL_HID, B_MOUSE_TEST, B_MOUSE_PRIORITY,
  B_COMPUTER0 = 300, // (… + kMaxComputers: a computer's "Megnézem")
};
const int kMaxComputers = 20;
const UINT kMenuMonitor0 = 1000, kMenuQuality0 = 2000, kMenuKind0 = 3000; // the pop-up menus' items
const UINT kMenuInvite0 = 4000, kMenuInviteOnly = 4090, kMenuRevoke0 = 4100; // (temporary invitations)
// Temporary read-only invitations: who (how many guests, how many at a time, a numeric access code) and how
// long (the server checks them). A lifetime of 0: until the sharer ends the session; -1: the sharer types it.
struct InviteKind { const wchar_t* name; int uses, viewers; bool numeric; };
const InviteKind kInviteKinds[] = {
  {L"Új meghívó: 1 vendég, egyszer használható", 1, 1, false},
  {L"Új meghívó számkóddal: 1 vendég, egyszer használható", 1, 1, true},
  {L"Új meghívó: bárki a linkkel (egyszerre 5)", 0, 5, false},
};
struct InviteLifetime { const wchar_t* name; int ttl; };
const InviteLifetime kInviteLifetimes[] = {
  {L"5 percig", 300}, {L"15 percig", 900}, {L"30 percig", 1800}, {L"1 óráig", 3600}, {L"24 óráig", 86400},
  {L"Egyéni…", -1}, {L"Amíg be nem fejezem a megosztást", 0},
};

/** What the sharing is for. Watching (screen, cinema): anyone with the code or link watches, nobody controls this
 *  computer. Control (remote desktop, gaming): only the devices paired with this computer come in at all. */
struct Kind {
  SessionType type;
  const wchar_t* name; // in the pop-up
  const wchar_t* hint; // under it
};
const Kind kKinds[] = {
    {SessionType::ScreenShare, L"Képernyőmegosztás", L"Bárki nézheti, akinek megadod a kódot vagy a linket. Senki nem irányíthatja ezt a gépet."},
    {SessionType::Cinema, L"Mozi", L"Nézésre, mint a képernyőmegosztás: irányítás nincs. A legszebb képhez kapcsold be a veszteségmentes képet."},
    {SessionType::RemoteDesktop, L"Távoli asztal", L"Csak a párosított eszközeid csatlakozhatnak, és csak ők irányíthatják ezt a gépet. A kód vagy a link önmagában senkit nem enged be."},
    {SessionType::EsportGaming, L"Távoli játék", L"A párosított Macről is vezérelheted ezt a gépet. A helyi egér és billentyűzet is használható. A távoli bevitelhez a Windows SendInput funkcióját használjuk."},
    {SessionType::LocalGaming, L"Helyi játék", L"A játékot ezen a gépen irányítod. A kóddal vagy a linkkel csatlakozó nézők csak képet és hangot kapnak. A belépést jelszóval védheted."},
};

struct Quality {
  const wchar_t* name;  // in the pop-up
  const wchar_t* hint;  // under the settings
  int w, h, fps;
  bool lossless = false; // the lossless picture (SLP1) instead of H.265
};
// the lossless picture: its own switch on the share screen ("Veszteségmentes kép"), always the original size
const Quality kLosslessQuality = {L"Eredeti RGB · 60 FPS", L"Veszteségmentes kép (SLP1): eredeti méret, minden képpont pontos. Gyors hálózat kell hozzá, a hálózat az FPS-t korlátozhatja. A nézőnek is az asztali alkalmazás vagy egy WebAssemblyt futtató böngésző kell.", 0, 0, 60, true};
// the H.265 (HEVC) qualities
const Quality kQualities[] = {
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
const int kDefaultQuality = int(std::size(kQualities)) - 1;

struct Hit {
  Rect r;
  int id;
};

/** One message of the room's chat, as shown. */
struct ChatLine {
  std::wstring name, text, time;
  std::string from;
  bool mine = false, host = false;
  float h = 0, hw = 0; // its height at the width hw (measured once)
};

struct App {
  HINSTANCE inst = nullptr;
  HWND wnd = nullptr;
  UINT dpi = 96;
  HFONT editFont = nullptr;
  HBRUSH fieldBrush = nullptr;

  Screen screen = Screen::Home, prev = Screen::Home;
  bool transitioning = false;
  float paneDx = 0;     // the home pane slides in (a new tab) or shakes (a wrong password): fields and hits follow
  double shakeAt = 0;   // when the pane shakes (once the screens have crossed over)
  double transitionStart = 0;
  int tab = 0; // home: 0 sharing, 1 watching

  HWND pass = nullptr, code = nullptr, video = nullptr;
  HWND access = nullptr, joinAccess = nullptr; // the room's entry password: to set (sharing) / to give (watching)
  HWND modalEdit = nullptr; // the dialog's text box (askText)
  std::string watchRoom;                       // the room being watched, as given (code.key)
  std::map<int, Rect> fieldRects;   // where the text boxes go (DIPs, in the scrolled content)
  std::map<int, Rect> controlRects; // where the pop-ups are (their menus open under them)
  std::map<int, RECT> placed;       // where the text boxes are (pixels)
  int focus = ID_NONE;

  Canvas canvas;
  Anims anim;
  bool animTimer = false;
  std::vector<Hit> hits;
  std::map<int, std::wstring> tips; // what an icon-only button does (shown when the mouse rests on it)
  int hover = ID_NONE, pressed = ID_NONE;
  double hoverSince = 0;
  bool tracking = false, measuring = false;
  float scroll = 0, scrollTarget = 0, contentHeight = 0;
  bool fitPosted = false;
  POINT anchor{}; // the compact window's top centre, where it goes back to after watching
  bool anchored = false;

  std::vector<Monitor> monitors;
  int monitor = 0, quality = 0;
  bool remember = false, audio = true;
  bool lossless = false;  // the picture: lossless (SLP1) instead of H.265 – the sharer's switch
  bool permanent = false; // a permanent room: always the same code (the server keeps it, also after it starts again)
  bool spatial = false;   // spatial sound for headphones (common/spatial.h)
  int kind = 0;           // kKinds: what the sharing is for
  LocalHidList hid;
  bool showHid = false;
  LocalMouse mouse;
  bool mousePriority = false, mouseError = false;
  double nextMousePaint = 0;

  // remote control. Sharing: who controls this computer, pairing open until; watching: the room's kind, our state
  std::unique_ptr<Injector> injector;
  std::string controlId;
  std::wstring controlBy;
  double pairingUntil = 0;
  std::string viewKind = "screen", viewControl = "off";
  std::string controlNote; // why control was refused or ended (shown in the bar)
  bool capturing = false;  // this device's keyboard and mouse go to the computer watched
  int viewPads = 0;        // the computer watched: its virtual game controllers (0: ours are not sent)
  bool padsStay = false;   // … and this PC has one: said while capturing
  std::unique_ptr<PadReader> pads; // this PC's game controllers while capturing (XInput)
  bool ctrlHeld = false, altHeld = false;

  std::unique_ptr<Engine> engine;
  std::unique_ptr<HostPipeline> host;
  std::unique_ptr<VideoPlayer> player;
  std::unique_ptr<AudioPlayer> audioOut;
  std::atomic<int> session{0};
  bool live = true, picture = false, fullscreen = false, stats = false, muted = false, draggingVolume = false;
  float volume = 1.0f;
  WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
  LONG_PTR savedStyle = 0;

  // the room's chat (sharing and watching): what was said, the box to write in and the name under it
  std::vector<ChatLine> chat;
  HWND chatEdit = nullptr, nameEdit = nullptr;

  // the account (the Fiók tab): the app's own sign-in – its token kept encrypted (DPAPI), resumed on every
  // connection; this computer is then in the account's "Saját gépek", its rooms the account's
  HWND accUser = nullptr, accPass = nullptr, accCode = nullptr;
  std::unique_ptr<Engine> accountEngine;
  Json account;                // signed in: {user, computers, computer, totp}; null: signed out
  bool accCodeNeeded = false;  // the password was right: the authenticator code now
  bool accBusy = false;
  // the always-available host (Fiók tab): on for this user, what it says, setting it up (UAC)
  bool agentOn = false, agentUnattended = true, agentBusy = false;
  std::wstring agentText;
  double agentCheckedAt = 0;
  std::wstring accErr;
  std::wstring chatPending, chatNote; // what was sent and not delivered yet; a note under the box
  double chatNoteAt = -1e9;
  bool chatOpen = true; // the viewer's panel (kept)
  int unread = 0;       // came while it was closed
  float chatBackTarget = 0; // scrolled back from the newest (DIPs)
  Rect chatList;        // where the messages are on the window (for the wheel)
  // with the panel closed, the newest message over the picture for a few seconds (in full screen too)
  HWND pop = nullptr;
  Canvas popCanvas;
  ChatLine popLine;
  double popAt = 0;

  std::wstring shareErr, joinErr, statusText, roomCode, info, overlayText, viewInfo;
  std::string statusKind, roomLink;
  Json viewers = Json::array(), viewStats;
  double copiedAt = -1e9;
  Json invites = Json::array(); // the room's temporary invitations (the server's list)
  bool inviteOnly = false;
  double inviteCopiedAt = -1e9;

  // a question or a note over the screen (instead of a system message box)
  struct Modal {
    bool open = false;
    std::wstring title, text, ok, cancel;
    bool danger = false;
    bool input = false; // with a text box (see askText)
    std::string pairId; // the pair-request it asks about, "": another question
    std::function<void()> action, cancelAction;
  } modal;

  UpdateInfo update;
  bool updating = false, checking = false;
  int updateProgress = -1;
  std::wstring updateNote;

  // the About window: its own canvas, animations and buttons; while it paints, the widgets draw there
  HWND about = nullptr;
  Canvas aboutCanvas;
  Anims aboutAnim;
  std::vector<Hit> aboutHits;
  int aboutHover = ID_NONE, aboutPressed = ID_NONE;
  bool aboutTimer = false, aboutTracking = false, paintingAbout = false;

  // the room this window is in, kept in the registry (Rooms) while it is: after a crash, an update or
  // the computer restarting the app goes back into it (see restoreRooms)
  std::string savedCode, savedToken;
  bool savedHost = false;
  double savedAt = 0;
  bool restoring = false; // this session goes back into a kept room (gone: home, with a note)
  bool keepRooms = false; // the app goes away but its room stays (the server keeps it 10 minutes)

  bool shots = false;            // --ui-shot, --ui-watch (CI): no update check
  std::string server = kServer;  // (CI: a local server)
};

App g;

bool gamingHost() { return gamingSession(kKinds[size_t(g.kind)].type); }
const wchar_t* permanentRoomKey() {
  return kKinds[size_t(g.kind)].type == SessionType::LocalGaming ? L"LocalGamingRoom" : L"PermanentRoom";
}

using MouseMode = LocalMouse::Mode;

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

bool haveMouse() {
  return g.hid.ok && std::any_of(g.hid.devices.begin(), g.hid.devices.end(),
                                [](const auto& d) { return d.mouse && d.handle; });
}

void startLocalMouse(MouseMode mode) {
  stopLocalMouse();
  if (g.capturing || g.shots || !gamingHost() || !haveMouse()) return;
  const bool probe = mode == MouseMode::Probe;
  if (probe) {
    if (g.screen != Screen::Home || g.tab != 0 || !g.showHid || GetForegroundWindow() != g.wnd) return;
  } else if (mode != MouseMode::Reclaim || g.screen != Screen::Hosting || !g.mousePriority ||
             kKinds[size_t(g.kind)].type != SessionType::EsportGaming || g.controlId.empty()) return;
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
  const bool enabled = g.mousePriority && !g.controlId.empty() && haveMouse();
  if (!enabled) stopLocalMouse();
  else if (g.mouse.mode != MouseMode::Reclaim) startLocalMouse(MouseMode::Reclaim);
}

void refreshLocalHid() {
  if (!gamingHost() || g.screen == Screen::Viewing || g.shots) return;
  g.hid = listLocalHid();
  if (g.mouse.mode == MouseMode::Probe) {
    if (!haveMouse()) stopLocalMouse();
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

void startCapture();
void stopCapture();
void onRawInput(HRAWINPUT handle);

/** What the sharer chose: the lossless picture, or the chosen H.265 quality. */
const Quality& currentQuality() { return g.lossless ? kLosslessQuality : kQualities[g.quality]; }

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

/** Frames keep coming while something moves. */
void animate() {
  if (!g.animTimer) {
    g.animTimer = true;
    SetTimer(g.wnd, TIMER_ANIM, 15, nullptr);
  }
  invalidate();
}

/** The About window shows the update state too: it is drawn anew when that changes. */
void refreshAbout() {
  if (g.about) InvalidateRect(g.about, nullptr, FALSE);
}

/* ------------------------------------------------ settings (HKCU\Software\ScreenShare) */

const wchar_t* kKey = L"Software\\ScreenShare";

DWORD loadDword(const wchar_t* name, DWORD fallback) {
  DWORD v = 0, size = sizeof v;
  return RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : fallback;
}

void saveDword(const wchar_t* name, DWORD v) { RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_DWORD, &v, sizeof v); }

std::wstring loadString(const wchar_t* name) {
  wchar_t buf[256] = {};
  DWORD size = sizeof buf - sizeof(wchar_t);
  if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return L"";
  return buf;
}

void saveString(const wchar_t* name, const std::wstring& v) {
  RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_SZ, v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t)));
}

/* ---- the rooms this app is in: Rooms\<code> = "h<kind>|w;<process>;<time>;<token>" */

const wchar_t* kRoomsKey = L"Software\\ScreenShare\\Rooms";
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

/** The sharing password, encrypted for this Windows user (DPAPI). */
void savePassword(const std::wstring& pw) {
  if (pw.empty()) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, L"Password");
    return;
  }
  DATA_BLOB in{DWORD(pw.size() * sizeof(wchar_t)), reinterpret_cast<BYTE*>(const_cast<wchar_t*>(pw.data()))}, out{};
  if (CryptProtectData(&in, L"Screen Share", nullptr, nullptr, nullptr, 0, &out)) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kKey, L"Password", REG_BINARY, out.pbData, out.cbData);
    LocalFree(out.pbData);
  }
}

/** A secret in the registry, encrypted for this Windows user (DPAPI): the sharing password, the room's
 *  entry password. */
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

const wchar_t* kPairedKey = L"Software\\ScreenShare\\Paired";      // sharing: the devices that may control this computer
const wchar_t* kComputersKey = L"Software\\ScreenShare\\Computers"; // watching: the computers this device may control

/** This computer's long-term device key: made once, kept encrypted for this Windows user. */
DeviceIdentity deviceIdentity() {
  Bytes kept = base64Decode(narrow(loadSecret(L"DeviceKey").c_str()));
  uint8_t secret[32];
  if (kept.size() == 32) {
    std::memcpy(secret, kept.data(), 32);
  } else {
    randomBytes(secret, 32);
    saveSecret(L"DeviceKey", widen(base64Encode(secret, 32)));
  }
  DeviceIdentity d;
  d.key = X25519::fromSecret(secret);
  SecureZeroMemory(secret, sizeof secret);
  SecureZeroMemory(kept.data(), kept.size());
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
  DWORD n = DWORD(std::size(name));
  d.name = GetComputerNameW(name, &n) ? narrow(name) : "Windows";
  return d;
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
  std::wstring n = widen(name.substr(0, 60));
  RegSetKeyValueW(HKEY_CURRENT_USER, where, widen(pub).c_str(), REG_SZ, n.c_str(), DWORD((n.size() + 1) * sizeof(wchar_t)));
}

std::wstring loadPassword() {
  BYTE buf[4096];
  DWORD size = sizeof buf;
  if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"Password", RRF_RT_REG_BINARY, nullptr, buf, &size) != ERROR_SUCCESS) return L"";
  DATA_BLOB in{size, buf}, out{};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) return L"";
  std::wstring pw(reinterpret_cast<wchar_t*>(out.pbData), out.cbData / sizeof(wchar_t));
  LocalFree(out.pbData);
  return pw;
}

/* ------------------------------------------------ widgets (drawn; while measuring only laid out) */

Canvas& C() { return g.paintingAbout ? g.aboutCanvas : g.canvas; }
Anims& A() { return g.paintingAbout ? g.aboutAnim : g.anim; }

void hit(int id, const Rect& r) {
  if (g.paintingAbout) g.aboutHits.push_back({r, id});
  else if (!g.measuring && !g.transitioning) g.hits.push_back({r.offset(g.paneDx, 0), id});
}

std::string key(const char* what, int id) { return std::string(what) + std::to_string(id); }

/** What a button without a label does: shown under it once the mouse rests there. */
void tip(int id, const std::wstring& text) {
  if (!g.measuring && !g.paintingAbout && !g.transitioning) g.tips[id] = text;
}

void drawTip(float W, float H) {
  auto it = g.tips.find(g.hover);
  if (it == g.tips.end() || g.modal.open || g.pressed != ID_NONE) return;
  const Rect* at = nullptr;
  for (const Hit& h : g.hits)
    if (h.id == g.hover) at = &h.r;
  if (!at) return;
  double held = A().now() - g.hoverSince;
  if (held < 600) {
    A().keepGoing();
    return;
  }
  float a = std::clamp(float((held - 600) / 120), 0.0f, 1.0f);
  if (a < 1) A().keepGoing();
  Canvas& c = C();
  float tw = c.measure(it->second, 12, Regular), w = tw + 18, h = 24;
  float x = std::clamp(at->cx() - w / 2, 6.0f, std::max(6.0f, W - w - 6)), y = at->bottom() + 6;
  if (y + h > H - 6) y = at->y - h - 6;
  c.pushAlpha(a);
  c.fillRound({x, y, w, h}, 6, rgb(0x18181C, 0.97f));
  c.strokeRound({x, y, w, h}, 6, rgb(0xFFFFFF, 0.12f), 1);
  c.text(it->second, {x, y, w, h}, 12, Regular, cText, Center);
  c.popAlpha();
}

/** A settings group, as in the Mac app (and System Settings): a faint panel, its rows split by lines. */
void group(const Rect& r, std::initializer_list<float> lines = {}) {
  if (g.measuring) return;
  Canvas& c = C();
  // glass: a whitish fill, its rim lit along the top and faint below
  c.fillRound(r, 12, rgb(0xFFFFFF, 0.075f));
  c.strokeRound(r, 12, rgb(0xFFFFFF, 0.11f), 1);
  c.fillRound({r.x + 10, r.y + 0.5f, r.w - 20, 1}, 0.5f, rgb(0xFFFFFF, 0.22f));
  for (float y : lines) c.fillRect({r.x + 12, std::floor(y), r.w - 24, 1}, rgb(0xFFFFFF, 0.09f));
}

/** A row's title on the left (with a smaller second line under it). */
void rowTitle(const Rect& row, const std::wstring& title, const std::wstring& sub = L"") {
  if (g.measuring) return;
  Canvas& c = C();
  if (sub.empty()) {
    c.text(title, {row.x + 12, row.y, row.w * 0.5f, row.h}, 13, Regular, cText);
    return;
  }
  c.text(title, {row.x + 12, row.cy() - 17, row.w * 0.5f, 18}, 13, Regular, cText);
  c.text(sub, {row.x + 12, row.cy() + 1, row.w * 0.5f, 15}, 11, Regular, cMuted);
}

enum class Style { Primary, Secondary, Danger, Ghost, Success };

/** A button: a capsule, as on macOS 26 (the pink one is the screen's main action). */
void button(int id, const Rect& r, const std::wstring& label, Style style, bool hasIcon = false, Icon icon = Icon::Play, bool enabled = true) {
  if (g.measuring) return;
  if (enabled) hit(id, r);
  float hov = A().to(key("h", id), enabled && g.hover == id ? 1.0f : 0.0f, 120);
  // pressed in at once, back on a spring – a hair past, as the Mac's and the iPhone's buttons
  bool down = enabled && g.pressed == id && g.hover == id;
  float push = down ? A().spring(key("p", id), 1.0f, 110, 1.0f) : A().spring(key("p", id), 0.0f, 360, 0.5f);
  float prs = std::clamp(push, 0.0f, 1.0f);
  Canvas& c = C();
  c.pushScale(1.0f - 0.045f * push, r.cx(), r.cy());
  float radius = r.h / 2;
  Color text = cText;
  switch (style) {
    case Style::Primary: // white glass, dark text
      c.fillRound(r, radius, mix(mix(cAccent, cWhite, 0.6f * hov), rgb(0x000000), 0.12f * prs));
      c.fillRound({r.x + radius * 0.6f, r.y + 0.5f, r.w - radius * 1.2f, 1}, 0.5f, rgb(0xFFFFFF, 0.9f));
      text = cOnAccent;
      break;
    case Style::Secondary:
      c.fillRound(r, radius, rgb(0xFFFFFF, 0.12f + 0.05f * hov + 0.05f * prs));
      break;
    case Style::Danger:
      c.fillRound(r, radius, rgb(0xFFFFFF, 0.12f + 0.05f * hov + 0.05f * prs));
      text = cErr;
      break;
    case Style::Success:
      c.fillRound(r, radius, withAlpha(cOk, 0.16f + 0.05f * hov));
      text = cOk;
      break;
    case Style::Ghost:
      c.fillRound(r, radius, rgb(0xFFFFFF, 0.08f * hov + 0.05f * prs));
      text = mix(cMuted, cText, hov);
      break;
  }
  if (!enabled) text = withAlpha(text, 0.5f);
  float tw = label.empty() ? 0 : c.measure(label, 13, Semibold);
  float iw = hasIcon ? 15 : 0, gap = hasIcon && !label.empty() ? 7 : 0;
  float x = r.cx() - (tw + iw + gap) / 2;
  if (hasIcon) c.icon(icon, x + iw / 2, r.cy(), 15, text, 1.7f);
  if (!label.empty()) c.text(label, {x + iw + gap, r.y, tw + 4, r.h}, 13, Semibold, text);
  c.popScale();
}

/** An on/off switch (the Mac's) at the right of its row; the whole row toggles it. */
void toggleSwitch(int id, const Rect& row, bool on) {
  if (g.measuring) return;
  hit(id, row);
  Canvas& c = C();
  // the knob on a spring (a hair past and back); held – and while it moves – it stretches, as the Mac's
  float k = A().spring(key("t", id), on ? 1.0f : 0.0f, 360, 0.66f);
  float hov = A().to(key("h", id), g.hover == id ? 1.0f : 0.0f, 120);
  float held = A().to(key("k", id), g.pressed == id ? 1.0f : 0.0f, 110);
  float on01 = std::clamp(k, 0.0f, 1.0f);
  Rect track{row.right() - 12 - 42, row.cy() - 11, 42, 22};
  c.fillRound(track, 11, mix(rgb(0xFFFFFF, 0.16f + 0.05f * hov), cAccent, on01));
  float kw = 25 + 5 * held + std::min(5.0f, std::fabs(A().velocity(key("t", id))) * 0.8f);
  float kx = std::clamp(track.x + 2 + k * (track.w - 4 - kw), track.x + 1, track.right() - 1 - kw);
  Rect knob{kx, track.y + 2, kw, track.h - 4};
  c.fillRound(knob.offset(0, 0.7f), knob.h / 2, rgb(0x000000, 0.25f));
  c.fillRound(knob, knob.h / 2, mix(cWhite, rgb(0x2A2A2E), on01)); // (on: a dark knob on the white track)
}

HWND editFor(int id) {
  switch (id) {
    case ID_PASSWORD: return g.pass;
    case ID_CODE: return g.code;
    case ID_ACCESS: return g.access;
    case ID_JOIN_ACCESS: return g.joinAccess;
    case ID_CHAT: return g.chatEdit;
    case ID_NAME: return g.nameEdit;
    case ID_MODAL_EDIT: return g.modalEdit;
    case ID_ACC_USER: return g.accUser;
    case ID_ACC_PASS: return g.accPass;
    case ID_ACC_CODE: return g.accCode;
    default: return nullptr;
  }
}

/** A text box: drawn here, the Windows edit control sits inside it. */
void field(int id, const Rect& r) {
  g.fieldRects[id] = r.offset(g.paneDx, 0); // (the edit control goes where the pane is drawn)
  if (g.measuring) return;
  Canvas& c = C();
  float f = A().to(key("f", id), g.focus == id ? 1.0f : 0.0f, 150);
  if (f > 0.01f) c.strokeRound({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, 9, withAlpha(cAccent, 0.6f * f), 3); // the focus ring
  c.fillRound(r, 6, cField);
  c.strokeRound(r, 6, rgb(0xFFFFFF, 0.14f), 1);
  // while the screens cross-fade the edit control is hidden: its text is drawn instead
  HWND h = editFor(id);
  if (g.transitioning && h) {
    std::wstring t = getText(h);
    if (id == ID_PASSWORD || id == ID_ACCESS || id == ID_JOIN_ACCESS || id == ID_ACC_PASS) t = std::wstring(t.size(), L'\x25CF');
    c.text(t, {r.x + 8, r.y, r.w - 16, r.h}, 13, Regular, cText);
  }
}

/** How wide a pop-up is for these choices (as wide as the longest, as the Mac's). */
template <typename Fn>
float popupWidth(size_t n, Fn name, float most) {
  float w = 60;
  for (size_t i = 0; i < n; i++) w = std::max(w, C().measure(name(i), 13, Regular));
  return std::min(most, std::ceil(w) + 10 + 30);
}

/** A pop-up button (the Mac's): the choice and the up-down arrows; a click opens its menu. */
void popup(int id, const Rect& r, const std::wstring& label, bool enabled = true) {
  g.controlRects[id] = r;
  if (g.measuring) return;
  if (enabled) hit(id, r);
  Canvas& c = C();
  float hov = A().to(key("h", id), enabled && g.hover == id ? 1.0f : 0.0f, 120);
  float prs = A().to(key("p", id), enabled && g.pressed == id ? 1.0f : 0.0f, 70);
  c.fillRound(r, 6, rgb(0xFFFFFF, 0.165f + 0.05f * hov + 0.06f * prs));
  c.strokeRound(r, 6, rgb(0xFFFFFF, 0.05f), 1);
  Color tc = enabled ? cText : cFaint;
  c.text(label, {r.x + 10, r.y, r.w - 34, r.h}, 13, Regular, tc);
  float ax = r.right() - 14, ay = r.cy();
  c.line(ax - 3, ay - 2, ax, ay - 5, tc, 1.4f);
  c.line(ax, ay - 5, ax + 3, ay - 2, tc, 1.4f);
  c.line(ax - 3, ay + 2, ax, ay + 5, tc, 1.4f);
  c.line(ax, ay + 5, ax + 3, ay + 2, tc, 1.4f);
}

/** Megosztás | Nézés (the Mac's segmented control): the pink one slides to the chosen side. */
void segmented(const Rect& r, int selected) {
  if (g.measuring) return;
  Canvas& c = C();
  const wchar_t* labels[3] = {L"Megosztás", L"Nézés", L"Fiók"};
  float sw = r.w / 3;
  // the pill slides on a spring and stretches while it moves (liquid glass)
  float pos = A().spring("tabpos", float(selected), 420, 0.72f);
  float stretch = std::min(22.0f, std::fabs(A().velocity("tabpos")) * 7.0f);
  c.fillRound(r, r.h / 2, rgb(0xFFFFFF, 0.12f));
  Rect pill{r.x + 2 + pos * sw - stretch / 2, r.y + 2, sw - 4 + stretch, r.h - 4};
  pill.x = std::clamp(pill.x, r.x + 2, r.right() - 2 - pill.w);
  c.fillRound(pill, pill.h / 2, cAccent);
  for (int i = 0; i < 3; i++) {
    Rect seg{r.x + float(i) * sw, r.y, sw, r.h};
    int id = i == 2 ? B_TAB2 : B_TAB0 + i;
    if (i != selected) hit(id, seg);
    float hov = A().to(key("h", id), g.hover == id ? 1.0f : 0.0f, 120);
    if (hov > 0.01f) c.fillRound(seg.inset(2, 2), (r.h - 4) / 2, rgb(0xFFFFFF, 0.07f * hov));
    float on = std::clamp(1 - std::fabs(pos - float(i)), 0.0f, 1.0f);
    c.text(labels[i], seg, 13, Semibold, mix(cText, cOnAccent, on), Center);
  }
}

void spinner(float cx, float cy, float radius, const Color& col) {
  if (g.measuring) return;
  Canvas& c = C();
  double t = A().now();
  float spin = float(std::fmod(t * 0.40, 360.0));
  float sweep = 70 + 110 * float(0.5 + 0.5 * std::sin(t / 420.0));
  c.strokeCircle(cx, cy, radius, withAlpha(col, 0.18f), 2.2f);
  c.arc(cx, cy, radius, spin, sweep, col, 2.2f);
  A().keepGoing();
}

void dot(float cx, float cy, const Color& col, float r = 4) {
  if (g.measuring) return;
  C().fillCircle(cx, cy, r, col);
}

/** Wrapped text under something (the hints); returns its height. */
float note(const std::wstring& s, float x, float y, float w, float size, const Color& col, Align align = Left) {
  float h = 0;
  C().measure(s, size, Regular, w, &h);
  if (!g.measuring) C().text(s, {x, y, w, h + 2}, size, Regular, col, align, false, true);
  return h;
}

/** An error under a button (fades in); returns where it ends. */
float errorText(const std::wstring& s, const char* animKey, float x, float y, float w) {
  if (s.empty()) return y;
  y += 12;
  float a = g.measuring ? 1.0f : A().spring(animKey, 1, 380, 0.78f); // (down into place on a spring)
  C().pushAlpha(std::clamp(a, 0.0f, 1.0f));
  if (!g.measuring) C().pushTranslate(0, (1 - a) * -8);
  y += note(s, x, y, w, 12, cErr, Center);
  if (!g.measuring) C().popTranslate();
  C().popAlpha();
  return y;
}

/* ------------------------------------------------ the screens (each returns its content's bottom) */

// The device list and test readout never leave this UI as control data.
float localDevices(float x, float y, float w) {
  const auto& devices = g.hid.devices;
  const size_t mice = std::count_if(devices.begin(), devices.end(), [](const LocalHidDevice& d) { return d.mouse; }); // (and touchpads)
  const size_t pads = std::count_if(devices.begin(), devices.end(), [](const LocalHidDevice& d) { return d.touchpad; });
  const std::wstring summary = !g.hid.ok ? L"A lista nem érhető el" : devices.empty() ? L"Nincs észlelt eszköz" :
      std::to_wstring(mice - pads) + L" egér  ·  " + (pads ? std::to_wstring(pads) + L" érintőpad  ·  " : L"") +
      std::to_wstring(devices.size() - mice) + L" billentyűzet";
  const bool expanded = g.showHid && !devices.empty();
  const bool test = expanded && mice && g.screen == Screen::Home;
  const bool probing = g.mouse.mode == MouseMode::Probe;
  const float h = 50 + (expanded ? 26.0f * float(devices.size()) + 20.0f * float(mice) + 6 : 0) + (test ? 46 : 0);
  group({x, y, w, h});
  rowTitle({x, y, w, 50}, L"Helyi eszközök", summary);
  button(B_LOCAL_HID, {x + w - 134, y + 12, 122, 26}, expanded ? L"Elrejtés" : L"Eszközlista", Style::Secondary, false, Icon::Info, !devices.empty());
  if (expanded && !g.measuring) {
    float line = y + 50;
    if (test) {
      C().text(probing ? L"Egérpróba  ·  30 mp" : L"Helyi egérpróba", {x + 12, line, w - 154, 22}, 12, Semibold, probing ? cOk : cText);
      const auto hint = g.mouseError ? std::wstring(L"Nem sikerült elindítani a próbát.") : probing ? g.mouse.reading() :
                        std::wstring(L"30 másodpercig, csak ebben az ablakban.");
      C().text(hint, {x + 12, line + 22, w - 24, 20}, 11, Regular, g.mouseError ? cWarn : cMuted);
      button(B_MOUSE_TEST, {x + w - 134, line, 122, 24}, probing ? L"Leállítás" : L"Próba indítása", Style::Secondary);
      line += 46;
    }
    unsigned idx = 0;
    for (const auto& device : devices) {
      const bool active = probing && g.mouse.source && g.mouse.source == device.handle;
      const auto label = device.touchpad ? std::wstring(L"Érintőpad") :
                         device.mouse ? L"Egér " + std::to_wstring(++idx) : std::wstring(L"Billentyűzet");
      C().text(label, {x + 12, line, 90, 26}, 12, Regular, active ? cOk : cMuted);
      C().text(device.name, {x + 104, line, w - 116, 26}, 12, Regular, active ? cOk : cText, Right);
      line += 26;
      if (device.mouse) {
        C().text(mouseDetails(device), {x + 12, line - 2, w - 24, 20}, 11, Regular, cMuted, Right);
        line += 20;
      }
    }
  }
  return y + h + 14;
}

float sharePane(float x0, float y, float cw) {
  // what it is for
  group({x0, y, cw, 40});
  rowTitle({x0, y, cw, 40}, L"Mód");
  float kw = popupWidth(std::size(kKinds), [](size_t i) { return std::wstring(kKinds[i].name); }, cw * 0.5f);
  popup(B_KIND, {x0 + cw - 12 - kw, y + 9, kw, 22}, kKinds[size_t(g.kind)].name);
  y += 40 + 6;
  y += note(kKinds[size_t(g.kind)].hint, x0 + 12, y, cw - 24, 11, cMuted) + 14;
  if (gamingHost()) y = localDevices(x0, y, cw);
  // the password
  group({x0, y, cw, 80}, {y + 40});
  rowTitle({x0, y, cw, 40}, L"Jelszó");
  field(ID_PASSWORD, {x0 + cw - 12 - 210, y + 8, 210, 24});
  rowTitle({x0, y + 40, cw, 40}, L"Jelszó megjegyzése");
  toggleSwitch(B_REMEMBER, {x0, y + 40, cw, 40}, g.remember);
  y += 80 + 14;
  // what, in which picture format, how, with sound
  group({x0, y, cw, 172}, {y + 40, y + 86, y + 126});
  rowTitle({x0, y, cw, 40}, L"Képernyő");
  float mw = popupWidth(g.monitors.size(), [](size_t i) { return g.monitors[i].name; }, cw * 0.62f);
  popup(B_MONITOR, {x0 + cw - 12 - mw, y + 9, mw, 22}, g.monitors.empty() ? L"Nem találok képernyőt" : g.monitors[size_t(g.monitor)].name, !g.monitors.empty());
  rowTitle({x0, y + 40, cw, 46}, L"Veszteségmentes kép", g.lossless ? L"bekapcsolva: minden képpont pontos (SLP1)" : L"kikapcsolva: H.265 (HEVC)");
  toggleSwitch(B_LOSSLESS, {x0, y + 40, cw, 46}, g.lossless);
  rowTitle({x0, y + 86, cw, 40}, L"Minőség");
  float qw = popupWidth(std::size(kQualities), [](size_t i) { return std::wstring(kQualities[i].name); }, cw * 0.5f);
  popup(B_QUALITY, {x0 + cw - 12 - qw, y + 95, qw, 22}, currentQuality().name, !g.lossless);
  rowTitle({x0, y + 126, cw, 46}, L"A gép hangja", L"5.1 / 7.1 térhang is");
  toggleSwitch(B_AUDIO, {x0, y + 126, cw, 46}, g.audio);
  y += 172 + 14;
  // the room: permanent (always the same code) and an entry password for viewers
  group({x0, y, cw, 86}, {y + 46});
  rowTitle({x0, y, cw, 46}, L"Állandó szoba", L"mindig ugyanaz a kód – a szerver újraindulása után is");
  toggleSwitch(B_PERMANENT, {x0, y, cw, 46}, g.permanent);
  rowTitle({x0, y + 46, cw, 40}, L"Belépési jelszó");
  field(ID_ACCESS, {x0 + cw - 12 - 210, y + 54, 210, 24});
  y += 86 + 6;
  y += note(currentQuality().hint, x0 + 12, y, cw - 24, 11, cMuted) + 22;
  button(B_SHARE, {std::floor(x0 + cw / 2 - 115), y, 230, 28}, L"Megosztás indítása", Style::Primary);
  y += 28;
  return errorText(g.shareErr, "shareErr", x0, y, cw);
}

float watchPane(float x0, float y, float cw) {
  group({x0, y, cw, 80}, {y + 40});
  rowTitle({x0, y, cw, 40}, L"Szobakód vagy link");
  field(ID_CODE, {x0 + cw - 12 - 220, y + 8, 220, 24});
  rowTitle({x0, y + 40, cw, 40}, L"Jelszó");
  field(ID_JOIN_ACCESS, {x0 + cw - 12 - 220, y + 48, 220, 24});
  y += 80 + 6;
  y += note(L"A megosztótól kapott 6 jelű kód, vagy a teljes link (pl. mozizas.hu/#abc123).", x0 + 12, y, cw - 24, 11, cMuted) + 22;
  button(B_JOIN, {std::floor(x0 + cw / 2 - 115), y, 230, 28}, L"Csatlakozás", Style::Primary);
  y += 28;
  return errorText(g.joinErr, "joinErr", x0, y, cw);
}

/** What a computer of the account is doing, in words. */
std::wstring computerState(const Json& c) {
  if (!c["online"].b(false)) return L"nincs bekapcsolva (vagy nem fut rajta az app)";
  if (!c["room"].isString()) return L"elérhető, most nem oszt meg";
  const std::string k = c["kind"].str("screen");
  return k == "remote" ? L"távoli asztalt oszt meg" : k == "gaming" ? L"játékot oszt meg" : k == "cinema" ? L"mozit vetít" : L"képernyőt oszt meg";
}

/** The always-available host, as it is now: on for this user, the service there and running, what the agent says. */
void refreshAgent() {
  g.agentCheckedAt = nowMs();
  g.agentOn = loadDword(L"AgentEnabled", 0) != 0;
  g.agentUnattended = loadDword(L"AgentUnattended", 1) != 0;
  if (!g.agentOn) {
    g.agentText = L"Kikapcsolva: a gép csak akkor érhető el, amikor megosztasz.";
    return;
  }
  svc::State st = svc::query();
  std::wstring said = loadString(L"AgentState");
  g.agentText = st == svc::State::NotInstalled ? L"A háttérszolgáltatás nincs telepítve – kapcsold ki és be újra."
                : st != svc::State::Running    ? L"A háttérszolgáltatás nem fut."
                : FindWindowW(L"ScreeenAgent", nullptr) == nullptr ? L"Indul…"
                : !said.empty()                ? said
                                               : L"Fut.";
}

float agentRows(float x0, float y, float cw) {
  if (nowMs() - g.agentCheckedAt > 3000) refreshAgent();
  group({x0, y, cw, 112}, {y + 64});
  rowTitle({x0, y, cw, 64}, L"Állandó elérés", g.agentText);
  button(B_AGENT, {x0 + cw - 12 - 120, y + 20, 120, 24}, g.agentBusy ? L"Telepítés…" : g.agentOn ? L"Kikapcsolás" : L"Bekapcsolás", g.agentOn ? Style::Secondary : Style::Primary, false,
         Icon::Play, !g.agentBusy);
  rowTitle({x0, y + 64, cw, 48}, L"Kérés nélküli vezérlés", L"a párosított eszközeid kérdés nélkül irányíthatják");
  toggleSwitch(B_AGENT_UNATTENDED, {x0, y + 64, cw, 48}, g.agentUnattended);
  y += 112 + 6;
  y += note(L"Bekapcsolva a gép a Windows-szal együtt elérhető a Saját gépeid között, akkor is, ha az app nincs megnyitva (ikon a tálcán). "
            L"Zárolt képernyőn senki nem vezérelheti.",
            x0 + 12, y, cw - 24, 11, cMuted);
  return errorText(g.accErr, "accErr", x0, y, cw);
}

float accountPane(float x0, float y, float cw) {
  if (!g.account.isObject()) {
    // signed out: the account's name and password (and then the code, if the account has one)
    float rows = g.accCodeNeeded ? 3.0f : 2.0f;
    group({x0, y, cw, 40 * rows}, g.accCodeNeeded ? std::initializer_list<float>{y + 40, y + 80} : std::initializer_list<float>{y + 40});
    rowTitle({x0, y, cw, 40}, L"Felhasználónév");
    field(ID_ACC_USER, {x0 + cw - 12 - 220, y + 8, 220, 24});
    rowTitle({x0, y + 40, cw, 40}, L"Jelszó");
    field(ID_ACC_PASS, {x0 + cw - 12 - 220, y + 48, 220, 24});
    if (g.accCodeNeeded) {
      rowTitle({x0, y + 80, cw, 40}, L"Hitelesítő kód");
      field(ID_ACC_CODE, {x0 + cw - 12 - 220, y + 88, 220, 24});
    }
    y += 40 * rows + 6;
    y += note(g.accCodeNeeded ? L"Írd be a kódot a hitelesítő alkalmazásból."
                              : L"Belépve ez a gép a Saját gépeid közé kerül: a fiókodból látod, mit csinál, és a távoli vezérlését csak a fiókod eszközei kérhetik. Fiókot és passkey-t a weboldalon is beállíthatsz.",
              x0 + 12, y, cw - 24, 11, cMuted) + 22;
    button(B_ACC_LOGIN, {std::floor(x0 + cw / 2 - 115), y, 230, 28}, g.accBusy ? L"Belépés…" : L"Belépés", Style::Primary, false, Icon::Play, !g.accBusy);
    y += 28;
    return errorText(g.accErr, "accErr", x0, y, cw);
  }
  // signed in: who, and the account's computers
  group({x0, y, cw, 46});
  rowTitle({x0, y, cw, 46}, toW(g.account["user"].str()), g.account["totp"].b(false) ? L"belépés kóddal is védve" : L"bejelentkezve");
  button(B_ACC_LOGOUT, {x0 + cw - 12 - 120, y + 11, 120, 24}, L"Kijelentkezés", Style::Secondary);
  y += 46 + 14;
  if (!g.measuring) C().text(L"Saját gépek", {x0 + 12, y, cw - 24, 18}, 13, Semibold, cText);
  y += 18 + 6;
  const auto& list = g.account["computers"].isArray() ? g.account["computers"].items() : Json::Array{};
  if (list.empty()) {
    y += note(L"Még nincs géped a fiókban.", x0 + 12, y, cw - 24, 11, cMuted) + 14;
    return agentRows(x0, y, cw);
  }
  const float rowH = 46;
  size_t n = std::min(list.size(), size_t(kMaxComputers));
  group({x0, y, cw, rowH * float(n)}, {});
  for (size_t i = 0; i < n; i++) {
    const Json& c = list[i];
    Rect row{x0, y + rowH * float(i), cw, rowH};
    if (i > 0 && !g.measuring) C().fillRect({x0 + 12, row.y, cw - 24, 1}, rgb(0xFFFFFF, 0.08f));
    const bool self = c["id"].str() == g.account["computer"].str("");
    std::wstring name = toW(c["name"].str()) + (self ? L" (ez a gép)" : L"");
    if (!g.measuring) {
      dot(x0 + 18, row.cy(), c["online"].b(false) ? cOk : cMuted);
      C().text(name, {x0 + 30, row.cy() - 17, cw - 160, 18}, 13, Regular, cText);
      C().text(computerState(c), {x0 + 30, row.cy() + 1, cw - 160, 15}, 11, Regular, cMuted);
    }
    // a room to watch: in with its code (a control room needs this device paired with that computer)
    const std::string kind = c["kind"].str("");
    if (!self && c["room"].isString() && (kind == "screen" || kind == "cinema" || kind == "remote" || kind == "gaming"))
      button(B_COMPUTER0 + int(i), {x0 + cw - 12 - 100, row.y + 11, 100, 24}, kind == "remote" || kind == "gaming" ? L"Csatlakozás" : L"Megnézem", Style::Secondary);
  }
  y += rowH * float(n) + 6;
  y += note(L"A távoli asztalhoz és a játékhoz ezt az eszközt egyszer párosítani kell a géppel (a gépen: Párosítás).", x0 + 12, y, cw - 24, 11, cMuted) + 14;
  return agentRows(x0, y, cw);
}

float drawHome(float W, float) {
  Canvas& c = C();
  float cw = kHomeW, x0 = std::floor((W - cw) / 2), y = kTopPad;
  // a new window (watching more at once) and the About window (the Mac has these in its menus)
  button(B_NEW, {W - 10 - 30 - 4 - 30, 8, 30, 30}, L"", Style::Ghost, true, Icon::Plus);
  tip(B_NEW, L"Új ablak (Ctrl+N)");
  button(B_ABOUT, {W - 10 - 30, 8, 30, 30}, L"", Style::Ghost, true, Icon::Info);
  tip(B_ABOUT, L"Névjegy");
  if (!g.measuring) c.appIcon({std::floor(W / 2 - 42), y, 84, 84});
  y += 84 + 12;
  if (!g.measuring) c.text(L"Screen Share", {x0, y, cw, 28}, 22, Bold, cWhite, Center);
  y += 28 + 4;
  if (!g.measuring) c.text(L"Képernyőmegosztás hanggal, a lehető legkisebb késéssel.", {x0 - kSide, y, cw + 2 * kSide, 18}, 13, Regular, cMuted, Center);
  y += 18 + 24;
  segmented({std::floor(W / 2 - 165), y, 330, 28}, g.tab);
  y += 28 + 22;
  // a new tab comes in from its side on a spring; a wrong password shakes the pane (as the Mac's login)
  if (!g.measuring && g.shakeAt > 0) {
    if (A().now() >= g.shakeAt) {
      A().kick("shake", 760);
      g.shakeAt = 0;
    } else {
      A().keepGoing();
    }
  }
  float pane = g.measuring ? 1.0f : A().spring("pane", 1, 440, 0.86f);
  float shake = g.measuring ? 0.0f : A().spring("shake", 0, 120, 0.2f);
  g.paneDx = std::round((1 - pane) * (g.tab >= 1 ? 26.0f : -26.0f) + shake);
  c.pushAlpha(std::clamp(pane, 0.0f, 1.0f));
  if (!g.measuring) c.pushTranslate(g.paneDx, 0); // (measuring: no drawing, no target to move)
  y = g.tab == 0 ? sharePane(x0, y, cw) : g.tab == 1 ? watchPane(x0, y, cw) : accountPane(x0, y, cw);
  if (!g.measuring) c.popTranslate();
  c.popAlpha();
  g.paneDx = 0;
  if (!g.update.version.empty()) {
    y += 20;
    Rect r{std::floor(W / 2 - 110), y, 220, 26};
    if (g.updating && g.updateProgress >= 0) {
      if (!g.measuring) {
        float k = A().to("updateBar", float(g.updateProgress) / 100.0f, 250);
        c.fillRound(r, r.h / 2, rgb(0xFFFFFF, 0.12f));
        c.fillRound({r.x, r.y, std::max(r.h, r.w * k), r.h}, r.h / 2, cAccent);
        c.text(L"Letöltés… " + std::to_wstring(g.updateProgress) + L"%", r, 12, Semibold, cWhite, Center);
      }
    } else {
      button(B_UPDATE, r, g.updating ? L"Telepítés…" : L"Frissítés: " + toW(g.update.version), Style::Secondary, true, Icon::Download, !g.updating);
    }
    y += 26;
  }
  return y + kBottomPad;
}

std::wstring pathName(const std::string& path) {
  static const std::map<std::string, std::wstring> names = {
      {"lan", L"helyi hálózat"}, {"internet", L"interneten át"}, {"relay", L"a szerveren át"}, {"turn", L"TURN relén át"}, {"tcp", L"HTTPS-en át"}};
  auto it = names.find(path);
  return it == names.end() ? toW(path) : it->second;
}

Color latencyColor(double ms) { return ms < 40 ? cOk : ms < 90 ? cWarn : cErr; }

/** One viewer: a dot, the name and the way; the numbers on the right. */
void viewerRow(const Json& v, const Rect& r) {
  if (g.measuring) return;
  Canvas& c = C();
  std::string id = v["id"].str(""), state = v["state"].str("");
  float a = A().spring("v" + id, 1, 420, 0.78f); // (a new one comes in on a spring)
  c.pushAlpha(std::clamp(a, 0.0f, 1.0f));
  c.pushScale(0.94f + 0.06f * a, r.cx(), r.cy());
  bool connected = state == "connected";
  dot(r.x + 16, r.cy(), connected ? cOk : state == "unsupported" ? cErr : state == "retrying" ? cWarn : cFaint);
  // the numbers, right to left; the latency in its colour
  std::vector<std::pair<std::wstring, Color>> parts;
  if (connected) {
    char b[48];
    if (v["fps"].isNumber()) parts.push_back({std::to_wstring(int(v["fps"].num())) + L" FPS", cMuted});
    if (v["droppedVideo"].num() || v["droppedAudio"].num()) {
      parts.push_back({L"Kihagyva: " + std::to_wstring(uint64_t(v["droppedVideo"].num())) + L" kép, " +
          std::to_wstring(uint64_t(v["droppedAudio"].num())) + L" hangcsomag", cMuted});
    }
    if (v["kbps"].isNumber()) {
      std::snprintf(b, sizeof b, "%.1f Mbit/s", v["kbps"].num() / 1000);
      parts.push_back({toW(b), cMuted});
    }
    if (v["rtt"].isNumber()) parts.push_back({L"RTT " + std::to_wstring(int(std::lround(v["rtt"].num()))) + L" ms", cMuted});
    if (v["lat"].isNumber()) parts.push_back({L"~" + std::to_wstring(int(std::lround(v["lat"].num()))) + L" ms", latencyColor(v["lat"].num())});
  }
  float x = r.right() - 12;
  for (size_t i = parts.size(); i-- > 0;) {
    bool last = i + 1 == parts.size() && v["lat"].isNumber();
    float w = c.measure(parts[i].first, 11.5f, last ? Semibold : Regular);
    x -= w;
    c.text(parts[i].first, {x, r.y, w + 2, r.h}, 11.5f, last ? Semibold : Regular, parts[i].second);
    if (i > 0) {
      float dw = c.measure(L" · ", 11.5f, Regular);
      x -= dw;
      c.text(L" · ", {x, r.y, dw + 2, r.h}, 11.5f, Regular, cFaint);
    }
  }
  // the sound it gets, said (never switched silently): Opus (lossy, low delay) or lossless FLAC
  std::wstring audio = v["audio"].str("") == "opus" ? L" · hang: Opus (veszteséges, gyors)" : v["audio"].str("") == "flac" ? L" · hang: FLAC (veszteségmentes)" : L"";
  if (v["audioWhy"].isString()) audio += L" – " + toW(v["audioWhy"].str(""));
  if (v["guest"].b(false)) audio += L" · vendég (meghívóval), csak néz";
  std::wstring sub = connected ? L"közvetlen mód · " + pathName(v["path"].str("")) + audio
                     : state == "unsupported" ? L"nem tud nézni: " + toW(v["whyText"].str(""))
                     : state == "retrying"    ? L"kapcsolat újra… " + toW(v["whyText"].str(""))
                                              : L"kapcsolódik…";
  float tw = std::max(40.0f, x - 12 - (r.x + 30));
  std::string name = v["name"].str("");
  c.text(name.empty() ? L"Néző #" + std::to_wstring(int(v["n"].num())) : toW(name), {r.x + 30, r.cy() - 17, tw, 18}, 13, Medium, cText);
  c.text(sub, {r.x + 30, r.cy() + 1, tw, 15}, 11, Regular, cMuted);
  c.popScale();
  c.popAlpha();
}

/* ------------------------------------------------ the room's chat (drawing) */

/** A colour of its own for each writer – the website's: hsl(hash % 360, 80%, 74%). */
Color nameColor(const std::string& from) {
  uint32_t h = 0;
  for (unsigned char ch : from) h = h * 31 + ch;
  h *= 2654435761u; // (the golden angle apart: viewers v7 and v8 far apart)
  float hue = float(std::floor(double(h) / 4294967296.0 * 360.0)) / 60.0f, l = 0.74f, ch = (1 - std::fabs(2 * l - 1)) * 0.8f;
  float x = ch * (1 - std::fabs(std::fmod(hue, 2.0f) - 1)), m = l - ch / 2;
  float rgbv[6][3] = {{ch, x, 0}, {x, ch, 0}, {0, ch, x}, {0, x, ch}, {x, 0, ch}, {ch, 0, x}};
  const float* v = rgbv[std::min(5, int(hue))];
  return {v[0] + m, v[1] + m, v[2] + m, 1};
}

ChatLine chatLine(const Json& m) {
  ChatLine l;
  l.name = toW(m["name"].str());
  l.text = toW(m["text"].str());
  l.from = m["from"].str();
  l.mine = m["mine"].b(false);
  l.host = m["host"].b(false);
  time_t t = time_t(m["at"].num() / 1000);
  tm lt{};
  if (m["at"].isNumber() && localtime_s(&lt, &t) == 0) {
    wchar_t b[8];
    swprintf(b, 8, L"%02d:%02d", lt.tm_hour, lt.tm_min);
    l.time = b;
  }
  return l;
}

/** The messages in r, the newest at the bottom (the wheel scrolls back). */
void chatMessages(const Rect& r) {
  g.chatList = {r.x, r.y - (g.screen == Screen::Viewing ? 0 : g.scroll), r.w, r.h};
  if (g.measuring) return;
  Canvas& c = C();
  if (g.chat.empty()) {
    std::wstring empty = g.screen == Screen::Hosting ? L"Itt beszélgethetsz a nézőkkel – ők is írhatnak." : L"Még senki nem írt. Köszönj a többieknek!";
    c.text(empty, r.inset(18, 0), 12.5f, Regular, cMuted, Center, true, true);
    return;
  }
  float w = r.w - 28, total = 0;
  for (ChatLine& m : g.chat) {
    if (m.hw != w) { // (measured once: a message's height at this width)
      float th = 0;
      c.measure(m.text.empty() ? L" " : m.text, 13, Regular, w, &th);
      m.h = 17 + th;
      m.hw = w;
    }
    total += m.h + 10;
  }
  g.chatBackTarget = std::clamp(g.chatBackTarget, 0.0f, std::max(0.0f, total + 8 - r.h));
  float back = A().to("chatback", g.chatBackTarget, 120);
  c.pushClip(r);
  float y = r.bottom() - 8 + back;
  for (size_t i = g.chat.size(); i-- > 0 && y > r.y;) {
    const ChatLine& m = g.chat[i];
    y -= m.h;
    if (y < r.bottom()) {
      float x = r.x + 14, nw = c.measure(m.name, 12, Semibold);
      c.text(m.name, {x, y, nw + 2, 16}, 12, Semibold, m.host ? cAccent : nameColor(m.from));
      x += nw + 6;
      std::wstring tag = m.host ? (m.mine ? L"megosztó (te)" : L"megosztó") : m.mine ? L"(te)" : L"";
      if (!tag.empty()) {
        float tw = c.measure(tag, 10.5f, Regular);
        c.text(tag, {x, y, tw + 2, 16}, 10.5f, Regular, cFaint);
        x += tw + 6;
      }
      c.text(m.time, {x, y, 60, 16}, 10.5f, Regular, cFaint);
      c.text(m.text, {r.x + 14, y + 17, w + 2, m.h - 15}, 13, Regular, m.mine ? cWhite : cText, Left, false, true);
    }
    y -= 10;
  }
  c.popClip();
}

/** How tall the box to write in is, with the name and the note under it. */
float chatInputHeight(float w) {
  float h = 30 + 8 + 26;
  if (!g.chatNote.empty()) {
    float nh = 0;
    C().measure(g.chatNote, 11.5f, Regular, w - 4, &nh);
    h += 6 + nh;
  }
  return h;
}

/** The box to write in and the send button; the name under them; a note (too fast, not sent…). */
void chatInput(float x, float y, float w) {
  field(ID_CHAT, {x, y, w - 38 - 8, 30});
  button(B_CHAT_SEND, {x + w - 38, y, 38, 30}, L"", Style::Primary, true, Icon::Send);
  tip(B_CHAT_SEND, L"Küldés (Enter)");
  y += 30 + 8;
  if (!g.measuring) C().text(L"Neved", {x + 2, y, 50, 26}, 12, Regular, cMuted);
  field(ID_NAME, {x + 52, y, w - 52, 26});
  y += 26;
  if (!g.chatNote.empty() && !g.measuring) {
    float nh = 0;
    C().measure(g.chatNote, 11.5f, Regular, w - 4, &nh);
    C().text(g.chatNote, {x + 2, y + 6, w - 4, nh + 2}, 11.5f, Regular, cWarn, Left, false, true);
  }
}

const float kChatW = 300; // the viewer's chat panel

/** The viewer's chat, at the right of the picture. */
void chatPanel(const Rect& p) {
  Canvas& c = C();
  c.verticalGradient(p, cWin1, cWin2);
  c.fillRect({p.x, p.y, 1, p.h}, rgb(0xFFFFFF, 0.08f));
  c.text(L"Chat", {p.x + 16, p.y, 120, 46}, 13, Semibold, cText);
  button(B_CHAT_CLOSE, {p.right() - 12 - 30, p.y + 8, 30, 30}, L"", Style::Ghost, true, Icon::Close);
  tip(B_CHAT_CLOSE, L"Chat bezárása (C)");
  float ih = chatInputHeight(p.w - 24);
  Rect list{p.x + 1, p.y + 46, p.w - 1, std::max(40.0f, p.h - 46 - ih - 24)};
  c.fillRect({p.x + 12, list.y - 1, p.w - 24, 1}, rgb(0xFFFFFF, 0.07f));
  chatMessages(list);
  c.fillRect({p.x + 12, list.bottom(), p.w - 24, 1}, rgb(0xFFFFFF, 0.07f));
  chatInput(p.x + 12, list.bottom() + 12, p.w - 24);
}

float drawHosting(float W, float) {
  Canvas& c = C();
  float cw = kHostW, x0 = std::floor((W - cw) / 2), y = kTopPad;
  // ÉLŐ (or SZÜNETEL), in a little pill
  if (!g.measuring) {
    std::wstring t = g.live ? L"ÉLŐ" : L"SZÜNETEL";
    Color col = g.live ? cErr : cMuted;
    float tw = c.measure(t, 11, Bold);
    Rect pill{std::floor(W / 2 - (tw + 32) / 2), y, tw + 32, 20};
    c.fillRound(pill, 10, withAlpha(col, 0.15f));
    dot(pill.x + 13, pill.cy(), col, 3.5f);
    c.text(t, {pill.x + 22, pill.y, tw + 4, pill.h}, 11, Bold, col);
  }
  y += 20 + 14;
  if (!g.measuring) c.text(L"SZOBAKÓD", {x0, y, cw, 14}, 11, Semibold, cMuted, Center);
  y += 14;
  if (!g.measuring) c.monoText(g.roomCode.empty() ? L"······" : g.roomCode, {x0, y, cw, 52}, 40, Bold, cText, Center);
  y += 52 + 4;
  if (!g.measuring) c.text(g.roomLink.empty() ? L"A link a kapcsolódás után jelenik meg…" : toW(g.roomLink), {x0, y, cw, 16}, 12, Regular, cMuted, Center);
  y += 16 + 14;
  bool copied = A().now() - g.copiedAt < 2000;
  if (copied && !g.measuring) A().keepGoing();
  button(B_COPY, {std::floor(W / 2 - 100), y, 200, 30}, copied ? L"Kimásolva" : L"Link másolása", copied ? Style::Success : Style::Secondary, true,
         copied ? Icon::Check : Icon::Copy, !g.roomLink.empty());
  y += 30 + 24;
  if (gamingHost()) y = localDevices(x0, y, cw);
  // remote desktop / gaming: who controls this computer; pairing a new device; taking control back
  if (controlSession(kKinds[size_t(g.kind)].type)) {
    if (kKinds[size_t(g.kind)].type == SessionType::EsportGaming) {
      const bool locked = !g.controlId.empty();
      group({x0, y, cw, 50});
      if (!g.measuring) {
        const wchar_t* text = g.mouseError ? L"Egérhiba. Használd az Irányítás vissza gombot." :
          g.mousePriority && !haveMouse() ? L"Nincs észlelt egér. Használd az Irányítás vissza gombot." :
          locked && !g.mousePriority ? L"Csak a távoli vezérlés előtt kapcsolható be." :
          L"Helyi kattintással leáll a távoli vezérlés, más ablakban is.";
        C().text(L"Helyi egér elsőbbsége", {x0 + 12, y + 7, cw - 94, 18}, 13, Regular, cText);
        C().text(text, {x0 + 12, y + 25, cw - 86, 17}, 11, Regular, g.mouseError ? cWarn : cMuted);
        if (locked) C().text(g.mouse.mode == MouseMode::Reclaim ? L"Aktív" : L"Ki",
            {x0 + cw - 70, y, 58, 50}, 12, Semibold, g.mouse.mode == MouseMode::Reclaim ? cOk : cMuted, Right);
        else toggleSwitch(B_MOUSE_PRIORITY, {x0, y, cw, 50}, g.mousePriority);
      }
      y += 50 + 10;
    }
    const bool open = g.pairingUntil > nowMs();
    std::wstring sub = open ? L"Párosítás nyitva: a másik eszközön nyisd meg ennek a szobának a linkjét"
                     : g.injector && g.injector->refused() ? L"Rendszergazdai (UAC) ablakba távolról nem lehet írni"
                                                          : L"Csak a párosított eszközeid csatlakozhatnak";
    group({x0, y, cw, 50});
    rowTitle({x0, y, cw - 160, 50}, g.controlBy.empty() ? L"Senki nem irányítja" : g.controlBy + L" irányítja", sub);
    if (!g.controlBy.empty()) button(B_TAKE_CONTROL, {x0 + cw - 12 - 150, y + 11, 150, 28}, L"Irányítás vissza", Style::Danger);
    else button(B_PAIR, {x0 + cw - 12 - 150, y + 11, 150, 28}, open ? L"Párosítás nyitva" : L"Eszköz párosítása", Style::Secondary, true, Icon::Plus, !open);
    y += 50 + 22;
  } else {
    // watching rooms: temporary read-only invitations (a guest never controls this computer)
    const size_t n = g.invites.items().size();
    const bool fresh = A().now() - g.inviteCopiedAt < 2500;
    if (fresh && !g.measuring) A().keepGoing();
    std::wstring sub = fresh ? L"Az új meghívó linkje a vágólapon – küldd el. Csak most látható."
                     : n ? std::to_wstring(n) + L" érvényes meghívó" + (g.inviteOnly ? L" · csak meghívóval lehet belépni" : L"")
                         : L"Csak nézésre szól, lejár, és bármikor visszavonható";
    group({x0, y, cw, 50});
    rowTitle({x0, y, cw - 160, 50}, L"Ideiglenes meghívó", sub);
    button(B_INVITE, {x0 + cw - 12 - 150, y + 11, 150, 28}, fresh ? L"Kimásolva" : L"Meghívó…", fresh ? Style::Success : Style::Secondary, true,
           fresh ? Icon::Check : Icon::Plus, !g.roomLink.empty());
    y += 50 + 22;
  }
  // how it goes
  float ih = 0;
  c.measure(g.info.empty() ? L" " : g.info, 11.5f, Regular, cw - 24, &ih);
  float sh = 40 + ih + 18;
  group({x0, y, cw, sh}, {y + 40});
  if (!g.measuring) {
    if (g.statusKind.empty()) spinner(x0 + 20, y + 20, 6.5f, cMuted);
    else dot(x0 + 20, y + 20, g.statusKind == "ok" ? cOk : g.statusKind == "warn" ? cWarn : g.statusKind == "error" ? cErr : cMuted);
    c.text(g.statusText, {x0 + 36, y, cw - 48, 40}, 13, Regular, g.statusKind == "error" ? cErr : cText);
    c.text(g.info, {x0 + 12, y + 40 + 9, cw - 24, ih + 2}, 11.5f, Regular, cMuted, Left, false, true);
  }
  y += sh + 22;
  // the chat with the viewers
  if (!g.measuring) c.text(L"Chat", {x0 + 4, y, 200, 18}, 13, Semibold, cText);
  y += 18 + 7;
  float lh = 170, chh = chatInputHeight(cw - 24);
  group({x0, y, cw, lh + 12 + chh + 12}, {y + lh});
  chatMessages({x0, y, cw, lh});
  chatInput(x0 + 12, y + lh + 12, cw - 24);
  y += lh + 12 + chh + 12 + 22;
  // the viewers
  int count = int(g.viewers.size());
  if (!g.measuring) {
    c.text(L"Nézők", {x0 + 4, y, 200, 18}, 13, Semibold, cText);
    if (count) c.text(std::to_wstring(count), {x0 + cw - 104, y, 100, 18}, 12, Regular, cMuted, Right);
  }
  y += 18 + 7;
  if (count == 0) {
    group({x0, y, cw, 56});
    if (!g.measuring) c.text(L"Még nincs néző – küldd el a linket vagy a kódot.", {x0, y, cw, 56}, 12.5f, Regular, cMuted, Center);
    y += 56;
  } else {
    float rh = 46;
    group({x0, y, cw, rh * float(count)});
    int i = 0;
    for (const Json& v : g.viewers.items()) {
      Rect r{x0, y + rh * float(i), cw, rh};
      if (i > 0 && !g.measuring) c.fillRect({x0 + 12, std::floor(r.y), cw - 24, 1}, rgb(0xFFFFFF, 0.09f));
      viewerRow(v, r);
      i++;
    }
    y += rh * float(count);
  }
  y += 22;
  // pause, stop
  float pw = 130, sw = 170, gap = 10, bx = std::floor(W / 2 - (pw + gap + sw) / 2);
  button(B_PAUSE, {bx, y, pw, 30}, g.live ? L"Szünet" : L"Folytatás", Style::Secondary, true, g.live ? Icon::Pause : Icon::Play);
  button(B_STOP, {bx + pw + gap, y, sw, 30}, L"Megosztás vége", Style::Danger);
  y += 30;
  return y + kBottomPad;
}

const float kBarH = 52;

/** The viewer's bar: where its parts are (the drawing and the volume drag use the same numbers). */
struct BarLayout {
  Rect leave, full, volume, mute, spatial, more, chat, control;
  float textRight;
};

BarLayout barLayout(float W) {
  BarLayout b;
  float right = W - 12;
  b.leave = {right - 104, 11, 104, 30};
  right -= 104 + 10;
  b.full = {right - 34, 11, 34, 30};
  right -= 34 + 14;
  b.volume = {right - 96, kBarH / 2 - 2, 96, 4};
  right -= 96 + 6;
  b.mute = {right - 34, 11, 34, 30};
  right -= 34 + 8;
  b.spatial = {right - 34, 11, 34, 30};
  right -= 34 + 8;
  b.more = {right - 34, 11, 34, 30};
  right -= 34 + 8;
  b.chat = {right - 34, 11, 34, 30};
  right -= 34 + 8;
  // (remote desktop / gaming: pairing, then control)
  if (g.viewKind == "remote" || g.viewKind == "gaming") {
    b.control = {right - 120, 11, 120, 30};
    right -= 120 + 8;
  }
  b.textRight = right - 12;
  return b;
}

float drawViewing(float W, float H) {
  Canvas& c = C();
  float barH = g.fullscreen ? 0 : kBarH;
  if (g.measuring) return H;
  float VW = W - (g.chatOpen ? kChatW : 0); // the picture's width (the chat at its right)
  c.fillRect({0, barH, VW, H - barH}, rgb(0x000000));
  if (!g.fullscreen) {
    BarLayout b = barLayout(W);
    c.verticalGradient({0, 0, W, barH}, cWin1, cWin2);
    c.fillRect({0, barH - 1, W, 1}, rgb(0xFFFFFF, 0.08f));
    dot(22, barH / 2, g.picture ? cOk : cWarn);
    button(B_LEAVE, b.leave, L"Kilépés", Style::Danger);
    button(B_FULL, b.full, L"", Style::Ghost, true, Icon::FullScreen);
    tip(B_FULL, L"Teljes képernyő (F)");
    button(B_NEW, b.more, L"", Style::Ghost, true, Icon::Plus);
    tip(B_NEW, L"Új ablak – még egy szoba nézése (Ctrl+N)");
    button(B_CHAT, b.chat, L"", g.chatOpen ? Style::Secondary : Style::Ghost, true, Icon::Chat);
    tip(B_CHAT, g.chatOpen ? L"Chat bezárása (C)" : L"Chat (C)");
    if (b.control.w > 0) {
      if (!g.picture) {
        button(B_PAIR_VIEW, b.control, L"Párosítás", Style::Secondary);
        tip(B_PAIR_VIEW, L"Ezt az eszközt párosítja a géppel (a gép tulajdonosa engedélyezi; a szoba linkjével)");
      } else {
        const bool on = g.viewControl == "granted" || g.viewControl == "asked";
        button(B_CONTROL, b.control, g.viewControl == "granted" ? L"Irányítás ki" : g.viewControl == "asked" ? L"Kérve…" : L"Irányítás",
               on ? Style::Primary : Style::Secondary);
        tip(B_CONTROL, L"Az egér és a billentyűzet a távoli gépre megy, ha a képre kattintasz. Vissza: Ctrl+Alt");
      }
    }
    if (g.unread > 0 && !g.chatOpen) { // what came while it was closed
      std::wstring n = g.unread > 99 ? L"99+" : std::to_wstring(g.unread);
      float bw = std::max(17.0f, c.measure(n, 10.5f, Bold) + 9);
      Rect badge{b.chat.right() - bw + 5, b.chat.y - 4, bw, 17};
      c.fillRound(badge, 8.5f, cAccent);
      c.text(n, badge, 10.5f, Bold, cOnAccent, Center);
    }
    // volume: the icon mutes, the bar sets it
    hit(B_VOLUME, {b.volume.x - 8, 12, b.volume.w + 16, 28});
    float vol = A().to("vol", g.muted ? 0.0f : g.volume, 90);
    float vh = A().to(key("h", B_VOLUME), g.hover == B_VOLUME || g.draggingVolume ? 1.0f : 0.0f, 120);
    c.fillRound(b.volume, 2, rgb(0xFFFFFF, 0.18f));
    c.fillRound({b.volume.x, b.volume.y, std::max(4.0f, b.volume.w * vol), b.volume.h}, 2, cAccent);
    c.fillCircle(b.volume.x + b.volume.w * vol, b.volume.cy(), 6 + 1.2f * vh, cWhite);
    button(B_MUTE, b.mute, L"", Style::Ghost, true, g.muted ? Icon::Mute : Icon::Volume);
    tip(B_MUTE, g.muted ? L"Hang vissza (M)" : L"Némítás (M)");
    button(B_SPATIAL, b.spatial, L"", g.spatial ? Style::Secondary : Style::Ghost, true, Icon::Headphones);
    tip(B_SPATIAL, g.spatial ? L"Térhatású hang kikapcsolása (H)" : L"Térhatású hang fejhallgatóhoz (H)");
    std::wstring head = L"Szoba: " + g.roomCode;
    c.text(head, {38, 0, 220, barH}, 13, Semibold, cText);
    float hw = c.measure(head, 13, Semibold);
    c.text(g.viewInfo, {38 + hw + 14, 0, std::max(0.0f, b.textRight - (38 + hw + 14)), barH}, 12, Regular, cMuted);
  }
  if (g.chatOpen) chatPanel({VW, barH, W - VW, H - barH});
  if (!g.picture || g.transitioning || !g.player || !g.player->hasPicture()) {
    float cy = barH + (H - barH) / 2;
    spinner(VW / 2, cy - 28, 15, cMuted);
    c.text(g.overlayText, {40, cy + 2, VW - 80, 60}, 14, Medium, withAlpha(cText, 0.9f), Center, false, true);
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
  c.text(L"Screen Share", {0, y, W, 24}, 17, Bold, cWhite, Center);
  y += 26;
  c.text(std::wstring(L"Verzió ") + kVersion + L" (" + kBuild + L")", {0, y, W, 18}, 12, Regular, cMuted, Center);
  y += 30;
  float th = 0;
  c.measure(kCopyright, 11.5f, Regular, W - 56, &th);
  c.text(kCopyright, {28, y, W - 56, th + 4}, 11.5f, Regular, cFaint, Center, false, true);
  y += th + 22;
  Rect r{std::floor(W / 2 - 105), y, 210, 30};
  if (g.updating && g.updateProgress >= 0) {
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
  button(B_SITE, {std::floor(W / 2 - 70), y, 140, 28}, L"mozizas.hu", Style::Ghost, true, Icon::Link);
  y += 40;
  const wchar_t* credits = L"NVIDIA Video Codec SDK (MIT)";
  c.measure(credits, 10.5f, Regular, W - 40, &th);
  c.text(credits, {20, y, W - 40, th + 4}, 10.5f, Regular, cFaint, Center, false, true);
}

/** A question over the screen (the Mac's alert): the title, the text, the buttons. */
void drawModal(float W, float H) {
  Canvas& c = C();
  float k = A().to("modal", g.modal.open ? 1.0f : 0.0f, 170);
  if (k < 0.005f) return;
  if (g.modal.open) g.hits.clear(); // only the dialog answers
  c.pushAlpha(k);
  c.fillRect({0, 0, W, H}, rgb(0x000000, 0.45f));
  float w = std::min(360.0f, W - 40), th = 0;
  c.measure(g.modal.text, 13, Regular, w - 48, &th);
  const float boxH = g.modal.input ? 28 + 14 : 0;
  float h = 24 + 22 + 8 + th + 22 + boxH + 30 + 22;
  Rect r{std::floor((W - w) / 2), std::floor((H - h) / 2), w, h};
  c.pushScale(A().spring("modalScale", g.modal.open ? 1.0f : 0.94f, 380, 0.7f), r.cx(), r.cy()); // (up on a spring)
  c.shadow(r, 14, 1.4f);
  c.fillRound(r, 14, rgb(0x2E2E33));
  c.strokeRound(r, 14, rgb(0xFFFFFF, 0.12f), 1);
  float x = r.x + 24, y = r.y + 24;
  c.text(g.modal.title, {x, y, w - 48, 22}, 15, Semibold, cText);
  y += 22 + 8;
  c.text(g.modal.text, {x, y, w - 48, th + 4}, 13, Regular, cMuted, Left, false, true);
  y += th + 22;
  if (g.modal.input) {
    Rect f{x, y, w - 48, 28};
    c.fillRound(f, 6, cField);
    c.strokeRound(f, 6, rgb(0xFFFFFF, 0.14f), 1);
    g.fieldRects[ID_MODAL_EDIT] = f.offset(0, g.scroll); // (the dialog does not scroll: placeChild takes the scroll off)
    y += boxH;
  }
  float bw = (w - 48 - 10) / 2;
  if (g.modal.cancel.empty()) {
    button(B_MODAL_OK, {x, y, w - 48, 30}, g.modal.ok, Style::Primary);
  } else {
    button(B_MODAL_CANCEL, {x, y, bw, 30}, g.modal.cancel, Style::Secondary);
    button(B_MODAL_OK, {x + bw + 10, y, bw, 30}, g.modal.ok, g.modal.danger ? Style::Danger : Style::Primary);
  }
  c.popScale();
  c.popAlpha();
}

void ask(const std::wstring& title, const std::wstring& text, const std::wstring& ok, const std::wstring& cancel, bool danger, std::function<void()> action) {
  if (g.mouse.mode == MouseMode::Probe) stopLocalMouse();
  if (!g.modal.open) { // it comes up from nothing
    A().set("modal", 0);
    A().set("modalScale", 0.88f);
  }
  g.modal.open = true;
  g.modal.title = title;
  g.modal.text = text;
  g.modal.ok = ok;
  g.modal.cancel = cancel;
  g.modal.danger = danger;
  g.modal.input = false;
  g.modal.pairId.clear();
  g.modal.action = std::move(action);
  g.modal.cancelAction = nullptr;
  g.hover = g.pressed = ID_NONE;
  SetFocus(g.wnd);
  InvalidateRect(g.wnd, nullptr, FALSE);
}

void updateChildren();

/** A question with a text box (a number, say): done gets what was typed, on OK. */
void askText(const std::wstring& title, const std::wstring& text, const std::wstring& ok, const std::wstring& initial,
             std::function<void(const std::wstring&)> done) {
  ask(title, text, ok, L"Mégse", false, [done] { done(getText(g.modalEdit)); });
  g.modal.input = true;
  SetWindowTextW(g.modalEdit, initial.c_str());
  updateChildren();
  SetFocus(g.modalEdit);
  SendMessageW(g.modalEdit, EM_SETSEL, 0, -1);
}

void closeModal(bool confirmed) {
  if (!g.modal.open) return;
  g.modal.open = false;
  g.modal.pairId.clear();
  if (g.modal.input) {
    g.modal.input = false;
    updateChildren();
    SetFocus(g.wnd);
  }
  std::function<void()> action = std::move(g.modal.action), cancelAction = std::move(g.modal.cancelAction);
  g.modal.action = g.modal.cancelAction = nullptr;
  if (confirmed && action) action();
  if (!confirmed && cancelAction) cancelAction();
  InvalidateRect(g.wnd, nullptr, FALSE);
}

float drawScreen(Screen s, float W, float H) {
  switch (s) {
    case Screen::Home: return drawHome(W, H);
    case Screen::Hosting: return drawHosting(W, H);
    case Screen::Viewing: return drawViewing(W, H);
  }
  return H;
}

/* ------------------------------------------------ the window: as tall as what it shows (as the Mac's) */

const UINT WM_FIT = WM_APP + 5;

float screenWidth(Screen s) { return (s == Screen::Hosting ? kHostW : kHomeW) + 2 * kSide; }

/** How tall a compact screen's content is (laid out, not drawn). */
float measureScreen(Screen s) {
  bool was = g.measuring;
  g.measuring = true;
  float h = drawScreen(s, screenWidth(s), 0);
  g.measuring = was;
  return h;
}

/** The compact window to the size of its content: its top centre stays (or goes back where it was
 *  before watching), and it stays on the screen. */
void fitWindow() {
  if (g.screen == Screen::Viewing || g.fullscreen || IsIconic(g.wnd) || IsZoomed(g.wnd)) return;
  RECT want{0, 0, px(screenWidth(g.screen)), px(g.contentHeight)};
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

/** After something that changes the layout (a tab, an error, a viewer): measured and fitted now. */
void relayout() {
  if (g.screen != Screen::Viewing) {
    g.contentHeight = measureScreen(g.screen);
    fitWindow();
  }
  animate();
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

void updateChildren() {
  bool home = g.screen == Screen::Home && !g.transitioning;
  placeChild(ID_PASSWORD, g.pass, home && g.tab == 0);
  placeChild(ID_ACCESS, g.access, home && g.tab == 0);
  placeChild(ID_CODE, g.code, home && g.tab == 1);
  placeChild(ID_JOIN_ACCESS, g.joinAccess, home && g.tab == 1);
  const bool signIn = home && g.tab == 2 && !g.account.isObject();
  placeChild(ID_ACC_USER, g.accUser, signIn);
  placeChild(ID_ACC_PASS, g.accPass, signIn);
  placeChild(ID_ACC_CODE, g.accCode, signIn && g.accCodeNeeded);
  bool chat = !g.transitioning && !g.modal.open && (g.screen == Screen::Hosting || (g.screen == Screen::Viewing && g.chatOpen));
  placeChild(ID_CHAT, g.chatEdit, chat);
  placeChild(ID_NAME, g.nameEdit, chat);
  placeChild(ID_MODAL_EDIT, g.modalEdit, g.modal.open && g.modal.input);
  // (the window only once a frame is on it: before that a new swap chain shows whatever was there)
  bool video = g.screen == Screen::Viewing && g.picture && !g.transitioning && g.player && g.player->hasPicture();
  if (video) {
    RECT rc;
    GetClientRect(g.wnd, &rc);
    int top = g.fullscreen ? 0 : px(kBarH);
    RECT want = {0, top, std::max<LONG>(1, rc.right - (g.chatOpen ? px(kChatW) : 0)), std::max<LONG>(top + 1, rc.bottom)};
    RECT& was = g.placed[-1];
    if (!EqualRect(&was, &want)) {
      was = want;
      SetWindowPos(g.video, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top, SWP_NOZORDER | SWP_NOACTIVATE);
      if (g.player) g.player->resized();
    }
  }
  if ((IsWindowVisible(g.video) != FALSE) != video) ShowWindow(g.video, video ? SW_SHOWNA : SW_HIDE);
}

/* ------------------------------------------------ painting */

void paint() {
  Canvas& c = C();
  if (!c.begin(g.wnd, float(g.dpi))) return;
  A().frame(nowMs());
  g.hits.clear();
  g.tips.clear();
  g.chatList = {};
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
    if (g.screen != Screen::Viewing)
      for (Hit& hh : g.hits) hh.r.y -= g.scroll;
  }
  drawModal(W, H);
  drawTip(W, H);
  if (g.screen == Screen::Viewing && g.picture && g.player && !g.player->hasPicture()) A().keepGoing(); // until the first frame shows
  c.end();
  updateChildren();
  // the compact window follows its content (once the cross-fade is over)
  if (!g.transitioning && g.screen != Screen::Viewing && !g.fitPosted && (std::fabs(g.contentHeight - H) > 0.75f || std::fabs(screenWidth(g.screen) - W) > 0.75f)) {
    g.fitPosted = true;
    PostMessageW(g.wnd, WM_FIT, 0, 0);
  }
  if (A().active()) {
    animate();
  } else if (g.animTimer) {
    KillTimer(g.wnd, TIMER_ANIM);
    g.animTimer = false;
  }
}

void show(Screen s) {
  if (s == g.screen) return;
  stopLocalMouse();
  bool fromViewer = g.screen == Screen::Viewing;
  g.prev = g.screen;
  g.screen = s;
  g.transitioning = true;
  g.transitionStart = nowMs();
  g.scrollTarget = 0;
  A().set("scroll", 0);
  g.scroll = 0;
  g.hover = g.pressed = ID_NONE;
  if (s == Screen::Viewing) {
    enterViewerWindow();
  } else {
    if (fromViewer) leaveViewerWindow();
    g.contentHeight = measureScreen(s);
    fitWindow();
  }
  updateChildren(); // the text boxes and the picture hide while the screens cross-fade
  if (s != Screen::Home) SetFocus(g.wnd);
  animate();
}

/** Megosztás or Nézés on the home screen. */
void setTab(int tab) {
  if (tab == g.tab) return;
  if (g.screen == Screen::Home) stopLocalMouse();
  g.tab = tab;
  saveDword(L"Tab", DWORD(tab));
  A().set("pane", 0);
  g.hover = ID_NONE;
  relayout();
  updateChildren();
  if (tab == 1) SetFocus(g.code);
  else if (tab == 2) SetFocus(g.account.isObject() ? g.wnd : GetWindowTextLengthW(g.accUser) == 0 ? g.accUser : g.accPass);
  else if (GetWindowTextLengthW(g.pass) == 0) SetFocus(g.pass);
  else SetFocus(g.wnd);
}

/** The invitations' menu: a new one (its link goes to the clipboard), invite-only, revoking one. */
void openInviteMenu() {
  auto it = g.controlRects.find(B_INVITE);
  if (it == g.controlRects.end() || !g.engine) return;
  Rect r = it->second;
  HMENU m = CreatePopupMenu();
  for (size_t k = 0; k < std::size(kInviteKinds); k++) {
    HMENU sub = CreatePopupMenu(); // (DestroyMenu takes it with m)
    for (size_t i = 0; i < std::size(kInviteLifetimes); i++) AppendMenuW(sub, MF_STRING, kMenuInvite0 + UINT(k * 10 + i), kInviteLifetimes[i].name);
    AppendMenuW(m, MF_POPUP, UINT_PTR(sub), kInviteKinds[k].name);
  }
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING | (g.inviteOnly ? MF_CHECKED : 0), kMenuInviteOnly, L"Csak meghívóval lehet belépni");
  const std::vector<Json> list = g.invites.items();
  if (!list.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  for (size_t i = 0; i < list.size() && i < 20; i++) {
    const Json& inv = list[i];
    time_t t = time_t(inv["expires"].num() / 1000);
    tm lt{};
    localtime_s(&lt, &t);
    wchar_t until[48];
    if (inv["session"].b(false)) wcscpy_s(until, L"a megosztás végé"); // (+ "-ig")
    else wcsftime(until, 48, L"%m.%d. %H:%M", &lt);
    std::wstring label = inv["label"].str("").empty() ? L"meghívó" : toW(inv["label"].str(""));
    std::wstring left = inv["uses"].isNumber() ? L"még " + std::to_wstring(int(inv["uses"].num())) + L" belépés" : L"korlátlan";
    AppendMenuW(m, MF_STRING, kMenuRevoke0 + UINT(i), (L"Visszavonás: " + label + L" · " + until + L"-ig · " + left + L" · " +
                                                        std::to_wstring(int(inv["watching"].num())) + L" néz" +
                                                        (inv["numeric"].b(false) ? L" · kóddal" : L"")).c_str());
  }
  POINT pt{px(r.x), px(r.bottom() - g.scroll + 3)};
  ClientToScreen(g.wnd, &pt);
  g.pressed = g.hover = ID_NONE;
  invalidate();
  UINT cmd = UINT(TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, pt.x, pt.y, g.wnd, nullptr));
  DestroyMenu(m);
  if (cmd >= kMenuInvite0 && cmd < kMenuInvite0 + 10 * std::size(kInviteKinds) && (cmd - kMenuInvite0) % 10 < std::size(kInviteLifetimes)) {
    const InviteKind& k = kInviteKinds[(cmd - kMenuInvite0) / 10];
    const int ttl = kInviteLifetimes[(cmd - kMenuInvite0) % 10].ttl;
    if (ttl >= 0) {
      g.engine->createInvite(ttl, k.uses, k.viewers, "", "", k.numeric);
    } else {
      askText(L"Egyéni érvényesség", L"Hány percig legyen érvényes a meghívó? 5 perctől 7 napig (10080 perc).", L"Meghívó készítése",
              loadString(L"InviteMinutes").empty() ? L"120" : loadString(L"InviteMinutes"), [k](const std::wstring& typed) {
                int minutes = 0;
                try { minutes = std::stoi(typed); } catch (...) {}
                if (minutes < 5 || minutes > 7 * 24 * 60) {
                  ask(L"Nem készült meghívó", L"Az érvényesség 5 perc és 7 nap (10080 perc) között lehet.", L"Rendben", L"", false, nullptr);
                  return;
                }
                saveString(L"InviteMinutes", std::to_wstring(minutes));
                if (g.engine) g.engine->createInvite(minutes * 60, k.uses, k.viewers, "", "", k.numeric);
              });
    }
  } else if (cmd == kMenuInviteOnly) {
    g.engine->setInviteOnly(!g.inviteOnly);
  } else if (cmd >= kMenuRevoke0 && cmd < kMenuRevoke0 + list.size()) {
    g.engine->revokeInvite(list[cmd - kMenuRevoke0]["id"].str());
  }
}

void copyText(const std::string& text);

/** A pop-up's menu, under it (Windows' own, dark): the choice is kept. */
void openMenu(int id) {
  auto it = g.controlRects.find(id);
  if (it == g.controlRects.end()) return;
  Rect r = it->second;
  HMENU m = CreatePopupMenu();
  if (id == B_KIND) {
    for (size_t i = 0; i < std::size(kKinds); i++) AppendMenuW(m, MF_STRING | (int(i) == g.kind ? MF_CHECKED : 0), kMenuKind0 + UINT(i), kKinds[i].name);
  } else if (id == B_MONITOR) {
    for (size_t i = 0; i < g.monitors.size(); i++) AppendMenuW(m, MF_STRING | (int(i) == g.monitor ? MF_CHECKED : 0), kMenuMonitor0 + UINT(i), g.monitors[i].name.c_str());
  } else {
    for (size_t i = 0; i < std::size(kQualities); i++) AppendMenuW(m, MF_STRING | (int(i) == g.quality ? MF_CHECKED : 0), kMenuQuality0 + UINT(i), kQualities[i].name);
  }
  POINT pt{px(r.x), px(r.bottom() - g.scroll + 3)};
  ClientToScreen(g.wnd, &pt);
  g.pressed = g.hover = ID_NONE;
  invalidate();
  UINT cmd = UINT(TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, pt.x, pt.y, g.wnd, nullptr));
  DestroyMenu(m);
  if (cmd >= kMenuQuality0 && cmd < kMenuQuality0 + std::size(kQualities)) {
    g.quality = int(cmd - kMenuQuality0);
    saveDword(L"Quality4", DWORD(g.quality));
  } else if (cmd >= kMenuKind0 && cmd < kMenuKind0 + std::size(kKinds)) {
    stopLocalMouse();
    g.kind = int(cmd - kMenuKind0);
    g.showHid = false;
    refreshLocalHid();
    saveDword(L"Kind", DWORD(g.kind));
  } else if (cmd >= kMenuMonitor0 && cmd < kMenuMonitor0 + g.monitors.size()) {
    g.monitor = int(cmd - kMenuMonitor0);
    saveDword(L"Monitor", DWORD(g.monitor));
  }
  relayout(); // (another hint)
}

/* ------------------------------------------------ more windows: each its own process, a little offset */

/** Another window (to watch one more room – on its Nézés tab): this program once more, near this window.
 *  `restore`: that window goes back into this kept room. */
void newWindow(bool watch = true, const std::string& restore = "") {
  wchar_t exe[MAX_PATH];
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
  RECT wr;
  GetWindowRect(g.wnd, &wr);
  std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --from " + std::to_wstring(wr.left) + L" " + std::to_wstring(wr.top) + (watch ? L" --watch" : L"");
  if (!restore.empty()) cmd += L" --restore " + widen(restore);
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

/** The title (on the taskbar, Alt+Tab): which room this window shows. */
void setTitle(const std::wstring& what) {
  SetWindowTextW(g.wnd, what.empty() ? L"Screen Share" : (what + L" – Screen Share").c_str());
}

/** The other Screen Share windows (other processes of this program). */
std::vector<HWND> otherWindows() {
  std::vector<HWND> out;
  EnumWindows(
      [](HWND h, LPARAM lp) -> BOOL {
        wchar_t cls[32];
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() && GetClassNameW(h, cls, 32) && std::wstring(cls) == L"ScreenShare") reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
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

/* ------------------------------------------------ sessions */

/* ------------------------------------------------ the room's chat (what it does) */

/** A note under the box to write in (too fast, not sent…); `lasting`: until the next one. */
void setChatNote(const std::wstring& text, bool lasting = false) {
  g.chatNote = text;
  g.chatNoteAt = lasting ? 0 : nowMs();
  relayout();
}

/** With the panel closed: the newest message over the picture's bottom left for a few seconds. */
void hidePop() {
  g.popAt = 0;
  if (g.pop) ShowWindow(g.pop, SW_HIDE);
}

void showPop(const ChatLine& m) {
  if (IsIconic(g.wnd)) return;
  if (!g.pop) g.pop = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"SSChatPop", L"", WS_POPUP, 0, 0, 10, 10, g.wnd, nullptr, g.inst, nullptr);
  if (!g.pop) return;
  g.popLine = m;
  // as wide as it needs (at most 380), the text wrapped under the name
  Canvas& c = g.popCanvas;
  float w = std::min(380.0f, std::max(c.measure(m.text, 13.5f, Regular), c.measure(m.name, 12.5f, Semibold)) + 30), th = 0;
  c.measure(m.text, 13.5f, Regular, w - 28, &th);
  RECT rc;
  GetClientRect(g.wnd, &rc);
  int pw = px(w), ph = px(th + 40);
  POINT at{px(16), rc.bottom - px(18) - ph};
  ClientToScreen(g.wnd, &at);
  SetWindowPos(g.pop, HWND_TOP, at.x, at.y, pw, ph, SWP_NOACTIVATE);
  SetWindowRgn(g.pop, CreateRoundRectRgn(0, 0, pw + 1, ph + 1, px(20), px(20)), TRUE);
  if (g.popAt == 0) SetLayeredWindowAttributes(g.pop, 0, 0, LWA_ALPHA);
  g.popAt = nowMs();
  ShowWindow(g.pop, SW_SHOWNOACTIVATE);
  InvalidateRect(g.pop, nullptr, FALSE);
  SetTimer(g.pop, 1, 16, nullptr);
}

void paintPop() {
  Canvas& c = g.popCanvas;
  if (!c.begin(g.pop, float(g.dpi))) return;
  float W = c.width(), H = c.height();
  const ChatLine& m = g.popLine;
  c.clear(rgb(0x1E1E23));
  c.strokeRound({0.5f, 0.5f, W - 1, H - 1}, 10, rgb(0xFFFFFF, 0.14f), 1);
  c.text(m.name, {14, 9, W - 28, 18}, 12.5f, Semibold, m.host ? cAccent : nameColor(m.from));
  c.text(m.text, {14, 28, W - 28, H - 34}, 13.5f, Regular, cText, Left, false, true);
  c.end();
}

LRESULT CALLBACK popProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

/** The viewer's chat panel on or off (kept); open, it is ready to type in. */
void setChatOpen(bool open, bool focus = true) {
  g.chatOpen = open;
  saveDword(L"ChatOpen", open);
  if (open) {
    g.unread = 0;
    g.chatBackTarget = 0;
    hidePop();
  }
  g.placed.erase(-1); // the picture gets narrower / wider
  invalidate();
  UpdateWindow(g.wnd);
  if (open && focus) SetFocus(g.chatEdit);
  else if (!open) SetFocus(g.wnd);
  animate();
}

void sendChat() {
  std::wstring t = getText(g.chatEdit);
  size_t a = t.find_first_not_of(L" \t"), b = t.find_last_not_of(L" \t");
  if (a == std::wstring::npos) return;
  t = t.substr(a, b - a + 1);
  if (!g.engine) {
    setChatNote(L"Nem vagy szobában – az üzenet nem ment el.");
    return;
  }
  g.chatPending = t; // (back in the box if it could not go)
  g.engine->sendChat(narrow(t.c_str()));
  SetWindowTextW(g.chatEdit, L"");
  g.chatBackTarget = 0;
  animate();
}

/** The name in the chat: kept, and told to the room (empty: the server's – Megosztó, Néző 3…). */
void commitName() {
  std::wstring n = getText(g.nameEdit);
  size_t a = n.find_first_not_of(L" \t"), b = n.find_last_not_of(L" \t");
  n = a == std::wstring::npos ? L"" : n.substr(a, std::min<size_t>(b - a + 1, 24));
  if (n == loadString(L"ChatName")) return;
  saveString(L"ChatName", n);
  if (g.engine && !n.empty()) g.engine->setName(narrow(n.c_str()));
}

/** This window's room into the registry – and again now and then (how fresh it is says whether the
 *  server still keeps it). */
void rememberRoom(const std::string& code, bool host, const std::string& token) {
  if (!g.savedCode.empty() && g.savedCode != code) forgetRoom(g.savedCode);
  g.savedCode = code;
  g.savedHost = host;
  g.savedToken = token;
  g.savedAt = nowMs();
  saveRoom(code, host, token);
}

/** Done with the room (ended, left): the app does not go back into it. */
void forgetSaved() {
  forgetRoom(g.savedCode);
  g.savedCode.clear();
  g.savedToken.clear();
  g.restoring = false;
}

/** A new room: its chat starts empty (what was said there comes from the server). */
void resetChat() {
  g.chat.clear();
  g.unread = 0;
  g.chatBackTarget = 0;
  g.chatPending.clear();
  g.chatNote.clear();
  hidePop();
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

void endSession() {
  stopLocalMouse();
  g.mousePriority = false;
  g.session++;
  hidePop();
  if (g.host) g.host->stop(); // no more frames to the engine
  if (g.player) g.player->detach(); // its decoding thread calls the engine no more
  stopCapture();
  g.engine.reset();           // says goodbye to the server; no more callbacks after this
  g.injector.reset();         // (after the engine: it lets go of what it held there first)
  g.controlId.clear();
  g.controlBy.clear();
  g.pairingUntil = 0;
  if (!g.modal.pairId.empty()) closeModal(false); // (nobody is left to answer)
  g.invites = Json::array();
  g.inviteOnly = false;
  g.viewKind = "screen";
  g.viewControl = "off";
  g.viewPads = 0;
  g.controlNote.clear();
  g.host.reset();
  g.player.reset();
  g.audioOut.reset();
  g.picture = false;
}

void setError(std::wstring& where, const std::wstring& text, const char* animKey) {
  where = text;
  A().set(animKey, 0);
  relayout();
}

/** Sharing; `resumeCode` / `resumeToken`: going back into that room (kept by the server for its sharer:
 *  the same code and link – the token does, no password needed). */
/* ------------------------------------------------ the account (Fiók) */

/** The app's own connection for the account (its sign-in, Saját gépek): this computer is one of them. */
void startAccount() {
  if (g.accountEngine) return;
  EngineConfig cfg;
  cfg.server = g.server;
  cfg.webSocket = openAppWebSocket;
  DeviceIdentity d = deviceIdentity();
  cfg.computerId = base64Encode(d.key.pub.data(), 32);
  cfg.computerName = d.name;
  cfg.computerOs = "windows";
  EngineCallbacks cb;
  HWND wnd = g.wnd;
  cb.event = [wnd](const Json& e) { PostMessageW(wnd, WM_ACCOUNT, 0, LPARAM(new std::string(e.dump()))); };
  g.accountEngine.reset(new Engine(cfg, cb));
}

/** At the start: the sign-in kept (encrypted for this Windows user). */
void resumeAccount() {
  std::string token = narrow(loadSecret(L"AccountToken").c_str());
  if (token.empty()) return;
  startAccount();
  g.accountEngine->account(Json::object().set("t", "account-resume").set("token", token));
  SecureZeroMemory(token.data(), token.size());
}

void accountSignIn() {
  if (g.accBusy) return;
  std::string user = narrow(getText(g.accUser).c_str()), password = narrow(getText(g.accPass).c_str());
  if (user.empty() || password.empty()) return setError(g.accErr, L"Add meg a fiók nevét és a jelszavát.", "accErr");
  if (g.accCodeNeeded && GetWindowTextLengthW(g.accCode) != 6) return setError(g.accErr, L"A kód 6 számjegy a hitelesítő alkalmazásból.", "accErr");
  Json m = Json::object();
  m.set("t", "account-login").set("user", user).set("password", password).set("label", "Windows – " + deviceIdentity().name);
  if (g.accCodeNeeded) m.set("code", narrow(getText(g.accCode).c_str()));
  SecureZeroMemory(password.data(), password.size());
  saveString(L"AccountUser", getText(g.accUser));
  startAccount();
  g.accBusy = true;
  g.accErr.clear();
  g.accountEngine->account(m);
  relayout();
}

std::wstring accountErrorText(const std::string& code, bool wrong) {
  if (code == "account-auth") return L"Hibás fióknév vagy jelszó.";
  if (code == "account-code") return wrong ? L"Hibás kód – nézd meg újra a hitelesítő alkalmazásban." : L"Írd be a kódot a hitelesítő alkalmazásból.";
  if (code == "rate") return L"Túl sok próbálkozás. Várj egy kicsit, és próbáld újra.";
  if (code == "offline") return L"Nem érem el a szervert. Nézd meg az internetkapcsolatot.";
  if (code == "timeout") return L"A szerver nem válaszolt. Lehet, hogy még nem tud fiókokat kezelni (frissíteni kell).";
  if (code == "storage") return L"A szerver nem tudta elmenteni. Próbáld újra később.";
  if (code == "account-full") return L"A fiókban nincs több hely (túl sok gép vagy belépés).";
  return L"Nem sikerült (" + toW(code) + L").";
}

void onAccountEvent(const Json& e) {
  const std::string type = e["type"].str();
  if (type == "account") {
    g.accBusy = false;
    if (e["user"].isString()) {
      if (e["token"].isString()) saveSecret(L"AccountToken", widen(e["token"].str()));
      Json kept = Json::object();
      kept.set("user", e["user"]).set("computers", e["computers"]).set("computer", e["computer"]).set("totp", e["totp"]);
      g.account = kept; // (the token is not kept here: only encrypted)
      g.accCodeNeeded = false;
      g.accErr.clear();
      SetWindowTextW(g.accPass, L"");
      SetWindowTextW(g.accCode, L"");
    } else {
      g.account = Json();
      saveSecret(L"AccountToken", L"");
      g.accCodeNeeded = false;
      const std::string why = e["reason"].str("");
      g.accErr = why == "expired" ? L"A belépésed lejárt vagy visszavonták. Lépj be újra."
                 : why == "signed-out" ? L"A fiókodból mindenhol kijelentkeztél."
                                       : L"";
      A().set("accErr", 0);
    }
  } else if (type == "computers") {
    if (g.account.isObject()) g.account.set("computers", e["list"]);
  } else if (type == "account-error") {
    g.accBusy = false;
    const std::string code = e["code"].str("");
    if (code == "account-code" && !e["wrong"].b(false)) {
      g.accCodeNeeded = true;
      g.accErr.clear();
      relayout();
      updateChildren();
      SetFocus(g.accCode);
      return;
    }
    setError(g.accErr, accountErrorText(code, e["wrong"].b(false)), "accErr");
  }
  relayout();
  updateChildren();
  animate();
}

void startSharing(const std::string& resumeCode = "", const std::string& resumeToken = "") {
  std::wstring pw = getText(g.pass);
  if (pw.empty() && resumeCode.empty()) {
    setError(g.shareErr, L"Add meg a megosztási jelszót.", "shareErr");
    SetFocus(g.pass);
    return;
  }
  if (g.monitor < 0 || g.monitor >= int(g.monitors.size())) {
    setError(g.shareErr, L"Nem találok képernyőt.", "shareErr");
    return;
  }
  saveDword(L"Quality4", DWORD(g.quality));
  saveDword(L"Lossless", g.lossless);
  saveDword(L"Monitor", DWORD(g.monitor));
  saveDword(L"Audio", g.audio);
  saveDword(L"Remember", g.remember);
  savePassword(g.remember ? pw : L"");
  saveDword(L"Permanent", g.permanent);
  std::wstring access = getText(g.access);
  saveSecret(L"RoomAccess", access);
  // the permanent room this computer made: taken back (unticked: once more, and it becomes a normal room)
  std::string permanentRoom = narrow(loadString(permanentRoomKey()).c_str());
  std::string resumeAt = resumeCode, resumeWith = resumeToken;
  size_t semi = permanentRoom.find(';');
  if (resumeAt.empty() && semi != std::string::npos) {
    resumeAt = permanentRoom.substr(0, semi);
    resumeWith = permanentRoom.substr(semi + 1);
  }
  if (!g.permanent) saveString(permanentRoomKey(), L"");
  g.shareErr.clear();
  endSession();
  int session = ++g.session;
  EngineConfig cfg;
  cfg.server = g.server;
  cfg.webSocket = openAppWebSocket;
  // signed in: the room is the account's – this computer's, listed in Saját gépek with it
  cfg.accountToken = narrow(loadSecret(L"AccountToken").c_str());
  if (!cfg.accountToken.empty()) {
    DeviceIdentity d = deviceIdentity();
    cfg.computerId = base64Encode(d.key.pub.data(), 32);
    cfg.computerName = d.name;
    cfg.computerOs = "windows";
  }
  const Quality& q = currentQuality();
  cfg.hevcDecode = VideoPlayer::hevcSupported();
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  cfg.losslessVideo = q.lossless; cfg.hardware = false; cfg.encoderName = q.lossless ? "SLP1 RGB lossless" : "H.265 HEVC";
  EngineCallbacks cb = callbacks(session);
  // remote desktop / gaming: this computer's device key, the devices paired with it, their input pressed here
  const Kind& kind = kKinds[size_t(g.kind)];
  g.showHid = false;
  refreshLocalHid();
  cfg.sessionType = kind.type;
  saveDword(L"Kind", DWORD(g.kind));
  if (controlSession(kind.type)) {
    cfg.device = deviceIdentity();
    cfg.pairedDevice = [](const std::string& pub) { return pairedName(kPairedKey, pub); };
    g.injector.reset(new Injector(g.monitors[size_t(g.monitor)].rect));
    Injector* injector = g.injector.get();
    cb.input = [injector](const input::Event& e) { injector->apply(e); };
    cb.inputPads = [injector] { return injector->prepare(); }; // (the virtual devices, where installed)
  }
  // the pipeline exists before the engine can call it
  auto host = std::make_shared<HostPipeline*>(nullptr);
  cb.streaming = [host](bool on) { if (*host) (*host)->setStreaming(on); };
  cb.keyframe = [host] { if (*host) (*host)->keyframe(); };
  cb.bitrate = [host](double bps) { if (*host) (*host)->setBitrate(bps); };
  g.engine.reset(new Engine(cfg, cb));
  g.host.reset(new HostPipeline(*g.engine));
  *host = g.host.get();
  HostPipeline::Options o;
  o.monitor = g.monitors[size_t(g.monitor)].rect;
  o.maxWidth = q.w;
  o.maxHeight = q.h;
  o.fps = q.fps;
  o.audio = g.audio;
  o.lossless = q.lossless;
  g.host->start(o);
  g.live = true;
  g.viewers = Json::array();
  g.roomCode.clear();
  g.roomLink.clear();
  g.statusText = L"Kapcsolódás a szerverhez…";
  g.statusKind.clear();
  g.info.clear();
  setTitle(L"Megosztás");
  resetChat();
  show(Screen::Hosting);
  g.engine->setName(narrow(loadString(L"ChatName").c_str()));
  g.engine->setRoomOptions(g.permanent, narrow(access.c_str()));
  g.engine->host(narrow(pw.c_str()), resumeAt, resumeWith);
}

/** The room in what was typed or pasted: its code – and from a link its own key ("abc123.<26 letters>"),
 *  which stays with it (the engine sends only the code to the server; the key proves the sharer). */
std::string parseCode(std::wstring s) {
  size_t hash = s.find(L'#');
  if (hash != std::wstring::npos) s = s.substr(hash + 1);
  std::string code, key, invite;
  // a temporary invitation's token after "~" (as it is: its letters' case counts)
  size_t tilde = s.find(L'~');
  if (tilde != std::wstring::npos) {
    for (wchar_t c : s.substr(tilde + 1))
      if ((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_') invite += char(c);
    s = s.substr(0, tilde);
    if (invite.size() != 22) invite.clear();
  }
  bool inKey = false;
  for (wchar_t c : s) {
    if (c == L'.' && !inKey) {
      inKey = true;
      continue;
    }
    wchar_t l = c >= L'A' && c <= L'Z' ? wchar_t(c - L'A' + L'a') : c;
    if (!inKey && ((l >= L'a' && l <= L'z') || (l >= L'0' && l <= L'9'))) code += char(l);
    else if (inKey && ((l >= L'a' && l <= L'z') || (l >= L'2' && l <= L'7'))) key += char(l);
  }
  return (key.size() == 26 ? code + "." + key : code) + (invite.empty() ? "" : "~" + invite);
}

/** The code alone, as shown (without the key). */
std::string codeOnly(const std::string& room) { return room.substr(0, std::min(room.find('.'), room.find('~'))); }

void startWatching(const std::string& code) {
  if (code.size() < 4) {
    setError(g.joinErr, L"Érvénytelen szobakód – írd be a 6 jelű kódot, vagy illeszd be a teljes linket.", "joinErr");
    SetFocus(g.code);
    g.shakeAt = nowMs();
    return;
  }
  g.joinErr.clear();
  endSession();
  int session = ++g.session;
  EngineConfig cfg;
  cfg.server = g.server;
  cfg.webSocket = openAppWebSocket;
  cfg.accountToken = narrow(loadSecret(L"AccountToken").c_str()); // (an account's control room lets in its own devices)
  cfg.hevcDecode = VideoPlayer::hevcSupported();
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  g.player.reset(new VideoPlayer(g.video));
  g.audioOut.reset(new AudioPlayer());
  g.audioOut->setVolume(g.muted ? 0.0f : g.volume);
  g.audioOut->setSpatial(g.spatial);
  // the room decides whether it is a control room; there only our paired computers (and pairing with the link)
  cfg.followRoomKind = true;
  cfg.device = deviceIdentity();
  cfg.pairedDevice = [](const std::string& pub) { return pairedName(kComputersKey, pub); };
  EngineCallbacks cb = callbacks(session);
  VideoPlayer* player = g.player.get();
  AudioPlayer* audio = g.audioOut.get();
  cb.media = [player, audio](const MediaMeta& m, const uint8_t* d, size_t n) {
    if (m.stream == 0) player->push(d, n, m.key, m.capture);
    else audio->push(m.sub, d, n, m.ts);
  };
  g.engine.reset(new Engine(cfg, cb));
  Engine* engine = g.engine.get();
  player->clockOffset = [engine] { return engine->clockOffset(); };
  player->needKeyframe = [engine] { engine->requestKeyframe(); };
  g.picture = false;
  g.overlayText = L"Csatlakozás a szobához…";
  g.roomCode = toW(codeOnly(code));
  g.watchRoom = code;
  g.viewInfo.clear();
  setTitle(L"Szoba " + g.roomCode);
  resetChat();
  show(Screen::Viewing);
  engine->setName(narrow(loadString(L"ChatName").c_str()));
  std::wstring access = getText(g.joinAccess);
  if (!access.empty()) engine->setAccess(narrow(access.c_str()));
  engine->join(code);
}

void toggleFullscreen();

void stopToHome(const std::wstring& message = L"") {
  if (g.fullscreen) toggleFullscreen();
  forgetSaved();
  endSession();
  setTitle(L"");
  show(Screen::Home);
  if (!message.empty()) setError(g.joinErr, message, "joinErr");
}

/** Back into a kept room: sharing it again (with its token – the same code and link), or watching it. */
void restoreInto(const SavedRoom& r) {
  g.restoring = true;
  g.savedCode = r.code; // (gone, it is forgotten)
  g.savedHost = r.host;
  g.savedToken = r.token;
  if (r.host) startSharing(r.code, r.token);
  else startWatching(r.code);
}

/** The rooms this app was in when it went away – a crash, an update, the computer restarting, the
 *  sharer's window closed (each kept 10 minutes by the server): back into them, the sharing in this
 *  window, each room watched in a window of its own. Not the ones another window is in. */
void restoreRooms() {
  long long now = std::time(nullptr);
  std::vector<SavedRoom> todo;
  for (const SavedRoom& r : savedRooms()) {
    if (now - r.at > kRoomKeepS || r.code.size() < 4) {
      forgetRoom(r.code);
      continue;
    }
    if (!ourProcess(r.pid)) todo.push_back(r);
  }
  std::stable_sort(todo.begin(), todo.end(), [](const SavedRoom& a, const SavedRoom& b) { return a.host > b.host; });
  bool here = false, shared = false;
  for (const SavedRoom& r : todo) {
    if (r.host && shared) { // (one sharing at a time)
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
  if (g.viewPads > 0) { // its game controllers too, where that computer has virtual ones
    Engine* engine = g.engine.get(); // (stopCapture comes before the engine goes: endSession)
    g.pads = std::make_unique<PadReader>([engine](const input::Event& e) { if (engine) engine->sendInput(&e, 1); });
    if (!g.pads->start()) g.pads.reset();
  }
  g.padsStay = g.viewPads == 0 && PadReader::any();
  relayout();
}

void stopCapture() {
  if (!g.capturing) return;
  g.capturing = false;
  if (g.pads) g.pads->stop(); // (before the release below: nothing from them after it)
  g.pads.reset();
  RAWINPUTDEVICE rid[2] = {{0x01, 0x02, RIDEV_REMOVE, nullptr}, {0x01, 0x06, RIDEV_REMOVE, nullptr}};
  RegisterRawInputDevices(rid, 2, sizeof(RAWINPUTDEVICE));
  // Desktop-control mode never hides or clips the pointer. Do not change
  // the global ShowCursor counter unless gaming mode changed it.
  if (g.viewKind == "gaming") {
    ClipCursor(nullptr);
    while (ShowCursor(TRUE) < 0) {}
  }
  input::Event none; // nothing held any more: the computer lets go of every key and button
  none.type = input::kState;
  sendRemote(none);
  relayout();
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
    if (g.ctrlHeld && g.altHeld) return stopCapture(); // (both: back to this computer)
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
    // the pointer's place on the picture
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(g.video, &pt);
    RECT pr = pictureRect();
    inside = pt.x >= pr.left && pt.x < pr.right && pt.y >= pr.top && pt.y < pr.bottom;
    if (inside && (m.lLastX || m.lLastY || (m.usFlags & MOUSE_MOVE_ABSOLUTE))) {
      e.type = input::kMoveAbs;
      e.a = int(std::lround(double(pt.x - pr.left) * 65535 / std::max<LONG>(1, pr.right - pr.left - 1)));
      e.b = int(std::lround(double(pt.y - pr.top) * 65535 / std::max<LONG>(1, pr.bottom - pr.top - 1)));
      e.a = std::clamp(e.a, 0, 65535);
      e.b = std::clamp(e.b, 0, 65535);
      sendRemote(e);
    }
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

void onEngineEvent(const Json& e) {
  const std::string& type = e["type"].str();
  if (type == "status") {
    g.statusText = toW(e["text"].str());
    g.statusKind = e["kind"].str();
  } else if (type == "hosted") {
    g.roomCode = toW(e["code"].str());
    g.roomLink = e["link"].str();
    setTitle((gamingHost() ? std::wstring(kKinds[size_t(g.kind)].name) : std::wstring(L"Megosztás")) + L" · " + g.roomCode);
    rememberRoom(e["code"].str(), true, e["token"].str());
    if (e["permanent"].b()) saveString(permanentRoomKey(), toW(e["code"].str() + ";" + e["token"].str()));
    g.restoring = false;
    if (e["changed"].b()) ask(L"Új link készült", L"A korábbi szoba lejárt, ezért új kód és link készült – küldd el újra a nézőknek.", L"Rendben", L"", false, nullptr);
  } else if (type == "host-error") {
    std::string c = e["code"].str();
    std::wstring text = c == "auth" ? L"Hibás megosztási jelszó." : c == "rate" ? L"Túl sok próbálkozás, várj egy kicsit." : c == "full" ? L"A szerver megtelt, próbáld később."
                                                                                                                                        : L"Nem érem el a szervert (" + toW(c) + L").";
    if (g.restoring && c == "auth") text = L"A korábbi szoba közben bezárult – indítsd újra a megosztást.";
    if (c == "storage") text = L"A szerver nem tudta menteni a szoba beállításait. A korábbi beállítások maradtak érvényben. Ellenőrizd a szerver adattárát.";
    else forgetSaved();
    endSession();
    setTitle(L"");
    show(Screen::Home);
    setError(g.shareErr, text, "shareErr");
    if (c == "auth" && !g.restoring) g.shakeAt = nowMs() + 260;
  } else if (type == "invite") {
    // a new temporary invitation: its link (shown only now – the server keeps only its hash) to the clipboard
    copyText(e["link"].str());
    g.inviteCopiedAt = nowMs();
    animate();
    if (e["code"].isString()) // its numeric access code: shown once, here (the guest types it after the link)
      ask(L"Kész a meghívó", L"A link a vágólapon. A vendég belépőkódja:\n\n" + toW(e["code"].str()) +
          L"\n\nKüldd el külön a linktől. Most látod utoljára; öt hibás kód után a meghívó megszűnik.", L"Rendben", L"", false, nullptr);
  } else if (type == "invites") {
    bool changed = e["list"].items().size() != g.invites.items().size();
    g.invites = e["list"];
    g.inviteOnly = e["only"].b(false);
    if (changed) relayout();
    else invalidate();
  } else if (type == "invite-error") {
    const std::string c = e["code"].str();
    ask(L"Nem készült meghívó", c == "invite-limit" ? L"Egy szobához legfeljebb 20 meghívó lehet. Vonj vissza egyet."
                                : c == "kind"       ? L"Távoli vezérlés és játék módban nincs meghívó: oda csak párosított eszközök léphetnek be."
                                                    : L"A meghívó beállításai érvénytelenek.", L"Rendben", L"", false, nullptr);
  } else if (type == "viewers") {
    for (const Json& v : e["list"].items()) {
      std::string id = "v" + v["id"].str("");
      if (A().get(id, -1) < 0) A().set(id, 0); // a new viewer fades in
    }
    std::vector<Json> list = e["list"].items();
    std::sort(list.begin(), list.end(), [](const Json& a, const Json& b) { return a["n"].num() < b["n"].num(); });
    bool changed = list.size() != g.viewers.size();
    g.viewers = Json(list);
    if (changed) relayout();
  } else if (type == "closed" && g.screen == Screen::Hosting) {
    stopToHome(L"A szobát egy másik ablak vette át.");
  } else if (type == "view-state" && g.screen == Screen::Viewing) {
    g.picture = e["picture"].b();
    if (!g.picture) g.overlayText = toW(e["text"].str());
  } else if (type == "chat-history") {
    g.chat.clear();
    for (const Json& m : e["list"].items()) g.chat.push_back(chatLine(m));
    g.chatBackTarget = 0;
    if (!e["supported"].b(true)) setChatNote(L"A szerver még nem tud chatet – frissíteni kell (sudo bash deploy/install.sh).", true);
  } else if (type == "chat") {
    ChatLine m = chatLine(e);
    g.chat.push_back(m);
    if (g.chat.size() > 200) g.chat.erase(g.chat.begin());
    if (g.chatBackTarget < 40) g.chatBackTarget = 0; // (one reading back stays where they are)
    if (m.mine) {
      g.chatPending.clear();
    } else {
      if (g.screen == Screen::Viewing && !g.chatOpen) {
        g.unread++;
        showPop(m);
      }
      if (GetForegroundWindow() != g.wnd) { // the taskbar button blinks until the window is looked at
        FLASHWINFO f{sizeof f, g.wnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
        FlashWindowEx(&f);
      }
    }
  } else if (type == "chat-limit") {
    setChatNote(L"Lassabban – túl sok üzenet egyszerre. Pár másodperc múlva mehet.");
  } else if (type == "chat-offline") {
    if (!g.chatPending.empty() && GetWindowTextLengthW(g.chatEdit) == 0) SetWindowTextW(g.chatEdit, g.chatPending.c_str());
    g.chatPending.clear();
    setChatNote(L"Nincs kapcsolat a szobával – az üzenet nem ment el.");
  } else if (type == "name") {
    static std::wstring cue; // (the edit control keeps a pointer to it)
    cue = toW(e["name"].str());
    SendMessageW(g.nameEdit, EM_SETCUEBANNER, TRUE, LPARAM(cue.c_str()));
  } else if (type == "view-stats") {
    g.viewStats = e;
  } else if (type == "pair-request" && g.screen == Screen::Hosting) {
    // a device asks to be paired (it has the room's link): the owner decides, comparing the code on both
    const std::string id = e["id"].str();
    ask(L"Párosítod ezt az eszközt?",
        L"„" + toW(e["name"].str("eszköz")) + L"” szeretné távolról irányítani ezt a gépet. Csak akkor engedd, ha a te eszközöd, és ugyanezt a kódot mutatja: " +
            toW(e["code"].str()) + L". Párosítva később kód nélkül is csatlakozhat, és irányíthatja a gépet.",
        L"Párosítás", L"Elutasítás", false, [id] { if (g.engine) g.engine->approvePairing(id, true); });
    g.modal.cancelAction = [id] { if (g.engine) g.engine->approvePairing(id, false); };
    g.modal.pairId = id;
    if (GetForegroundWindow() != g.wnd) {
      FLASHWINFO f{sizeof f, g.wnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
      FlashWindowEx(&f);
    }
  } else if (type == "pair-closed" && g.screen == Screen::Hosting) {
    // that request cannot be answered any more: a note takes its question's place (also if the yes came too late)
    const bool expired = e["why"].str() == "expired";
    if (expired) g.pairingUntil = 0;
    if (!g.modal.open || g.modal.pairId == e["id"].str())
      ask(L"Nem jött létre a párosítás",
          expired ? L"Letelt a két perc. Nyisd meg újra a párosítást, és kérd újra a másik eszközön."
                  : L"Ez a kérés már nem érvényes. Kérd újra a párosítást a másik eszközön.",
          L"Rendben", L"", false, nullptr);
  } else if (type == "paired") {
    if (g.screen == Screen::Hosting) {
      keepPaired(kPairedKey, e["pub"].str(), e["name"].str());
      g.pairingUntil = 0;
    } else {
      keepPaired(kComputersKey, e["pub"].str(), e["name"].str());
      g.overlayText = L"Párosítva ezzel: " + toW(e["name"].str()) + L" (kód: " + toW(e["code"].str()) + L"). Csatlakozás…";
    }
  } else if (type == "pair-error" && g.screen == Screen::Viewing) {
    const std::string why = e["why"].str();
    g.overlayText = why == "insecure"    ? L"A párosításhoz a szoba teljes linkje kell (a kód önmagában nem elég)."
                  : why == "unsupported" ? L"Ez a szoba nem távoli asztal – itt nincs párosítás."
                                         : L"A gép tulajdonosa nem engedélyezte a párosítást.";
  } else if (type == "control") {
    if (g.screen == Screen::Hosting) {
      g.controlId = e["on"].b() ? e["id"].str() : "";
      syncMousePriority();
      g.controlBy.clear();
      for (const Json& v : g.viewers.items())
        if (v["id"].str() == g.controlId) g.controlBy = toW(v["name"].str("Egy eszköz"));
      if (!g.controlId.empty() && g.controlBy.empty()) g.controlBy = L"Egy eszköz";
    } else {
      g.viewControl = e["state"].str("off");
      if (g.viewControl == "granted") g.viewPads = int(e["pads"].num(0));
      if (g.viewControl != "granted") stopCapture();
      // why control was refused or ended, said on the picture
      const std::string why = e["why"].str("");
      g.controlNote = why == "unsupported"          ? "Ezt a gépet nem lehet távolról vezérelni, csak nézni (régebbi Screen Share fut rajta)"
                    : why == "permission"           ? "A Mac tulajdonosa még nem adott Kisegítő hozzáférést a Screen Share-nek (Rendszerbeállítások > Adatvédelem és biztonság), addig nem lehet vezérelni"
                    : why == "locked"               ? "A gép képernyője zárolva: amíg fel nem oldják, senki nem vezérelheti"
                    : why == "timeout"              ? "Az irányítási kérés lejárt. Próbáld újra."
                    : why == "busy"                 ? "Erről az eszközről már van függőben lévő irányítási kérés."
                    : g.viewControl == "denied"     ? "A gép tulajdonosa most nem engedte a vezérlést"
                    : g.viewControl == "granted"    ? ""
                                                    : g.controlNote;
    }
    relayout();
  } else if (type == "joined") {
    g.viewKind = e["kind"].str("screen");
    relayout();
    rememberRoom(e["code"].str(), false, "");
    g.restoring = false;
  } else if (type == "join-error" && e["code"].str() == "access") {
    // the room has an entry password: back to the Nézés tab, the room in its field, the password asked
    // (a wrong one stays, selected: what is typed now takes its place)
    std::wstring room = toW(g.watchRoom);
    bool wrong = !getText(g.joinAccess).empty();
    stopToHome(wrong ? L"Hibás jelszó – próbáld újra." : L"Ebbe a szobába jelszóval lehet belépni – írd be a jelszót.");
    setTab(1);
    if (parseCode(getText(g.code)) != g.watchRoom) SetWindowTextW(g.code, room.c_str()); // (the link typed stays as it was)
    SetFocus(g.joinAccess);
    SendMessageW(g.joinAccess, EM_SETSEL, 0, -1);
    if (wrong) g.shakeAt = nowMs() + 260; // (once the screens have crossed over)
  } else if (type == "join-error" && e["code"].str() == "invite") {
    // an invitation that is not good (any more): not tried again
    forgetSaved();
    stopToHome(L"Ez a meghívó lejárt, elfogyott vagy visszavonták – kérj újat a megosztótól.");
    setTab(1);
  } else if (type == "join-error" && g.restoring && e["code"].str() == "notfound") {
    std::wstring code = toW(codeOnly(g.savedCode));
    stopToHome(L"A szoba (" + code + L"), amit néztél, közben bezárult.");
    setTab(1); // (the note is on the Nézés tab)
  } else if (type == "closed" && g.screen == Screen::Viewing) {
    g.picture = false;
    forgetSaved(); // (the sharer ended it – or put us out: the overlay says which)
  }
  animate();
}

void tick() {
  if (!g.savedCode.empty() && nowMs() - g.savedAt > 20000) rememberRoom(g.savedCode, g.savedHost, g.savedToken);
  if (!g.chatNote.empty() && g.chatNoteAt > 0 && nowMs() - g.chatNoteAt > 6000) {
    g.chatNote.clear();
    relayout();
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
    if (!i.audioError.empty()) s += " · " + i.audioError;
    s += i.audioLayout.empty() ? " · hang nélkül" : " · hang: " + i.audioLayout;
    g.info = toW(s);
    invalidate();
  } else if (g.screen == Screen::Viewing && g.player) {
    VideoPlayer::Stats st = g.player->stats();
    if (g.engine && st.latencyMs >= 0) g.engine->reportLatency(st.latencyMs, st.fps);
    const Json& v = g.viewStats;
    std::string s;
    if (g.picture && st.width) {
      char b[200];
      std::snprintf(b, sizeof b, "%d×%d · %.0f FPS", st.width, st.height, st.fps);
      s = b;
      if (st.latencyMs >= 0) s += " · késés " + std::to_string(int(std::lround(st.latencyMs))) + " ms";
      if (v["path"].isString()) s += " · " + narrow(pathName(v["path"].str()).c_str());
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
    if (g.capturing) s = std::string("Irányítod a gépet · vissza: Ctrl+Alt · ") +
                         (g.pads && g.pads->connected() ? "kontroller is · " : g.padsStay ? "kontroller nem megy át (a gépen nincs virtuális kontroller) · " : "") + s;
    else if (g.viewControl == "granted") s = "Irányítás: kattints a képre · " + s;
    else if (!g.controlNote.empty()) s = g.controlNote + " · " + s;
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
}

void setMuted(bool muted) {
  g.muted = muted;
  if (g.audioOut) g.audioOut->setVolume(muted ? 0.0f : g.volume);
  animate();
}

/** Spatial sound for headphones: the shared sound's channels as speakers around the head (kept). */
void setSpatial(bool on) {
  g.spatial = on;
  saveDword(L"Spatial", on);
  if (g.audioOut) g.audioOut->setSpatial(on);
  animate();
}

void setVolumeAt(float x) {
  RECT rc;
  GetClientRect(g.wnd, &rc);
  Rect bar = barLayout(dip(rc.right)).volume;
  g.volume = std::clamp((x - bar.x) / bar.w, 0.0f, 1.0f);
  saveDword(L"Volume", DWORD(std::lround(g.volume * 100)));
  setMuted(false);
}

/* ------------------------------------------------ updates */

void checkUpdatesLater() {
  HWND wnd = g.wnd;
  std::thread([wnd] {
    Sleep(5000);
    for (;;) {
      UpdateInfo u;
      if (checkForUpdate(SS_VERSION, u)) {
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
    bool found = checkForUpdate(SS_VERSION, u);
    PostMessageW(wnd, WM_UPDATE, 1, LPARAM(found ? new UpdateInfo(u) : nullptr));
  }).detach();
  animate();
}

void installUpdate(bool othersAsked = false) {
  if (g.updating || g.update.version.empty()) return;
  if (!othersAsked && !otherWindows().empty()) { // the new version replaces the program: the other windows close
    ask(L"Frissítés", L"A frissítéshez a többi Screen Share ablak is bezárul – a bennük futó nézés vagy megosztás véget ér.", L"Frissítés", L"Mégse", false, [] {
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
  animate();
}

/* ------------------------------------------------ the title bar, the About window */

/** The title bar in the app's colours (Windows 10 2004+ dark mode; Windows 11 caption colour, round corners). */
void styleTitleBar(HWND wnd) {
  typedef HRESULT(WINAPI * SetAttr)(HWND, DWORD, LPCVOID, DWORD);
  static SetAttr set = [] {
    SetAttr f = nullptr;
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
      FARPROC p = GetProcAddress(dwm, "DwmSetWindowAttribute");
      std::memcpy(&f, &p, sizeof f);
    }
    return f;
  }();
  if (!set) return;
  BOOL dark = TRUE;
  set(wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
  COLORREF caption = kBgGdi, text = kTextGdi;
  set(wnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
  set(wnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof text);
  DWORD round = 2; // DWMWCP_ROUND
  set(wnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
}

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
  g.about = CreateWindowExW(WS_EX_DLGMODALFRAME, L"SSAbout", L"A Screen Share névjegye", style, x, std::max<int>(int(owner.top), y), w, h, g.wnd, nullptr, g.inst, nullptr);
  if (!g.about) return;
  styleTitleBar(g.about);
  ShowWindow(g.about, SW_SHOW);
}

void paintAbout() {
  Canvas& c = g.aboutCanvas;
  if (!c.begin(g.about, float(GetDpiForWindow(g.about)))) return;
  // the widgets draw into this window: its canvas, its animations, its buttons, its hover
  int hover = g.hover, pressed = g.pressed;
  g.hover = g.aboutHover;
  g.pressed = g.aboutPressed;
  g.paintingAbout = true;
  g.aboutAnim.frame(nowMs());
  g.aboutHits.clear();
  drawAboutWindow(c.width(), c.height());
  c.end();
  g.paintingAbout = false;
  g.hover = hover;
  g.pressed = pressed;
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
        else if (id == B_SITE) ShellExecuteW(h, L"open", kSite, nullptr, nullptr, SW_SHOWNORMAL);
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

void copyLink() {
  if (g.roomLink.empty() || !OpenClipboard(g.wnd)) return;
  std::wstring t = toW(g.roomLink);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
  std::memcpy(GlobalLock(mem), t.c_str(), (t.size() + 1) * sizeof(wchar_t));
  GlobalUnlock(mem);
  EmptyClipboard();
  SetClipboardData(CF_UNICODETEXT, mem);
  CloseClipboard();
  g.copiedAt = nowMs();
  animate();
}

/** Bekapcsolás: the service (set up once, as an administrator: UAC asks), then on for this user. */
void agentTurnOn() {
  auto on = [] {
    saveDword(L"AgentEnabled", 1);
    svc::kick();
    g.agentCheckedAt = 0;
    relayout();
  };
  if (svc::query() == svc::State::Running) return on();
  ask(L"Bekapcsolod az állandó elérést?",
      L"A gép a Windows-szal együtt elérhető lesz a Saját gépeid között, az app megnyitása nélkül is. Ehhez egy háttérszolgáltatás kell (Screeen – állandó elérés), "
      L"amit a Windows rendszergazdai engedéllyel telepít. Bármikor kikapcsolhatod itt vagy a tálcaikonon.",
      L"Telepítés", L"Mégse", false, [] {
        g.agentBusy = true;
        relayout();
        HWND wnd = g.wnd;
        std::thread([wnd] { PostMessageW(wnd, WM_AGENT_SETUP, WPARAM(svc::elevated(L"--install-service")), 1); }).detach();
      });
}

void agentTurnOff() {
  saveDword(L"AgentEnabled", 0);
  if (HWND a = FindWindowW(L"ScreeenAgent", nullptr)) PostMessageW(a, WM_CLOSE, 0, 0);
  g.agentCheckedAt = 0;
  relayout();
  if (svc::query() == svc::State::NotInstalled) return;
  ask(L"Kikapcsolva", L"Ez a gép most már csak akkor érhető el, amikor megosztasz. A háttérszolgáltatást is eltávolítsam? (Ehhez a Windows rendszergazdai engedélyt kér.)",
      L"Eltávolítás", L"Maradjon", false, [] {
        g.agentBusy = true;
        relayout();
        HWND wnd = g.wnd;
        std::thread([wnd] { PostMessageW(wnd, WM_AGENT_SETUP, WPARAM(svc::elevated(L"--uninstall-service")), 0); }).detach();
      });
}

void onClick(int id) {
  switch (id) {
    case B_TAB0: setTab(0); break;
    case B_NEW: newWindow(); break;
    case B_CHAT: setChatOpen(!g.chatOpen); break;
    case B_CHAT_CLOSE: setChatOpen(false); break;
    case B_CHAT_SEND: sendChat(); break;
    case B_TAB1: setTab(1); break;
    case B_TAB2: setTab(2); break;
    case B_ACC_LOGIN: accountSignIn(); break;
    case B_AGENT: g.agentOn ? agentTurnOff() : agentTurnOn(); break;
    case B_AGENT_UNATTENDED:
      g.agentUnattended = !g.agentUnattended;
      saveDword(L"AgentUnattended", g.agentUnattended);
      if (HWND a = FindWindowW(L"ScreeenAgent", nullptr)) PostMessageW(a, WM_AGENT_RELOAD, 0, 0); // (it starts again with it)
      break;
    case B_ACC_LOGOUT:
      ask(L"Kijelentkezel a fiókból?", L"Ez a gép lekerül a fiókod elérhető gépei közül, amíg újra be nem lépsz.", L"Kijelentkezés", L"Mégse", false,
          [] { if (g.accountEngine) g.accountEngine->account(Json::object().set("t", "account-logout")); });
      break;
    case B_SHARE: startSharing(); break;
    case B_LOCAL_HID:
      g.showHid = !g.showHid;
      if (g.showHid) refreshLocalHid();
      else if (g.screen == Screen::Home) stopLocalMouse();
      relayout();
      break;
    case B_MOUSE_TEST:
      if (g.screen != Screen::Home || !g.showHid) break;
      if (g.mouse.mode == MouseMode::Probe) stopLocalMouse();
      else {
        SetFocus(g.wnd);
        refreshLocalHid();
        startLocalMouse(MouseMode::Probe);
      }
      relayout();
      break;
    case B_MOUSE_PRIORITY:
      if (g.screen != Screen::Hosting || !g.controlId.empty() ||
          kKinds[size_t(g.kind)].type != SessionType::EsportGaming) break;
      g.mousePriority = !g.mousePriority;
      syncMousePriority();
      relayout();
      break;
    case B_JOIN: startWatching(parseCode(getText(g.code))); break;
    case B_REMEMBER: g.remember = !g.remember; break;
    case B_AUDIO: g.audio = !g.audio; break;
    case B_LOSSLESS: g.lossless = !g.lossless; saveDword(L"Lossless", g.lossless); break;
    case B_PERMANENT: g.permanent = !g.permanent; break;
    case B_ABOUT: showAbout(); break;
    case B_COPY: copyLink(); break;
    case B_INVITE: openInviteMenu(); break;
    case B_PAUSE:
      g.live = !g.live;
      if (g.engine) g.engine->setLive(g.live);
      break;
    case B_STOP:
      ask(L"Befejezed a megosztást?", L"A nézőknél megáll a kép, és a szoba bezárul.", L"Befejezés", L"Mégse", true, [] { stopToHome(); });
      break;
    case B_PAIR:
      if (g.engine) {
        g.engine->allowPairing(120);
        g.pairingUntil = nowMs() + 120000;
      }
      break;
    case B_TAKE_CONTROL:
      if (g.engine && !g.controlId.empty()) g.engine->allowControl(g.controlId, false);
      break;
    case B_PAIR_VIEW:
      if (g.engine) g.engine->requestPairing();
      break;
    case B_CONTROL:
      if (!g.engine) break;
      if (g.viewControl == "granted" || g.viewControl == "asked") {
        stopCapture();
        g.engine->requestControl(false);
      } else {
        g.engine->requestControl(true);
      }
      break;
    case B_MODAL_OK: closeModal(true); break;
    case B_MODAL_CANCEL: closeModal(false); break;
    case B_FULL: toggleFullscreen(); break;
    case B_LEAVE: stopToHome(); break;
    case B_MUTE: setMuted(!g.muted); break;
    case B_SPATIAL: setSpatial(!g.spatial); break;
    case B_UPDATE: installUpdate(); break;
    case B_CHECK: checkUpdatesNow(); break;
    case B_SITE: ShellExecuteW(g.wnd, L"open", kSite, nullptr, nullptr, SW_SHOWNORMAL); break;
    default:
      if (id >= B_COMPUTER0 && id < B_COMPUTER0 + kMaxComputers && g.account.isObject()) {
        const Json& list = g.account["computers"];
        const size_t i = size_t(id - B_COMPUTER0);
        if (list.isArray() && i < list.items().size() && list.items()[i]["room"].isString()) startWatching(list.items()[i]["room"].str());
      }
      break;
  }
  animate();
}

int hitAt(float x, float y) {
  for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it)
    if (it->r.contains(x, y)) return it->id;
  return ID_NONE;
}

/* ------------------------------------------------ window procedures */

LRESULT CALLBACK videoProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_LBUTTONDBLCLK: toggleFullscreen(); return 0;
    case WM_LBUTTONDOWN:
      SetFocus(g.wnd);
      if (g.viewControl == "granted") startCapture();
      return 0;
    case WM_ERASEBKGND: return 1; // the swap chain draws
    default: return DefWindowProcW(h, msg, wp, lp);
  }
}

/** The text boxes: Enter starts what the box is for; the focus ring follows them. */
LRESULT CALLBACK editProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
  if (msg == WM_KEYDOWN && wp == VK_RETURN) {
    if (int(id) == ID_PASSWORD || int(id) == ID_ACCESS) startSharing();
    else if (int(id) == ID_CODE || int(id) == ID_JOIN_ACCESS) startWatching(parseCode(getText(g.code)));
    else if (int(id) == ID_CHAT) sendChat();
    else if (int(id) == ID_NAME) SetFocus(g.chatEdit); // (keeps the name: it loses the focus)
    else if (int(id) == ID_MODAL_EDIT) closeModal(true);
    else if (int(id) == ID_ACC_USER) SetFocus(g.accPass);
    else if (int(id) == ID_ACC_PASS || int(id) == ID_ACC_CODE) accountSignIn();
    return 0;
  }
  if (msg == WM_KEYDOWN && wp == VK_ESCAPE && int(id) == ID_MODAL_EDIT) {
    closeModal(false);
    return 0;
  }
  if (msg == WM_KEYDOWN && wp == VK_ESCAPE && (int(id) == ID_CHAT || int(id) == ID_NAME)) {
    SetFocus(g.wnd); // back to the picture's keys (F, M, S, C)
    return 0;
  }
  if (msg == WM_CHAR && (wp == VK_RETURN || wp == 10 || wp == VK_ESCAPE)) return 0; // no beep
  if (msg == WM_KILLFOCUS && int(id) == ID_NAME) commitName();
  if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
    if (msg == WM_SETFOCUS) g.focus = int(id);
    else if (g.focus == int(id)) g.focus = ID_NONE;
    if (int(id) == ID_CODE && msg == WM_SETFOCUS && !g.joinErr.empty()) g.joinErr.clear();
    animate();
  }
  if (msg == WM_NCDESTROY) RemoveWindowSubclass(h, editProc, id);
  return DefSubclassProc(h, msg, wp, lp);
}

HWND makeEdit(int id, DWORD style, const std::wstring& text, const wchar_t* cue) {
  HWND h = CreateWindowExW(0, L"EDIT", text.c_str(), WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | style, 0, 0, 10, 10, g.wnd, reinterpret_cast<HMENU>(intptr_t(id)), g.inst,
                           nullptr);
  SendMessageW(h, WM_SETFONT, WPARAM(g.editFont), TRUE);
  SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
  if (cue) SendMessageW(h, EM_SETCUEBANNER, TRUE, LPARAM(cue));
  SetWindowSubclass(h, editProc, UINT_PTR(id), 0);
  return h;
}

void makeEditFont() {
  HFONT old = g.editFont;
  g.editFont = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                           L"Segoe UI");
  for (HWND h : {g.pass, g.code, g.access, g.joinAccess, g.chatEdit, g.nameEdit, g.modalEdit})
    if (h) SendMessageW(h, WM_SETFONT, WPARAM(g.editFont), TRUE);
  if (old) DeleteObject(old);
  g.placed.clear();
}

void createControls() {
  makeEditFont();
  g.fieldBrush = CreateSolidBrush(kFieldGdi);
  std::wstring pw = loadPassword();
  g.pass = makeEdit(ID_PASSWORD, ES_PASSWORD, pw, L"megosztási jelszó");
  // the Nézés tab keeps what was typed in it – after a restart too (the link holds the room's key and the
  // password is a password: both encrypted for this Windows user)
  g.code = makeEdit(ID_CODE, 0, loadSecret(L"WatchCode"), L"abc123 vagy link");
  g.access = makeEdit(ID_ACCESS, ES_PASSWORD, loadSecret(L"RoomAccess"), L"nem kötelező");
  g.joinAccess = makeEdit(ID_JOIN_ACCESS, ES_PASSWORD, loadSecret(L"WatchAccess"), L"ha a szobának van");
  g.chatEdit = makeEdit(ID_CHAT, 0, L"", L"Üzenet…");
  SendMessageW(g.chatEdit, EM_LIMITTEXT, 500, 0);
  g.nameEdit = makeEdit(ID_NAME, 0, loadString(L"ChatName"), L"a neved a chatben");
  SendMessageW(g.nameEdit, EM_LIMITTEXT, 24, 0);
  g.accUser = makeEdit(ID_ACC_USER, 0, loadString(L"AccountUser"), L"fiók neve");
  SendMessageW(g.accUser, EM_LIMITTEXT, 32, 0);
  g.accPass = makeEdit(ID_ACC_PASS, ES_PASSWORD, L"", L"jelszó");
  SendMessageW(g.accPass, EM_LIMITTEXT, 128, 0);
  g.accCode = makeEdit(ID_ACC_CODE, ES_NUMBER, L"", L"6 számjegy");
  SendMessageW(g.accCode, EM_LIMITTEXT, 6, 0);
  g.modalEdit = makeEdit(ID_MODAL_EDIT, ES_NUMBER, L"", nullptr);
  SendMessageW(g.modalEdit, EM_LIMITTEXT, 5, 0);
  g.chatOpen = loadDword(L"ChatOpen", 1) != 0;
  g.video = CreateWindowExW(0, L"SSVideo", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, g.wnd, nullptr, g.inst, nullptr);
  g.remember = loadDword(L"Remember", 1) != 0; // (on unless turned off, as on the Mac)
  g.audio = loadDword(L"Audio", 1) != 0;
  g.permanent = loadDword(L"Permanent", 0) != 0;
  g.spatial = loadDword(L"Spatial", 0) != 0;
  // Quality4 + Lossless: now. Before: Quality3 (its first entry was the lossless picture, the rest
  // these H.265 qualities) and Quality2 (all H.265; its first one, "Eredeti RGB", is "Eredeti" now)
  const DWORD none = 0xFFFFFFFF;
  DWORD q4 = loadDword(L"Quality4", none), q3 = loadDword(L"Quality3", none), q2 = loadDword(L"Quality2", none);
  DWORD old = q3 != none ? q3 : q2;
  g.lossless = loadDword(L"Lossless", q3 == 0 ? 1 : 0) != 0;
  g.kind = int(std::min<DWORD>(loadDword(L"Kind", 0), DWORD(std::size(kKinds) - 1)));
  refreshLocalHid();
  DWORD q = q4 != none ? q4 : old != none && old > 0 ? old - 1 : DWORD(kDefaultQuality);
  g.quality = int(std::min<DWORD>(q, DWORD(std::size(kQualities) - 1)));
  g.monitors = listMonitors();
  g.monitor = int(std::min<DWORD>(loadDword(L"Monitor", 0), DWORD(g.monitors.empty() ? 0 : g.monitors.size() - 1)));
  g.volume = float(std::min<DWORD>(loadDword(L"Volume", 100), 100)) / 100.0f;
  g.tab = int(std::min<DWORD>(loadDword(L"Tab", 0), 2));
}

/** The bubble over the picture: in quickly, six seconds, out over half a second; a click opens the chat. */
LRESULT CALLBACK popProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(h, &ps);
      paintPop();
      EndPaint(h, &ps);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER: {
      double t = nowMs() - g.popAt;
      float a = g.popAt == 0 ? 0 : t < 150 ? float(t / 150) : t < 6000 ? 1.0f : float(1 - (t - 6000) / 500);
      if (a <= 0) {
        KillTimer(h, 1);
        ShowWindow(h, SW_HIDE);
        return 0;
      }
      SetLayeredWindowAttributes(h, 0, BYTE(240 * a), LWA_ALPHA);
      return 0;
    }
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
      resumeAccount();
      if (HMENU sys = GetSystemMenu(h, FALSE)) {
        AppendMenuW(sys, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sys, MF_STRING, kSysNew, L"Új ablak\tCtrl+N");
        AppendMenuW(sys, MF_STRING, kSysAbout, L"A Screen Share névjegye");
      }
      SetTimer(h, TIMER_TICK, 1000, nullptr);
      if (!g.shots) checkUpdatesLater();
      return 0;
    case WM_DPICHANGED: {
      g.dpi = HIWORD(wp);
      makeEditFont();
      const RECT* r = reinterpret_cast<const RECT*>(lp);
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      relayout();
      return 0;
    }
    case WM_SIZE:
      g.placed.erase(-1);
      hidePop(); // (it was placed for the old size)
      invalidate();
      return 0;
    case WM_FIT:
      g.fitPosted = false;
      fitWindow();
      return 0;
    case WM_CLOSE_FOR_UPDATE:
      g.keepRooms = true; // (the new version goes back into the room)
      DestroyWindow(h);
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
      int id = hitAt(x, y);
      if (id != g.hover) {
        g.hover = id;
        g.hoverSince = nowMs();
        animate();
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      g.tracking = false;
      if (g.hover != ID_NONE) {
        g.hover = ID_NONE;
        animate();
      }
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT && HWND(wp) == h) {
        SetCursor(LoadCursorW(nullptr, g.hover != ID_NONE ? IDC_HAND : IDC_ARROW));
        return TRUE;
      }
      return DefWindowProcW(h, msg, wp, lp);
    case WM_LBUTTONDOWN: {
      float x = dip(GET_X_LPARAM(lp)), y = dip(GET_Y_LPARAM(lp));
      g.pressed = hitAt(x, y);
      if (g.pressed == B_MONITOR || g.pressed == B_QUALITY || g.pressed == B_KIND) { // a pop-up's menu opens on the press
        SetFocus(h);
        openMenu(g.pressed);
        return 0;
      }
      if (g.pressed == ID_NONE) SetFocus(h); // a click beside the text boxes takes the focus from them
      SetCapture(h);
      if (g.pressed == B_VOLUME) {
        g.draggingVolume = true;
        setVolumeAt(x);
      }
      animate();
      return 0;
    }
    case WM_LBUTTONUP: {
      ReleaseCapture();
      float x = dip(GET_X_LPARAM(lp)), y = dip(GET_Y_LPARAM(lp));
      int id = hitAt(x, y), was = g.pressed;
      g.pressed = ID_NONE;
      g.draggingVolume = false;
      if (id != ID_NONE && id == was && id != B_VOLUME) onClick(id);
      animate();
      return 0;
    }
    case WM_MOUSEWHEEL: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(h, &pt);
      float d = float(GET_WHEEL_DELTA_WPARAM(wp)) / 120.0f * 64.0f;
      if (g.chatList.contains(dip(pt.x), dip(pt.y))) g.chatBackTarget = std::max(0.0f, g.chatBackTarget + d); // the chat: back and forth
      else g.scrollTarget = std::max(0.0f, g.scrollTarget - d);
      animate();
      return 0;
    }
    case WM_INPUT:
      if (g.capturing) onRawInput(HRAWINPUT(lp));
      else if (g.mouse.mode != MouseMode::Off)
        onLocalMouse(HRAWINPUT(lp), GET_RAWINPUT_CODE_WPARAM(wp) == RIM_INPUT);
      return DefWindowProcW(h, msg, wp, lp);
    case WM_DEVICECHANGE:
      if (wp == DBT_DEVNODES_CHANGED && gamingHost() && g.screen != Screen::Viewing)
        SetTimer(h, TIMER_HID, 450, nullptr);
      return DefWindowProcW(h, msg, wp, lp);
    case WM_ACTIVATE:
      if (LOWORD(wp) == WA_INACTIVE) {
        if (g.mouse.mode == MouseMode::Probe) { stopLocalMouse(); invalidate(); }
        stopCapture();
      }
      else if (gamingHost() && g.screen != Screen::Viewing) SetTimer(h, TIMER_HID, 200, nullptr);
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
        if (wp == VK_ESCAPE) closeModal(false);
        // (a pairing question comes up on its own, maybe while somebody is typing: only its button says yes)
        else if (wp == VK_RETURN && g.modal.pairId.empty()) closeModal(true);
        return 0;
      }
      if (g.screen == Screen::Viewing) {
        if (wp == 'F' || (wp == VK_ESCAPE && g.fullscreen)) toggleFullscreen();
        else if (wp == 'S') {
          g.stats = !g.stats;
          tick();
        } else if (wp == 'M') setMuted(!g.muted);
        else if (wp == 'H') setSpatial(!g.spatial);
        else if (wp == 'C') setChatOpen(!g.chatOpen);
      }
      return 0;
    case WM_TIMER:
      if (wp == TIMER_TICK) tick();
      if (wp == TIMER_ANIM) invalidate();
      if (wp == TIMER_MOUSE_TEST && g.mouse.mode == MouseMode::Probe) { stopLocalMouse(); invalidate(); }
      if (wp == TIMER_HID) {
        KillTimer(h, TIMER_HID);
        refreshLocalHid();
        if (gamingHost() && g.screen != Screen::Viewing) relayout();
      }
      return 0;
    case WM_AGENT_SETUP: {
      g.agentBusy = false;
      const int rc = int(wp);
      if (lp == 1 && rc == 0) {
        saveDword(L"AgentEnabled", 1);
        svc::kick();
      } else if (rc != 0) {
        setError(g.accErr, rc == ERROR_CANCELLED ? L"Nem kaptam rendszergazdai engedélyt, ezért a háttérszolgáltatás nem változott."
                                                 : L"A háttérszolgáltatás beállítása nem sikerült (hibakód " + std::to_wstring(rc) + L").", "accErr");
      }
      g.agentCheckedAt = 0;
      relayout();
      return 0;
    }
    case WM_ACCOUNT: {
      std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
      onAccountEvent(Json::parse(*text));
      SecureZeroMemory(text->data(), text->size()); // (a new sign-in's token was in it)
      return 0;
    }
    case WM_ENGINE: {
      std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
      if (int(wp) == g.session) onEngineEvent(Json::parse(*text));
      return 0;
    }
    case WM_UPDATE: {
      std::unique_ptr<UpdateInfo> u(reinterpret_cast<UpdateInfo*>(lp));
      if (wp == 1) g.checking = false;
      if (u) {
        g.update = *u;
        g.updateNote = L"Új verzió érhető el.";
      } else {
        g.updateNote = L"Ez a legújabb verzió.";
      }
      refreshAbout();
      animate();
      return 0;
    }
    case WM_UPDATE_PROGRESS:
      g.updateProgress = int(wp);
      refreshAbout();
      animate();
      return 0;
    case WM_UPDATE_DONE:
      if (wp) {
        DestroyWindow(h); // the installer starts the new version
      } else {
        g.updating = false;
        g.updateProgress = -1;
        g.updateNote = L"A frissítés nem sikerült – próbáld újra.";
        refreshAbout();
        animate();
      }
      return 0;
    case WM_COMMAND:
      // the Nézés tab's room and password: kept as they are typed (see createControls)
      if (HIWORD(wp) == EN_CHANGE && (HWND(lp) == g.code || HWND(lp) == g.joinAccess)) {
        saveSecret(HWND(lp) == g.code ? L"WatchCode" : L"WatchAccess", getText(HWND(lp)));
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
        ask(L"Bezárod?", L"A szoba 10 percig megmarad, a nézők várnak benne: ha addig újra elindítod a Screen Share-t, ugyanott folytatódik a megosztás. "
                         L"Végleg a Megosztás vége gombbal zárhatod be.",
            L"Bezárás", L"Mégse", false, [h] {
              g.keepRooms = true;
              DestroyWindow(h);
            });
        return 0;
      }
      forgetSaved(); // (a viewer's window closed: leaving the room)
      DestroyWindow(h);
      return 0;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      // the computer shuts down or restarts: the room stays, the app goes back into it when it starts
      if (wp) {
        g.keepRooms = true;
        if (g.engine) g.engine->keepRoom();
      }
      return 0;
    case WM_DESTROY:
      if (g.keepRooms && g.engine) g.engine->keepRoom(); // (the room is not closed: the app will be back)
      endSession();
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
  RECT want{0, 0, px(screenWidth(g.screen)), px(g.contentHeight)};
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

void pumpFor(double ms) {
  double end = nowMs() + ms;
  MSG m;
  while (nowMs() < end) { // (the clock checked after each message: while something moves, a paint is always due)
    if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    } else {
      Sleep(5);
    }
  }
}

/** --ui-shot <folder>: each screen as it looks with made-up content, saved as a PNG, and whether
 *  Direct2D drew it (a frame it refuses – a resource of another factory, say – fails: exit 1). */
int uiShots(const std::wstring& dir) {
  CreateDirectoryW(dir.c_str(), nullptr);
  double hold = 900; // (SS_SHOT_HOLD: longer, for a screenshot from outside, as under Wine)
  if (const char* e = std::getenv("SS_SHOT_HOLD")) hold = std::max(100.0, std::atof(e));
  std::string report;
  bool failed = false;
  auto snap = [&](const wchar_t* name, HWND h) {
    pumpFor(hold);
    bool saved = h && shoot(h, dir + L"\\" + name + L".png");
    HRESULT drawn = (h && h == g.about ? g.aboutCanvas : g.canvas).lastResult();
    char line[200];
    std::snprintf(line, sizeof line, "%s: %s, drawn 0x%08lX\n", narrow(name).c_str(), saved ? "saved" : "not saved", static_cast<unsigned long>(drawn));
    report += line;
    if (FAILED(drawn)) failed = true;
  };
  SetWindowTextW(g.pass, L"titok123");
  snap(L"1-home-share", g.wnd);
  const bool wasLossless = g.lossless;
  g.lossless = true; // the picture switch on: lossless, the quality list greyed out
  invalidate();
  snap(L"1b-home-share-lossless", g.wnd);
  g.lossless = wasLossless;
  setTab(1);
  snap(L"2-home-watch", g.wnd);
  // the account: signed out (with the code asked), then signed in with its computers
  setTab(2);
  SetWindowTextW(g.accUser, L"anna");
  SetWindowTextW(g.accPass, L"jelszo-12345");
  g.accCodeNeeded = true;
  relayout();
  updateChildren();
  snap(L"2b-home-account-code", g.wnd);
  g.accCodeNeeded = false;
  SetWindowTextW(g.accPass, L"");
  g.account = Json::parse(R"({"user":"anna","totp":true,"computer":"me","computers":[)"
                          R"({"id":"me","name":"DESKTOP-ANNA","os":"windows","online":true,"room":null,"kind":null},)"
                          R"({"id":"pc","name":"Irodai gép","os":"windows","online":true,"room":"x7k2pd","kind":"screen"},)"
                          R"({"id":"mac","name":"MacBook","os":"mac","online":false,"room":null,"kind":null}]})");
  relayout();
  updateChildren();
  snap(L"2c-home-account", g.wnd);
  g.account = Json();
  setTab(0);
  setError(g.shareErr, L"Hibás megosztási jelszó.", "shareErr");
  snap(L"3-home-error", g.wnd);
  g.shareErr.clear();
  // sharing, with two viewers
  g.live = true;
  g.roomCode = L"x7k2pd";
  g.roomLink = "https://mozizas.hu/#x7k2pd";
  g.statusText = L"Kapcsolódva. A nézők a linkkel vagy a kóddal csatlakozhatnak.";
  g.statusKind = "ok";
  g.info = L"Kép: 2560×1440 · SLP1 RGB lossless · 60 FPS · 2,1 ms/kép · hang: sztereó";
  g.viewers = Json::parse(R"([{"id":"a","n":1,"name":"Anna","state":"connected","path":"lan","fps":60,"kbps":18400,"rtt":3,"lat":21},{"id":"b","n":2,"state":"connecting"}])");
  double at = double(std::time(nullptr)) * 1000;
  auto said = [&](const char* from, const char* name, const char* text, bool mine, double ago) {
    Json m = Json::object();
    m.set("from", from).set("name", name).set("text", text).set("mine", mine).set("host", std::string(from) == "host").set("at", at - ago * 60000);
    g.chat.push_back(chatLine(m));
  };
  said("v1", "Anna", "Hali! Mehet a film?", false, 3);
  said("host", "Tamás", "Mindjárt indul, hozom a popcornt 🍿", true, 2);
  said("v2", "Béla", "Itt vagyok én is. Szép a kép, semmi késés!", false, 1);
  show(Screen::Hosting);
  snap(L"4-hosting", g.wnd);
  ask(L"Befejezed a megosztást?", L"A nézőknél megáll a kép, és a szoba bezárul.", L"Befejezés", L"Mégse", true, nullptr);
  snap(L"5-question", g.wnd);
  closeModal(false);
  g.viewers = Json::array();
  g.statusKind.clear();
  g.statusText = L"Kapcsolódás a szerverhez…";
  relayout();
  snap(L"6-hosting-empty", g.wnd);
  // watching, before the picture comes
  g.overlayText = L"Csatlakozás a szobához…";
  g.viewInfo = L"Várakozás a képre…";
  show(Screen::Viewing);
  snap(L"7-viewing", g.wnd);
  for (ChatLine& m : g.chat) m.mine = false;
  said("v3", "Cili", "Ez már a nézők chatje – itt is látszik, ki mit írt.", true, 0);
  setChatOpen(true, false);
  snap(L"9-viewing-chat", g.wnd);
  setChatOpen(false);
  g.unread = 2;
  showPop(g.chat.back());
  snap(L"10-viewing-chat-closed", g.wnd);
  if (g.pop) shoot(g.pop, dir + L"\\11-chat-bubble.png");
  hidePop();
  g.unread = 0;
  g.chat.clear();
  show(Screen::Home);
  pumpFor(300);
  showAbout();
  snap(L"8-about", g.about);
  if (FILE* f = _wfopen((dir + L"\\ui-check.txt").c_str(), L"w")) {
    std::fputs(report.c_str(), f);
    std::fclose(f);
  }
  DestroyWindow(g.wnd);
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
  startWatching(code);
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
  VideoPlayer::Stats st = g.player ? g.player->stats() : VideoPlayer::Stats{};
  char report[400];
  std::snprintf(report, sizeof report, "picture %d, shown %d, grabbed %d, bright %.3f, bars %d/6, chat %d, %dx%d, %.0f FPS, decoding %s, latency %.1f ms\n", g.picture ? 1 : 0,
                pictured ? 1 : 0, grabbed ? 1 : 0, share, bars, chatted ? 1 : 0, st.width, st.height, st.fps, st.hardware ? "GPU" : "CPU", st.latencyMs);
  if (FILE* f = _wfopen((dir + L"\\ui-watch.txt").c_str(), L"w")) {
    std::fputs(report, f);
    std::fclose(f);
  }
  forgetSaved(); // (a test room: not one to go back into)
  endSession();
  DestroyWindow(g.wnd);
  return pictured && share > 0.3 && bars >= 5 && chatted ? 0 : 1;
}

/* ------------------------------------------------ the always-available host (--agent)
 *
 * Started by the service (service.cpp) in the signed-in user's session, as that user, when they turned
 * "Állandó elérés" on (Fiók tab): no window, an icon in the notification area that always shows what it is doing.
 * It shares the main screen as a remote desktop in the account's permanent room – this computer in Saját gépek –
 * where only the account's own devices come in, and only the devices paired with this computer control it.
 * A locked screen: nobody controls it (the system's secure desktop is never touched). Exit 0: it is not wanted
 * here (off, signed out, quit from its menu) – the service starts it again only at the next sign-in. */

const UINT WM_AGENT_ENGINE = WM_APP + 20, WM_AGENT_TRAY = WM_APP + 21, WM_AGENT_STOP = WM_APP + 22;
const UINT kAgentMenuOpen = 1, kAgentMenuOff = 2, kAgentMenuQuit = 3;
const UINT_PTR TIMER_AGENT_RETRY = 1, TIMER_AGENT_TOKEN = 2;

struct Agent {
  HWND wnd = nullptr;
  bool smoke = false;          // CI (--smoke-agent): its token from a file, nothing written to the registry
  FILE* log = nullptr;
  std::string server, smokeToken, smokeRoom;
  std::unique_ptr<Engine> engine;
  std::unique_ptr<HostPipeline> host;
  std::unique_ptr<Injector> injector;
  int session = 0;
  std::string token;           // the account's sign-in it runs with
  std::wstring state;          // what the icon says
  std::string code;            // the room's code
  bool locked = false, trayOn = false, paused = false;
  std::wstring controlBy;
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
  std::wstring tip = L"Screeen – állandó elérés\n" + agent.state;
  wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
  if (!balloon.empty()) {
    nid.uFlags |= NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, L"Screeen", _TRUNCATE);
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

/** What it is doing: on the icon, in the app's Fiók tab (AgentState) and, for CI, in the log. */
void agentState(const std::wstring& s, const std::wstring& balloon = L"") {
  agent.state = s;
  agentTray(NIM_MODIFY, balloon);
  if (!agent.smoke) {
    saveString(L"AgentState", s);
    saveDword(L"AgentStateAt", DWORD(std::time(nullptr)));
  }
  agentLog("STATE " + narrow(s.c_str()));
}

void agentStop() {
  if (agent.host) agent.host->stop();
  agent.session++;
  agent.engine.reset();
  agent.injector.reset();
  agent.host.reset();
  agent.controlBy.clear();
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

void agentStart() {
  agentStop();
  KillTimer(agent.wnd, TIMER_AGENT_RETRY);
  agent.token = agent.smoke ? agent.smokeToken : narrow(loadSecret(L"AccountToken").c_str());
  if (agent.token.empty()) {
    agentState(L"Szünetel: lépj be a Screeen appban (Fiók fül)");
    SetTimer(agent.wnd, TIMER_AGENT_TOKEN, 30000, nullptr);
    return;
  }
  KillTimer(agent.wnd, TIMER_AGENT_TOKEN);
  std::vector<Monitor> mons = listMonitors();
  if (mons.empty()) {
    agentState(L"Nem találok képernyőt – újrapróbálom");
    SetTimer(agent.wnd, TIMER_AGENT_RETRY, 15000, nullptr);
    return;
  }
  const RECT screen = mons[0].rect; // (the main screen)
  int session = ++agent.session;
  EngineConfig cfg;
  cfg.server = agent.server;
  cfg.webSocket = openAppWebSocket;
  cfg.accountToken = agent.token;
  DeviceIdentity d = deviceIdentity();
  cfg.computerId = base64Encode(d.key.pub.data(), 32);
  cfg.computerName = d.name;
  cfg.computerOs = "windows";
  cfg.hevcDecode = VideoPlayer::hevcSupported();
  cfg.opusDecode = true;
  cfg.losslessVideo = false;
  cfg.hardware = false;
  cfg.encoderName = "H.265 HEVC";
  cfg.sessionType = SessionType::RemoteDesktop;
  cfg.device = d;
  cfg.pairedDevice = [](const std::string& pub) { return pairedName(kPairedKey, pub); };
  // the owner chose (Fiók tab) whether a paired device controls at once, or is asked for at this computer
  cfg.unattendedControl = agent.smoke || loadDword(L"AgentUnattended", 1) != 0;
  EngineCallbacks cb;
  HWND wnd = agent.wnd;
  cb.event = [wnd, session](const Json& e) { PostMessageW(wnd, WM_AGENT_ENGINE, WPARAM(session), LPARAM(new std::string(e.dump()))); };
  agent.injector.reset(new Injector(screen));
  Injector* injector = agent.injector.get();
  cb.input = [injector](const input::Event& e) { injector->apply(e); };
  cb.inputPads = [injector] { return injector->prepare(); }; // (the virtual devices, where installed)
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
  // the account's permanent room: the same code every time (kept), no entry password (the account's own devices)
  std::string room = agent.smoke ? agent.smokeRoom : narrow(loadString(L"AgentRoom").c_str());
  size_t semi = room.find(';');
  agent.engine->setName(d.name);
  agent.engine->setRoomOptions(true, "");
  agent.engine->host("", semi == std::string::npos ? "" : room.substr(0, semi), semi == std::string::npos ? "" : room.substr(semi + 1));
  agent.locked = agentScreenLocked();
  if (agent.locked) agent.engine->setControlLocked(true);
  agentState(L"Kapcsolódás a szerverhez…");
}

/** The account's sign-in is no good (any more): nothing shared until the app signs in again. */
void agentSignedOut() {
  agentStop();
  agentState(L"Szünetel: a belépésed lejárt – lépj be újra a Screeen appban", L"Az állandó elérés szünetel: lépj be újra a Screeen appban.");
  if (!agent.smoke) saveSecret(L"AccountToken", L"");
  agent.smokeToken.clear();
  SetTimer(agent.wnd, TIMER_AGENT_TOKEN, 30000, nullptr);
}

std::wstring agentOnline() {
  if (agent.locked) return L"Elérhető, a képernyő zárolva (most senki nem vezérelheti)";
  if (!agent.controlBy.empty()) return agent.controlBy + L" vezérli ezt a gépet";
  return L"Elérhető a Saját gépeid között";
}

void agentEvent(const Json& e) {
  const std::string type = e["type"].str();
  if (type == "hosted") {
    agent.code = e["code"].str();
    std::string room = e["code"].str() + ";" + e["token"].str();
    if (agent.smoke) agent.smokeRoom = room;
    else saveString(L"AgentRoom", widen(room));
    agentLog("ROOM " + agent.code);
    agentState(agentOnline());
  } else if (type == "host-error") {
    const std::string c = e["code"].str();
    agentLog("HOST-ERROR " + c);
    if (c == "auth") return agentSignedOut();
    agentStop();
    agentState(L"Nem érem el a szervert – újrapróbálom");
    SetTimer(agent.wnd, TIMER_AGENT_RETRY, c == "rate" ? 60000 : 15000, nullptr);
  } else if (type == "account") {
    if (!e["user"].isString()) {
      agentLog("ACCOUNT - " + e["reason"].str(""));
      agentSignedOut();
    } else {
      agentLog("ACCOUNT " + e["user"].str());
    }
  } else if (type == "status") {
    const std::string kind = e["kind"].str();
    if (kind == "warn") agentState(L"Újracsatlakozás…");
    else if (!agent.code.empty() && kind == "ok") agentState(agentOnline());
  } else if (type == "control") {
    if (e["on"].b()) {
      std::wstring name = L"Egy eszköz";
      for (const Json& v : g.viewers.items()) if (v["id"].str() == e["id"].str()) name = toW(v["name"].str("Egy eszköz"));
      agent.controlBy = name;
      agentLog("CONTROL on");
      agentState(agentOnline(), name + L" átvette a gép irányítását.");
    } else {
      agent.controlBy.clear();
      agentLog("CONTROL off " + e["why"].str(""));
      agentState(agentOnline());
    }
  } else if (type == "viewers") {
    g.viewers = e["list"]; // (names, for the note above)
  } else if (type == "control-request") {
    // the owner wants to be asked: whoever is at this computer says yes or no
    std::wstring who = toW(e["name"].str("Egy eszköz"));
    int answer = MessageBoxW(nullptr, (who + L" szeretné irányítani ezt a gépet. Engeded?").c_str(), L"Screeen – állandó elérés", MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
    if (agent.engine) agent.engine->allowControl(e["id"].str(), answer == IDYES, e["prompt"].str());
  } else if (type == "control-locked") {
    agentLog(std::string("LOCKED ") + (e["locked"].b() ? "on" : "off"));
  }
}

void agentMenu() {
  HMENU m = CreatePopupMenu();
  AppendMenuW(m, MF_STRING | MF_GRAYED, 0, agent.state.c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kAgentMenuOpen, L"A Screeen megnyitása");
  AppendMenuW(m, MF_STRING, kAgentMenuOff, L"Állandó elérés kikapcsolása");
  AppendMenuW(m, MF_STRING, kAgentMenuQuit, L"Kilépés (a következő bejelentkezésig)");
  POINT pt;
  GetCursorPos(&pt);
  SetForegroundWindow(agent.wnd);
  UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, agent.wnd, nullptr);
  DestroyMenu(m);
  if (cmd == kAgentMenuOpen) {
    // the app the user installed (it says where it is), else this copy
    std::wstring app = loadString(L"AppPath");
    if (app.empty() || GetFileAttributesW(app.c_str()) == INVALID_FILE_ATTRIBUTES) {
      wchar_t self[MAX_PATH];
      GetModuleFileNameW(nullptr, self, MAX_PATH);
      app = self;
    }
    ShellExecuteW(nullptr, L"open", app.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  } else if (cmd == kAgentMenuOff) {
    saveDword(L"AgentEnabled", 0);
    DestroyWindow(agent.wnd);
  } else if (cmd == kAgentMenuQuit) {
    DestroyWindow(agent.wnd);
  }
}

LRESULT CALLBACK agentProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_AGENT_ENGINE) {
    std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lp));
    if (int(wp) == agent.session) agentEvent(Json::parse(*text));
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
      if (wp == WTS_SESSION_LOCK || wp == WTS_CONSOLE_DISCONNECT || wp == WTS_REMOTE_CONNECT) agent.locked = true;
      else if (wp == WTS_SESSION_UNLOCK || wp == WTS_CONSOLE_CONNECT) agent.locked = agentScreenLocked();
      else return 0;
      if (agent.engine) agent.engine->setControlLocked(agent.locked);
      if (!agent.code.empty()) agentState(agentOnline());
      return 0;
    case WM_TIMER:
      if (wp == TIMER_AGENT_RETRY) {
        KillTimer(wnd, TIMER_AGENT_RETRY);
        agentStart();
      } else if (wp == TIMER_AGENT_TOKEN && !agent.smoke && !loadSecret(L"AccountToken").empty()) {
        agentStart(); // (signed in again in the app)
      }
      return 0;
    case WM_AGENT_RELOAD:
      if (!agent.smoke) agentStart();
      return 0;
    case WM_AGENT_STOP: // the service ends it (it is stopping, or another user is at the screen)
    case WM_CLOSE:
      DestroyWindow(wnd);
      return 0;
    case WM_DESTROY:
      agentStop();
      agentTray(NIM_DELETE);
      if (!agent.smoke) saveString(L"AgentState", L"");
      WTSUnRegisterSessionNotification(wnd);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(wnd, msg, wp, lp);
}

/** --agent (from the service) and --smoke-agent <server> <token file> <seconds> <log> (CI). */
int runAgent(int argc, wchar_t** argv) {
  agent.smoke = argc == 6 && std::wstring(argv[1]) == L"--smoke-agent";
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
  } else {
    // one for each user's session; only for whoever turned it on
    HANDLE one = CreateMutexW(nullptr, TRUE, L"Local\\ScreeenAgent");
    if (!one || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    if (loadDword(L"AgentEnabled", 0) == 0) return 0;
  }
  WNDCLASSEXW wc{sizeof wc};
  wc.lpfnWndProc = agentProc;
  wc.hInstance = g.inst;
  wc.lpszClassName = L"ScreeenAgent";
  RegisterClassExW(&wc);
  agent.wnd = CreateWindowExW(0, L"ScreeenAgent", L"Screeen – állandó elérés", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, g.inst, nullptr);
  if (!agent.wnd) return 1;
  agent.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
  WTSRegisterSessionNotification(agent.wnd, NOTIFY_FOR_THIS_SESSION);
  agent.state = L"Indul…";
  agentTray(NIM_ADD);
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
    result.set("error", i.error).set("audio", i.audioLayout).set("audioError", i.audioError).set("monitors", int(mons.size()));
    host.stop();
    hostPtr = nullptr;
  } else {
    HWND wnd = CreateWindowExW(0, L"SSVideo", L"smoke", WS_OVERLAPPEDWINDOW, 0, 0, 640, 360, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ShowWindow(wnd, SW_SHOWNOACTIVATE);
    VideoPlayer player(wnd);
    AudioPlayer audio;
    std::atomic<int> frames{0}, sounds{0};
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
    }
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
  wc.lpszClassName = L"ScreenShare";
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
  if (const char* e = std::getenv("SS_SERVER")) g.server = e; // (tests, troubleshooting: another server)
  // the always-available host: the service (its manager starts it), its setup (as an administrator), its agent
  if (argc == 2 && std::wstring(argv[1]) == L"--service") return svc::run();
  if (argc == 2 && std::wstring(argv[1]) == L"--install-service") return svc::install();
  if (argc == 2 && std::wstring(argv[1]) == L"--uninstall-service") return svc::uninstall();
  if ((argc == 2 && std::wstring(argv[1]) == L"--agent") || (argc == 6 && std::wstring(argv[1]) == L"--smoke-agent")) {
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
  HWND wnd = CreateWindowExW(0, L"ScreenShare", L"Screen Share", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                             480, 640, nullptr, nullptr, inst, nullptr);
  styleTitleBar(wnd);
  g.contentHeight = measureScreen(Screen::Home);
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
  // (the Nézés tab), a room link (screenshare://abc123, or the code)
  std::wstring link, restore;
  bool watch = false, from = false;
  POINT at{};
  for (int i = 1; i < argc; i++) {
    std::wstring a = argv[i];
    if (a == L"--from" && i + 2 < argc) {
      at = {_wtoi(argv[i + 1]), _wtoi(argv[i + 2])};
      from = true;
      i += 2;
    } else if (a == L"--restore" && i + 1 < argc) { // (a kept room to go back into: see restoreRooms)
      restore = argv[++i];
    } else if (a == L"--watch") {
      watch = true;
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
    g.tab = 1;
    g.contentHeight = measureScreen(Screen::Home);
    fitWindow();
  }
  ShowWindow(wnd, showCmd);
  UpdateWindow(wnd);
  setJumpList();
  if (watch) SetFocus(g.code);
  if (!link.empty()) {
    std::string code = parseCode(link);
    if (code.size() >= 4) startWatching(code);
  } else if (!restore.empty()) {
    SavedRoom r;
    r.code = parseCode(restore);
    if (r.code.size() >= 4) {
      saveRoom(r.code, false, "");
      restoreInto(r);
    }
  } else if (argc == 1) {
    restoreRooms(); // (started on its own: the rooms it was in, if they are still kept)
  }
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    if (msg.message == WM_KEYDOWN && msg.wParam == 'N' && (GetKeyState(VK_CONTROL) & 0x8000) && !g.modal.open) {
      newWindow(); // Ctrl+N: another window
      continue;
    }
    if (msg.message == WM_KEYDOWN && msg.hwnd != g.about && (g.modal.open || g.screen == Screen::Viewing)) {
      // keys in the viewer go to the window, whichever child has the focus
      SendMessageW(g.wnd, WM_KEYDOWN, msg.wParam, msg.lParam);
      continue;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && (msg.hwnd == g.pass || msg.hwnd == g.code)) {
      if (msg.hwnd == g.pass) startSharing();
      else startWatching(parseCode(getText(g.code)));
      continue;
    }
    if (IsDialogMessageW(wnd, &msg)) continue; // Tab between the text boxes
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  timeEndPeriod(1);
  MFShutdown();
  CoUninitialize();
  return 0;
}
