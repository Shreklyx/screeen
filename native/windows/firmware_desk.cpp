// See firmware_desk.h.
//
// The start into the firmware's menu is the one of the UEFI specification that Windows' own „shutdown /fw” uses: bit 0 of the
// variable OsIndications, when bit 0 of OsIndicationsSupported says that the firmware knows it. The firmware takes the bit back
// itself at that start. It is set here with Windows' documented call (SetFirmwareEnvironmentVariableExW) and not by that
// command, because the command, run by the system, would not ask the signed-in user's programs whether they may be closed: the
// restart itself is the user's own, without force (machine_win.cpp).
#include "firmware_desk.h"

#include <sddl.h>
#include <wbemidl.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

#include "files.h"
#include "pc_text.h"

namespace desk {

using ss::Json;

namespace {

constexpr DWORD kMost = 64 * 1024; // an answer
const wchar_t kPipes[] = L"\\\\.\\pipe\\Zeylu.inditas.";

const wchar_t kGlobal[] = L"{8BE4DF61-93CA-11D2-AA0D-00E098032B8C}"; // EFI_GLOBAL_VARIABLE
constexpr uint64_t kToMenu = 1;                                       // EFI_OS_INDICATIONS_BOOT_TO_FW_UI
constexpr DWORD kKept = 1 | 2 | 4;                                    // non-volatile, boot service and runtime access

bool mayAskFirmware() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
  TOKEN_PRIVILEGES p{1, {{{}, SE_PRIVILEGE_ENABLED}}};
  const bool ok = LookupPrivilegeValueW(nullptr, L"SeSystemEnvironmentPrivilege", &p.Privileges[0].Luid) && AdjustTokenPrivileges(token, FALSE, &p, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
  CloseHandle(token);
  return ok;
}

/** 1: the firmware knows it, 0: it does not, -1: nobody can say (an old BIOS, or the question was not answered). */
int knowsMenu() {
  uint64_t v = 0;
  const DWORD n = GetFirmwareEnvironmentVariableW(L"OsIndicationsSupported", kGlobal, &v, sizeof v);
  if (n == sizeof v) return v & kToMenu ? 1 : 0;
  return GetLastError() == ERROR_ENVVAR_NOT_FOUND ? 0 : -1;
}

bool indications(uint64_t& v) {
  v = 0;
  return GetFirmwareEnvironmentVariableW(L"OsIndications", kGlobal, &v, sizeof v) == sizeof v || GetLastError() == ERROR_ENVVAR_NOT_FOUND;
}

/** What else is in it stays as it is; and it is read back. */
bool setMenu(bool on) {
  uint64_t v = 0;
  if (!indications(v)) return false;
  uint64_t want = on ? v | kToMenu : v & ~kToMenu;
  if (want == v) return true;
  if (!SetFirmwareEnvironmentVariableExW(L"OsIndications", kGlobal, &want, sizeof want, kKept)) return false;
  uint64_t is = 0;
  return indications(is) && (is & kToMenu) == (want & kToMenu);
}

/* ---- the makers' settings, only read (WMI) */

template <class T>
struct Com { // (one of this file's few COM objects: let go of in the end)
  T* p = nullptr;
  ~Com() { if (p) p->Release(); }
  T** operator&() { return &p; }
  T* operator->() { return p; }
};
struct Bstr {
  BSTR s;
  explicit Bstr(const wchar_t* t) : s(SysAllocString(t)) {}
  ~Bstr() { SysFreeString(s); }
};

std::string utf8(const wchar_t* w) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  std::string s(n > 0 ? size_t(n) : 0, '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr), s.pop_back();
  return s;
}

std::string text(IWbemClassObject* o, const wchar_t* name) {
  VARIANT v;
  VariantInit(&v);
  std::string s;
  if (SUCCEEDED(o->Get(name, 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR && v.bstrVal) s = utf8(v.bstrVal);
  VariantClear(&v);
  return s;
}

HRESULT asItself(IUnknown* proxy) { return CoSetProxyBlanket(proxy, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE); }

/** Every row of a question (none, when this computer does not have such a class). */
void each(const wchar_t* where, const wchar_t* query, ULONGLONG end, const std::function<void(IWbemClassObject*)>& fn) {
  Com<IWbemLocator> locator;
  if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, reinterpret_cast<void**>(&locator)))) return;
  Com<IWbemServices> services;
  const Bstr ns(where), language(L"WQL"), q(query);
  if (FAILED(locator->ConnectServer(ns.s, nullptr, nullptr, nullptr, WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &services)) || FAILED(asItself(services.p))) return;
  Com<IEnumWbemClassObject> rows;
  if (FAILED(services->ExecQuery(language.s, q.s, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &rows))) return;
  asItself(rows.p);
  for (int n = 0; n < 400 && GetTickCount64() < end; ++n) {
    Com<IWbemClassObject> row;
    ULONG got = 0;
    if (rows->Next(2000, 1, &row, &got) != WBEM_S_NO_ERROR || !got) return;
    fn(row.p);
  }
}

Json makersSettings() {
  Json values = Json::array();
  size_t bytes = 0;
  auto add = [&](const std::string& name, const std::string& value, const char* from) {
    if (!ss::pctext::shown(name) || value.empty() || bytes > 20 * 1024) return;
    bytes += name.size() + value.size() + 24;
    values.push(Json::array().push(name.substr(0, 120)).push(value.substr(0, 120)).push(from));
  };
  const ULONGLONG end = GetTickCount64() + 6000;
  // Lenovo: https://docs.lenovocdrt.com/ref/bios/wmi/wmi_guide/ – of its classes only the one that is for reading
  each(L"root\\wmi", L"SELECT CurrentSetting FROM Lenovo_BiosSetting", end, [&](IWbemClassObject* o) {
    std::string name, value;
    if (ss::pctext::lenovo(text(o, L"CurrentSetting"), name, value)) add(name, value, "Lenovo WMI");
  });
  // HP: https://developers.hp.com/node/213696 (HP_BIOSEnumeration: a choice, and the one that is in force)
  if (!values.size()) each(L"root\\HP\\InstrumentedBIOS", L"SELECT Name, CurrentValue FROM HP_BIOSEnumeration", end, [&](IWbemClassObject* o) { add(text(o, L"Name"), text(o, L"CurrentValue"), "HP WMI"); });
  return values;
}

/** Those, on a thread of their own: a maker's part that does not answer holds nothing else up, least of all the service's end
 *  (null: it did not in time). */
Json settings(HANDLE quit) {
  static std::atomic<bool> asking{false};
  if (asking.exchange(true)) return Json(); // (the last question has not come back yet)
  struct Answer {
    std::mutex m;
    std::condition_variable cv;
    Json values;
    bool here = false;
  };
  auto a = std::make_shared<Answer>();
  std::thread([a] {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    Json values = makersSettings();
    if (com) CoUninitialize();
    asking = false;
    std::lock_guard<std::mutex> lock(a->m);
    a->values = std::move(values);
    a->here = true;
    a->cv.notify_all();
  }).detach();
  std::unique_lock<std::mutex> lock(a->m);
  for (const ULONGLONG end = GetTickCount64() + 8000; !a->here && GetTickCount64() < end && WaitForSingleObject(quit, 0) != WAIT_OBJECT_0;) a->cv.wait_for(lock, std::chrono::milliseconds(100));
  return a->here ? a->values : Json();
}

std::wstring sidOf(HANDLE user) {
  DWORD n = 0;
  GetTokenInformation(user, TokenUser, nullptr, 0, &n);
  std::vector<uint8_t> raw(n);
  LPWSTR s = nullptr;
  if (!n || !GetTokenInformation(user, TokenUser, raw.data(), n, &n) || !ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(raw.data())->User.Sid, &s)) return L"";
  const std::wstring out = s;
  LocalFree(s);
  return out;
}

}  // namespace

