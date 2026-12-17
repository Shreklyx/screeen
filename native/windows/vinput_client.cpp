#include "vinput_client.h"

#include <cfgmgr32.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "vinput/vinput_shared.h"

static const GUID kInterface = SCREEEN_VINPUT_INTERFACE_GUID_INIT;

bool VirtualInput::open() {
  if (opened()) return true;
  ULONG chars = 0;
  if (CM_Get_Device_Interface_List_SizeW(&chars, const_cast<GUID*>(&kInterface), nullptr,
                                         CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || chars <= 1)
    return false;
  std::vector<wchar_t> list(chars);
  if (CM_Get_Device_Interface_ListW(const_cast<GUID*>(&kInterface), nullptr, list.data(), chars,
                                    CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
    return false;
  for (const wchar_t* p = list.data(); *p; p += wcslen(p) + 1) {
    HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) continue; // (another app has it: the device takes one handle at a time)
    screeen_vinput_info info{};
    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_SCREEEN_VINPUT_INFO, nullptr, 0, &info, sizeof(info), &got, nullptr) ||
        got != sizeof(info) || info.version != SCREEEN_VINPUT_VERSION) {
      CloseHandle(h); // (another version of the driver: not ours to guess at)
      continue;
    }
    h_ = h;
    keyboard_ = info.keyboard != 0;
    plugged_ = 0;
    return true;
  }
  return false;
}

void VirtualInput::close() {
  if (!opened()) return;
  CloseHandle(h_); // (the driver lets everything go and unplugs)
  h_ = INVALID_HANDLE_VALUE;
  keyboard_ = false;
  plugged_ = 0;
  keys_.fill(0);
  buttons_ = 0;
  wheelRest_ = hwheelRest_ = 0;
}

bool VirtualInput::plug(unsigned slot) {
  if (!opened() || slot >= SCREEEN_VINPUT_SLOTS) return false;
  if (plugged_ & (1u << slot)) return true;
  const unsigned char s = static_cast<unsigned char>(slot);
  DWORD got = 0;
  if (!DeviceIoControl(h_, IOCTL_SCREEEN_VINPUT_PLUG, const_cast<unsigned char*>(&s), 1, nullptr, 0, &got, nullptr))
    return false;
  plugged_ |= 1u << slot;
  return true;
}

bool VirtualInput::report(unsigned slot, const unsigned char* r, size_t n) {
  unsigned char buf[1 + SCREEEN_VINPUT_MAX_REPORT];
  if (!opened() || n > SCREEEN_VINPUT_MAX_REPORT) return false;
  buf[0] = static_cast<unsigned char>(slot);
  std::memcpy(buf + 1, r, n);
  DWORD got = 0;
  if (DeviceIoControl(h_, IOCTL_SCREEEN_VINPUT_REPORT, buf, DWORD(n + 1), nullptr, 0, &got, nullptr)) return true;
  ++refused_;
  return false;
}

bool VirtualInput::plugKeyboardMouse() { return keyboard_ && plug(SCREEEN_VINPUT_SLOT_KBM); }

bool VirtualInput::sendKeyboard() {
  unsigned char r[SCREEEN_VINPUT_KEYBOARD_LEN];
  r[0] = SCREEEN_VINPUT_ID_KEYBOARD;
  std::memcpy(r + 1, keys_.data(), keys_.size());
  return report(SCREEEN_VINPUT_SLOT_KBM, r, sizeof(r));
}

bool VirtualInput::sendMouse(int dx, int dy, int wheel, int hwheel) {
  unsigned char r[SCREEEN_VINPUT_MOUSE_LEN];
  screeen_vinput_mouse_report(r, buttons_, dx, dy, wheel, hwheel);
  return report(SCREEEN_VINPUT_SLOT_KBM, r, sizeof(r));
}

