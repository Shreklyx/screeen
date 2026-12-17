#include "inject.h"

#include <algorithm>

#include "../common/hid_keys.h"

using ss::input::Event;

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
      const int mw = std::max(1L, monitor_.right - monitor_.left), mh = std::max(1L, monitor_.bottom - monitor_.top);
      const int px = monitor_.left + int((long long)std::clamp(e.a, 0, 65535) * (mw - 1) / 65535);
      const int py = monitor_.top + int((long long)std::clamp(e.b, 0, 65535) * (mh - 1) / 65535);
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
    case ss::input::kKey: {
      if (virtualKeyboard() && vin_.key(unsigned(e.a), e.b != 0)) break;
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
