// ZeyluFejlesztoi.exe – what the owner of the test computer sees of the development access, and switches there.
//   (nothing)              its window
//   --hatter               the same, started when the owner signs in: only the icon by the clock
//   --service <node.exe>   the runner as a Windows service, under an account of its own (Telepites.ps1 sets that up)
// While somebody is connected, the window has a button on the taskbar that says who. The tests that need this desktop
// (a real picture, sound, input) are started from here, as the owner, never as an administrator – and only while the
// owner has them switched on (rules.h: which). The owner's two files say the rest to the runner: desk\off, desk\stop.
#include "win.h"

#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <vector>

#include "rules.h"

using ss::Json;

static const wchar_t* kClass = L"ZeyluFejlesztoi";
static const wchar_t* kService = L"ZeyluDevRunner";
static const wchar_t* kName = L"Zeylu fejlesztői tesztgép";
static const ULONGLONG kTestsFor = 4ull * 3600 * 1000; // the desktop tests switch themselves off
static const UINT WM_TRAY = WM_APP + 1, WM_SHOW = WM_APP + 2;
enum { ID_ACCESS = 100, ID_TESTS, ID_STOP, ID_LOG, ID_OPEN, ID_QUIT };

/* ---- files ---- */

/** C:\ZeyluDev (this program is in its "program" folder, which only an administrator can change) */
static std::wstring root() {
  wchar_t path[MAX_PATH] = L"";
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring p = path;
  for (int i = 0; i < 2; i++) p.erase(p.find_last_of(L'\\'));
  return p;
}
static std::wstring state() { return root() + L"\\adat"; }
/** What the runner and the owner tell each other. */
static std::wstring shared(const wchar_t* name) { return state() + L"\\desk\\" + name; }
static bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

