#include "local_hid.h"

#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}

#include <algorithm>
#include <utility>

namespace ss {
namespace {

// Product labels are supplied by devices. Keep the display on a single line.
std::wstring label(const wchar_t* text) {
  std::wstring result;
  bool space = false;
  for (; *text; ++text) {
    const wchar_t c = *text;
    if (c <= 0x20 || (c >= 0x7f && c <= 0x9f) || (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069)) {
      space = !result.empty();
      continue;
    }
    if (space) result += L' ';
    space = false;
    result += c;
  }
  return result;
}

std::wstring productName(const wchar_t* path) {
  // Zero desired access. Windows owns the keyboard and mouse collections.
  HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return {};
  wchar_t text[256]{};
  const bool ok = HidD_GetProductString(h, text, sizeof(text)) != FALSE;
  text[255] = 0;
  CloseHandle(h);
  return ok ? label(text) : std::wstring{};
}

std::wstring property(HDEVINFO set, SP_DEVINFO_DATA& device, DWORD key) {
  wchar_t text[512]{};
  DWORD type = 0;
  if (!SetupDiGetDeviceRegistryPropertyW(set, &device, key, &type, reinterpret_cast<BYTE*>(text),
                                         sizeof(text) - sizeof(wchar_t), nullptr) || type != REG_SZ) return {};
  return label(text);
}

bool describe(HDEVINFO set, HANDLE raw, std::wstring& name) {
  UINT count = 0;
  if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, nullptr, &count) == UINT(-1) || !count) return false;
  std::vector<wchar_t> path(size_t(count) + 1);  // RIDI_DEVICENAME counts characters
  if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, path.data(), &count) == UINT(-1)) return false;

  SP_DEVICE_INTERFACE_DATA iface{};
  iface.cbSize = sizeof(iface);
  if (set != INVALID_HANDLE_VALUE && SetupDiOpenDeviceInterfaceW(set, path.data(), 0, &iface)) {
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof(device);
    // The size query also obtains the device information for this interface.
    DWORD needed = 0;
    const bool found = !SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &needed, &device) &&
                       GetLastError() == ERROR_INSUFFICIENT_BUFFER;
    SetupDiDeleteDeviceInterfaceData(set, &iface);
    if (found) {
      if (property(set, device, SPDRP_ENUMERATOR_NAME) == L"ROOT") return false;
      name = property(set, device, SPDRP_FRIENDLYNAME);
      if (name.empty()) name = productName(path.data());
      if (name.empty()) name = property(set, device, SPDRP_DEVICEDESC);
      return true;
    }
  }
  name = productName(path.data());
  return true;
}

}  // namespace

LocalHidList listLocalHid() {
  // A hot-plug can change the array size between the two API calls.
  std::vector<RAWINPUTDEVICELIST> raw;
  for (int attempt = 0; attempt < 4; ++attempt) {
    UINT count = 0;
    if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) != 0) return {};
    if (!count) return {true, {}};
    raw.resize(count);
    const UINT used = GetRawInputDeviceList(raw.data(), &count, sizeof(RAWINPUTDEVICELIST));
    if (used == UINT(-1)) {
      if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) continue;
      return {};
    }
    raw.resize(used);
    LocalHidList result{true, {}};
    HDEVINFO set = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    for (const auto& entry : raw) {
      if (!entry.hDevice || (entry.dwType != RIM_TYPEMOUSE && entry.dwType != RIM_TYPEKEYBOARD)) continue;
      std::wstring name;
      if (!describe(set, entry.hDevice, name)) continue;  // e.g. unplugged during enumeration
      const bool mouse = entry.dwType == RIM_TYPEMOUSE;
      if (name.empty()) name = mouse ? L"Egér" : L"Billentyűzet";
      result.devices.push_back({mouse, std::move(name)});
    }
    if (set != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set);
    std::sort(result.devices.begin(), result.devices.end(), [](const LocalHidDevice& a, const LocalHidDevice& b) {
      return a.mouse != b.mouse ? a.mouse : a.name < b.name;
    });
    return result;
  }
  return {};
}

}  // namespace ss
