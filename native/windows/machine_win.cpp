// See machine_win.h. Everything here is a question to Windows with a documented call; each that is not answered is left out of
// the result, so that it says „not known” and not „no”.
#include "machine_win.h"

#include <winsock2.h>
#include <ws2tcpip.h>
// (after winsock2.h)
#include <iphlpapi.h>
#include <netioapi.h>
#include <powrprof.h>
#include <winevt.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

#include "pc_text.h"
#include "smbios.h"
#include "wake.h"

namespace machine {

using ss::Json;
namespace text = ss::pctext;

namespace {

std::string utf8(const wchar_t* w) {
  const int n = w ? WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr) : 0;
  std::string s(n > 0 ? size_t(n) : 0, '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr), s.pop_back();
  return s;
}

bool dword(const wchar_t* key, const wchar_t* name, DWORD& v) {
  DWORD n = sizeof v;
  return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &v, &n) == ERROR_SUCCESS;
}

double started() {
  return double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) - double(GetTickCount64());
}

void firmware(Json& out) {
  constexpr DWORD kTables = 0x52534D42; // "RSMB"
  const DWORD need = GetSystemFirmwareTable(kTables, 0, nullptr, 0);
  std::vector<uint8_t> raw(need);
  if (need > 8 && GetSystemFirmwareTable(kTables, 0, raw.data(), need) == need) { // (before the tables: 4 bytes, and their length)
    DWORD length = 0;
    std::memcpy(&length, raw.data() + 4, sizeof length);
    const ss::smbios::Tables t = ss::smbios::read(raw.data() + 8, std::min<size_t>(length, raw.size() - 8));
    const std::pair<const char*, const std::string*> all[] = {{"maker", &t.maker}, {"model", &t.model}, {"version", &t.version}, {"family", &t.family}, {"body", &t.body}, {"boardMaker", &t.boardMaker}, {"board", &t.board},
                                                              {"boardVersion", &t.boardVersion}, {"biosMaker", &t.biosMaker}, {"biosVersion", &t.biosVersion}, {"biosDate", &t.biosDate}, {"biosRelease", &t.biosRelease}, {"startedBy", &t.startedBy}};
    for (const auto& one : all)
      if (!one.second->empty()) out.set(one.first, *one.second);
    if (t.any) out.set("console", Json::object().set("amt", t.amt).set("controller", t.controller));
  }
  FIRMWARE_TYPE type = FirmwareTypeUnknown;
  if (GetFirmwareType(&type) && (type == FirmwareTypeBios || type == FirmwareTypeUefi)) out.set("boot", type == FirmwareTypeUefi ? "uefi" : "legacy");
  DWORD v = 0;
  if (type == FirmwareTypeUefi && dword(L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State", L"UEFISecureBootEnabled", v)) out.set("secure", v != 0);
}

void states(Json& out) {
  SYSTEM_POWER_CAPABILITIES c{};
  if (!GetPwrCapabilities(&c)) return;
  // (AoAc, modern standby: in front of DiskSpinDown – the cross compiler's header does not have its name yet)
  const bool modern = reinterpret_cast<const BYTE*>(&c)[offsetof(SYSTEM_POWER_CAPABILITIES, DiskSpinDown) - 1] != 0;
#ifdef _MSC_VER
  static_assert(offsetof(SYSTEM_POWER_CAPABILITIES, AoAc) + 1 == offsetof(SYSTEM_POWER_CAPABILITIES, DiskSpinDown), "where Windows' own header has it");
#endif
  const bool hiber = c.SystemS4 && c.HiberFilePresent;
  DWORD v = 0;
  // (fast startup: an administrator's rule goes before the user's setting; without a hibernation file there is none)
  const bool set = dword(L"SOFTWARE\\Policies\\Microsoft\\Windows\\System", L"HiberbootEnabled", v) || dword(L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power", L"HiberbootEnabled", v);
  Json power = Json::object().set("s3", c.SystemS3 != 0).set("s4", c.SystemS4 != 0).set("hiber", c.HiberFilePresent != 0).set("s0ix", modern);
  if (!hiber) power.set("fast", false);
  else if (set) power.set("fast", v != 0);
  out.set("power", power);
}

/** The names of the devices that may wake it (`flags`, `filter`: powrprof.h). False: Windows did not say. */
bool devices(ULONG filter, ULONG flags, std::vector<std::string>& names) {
  if (!DevicePowerOpen(0)) return false;
  for (ULONG i = 0; i < 2000; ++i) {
    wchar_t name[512];
    ULONG n = sizeof name;
    if (!DevicePowerEnumDevices(i, filter, flags, reinterpret_cast<PBYTE>(name), &n)) break;
    name[std::min<size_t>(n / sizeof *name, std::size(name) - 1)] = 0;
    names.push_back(utf8(name));
  }
  DevicePowerClose();
  return true;
}

/** What the adapter's driver is told to do with a magic packet: 1, 0, or -1 (it does not say). modern: in modern standby. */
int magic(const std::string& adapter, bool modern) {
  const wchar_t kClass[] = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}"; // (network adapters)
  for (int i = 0; i < 200; ++i) {
    wchar_t key[160], id[64], value[16];
    swprintf(key, std::size(key), L"%ls\\%04d", kClass, i);
    DWORD n = sizeof id;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"NetCfgInstanceId", RRF_RT_REG_SZ, nullptr, id, &n) != ERROR_SUCCESS || _stricmp(utf8(id).c_str(), adapter.c_str()) != 0) continue;
    n = sizeof value;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, modern ? L"*ModernStandbyWoLMagicPacket" : L"*WakeOnMagicPacket", RRF_RT_REG_SZ, nullptr, value, &n) != ERROR_SUCCESS) return -1;
    return value[0] == L'0' ? 0 : value[0] == L'1' ? 1 : -1;
  }
  return -1;
}