static bool readFile(const std::wstring& path, std::string& out, size_t limit = 1 << 20) {
  Handle f(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
  LARGE_INTEGER size{};
  if (!f || !GetFileSizeEx(f.h, &size) || size.QuadPart > LONGLONG(limit)) return false;
  out.resize(size_t(size.QuadPart));
  DWORD n = 0;
  return ReadFile(f.h, out.data(), DWORD(out.size()), &n, nullptr) && n == out.size();
}

/** Whole or not at all: whoever reads it never sees half of it. */
static bool writeFile(const std::wstring& path, const std::string& text) {
  const std::wstring fresh = path + L".uj";
  {
    Handle f(CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    DWORD n = 0;
    if (!f || !WriteFile(f.h, text.data(), DWORD(text.size()), &n, nullptr) || n != text.size()) return false;
  }
  return MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

static std::string sha256(HANDLE file) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  std::string out;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 && BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
    std::vector<UCHAR> buffer(1 << 20);
    UCHAR sum[32];
    DWORD n = 0;
    bool ok = true;
    while ((ok = ok && ReadFile(file, buffer.data(), DWORD(buffer.size()), &n, nullptr) != 0) && n) ok = BCryptHashData(hash, buffer.data(), n, 0) == 0;
    if (ok && BCryptFinishHash(hash, sum, sizeof sum, 0) == 0)
      for (UCHAR b : sum) for (int d : {b >> 4, b & 15}) out += "0123456789abcdef"[d];
  }
  if (hash) BCryptDestroyHash(hash);
  if (alg) BCryptCloseAlgorithmProvider(alg, 0);
  return out;
}

static std::string now() {
  SYSTEMTIME t;
  GetSystemTime(&t);
  char out[40];
  std::snprintf(out, sizeof out, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  return out;
}
static int utcOffset() {
  TIME_ZONE_INFORMATION z;
  const DWORD which = GetTimeZoneInformation(&z);
  return -(z.Bias + (which == TIME_ZONE_ID_DAYLIGHT ? z.DaylightBias : which == TIME_ZONE_ID_STANDARD ? z.StandardBias : 0));
}

/* ---- the runner as a service ---- */

static struct {
  SERVICE_STATUS_HANDLE handle = nullptr;
  SERVICE_STATUS now{};
  HANDLE stop = nullptr;
  std::wstring node;
} service;

static void tell(DWORD what, DWORD error = 0, DWORD wait = 0) {
  service.now.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  service.now.dwCurrentState = what;
  service.now.dwControlsAccepted = what == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
  service.now.dwWin32ExitCode = error ? ERROR_SERVICE_SPECIFIC_ERROR : NO_ERROR;
  service.now.dwServiceSpecificExitCode = error;
  service.now.dwWaitHint = wait;
  service.now.dwCheckPoint = what == SERVICE_RUNNING || what == SERVICE_STOPPED ? 0 : service.now.dwCheckPoint + 1;
  SetServiceStatus(service.handle, &service.now);
}

static DWORD WINAPI control(DWORD what, DWORD, void*, void*) {
  if (what == SERVICE_CONTROL_STOP || what == SERVICE_CONTROL_SHUTDOWN) {
    tell(SERVICE_STOP_PENDING, 0, 10000);
    SetEvent(service.stop);
  }
  return what == SERVICE_CONTROL_STOP || what == SERVICE_CONTROL_SHUTDOWN || what == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI serve(DWORD, wchar_t**) {
  service.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  service.handle = RegisterServiceCtrlHandlerExW(kService, control, nullptr);
  if (!service.handle) return;
  tell(SERVICE_START_PENDING, 0, 10000);
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  const std::wstring home = root(), data = state();
  SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
  Handle log(CreateFileW((data + L"\\szolgaltatas.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_ALWAYS, 0, nullptr));
  Handle in, keep; // (the runner stops when its input closes)
  HANDLE r = nullptr, w = nullptr;
  if (!log || !CreatePipe(&r, &w, &inherit, 0)) return tell(SERVICE_STOPPED, GetLastError());
  in = Handle(r);
  keep = Handle(w);
  SetHandleInformation(keep.h, HANDLE_FLAG_INHERIT, 0);
  SetEnvironmentVariableW(L"ZEYLU_SERVICE", L"1");
  const std::wstring line = L"\"" + service.node + L"\" \"" + home + L"\\program\\runner\\main.mjs\" daemon \"" + data + L"\" \"" + home + L"\\program\\policy.json\"";
  Child child = startChild(line, service.node.c_str(), data.c_str(), in.h, log.h, log.h, CREATE_NO_WINDOW);
  if (!child.process) return tell(SERVICE_STOPPED, child.error);
  in.close();
  tell(SERVICE_RUNNING);
  const HANDLE either[] = {service.stop, child.process.h};
  const bool asked = WaitForMultipleObjects(2, either, FALSE, INFINITE) == WAIT_OBJECT_0;
  keep.close();
  WaitForSingleObject(child.process.h, 9000);
  TerminateJobObject(child.job.h, 1);
  // (it ended by itself: said as a failure, so that Windows starts it again)
  tell(SERVICE_STOPPED, asked ? 0 : 1);
}

/** Is the runner there at all? */
static bool serviceRuns() {
  const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), s = manager ? OpenServiceW(manager, kService, SERVICE_QUERY_STATUS) : nullptr;
  SERVICE_STATUS st{};
  const bool runs = s && QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING;
  if (s) CloseServiceHandle(s);
  if (manager) CloseServiceHandle(manager);
  return runs;
}

/* ---- the owner's window ---- */

struct Running {
  desk::Request request;
  Child child;
  Handle program; // (held open: nobody puts another file in its place)
  ULONGLONG until = 0, force = 0;
};

static struct {
  HWND wnd = nullptr, access = nullptr, tests = nullptr, stop = nullptr, log = nullptr;
  HFONT font = nullptr, bold = nullptr, small_ = nullptr;
  UINT dpi = 96, taskbar = 0;
  bool hidden = true;    // (only the icon by the clock)
  bool byItself = false; // shown because somebody connected, not because the owner opened it
  bool locked = false, elevated = false, runs = false, on = true;
  ULONGLONG testsUntil = 0, beat = 0, looked = 0;
  std::string status, shownStatus, access_ = "on";
  desk::Shown shown;
  std::wstring clients; // who the owner was told of last
  std::unique_ptr<Running> running;
  std::set<std::string> handled;
  HICON icon = nullptr;
  COLORREF color = 0;
} g;

static int px(int dip) { return MulDiv(dip, int(g.dpi), 96); }
static bool testsOn() { return g.testsUntil > GetTickCount64() && g.on && !g.elevated; }

static bool isElevated() {
  HANDLE t = nullptr;
  TOKEN_ELEVATION e{};
  DWORD n = 0;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return true;
  Handle token(t);
  return !GetTokenInformation(t, TokenElevation, &e, sizeof e, &n) || e.TokenIsElevated;
}

static bool lockedNow() {
  WTSINFOEXW* info = nullptr;
  DWORD n = 0;
  bool locked = false;
  if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, reinterpret_cast<wchar_t**>(&info), &n) && info) {
    if (n >= sizeof *info && info->Level == 1) locked = info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
    WTSFreeMemory(info);
  }
  return locked;
}

static BOOL CALLBACK monitor(HMONITOR m, HDC, RECT*, LPARAM list) {
  MONITORINFOEXW info{};
  info.cbSize = sizeof info;
  DEVMODEW mode{};
  mode.dmSize = sizeof mode;
  UINT x = 96, y = 96;
  if (!GetMonitorInfoW(m, &info) || !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return TRUE;
  GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &x, &y);
  Json j = Json::object();
  j.set("name", narrow(info.szDevice)).set("width", mode.dmPelsWidth).set("height", mode.dmPelsHeight).set("hz", mode.dmDisplayFrequency).set("scale", int(x * 100 / 96)).set("primary", (info.dwFlags & MONITORINFOF_PRIMARY) != 0);
  reinterpret_cast<Json*>(list)->push(j);
  return TRUE;
}

/** Tells the runner what this desktop is good for (probe.mjs: an old word is no word). */
static void beat() {
  g.beat = GetTickCount64();
  DWORD id = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &id);
  Json monitors = Json::array(), session = Json::object(), j = Json::object();
  EnumDisplayMonitors(nullptr, nullptr, monitor, reinterpret_cast<LPARAM>(&monitors));
  session.set("id", id).set("kind", GetSystemMetrics(SM_REMOTESESSION) ? "rdp" : "console");
  j.set("at", now()).set("session", session).set("locked", g.locked).set("interactive", testsOn() && !g.locked).set("monitors", monitors).set("busy", g.running != nullptr);
  writeFile(shared(L"heartbeat.json"), j.dump());
}

/* ---- a test on this desktop ---- */

static void answer(const desk::Request& r, DWORD code, const std::string& refused) {
  Json j = Json::object();
  j.set("nonce", r.nonce).set("exitCode", refused.empty() ? double(code) : -1.0).set("at", now());
  if (!refused.empty()) j.set("refused", refused);
  writeFile(shared(L"out\\") + wide(r.runId) + L"\\done.json", j.dump());
}

/** What a test program gets of our environment: nothing that may be somebody's secret. */
static std::wstring environmentFor(const desk::Request& r, const std::wstring& out) {
  std::vector<std::wstring> list;
  for (const wchar_t* name : {L"APPDATA", L"ComSpec", L"LOCALAPPDATA", L"NUMBER_OF_PROCESSORS", L"PATHEXT", L"PROCESSOR_ARCHITECTURE", L"ProgramData", L"ProgramFiles", L"SystemDrive", L"SystemRoot", L"USERPROFILE", L"windir"}) {
    wchar_t value[1024];
    const DWORD n = GetEnvironmentVariableW(name, value, 1024);
    if (n && n < 1024) list.push_back(std::wstring(name) + L"=" + value);
  }
  wchar_t windows[MAX_PATH] = L"";
  GetWindowsDirectoryW(windows, MAX_PATH);
  list.push_back(std::wstring(L"PATH=") + windows + L"\\System32;" + windows);
  list.push_back(L"TEMP=" + out);
  list.push_back(L"TMP=" + out);
  list.push_back(L"ZEYLU_RUN_ID=" + wide(r.runId));
  std::sort(list.begin(), list.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
  std::wstring block;
  for (const std::wstring& s : list) block += s + L'\0';
  return block + L'\0';
}

static std::string startTest(const desk::Request& r) {
  if (g.elevated) return "az asztali segéd rendszergazdaként fut: lépj ki belőle, és indítsd el rendesen";
  if (!testsOn()) return "az asztali próbákat a gépen kikapcsolták";
  if (g.locked) return "az asztal zárolva van";
  const std::wstring program = wide(r.program), out = shared(L"out\\") + wide(r.runId);
  const DWORD kind = GetFileAttributesW(out.c_str());
  if (kind == INVALID_FILE_ATTRIBUTES || !(kind & FILE_ATTRIBUTE_DIRECTORY) || (kind & FILE_ATTRIBUTE_REPARSE_POINT)) return "nincs meg az eredmények mappája";
  auto run = std::make_unique<Running>();
  run->request = r;
  run->program = Handle(CreateFileW(program.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
  if (!run->program) return "a program nem nyitható meg: " + narrow(errorText(GetLastError()));
  if (sha256(run->program.h) != r.sha256) return "a program nem az, amelyet a fordítás készített";
  SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
  Handle log(CreateFileW((out + L"\\log.txt").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_NEW, 0, nullptr)), none = nullDevice();
  if (!log) return "a napló nem írható: " + narrow(errorText(GetLastError()));
  std::wstring environment = environmentFor(r, out);
  // (the clipboard, the display's settings, signing out: not a test's business)
  run->child = startChild(wide(r.line), program.c_str(), out.c_str(), none.h, log.h, log.h, CREATE_NO_WINDOW, environment.data(),
                          JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_EXITWINDOWS | JOB_OBJECT_UILIMIT_DESKTOP);
  if (!run->child.process) return "nem indítható el: " + narrow(errorText(run->child.error));
  run->until = GetTickCount64() + ULONGLONG(r.minutes) * 60000;
  g.running = std::move(run);
  return "";
}

static BOOL CALLBACK askToClose(HWND h, LPARAM pid) {
  DWORD of = 0;
  GetWindowThreadProcessId(h, &of);
  if (of == DWORD(pid)) PostMessageW(h, WM_CLOSE, 0, 0);
  return TRUE;
}

static void stopTest() {
  if (!g.running || g.running->force) return;
  EnumWindows(askToClose, LPARAM(g.running->child.pid));
  g.running->force = GetTickCount64() + 3000;
}

static void watchTest() {
  if (!g.running) return;
  Running& run = *g.running;
  const ULONGLONG t = GetTickCount64();
  if (WaitForSingleObject(run.child.process.h, 0) == WAIT_OBJECT_0) {
    DWORD code = 1;
    GetExitCodeProcess(run.child.process.h, &code);
    TerminateJobObject(run.child.job.h, 1);
    answer(run.request, code, "");
    g.running.reset();
    g.beat = 0;
    return;
  }
  if (run.force && t > run.force) TerminateJobObject(run.child.job.h, 1);
  else if (!run.force && (t > run.until || !testsOn() || g.locked || exists(shared(L"out\\") + wide(run.request.runId) + L"\\stop"))) stopTest();
}

static void takeRequests() {
  if (g.running) return;
  WIN32_FIND_DATAW f;
  const std::wstring dir = shared(L"requests\\");
  const HANDLE find = FindFirstFileW((dir + L"*.json").c_str(), &f);
  if (find == INVALID_HANDLE_VALUE) return;
  do {
    std::wstring name = f.cFileName;
    name.erase(name.size() - 5);
    const std::string id = narrow(name);
    std::string text;
    if (!desk::isRunId(id) || g.handled.count(id) || !readFile(dir + f.cFileName, text, 1 << 16)) continue;
    g.handled.insert(id);
    desk::Request r;
    std::string why = desk::refusal(Json::parse(text), narrow(state()), r);
    if (r.runId != id) continue; // (nothing of ours: there is nobody to answer)
    if (why.empty()) why = startTest(r);
    if (!why.empty()) answer(r, 0, why);
    g.beat = 0;
  } while (!g.running && FindNextFileW(find, &f));
  FindClose(find);
}

/* ---- what is seen ---- */

/** A dot in this colour: the icon by the clock. */
static HICON dot(COLORREF c, int size) {
  BITMAPV5HEADER h{};
  h.bV5Size = sizeof h;
  h.bV5Width = size;
  h.bV5Height = -size;
  h.bV5Planes = 1;
  h.bV5BitCount = 32;
  h.bV5Compression = BI_BITFIELDS;
  h.bV5RedMask = 0xff0000;
  h.bV5GreenMask = 0xff00;
  h.bV5BlueMask = 0xff;
  h.bV5AlphaMask = 0xff000000;
  void* bits = nullptr;
  const HDC dc = GetDC(nullptr);
  const HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&h), DIB_RGB_COLORS, &bits, nullptr, 0), mask = CreateBitmap(size, size, 1, 1, nullptr);
  ReleaseDC(nullptr, dc);
  if (!color || !mask) return nullptr;
  const float mid = (float(size) - 1) / 2;
  auto* p = static_cast<DWORD*>(bits);
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      const float d = std::sqrt((float(x) - mid) * (float(x) - mid) + (float(y) - mid) * (float(y) - mid));
      const auto part = [&](float r) { return std::min(1.0f, std::max(0.0f, r - d + 0.5f)); };
      const float a = part(float(size) * 0.47f), ring = part(float(size) * 0.36f); // (a white rim: seen on a dark and on a light taskbar)
      const auto mix = [&](int channel) { return DWORD((255 * (1 - ring) + float(channel) * ring) * a); };
      *p++ = DWORD(a * 255) << 24 | mix(GetRValue(c)) << 16 | mix(GetGValue(c)) << 8 | mix(GetBValue(c));
    }
  ICONINFO info{TRUE, 0, 0, mask, color};
  const HICON icon = CreateIconIndirect(&info);
  DeleteObject(color);
  DeleteObject(mask);
  return icon;
}

static void tray(DWORD what, const std::wstring& tip, const wchar_t* title = nullptr, const std::wstring& text = L"") {
  NOTIFYICONDATAW n{};
  n.cbSize = sizeof n;
  n.hWnd = g.wnd;
  n.uID = 1;
  n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | (title ? NIF_INFO : 0u);
  n.uCallbackMessage = WM_TRAY;
  n.hIcon = g.icon;
  wcsncpy_s(n.szTip, tip.c_str(), _TRUNCATE);
  if (title) {
    wcsncpy_s(n.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(n.szInfo, text.c_str(), _TRUNCATE);
    n.dwInfoFlags = NIIF_INFO;
  }
  if (!Shell_NotifyIconW(what, &n) && what == NIM_MODIFY) Shell_NotifyIconW(NIM_ADD, &n);
}

/** One look at everything, twice a second; what changed is shown. */
static void look() {
  const ULONGLONG t = GetTickCount64();
  if (t - g.looked > 2000) { g.runs = serviceRuns(); g.looked = t; }
  g.on = !exists(shared(L"off"));
  if (!g.on || (g.testsUntil && t >= g.testsUntil)) g.testsUntil = 0;
  std::string text;
  const Json status = readFile(shared(L"status.json"), text) ? Json::parse(text) : Json();
  g.shown = desk::shown(g.runs ? status : Json(), utcOffset());
  g.access_ = !g.on ? "off" : status["access"].str("on") == "expired" ? "expired" : "on";
  if (t - g.beat > 5000) beat();
  // (changed: drawn again)
  const std::string all = g.shown.title + g.shown.connections + g.shown.work + g.access_ + (g.runs ? "1" : "0") + (g.testsUntil ? "1" : "0") + (g.running ? g.running->request.runId : "") + (g.locked ? "l" : "");
  if (all == g.status) return;
  g.status = all;
  const COLORREF color = !g.runs || !g.on ? RGB(130, 130, 130) : g.running || g.shown.running ? RGB(230, 120, 20) : g.shown.connected ? RGB(40, 160, 70) : RGB(50, 110, 220);
  if (color != g.color || !g.icon) {
    const HICON old = g.icon;
    g.icon = dot(g.color = color, GetSystemMetricsForDpi(SM_CXSMICON, g.dpi));
    if (old) DestroyIcon(old);
  }
  const std::wstring title = wide(g.shown.title), clients = g.shown.connected ? wide(g.shown.connections) : L"";
  if (!clients.empty() && clients != g.clients) tray(NIM_MODIFY, title, L"Fejlesztői kapcsolat", clients + L"\nLeállítani itt tudod: kattints az ikonra.");
  else tray(NIM_MODIFY, title);
  g.clients = clients;
  SetWindowTextW(g.wnd, title.c_str());
  Button_SetCheck(g.access, g.on ? BST_CHECKED : BST_UNCHECKED);
  Button_SetCheck(g.tests, g.testsUntil ? BST_CHECKED : BST_UNCHECKED);
  EnableWindow(g.tests, g.on && !g.elevated);
  EnableWindow(g.stop, g.shown.running || g.running);
  // while somebody is connected, a button on the taskbar says so – there is no switch for that
  if (g.shown.connected && g.hidden) {
    g.hidden = false;
    g.byItself = true;
    ShowWindow(g.wnd, SW_SHOWMINNOACTIVE);
  } else if (!g.shown.connected && g.byItself) {
    g.byItself = false;
    if (IsIconic(g.wnd)) { g.hidden = true; ShowWindow(g.wnd, SW_HIDE); }
  }
  InvalidateRect(g.wnd, nullptr, TRUE);
}

static void openWindow() {
  g.hidden = g.byItself = false;
  ShowWindow(g.wnd, SW_SHOWNORMAL);
  SetForegroundWindow(g.wnd);
}

static void stopAll() {
  writeFile(shared(L"stop"), "");
  stopTest();
}

static void setAccess(bool on) {
  if (on) DeleteFileW(shared(L"off").c_str());
  else {
    writeFile(shared(L"off"), now());
    g.testsUntil = 0;
    stopTest();
  }
  g.status.clear();
}

static void makeFonts() {
  for (HFONT f : {g.font, g.bold, g.small_}) if (f) DeleteObject(f);
  NONCLIENTMETRICSW m{};
  m.cbSize = sizeof m;
  SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0, g.dpi);
  LOGFONTW f = m.lfMessageFont;
  g.font = CreateFontIndirectW(&f);
  f.lfHeight = f.lfHeight * 11 / 12;
  g.small_ = CreateFontIndirectW(&f);
  f = m.lfMessageFont;
  f.lfWeight = FW_SEMIBOLD;
  f.lfHeight = f.lfHeight * 5 / 4;
  g.bold = CreateFontIndirectW(&f);
}

static void place() {
  struct { HWND h; int x, y, w, h_; } const list[] = {{g.access, 20, 196, 400, 22}, {g.tests, 20, 222, 400, 22}, {g.stop, 20, 304, 210, 30}, {g.log, 240, 304, 120, 30}};
  for (const auto& c : list) {
    SetWindowPos(c.h, nullptr, px(c.x), px(c.y), px(c.w), px(c.h_), SWP_NOZORDER | SWP_NOACTIVATE);
    SendMessageW(c.h, WM_SETFONT, WPARAM(g.font), TRUE);
  }
}

static void paint(HDC dc) {
  SetBkMode(dc, TRANSPARENT);
  const auto text = [&](const std::wstring& s, HFONT font, COLORREF color, int x, int y, int w, int h) {
    RECT r{px(x), px(y), px(x + w), px(y + h)};
    SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, s.c_str(), int(s.size()), &r, DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
  };
  const COLORREF ink = GetSysColor(COLOR_WINDOWTEXT), quiet = GetSysColor(COLOR_GRAYTEXT);
  const bool on = g.runs && g.access_ == "on";
  text(!g.runs ? L"A futtató szolgáltatás nem fut" : g.access_ == "off" ? L"A fejlesztői hozzáférés ki van kapcsolva" : g.access_ == "expired" ? L"A fejlesztői hozzáférés lejárt" : L"A fejlesztői hozzáférés be van kapcsolva",
       g.bold, on ? RGB(20, 120, 50) : ink, 20, 16, 410, 24);
  text(L"Csak a jóváhagyott Mac éri el, csak a megadott projektet, rendszergazdai jog nélkül.", g.small_, quiet, 20, 42, 410, 18);
  text(L"Kapcsolat", g.small_, quiet, 20, 74, 90, 18);
  text(wide(g.shown.connections), g.font, ink, 110, 72, 320, 38);
  text(L"Fut", g.small_, quiet, 20, 116, 90, 18);
  text(g.running ? L"Asztali próba: " + wide(g.running->request.test->title) : wide(g.shown.work), g.font, ink, 110, 114, 320, 60);
  text(g.elevated ? L"Ez a program most rendszergazdaként fut, így asztali próbát nem indít. Lépj ki belőle, és indítsd el rendesen."
                  : L"Bekapcsolva a frissen fordított tesztprogramok a te asztalodon, a te jogaiddal futnak. 4 óra múlva magától kikapcsol.", g.small_, quiet, 38, 246, 390, 50);
  text(L"Ha bezárod ezt az ablakot, a program az óra mellett tovább figyel.", g.small_, quiet, 20, 344, 410, 18);
}

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == g.taskbar && g.taskbar) { // (the taskbar started anew)
    tray(NIM_ADD, wide(g.shown.title));
    return 0;
  }
  switch (msg) {
    case WM_CREATE: {
      g.wnd = h;
      g.dpi = GetDpiForWindow(h);
      const auto make = [&](const wchar_t* text, DWORD style, int id) { return CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 0, 0, h, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr); };
      g.access = make(L"Fejlesztői hozzáférés", BS_AUTOCHECKBOX, ID_ACCESS);
      g.tests = make(L"Asztali próbák 4 órán át", BS_AUTOCHECKBOX, ID_TESTS);
      g.stop = make(L"Futó feladatok leállítása", BS_PUSHBUTTON, ID_STOP);
      g.log = make(L"Naplók mappája", BS_PUSHBUTTON, ID_LOG);
      makeFonts();
      place();
      g.locked = lockedNow();
      WTSRegisterSessionNotification(h, NOTIFY_FOR_THIS_SESSION);
      g.icon = dot(g.color, GetSystemMetricsForDpi(SM_CXSMICON, g.dpi));
      tray(NIM_ADD, kName);
      look();
      SetTimer(h, 1, 250, nullptr);
      return 0;
    }
    case WM_TIMER:
      watchTest();
      takeRequests(); // (while the tests are off: refused, with the reason)
      look();
      return 0;
    case WM_WTSSESSION_CHANGE:
      if (wp == WTS_SESSION_LOCK || wp == WTS_SESSION_UNLOCK) {
        g.locked = wp == WTS_SESSION_LOCK;
        beat();
      }
      return 0;
    case WM_DISPLAYCHANGE: g.beat = 0; break;
    case WM_COMMAND:
      switch (LOWORD(wp)) {
        case ID_ACCESS: setAccess(Button_GetCheck(g.access) == BST_CHECKED); break;
        case ID_TESTS: g.testsUntil = Button_GetCheck(g.tests) == BST_CHECKED ? GetTickCount64() + kTestsFor : 0; g.status.clear(); g.beat = 0; break;
        case ID_STOP: stopAll(); break;
        case ID_LOG: ShellExecuteW(h, L"open", (state() + L"\\runs").c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case ID_OPEN: openWindow(); break;
        case ID_QUIT: setAccess(false); DestroyWindow(h); return 0;
      }
      look();
      return 0;
    case WM_TRAY:
      if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK || lp == NIN_BALLOONUSERCLICK) openWindow();
      else if (lp == WM_RBUTTONUP) {
        const HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, ID_OPEN, L"Megnyitás");
        AppendMenuW(m, MF_STRING | (g.shown.running || g.running ? 0 : MF_GRAYED), ID_STOP, L"Futó feladatok leállítása");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_QUIT, L"Hozzáférés kikapcsolása és kilépés");
        SetMenuDefaultItem(m, ID_OPEN, FALSE);
        POINT p;
        GetCursorPos(&p);
        SetForegroundWindow(h);
        TrackPopupMenu(m, TPM_RIGHTBUTTON, p.x, p.y, 0, h, nullptr);
        DestroyMenu(m);
      }
      return 0;
    case WM_SHOW: openWindow(); return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      paint(BeginPaint(h, &ps));
      EndPaint(h, &ps);
      return 0;
    }
    case WM_CTLCOLORBTN: case WM_CTLCOLORSTATIC: return LRESULT(GetSysColorBrush(COLOR_WINDOW));
    case WM_DPICHANGED: {
      g.dpi = HIWORD(wp);
      const RECT* r = reinterpret_cast<const RECT*>(lp);
      makeFonts();
      place();
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case WM_CLOSE:
      if (g.shown.connected) { g.byItself = true; ShowWindow(h, SW_MINIMIZE); } // (its button stays while somebody is there)
      else { g.hidden = true; ShowWindow(h, SW_HIDE); }
      return 0;
    case WM_ENDSESSION:
      if (wp) { stopTest(); tray(NIM_DELETE, L""); }
      return 0;
    case WM_DESTROY:
      if (g.running) {
        TerminateJobObject(g.running->child.job.h, 1);
        WaitForSingleObject(g.running->child.process.h, 2000);
      }
      watchTest();
      DeleteFileW(shared(L"heartbeat.json").c_str());
      tray(NIM_DELETE, L"");
      WTSUnRegisterSessionNotification(h);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE app, HINSTANCE, wchar_t*, int) {
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  const std::wstring mode = argc > 1 ? argv[1] : L"";
  if (mode == L"--service" && argc > 2) {
    service.node = argv[2];
    wchar_t name[] = L"ZeyluDevRunner";
    const SERVICE_TABLE_ENTRYW table[] = {{name, serve}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : int(GetLastError());
  }
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  Handle one(CreateMutexW(nullptr, TRUE, L"Local\\ZeyluFejlesztoi"));
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (const HWND other = FindWindowW(kClass, nullptr)) {
      AllowSetForegroundWindow(ASFW_ANY);
      if (mode != L"--hatter") PostMessageW(other, WM_SHOW, 0, 0);
    }
    return 0;
  }
  if (!exists(shared(L""))) {
    MessageBoxW(nullptr, L"Ezt a programot a Telepites.cmd teszi a helyére. Onnan indítsd el.", kName, MB_ICONINFORMATION);
    return 1;
  }
  g.elevated = isElevated();
  g.taskbar = RegisterWindowMessageW(L"TaskbarCreated");
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof wc;
  wc.lpfnWndProc = proc;
  wc.hInstance = app;
  wc.hIcon = LoadIconW(app, MAKEINTRESOURCEW(1));
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  wc.lpszClassName = kClass;
  RegisterClassExW(&wc);
  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
  CreateWindowExW(0, kClass, kName, style, CW_USEDEFAULT, CW_USEDEFAULT, 460, 420, nullptr, nullptr, app, nullptr);
  if (!g.wnd) return 1;
  RECT r{0, 0, px(450), px(376)};
  AdjustWindowRectExForDpi(&r, style, FALSE, 0, g.dpi);
  SetWindowPos(g.wnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  if (mode != L"--hatter") openWindow();
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    if (IsDialogMessageW(g.wnd, &m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  return 0;
}
