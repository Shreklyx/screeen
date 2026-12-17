// Screen Share – remote control: this PC's game controllers, read as they are (XInput) and sent whole.
//
// While control is on and the window has the focus: each connected controller (XInput's four) read every
// millisecond on a thread of its own; a state is sent when the controller says it changed (its packet number) –
// raw sticks and triggers, no dead zone and no smoothing here (the game on the other computer applies its own).
// A controller that goes away is sent as neutral, and so is each one when the reading stops. XInput comes with Windows (XInput1_4.dll, or the older
// XInput9_1_0.dll): nothing to install. It knows Xbox-type controllers; others only through a layer that presents
// them as one (e.g. Steam Input).
#pragma once

#include <atomic>
#include <functional>
#include <thread>

#include "../common/input.h"

namespace ss {

class PadReader {
 public:
  explicit PadReader(std::function<void(const input::Event&)> send);
  ~PadReader();
  PadReader(const PadReader&) = delete;
  PadReader& operator=(const PadReader&) = delete;

  /** A controller is connected now (an empty slot is slow to ask: not for every tick). */
  static bool any();
  /** false: no XInput on this PC. */
  bool start();
  void stop();
  /** The controllers connected at the last read (bit per XInput user). */
  unsigned connected() const { return connected_.load(); }
  long long sent() const { return sent_.load(); }

 private:
  void run();
  std::function<void(const input::Event&)> send_;
  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<unsigned> connected_{0};
  std::atomic<long long> sent_{0};
};

} // namespace ss
