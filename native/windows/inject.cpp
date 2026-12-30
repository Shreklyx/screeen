#include "inject.h"

#include <algorithm>
#include <cwctype>
#include <vector>

#include "../common/hid_keys.h"

using ss::input::Event;

namespace {

INPUT keyInput(WORD vk, WORD scan, DWORD flags) {
  INPUT in{};
  in.type = INPUT_KEYBOARD;
  in.ki.wVk = vk;
  in.ki.wScan = scan;
  in.ki.dwFlags = flags;
  in.ki.dwExtraInfo = Injector::kMark;
  return in;
}

}  // namespace

std::pair<double, double> Injector::keyRepeat() {
  int delay = 1;    // 0…3: 250 ms … 1 s
  DWORD speed = 31; // 0…31: about 2.5 … 30 a second
  SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &delay, 0);
  SystemParametersInfoW(SPI_GETKEYBOARDSPEED, 0, &speed, 0);
  return {(std::clamp(delay, 0, 3) + 1) * 250.0, 1000.0 / (2.5 + std::min<DWORD>(speed, 31) * 27.5 / 31)};
}

/** Text as it is, on any keyboard layout: each UTF-16 unit as Windows' own "Unicode key" (the program gets the character,
 *  as from an input method). With Ctrl, Alt or the Windows key held it is a shortcut: then the key of that character. */
void Injector::write(const std::string& text) {
  std::wstring w(size_t(std::max(0, MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0))), 0);
  if (w.empty()) return;
  MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), w.data(), int(w.size()));
  if (modifiers_ & ~0x22u) { // (Shift alone changes nothing: the phone's own Shift already has)
    for (wchar_t c : w) press(c);
    return;
  }
  std::vector<INPUT> in;
  in.reserve(w.size() * 2);
  for (size_t i = 0; i < w.size(); ++i) {
    // (both halves of a pair go down before they are let go, as Windows' own emoji panel does it)
    const size_t n = i + 1 < w.size() && IS_SURROGATE_PAIR(w[i], w[i + 1]) ? 2 : 1;
    for (size_t k = 0; k < n; ++k) in.push_back(keyInput(0, w[i + k], KEYEVENTF_UNICODE));
    for (size_t k = 0; k < n; ++k) in.push_back(keyInput(0, w[i + k], KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
    i += n - 1;
  }
  send(in.data(), UINT(in.size()));
}

void Injector::press(wchar_t c) {
  // on the layout of the window that gets it; a character it does not have (Ctrl+C on a Cyrillic one): its Latin key
  const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
  if (c < 0x80) c = wchar_t(towlower(c)); // (Ctrl+C, not Ctrl+Shift+C: the Shift is asked for by itself)
  SHORT found = VkKeyScanExW(c, layout);
  WORD vk = LOBYTE(found);
  bool shift = found != -1 && (HIBYTE(found) & 1);
  if (found == -1 || (HIBYTE(found) & 6)) { // (not there, or only with AltGr)
    if (c >= L'a' && c <= L'z') vk = WORD(c - L'a' + 'A');
    else if (c >= L'0' && c <= L'9') vk = WORD(c - L'0' + '0');
    else return;
    shift = false;
  }
  const WORD scan = WORD(MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout));
  shift = shift && !(modifiers_ & 0x22);
  std::vector<INPUT> in;
  if (shift) in.push_back(keyInput(VK_LSHIFT, 0x2A, 0));
  in.push_back(keyInput(vk, scan, 0));
  in.push_back(keyInput(vk, scan, KEYEVENTF_KEYUP));
  if (shift) in.push_back(keyInput(VK_LSHIFT, 0x2A, KEYEVENTF_KEYUP));
  send(in.data(), UINT(in.size()));
}

int Injector::prepare() {
  if (!vin_.opened()) vin_.open(); // (installed since the session started; another app may have let go of it)
  if (vin_.keyboard()) vin_.plugKeyboardMouse();
  return vin_.opened() ? ss::input::kMaxPads : 0;
}

const char* Injector::virtualDevices() const {
  if (!vin_.opened()) return "";
  return vin_.keyboard() ? "keyboard, mouse and controllers" : "controllers";
}

bool Injector::virtualKeyboard() {
  if (!vin_.keyboard()) return false;
  if (inputDesktopIsDefault()) return true;
  // UAC's prompt or the sign-in screen has the input: nothing of ours may stay held there, and nothing goes there
  if (vin_.keyboardMouseHeld()) vin_.releaseKeyboardMouse();
  return false;
}

bool Injector::send(INPUT* in, UINT n) {
  if (SendInput(n, in, sizeof(INPUT)) == n) return true;
  ++refused_; // (UIPI: an elevated window, or the secure desktop – not ours to reach)
  return false;
}

