#pragma once

#include <atomic>
#include <cstdint>

namespace ss {

// The clicks this app injects come back as raw input too, and without a device handle: just as a precision
// touchpad's. Ours carry a mark. Should Windows not hand the mark back, they are told from a click made at this
// computer by count: a press that was sent and has not come back yet is ours.
class OwnPresses {
 public:
  // The engine's thread, buttons 1…5: before the press is sent, and if Windows refused it.
  void sent(int button) { count(button, 1); }
  void refused(int button) { count(button, -1); }

  // The window's thread, from here on. Listening starts: what was sent before it does not come back.
  void listen() {
    for (int i = 0; i < 5; ++i) back_[i] = sent_[i].load();
  }
  // Of the buttons pressed by input without a device (bit 0: button 1), those that are not ours.
  unsigned others(unsigned pressed, bool marked) {
    if (marked) marks_ = true; // (the mark does come back: from now on it alone decides)
    if (marks_) return marked ? 0 : pressed;
    for (int i = 0; i < 5; ++i) {
      if (!(pressed & (1u << i)) || std::int32_t(sent_[i].load() - back_[i]) <= 0) continue;
      ++back_[i];
      pressed &= ~(1u << i);
    }
    return pressed;
  }

 private:
  void count(int button, int n) {
    if (button >= 1 && button <= 5) sent_[button - 1].fetch_add(std::uint32_t(n));
  }
  std::atomic<std::uint32_t> sent_[5] = {};
  std::uint32_t back_[5] = {};
  bool marks_ = false;
};

}  // namespace ss
