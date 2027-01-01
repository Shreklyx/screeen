// The always-available host's service: see service.h.
#include "service.h"

#include "channel.h"
#include "firmware_desk.h"

#include <windows.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <userenv.h>
#include <wtsapi32.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace svc {

const wchar_t* const kName = SS_PICK(L"ScreeenHost", L"ZeyluTesztHost");
const wchar_t* const kStopEvent = SS_PICK(L"Global\\ScreeenAgentStop", L"Global\\ZeyluTesztAgentStop");

namespace {

const wchar_t* kDisplayName = SS_PICK(L"Zeylu – állandó elérés", L"Zeylu Teszt – állandó elérés");
const wchar_t* kFolder = SS_PICK(L"\\Screeen", L"\\ZeyluTeszt"); // in %ProgramData% and %ProgramFiles%
const wchar_t* kDescription =
    L"Elindítja a Zeylu háttérben futó megosztóját annak a felhasználónak, aki bekapcsolta az állandó elérést, "
    L"hogy a gép a fiókja többi gépéről elérhető legyen. Kikapcsolható a Zeylu appban, a profilodnál.";

std::wstring selfPath() {
  wchar_t p[MAX_PATH * 2] = {};
  GetModuleFileNameW(nullptr, p, DWORD(std::size(p)));
  return p;
}

std::wstring folder(REFKNOWNFOLDERID id) {
  PWSTR p = nullptr;
  std::wstring out;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
  CoTaskMemFree(p);
  return out;
}

/* ---- the service's log: %ProgramData%\Screeen\service.log (what happened; never a secret), at most ~256 KB */

void log(const std::wstring& what) {
  std::wstring dir = folder(FOLDERID_ProgramData) + kFolder;
  CreateDirectoryW(dir.c_str(), nullptr);
  std::wstring path = dir + L"\\service.log";
  WIN32_FILE_ATTRIBUTE_DATA a{};
  if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow > 256 * 1024)
    MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
  FILE* f = _wfopen(path.c_str(), L"a, ccs=UTF-8");
  if (!f) return;
  SYSTEMTIME t;
  GetLocalTime(&t);
  fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d %ls\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, what.c_str());
  fclose(f);
}

bool waitFor(SC_HANDLE s, DWORD state, DWORD ms) {
  for (DWORD waited = 0;; waited += 250) {
    SERVICE_STATUS st{};
    if (!QueryServiceStatus(s, &st)) return false;
    if (st.dwCurrentState == state) return true;
    if (waited >= ms) return false;
    Sleep(250);
  }
}

/* ---- run by the service manager */

const DWORD kKickControl = 128; // (user-defined: interactive users may send it – the default service security)
SERVICE_STATUS_HANDLE statusHandle = nullptr;
SERVICE_STATUS status{};
HANDLE quitEvent = nullptr, wakeEvent = nullptr;
std::atomic<DWORD> idleSession{0xFFFFFFFF};   // the agent ended on its own there (off for that user): not again until a logon
std::atomic<DWORD> noUserSession{0xFFFFFFFF}; // nobody signed in there (yet): waits for a logon

void report(DWORD state, DWORD exitCode = NO_ERROR) {
  status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  status.dwCurrentState = state;
  status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE : 0;
  status.dwWin32ExitCode = exitCode;
  status.dwWaitHint = state == SERVICE_RUNNING || state == SERVICE_STOPPED ? 0 : 10000;
  status.dwCheckPoint = state == SERVICE_RUNNING || state == SERVICE_STOPPED ? 0 : status.dwCheckPoint + 1;
  SetServiceStatus(statusHandle, &status);
}