void Injector::apply(const Event& e) {
  INPUT in{};
  switch (e.type) {
    case ss::input::kMoveRel: {
      if (virtualKeyboard() && vin_.move(e.a, e.b)) break;
      in.type = INPUT_MOUSE;
      in.mi.dx = e.a;
      in.mi.dy = e.b;
      // Keep individual relative motion events separate for low-latency remote control.
      // This is software injection, NOT physical USB Raw Input.
      in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_MOVE_NOCOALESCE;
      in.mi.dwExtraInfo = kMark;
      send(&in, 1);
      break;
    }
    case ss::input::kMoveAbs: {
      // 0…65535 on the shared screen → that pixel → 0…65535 over the whole virtual desktop
      const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
      const int vw = std::max(2, GetSystemMetrics(SM_CXVIRTUALSCREEN)), vh = std::max(2, GetSystemMetrics(SM_CYVIRTUALSCREEN));
      RECT m;
      {
        std::lock_guard<std::mutex> l(mu_);
        m = monitor_;
      }
      const int mw = std::max(1L, m.right - m.left), mh = std::max(1L, m.bottom - m.top);
      const int px = m.left + int((long long)std::clamp(e.a, 0, 65535) * (mw - 1) / 65535);
      const int py = m.top + int((long long)std::clamp(e.b, 0, 65535) * (mh - 1) / 65535);
      in.type = INPUT_MOUSE;
      in.mi.dx = LONG((long long)(px - vx) * 65535 / (vw - 1));
      in.mi.dy = LONG((long long)(py - vy) * 65535 / (vh - 1));
      in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
      in.mi.dwExtraInfo = kMark;
      send(&in, 1);
      break;
    }
    case ss::input::kButton: {
      const bool down = e.b != 0;
      if (virtualKeyboard() && vin_.button(e.a, down)) break;
      in.type = INPUT_MOUSE;
      in.mi.dwExtraInfo = kMark;
      switch (e.a) {
        case ss::input::kLeft: in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
        case ss::input::kRight: in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
        case ss::input::kMiddle: in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
        case ss::input::kBack: in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP; in.mi.mouseData = XBUTTON1; break;
        case ss::input::kForward: in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP; in.mi.mouseData = XBUTTON2; break;
        default: return;
      }
      if (down) presses.sent(e.a);
      if (!send(&in, 1) && down) presses.refused(e.a);
      break;
    }
    case ss::input::kWheel: {
      if (virtualKeyboard() && vin_.wheel(e.a, e.b)) break;
      INPUT w[2]{};
      UINT n = 0;
      if (e.a) {
        w[n].type = INPUT_MOUSE;
        w[n].mi.dwFlags = MOUSEEVENTF_WHEEL;
        w[n].mi.mouseData = DWORD(e.a);
        w[n].mi.dwExtraInfo = kMark;
        ++n;
      }
      if (e.b) {
        w[n].type = INPUT_MOUSE;
        w[n].mi.dwFlags = MOUSEEVENTF_HWHEEL;
        w[n].mi.mouseData = DWORD(e.b);
        w[n].mi.dwExtraInfo = kMark;
        ++n;
      }
      if (n) send(w, n);
      break;
    }
    case ss::input::kText: write(e.text); break; // (characters, not keys: not for the virtual keyboard)
    case ss::input::kKey: {
      if (e.a >= 0xE0 && e.a <= 0xE7) {
        const unsigned bit = 1u << (e.a - 0xE0);
        modifiers_ = e.b ? modifiers_ | bit : modifiers_ & ~bit;
      }
      if (virtualKeyboard() && (e.repeat || vin_.key(unsigned(e.a), e.b != 0))) break; // (a real device's keys Windows repeats)
      const ss::keys::Key* k = ss::keys::byUsage(unsigned(e.a));
      if (!k) return;
      in.type = INPUT_KEYBOARD;
      in.ki.dwExtraInfo = kMark;
      const DWORD up = e.b ? 0 : KEYEVENTF_KEYUP;
      if (k->sc) {
        in.ki.wScan = k->sc;
        in.ki.dwFlags = KEYEVENTF_SCANCODE | up | (k->e0 ? KEYEVENTF_EXTENDEDKEY : 0);
      } else {
        in.ki.wVk = k->vk;
        in.ki.dwFlags = up | (k->vk == VK_NUMLOCK ? KEYEVENTF_EXTENDEDKEY : 0);
      }
      send(&in, 1);
      break;
    }
    case ss::input::kState: break; // (the receiver turns these into presses and releases)
    case ss::input::kPad: vin_.pad(e.a, e.pad); break; // (only sent when prepare() said there are controllers)
  }
}