struct Adapter {
  std::string id, description;
};

std::vector<Adapter> networks(Json& out) {
  std::vector<Adapter> own;
  ULONG n = 32 * 1024;
  std::vector<uint8_t> raw;
  ULONG e = ERROR_BUFFER_OVERFLOW;
  for (int i = 0; i < 4 && e == ERROR_BUFFER_OVERFLOW; ++i) {
    raw.resize(n);
    e = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(raw.data()), &n);
  }
  if (e != ERROR_SUCCESS) return own;
  const Json& power = out["power"];
  const bool modern = power["s0ix"].b(false) && !power["s3"].b(false);
  std::vector<std::string> can, armed;
  const ULONG present = DEVICEPOWER_FILTER_DEVICES_PRESENT;
  const bool knowsCan = devices(present, PDCAP_WAKE_FROM_S0_SUPPORTED | PDCAP_WAKE_FROM_S1_SUPPORTED | PDCAP_WAKE_FROM_S2_SUPPORTED | PDCAP_WAKE_FROM_S3_SUPPORTED, can);
  const bool knowsArmed = devices(present | DEVICEPOWER_FILTER_WAKEENABLED, 0, armed);
  auto in = [](const std::vector<std::string>& names, const std::string& name) { return std::any_of(names.begin(), names.end(), [&](const std::string& one) { return text::same(one, name); }); };
  Json nets = Json::array();
  for (const IP_ADAPTER_ADDRESSES* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(raw.data()); a && nets.size() < 16; a = a->Next) {
    if (a->PhysicalAddressLength != 6 || (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211)) continue;
    MIB_IF_ROW2 row{};
    row.InterfaceLuid = a->Luid;
    if (GetIfEntry2(&row) != NO_ERROR || !row.InterfaceAndOperStatusFlags.HardwareInterface || !row.InterfaceAndOperStatusFlags.ConnectorPresent) continue; // (virtual ones wake nothing)
    const std::string description = utf8(a->Description);
    char mac[24];
    std::snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2], a->PhysicalAddress[3], a->PhysicalAddress[4], a->PhysicalAddress[5]);
    Json v4 = Json::array();
    for (const IP_ADAPTER_UNICAST_ADDRESS* u = a->FirstUnicastAddress; u; u = u->Next) {
      if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
      char address[INET_ADDRSTRLEN] = "";
      inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr)->sin_addr, address, sizeof address);
      v4.push(ss::wake::Net{address, u->OnLinkPrefixLength}.name());
    }
    Json one = Json::object().set("name", utf8(a->FriendlyName)).set("mac", mac).set("kind", a->IfType == IF_TYPE_IEEE80211 ? "wifi" : "wire").set("up", a->OperStatus == IfOperStatusUp).set("v4", v4);
    const bool may = knowsCan && in(can, description), on = knowsArmed && in(armed, description);
    if (knowsCan) one.set("can", may || on);
    // (armed for a magic packet: the device may wake the computer, and its driver is not told to let the packet pass. In modern
    //  standby the driver has to be told to heed it: it is not by itself)
    const int packet = magic(a->AdapterName, modern);
    if (knowsArmed) one.set("armed", on && (modern ? packet == 1 : packet != 0));
    nets.push(one);
    own.push_back({a->AdapterName, description});
  }
  out.set("nets", nets);
  return own;
}

/** The last time it woke, as Windows wrote it down – and whether a network adapter of its was named as what woke it. */
void wokenLast(Json& out, const std::vector<Adapter>& own) {
  const EVT_HANDLE found = EvtQuery(nullptr, L"System", L"*[System[Provider[@Name='Microsoft-Windows-Power-Troubleshooter'] and (EventID=1)]]", EvtQueryChannelPath | EvtQueryReverseDirection);
  if (!found) return;
  EVT_HANDLE event = nullptr;
  DWORD n = 0;
  if (EvtNext(found, 1, &event, 3000, 0, &n) && n == 1) {
    DWORD used = 0, count = 0;
    EvtRender(nullptr, event, EvtRenderEventXml, 0, nullptr, &used, &count);
    std::vector<wchar_t> xml(std::min<DWORD>(used, 256 * 1024) / sizeof(wchar_t) + 1);
    if (EvtRender(nullptr, event, EvtRenderEventXml, DWORD((xml.size() - 1) * sizeof(wchar_t)), xml.data(), &used, &count)) {
      const std::string s = utf8(xml.data());
      const double told = text::utc(text::data(s, "WakeTime")), at = told > 0 ? told : text::written(s);
      const std::string by = text::data(s, "WakeSourceText");
      long state = text::number(text::data(s, "EffectiveState"));
      if (state < 0) state = text::number(text::data(s, "TargetState"));
      if (at > 0) {
        const bool lan = std::any_of(own.begin(), own.end(), [&](const Adapter& a) { return text::same(a.description, by); });
        // (SYSTEM_POWER_STATE: 5 is hibernation, 2…4 are the sleeps)
        out.set("woke", Json::object().set("at", at).set("by", lan ? "lan" : by.empty() ? "" : "other").set("from", state == PowerSystemHibernate ? "hibernate" : "sleep"));
      }
    }
    EvtClose(event);
  }
  EvtClose(found);
}

