// Screen Share – remote control on the Mac: what the controlling (paired) device sends, pressed on this Mac.
//
// Quartz events (CGEventPost), as the person's own mouse and keyboard would be – nothing hidden, no driver, no
// virtual device, and each event says it is ours (kCGEventSourceUserData). macOS's own rules stay: posting needs
// the Accessibility permission (System Settings > Privacy & Security > Accessibility), which only the owner can
// give, and the lock screen and password fields with secure input take nothing from a program. Without the
// permission, control is refused with why "permission" (blocked()), not tried in vain.
// Keys go by their place (the Mac's virtual key code): this Mac's own keyboard layout makes the letter. Text (typed on a
// phone) goes as the characters it is.
#pragma once

#include <CoreGraphics/CoreGraphics.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include "../common/input.h"

namespace ss {

class MacInjector {
 public:
  // Our own events carry this (a viewer on this same Mac leaves them alone).
  static constexpr int64_t kMark = 0x53534950; // "SSIP"

  MacInjector();
  ~MacInjector();
  MacInjector(const MacInjector&) = delete;
  MacInjector& operator=(const MacInjector&) = delete;

  /** The shared display (CGDirectDisplayID; 0: the main one): absolute positions land on it. */
  void setDisplay(uint32_t display) { display_ = display; }

  /** One event (the engine's thread, one at a time). */
  void apply(const input::Event& e);

  /** Why input cannot be applied now ("permission": no Accessibility permission), or "" – asked when control
   *  is asked for. */
  static std::string blocked();

  /** How this Mac's own keyboard repeats a key held down: { until the first one, between two }, in ms (0: it does not). */
  static std::pair<double, double> keyRepeat();

  /** Tests: the events are given here, and not posted. */
  std::function<void(CGEventRef)> instead;

  /** Events posted so far (diagnostics, CI). */
  long posted() const { return posted_.load(); }

 private:
  struct Impl;
  Impl* impl_;
  std::atomic<uint32_t> display_{0};
  std::atomic<long> posted_{0};
};

}  // namespace ss
