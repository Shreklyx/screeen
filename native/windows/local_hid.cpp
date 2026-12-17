#include "local_hid.h"

#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}

#include <algorithm>
#include <utility>

#include "vinput/vinput_shared.h"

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

// Our own virtual mouse and keyboard carry the remote device's input: they are not this computer's.
bool ownVirtualDevice(const wchar_t* path) {
  HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  HIDD_ATTRIBUTES a{};
  a.Size = sizeof(a);
  const bool own = HidD_GetAttributes(h, &a) && a.VendorID == SCREEEN_VINPUT_VENDOR_ID &&
                   a.ProductID == SCREEEN_VINPUT_PRODUCT_ID && a.VersionNumber == SCREEEN_VINPUT_DEVICE_VERSION;
  CloseHandle(h);
  return own;
}

void mouseMetadata(HANDLE h, LocalHidDevice& item) {
  HIDD_ATTRIBUTES attributes{};
  attributes.Size = sizeof(attributes);
  if (HidD_GetAttributes(h, &attributes)) {
    item.vendor = attributes.VendorID;
    item.product = attributes.ProductID;
  }

  // Descriptor metadata only. Report sizes alone do not describe supported commands.
  PHIDP_PREPARSED_DATA data = nullptr;
  if (!HidD_GetPreparsedData(h, &data) || !data) return;
  HIDP_CAPS caps{};
  if (HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS) {
    item.inputBytes = caps.InputReportByteLength;
    item.outputBytes = caps.OutputReportByteLength;
    item.featureBytes = caps.FeatureReportByteLength;
    item.capsKnown = true;
  }
  HidD_FreePreparsedData(data);
}

void describeHid(const wchar_t* path, LocalHidDevice& item) {
  if (!item.mouse && !item.name.empty()) return;
  // Zero desired access. Windows owns the keyboard and mouse collections.
  HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  if (item.mouse) mouseMetadata(h, item);
  wchar_t text[256]{};
  const bool ok = item.name.empty() && HidD_GetProductString(h, text, sizeof(text)) != FALSE;
  text[255] = 0;
  CloseHandle(h);
  if (ok) item.name = label(text);
}

std::wstring property(HDEVINFO set, SP_DEVINFO_DATA& device, DWORD key) {
  wchar_t text[512]{};
  DWORD type = 0;
  if (!SetupDiGetDeviceRegistryPropertyW(set, &device, key, &type, reinterpret_cast<BYTE*>(text),
                                         sizeof(text) - sizeof(wchar_t), nullptr) || type != REG_SZ) return {};
  return label(text);
}

bool describe(HDEVINFO set, HANDLE raw, LocalHidDevice& item) {
  UINT count = 0;
  if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, nullptr, &count) == UINT(-1) || !count) return false;
  std::vector<wchar_t> path(size_t(count) + 1);  // RIDI_DEVICENAME counts characters
  if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, path.data(), &count) == UINT(-1)) return false;
  if (ownVirtualDevice(path.data())) return false;
  if (item.mouse) {
    RID_DEVICE_INFO info{};
    info.cbSize = sizeof(info);
    UINT bytes = sizeof(info);
    if (GetRawInputDeviceInfoW(raw, RIDI_DEVICEINFO, &info, &bytes) == sizeof(info) && info.dwType == RIM_TYPEMOUSE)
      item.buttons = info.mouse.dwNumberOfButtons;
  }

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
      item.name = property(set, device, SPDRP_FRIENDLYNAME);
      describeHid(path.data(), item);
      if (item.name.empty()) item.name = property(set, device, SPDRP_DEVICEDESC);
      return true;
    }
  }
  describeHid(path.data(), item);
  return true;
}

bool precisionTouchpad(HANDLE raw) {
  RID_DEVICE_INFO info{};
  info.cbSize = sizeof(info);
  UINT bytes = sizeof(info);
  return GetRawInputDeviceInfoW(raw, RIDI_DEVICEINFO, &info, &bytes) == sizeof(info) && info.dwType == RIM_TYPEHID &&
         info.hid.usUsagePage == 0x0D && info.hid.usUsage == 0x05;  // Digitizers, Touch Pad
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
      if (!entry.hDevice) continue;
      const bool touchpad = entry.dwType == RIM_TYPEHID && precisionTouchpad(entry.hDevice);
      if (entry.dwType != RIM_TYPEMOUSE && entry.dwType != RIM_TYPEKEYBOARD && !touchpad) continue;
      LocalHidDevice item{entry.dwType != RIM_TYPEKEYBOARD, {}};
      item.handle = touchpad ? kTouchpadHandle : reinterpret_cast<std::uintptr_t>(entry.hDevice);
      item.touchpad = touchpad;
      if (!describe(set, entry.hDevice, item)) continue;  // unplugged during enumeration, or not a device of this computer
      if (item.name.empty()) item.name = touchpad ? L"Érintőpad" : item.mouse ? L"Egér" : L"Billentyűzet";
      result.devices.push_back(std::move(item));
    }
    if (set != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set);
    std::sort(result.devices.begin(), result.devices.end(), [](const LocalHidDevice& a, const LocalHidDevice& b) {
      if (a.mouse != b.mouse) return a.mouse;
      return a.name != b.name ? a.name < b.name : a.handle < b.handle;
    });
    return result;
  }
  return {};
}

}  // namespace ss