/* ------------------------------------------------ the service's */

Desk::Desk(HANDLE user) {
  const std::wstring sid = sidOf(user);
  const std::string one = ss::files::randomHex(16);
  if (sid.empty() || one.empty()) return;
  SECURITY_ATTRIBUTES sa{sizeof sa};
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW((L"D:P(A;;GA;;;SY)(A;;GRGW;;;" + sid + L")").c_str(), SDDL_REVISION_1, &sd, nullptr)) return;
  sa.lpSecurityDescriptor = sd;
  const std::wstring name(one.begin(), one.end());
  pipe_ = CreateNamedPipeW((kPipes + name).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, kMost, 64,
                           0, &sa);
  LocalFree(sd);
  quit_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (pipe_ != INVALID_HANDLE_VALUE && quit_) name_ = name;
}

Desk::~Desk() {
  if (thread_.joinable()) {
    SetEvent(quit_);
    thread_.join();
  }
  if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
  if (quit_) CloseHandle(quit_);
}

void Desk::open(DWORD agent) {
  if (!name_.empty() && !thread_.joinable()) thread_ = std::thread([this, agent] { serve(agent); });
}

/** What was begun has come to its end, with n bytes; false: it failed, or the service does not wait for it any longer. */
bool Desk::done(BOOL began, OVERLAPPED& o, DWORD& n) {
  if (!began) {
    if (GetLastError() != ERROR_IO_PENDING) return false;
    const HANDLE waits[] = {quit_, o.hEvent};
    if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
      CancelIoEx(pipe_, &o);
      GetOverlappedResult(pipe_, &o, &n, TRUE);
      return false;
    }
  }
  return GetOverlappedResult(pipe_, &o, &n, FALSE) != FALSE;
}