/** Its user's right to start it again: 1, 0, or -1 (that could not be looked at). switchOn: for the call that is to follow. */
int right(bool switchOn) {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | (switchOn ? TOKEN_ADJUST_PRIVILEGES : 0), &token)) return -1;
  LUID shutdown{};
  DWORD n = 0;
  GetTokenInformation(token, TokenPrivileges, nullptr, 0, &n);
  std::vector<uint8_t> raw(n);
  int out = -1;
  if (LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &shutdown) && n && GetTokenInformation(token, TokenPrivileges, raw.data(), n, &n)) {
    const auto* all = reinterpret_cast<const TOKEN_PRIVILEGES*>(raw.data());
    out = std::any_of(all->Privileges, all->Privileges + all->PrivilegeCount, [&](const LUID_AND_ATTRIBUTES& p) { return p.Luid.LowPart == shutdown.LowPart && p.Luid.HighPart == shutdown.HighPart; });
  }
  if (out == 1 && switchOn) {
    TOKEN_PRIVILEGES p{1, {{shutdown, SE_PRIVILEGE_ENABLED}}};
    if (!AdjustTokenPrivileges(token, FALSE, &p, 0, nullptr, nullptr) || GetLastError() != ERROR_SUCCESS) out = 0;
  }
  CloseHandle(token);
  return out;
}

/** Windows' own command, as its page describes it: /g – a full restart, afterwards the user's desktop is made ready again, locked,
 *  where that is allowed (ARSO); /t 0 – now, and, unlike any other time, without force. What it answers. */
DWORD shutdownCommand() {
  wchar_t dir[MAX_PATH];
  const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
  if (!n || n >= MAX_PATH) return ERROR_PATH_NOT_FOUND;
  const std::wstring exe = std::wstring(dir) + L"\\shutdown.exe";
  std::wstring cmd = L"\"" + exe + L"\" /g /t 0";
  STARTUPINFOW si{sizeof si};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir, &si, &pi)) return GetLastError();
  DWORD code = ERROR_SUCCESS; // (still at it after so long: Windows has it)
  if (WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return code;
}

std::string restart(bool intoMenu, desk::Client* desk) {
  if (right(true) != 1) return "noright";
  if (intoMenu) {
    FIRMWARE_TYPE type = FirmwareTypeUnknown;
    if (GetFirmwareType(&type) && type == FirmwareTypeBios) return "legacy";
    if (!desk || !desk->there()) return "service";
    const std::string no = desk->arm();
    if (!no.empty()) return no;
  }
  const DWORD e = shutdownCommand();
  if (e == ERROR_SUCCESS || e == ERROR_SHUTDOWN_IN_PROGRESS) return "";
  if (intoMenu) desk->disarm();
  return e == ERROR_ACCESS_DENIED || e == ERROR_PRIVILEGE_NOT_HELD ? "noright" : e == ERROR_SHUTDOWN_USERS_LOGGED_ON ? "users" : e == ERROR_MACHINE_LOCKED ? "locked" : "failed";
}

}  // namespace

Json facts(const std::string& service, desk::Client* desk) {
  Json out = Json::object().set("started", started());
  if (!service.empty()) out.set("service", service);
  firmware(out);
  states(out);
  const int may = right(false);
  if (may >= 0) out.set("right", may == 1);
  const std::vector<Adapter> own = networks(out);
  wokenLast(out, own);
  if (desk && desk->there()) {
    const Json more = desk->look();
    if (more["firmware"].isBool()) out.set("firmware", more["firmware"]);
    if (more["values"].isArray()) out.set("values", more["values"]);
  }
  return out;
}

ss::power::Machine here(std::function<std::string()> service, std::shared_ptr<desk::Client> desk) {
  ss::power::Machine m;
  m.facts = [service, desk] { return facts(service ? service() : "", desk.get()); };
  m.started = [] { return started(); };
  m.restart = [desk](bool intoMenu) { return restart(intoMenu, desk.get()); };
  m.ending = [] { return GetSystemMetrics(SM_SHUTTINGDOWN) != 0; };
  m.cancel = [desk] { if (desk) desk->disarm(); };
  return m;
}

}  // namespace machine