DWORD WINAPI handler(DWORD control, DWORD type, LPVOID data, LPVOID) {
  switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
      report(SERVICE_STOP_PENDING);
      SetEvent(quitEvent);
      return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE: {
      const DWORD session = data ? reinterpret_cast<WTSSESSION_NOTIFICATION*>(data)->dwSessionId : 0xFFFFFFFF;
      if (type == WTS_SESSION_LOGON || type == WTS_CONSOLE_CONNECT) { // (someone signed in, or switched to it)
        if (idleSession == session) idleSession = 0xFFFFFFFF;
        if (noUserSession == session) noUserSession = 0xFFFFFFFF;
      }
      SetEvent(wakeEvent);
      return NO_ERROR;
    }
    case kKickControl: // (a user turned it on: it is wanted again in that session)
      idleSession = 0xFFFFFFFF;
      noUserSession = 0xFFFFFFFF;
      SetEvent(wakeEvent);
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE: return NO_ERROR;
    default: return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

/** The agent in that session, as the user signed in there (their desktop, their settings and keys) – and what this service does
 *  for it, and for no other program (firmware_desk.h). */
HANDLE startAgent(DWORD session, const std::wstring& exe, std::unique_ptr<desk::Desk>& desk) {
  HANDLE user = nullptr;
  if (!WTSQueryUserToken(session, &user)) {
    if (noUserSession != session) log(L"a " + std::to_wstring(session) + L". munkamenetben nincs bejelentkezett felhasználó (" + std::to_wstring(GetLastError()) + L")");
    noUserSession = session;
    return nullptr;
  }
  HANDLE primary = nullptr;
  BOOL ok = DuplicateTokenEx(user, MAXIMUM_ALLOWED, nullptr, SecurityIdentification, TokenPrimary, &primary);
  CloseHandle(user);
  if (!ok) {
    log(L"DuplicateTokenEx: " + std::to_wstring(GetLastError()));
    return nullptr;
  }
  void* env = nullptr;
  CreateEnvironmentBlock(&env, primary, FALSE);
  STARTUPINFOW si{sizeof si};
  si.lpDesktop = const_cast<wchar_t*>(L"winsta0\\default");
  PROCESS_INFORMATION pi{};
  desk.reset(new desk::Desk(primary));
  std::wstring cmd = L"\"" + exe + L"\" --agent";
  if (!desk->name().empty()) cmd += L" --desk " + desk->name();
  std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
  ok = CreateProcessAsUserW(primary, exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT, env, dir.c_str(), &si, &pi);
  const DWORD err = GetLastError();
  if (env) DestroyEnvironmentBlock(env);
  CloseHandle(primary);
  if (!ok) {
    desk.reset();
    log(L"az ügynök nem indult (" + std::to_wstring(err) + L")");
    return nullptr;
  }
  desk->open(pi.dwProcessId); // (its number is its own as long as we hold the process)
  CloseHandle(pi.hThread);
  log(L"ügynök elindítva a " + std::to_wstring(session) + L". munkamenetben (pid " + std::to_wstring(pi.dwProcessId) + L")");
  return pi.hProcess;
}

/** The agents end (they wait for this event); the one we started is waited for, then ended if it does not. */
void stopAgent(HANDLE& proc, HANDLE stopEvent) {
  if (!proc) return;
  SetEvent(stopEvent);
  if (WaitForSingleObject(proc, 8000) == WAIT_TIMEOUT) {
    log(L"az ügynök nem állt le magától: leállítva");
    TerminateProcess(proc, 1);
    WaitForSingleObject(proc, 2000);
  }
  CloseHandle(proc);
  proc = nullptr;
  ResetEvent(stopEvent);
}

void WINAPI serviceMain(DWORD, LPWSTR*) {
  statusHandle = RegisterServiceCtrlHandlerExW(kName, handler, nullptr);
  if (!statusHandle) return;
  report(SERVICE_START_PENDING);
  quitEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  // the agents' stop signal: only waited on by them (SYNCHRONIZE for the interactive users), set only by us
  SECURITY_ATTRIBUTES sa{sizeof sa};
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00100000;;;IU)", SDDL_REVISION_1, &sd, nullptr)) sa.lpSecurityDescriptor = sd;
  HANDLE stopEvent = CreateEventW(&sa, TRUE, FALSE, kStopEvent);
  if (sd) LocalFree(sd);
  const std::wstring exe = selfPath();
  log(L"szolgáltatás elindult (" + exe + L")");
  report(SERVICE_RUNNING);

  HANDLE agent = nullptr;
  std::unique_ptr<desk::Desk> desk; // (the agent's)
  DWORD agentSession = 0xFFFFFFFF;
  int failures = 0;
  ULONGLONG retryAt = 0;
  bool first = true, toldNoConsole = false;
  for (;;) {
    HANDLE waits[3] = {quitEvent, wakeEvent, agent};
    DWORD n = agent ? 3 : 2;
    const ULONGLONG now = GetTickCount64();
    DWORD timeout = first ? 0 : retryAt > now ? DWORD(std::min<ULONGLONG>(retryAt - now, 5000)) : 5000; // (at once when it starts)
    first = false;
    DWORD w = WaitForMultipleObjects(n, waits, FALSE, timeout);
    if (w == WAIT_OBJECT_0) break;
    if (agent && w == WAIT_OBJECT_0 + 2) { // the agent ended
      DWORD code = 0;
      desk.reset();
      GetExitCodeProcess(agent, &code);
      CloseHandle(agent);
      agent = nullptr;
      if (code == 0) { // on its own: off for this user, signed out, or quit from its menu – until the next logon
        log(L"az ügynök kilépett (0): a következő bejelentkezésig nem indul újra");
        idleSession = agentSession;
        failures = 0;
      } else { // a crash, or an error: again, waiting longer each time (2 s … 64 s)
        failures++;
        retryAt = GetTickCount64() + (2000ull << std::min(failures - 1, 5));
        log(L"az ügynök leállt (kód " + std::to_wstring(code) + L"): újraindítás " + std::to_wstring((2000ull << std::min(failures - 1, 5)) / 1000) + L" mp múlva");
      }
    }
    const DWORD console = WTSGetActiveConsoleSessionId();
    if (agent && agentSession != console) { // another user at the screen: this one's agent ends there
      log(L"a képernyőnél most másik munkamenet van: az ügynök leáll");
      stopAgent(agent, stopEvent);
      desk.reset();
      failures = 0;
    }
    const bool noConsole = console == 0xFFFFFFFF || console == 0;
    if (noConsole && !toldNoConsole) log(L"most senki nincs bejelentkezve a képernyőnél: az ügynök a bejelentkezéskor indul");
    toldNoConsole = noConsole;
    if (!agent && !noConsole && console != idleSession && console != noUserSession && GetTickCount64() >= retryAt) {
      agent = startAgent(console, exe, desk);
      if (agent) agentSession = console;
      else if (noUserSession != console) retryAt = GetTickCount64() + 10000;
    }
  }
  stopAgent(agent, stopEvent);
  desk.reset();
  if (stopEvent) CloseHandle(stopEvent);
  log(L"szolgáltatás leállt");
  report(SERVICE_STOPPED);
}

}  // namespace