bool VirtualInput::key(unsigned usage, bool down) {
  if (usage < 0x04 || usage >= SCREEEN_VINPUT_KEYBOARD_USAGES || !plugKeyboardMouse()) return false;
  unsigned char& byte = keys_[usage / 8];
  const unsigned char bit = static_cast<unsigned char>(1u << (usage % 8));
  if (bool(byte & bit) == down) return true; // (no change: nothing to send)
  byte = down ? static_cast<unsigned char>(byte | bit) : static_cast<unsigned char>(byte & ~bit);
  return sendKeyboard();
}

bool VirtualInput::button(int b, bool down) {
  if (b < ss::input::kLeft || b > ss::input::kForward || !plugKeyboardMouse()) return false;
  // (our buttons: left 1 … forward 5 – the report's bits 0…4: HID buttons 1…5, the usual order)
  const unsigned char bit = static_cast<unsigned char>(1u << (b - ss::input::kLeft));
  if (bool(buttons_ & bit) == down) return true;
  buttons_ = down ? static_cast<unsigned char>(buttons_ | bit) : static_cast<unsigned char>(buttons_ & ~bit);
  return sendMouse(0, 0, 0, 0);
}

bool VirtualInput::move(int dx, int dy) {
  if (!plugKeyboardMouse()) return false;
  // (one report carries ±32767 each way: a larger jump goes in steps – raw, nothing added or smoothed)
  do {
    const int sx = std::clamp(dx, -32767, 32767), sy = std::clamp(dy, -32767, 32767);
    if (!sendMouse(sx, sy, 0, 0)) return false;
    dx -= sx;
    dy -= sy;
  } while (dx || dy);
  return true;
}

bool VirtualInput::wheel(int dy, int dx) {
  if (!plugKeyboardMouse()) return false;
  // 120 = one notch (Windows' WHEEL_DELTA): whole notches go now, the rest with the next turn
  wheelRest_ += dy;
  hwheelRest_ += dx;
  int v = wheelRest_ / 120, h = hwheelRest_ / 120;
  wheelRest_ -= v * 120;
  hwheelRest_ -= h * 120;
  while (v || h) {
    const int sv = std::clamp(v, -127, 127), sh = std::clamp(h, -127, 127);
    if (!sendMouse(0, 0, sv, sh)) return false;
    v -= sv;
    h -= sh;
  }
  return true;
}

bool VirtualInput::keyboardMouseHeld() const {
  return buttons_ != 0 || std::any_of(keys_.begin(), keys_.end(), [](unsigned char b) { return b != 0; });
}

void VirtualInput::releaseKeyboardMouse() {
  if (!(plugged_ & (1u << SCREEEN_VINPUT_SLOT_KBM))) return;
  const bool keys = std::any_of(keys_.begin(), keys_.end(), [](unsigned char b) { return b != 0; });
  keys_.fill(0);
  if (keys) sendKeyboard();
  if (buttons_) {
    buttons_ = 0;
    sendMouse(0, 0, 0, 0);
  }
  wheelRest_ = hwheelRest_ = 0;
}

bool VirtualInput::pad(int index, const ss::input::Pad& p) {
  if (index < 0 || index >= ss::input::kMaxPads || index + SCREEEN_VINPUT_SLOT_PAD0 >= SCREEEN_VINPUT_SLOTS) return false;
  const unsigned slot = unsigned(SCREEEN_VINPUT_SLOT_PAD0 + index);
  if (p.neutral() && !(plugged_ & (1u << slot))) return true; // (a controller nobody used: not plugged in for nothing)
  if (!plug(slot)) return false;
  unsigned char r[SCREEEN_VINPUT_PAD_LEN];
  screeen_vinput_pad_report(r, p.buttons, p.lt, p.rt, p.lx, p.ly, p.rx, p.ry);
  return report(slot, r, sizeof(r));
}

bool inputDesktopIsDefault() {
  HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!d) return false; // (the secure desktop: not even visible to us)
  wchar_t name[64] = {};
  DWORD need = 0;
  const bool ok = GetUserObjectInformationW(d, UOI_NAME, name, sizeof(name) - sizeof(wchar_t), &need) != 0;
  CloseDesktop(d);
  return ok && _wcsicmp(name, L"Default") == 0;
}
