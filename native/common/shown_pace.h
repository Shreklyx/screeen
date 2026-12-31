// How evenly the pictures reached the screen: every one that was shown is counted with the time since the one before it.
// The best moment of a run says nothing about the rest of it – this is about all of it, in a few KB however long it was.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace ss {

class ShownPace {
 public:
  static constexpr double kStallMs = 250; // nothing new for so long: the picture stood (a still screen looks the same)

  struct Summary {
    uint64_t frames = 0;
    double seconds = 0;    // from the first one to the last one – and to `now`, if that is given
    double fps = 0;        // the average of all of that time
    double medianMs = 0, p95Ms = 0, p99Ms = 0, longestMs = 0; // between two pictures
    uint64_t stalls = 0;   // how many times kStallMs went by without one
    double stalledMs = 0;  // … for so long altogether
  };

  void shown(double nowMs) {
    if (frames_++) gap(nowMs - last_);
    else first_ = nowMs;
    last_ = nowMs;
  }

  /** now: the time since the last picture counts too (a picture that has frozen is no even one). 0: it does not. */
  Summary summary(double now = 0) const {
    Summary s;
    s.frames = frames_;
    if (!frames_) return s;
    const double open = now > last_ ? now - last_ : 0; // (not over yet)
    s.seconds = (last_ - first_ + open) / 1000;
    s.fps = s.seconds > 0 ? double(frames_ - 1) / s.seconds : 0;
    s.medianMs = at(0.5);
    s.p95Ms = at(0.95);
    s.p99Ms = at(0.99);
    s.longestMs = std::max(longest_, open);
    s.stalls = stalls_ + (open >= kStallMs);
    s.stalledMs = stalled_ + (open >= kStallMs ? open : 0);
    return s;
  }

  void clear() { *this = ShownPace(); }

 private:
  // half a millisecond each up to 250 ms, all the longer ones in the last (their exact length: longest_)
  static constexpr double kStep = 0.5;
  static constexpr int kSteps = int(kStallMs / kStep) + 1;

  void gap(double ms) {
    ms = std::max(0.0, ms);
    longest_ = std::max(longest_, ms);
    if (ms >= kStallMs) {
      stalls_++;
      stalled_ += ms;
    }
    counts_[size_t(std::min(int(ms / kStep), kSteps - 1))]++;
  }
  /** So long or shorter was this part of the gaps (to half a millisecond). */
  double at(double part) const {
    const uint64_t all = frames_ - 1;
    if (!all) return 0;
    const uint64_t rank = std::max<uint64_t>(1, uint64_t(part * double(all) + 0.999999));
    uint64_t seen = 0;
    for (int i = 0; i < kSteps; i++) {
      seen += counts_[size_t(i)];
      if (seen >= rank) return i == kSteps - 1 ? longest_ : std::min(longest_, (i + 1) * kStep);
    }
    return longest_;
  }

  uint64_t frames_ = 0, stalls_ = 0;
  double first_ = 0, last_ = 0, longest_ = 0, stalled_ = 0;
  std::array<uint32_t, size_t(kSteps)> counts_{};
};

}  // namespace ss