State query() {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) return State::Unknown;
  SC_HANDLE s = OpenServiceW(scm, kName, SERVICE_QUERY_STATUS);
  State out = State::NotInstalled;
  if (s) {
    SERVICE_STATUS st{};
    out = !QueryServiceStatus(s, &st) ? State::Unknown
          : st.dwCurrentState == SERVICE_RUNNING ? State::Running
          : st.dwCurrentState == SERVICE_STOPPED ? State::Stopped
          : st.dwCurrentState == SERVICE_START_PENDING ? State::Starting
          : st.dwCurrentState == SERVICE_STOP_PENDING ? State::Stopping
                                                      : State::Unknown;
    CloseServiceHandle(s);
  } else if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) {
    out = State::Unknown;
  }
  CloseServiceHandle(scm);
  return out;
}

bool kick() {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) return false;
  SC_HANDLE s = OpenServiceW(scm, kName, SERVICE_USER_DEFINED_CONTROL);
  SERVICE_STATUS st{};
  bool ok = s && ControlService(s, kKickControl, &st);
  if (s) CloseServiceHandle(s);
  CloseServiceHandle(scm);
  return ok;
}

std::wstring hostExe() { return folder(FOLDERID_ProgramFiles) + kFolder + L"\\" + kName + L".exe"; }

/** The version information of the service's copy (empty: there is none). */
static std::vector<BYTE> hostInfo() {
  const std::wstring exe = hostExe();
  DWORD ignored = 0;
  std::vector<BYTE> info(GetFileVersionInfoSizeW(exe.c_str(), &ignored));
  if (!info.empty() && !GetFileVersionInfoW(exe.c_str(), 0, DWORD(info.size()), info.data())) info.clear();
  return info;
}

