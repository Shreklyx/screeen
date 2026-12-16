// Screen Share – the app's side of Screeen Virtual Input (native/windows/vinput): when that driver is installed,
// a remote controller's keyboard, mouse and game controllers reach this computer as clearly identified virtual HID
// devices – read by games like any keyboard, mouse or controller – instead of SendInput's injected events.
//
// Without the driver nothing changes: Injector keeps using SendInput. With it:
//  - game controllers: for anyone signed in (a controller can't answer UAC's prompt);
//  - keyboard and mouse: only when this app runs as an administrator or the system (the driver checks), and only
//    while the input desktop is the normal one – never UAC's prompt or the sign-in screen; when that changes,
//    everything held on the virtual keyboard and mouse is let go at once.
// When the handle closes (the session ended, the app crashed) the driver releases everything and unplugs.
#pragma once

#include <windows.h>

#include <array>
#include <cstdint>

#include "../common/input.h"

class VirtualInput {
 public:
  VirtualInput() = default;
  ~VirtualInput() { close(); }
  VirtualInput(const VirtualInput&) = delete;
  VirtualInput& operator=(const VirtualInput&) = delete;

  /** Opens the driver's interface (false: not installed, or another app has it). */
  bool open();
  void close();
  bool opened() const { return h_ != INVALID_HANDLE_VALUE; }
  /** The keyboard and mouse may be used through it (an administrator's or the system's handle). */
  bool keyboard() const { return keyboard_; }

  /** Plugs the keyboard+mouse device in (once). */
  bool plugKeyboardMouse();
  /** A key by its HID usage (0x04…0xE7); false: not one of ours (the caller uses SendInput). */
  bool key(unsigned usage, bool down);
  /** Mouse buttons (ss::input::kLeft…kForward), relative motion, wheels (120 = one notch). */
  bool button(int button, bool down);
  bool move(int dx, int dy);
  bool wheel(int dy, int dx);
  /** Everything on the keyboard and mouse let go (the desktop changed, control ended). */
  void releaseKeyboardMouse();
  bool keyboardMouseHeld() const;

  /** A controller's whole state (plugged in on its first use). */
  bool pad(int index, const ss::input::Pad& p);

  /** How many reports the driver refused (unplugged, wrong length: a bug or an older driver). */
  long refused() const { return refused_; }

 private:
  bool plug(unsigned slot);
  bool report(unsigned slot, const unsigned char* r, size_t n);
  bool sendKeyboard();
  bool sendMouse(int dx, int dy, int wheel, int hwheel);

  HANDLE h_ = INVALID_HANDLE_VALUE;
  bool keyboard_ = false;
  unsigned plugged_ = 0;
  std::array<unsigned char, 29> keys_{};
  unsigned char buttons_ = 0;
  int wheelRest_ = 0, hwheelRest_ = 0; // (120ths of a notch not sent yet)
  long refused_ = 0;
};

/** The input desktop is the normal one (not UAC's secure prompt, the sign-in or the lock screen). */
bool inputDesktopIsDefault();
