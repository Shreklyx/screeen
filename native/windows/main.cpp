// Zeylu for Windows – native, without Electron or Chromium.
//
// First an account (the gate: a new one, or signing in) – nothing else shows until then. The only exception is a
// temporary invitation, which lets a guest watch. Home: the account's computers (Gépeim), sharing the screen
// (which screen, quality, system sound), watching a room (code or link). Sharing: the room code and link, the
// viewers with their connection and latency. Watching: the picture fills the window (F / double click: full
// screen, S: statistics, M: mute); the control panel (Kezelőpult, K) at its left says which computer the mouse and
// the keyboard drive now, what is on, and when and why it was switched.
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
#include <string>
#include <thread>
#include <vector>

#include "audio.h"
#include "capture.h"
#include "channel.h"
#include "clock.h"
#include "control_panel.h"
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
const UINT WM_AGENT_SETUP = WM_APP + 8; // wParam: what the setup (as an administrator) returned; lParam: 1 install, 0 remove
const UINT WM_CLOSE_FOR_UPDATE = WM_APP + 6; // from another window or the installer: end, an update replaces the app
const UINT WM_CLOSE_QUIT = WM_APP + 9;       // from this or another window: the app quits (asked there)
const UINT WM_ACCOUNT_KEPT = WM_APP + 10;    // from another window: somebody signed in there – this one's gate opens too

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

// the palette: grey and white glass (as the website) – a dark grey ground, whitish glass on it, white
// light on the edges; what is chosen or pressed is white with dark text on it
const Color cWin1 = rgb(0x2E2E32), cWin2 = rgb(0x222225), cText = rgb(0xF2F2F5), cMuted = rgb(0xA6A6AD), cFaint = rgb(0x77777F),
            cAccent = rgb(0xEDEDF2), cField = rgb(0x1B1B1E), cOk = rgb(0x32D74B), cWarn = rgb(0xFF9F0A), cErr = rgb(0xFF6961),
            cWhite = rgb(0xFFFFFF), cOnAccent = rgb(0x18181B), cRemote = rgb(0xFF9F0A), cYellow = rgb(0xFFD60A);
const COLORREF kFieldGdi = RGB(0x1B, 0x1B, 0x1E), kTextGdi = RGB(0xF2, 0xF2, 0xF5), kBgGdi = RGB(0x2E, 0x2E, 0x32);

// the compact screens (home, sharing): their content's width, and the space around it
const float kHomeW = 420, kHostW = 440, kSide = 30, kTopPad = 24, kBottomPad = 26;

enum class Screen { Home, Hosting, Viewing };

