// Screen Share – remote control from a Mac: this Mac's own keyboard and mouse, read raw (IOHIDManager).
//
// While the viewer has control and its picture was clicked: the keyboard's HID usages as they are (page 7 – the
// very codes the protocol sends, no translation), the mouse's own relative motion (counts, before macOS'
// acceleration), its buttons and wheel – each value as the device reports it, at the device's own rate (up to
// 8000 Hz where the mouse does that), on a thread of its own. X and Y of one report go as one move; nothing else is
// held back, smoothed or merged.
//
// macOS lets a program read the keyboard this way only with the Input Monitoring permission (System Settings >
// Privacy & Security). Without it the keyboard comes from the window's own key events instead (the app says so);
// In automatic mode the window handles the pointer if no usable relative mouse is attached.
// When a particular HID mouse is selected, losing it ends capture instead of using another device.
// The window swallows what it captures only while it is the key window and the capture is on.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../common/input.h"

namespace ss {

class MacInputCapture {
 public:
  struct Options {
    bool keyboard = true;  // the keyboard's usages
    bool mouse = false;    // the mouse's raw motion, buttons and wheel (gaming); false: the window gives the pointer
    uint64_t mouseToken = 0; // 0 = automatic. Otherwise require this particular attached mouse.
  };
  struct MouseSource {
    uint64_t token; // local registry entry, valid only for this attachment. Never persisted or sent.
    std::string name;
  };
  /** Snapshot of usable relative pointing devices. Does not start input capture. */
  static std::vector<MouseSource> mouseSources();
  // Both callbacks run on the capture thread. On left Ctrl + left Option or device loss,
  // an empty snapshot goes out, then release asks the UI to stop capture asynchronously.
  MacInputCapture(std::function<void(const input::Event&)> send, std::function<void()> release);
  ~MacInputCapture();
  MacInputCapture(const MacInputCapture&) = delete;
  MacInputCapture& operator=(const MacInputCapture&) = delete;

  /** Starts reading. Returns what is read raw: "keyboard,mouse", "mouse", "keyboard" or "" (nothing: the window's
   *  events stand in for it in automatic mode). No capture starts if a required mouse is unavailable. */
  std::string start(const Options& o);
  void stop();
  bool mouseLost() const;  // (the chosen mouse went away)
  bool deviceLost() const; // (a keyboard or a mouse did: the capture ended with it)

  /** Input Monitoring: "granted", "denied" or "unknown" (not asked yet). */
  static std::string keyboardAccess();
  /** Asks for it (macOS shows its prompt once; afterwards only System Settings changes it). */
  static void requestKeyboardAccess();

  /** Events sent since start (the capture's own count). */
  long long sent() const;

 private:
  friend struct MacInputCaptureTest;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/** Says when a keyboard of this Mac goes away (pulled out, its battery empty). It looks at the list of devices only and reads
 *  no key, so it needs no permission. A remote game holds the pointer still, and left Control + left Option gives it back:
 *  without a keyboard nothing would. (With Input Monitoring MacInputCapture itself sees it.) */
class MacKeyboardWatch {
 public:
  explicit MacKeyboardWatch(std::function<void()> gone); // called on the main thread, once
  ~MacKeyboardWatch();
  MacKeyboardWatch(const MacKeyboardWatch&) = delete;
  MacKeyboardWatch& operator=(const MacKeyboardWatch&) = delete;
  /** How many are watched (one keyboard can count as more). */
  int count() const;

 private:
  friend struct MacInputCaptureTest;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/** This Mac's game controllers (GameController framework: Xbox, PlayStation and MFi controllers), each change sent
 *  as the controller's whole state (XInput's layout) from a queue of their own while started. Up to four, in the
 *  order macOS lists them; one that goes away is sent as neutral, and so is each one when the reading stops. */
class MacPadReader {
 public:
  explicit MacPadReader(std::function<void(const input::Event&)> send);
  ~MacPadReader();
  MacPadReader(const MacPadReader&) = delete;
  MacPadReader& operator=(const MacPadReader&) = delete;
  void start();
  void stop();
  static bool any();     // (this Mac has such a controller now)
  int connected() const; // (controllers with a gamepad profile now)
  long long sent() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace ss