std::wstring hostVersion() {
  const std::vector<BYTE> info = hostInfo();
  VS_FIXEDFILEINFO* v = nullptr;
  UINT n = 0;
  if (info.empty() || !VerQueryValueW(info.data(), L"\\", reinterpret_cast<void**>(&v), &n) || !v || n < sizeof *v) return L"";
  return std::to_wstring(HIWORD(v->dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(v->dwFileVersionMS)) + L"." + std::to_wstring(HIWORD(v->dwFileVersionLS));
}

std::wstring hostSource() {
  const std::vector<BYTE> info = hostInfo();
  const wchar_t* text = nullptr;
  UINT n = 0;
  if (info.empty() || !VerQueryValueW(info.data(), L"\\StringFileInfo\\040e04b0\\SourceId", reinterpret_cast<void**>(const_cast<wchar_t**>(&text)), &n) || !text || !n) return L"";
  return text;
}

int install() {
  const std::wstring self = selfPath(), target = hostExe();
  if (target.size() < 20) return ERROR_PATH_NOT_FOUND;
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
  if (!scm) return int(GetLastError());
  SC_HANDLE s = OpenServiceW(scm, kName, SERVICE_ALL_ACCESS);
  if (s) { // already there (an older copy): stopped while its copy is replaced
    SERVICE_STATUS st{};
    ControlService(s, SERVICE_CONTROL_STOP, &st);
    waitFor(s, SERVICE_STOPPED, 15000);
  }
  if (_wcsicmp(self.c_str(), target.c_str()) != 0) {
    CreateDirectoryW(target.substr(0, target.find_last_of(L'\\')).c_str(), nullptr);
    bool copied = false;
    for (int i = 0; i < 20 && !(copied = CopyFileW(self.c_str(), target.c_str(), FALSE)); i++) Sleep(500); // (an agent still ending)
    if (!copied) {
      DWORD err = GetLastError();
      if (s) CloseServiceHandle(s);
      CloseServiceHandle(scm);
      return int(err);
    }
  }
  const std::wstring cmd = L"\"" + target + L"\" --service";
  if (s) {
    if (!ChangeServiceConfigW(s, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmd.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, kDisplayName)) {
      DWORD err = GetLastError();
      CloseServiceHandle(s);
      CloseServiceHandle(scm);
      return int(err);
    }
  } else {
    s = CreateServiceW(scm, kName, kDisplayName, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmd.c_str(), nullptr, nullptr, nullptr, nullptr,
                       nullptr);
    if (!s) {
      DWORD err = GetLastError();
      CloseServiceHandle(scm);
      return int(err);
    }
  }
  SERVICE_DESCRIPTIONW desc{const_cast<wchar_t*>(kDescription)};
  ChangeServiceConfig2W(s, SERVICE_CONFIG_DESCRIPTION, &desc);
  // after a failure: started again in 5 s, 10 s, then every 30 s (the count starts over after a day)
  SC_ACTION actions[3] = {{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 10000}, {SC_ACTION_RESTART, 30000}};
  SERVICE_FAILURE_ACTIONSW fa{};
  fa.dwResetPeriod = 24 * 3600;
  fa.cActions = 3;
  fa.lpsaActions = actions;
  ChangeServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);
  SERVICE_FAILURE_ACTIONS_FLAG flag{TRUE}; // (also when it stops with an error of its own, not only a crash)
  ChangeServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &flag);
  int result = 0;
  if (!StartServiceW(s, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) result = int(GetLastError());
  else if (!waitFor(s, SERVICE_RUNNING, 15000)) result = int(ERROR_SERVICE_REQUEST_TIMEOUT);
  CloseServiceHandle(s);
  CloseServiceHandle(scm);
  return result;
}

int uninstall() {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
  if (!scm) return int(GetLastError());
  SC_HANDLE s = OpenServiceW(scm, kName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
  int result = 0;
  if (s) {
    SERVICE_STATUS st{};
    ControlService(s, SERVICE_CONTROL_STOP, &st);
    waitFor(s, SERVICE_STOPPED, 15000);
    if (!DeleteService(s) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) result = int(GetLastError());
    CloseServiceHandle(s);
  } else if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) {
    result = int(GetLastError());
  }
  CloseServiceHandle(scm);
  if (result) return result;
  const std::wstring target = hostExe();
  if (_wcsicmp(selfPath().c_str(), target.c_str()) == 0) {
    MoveFileExW(target.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT); // (running from it: gone after a restart)
  } else {
    bool gone = false;
    for (int i = 0; i < 20 && !(gone = DeleteFileW(target.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND); i++) Sleep(500);
    if (!gone) MoveFileExW(target.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    RemoveDirectoryW(target.substr(0, target.find_last_of(L'\\')).c_str());
  }
  return 0;
}

int run() {
  SERVICE_TABLE_ENTRYW table[] = {{const_cast<wchar_t*>(kName), serviceMain}, {nullptr, nullptr}};
  return StartServiceCtrlDispatcherW(table) ? 0 : int(GetLastError());
}

int elevated(const wchar_t* argument) {
  const std::wstring self = selfPath();
  SHELLEXECUTEINFOW sei{sizeof sei};
  sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  sei.lpVerb = L"runas";
  sei.lpFile = self.c_str();
  sei.lpParameters = argument;
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei)) return int(GetLastError());
  if (!sei.hProcess) return int(ERROR_CANCELLED);
  WaitForSingleObject(sei.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(sei.hProcess, &code);
  CloseHandle(sei.hProcess);
  return int(code);
}

}  // namespace svc
