#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "shown_pace.h"

#ifdef __OBJC__
@class CALayer;
#else
typedef struct objc_object CALayer;
#endif

namespace ss {

class MacPlayer {
 public:
  struct Stats {
    int width = 0, height = 0;
    double fps = 0;
    double latencyMs = -1, latency95Ms = -1, latency99Ms = -1; // capture to Metal drawable presentation
    uint64_t dropped = 0, rejected = 0;
    uint64_t displayed = 0; // the display itself said of so many pictures that they were on it (Metal; none in a hidden window)
    bool hardware = false; // SLP1 decode runs on the CPU
    bool metal = false; // drawn with Metal (its shader compiled), not handed to Core Animation
  };
  explicit MacPlayer(CALayer* layer);
  ~MacPlayer();
  std::function<double()> clockOffset; // the engine's; read in stats()
  std::function<void()> needKeyframe;
  /** An independent SLP1 frame – any thread. */
  void push(const uint8_t* data, size_t n, bool key, double captureMs);
  /** No more calls to clockOffset / needKeyframe after this returns (before the engine goes). */
  void detach();
  Stats stats() const;
  /** The picture's own size alone, in its pixels (0: none yet) – asked for at every move of the mouse. */
  void pictureSize(int& width, int& height) const;
  /** Every picture handed to the screen so far, not only the last second's (up to now: one that stands counts too). */
  ShownPace::Summary pace() const;

 private:
  friend struct MacPlayerTest;
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

}  // namespace ss
