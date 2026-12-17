// Screen Share – remote control on Windows: what the controlling (paired) device sends, pressed on this computer.
//
// SendInput, as the person's own keyboard and mouse – nothing hidden, no driver, no virtual device: Windows' own
// rules stay. A window running as administrator (or UAC's prompt, the lock screen, Ctrl+Alt+Del's screen) takes no
// input from a normal program: there the remote control stops working, and that is shown, not worked around.
// Keys go by their place (scancode): this computer's own keyboard layout makes the letter.
#pragma once

#include <windows.h>

#include <atomic>

#include "../common/input.h"
#include "own_presses.h"

class Injector {
 public:
  // Our own presses carry this (a viewer window on this same computer leaves them alone).
  static constexpr ULONG_PTR kMark = 0x53534950; // "SSIP"

  /** The shared screen, in virtual-desktop pixels: absolute positions land on it. */
  explicit Injector(RECT monitor) : monitor_(monitor) {}

  /** One event (the engine's thread). */
  void apply(const ss::input::Event& e);

  /** How many presses Windows refused (an administrator window or a secure screen has the focus). */
  long refused() const { return refused_.load(); }

  /** The presses sent, to know them when they come back as raw input (see "Helyi egér elsőbbsége"). */
  ss::OwnPresses presses;

 private:
  bool send(INPUT* in, UINT n);
  RECT monitor_;
  std::atomic<long> refused_{0};
};
