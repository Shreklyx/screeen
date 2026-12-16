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
// the mouse's raw motion needs no permission. Nothing is seized or hidden: the devices stay the Mac's own; the
// window swallows what it captures only while it is the key window and the capture is on.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "../common/input.h"

namespace ss {

class MacInputCapture {
 public:
  struct Options {
    bool keyboard = true;  // the keyboard's usages
    bool mouse = false;    // the mouse's raw motion, buttons and wheel (gaming); false: the window gives the pointer
  };
  // send: every event, on the capture's thread (Engine::sendInput is safe there). release: both left Ctrl and left
  // Option are down – give the keyboard and mouse back (called on the capture's thread; the event is not sent).
  MacInputCapture(std::function<void(const input::Event&)> send, std::function<void()> release);
  ~MacInputCapture();
  MacInputCapture(const MacInputCapture&) = delete;
  MacInputCapture& operator=(const MacInputCapture&) = delete;

  /** Starts reading. Returns what is read raw: "keyboard,mouse", "mouse", "keyboard" or "" (nothing: the window's
   *  events stand in for it). */
  std::string start(const Options& o);
  void stop();

  /** Input Monitoring: "granted", "denied" or "unknown" (not asked yet). */
  static std::string keyboardAccess();
  /** Asks for it (macOS shows its prompt once; afterwards only System Settings changes it). */
  static void requestKeyboardAccess();

  /** Events sent since start (the capture's own count). */
  long long sent() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/** This Mac's game controllers (GameController framework: Xbox, PlayStation and MFi controllers), each change sent
 *  as the controller's whole state (XInput's layout) from a queue of their own while started. Up to four, in the
 *  order macOS lists them; one that goes away is sent as neutral. */
class MacPadReader {
 public:
  explicit MacPadReader(std::function<void(const input::Event&)> send);
  ~MacPadReader();
  MacPadReader(const MacPadReader&) = delete;
  MacPadReader& operator=(const MacPadReader&) = delete;
  void start();
  void stop();
  int connected() const; // (controllers with a gamepad profile now)
  long long sent() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace ss
