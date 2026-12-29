#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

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

 private:
  friend struct MacPlayerTest;
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

class MacAudioOut {
 public:
  MacAudioOut();
  ~MacAudioOut();
  void push(int sub, const uint8_t* data, size_t n, double tsUs);
  std::string status() const;
  void setVolume(float v);
  /** Spatial sound for headphones (common/spatial.h) – with AirPods (macOS 14+) it follows the head:
   *  the speakers stay where they are while the head turns. */
  void setSpatial(bool on);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ss
