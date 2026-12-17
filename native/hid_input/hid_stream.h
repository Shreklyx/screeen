#pragma once

#include "hid_descriptor.h"

namespace ss::hid {

// One instance per approved session. The sink consumes each report synchronously.
// On failure the owner should release both collections and stop the session.
class Stream {
 public:
  template<class Sink>
  bool apply(const input::Event& event, Sink&& sink) {
    switch (event.type) {
      case input::kWheel: {
        if (!fits16(event.a) || !fits16(event.b)) return false;
        // The descriptor has only a vertical wheel. Preserve fractional notches
        // across packets and split a large delta into legal signed HID values.
        const int steps = remainder_ + event.a;
        remainder_ = steps % 120;
        for (int ticks = steps / 120; ticks != 0;) {
          const int part = std::clamp(ticks, -127, 127);
          reports_.mouse.wheel = static_cast<int8_t>(part);
          if (!sendMouse(sink)) return false;
          ticks -= part;
        }
        return true;
      }
      case input::kMoveRel:
        if (!fits16(event.a) || !fits16(event.b)) return false;
        [[fallthrough]];
      case input::kButton:
        return reports_.apply(event) && sendMouse(sink);
      case input::kKey:
        return reports_.apply(event) && sendKeyboard(sink);
      case input::kState:
        // The protocol uses mouse bits 1..5 and reserves keyboard usages 0..3.
        if ((event.buttons & ~0x3e) || (event.keys[0] & 0x0f)) return false;
        return reports_.apply(event) && sendBoth(sink);
      default:
        return false;
    }
  }

  template<class Sink>
  bool release(Sink&& sink) {
    remainder_ = 0;
    reports_.releaseAll();
    return sendBoth(sink);
  }

 private:
  Reports reports_;
  int remainder_ = 0;
  static bool fits16(int32_t value) { return value >= -32768 && value <= 32767; }

  template<class Sink>
  bool sendMouse(Sink& sink) {
    const auto report = encodeMouse(reports_.mouse);
    reports_.clearTransient();
    return sink(report.data(), report.size());
  }

  template<class Sink>
  bool sendKeyboard(Sink& sink) {
    const auto report = encodeKeyboard(reports_.keyboard);
    return sink(report.data(), report.size());
  }

  template<class Sink>
  bool sendBoth(Sink& sink) {
    const bool mouse = sendMouse(sink);
    const bool keyboard = sendKeyboard(sink);
    return mouse && keyboard;
  }
};

} // namespace ss::hid
