// Screen Share – remote control on Windows: what the controlling (paired) device sends, pressed on this computer.
//
// SendInput, as the person's own keyboard and mouse – nothing hidden: Windows' own rules stay. A window running as
// administrator (or UAC's prompt, the lock screen, Ctrl+Alt+Del's screen) takes no input from a normal program:
// there the remote control stops working, and that is shown, not worked around. Keys go by their place (scancode):
// this computer's own keyboard layout makes the letter.
//
// Where the Screeen Virtual Input driver is installed (vinput_client.h), the same events go through its clearly
// identified virtual HID devices instead: game controllers always; the keyboard and the relative mouse only when
// the driver allows it (this app as administrator or the system) and only on the normal desktop. Absolute pointer
// moves (remote desktop) stay SendInput.
#pragma once

#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <utility>

#include "../common/input.h"
#include "own_presses.h"
#include "vinput_client.h"

class Injector {
 public:
  // Our own presses carry this (a viewer window on this same computer leaves them alone).
  static constexpr ULONG_PTR kMark = 0x53534950; // "SSIP"

  /** The shared screen, in virtual-desktop pixels: absolute positions land on it. */
  explicit Injector(RECT monitor) : monitor_(monitor) { vin_.open(); }

  /** Another screen is shared from now on (any thread). */
  void setMonitor(const RECT& monitor) {
    std::lock_guard<std::mutex> l(mu_);
    monitor_ = monitor;
  }

  /** One event (the engine's thread). */
  void apply(const ss::input::Event& e);

  /** How this computer's own keyboard repeats a key held down: { until the first one, between two }, in ms. */
  static std::pair<double, double> keyRepeat();

  /** Control is about to be granted (the engine's thread): how many controllers this computer presents (the
   *  virtual devices are plugged in now, so the first presses are not lost while Windows sets them up). */
  int prepare();

  /** Through the virtual devices: "keyboard, mouse and controllers", "controllers", or "" (SendInput only). */
  const char* virtualDevices() const;

  /** How many presses Windows refused (an administrator window or a secure screen has the focus). */
  long refused() const { return refused_.load(); }

  /** The presses sent, to know them when they come back as raw input (see "Helyi egér elsőbbsége"). */
  ss::OwnPresses presses;

 private:
  bool send(INPUT* in, UINT n);
  bool virtualKeyboard(); // the keyboard/mouse may go through the driver now (else SendInput)
  void write(const std::string& text);
  void press(wchar_t c); // (a shortcut: the key that writes this character here)
  std::mutex mu_;
  RECT monitor_; // (mu_)
  unsigned modifiers_ = 0; // Ctrl, Shift, Alt, Windows held by the controlling device: bit usage − 0xE0
  VirtualInput vin_;
  std::atomic<long> refused_{0};
};
