// The viewer's sound on a Mac: what comes from the other computer, played on the output that is chosen in macOS.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "sound_state.h"

namespace ss {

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
  /** What has come and what was handed to the output, and how the output does: what did not work, if anything. It is tried
   *  again by itself – and opened anew when another output is chosen, or when it stops asking for sound. */
  sound::Flow flow() const;
  sound::Output output() const;

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

}  // namespace ss
