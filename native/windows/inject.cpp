#include "inject.h"

#include <algorithm>

#include "../common/hid_keys.h"

using ss::input::Event;

bool Injector::send(INPUT* in, UINT n) {
  if (SendInput(n, in, sizeof(INPUT)) == n) return true;
  ++refused_; // (UIPI: an elevated window, or the secure desktop – not ours to reach)
  return false;
}

void Injector::apply(const Event& e) {
  INPUT in{};
  switch (e.type) {
    case ss::input::kMoveRel: {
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
  }
}