// what can be clicked (and the text boxes)
enum Id {
  ID_NONE = 0,
  ID_CODE = 100, ID_CHAT, ID_NAME, ID_MODAL_EDIT, ID_ACC_USER, ID_ACC_PASS, ID_ACC_AGAIN, ID_ACC_CODE, ID_GUEST_LINK,
  B_SHARE = 200, B_JOIN, B_AUDIO, B_UPDATE, B_ABOUT, B_COPY, B_PAUSE, B_STOP, B_FULL, B_LEAVE, B_VOLUME, B_MUTE,
  B_CHECK, B_SITE, B_SERVER, B_MODAL_OK, B_MODAL_CANCEL, B_TAB0, B_TAB1, B_MONITOR, B_QUALITY, B_NEW, B_CHAT, B_CHAT_SEND, B_CHAT_CLOSE, B_PERMANENT, B_SPATIAL, B_LOSSLESS,
  B_KIND, B_PAIR, B_TAKE_CONTROL, B_CONTROL, B_INVITE, B_TAB2, B_ACC_LOGIN, B_ACC_LOGOUT, B_AGENT, B_AGENT_UNATTENDED, B_AGENT_UPDATE,
  B_LOCAL_HID, B_MOUSE_TEST, B_MOUSE_PRIORITY,
  B_GATE_NEW, B_GATE_HAVE, B_GATE_OTHER, B_GUEST, // the gate: a new account, one made before, another than the one kept; a guest
  B_PANEL, B_PANEL_CLOSE, B_PANEL_MAIN, B_PANEL_SECOND, B_PANEL_LEAVE, B_QUIT, // the control panel
  B_COMPUTER0 = 300, // (… + kMaxComputers: a computer's "Irányítás" or "Megnézem")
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

/** What the sharing is for. Watching (screen, cinema): whoever has the code or the link and an account (or a
 *  temporary invitation) watches, nobody controls this computer. Control (remote desktop, gaming): only the devices paired with this computer come in at all. */
struct Kind {
  SessionType type;
  const wchar_t* name; // in the pop-up
  const wchar_t* hint; // under it
};
const Kind kKinds[] = {
    {SessionType::ScreenShare, L"Képernyőmegosztás", L"Akinek megadod a kódot vagy a linket, a képet és a hangot kapja. Senki nem irányíthatja ezt a gépet."},
    {SessionType::Cinema, L"Mozi", L"Nézésre, mint a képernyőmegosztás: irányítás nincs. A legszebb képhez kapcsold be a veszteségmentes képet."},
    {SessionType::RemoteDesktop, L"Távoli asztal", L"Csak a fiókodba belépett, párosított eszközeid csatlakozhatnak, és csak ők irányíthatják ezt a gépet. A kód vagy a link önmagában senkit nem enged be."},
    {SessionType::EsportGaming, L"Távoli játék", L"A párosított Macről is vezérelheted ezt a gépet. A helyi egér és billentyűzet is használható. A távoli bevitelhez a Windows SendInput funkcióját használjuk."},
    {SessionType::LocalGaming, L"Helyi játék", L"A játékot ezen a gépen irányítod. A kóddal vagy a linkkel csatlakozó nézők csak képet és hangot kapnak."},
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

/** One entry of the control panel's log, as shown (measured once). */
struct PanelLine {
  std::wstring time, text, detail;
  panel::Tone tone = panel::Tone::Off;
  float textH = 0, detailH = 0;
};

/** One message of the room's chat, as shown. */
struct ChatLine {
  std::wstring name, text, time;
  std::string from;
  bool mine = false, host = false;
  float h = 0, hw = 0; // its height at the width hw (measured once)
};

/** A small window over the picture for a few seconds: the chat's newest message, the last switch (showOver). */
struct Over {
  HWND wnd = nullptr;
  Canvas canvas;
  HDC dc = nullptr; // what it shows is in this
  SIZE size{};
  double shownAt = 0; // 0: not up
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
  int tab = 0; // home: 0 sharing, 1 watching, 2 the account's computers (Gépeim)

  HWND code = nullptr, video = nullptr;
  HWND modalEdit = nullptr; // the dialog's text box (askText)
  std::string watchRoom;                       // the room being watched, as given (code.key)
  std::map<int, Rect> fieldRects;   // where the text boxes go (DIPs, in the scrolled content)
  std::map<int, Rect> controlRects; // where the pop-ups are (their menus open under them)
  std::map<int, RECT> placed;       // where the text boxes are (pixels)
  std::map<int, std::wstring> cues; // what an empty text box says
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
  bool audio = true;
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
  bool padHere = false;    // a controller is connected to this PC (asked now and then, never while capturing: it is slow)
  double padCheckedAt = -1e9;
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

  // watching: the control panel (Kezelőpult), left of the picture – its words and its log: common/control_panel.h
  panel::Panel panelState;
  panel::View panelView;
  std::vector<PanelLine> panelLog;
  int panelLogRevision = -1;
  bool panelOpen = false;
  float panelScroll = 0, panelScrollTarget = 0, panelHeight = 0;
  Rect panelList;          // its scrolled part (for the wheel)
  bool inRoom = false;     // the server let us in
  bool guest = false;      // … with a temporary invitation
  double guestUntil = 0;
  bool unpaired = false;   // that computer lets in only paired devices, and this one is not
  bool accessAsked = false, pairWhenIn = false;
  std::string pictureText; // the picture's numbers, in words
  double pictureDelay = -1, pictureWay = 0; // ms from the other screen to this one (below 0: not known), and of it the network
  // each switch is said over the picture for a few seconds, and while the other computer is driven a frame is round it
  Over note;
  int noteSwitch = 0;      // the switch it told last
  HWND frame = nullptr;
  RECT framed{};           // where the frame is now (on the screen)

  // the room's chat (sharing and watching): what was said, the box to write in and the name under it
  std::vector<ChatLine> chat;
  HWND chatEdit = nullptr, nameEdit = nullptr;

  // the account: the app's own sign-in – its token kept encrypted (DPAPI), resumed on every connection; this
  // computer is then in the account's "Gépeim", its rooms the account's. Until there is one, the gate
  HWND accUser = nullptr, accPass = nullptr, accAgain = nullptr, accCode = nullptr, guestLink = nullptr;
  int gateTab = 0;             // 0 a new account, 1 signing in
  bool accResuming = false;    // the sign-in kept from last time: the server has not answered yet
  std::wstring accWait;        // … and why not
  Json registration;           // a new account asked for (a server from before open registration wants its password too)
  bool serverPasswordTried = false;
  std::wstring guestErr;
  std::function<void()> afterSignIn; // what waits for an account: a room link, the rooms the app was in
  int accountRun = 0;          // (an engine let go is not heard any more)
  size_t accToken = 0;         // which sign-in this window uses (a hash of its token)
  std::unique_ptr<Engine> accountEngine;
  Json account;                // signed in: {user, computers, computer, totp}; null: signed out
  bool accCodeNeeded = false;  // the password was right: the authenticator code now
  bool accBusy = false;
  // the always-available host (Gépeim): on for this user, what it says, setting it up (UAC)
  bool agentOn = false, agentUnattended = true, agentBusy = false;
  std::wstring agentText;
  std::wstring agentOld; // after an update of the app: the earlier version it still runs (empty: this one)
  double agentCheckedAt = 0;
  std::wstring accErr;
  std::wstring chatPending, chatNote; // what was sent and not delivered yet; a note under the box
  double chatNoteAt = -1e9;
  bool chatOpen = true; // the viewer's panel (kept)
  int unread = 0;       // came while it was closed
  float chatBackTarget = 0; // scrolled back from the newest (DIPs)
  Rect chatList;        // where the messages are on the window (for the wheel)
  // with the panel closed, the newest message over the picture for a few seconds (in full screen too)
  Over pop;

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
    std::wstring typed; // … what was typed there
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
  std::string server = kDefaultServer;  // (CI: a local server)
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
void stopCapture(panel::Stop why);
void onRawInput(HRAWINPUT handle);
void updatePanel();
void tick();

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

/** Without the spaces (and line ends) around it – a pasted link may bring some. */
std::wstring trimmed(const std::wstring& s) {
  const size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
  return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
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

#define SS_KEY SS_PICK(L"Software\\ScreenShare", L"Software\\ZeyluTeszt")
const wchar_t* kKey = SS_KEY;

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

/** Which server: the live one, or another that SS_SERVER tells (tests, troubleshooting). A test build remembers what it was
 *  told, or what was typed in: Windows starts its background part, which gets nothing told. */
std::string serverToUse() {
  const char* told = std::getenv("SS_SERVER");
  if (!kTestBuild) return told ? told : kDefaultServer;
  if (told) saveString(L"Server", widen(told));
  const std::string kept = narrow(loadString(L"Server").c_str());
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
 *  device key, the room on the Nézés tab. Empty: deleted. */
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

/** A row whose second line may need more lines (`tw`: how wide the words may be): how tall it is, and the row. */
float rowHeight(const std::wstring& sub, float tw, float least = 46) {
  float h = 0;
  C().measure(sub, 11, Regular, tw, &h);
  return std::max(least, std::ceil(h) + 19 + 16);
}
void wrappedRow(const Rect& row, float tw, const std::wstring& title, const std::wstring& sub) {
  if (g.measuring) return;
  Canvas& c = C();
  float h = 0;
  c.measure(sub, 11, Regular, tw, &h);
  const float y = std::floor(row.cy() - (19 + h) / 2);
  c.text(title, {row.x + 12, y, tw, 18}, 13, Regular, cText);
  c.text(sub, {row.x + 12, y + 19, tw, h + 2}, 11, Regular, cMuted, Left, false, true);
}

enum class Style { Primary, Secondary, Danger, Ghost, Success, Remote };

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
    case Style::Remote: // (the other computer's colour: the way back from it)
      c.fillRound(r, radius, mix(mix(cRemote, cWhite, 0.18f * hov), rgb(0x000000), 0.12f * prs));
      text = cOnAccent;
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

/** How wide a button with these words is. */
float buttonWidth(const std::wstring& label) { return std::ceil(C().measure(label, 13, Semibold)) + 32; }

/** The line between two rows of a group. */
void rowLine(float x, float y, float w) {
  if (!g.measuring) C().fillRect({x + 12, std::floor(y), w - 24, 1}, rgb(0xFFFFFF, 0.09f));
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
    case ID_CODE: return g.code;
    case ID_CHAT: return g.chatEdit;
    case ID_NAME: return g.nameEdit;
    case ID_MODAL_EDIT: return g.modalEdit;
    case ID_ACC_USER: return g.accUser;
    case ID_ACC_PASS: return g.accPass;
    case ID_ACC_AGAIN: return g.accAgain;
    case ID_ACC_CODE: return g.accCode;
    case ID_GUEST_LINK: return g.guestLink;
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
  // while the screens cross-fade, or a question is over them, the edit control is hidden: its text is drawn instead
  HWND h = editFor(id);
  if ((g.transitioning || g.modal.open) && h) {
    std::wstring t = getText(h);
    const bool cue = t.empty() && g.cues.count(id) != 0;
    if (cue) t = g.cues[id];
    else if (id == ID_ACC_PASS || id == ID_ACC_AGAIN) t = std::wstring(t.size(), L'\x25CF');
    c.text(t, {r.x + 8, r.y, r.w - 16, r.h}, 13, Regular, cue ? cFaint : cText);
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

/** Megosztás | Nézés | Gépeim, or the gate's two (the Mac's segmented control): the pill slides to the chosen one. */
void segmented(const Rect& r, const std::vector<std::pair<int, const wchar_t*>>& parts, int selected, const std::string& animKey, bool enabled = true) {
  if (g.measuring) return;
  Canvas& c = C();
  const float sw = r.w / float(parts.size());
  // the pill slides on a spring and stretches while it moves (liquid glass)
  float pos = A().spring(animKey, float(selected), 420, 0.72f);
  float stretch = std::min(22.0f, std::fabs(A().velocity(animKey)) * 7.0f);
  c.fillRound(r, r.h / 2, rgb(0xFFFFFF, 0.12f));
  Rect pill{r.x + 2 + pos * sw - stretch / 2, r.y + 2, sw - 4 + stretch, r.h - 4};
  pill.x = std::clamp(pill.x, r.x + 2, r.right() - 2 - pill.w);
  c.fillRound(pill, pill.h / 2, cAccent);
  for (size_t i = 0; i < parts.size(); i++) {
    Rect seg{r.x + float(i) * sw, r.y, sw, r.h};
    const int id = parts[i].first;
    if (enabled && int(i) != selected) hit(id, seg);
    float hov = A().to(key("h", id), enabled && g.hover == id ? 1.0f : 0.0f, 120);
    if (hov > 0.01f) c.fillRound(seg.inset(2, 2), (r.h - 4) / 2, rgb(0xFFFFFF, 0.07f * hov));
    float on = std::clamp(1 - std::fabs(pos - float(i)), 0.0f, 1.0f);
    c.text(parts[i].second, seg, 13, Semibold, mix(cText, cOnAccent, on), Center);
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
  // what, in which picture format, how, with sound
  group({x0, y, cw, 172}, {y + 40, y + 86, y + 126});
  rowTitle({x0, y, cw, 40}, L"Képernyő");
  float mw = popupWidth(g.monitors.size(), [](size_t i) { return g.monitors[i].name; }, cw * 0.62f);
  popup(B_MONITOR, {x0 + cw - 12 - mw, y + 9, mw, 22}, g.monitors.empty() ? L"Nem találok képernyőt" : g.monitors[size_t(g.monitor)].name, !g.monitors.empty());
  rowTitle({x0, y + 40, cw, 46}, L"Veszteségmentes kép", g.lossless ? L"bekapcsolva: minden képpont pontos" : L"kikapcsolva: H.265 (HEVC)");
  toggleSwitch(B_LOSSLESS, {x0, y + 40, cw, 46}, g.lossless);
  rowTitle({x0, y + 86, cw, 40}, L"Minőség");
  float qw = popupWidth(std::size(kQualities) + 1, [](size_t i) { return std::wstring((i < std::size(kQualities) ? kQualities[i] : kLosslessQuality).name); }, cw * 0.5f);
  popup(B_QUALITY, {x0 + cw - 12 - qw, y + 95, qw, 22}, currentQuality().name, !g.lossless);
  rowTitle({x0, y + 126, cw, 46}, L"A gép hangja", L"5.1 / 7.1 térhang is");
  toggleSwitch(B_AUDIO, {x0, y + 126, cw, 46}, g.audio);
  y += 172 + 6;
  y += note(currentQuality().hint, x0 + 12, y, cw - 24, 11, cMuted) + 14;
  // the room: permanent (always the same code)
  group({x0, y, cw, 46});
  rowTitle({x0, y, cw, 46}, L"Állandó szoba", L"mindig ugyanaz a kód");
  toggleSwitch(B_PERMANENT, {x0, y, cw, 46}, g.permanent);
  y += 46 + 6;
  y += note(controlSession(kKinds[size_t(g.kind)].type)
                ? L"Új eszközt megosztás közben az Eszköz párosítása gombbal engedhetsz be. Ezt eszközönként egyszer kell megtenni."
                : L"A linkkel az nézheti, akinek van fiókja. Akinek nincs, annak megosztás közben az Ideiglenes nézés résznél készíthetsz lejáró linket.",
            x0 + 12, y, cw - 24, 11, cMuted);
  y += 22;
  button(B_SHARE, {std::floor(x0 + cw / 2 - 115), y, 230, 28}, L"Megosztás indítása", Style::Primary);
  y += 28;
  return errorText(g.shareErr, "shareErr", x0, y, cw);
}

float watchPane(float x0, float y, float cw) {
  group({x0, y, cw, 40});
  rowTitle({x0, y, cw, 40}, L"Szobakód vagy link");
  field(ID_CODE, {x0 + cw - 12 - 220, y + 8, 220, 24});
  y += 40 + 6;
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

/** The version that keeps this computer available, when it is an earlier one than this app: the service runs a copy
 *  of its own, which an update of the app does not touch (empty: it is this version, or there is none). */
std::wstring olderAgent() {
  const std::wstring runs = svc::hostVersion();
  if (kTestBuild) { // (every test build has the same version: told apart by what it was made from)
    const std::wstring from = svc::hostSource();
    return !runs.empty() && from != widen(kSource) ? from.empty() ? runs : from : L"";
  }
  return !runs.empty() && feed::newer(SS_VERSION, narrow(runs.c_str())) ? runs : L"";
}

/** The always-available host, as it is now: on for this user, the service there and running, what the agent says. */
void refreshAgent() {
  g.agentCheckedAt = nowMs();
  g.agentOn = loadDword(L"AgentEnabled", 0) != 0;
  g.agentUnattended = loadDword(L"AgentUnattended", 1) != 0;
  g.agentOld.clear();
  if (!g.agentOn) {
    g.agentText = L"Kikapcsolva: a gép csak akkor érhető el, amikor megosztasz.";
    return;
  }
  svc::State st = svc::query();
  if (st != svc::State::NotInstalled) g.agentOld = olderAgent();
  std::wstring said = loadString(L"AgentState");
  g.agentText = st == svc::State::NotInstalled ? L"A háttérszolgáltatás nincs telepítve – kapcsold ki és be újra."
                : st != svc::State::Running    ? L"A háttérszolgáltatás nem fut."
                : FindWindowW(kAgentClass, nullptr) == nullptr ? L"Indul…"
                : !said.empty()                ? said
                                               : L"Fut.";
}

float agentRows(float x0, float y, float cw) {
  if (nowMs() - g.agentCheckedAt > 3000) refreshAgent();
  const float bw = 120, tw = cw - 12 - bw - 24;
  const float h = rowHeight(g.agentText, tw, 54);
  const std::wstring old = g.agentOld.empty() ? L"" : L"most még a régi (" + g.agentOld + L") fut; a Windows rendszergazdai engedélyt kér hozzá";
  const float oldH = old.empty() ? 0 : rowHeight(old, tw, 54);
  if (old.empty()) group({x0, y, cw, h + 48}, {y + h});
  else group({x0, y, cw, oldH + h + 48}, {y + oldH, y + oldH + h});
  if (!old.empty()) {
    wrappedRow({x0, y, cw, oldH}, tw, L"Frissítés az új verzióra", old);
    button(B_AGENT_UPDATE, {x0 + cw - 12 - bw, std::floor(y + oldH / 2 - 12), bw, 24}, L"Frissítés", Style::Primary, false, Icon::Play, !g.agentBusy);
    y += oldH;
  }
  wrappedRow({x0, y, cw, h}, tw, L"Állandó elérés", g.agentText);
  button(B_AGENT, {x0 + cw - 12 - bw, std::floor(y + h / 2 - 12), bw, 24}, g.agentBusy ? L"Telepítés…" : g.agentOn ? L"Kikapcsolás" : L"Bekapcsolás",
         g.agentOn ? Style::Secondary : Style::Primary, false, Icon::Play, !g.agentBusy);
  wrappedRow({x0, y + h, cw, 48}, cw - 12 - 42 - 24, L"Kérés nélküli vezérlés", L"a párosított eszközeid kérdés nélkül irányíthatják");
  toggleSwitch(B_AGENT_UNATTENDED, {x0, y + h, cw, 48}, g.agentUnattended);
  y += h + 48 + 6;
  y += note(L"Bekapcsolva ez a gép a Windows-szal együtt elérhető, akkor is, ha az app nincs megnyitva (ikon a tálcán). Csak a párosított eszközeid nézhetik és irányíthatják, zárolt képernyőn senki.",
            x0 + 12, y, cw - 24, 11, cMuted);
  return y;
}

/** Gépeim: the account's computers – to control or to watch –, this one's being always available, and the account. */
float accountPane(float x0, float y, float cw) {
  const auto& list = g.account["computers"].isArray() ? g.account["computers"].items() : Json::Array{};
  const size_t n = std::min(list.size(), size_t(kMaxComputers));
  const float rowH = 46;
  group({x0, y, cw, rowH * float(std::max<size_t>(n, 1))});
  if (n == 0) rowTitle({x0, y, cw * 2, rowH}, L"Még nincs géped a fiókban.");
  for (size_t i = 0; i < n; i++) {
    const Json& c = list[i];
    Rect row{x0, y + rowH * float(i), cw, rowH};
    if (i > 0) rowLine(x0, row.y, cw);
    const bool own = c["id"].str() == g.account["computer"].str(""), online = c["online"].b(false), sharing = c["room"].isString();
    // a room to go in to: a control room asks for control at once (its yes is that computer's), the others are watched
    const std::string kind = c["kind"].str("");
    const bool control = panel::controlKind(kind);
    const std::wstring what = own || !sharing ? L"" : control ? L"Irányítás" : L"Megnézem";
    const float bw = 100, tw = cw - 30 - 12 - (what.empty() ? 0 : bw + 12);
    if (!g.measuring) {
      dot(x0 + 18, row.cy(), !online ? cFaint : sharing ? cOk : cMuted);
      C().text(toW(c["name"].str()) + (own ? L" (ez a gép)" : L""), {x0 + 30, row.cy() - 17, tw, 18}, 13, Regular, cText);
      C().text(computerState(c), {x0 + 30, row.cy() + 1, tw, 15}, 11, Regular, cMuted);
    }
    if (!what.empty()) button(B_COMPUTER0 + int(i), {x0 + cw - 12 - bw, row.y + 11, bw, 24}, what, control ? Style::Primary : Style::Secondary);
  }
  y += rowH * float(std::max<size_t>(n, 1)) + 6;
  y += note(toW(panel::computersNote()), x0 + 12, y, cw - 24, 11, cMuted) + 20;
  if (!g.measuring) C().text(L"Ennek a gépnek az állandó elérése", {x0 + 12, y, cw - 24, 18}, 13, Semibold, cText);
  y += 18 + 8;
  y = agentRows(x0, y, cw) + 20;
  group({x0, y, cw, 46});
  rowTitle({x0, y, cw, 46}, toW(g.account["user"].str()), g.account["totp"].b(false) ? L"belépve, kóddal is védve" : L"belépve");
  button(B_ACC_LOGOUT, {x0 + cw - 12 - 120, y + 11, 120, 24}, L"Kijelentkezés", Style::Secondary);
  y += 46;
  return errorText(g.accErr, "accErr", x0, y, cw);
}

/** The gate: nothing without an account – a new one, or signing in – except, for a guest, a temporary invitation. */
float gatePane(float x0, float y, float cw) {
  const float mid = x0 + cw / 2;
  if (g.accResuming) { // the sign-in kept from last time: while the server answers
    const std::wstring wait = g.accWait.empty() ? L"Belépés a fiókodba…" : g.accWait;
    if (!g.measuring) {
      const float tw = C().measure(wait, 13, Regular), x = std::floor(mid - (tw + 25) / 2);
      spinner(x + 8, y + 10, 7, cMuted);
      C().text(wait, {x + 25, y, tw + 4, 20}, 13, Regular, cText);
    }
    y += 20 + 16;
    button(B_GATE_OTHER, {std::floor(mid - 105), y, 210, 28}, L"Belépés másik fiókkal", Style::Secondary);
    y += 28;
  } else {
    const bool create = g.gateTab == 0, code = !create && g.accCodeNeeded;
    segmented({std::floor(mid - 165), y, 330, 28}, {{B_GATE_NEW, L"Fiók létrehozása"}, {B_GATE_HAVE, L"Van már fiókom"}}, g.gateTab, "gatepos", !g.accBusy);
    y += 28 + 18;
    const float rows = create || code ? 3.0f : 2.0f;
    group({x0, y, cw, 40 * rows});
    rowTitle({x0, y, cw, 40}, L"Felhasználónév");
    field(ID_ACC_USER, {x0 + cw - 12 - 220, y + 8, 220, 24});
    rowLine(x0, y + 40, cw);
    rowTitle({x0, y + 40, cw, 40}, L"Jelszó");
    field(ID_ACC_PASS, {x0 + cw - 12 - 220, y + 48, 220, 24});
    if (rows > 2) {
      rowLine(x0, y + 80, cw);
      rowTitle({x0, y + 80, cw, 40}, create ? L"Jelszó újra" : L"Hitelesítő kód");
      field(create ? ID_ACC_AGAIN : ID_ACC_CODE, {x0 + cw - 12 - 220, y + 88, 220, 24});
    }
    y += 40 * rows + 6;
    y += note(create ? L"A név 3–32 jel lehet: kis angol betű, szám, pont, kötőjel, aláhúzás."
              : code ? L"Írd be a kódot a hitelesítő alkalmazásból."
                     : L"Lépj be ugyanezzel a fiókkal a másik gépeiden is: így innen irányíthatod őket.",
              x0 + 12, y, cw - 24, 11, cMuted) + 20;
    button(B_ACC_LOGIN, {std::floor(mid - 115), y, 230, 28}, create ? (g.accBusy ? L"Létrehozás…" : L"Fiók létrehozása") : (g.accBusy ? L"Belépés…" : L"Belépés"), Style::Primary,
           false, Icon::Play, !g.accBusy);
    y += 28;
    y = errorText(g.accErr, "accErr", x0, y, cw);
  }
  y += 28;
  if (!g.measuring) C().text(L"Ideiglenes nézés", {x0 + 12, y, cw - 24, 18}, 13, Semibold, cText);
  y += 18 + 8;
  group({x0, y, cw, 44});
  field(ID_GUEST_LINK, {x0 + 12, y + 10, cw - 24 - 110, 24});
  button(B_GUEST, {x0 + cw - 12 - 100, y + 10, 100, 24}, L"Megnézem", Style::Secondary);
  y += 44 + 6;
  y += note(L"Fiók nélkül csak az nézhet, akinek a megosztó ideiglenes linket küldött. Irányítani ezzel nem lehet.", x0 + 12, y, cw - 24, 11, cMuted);
  return errorText(g.guestErr, "guestErr", x0, y, cw);
}

/** Home: the gate until there is an account, then the three tabs. */
float drawHome(float W, float) {
  Canvas& c = C();
  const bool in = g.account.isObject();
  float cw = kHomeW, x0 = std::floor((W - cw) / 2), y = kTopPad;
  // a new window (watching more at once) and the About window (the Mac has these in its menus)
  if (in) {
    button(B_NEW, {W - 10 - 30 - 4 - 30, 8, 30, 30}, L"", Style::Ghost, true, Icon::Plus);
    tip(B_NEW, L"Új ablak (Ctrl+N)");
  }
  button(B_ABOUT, {W - 10 - 30, 8, 30, 30}, L"", Style::Ghost, true, Icon::Info);
  tip(B_ABOUT, L"Névjegy");
  if (!in) {
    if (!g.measuring) c.appIcon({std::floor(W / 2 - 42), y, 84, 84});
    y += 84 + 12;
  }
  if (!g.measuring) c.text(kAppName, {x0, y, cw, 28}, 22, Bold, cWhite, Center);
  y += 28;
  if (kTestBuild) { // (where it goes is plain to see, and changed here)
    button(B_SERVER, {x0 + 40, y + 4, cw - 80, 24}, L"Kiszolgáló: " + widen(g.server), Style::Ghost, true, Icon::Link);
    tip(B_SERVER, L"Tesztváltozat – kattints a kiszolgáló átállításához");
    y += 28;
  }
  if (in) {
    y += 16;
    segmented({std::floor(W / 2 - 165), y, 330, 28}, {{B_TAB0, L"Megosztás"}, {B_TAB1, L"Nézés"}, {B_TAB2, L"Gépeim"}}, g.tab, "tabpos");
    y += 28 + 22;
  } else {
    y += 4;
    if (!g.measuring)
      c.text(g.accResuming ? L"Képernyőmegosztás hanggal, a lehető legkisebb késéssel." : L"Hozz létre fiókot, vagy lépj be. Utána eléred a gépeidet.",
             {x0 - kSide, y, cw + 2 * kSide, 18}, 13, Regular, cMuted, Center);
    y += 18 + 24;
  }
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
  g.paneDx = std::round((1 - pane) * ((in ? g.tab : g.gateTab) >= 1 ? 26.0f : -26.0f) + shake);
  c.pushAlpha(std::clamp(pane, 0.0f, 1.0f));
  if (!g.measuring) c.pushTranslate(g.paneDx, 0); // (measuring: no drawing, no target to move)
  y = !in ? gatePane(x0, y, cw) : g.tab == 0 ? sharePane(x0, y, cw) : g.tab == 1 ? watchPane(x0, y, cw) : accountPane(x0, y, cw);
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
  tip(B_PANEL_CLOSE, L"Kezelőpult bezárása (K)");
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

  // what is on and what is off
  static const std::map<std::string, Icon> icons = {{"remote", Icon::Monitor}, {"mouse", Icon::Mouse}, {"keyboard", Icon::Keyboard}, {"pad", Icon::Pad},
                                                    {"control", Icon::Shield}, {"picture", Icon::Picture}, {"sound", Icon::Volume}, {"access", Icon::User}};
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
    std::wstring sub = open ? L"Párosítás nyitva 2 percig: másold ki a linket, és a másik gépen nyisd meg, vagy illeszd be a Párosítás a géppel gombnál"
                     : g.injector && g.injector->refused() ? L"Rendszergazdai (UAC) ablakba távolról nem lehet írni"
                                                          : L"Csak a párosított eszközeid csatlakozhatnak";
    const float tw = cw - 12 - 150 - 24, rh = rowHeight(sub, tw, 50), by = std::floor(y + rh / 2 - 14);
    group({x0, y, cw, rh});
    wrappedRow({x0, y, cw, rh}, tw, g.controlBy.empty() ? L"Senki nem irányítja" : g.controlBy + L" irányítja", sub);
    if (!g.controlBy.empty()) button(B_TAKE_CONTROL, {x0 + cw - 12 - 150, by, 150, 28}, L"Irányítás vissza", Style::Danger);
    else button(B_PAIR, {x0 + cw - 12 - 150, by, 150, 28}, open ? L"Párosítás nyitva" : L"Eszköz párosítása", Style::Secondary, true, Icon::Plus, !open);
    y += rh + 22;
  } else {
    // watching rooms: temporary read-only invitations (a guest never controls this computer)
    const size_t n = g.invites.items().size();
    const bool fresh = A().now() - g.inviteCopiedAt < 2500;
    if (fresh && !g.measuring) A().keepGoing();
    std::wstring sub = fresh ? L"Az új meghívó linkje a vágólapon – küldd el. Csak most látható."
                     : n ? std::to_wstring(n) + L" érvényes meghívó" + (g.inviteOnly ? L" · csak meghívóval lehet belépni" : L"")
                         : L"Meghívó fiók nélküli vendégnek: csak nézhet, lejár, és bármikor visszavonható";
    const float tw = cw - 12 - 150 - 24, rh = rowHeight(sub, tw, 50);
    const Rect invite{x0 + cw - 12 - 150, std::floor(y + rh / 2 - 14), 150, 28};
    group({x0, y, cw, rh});
    wrappedRow({x0, y, cw, rh}, tw, L"Ideiglenes nézés", sub);
    g.controlRects[B_INVITE] = invite; // (its menu opens under it)
    button(B_INVITE, invite, fresh ? L"Kimásolva" : L"Meghívó…", fresh ? Style::Success : Style::Secondary, true, fresh ? Icon::Check : Icon::Plus, !g.roomLink.empty());
    y += rh + 22;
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
  Rect panel, leave, full, volume, mute, spatial, more, chat, control; // (0 wide: no room for it)
  float textLeft, textRight;
};

BarLayout barLayout(float W) {
  const float control = g.inRoom && !firstAction().id.empty() ? buttonWidth(toW(firstAction().label)) : 0;
  BarLayout b;
  // a narrow window: first the headphones, then the new window, then the volume's bar make way for the room's name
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
    if (control > 0) b.control = take(control, 8);
    b.textRight = right - 12;
    if (less == 3 || b.textRight - b.textLeft >= 170) return b;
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
    tip(B_PANEL, g.panelOpen ? L"Kezelőpult bezárása (K)" : L"Kezelőpult (K)");
    button(B_LEAVE, b.leave, L"Kilépés", Style::Danger);
    button(B_FULL, b.full, L"", Style::Ghost, true, Icon::FullScreen);
    tip(B_FULL, L"Teljes képernyő (F)");
    if (b.more.w > 0) {
      button(B_NEW, b.more, L"", Style::Ghost, true, Icon::Plus);
      tip(B_NEW, L"Új ablak – még egy szoba nézése (Ctrl+N)");
    }
    button(B_CHAT, b.chat, L"", g.chatOpen ? Style::Secondary : Style::Ghost, true, Icon::Chat);
    tip(B_CHAT, g.chatOpen ? L"Chat bezárása (C)" : L"Chat (C)");
    if (b.control.w > 0) { // (what the control panel's first button does)
      const panel::Action& a = firstAction();
      button(B_CONTROL, b.control, toW(a.label), actionStyle(a.id));
      tip(B_CONTROL, a.id == "pair" ? L"Ezt az eszközt párosítja a géppel (a gép tulajdonosa engedélyezi; a szoba linkjével)"
                                    : L"Vissza a saját gépedre bármikor: bal Ctrl + bal Alt");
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
    tip(B_MUTE, g.muted ? L"Hang vissza (M)" : L"Némítás (M)");
    if (b.spatial.w > 0) {
      button(B_SPATIAL, b.spatial, L"", g.spatial ? Style::Secondary : Style::Ghost, true, Icon::Headphones);
      tip(B_SPATIAL, g.spatial ? L"Térhatású hang kikapcsolása (H)" : L"Térhatású hang fejhallgatóhoz (H)");
    }
    dot(b.textLeft + 4, barH / 2, g.picture ? cOk : cWarn);
    std::wstring head = L"Szoba: " + g.roomCode;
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

void updateChildren();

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
  stopCapture(panel::Stop::Button); // (its keys are not for the other computer)
  updateChildren(); // (the text boxes would show over it)
  SetFocus(g.wnd);
  InvalidateRect(g.wnd, nullptr, FALSE);
}

enum class Typed { Number, Text, Secret };

/** A question with a text box: `done` gets what was typed, on OK; `otherwise` (if any) on cancel. */
void askText(const std::wstring& title, const std::wstring& text, const std::wstring& ok, Typed kind, const wchar_t* cue, const std::wstring& initial,
             std::function<void(const std::wstring&)> done, std::function<void()> otherwise = nullptr) {
  ask(title, text, ok, L"Mégse", false, [done] {
    const std::wstring typed = std::move(g.modal.typed);
    g.modal.typed.clear();
    done(typed);
  });
  g.modal.cancelAction = std::move(otherwise);
  g.modal.input = true;
  const LONG_PTR style = GetWindowLongPtrW(g.modalEdit, GWL_STYLE) & ~LONG_PTR(ES_NUMBER);
  SetWindowLongPtrW(g.modalEdit, GWL_STYLE, kind == Typed::Number ? style | ES_NUMBER : style);
  SendMessageW(g.modalEdit, EM_SETPASSWORDCHAR, kind == Typed::Secret ? 0x25CF : 0, 0);
  SendMessageW(g.modalEdit, EM_LIMITTEXT, kind == Typed::Number ? 12 : 300, 0);
  SendMessageW(g.modalEdit, EM_SETCUEBANNER, TRUE, LPARAM(cue ? cue : L""));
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
    g.modal.typed = confirmed ? getText(g.modalEdit) : L"";
    SetWindowTextW(g.modalEdit, L"");
    SetFocus(g.wnd);
  }
  updateChildren(); // (the text boxes under it are back)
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
 *  of a new one was lost now and then, and a black box stayed there; its WM_PAINT, like a timer, gets no turn while the app's
 *  window moves something: until then it told what it had told before.) */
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

/** Up for six seconds, then out over half a second: asked by its timer, and by paint() (see showOver). */
void fadeOver(Over& o) {
  const double t = nowMs() - o.shownAt;
  if (o.shownAt == 0 || t < 6000) return;
  if (t < 6500) updateOver(o, nullptr, 1 - (t - 6000) / 500);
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
  const bool home = g.screen == Screen::Home && !g.transitioning && !g.modal.open, in = g.account.isObject();
  placeChild(ID_CODE, g.code, home && in && g.tab == 1);
  const bool form = home && !in && !g.accResuming;
  placeChild(ID_ACC_USER, g.accUser, form);
  placeChild(ID_ACC_PASS, g.accPass, form);
  placeChild(ID_ACC_AGAIN, g.accAgain, form && g.gateTab == 0);
  placeChild(ID_ACC_CODE, g.accCode, form && g.gateTab == 1 && g.accCodeNeeded);
  placeChild(ID_GUEST_LINK, g.guestLink, home && !in);
  bool chat = !g.transitioning && !g.modal.open && (g.screen == Screen::Hosting || (g.screen == Screen::Viewing && g.chatOpen));
  placeChild(ID_CHAT, g.chatEdit, chat);
  placeChild(ID_NAME, g.nameEdit, chat);
  placeChild(ID_MODAL_EDIT, g.modalEdit, g.modal.open && g.modal.input);
  // (the window only once a frame is on it: before that a new swap chain shows whatever was there)
  bool video = g.screen == Screen::Viewing && g.picture && !g.transitioning && g.player && g.player->hasPicture();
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
  if ((IsWindowVisible(g.video) != FALSE) != video) ShowWindow(g.video, video ? SW_SHOWNA : SW_HIDE);
  placeFrame();
}

/* ------------------------------------------------ painting */

void paint() {
  Canvas& c = C();
  if (!c.begin(g.wnd, float(g.dpi))) return;
  A().frame(nowMs());
  g.hits.clear();
  g.tips.clear();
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
  fadeOver(g.pop);
  fadeOver(g.note);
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

/** Megosztás, Nézés or Gépeim on the home screen. */
void setTab(int tab) {
  if (tab == g.tab) return;
  if (g.screen == Screen::Home) stopLocalMouse();
  g.tab = tab;
  saveDword(L"Tab", DWORD(tab));
  A().set("pane", 0);
  g.hover = ID_NONE;
  relayout();
  updateChildren();
  if (g.account.isObject()) SetFocus(tab == 1 ? g.code : g.wnd);
}

/** The gate's text box to type in next. */
void focusGate() {
  if (g.screen != Screen::Home || g.account.isObject() || g.accResuming || g.modal.open) return;
  SetFocus(g.accCodeNeeded ? g.accCode : GetWindowTextLengthW(g.accUser) == 0 ? g.accUser : g.accPass);
}

/** The gate's two ways in: 0 a new account, 1 signing in. */
void setGateTab(int tab) {
  if (tab == g.gateTab || g.accBusy) return;
  g.gateTab = tab;
  g.accCodeNeeded = false;
  g.accErr.clear();
  g.cues[ID_ACC_PASS] = tab == 0 ? L"legalább 10 karakter" : L"jelszó";
  SendMessageW(g.accPass, EM_SETCUEBANNER, TRUE, LPARAM(g.cues[ID_ACC_PASS].c_str()));
  A().set("pane", 0);
  g.hover = ID_NONE;
  relayout();
  updateChildren();
  focusGate();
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
    if (inv["session"].b(false)) wcscpy_s(until, L"a megosztás végéig");
    else wcsftime(until, 48, L"%m.%d. %H:%M-ig", &lt);
    std::wstring label = inv["label"].str("").empty() ? L"meghívó" : toW(inv["label"].str(""));
    std::wstring left = inv["uses"].isNumber() ? L"még " + std::to_wstring(int(inv["uses"].num())) + L" belépés" : L"korlátlan";
    AppendMenuW(m, MF_STRING, kMenuRevoke0 + UINT(i), (L"Visszavonás: " + label + L" · " + until + L" · " + left + L" · " +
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
              Typed::Number, L"perc", loadString(L"InviteMinutes").empty() ? L"120" : loadString(L"InviteMinutes"), [k](const std::wstring& typed) {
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
  SetWindowTextW(g.wnd, what.empty() ? kAppName : (what + L" – " + kAppName).c_str());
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

/* ------------------------------------------------ sessions */

/* ------------------------------------------------ the room's chat (what it does) */

/** A note under the box to write in (too fast, not sent…); `lasting`: until the next one. */
void setChatNote(const std::wstring& text, bool lasting = false) {
  g.chatNote = text;
  g.chatNoteAt = lasting ? 0 : nowMs();
  relayout();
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

/** The last switch, over the top of the picture for a few seconds (only to read: the clicks go through it). */
void hideNote() { hideOver(g.note); }

void showNote() {
  if (IsIconic(g.wnd) || g.screen != Screen::Viewing) return;
  if (!g.note.wnd)
    g.note.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"SSNote", L"", WS_POPUP, 0, 0, 10, 10, g.wnd, nullptr, g.inst, nullptr);
  if (!g.note.wnd) return;
  const std::wstring title = toW(g.panelView.title), sub = toW(g.panelState.switchText());
  const panel::Tone tone = g.panelView.tone;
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
    const Color ink = toneColor(tone);
    c.fillRound({0, 0, W, H}, 16, rgb(0x1E1E23));
    c.strokeRound({0, 0, W, H}, 16, withAlpha(ink, 0.6f), 1);
    c.icon(tone == panel::Tone::Remote ? Icon::Monitor : Icon::Laptop, 28, H / 2, 24, ink, 1.9f);
    c.text(title, {50, 11, W - 70, th + 2}, 14, Semibold, ink, Left, false, true);
    c.text(sub, {50, 11 + th + 2, W - 70, H - th - 20}, 12, Regular, cText, Left, false, true);
  });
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

/** The code alone, as shown (without the link's key, or an invitation). */
std::string codeOnly(const std::string& room) { return room.substr(0, std::min(room.find('.'), room.find('~'))); }

/** The other computer's name, where the account's list knows it. */
std::string remoteKnown(const char* what) {
  const std::string code = codeOnly(g.watchRoom);
  if (g.account.isObject() && g.account["computers"].isArray() && !code.empty())
    for (const Json& c : g.account["computers"].items())
      if (c["room"].str("") == code) return c[what].str("");
  return "";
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
  in.sound = g.audioOut && !g.audioOut->status().empty();
  in.muted = g.muted || g.volume <= 0;
  in.unpaired = g.unpaired;
  in.control = g.viewControl;
  in.note = g.controlNote;
  in.capturing = g.capturing;
  in.mouseText = gaming ? "Nyers jel, gyorsítás nélkül" : "A mutató helye a képen";
  in.keyboardText = "Nyers jel";
  in.pad = g.padHere;
  in.remotePads = g.viewPads;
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
  animate();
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
  if (open && focus) SetFocus(g.chatEdit);
  else if (!open) SetFocus(g.wnd);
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
  stopCapture(panel::Stop::Left);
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
  // what the control panel told was this room's
  g.inRoom = g.guest = g.unpaired = g.pairWhenIn = g.accessAsked = false;
  g.guestUntil = 0;
  g.pictureText.clear();
  g.pictureDelay = -1;
  g.panelState.clear();
  g.noteSwitch = 0;
  g.panelScroll = g.panelScrollTarget = 0;
  hideNote();
  placeFrame();
}

void setError(std::wstring& where, const std::wstring& text, const char* animKey) {
  where = text;
  A().set(animKey, 0);
  relayout();
}

/* ------------------------------------------------ the account: the gate, Gépeim */

/** The app's own connection for the account (its sign-in, Gépeim): this computer is one of them. */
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
  const int run = ++g.accountRun;
  cb.event = [wnd, run](const Json& e) { PostMessageW(wnd, WM_ACCOUNT, WPARAM(run), LPARAM(new std::string(e.dump()))); };
  g.accountEngine.reset(new Engine(cfg, cb));
}

size_t tokenHash(const std::string& token) { return std::hash<std::string>{}(token); }

/** The sign-in kept (encrypted for this Windows user), if there is one: at the start, or when another window signed in. */
void resumeAccount() {
  std::string token = narrow(loadSecret(L"AccountToken").c_str());
  if (token.empty()) return;
  g.accToken = tokenHash(token);
  g.accResuming = true;
  startAccount();
  g.accountEngine->account(Json::object().set("t", "account-resume").set("token", token));
  SecureZeroMemory(token.data(), token.size());
}

void stopToHome();
void offerAgentUpdate();

/** Signed in, signed out, or the account's computers changed: home shows it, and what was waiting for it starts. */
void accountChanged(bool was, bool fresh) {
  const bool in = g.account.isObject(), opened = in && !was, closed = !in && was;
  if (opened) {
    for (HWND h : {g.accPass, g.accAgain, g.accCode}) SetWindowTextW(h, L"");
    g.accErr.clear();
    g.guestErr.clear();
    A().set("pane", 0);
    if (fresh) { // (just signed in: the account's computers)
      g.tab = 2;
      saveDword(L"Tab", 2);
    }
  }
  if (closed) {
    A().set("pane", 0);
    if (g.engine && !g.guest) stopToHome(); // (what the account opened ends with it; a guest's invitation does not)
  }
  relayout();
  updateChildren();
  updatePanel();
  if (opened && g.screen == Screen::Home && !g.modal.open) SetFocus(g.tab == 1 ? g.code : g.wnd);
  if (opened && g.afterSignIn) {
    std::function<void()> next = std::move(g.afterSignIn);
    g.afterSignIn = nullptr;
    next();
  }
  if (opened) offerAgentUpdate();
  animate();
}

/** Another account instead of the sign-in kept (its server may not even answer): that one is forgotten here. */
void dropKeptAccount() {
  ++g.accountRun;
  g.accountEngine.reset();
  g.accResuming = false;
  g.accWait.clear();
  g.accErr.clear();
  saveSecret(L"AccountToken", L"");
  setGateTab(1);
  accountChanged(false, false);
  focusGate();
}

/** Signing in, a new account: the server's answer comes as an event. */
void askAccount(const Json& m) {
  startAccount();
  g.accBusy = true;
  g.accErr.clear();
  g.accountEngine->account(m);
  relayout();
}

void gateError(const std::wstring& text, HWND box) {
  setError(g.accErr, text, "accErr");
  g.shakeAt = nowMs();
  SetFocus(box);
  SendMessageW(box, EM_SETSEL, 0, -1);
}

/** The gate's button: a new account, or signing in. */
void accountSubmit() {
  if (g.accBusy || g.accResuming) return;
  const bool create = g.gateTab == 0;
  std::wstring user = trimmed(getText(g.accUser)), password = getText(g.accPass);
  for (wchar_t& c : user)
    if (c >= L'A' && c <= L'Z') c = wchar_t(c - L'A' + L'a');
  const bool named = user.size() >= 3 && user.size() <= 32 && user.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789._-") == std::wstring::npos;
  if (user.empty()) return gateError(L"Add meg a felhasználónevet.", g.accUser);
  if (create && !named) return gateError(L"Ez a név így nem jó: 3–32 jel legyen, ékezet és szóköz nélkül.", g.accUser);
  if (password.empty()) return gateError(L"Add meg a jelszót.", g.accPass);
  if (create && password.size() < 10) return gateError(L"A jelszó legalább 10 karakter legyen.", g.accPass);
  if (create && password != getText(g.accAgain)) return gateError(L"A két jelszó nem egyezik.", g.accAgain);
  if (!create && g.accCodeNeeded && GetWindowTextLengthW(g.accCode) != 6) return gateError(L"A kód 6 számjegy a hitelesítő alkalmazásból.", g.accCode);
  SetWindowTextW(g.accUser, user.c_str());
  saveString(L"AccountUser", user);
  Json m = Json::object();
  m.set("t", create ? "account-register" : "account-login").set("user", narrow(user.c_str())).set("password", narrow(password.c_str())).set("label", "Windows – " + deviceIdentity().name);
  if (!create && g.accCodeNeeded) m.set("code", narrow(getText(g.accCode).c_str()));
  SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
  g.registration = create ? m : Json();
  g.serverPasswordTried = false;
  askAccount(m);
}

/** A server from before open registration: a new account there still takes its sharing password. */
void askServerPassword() {
  askText(L"Ehhez a szerverhez még jelszó kell",
          L"A szerver régebbi: új fiókot csak a megosztási jelszavával enged létrehozni. Ezt most egyszer kell megadnod, utána a fiókoddal lépsz be.", L"Fiók létrehozása", Typed::Secret,
          L"megosztási jelszó", L"", [](const std::wstring& typed) {
            if (!g.registration.isObject()) return;
            g.registration.set("hostPassword", narrow(typed.c_str()));
            askAccount(g.registration);
          }, [] { g.registration = Json(); });
}

std::wstring accountErrorText(const std::string& code, bool wrong, bool registering) {
  if (code == "account-auth") return L"Hibás felhasználónév vagy jelszó.";
  if (code == "account-code") return wrong ? L"Hibás kód. Nézd meg újra a hitelesítő alkalmazásban." : L"";
  if (code == "account-exists") return L"Ez a név már foglalt. Válassz másikat, vagy ha a tiéd, lépj be vele.";
  if (code == "account-bad") return L"A név 3–32 jel lehet (kis angol betű, szám, pont, kötőjel, aláhúzás), a jelszó legalább 10 karakter.";
  if (code == "register-closed") return L"Ezen a szerveren most nem lehet új fiókot létrehozni.";
  if (code == "rate") return registering ? L"Innen most nem hozható létre több fiók. Várj egy kicsit, és próbáld újra." : L"Túl sok próbálkozás. Várj egy kicsit, és próbáld újra.";
  if (code == "offline") return L"Nem érem el a szervert. Nézd meg az internetkapcsolatot.";
  if (code == "timeout") return L"A szerver nem válaszolt. Lehet, hogy még nem tud fiókokat kezelni (frissíteni kell).";
  if (code == "storage") return L"A szerver nem tudta elmenteni. Próbáld újra később.";
  if (code == "account-full") return registering ? L"A szerveren nincs több hely új fióknak." : L"A fiókban nincs több hely (túl sok gép vagy belépés).";
  return L"Nem sikerült (" + toW(code) + L").";
}

void onAccountEvent(const Json& e) {
  const std::string type = e["type"].str();
  const bool was = g.account.isObject();
  bool fresh = false;
  if (type == "status") { // (the server cannot be reached: said while the sign-in waits for it)
    if (!g.accResuming) return;
    g.accWait = toW(e["text"].str(""));
  } else if (type == "account") {
    fresh = g.accBusy && e["user"].isString();
    g.accBusy = g.accResuming = g.accCodeNeeded = false;
    g.accErr.clear();
    g.accWait.clear();
    g.registration = Json();
    if (e["user"].isString()) {
      if (e["token"].isString()) {
        saveSecret(L"AccountToken", widen(e["token"].str()));
        g.accToken = tokenHash(e["token"].str());
      }
      saveSecret(L"Password", L""); // (the sharing password from before the accounts: the sign-in stands for it)
      Json kept = Json::object();
      kept.set("user", e["user"]).set("computers", e["computers"]).set("computer", e["computer"]).set("totp", e["totp"]);
      g.account = kept; // (the token is not kept here: only encrypted)
      if (fresh)
        for (HWND h : otherWindows()) PostMessageW(h, WM_ACCOUNT_KEPT, 0, 0); // (their gates open too)
    } else {
      g.account = Json();
      const std::string kept = narrow(loadSecret(L"AccountToken").c_str());
      if (!kept.empty() && tokenHash(kept) != g.accToken) { // (signed in anew in another window meanwhile: this one goes on with that)
        resumeAccount();
        relayout();
        updateChildren();
        return;
      }
      saveSecret(L"AccountToken", L"");
      setGateTab(1);
      const std::string why = e["reason"].str("");
      g.accErr = why == "expired" ? L"A belépésed lejárt vagy visszavonták. Lépj be újra."
                 : why == "signed-out" ? L"A fiókodból mindenhol kijelentkeztél."
                                       : L"";
      A().set("accErr", 0);
    }
  } else if (type == "computers") {
    if (g.account.isObject()) g.account.set("computers", e["list"]);
  } else if (type == "account-error") {
    const std::string code = e["code"].str("");
    const bool wrong = e["wrong"].b(false), registering = g.registration.isObject();
    if (code == "offline" && g.accResuming) {
      g.accWait = L"Nem érem el a szervert. Újrapróbálom…"; // (the engine connects and resumes again by itself)
    } else if (code == "auth" && registering) {
      // a server from before open registration: with the password this app kept for it, else it is asked for
      std::string kept = g.serverPasswordTried ? "" : narrow(loadSecret(L"Password").c_str());
      g.serverPasswordTried = true;
      if (!kept.empty()) {
        Json again = g.registration;
        g.accountEngine->account(again.set("hostPassword", kept));
        SecureZeroMemory(kept.data(), kept.size());
        return;
      }
      g.accBusy = false;
      setError(g.accErr, g.registration["hostPassword"].isString() ? L"Hibás megosztási jelszó." : L"", "accErr");
      askServerPassword();
      return;
    } else {
      g.accBusy = g.accResuming = false;
      g.registration = Json();
      g.accCodeNeeded = g.accCodeNeeded || (code == "account-code" && !wrong);
      setError(g.accErr, accountErrorText(code, wrong, registering), "accErr");
      if (code == "account-auth" || wrong) g.shakeAt = nowMs();
      accountChanged(was, false);
      focusGate();
      return;
    }
  }
  accountChanged(was, fresh);
  if (type == "account" && !g.account.isObject()) focusGate();
}

/* ------------------------------------------------ sharing, watching */

/** Sharing, as the account that is signed in; `resumeCode` / `resumeToken`: going back into that room (kept by the
 *  server for its sharer: the same code and link). */
void startSharing(std::string resumeCode = "", std::string resumeToken = "") {
  if (!g.account.isObject()) return; // (the gate)
  if (g.monitor < 0 || g.monitor >= int(g.monitors.size())) {
    if (!resumeCode.empty()) forgetSaved();
    setError(g.shareErr, L"Nem találok képernyőt.", "shareErr");
    return;
  }
  saveDword(L"Quality4", DWORD(g.quality));
  saveDword(L"Lossless", g.lossless);
  saveDword(L"Monitor", DWORD(g.monitor));
  saveDword(L"Audio", g.audio);
  saveDword(L"Permanent", g.permanent);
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
  // the room is the account's – this computer's, listed in Gépeim with it
  cfg.accountToken = narrow(loadSecret(L"AccountToken").c_str());
  const DeviceIdentity self = deviceIdentity();
  cfg.computerId = base64Encode(self.key.pub.data(), 32);
  cfg.computerName = self.name;
  cfg.computerOs = "windows";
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
  g.engine->setRoomOptions(g.permanent, ""); // (no entry password, and the one from before goes: accounts and invitations now)
  g.engine->host("", resumeAt, resumeWith);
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

void startWatching(std::string code) { // (a copy: ending the session before may change where it came from)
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
  g.guest = code.find('~') != std::string::npos;
  g.viewInfo.clear();
  g.panelOpen = false; // (the kind of the room decides: joined)
  g.chatOpen = loadDword(L"ChatOpen", 1) != 0;
  setTitle(L"Szoba " + g.roomCode);
  resetChat();
  show(Screen::Viewing);
  updatePanel();
  engine->setName(narrow(loadString(L"ChatName").c_str()));
  engine->join(code);
}

/** A guest, without an account: only with a temporary invitation. */
void watchAsGuest() {
  const std::string room = parseCode(getText(g.guestLink));
  if (room.find('~') != std::string::npos) return startWatching(room);
  setError(g.guestErr, room.size() < 4 ? L"Illeszd be a teljes linket, amit a megosztótól kaptál."
                                       : L"Ez nem ideiglenes meghívó. Szobakóddal vagy sima linkkel csak fiókkal lehet nézni.", "guestErr");
  g.shakeAt = nowMs();
  SetFocus(g.guestLink);
}

void toggleFullscreen();

void stopToHome() {
  if (g.fullscreen) toggleFullscreen();
  forgetSaved();
  endSession();
  setTitle(L"");
  show(Screen::Home);
}

/** Home, with what went wrong under the field it is about. */
void homeWith(const std::wstring& text) {
  stopToHome();
  if (g.account.isObject()) {
    setTab(1);
    setError(g.joinErr, text, "joinErr");
  } else {
    setError(g.guestErr, text, "guestErr");
  }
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
    if (!g.account.isObject() && (r.host || r.code.find('~') == std::string::npos)) continue;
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
  updatePanel();
  tick(); // (the bar tells it too: now, not at the next second)
  relayout();
}

void stopCapture(panel::Stop why) {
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
  g.panelState.stopping(why);
  updatePanel();
  tick();
  relayout();
}

/** Pairing proves both sides with the room's link: in with the code alone (from Gépeim), it is asked for. */
void pairHere() {
  if (g.watchRoom.find('.') != std::string::npos) return g.engine->requestPairing();
  askText(L"Párosítás a másik géppel",
          toW(panel::pairingHelp(remoteKnown("os"))), L"Párosítás", Typed::Text, L"a szoba teljes linkje", L"", [](const std::wstring& typed) {
            const std::string room = parseCode(typed);
            if (room.find('.') == std::string::npos) {
              ask(L"Ehhez a teljes link kell", L"A szobakód önmagában nem elég. Másold ki a másik gépen a teljes linket, és azt illeszd be.", L"Rendben", L"", false, nullptr);
              return;
            }
            startWatching(room);
            g.pairWhenIn = true;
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
  if (!sure && !others.empty()) {
    ask(L"Kilépsz az appból?", L"A többi Zeylu-ablak is bezárul, és ami bennük fut, az véget ér. Egy futó megosztás szobája 10 percig megmarad.", L"Kilépés", L"Mégse", false,
        [] { quitApp(true); });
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

void tick();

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
    const bool refused = c == "account" || c == "auth"; // (auth: a server from before open registration)
    std::wstring text = refused       ? L"A szerver nem fogadta el a belépésedet. Jelentkezz ki a Gépeim lapon, majd lépj be újra."
                        : c == "rate" ? L"Túl sok próbálkozás, várj egy kicsit."
                        : c == "full" ? L"A szerver megtelt, próbáld később."
                                      : L"Nem érem el a szervert (" + toW(c) + L").";
    if (g.restoring && refused) text = L"A korábbi szoba közben bezárult. Indítsd újra a megosztást.";
    if (c == "storage") text = L"A szerver nem tudta menteni a szoba beállításait. A korábbi beállítások maradtak érvényben. Ellenőrizd a szerver adattárát.";
    else forgetSaved();
    endSession();
    setTitle(L"");
    show(Screen::Home);
    if (g.account.isObject()) setTab(0);
    setError(g.shareErr, text, "shareErr");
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
    stopToHome();
    if (g.account.isObject()) setTab(0);
    setError(g.shareErr, L"A szobát egy másik ablak vette át.", "shareErr");
  } else if (type == "view-state" && g.screen == Screen::Viewing) {
    const bool picture = e["picture"].b();
    if (!picture) g.overlayText = toW(e["text"].str());
    g.unpaired = e["unpaired"].b(false);
    if (!picture && g.picture) stopCapture(panel::Stop::Picture); // (nothing is pressed there unseen)
    g.picture = picture;
    updatePanel();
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
    g.overlayText = why == "insecure"    ? L"A párosításhoz a szoba teljes linkje kell. Nyomd meg újra a Párosítás gombot, és illeszd be."
                  : why == "closed"      ? L"A másik gépen most nincs nyitva a párosítás. Ott válaszd az Eszköz párosítása lehetőséget, majd itt kérd újra a párosítást."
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
      // why control was refused or ended (before the capture stops: the panel's log tells it)
      const std::string why = e["why"].str("");
      g.controlNote = why == "unsupported"          ? "Ezt a gépet nem lehet távolról vezérelni, csak nézni (régebbi Zeylu fut rajta)"
                    : why == "permission"           ? "A Mac tulajdonosa még nem adott Kisegítő hozzáférést a Zeylu alkalmazásnak (Rendszerbeállítások > Adatvédelem és biztonság), addig nem lehet vezérelni"
                    : why == "locked"               ? "A gép képernyője zárolva: amíg fel nem oldják, senki nem vezérelheti"
                    : why == "timeout"              ? "Az irányítási kérés lejárt. Próbáld újra."
                    : why == "busy"                 ? "Erről az eszközről már van függőben lévő irányítási kérés."
                    : g.viewControl == "denied"     ? "A gép tulajdonosa most nem engedte a vezérlést"
                    : g.viewControl == "granted"    ? ""
                                                    : g.controlNote;
      if (g.viewControl != "granted") stopCapture(panel::Stop::Taken);
      tick();
    }
    relayout();
  } else if (type == "joined") {
    const std::string kind = e["kind"].str("screen");
    const bool control = panel::controlKind(kind), first = !g.inRoom || panel::controlKind(g.viewKind) != control;
    if (g.viewKind != kind) stopCapture(panel::Stop::None);
    g.viewKind = kind;
    g.inRoom = true;
    g.guest = e["guest"].b(false);
    g.guestUntil = e["inviteExpires"].num(0);
    rememberRoom(e["code"].str(), false, "");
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
  } else if (type == "join-error" && e["code"].str() == "access") {
    // an older app's room with an entry password, or an invitation with a number code: asked here
    const bool invited = e["invite"].b(false), wrong = g.accessAsked;
    const int session = g.session;
    g.accessAsked = true;
    askText(wrong ? (invited ? L"Hibás kód" : L"Hibás jelszó") : invited ? L"A meghívóhoz kód tartozik" : L"A szobához jelszó tartozik",
            invited ? L"Írd be a számkódot, amit a megosztótól kaptál." : L"Írd be a jelszót, amit a megosztótól kaptál.", L"Belépés", invited ? Typed::Number : Typed::Secret,
            invited ? L"számkód" : L"jelszó", L"",
            [session](const std::wstring& typed) { if (session == g.session && g.engine) g.engine->setAccess(narrow(typed.c_str())); },
            [session] { if (session == g.session) stopToHome(); });
  } else if (type == "join-error" && e["code"].str() == "invite") {
    // an invitation that is not good (any more), or a room that takes only those: not tried again
    homeWith(g.guest ? L"Ez a meghívó lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól." : L"Ebbe a szobába most csak ideiglenes meghívóval lehet belépni.");
  } else if (type == "join-error" && e["code"].str() == "account") {
    homeWith(L"A szerver nem fogadta el a belépésedet. Jelentkezz ki a Gépeim lapon, majd lépj be újra.");
  } else if (type == "join-error" && g.restoring && e["code"].str() == "notfound") {
    homeWith(L"A szoba (" + toW(codeOnly(g.savedCode)) + L"), amit néztél, közben bezárult.");
  } else if (type == "closed" && g.screen == Screen::Viewing) {
    stopCapture(panel::Stop::Picture);
    g.picture = false;
    updatePanel();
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
    // which computer is driven, first; how, and what else is on, is in the control panel
    if (g.capturing) s = "A távoli gépet irányítod · vissza: bal Ctrl + bal Alt · " + s;
    else if (g.viewControl == "granted" && g.picture) s = "Irányítás: kattints a képre · " + s;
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
}

void setMuted(bool muted) {
  g.muted = muted;
  if (g.audioOut) g.audioOut->setVolume(muted ? 0.0f : g.volume);
  updatePanel();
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
  if (bar.w <= 0) return; // (the window became too narrow for it)
  g.volume = std::clamp((x - bar.x) / bar.w, 0.0f, 1.0f);
  saveDword(L"Volume", DWORD(std::lround(g.volume * 100)));
  setMuted(false);
}

/** The website – a test build's is its own server's. */
void openSite(HWND over) { ShellExecuteW(over, L"open", kTestBuild ? widen(g.server).c_str() : kSite, nullptr, nullptr, SW_SHOWNORMAL); }

/** (a test build) Another server: another account too, so the app starts anew with it. */
void askServer() {
  askText(L"Melyik kiszolgálóhoz csatlakozzon?", L"A saját tesztkiszolgálód címe, például 192.168.1.20:8080. Ott másik fiókod van, ezért a tesztváltozat újraindul, és be kell lépned.",
          L"Átállítás", Typed::Text, L"127.0.0.1:8080", widen(g.server), [](const std::wstring& typed) {
            const std::string to = serverAddress(narrow(typed.c_str()));
            if (to.empty()) {
              ask(L"Ez nem egy kiszolgáló címe", L"Így add meg: gépnév vagy IP-cím, utána kettőspont és a port. Például 192.168.1.20:8080.", L"OK", L"", false, nullptr);
              return;
            }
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
  animate();
}

void installUpdate(bool othersAsked = false) {
  if (g.updating || g.update.version.empty()) return;
  if (!othersAsked && !otherWindows().empty()) { // the new version replaces the program: the other windows close
    ask(L"Frissítés", L"A frissítéshez a többi Zeylu-ablak is bezárul – a bennük futó nézés vagy megosztás véget ér.", L"Frissítés", L"Mégse", false, [] {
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
  g.about = CreateWindowExW(WS_EX_DLGMODALFRAME, L"SSAbout", L"A Zeylu névjegye", style, x, std::max<int>(int(owner.top), y), w, h, g.wnd, nullptr, g.inst, nullptr);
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
        else if (id == B_SITE) openSite(h);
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

/** The service set up – or its copy replaced by this version –, or removed: as an administrator (UAC asks). */
void agentSetup(bool install) {
  g.agentBusy = true;
  relayout();
  HWND wnd = g.wnd;
  std::thread([wnd, install] {
    PostMessageW(wnd, WM_AGENT_SETUP, WPARAM(svc::elevated(install ? L"--install-service" : L"--uninstall-service")), install ? 1 : 0);
  }).detach();
}

void askAgentUpdate(const std::wstring& old) {
  ask(L"Az állandó elérést is frissítsem?",
      L"Az app már az új verzió, de amin át ezt a gépet a többi eszközödről mindig eléred, az még a régi (" + old +
          L"). A cseréjéhez a Windows rendszergazdai engedélyt kér: ezt a gép előtt ülve tudod megadni. Később a Gépeim lapon is megteheted.",
      L"Frissítés", L"Később", false, [] {
        setTab(2);
        agentSetup(true);
      });
}

/** Once after an update of the app: what keeps this computer available is still the earlier version (olderAgent) –
 *  asked, not only shown under Gépeim, or the other devices would go on reaching the old one. */
void offerAgentUpdate() {
  if (g.shots || g.screen != Screen::Home || g.modal.open || g.agentBusy || loadDword(L"AgentEnabled", 0) == 0) return;
  if (loadString(L"AgentAsked") == kVersion || svc::query() == svc::State::NotInstalled) return;
  const std::wstring old = olderAgent();
  if (old.empty()) return;
  saveString(L"AgentAsked", kVersion);
  askAgentUpdate(old);
}

/** Bekapcsolás: the service (set up once, as an administrator: UAC asks), then on for this user. */
void agentTurnOn() {
  auto on = [] {
    saveDword(L"AgentEnabled", 1);
    svc::kick();
    g.agentCheckedAt = 0;
    relayout();
  };
  if (svc::query() == svc::State::Running && olderAgent().empty()) return on();
  ask(L"Bekapcsolod az állandó elérést?",
      L"A gép a Windows-szal együtt elérhető lesz a fiókod többi gépéről, az app megnyitása nélkül is. Ehhez egy háttérszolgáltatás kell (Zeylu – állandó elérés), "
      L"amit a Windows rendszergazdai engedéllyel telepít. Bármikor kikapcsolhatod itt vagy a tálcaikonon.",
      L"Telepítés", L"Mégse", false, [] { agentSetup(true); });
}

void agentTurnOff() {
  saveDword(L"AgentEnabled", 0);
  if (HWND a = FindWindowW(kAgentClass, nullptr)) PostMessageW(a, WM_CLOSE, 0, 0);
  g.agentCheckedAt = 0;
  relayout();
  if (svc::query() == svc::State::NotInstalled) return;
  ask(L"Kikapcsolva", L"Ez a gép most már csak akkor érhető el, amikor megosztasz. A háttérszolgáltatást is eltávolítsam? (Ehhez a Windows rendszergazdai engedélyt kér.)",
      L"Eltávolítás", L"Maradjon", false, [] { agentSetup(false); });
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
    case B_ACC_LOGIN: accountSubmit(); break;
    case B_GATE_NEW: setGateTab(0); break;
    case B_GATE_HAVE: setGateTab(1); break;
    case B_GATE_OTHER: dropKeptAccount(); break;
    case B_GUEST: watchAsGuest(); break;
    case B_AGENT: g.agentOn ? agentTurnOff() : agentTurnOn(); break;
    case B_AGENT_UPDATE: agentSetup(true); break;
    case B_AGENT_UNATTENDED:
      g.agentUnattended = !g.agentUnattended;
      saveDword(L"AgentUnattended", g.agentUnattended);
      if (HWND a = FindWindowW(kAgentClass, nullptr)) PostMessageW(a, WM_AGENT_RELOAD, 0, 0); // (it starts again with it)
      break;
    case B_ACC_LOGOUT:
      ask(L"Kijelentkezel a fiókból?", L"Amíg újra be nem lépsz, innen nem oszthatsz meg, nem nézhetsz és nem irányíthatsz semmit. Ami most fut, az véget ér.", L"Kijelentkezés", L"Mégse", false,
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
    case B_CONTROL: panelAction(firstAction().id); break;
    case B_PANEL_MAIN: panelAction(g.panelView.main.id); break;
    case B_PANEL_SECOND: panelAction(g.panelView.second.id); break;
    case B_PANEL: setPanelOpen(!g.panelOpen); break;
    case B_PANEL_CLOSE: setPanelOpen(false); break;
    case B_PANEL_LEAVE: stopToHome(); break;
    case B_QUIT: quitApp(); break;
    case B_MODAL_OK: closeModal(true); break;
    case B_MODAL_CANCEL: closeModal(false); break;
    case B_FULL: toggleFullscreen(); break;
    case B_LEAVE: stopToHome(); break;
    case B_MUTE: setMuted(!g.muted); break;
    case B_SPATIAL: setSpatial(!g.spatial); break;
    case B_UPDATE: installUpdate(); break;
    case B_CHECK: checkUpdatesNow(); break;
    case B_SERVER: askServer(); break;
    case B_SITE: openSite(g.wnd); break;
    default:
      if (id >= B_COMPUTER0 && id < B_COMPUTER0 + kMaxComputers && g.account.isObject()) {
        const Json& list = g.account["computers"];
        const size_t i = size_t(id - B_COMPUTER0);
        if (list.isArray() && i < list.items().size() && list.items()[i]["room"].isString()) {
          // a computer to control: asked for at once (its yes is that computer's); the others are watched
          const bool control = panel::controlKind(list.items()[i]["kind"].str(""));
          startWatching(list.items()[i]["room"].str());
          if (control && g.engine) g.engine->requestControl(true);
        }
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
    case WM_LBUTTONDBLCLK:
      if (!g.capturing) toggleFullscreen(); // (driven, the double click is the other computer's)
      return 0;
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
  if (msg == WM_GETDLGCODE) { // (Enter and Escape are for the box: IsDialogMessage would take them)
    const MSG* m = reinterpret_cast<const MSG*>(lp);
    const LRESULT code = DefSubclassProc(h, msg, wp, lp);
    return m && m->message == WM_KEYDOWN && (m->wParam == VK_RETURN || m->wParam == VK_ESCAPE) ? code | DLGC_WANTMESSAGE : code;
  }
  if (msg == WM_KEYDOWN && wp == VK_RETURN) {
    switch (int(id)) {
      case ID_CODE: startWatching(parseCode(getText(g.code))); break;
      case ID_CHAT: sendChat(); break;
      case ID_NAME: SetFocus(g.chatEdit); break; // (keeps the name: it loses the focus)
      case ID_MODAL_EDIT: closeModal(true); break;
      case ID_ACC_USER: SetFocus(g.accPass); break;
      case ID_ACC_PASS: if (g.gateTab == 0) SetFocus(g.accAgain); else accountSubmit(); break;
      case ID_ACC_AGAIN:
      case ID_ACC_CODE: accountSubmit(); break;
      case ID_GUEST_LINK: watchAsGuest(); break;
    }
    return 0;
  }
  if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
    if (int(id) == ID_MODAL_EDIT) closeModal(false);
    else if (int(id) == ID_CHAT || int(id) == ID_NAME) SetFocus(g.wnd); // back to the picture's keys (F, M, S, C, K)
    return 0;
  }
  if (msg == WM_CHAR && (wp == VK_RETURN || wp == 10 || wp == VK_ESCAPE)) return 0; // no beep
  if (msg == WM_KILLFOCUS && int(id) == ID_NAME) commitName();
  if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
    if (msg == WM_SETFOCUS) {
      g.focus = int(id);
      stopCapture(panel::Stop::Button); // (what is typed here is not for the other computer)
    } else if (g.focus == int(id)) {
      g.focus = ID_NONE;
    }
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
  if (cue) {
    g.cues[id] = cue;
    SendMessageW(h, EM_SETCUEBANNER, TRUE, LPARAM(g.cues[id].c_str()));
  }
  SetWindowSubclass(h, editProc, UINT_PTR(id), 0);
  return h;
}

void makeEditFont() {
  HFONT old = g.editFont;
  g.editFont = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                           L"Segoe UI");
  for (HWND h : {g.code, g.chatEdit, g.nameEdit, g.modalEdit, g.accUser, g.accPass, g.accAgain, g.accCode, g.guestLink})
    if (h) SendMessageW(h, WM_SETFONT, WPARAM(g.editFont), TRUE);
  if (old) DeleteObject(old);
  g.placed.clear();
}

void createControls() {
  makeEditFont();
  g.fieldBrush = CreateSolidBrush(kFieldGdi);
  // the Nézés tab keeps what was typed in it – after a restart too (the link holds the room's key: encrypted
  // for this Windows user)
  g.code = makeEdit(ID_CODE, 0, loadSecret(L"WatchCode"), L"abc123 vagy link");
  g.chatEdit = makeEdit(ID_CHAT, 0, L"", L"Üzenet…");
  SendMessageW(g.chatEdit, EM_LIMITTEXT, 500, 0);
  g.nameEdit = makeEdit(ID_NAME, 0, loadString(L"ChatName"), L"a neved a chatben");
  SendMessageW(g.nameEdit, EM_LIMITTEXT, 24, 0);
  // the gate: signing in where an account's name is known, else a new account
  g.gateTab = loadString(L"AccountUser").empty() ? 0 : 1;
  g.accUser = makeEdit(ID_ACC_USER, 0, loadString(L"AccountUser"), L"pl. anna");
  SendMessageW(g.accUser, EM_LIMITTEXT, 32, 0);
  g.accPass = makeEdit(ID_ACC_PASS, ES_PASSWORD, L"", g.gateTab == 0 ? L"legalább 10 karakter" : L"jelszó");
  SendMessageW(g.accPass, EM_LIMITTEXT, 128, 0);
  g.accAgain = makeEdit(ID_ACC_AGAIN, ES_PASSWORD, L"", L"még egyszer");
  SendMessageW(g.accAgain, EM_LIMITTEXT, 128, 0);
  g.accCode = makeEdit(ID_ACC_CODE, ES_NUMBER, L"", L"6 számjegy");
  SendMessageW(g.accCode, EM_LIMITTEXT, 6, 0);
  g.guestLink = makeEdit(ID_GUEST_LINK, 0, L"", L"ideiglenes meghívó linkje");
  g.modalEdit = makeEdit(ID_MODAL_EDIT, 0, L"", nullptr);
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
  g.tab = int(std::min<DWORD>(loadDword(L"Tab", 2), 2));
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
      if (!g.shots) resumeAccount();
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
      relayout();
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
      else forgetSaved();
      DestroyWindow(h);
      return 0;
    case WM_ACCOUNT_KEPT:
      if (!g.account.isObject() && !g.accBusy && !g.accResuming) {
        resumeAccount();
        relayout();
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
      else if (g.panelList.contains(dip(pt.x), dip(pt.y))) g.panelScrollTarget = std::max(0.0f, g.panelScrollTarget - d);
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
        stopCapture(panel::Stop::Window);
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
      if (int(wp) == g.accountRun) onAccountEvent(Json::parse(*text));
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
      if (wp) g.checking = false;
      if (u) {
        g.update = *u;
        g.updateNote = L"Új verzió érhető el.";
      } else {
        g.updateNote = wp == 2 ? L"Nem sikerült ellenőrizni. Próbáld újra." : L"Ez a legújabb verzió.";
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
        g.updateNote = L"A frissítés nem sikerült, ez a verzió maradt. Próbáld újra.";
        refreshAbout();
        animate();
      }
      return 0;
    case WM_COMMAND:
      // the Nézés tab's room: kept as it is typed (see createControls)
      if (HIWORD(wp) == EN_CHANGE && HWND(lp) == g.code) {
        saveSecret(L"WatchCode", getText(g.code));
        return 0;
      }
      if (HIWORD(wp) == EN_CHANGE && HWND(lp) == g.guestLink && !g.guestErr.empty()) {
        g.guestErr.clear();
        relayout();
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
        ask(L"Bezárod?", L"A szoba 10 percig megmarad, a nézők várnak benne: ha addig újra elindítod a Zeylu appot, ugyanott folytatódik a megosztás. "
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

/** A message to whom it belongs. The viewer's keys (F, S, M, H, C, K…) and a dialog's go to the window, whichever child
 *  has the focus – except what is typed into a text box. */
void dispatch(MSG& msg) {
  const bool ours = msg.hwnd == g.wnd || IsChild(g.wnd, msg.hwnd);
  if (msg.message == WM_KEYDOWN && ours) {
    const bool typing = g.modal.open ? g.modal.input && msg.hwnd == g.modalEdit : msg.hwnd == g.chatEdit || msg.hwnd == g.nameEdit;
    if (msg.wParam == 'N' && (GetKeyState(VK_CONTROL) & 0x8000) && !g.modal.open && !g.capturing && g.account.isObject()) {
      newWindow(); // Ctrl+N: another window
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
  while (nowMs() < end) { // (the clock checked after each message: while something moves, a paint is always due)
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
    HRESULT drawn = (h && h == g.about ? g.aboutCanvas : g.canvas).lastResult();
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

  // the gate: a new account
  SetForegroundWindow(g.wnd);
  snap(L"1-gate-new", g.wnd);
  check("signed out: only the gate", shown(B_ACC_LOGIN) && shown(B_GATE_HAVE) && shown(B_GUEST) && !shown(B_SHARE) && !shown(B_JOIN) && !shown(B_TAB0) && !shown(B_TAB1) &&
                                         !shown(B_TAB2) && !shown(B_NEW) && !IsWindowVisible(g.code));
  startSharing();
  check("signed out: no sharing", g.screen == Screen::Home && !g.engine);
  SetFocus(g.accUser);
  SetWindowTextW(g.accUser, L"");
  pressKeys({'A', 'N', 'N', 'A', VK_RETURN});
  check("the name typed, Enter goes to the password", getText(g.accUser) == L"anna" && GetFocus() == g.accPass);
  pressKeys({'R', 'O', 'V', 'I', 'D', VK_RETURN, VK_RETURN});
  check("a short password is refused here", !g.accErr.empty() && !g.accBusy && !g.accountEngine);
  snap(L"2-gate-error", g.wnd);
  SetWindowTextW(g.guestLink, L"x7k2pd");
  watchAsGuest();
  check("a guest needs an invitation", !g.guestErr.empty() && g.screen == Screen::Home && !g.engine);
  snap(L"2b-gate-guest-error", g.wnd);
  SetWindowTextW(g.guestLink, L"");
  // signing in, with the authenticator's code; the kept sign-in while the server does not answer
  setGateTab(1);
  SetWindowTextW(g.accPass, L"jelszo-12345");
  g.accCodeNeeded = true;
  relayout();
  updateChildren();
  snap(L"3-gate-code", g.wnd);
  g.accCodeNeeded = false;
  g.accResuming = true;
  g.accWait = L"Nem érem el a szervert. Újrapróbálom…";
  relayout();
  updateChildren();
  snap(L"3b-gate-wait", g.wnd);
  g.accResuming = false;
  g.accWait.clear();
  // signed in: the account's computers
  g.account = Json::parse(R"({"user":"anna","totp":true,"computer":"me","computers":[)"
                          R"({"id":"me","name":"DESKTOP-ANNA","os":"windows","online":true,"room":null,"kind":null},)"
                          R"({"id":"pc","name":"Irodai gép","os":"windows","online":true,"room":"x7k2pd","kind":"remote"},)"
                          R"({"id":"tv","name":"Nappali gép","os":"windows","online":true,"room":"h3m8ws","kind":"screen"},)"
                          R"({"id":"mac","name":"MacBook","os":"mac","online":false,"room":null,"kind":null}]})");
  accountChanged(false, true);
  snap(L"4-computers", g.wnd);
  check("signed in: the tabs, the computers", shown(B_TAB0) && shown(B_TAB1) && shown(B_NEW) && shown(B_ACC_LOGOUT) && !shown(B_COMPUTER0) && shown(B_COMPUTER0 + 1) &&
                                                 shown(B_COMPUTER0 + 2) && !shown(B_COMPUTER0 + 3) && !shown(B_ACC_LOGIN) && !shown(B_GUEST) && GetWindowTextLengthW(g.accPass) == 0);
  // always available, and the app was updated: the service's copy is still the earlier version
  g.agentOn = true;
  g.agentText = L"Elérhető a fiókod többi gépéről";
  g.agentOld.clear();
  g.agentCheckedAt = nowMs() + 1e9; // (not looked up on this machine)
  relayout();
  pumpFor(300);
  check("always available, this version: no word of an update", shown(B_AGENT) && !shown(B_AGENT_UPDATE));
  g.agentOld = L"2.2.100";
  relayout();
  snap(L"4b-computers-agent-old", g.wnd);
  check("always available, still the earlier version: said, with a button to update it", shown(B_AGENT_UPDATE) && shown(B_AGENT) && shown(B_AGENT_UNATTENDED));
  askAgentUpdate(g.agentOld);
  snap(L"4c-question-agent-old", g.wnd);
  closeModal(false);
  g.agentOld.clear();
  g.agentCheckedAt = 0;
  relayout();
  // sharing, watching
  const bool wasLossless = g.lossless;
  const int wasKind = g.kind;
  setTab(0);
  snap(L"5-share", g.wnd);
  g.lossless = true; // the picture switch on: lossless, the quality list greyed out
  g.kind = 2;        // the remote desktop
  relayout();
  snap(L"5b-share-control", g.wnd);
  g.lossless = wasLossless;
  g.kind = wasKind;
  setError(g.shareErr, L"A szerver megtelt, próbáld később.", "shareErr");
  snap(L"5c-share-error", g.wnd);
  g.shareErr.clear();
  setTab(1);
  snap(L"6-watch", g.wnd);
  // sharing, with two viewers
  g.live = true;
  g.kind = 0;
  g.roomCode = L"x7k2pd";
  g.roomLink = std::string(kDefaultServer) + "/#x7k2pd";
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
  snap(L"7-hosting", g.wnd);
  check("sharing: the temporary viewing's menu has its place", shown(B_INVITE) && g.controlRects.count(B_INVITE) != 0);
  SetFocus(g.chatEdit);
  pressKeys({'S', 'Z', 'I', 'A', VK_RETURN});
  check("sharing: the chat typed, Enter sends it", getText(g.chatEdit) == L"szia" && !g.chatNote.empty()); // (no room here: said under the box)
  SetWindowTextW(g.chatEdit, L"");
  setChatNote(L"");
  ask(L"Befejezed a megosztást?", L"A nézőknél megáll a kép, és a szoba bezárul.", L"Befejezés", L"Mégse", true, nullptr);
  snap(L"7b-question", g.wnd);
  check("a question hides the text boxes", !IsWindowVisible(g.chatEdit) && shown(B_MODAL_OK) && !shown(B_STOP));
  closeModal(false);
  g.viewers = Json::array();
  g.statusKind.clear();
  g.statusText = L"Kapcsolódás a szerverhez…";
  relayout();
  snap(L"7c-hosting-empty", g.wnd);
  // this computer controlled: nobody yet, the pairing open; then somebody
  g.kind = 2;
  g.statusKind = "ok";
  g.statusText = L"Kapcsolódva.";
  g.pairingUntil = nowMs() + 120000;
  relayout();
  snap(L"7d-hosting-pairing", g.wnd);
  g.pairingUntil = 0;
  g.controlBy = L"MacBook";
  relayout();
  snap(L"7e-hosting-controlled", g.wnd);
  g.controlBy.clear();
  g.kind = wasKind;

  // watching: the control panel of a computer that can be controlled
  g.overlayText = L"Csatlakozás a szobához…";
  g.viewInfo = L"Várakozás a képre…";
  g.watchRoom = "x7k2pd";
  g.viewKind = "remote";
  g.chatOpen = false;
  show(Screen::Viewing);
  updatePanel();
  snap(L"8-viewing-joining", g.wnd);
  g.inRoom = true;
  g.picture = true;
  g.pictureText = "1920×1080 · 60 FPS · késés 9 ms · helyi hálózat";
  g.viewInfo = L"1920×1080 · 60 FPS · késés 9 ms · helyi hálózat · S: részletek";
  setPanelOpen(true);
  snap(L"9-panel-ask", g.wnd);
  check("in a control room: the panel, its buttons, the bar's", shown(B_PANEL_MAIN) && shown(B_CONTROL) && shown(B_PANEL_LEAVE) && shown(B_QUIT) && g.panelView.main.id == "ask");
  g.viewControl = "granted";
  updatePanel();
  snap(L"9b-panel-here", g.wnd);
  check("control given: the switch to the other computer", g.panelView.main.id == "start" && g.panelView.second.id == "give-up");
  g.capturing = true;
  updatePanel();
  const bool toldThere = overShows(g.note, cRemote) && !overShows(g.note, cOk);
  pumpFor(600);
  shootScreen(dir + L"\\9c-panel-there.png"); // (with the note over the picture)
  check("driven: the way back first, the note over the picture", g.panelView.main.id == "back" && shown(B_PANEL_MAIN) && shown(B_PANEL_SECOND) && toldThere);
  stopCapture(panel::Stop::Keys);
  check("back: the note tells it at once", overShows(g.note, cOk) && !overShows(g.note, cRemote));
  snap(L"9d-panel-back", g.wnd);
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
  // what is typed in the chat is not a shortcut of the viewer's; without a text box it is
  setChatOpen(true);
  g.panelOpen = true;
  updatePanel();
  SetFocus(g.chatEdit);
  const bool muted = g.muted;
  pressKeys({'F', 'M', 'S', 'K', 'C'});
  check("watching: the chat can be typed in", getText(g.chatEdit) == L"fmskc" && !g.fullscreen && g.muted == muted && g.panelOpen && g.chatOpen);
  SetWindowTextW(g.chatEdit, L"");
  pressKeys({VK_ESCAPE});
  check("Escape gives the keys back to the picture", GetFocus() == g.wnd);
  pressKeys({'K'});
  check("K closes the control panel", !g.panelOpen);
  // a computer not paired yet: its link is asked for
  setChatOpen(false);
  g.picture = false;
  g.unpaired = true;
  g.viewControl = "off";
  g.overlayText = L"Ezt az eszközt még nem párosították ezzel a géppel.";
  g.panelOpen = true;
  updatePanel();
  snap(L"10-panel-unpaired", g.wnd);
  check("not paired: the pairing first", g.panelView.main.id == "pair");
  pairHere();
  snap(L"10b-pairing-link", g.wnd);
  pressKeys({'X', '7', 'K', VK_RETURN});
  check("a dialog can be typed in, Enter says yes", g.modal.open && !g.modal.input && GetWindowTextLengthW(g.modalEdit) == 0);
  closeModal(false);
  // a guest, watching only; a game driven; a narrow window
  g.unpaired = false;
  g.picture = true;
  g.viewKind = "screen";
  g.guest = true;
  g.guestUntil = at + 45 * 60000;
  g.watchRoom = "h3m8ws~vendeg";
  updatePanel();
  snap(L"11-panel-guest", g.wnd);
  check("a guest only watches", g.panelView.main.id.empty() && !shown(B_CONTROL) && !shown(B_PANEL_MAIN));
  g.guest = false;
  g.guestUntil = 0;
  g.viewKind = "gaming";
  g.viewControl = "granted";
  g.watchRoom = "x7k2pd";
  updatePanel();
  SetWindowPos(g.wnd, nullptr, 0, 0, px(660), px(520), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  snap(L"12-narrow", g.wnd);
  SetWindowPos(g.wnd, nullptr, 0, 0, px(1000), px(620), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  g.panelOpen = false;
  // the chat beside the picture, and over it while it is closed
  for (ChatLine& m : g.chat) m.mine = false;
  said("v3", "Cili", "Ez már a nézők chatje – itt is látszik, ki mit írt.", true, 0);
  setChatOpen(true, false);
  snap(L"13-viewing-chat", g.wnd);
  setChatOpen(false);
  g.unread = 2;
  leaveApp();
  showPop(g.chat.back());
  check("another window active: a new message shows over the picture at once", overShows(g.pop, cText));
  snap(L"13b-viewing-chat-closed", g.wnd);
  shootScreen(dir + L"\\13c-chat-bubble.png"); // (with the message over the picture)
  hidePop();
  g.unread = 0;
  g.chat.clear();
  g.picture = false;
  // signed out meanwhile: the gate again
  g.account = Json();
  show(Screen::Home);
  accountChanged(true, false);
  pumpFor(400);
  check("signed out again: only the gate", shown(B_ACC_LOGIN) && !shown(B_TAB0) && !shown(B_SHARE));
  showAbout();
  snap(L"14-about", g.about);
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
  startCapture();
  const bool captured = g.capturing, barThere = barSays(L"A távoli gépet irányítod"), noteThere = overShows(g.note, cRemote);
  const int atOnce = framedEdges();
  pumpFor(700);
  const int during = framedEdges();
  shootScreen(dir + L"\\watch-panel-there.png");
  stopCapture(panel::Stop::Button);
  const bool barBack = barSays(L"Irányítás: kattints a képre"), noteBack = overShows(g.note, cOk) && !overShows(g.note, cRemote);
  pumpFor(300);
  const int after = framedEdges();
  shootScreen(dir + L"\\watch-panel-back.png");
  const bool paneled = captured && before == 0 && atOnce == 4 && during == 4 && after == 0 && barThere && barBack && noteThere && noteBack;
  VideoPlayer::Stats st = g.player ? g.player->stats() : VideoPlayer::Stats{};
  char report[500];
  std::snprintf(report, sizeof report,
                "picture %d, shown %d, grabbed %d, bright %.3f, bars %d/6, chat %d, typed %d, driven %d with the frame at %d/%d/%d/%d edges, the bar %d/%d and the note %d/%d telling it at once, %dx%d, %.0f FPS, decoding %s, latency %.1f ms\n",
                g.picture ? 1 : 0, pictured ? 1 : 0, grabbed ? 1 : 0, share, bars, chatted ? 1 : 0, typed ? 1 : 0, captured ? 1 : 0, before, atOnce, during, after, barThere ? 1 : 0, barBack ? 1 : 0, noteThere ? 1 : 0, noteBack ? 1 : 0, st.width, st.height, st.fps,
                st.hardware ? "GPU" : "CPU", st.latencyMs);
  if (FILE* f = _wfopen((dir + L"\\ui-watch.txt").c_str(), L"w")) {
    std::fputs(report, f);
    std::fclose(f);
  }
  forgetSaved(); // (a test room: not one to go back into)
  endSession();
  DestroyWindow(g.wnd);
  return pictured && share > 0.3 && bars >= 5 && chatted && typed && paneled ? 0 : 1;
}

/* ------------------------------------------------ the always-available host (--agent)
 *
 * Started by the service (service.cpp) in the signed-in user's session, as that user, when they turned
 * "Állandó elérés" on (Gépeim): no window, an icon in the notification area that always shows what it is doing.
 * It shares the main screen as a remote desktop in the account's permanent room – this computer in Gépeim –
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

/** What it is doing: on the icon, in the app's Gépeim (AgentState) and, for CI, in the log. */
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
  if (kTestBuild && !agent.smoke) agent.server = serverToUse(); // (it may have been changed in the app, with the account)
  if (agent.token.empty()) {
    agentState(L"Szünetel: lépj be a Zeylu appban");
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
  // the owner chose (Gépeim) whether a paired device controls at once, or is asked for at this computer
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
  agentState(L"Szünetel: a belépésed lejárt – lépj be újra a Zeylu appban", L"Az állandó elérés szünetel: lépj be újra a Zeylu appban.");
  // (the app may have signed in anew meanwhile: that one stays, and the timer takes it up)
  if (!agent.smoke && narrow(loadSecret(L"AccountToken").c_str()) == agent.token) saveSecret(L"AccountToken", L"");
  agent.smokeToken.clear();
  SetTimer(agent.wnd, TIMER_AGENT_TOKEN, 30000, nullptr);
}

std::wstring agentOnline() {
  if (agent.locked) return L"Elérhető, a képernyő zárolva (most senki nem vezérelheti)";
  if (!agent.controlBy.empty()) return agent.controlBy + L" vezérli ezt a gépet";
  return L"Elérhető a fiókod többi gépéről";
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
    if (c == "auth" || c == "account") return agentSignedOut(); // (auth: a server from before open registration)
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
    int answer = MessageBoxW(nullptr, (who + L" szeretné irányítani ezt a gépet. Engeded?").c_str(), kAgentName, MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
    if (agent.engine) agent.engine->allowControl(e["id"].str(), answer == IDYES, e["prompt"].str());
  } else if (type == "control-locked") {
    agentLog(std::string("LOCKED ") + (e["locked"].b() ? "on" : "off"));
  }
}

void agentMenu() {
  HMENU m = CreatePopupMenu();
  AppendMenuW(m, MF_STRING | MF_GRAYED, 0, agent.state.c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kAgentMenuOpen, L"A Zeylu megnyitása");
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
    HANDLE one = CreateMutexW(nullptr, TRUE, SS_PICK(L"Local\\ScreeenAgent", L"Local\\ZeyluTesztAgent"));
    if (!one || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    if (loadDword(L"AgentEnabled", 0) == 0) return 0;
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
    std::fprintf(log, "COPY %s %s\n", runs.empty() ? "-" : narrow(runs.c_str()).c_str(), runs.empty() ? "none" : olderAgent().empty() ? "current" : "older");
    std::fclose(log);
    return 0;
  }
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
  HWND wnd = CreateWindowExW(0, kWindowClass, kAppName, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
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
  focusGate();
  if (!link.empty()) {
    const std::string code = parseCode(link);
    if (code.find('~') != std::string::npos) startWatching(code);
    else if (code.size() >= 4) g.afterSignIn = [code] { startWatching(code); };
  } else if (!restore.empty()) {
    SavedRoom r;
    r.code = parseCode(restore);
    auto back = [r] {
      saveRoom(r.code, false, "");
      restoreInto(r);
    };
    if (r.code.find('~') != std::string::npos) back();
    else if (r.code.size() >= 4) g.afterSignIn = back;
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
