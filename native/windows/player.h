// The viewer's picture on Windows: each SLP1 frame decoded on the processor (pixel_lossless) into a
// texture, and a Direct3D 11 flip-model swap chain that shows every decoded frame the moment it is
// ready – no frame queue, tearing allowed, at most one frame of latency.
#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>

#include "shown_pace.h"

namespace ss {

class VideoPlayer {
 public:
  struct Stats {
    int width = 0, height = 0;
    double fps = 0;         // frames shown per second
    double latencyMs = -1;  // capture on the sharer → on this screen (median of the last second)
    bool hardware = false;  // decoded on the GPU
  };

  /** window: a child window the picture fills (letterboxed). */
  explicit VideoPlayer(HWND window);
  static bool hevcSupported();
  ~VideoPlayer();
  VideoPlayer(const VideoPlayer&) = delete;
  VideoPlayer& operator=(const VideoPlayer&) = delete;

  /** The sharer's clock minus ours (from the engine), for the latency. */
  std::function<double()> clockOffset;
  /** The decoder cannot go on without a keyframe. */
  std::function<void()> needKeyframe;

  /** An independent SLP1 frame – any thread (dropped once detached). */
  void push(const uint8_t* data, size_t n, bool key, double captureMs);
  /** The decoding thread stops: no more calls to clockOffset / needKeyframe after this returns
   *  (call it before the engine goes; the picture stays until the player is destroyed). */
  void detach();
  /** The window changed size. */
  void resized();
  /** Forgets the stream (a new connection starts with a keyframe). */
  void reset();
  Stats stats() const;
  /** Every picture handed to the screen so far, not only the last second's (up to now: one that stands counts too). */
  ShownPace::Summary pace() const;
  /** A picture is on the screen (the window can be shown). */
  bool hasPicture() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ss
