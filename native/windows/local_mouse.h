#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include "local_hid.h"

namespace ss {

// The UI thread owns both modes. A probe lives only on the foreground setup
// page. During remote control only a local button-down can request a handoff.
// Neither path keeps a history, forwards reports or changes device settings.
struct LocalMouse {
  enum class Mode { Off, Probe, Reclaim };
  enum class Action { Ignore, Display, Revoke };
  Mode mode = Mode::Off;
  std::uintptr_t source = 0;
  bool absolute = false;
  std::int32_t x = 0, y = 0;
  unsigned clicks = 0, lastButton = 0;
  int wheel = 0;
  bool horizontal = false;

  static bool known(const LocalHidList& list, std::uintptr_t handle) {
    return list.ok && handle && std::any_of(list.devices.begin(), list.devices.end(),
      [handle](const auto& device) { return device.mouse && device.handle == handle; });
  }

  Action accept(const LocalHidList& list, std::uintptr_t handle, bool own, bool foreground,
                std::int32_t dx, std::int32_t dy, bool abs, unsigned pressed,
                int scroll, bool sideways) {
    if (mode == Mode::Off || own || (mode == Mode::Probe && !foreground)) return Action::Ignore;
    pressed &= 31;
    if (mode == Mode::Reclaim) {
      // Ignore movement, releases, wheel motion and app-generated clicks.
      return pressed && known(list, handle) ? Action::Revoke : Action::Ignore;
    }
    if ((!pressed && !scroll && !dx && !dy && !abs) || !known(list, handle)) return Action::Ignore;
    if (source != handle) {
      *this = LocalMouse{Mode::Probe};
      source = handle;
    }
    if (dx || dy || abs) {
      x = dx;
      y = dy;
      absolute = abs;
    }
    for (unsigned i = 0; i < 5; ++i) {
      if (!(pressed & (1u << i))) continue;
      lastButton = i + 1;
      ++clicks;
    }
    if (scroll) {
      wheel = scroll;
      horizontal = sideways;
    }
    return Action::Display;
  }

  std::wstring reading() const {
    if (!source) return L"Mozgasd az egeret, kattints vagy görgess.";
    std::wstring s = std::wstring(absolute ? L"X " : L"ΔX ") + std::to_wstring(x) +
                     (absolute ? L"   Y " : L"   ΔY ") + std::to_wstring(y);
    if (lastButton) {
      static constexpr const wchar_t* labels[] = {L"", L"bal", L"jobb", L"középső", L"4.", L"5."};
      s += L"   ·   " + std::wstring(labels[lastButton]) + L" gomb (" + std::to_wstring(clicks) + L")";
    }
    if (wheel) s += (horizontal ? L"   ·   ↔ " : L"   ·   ↕ ") + std::to_wstring(wheel);
    return s;
  }
};

inline std::wstring mouseDetails(const LocalHidDevice& d) {
  std::wstring s;
  auto add = [&](const std::wstring& part) {
    if (!s.empty()) s += L"   ·   ";
    s += part;
  };
  if (d.vendor || d.product) {
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring model = L"0000:0000";
    for (unsigned digit = 0; digit < 4; ++digit) {
      model[3-digit] = hex[(d.vendor >> (4*digit)) & 15];
      model[8-digit] = hex[(d.product >> (4*digit)) & 15];
    }
    add(L"VID:PID " + model);
  }
  if (d.buttons) add(std::to_wstring(d.buttons) + L" gomb");
  if (d.capsKnown)
    add(L"IN/OUT/F " + std::to_wstring(d.inputBytes) + L"/" + std::to_wstring(d.outputBytes) +
        L"/" + std::to_wstring(d.featureBytes) + L" B");
  return s.empty() ? L"Nincs további eszközadat" : s;
}

}  // namespace ss