void Desk::serve(DWORD agent) {
  OVERLAPPED o{};
  o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!o.hEvent) return;
  const bool may = mayAskFirmware();
  while (WaitForSingleObject(quit_, 0) != WAIT_OBJECT_0) {
    DWORD n = 0;
    const BOOL began = ConnectNamedPipe(pipe_, &o);
    const bool here = !began && GetLastError() == ERROR_PIPE_CONNECTED;
    if (here || done(began, o, n)) {
      ULONG who = 0;
      if (GetNamedPipeClientProcessId(pipe_, &who) && who == agent) talk(o, may);
    } else if (WaitForSingleObject(quit_, 200) == WAIT_OBJECT_0) {
      break;
    }
    DisconnectNamedPipe(pipe_);
  }
  CloseHandle(o.hEvent);
}

void Desk::talk(OVERLAPPED& o, bool may) {
  for (;;) {
    char word[16];
    DWORD n = 0;
    if (!done(ReadFile(pipe_, word, sizeof word, nullptr, &o), o, n)) return;
    const std::string want(word, n);
    Json answer = Json::object();
    if (want == "look") {
      const int menu = may ? knowsMenu() : -1;
      if (menu >= 0) answer.set("firmware", menu == 1);
      const Json values = settings(quit_);
      if (values.isArray()) answer.set("values", values);
    } else if (want == "arm") {
      const int menu = may ? knowsMenu() : -1;
      const std::string no = menu == 0 ? "untold" : menu == 1 && setMenu(true) ? "" : "failed";
      if (!no.empty()) answer.set("no", no);
    } else if (want == "disarm") {
      if (may) setMenu(false);
    } else {
      return;
    }
    std::string s = answer.dump();
    if (s.size() > kMost) s = "{}";
    if (done(WriteFile(pipe_, s.data(), DWORD(s.size()), nullptr, &o), o, n)) continue;
    if (want == "arm" && may) setMenu(false); // (it does not know of it, so nobody would take it back)
    return;
  }
}

/* ------------------------------------------------ the agent's */

/** {…}; null: nobody answered in time. */
Json Client::ask(const char* what, DWORD ms) {
  const std::wstring name = kPipes + name_;
  const ULONGLONG end = GetTickCount64() + ms;
  HANDLE pipe = INVALID_HANDLE_VALUE;
  for (;;) { // (the last question's end may still be on its way there)
    pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() >= end) break;
    Sleep(50);
  }
  if (pipe == INVALID_HANDLE_VALUE) return Json();
  Json out;
  DWORD mode = PIPE_READMODE_MESSAGE, n = 0;
  OVERLAPPED o{};
  o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::vector<char> answer(kMost);
  if (o.hEvent && SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
    BOOL ok = TransactNamedPipe(pipe, const_cast<char*>(what), DWORD(std::strlen(what)), answer.data(), kMost, nullptr, &o);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
      const ULONGLONG now = GetTickCount64();
      if (WaitForSingleObject(o.hEvent, now < end ? DWORD(end - now) : 0) != WAIT_OBJECT_0) CancelIoEx(pipe, &o);
      ok = TRUE;
    }
    if (ok && GetOverlappedResult(pipe, &o, &n, TRUE)) out = Json::parse(std::string(answer.data(), n));
  }
  if (o.hEvent) CloseHandle(o.hEvent);
  CloseHandle(pipe);
  return out;
}

Json Client::look() {
  std::lock_guard<std::mutex> lock(mu_);
  return there() ? ask("look", 15000) : Json();
}

std::string Client::arm() {
  std::lock_guard<std::mutex> lock(mu_);
  if (!there()) return "service";
  const Json a = ask("arm", 10000);
  if (a.isObject()) return a["no"].str("");
  ask("disarm", 5000); // (whether it has done it is not known: it is not to stay)
  return "failed";
}

void Client::disarm() {
  std::lock_guard<std::mutex> lock(mu_);
  if (there()) ask("disarm", 5000);
}

}  // namespace desk
