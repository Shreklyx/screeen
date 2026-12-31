#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "engine.h"
#include "sound_state.h"

namespace ss {

struct MacDisplay {
  uint32_t id;
  std::string name; // "1. képernyő (2560×1440)"
  int width, height;
};
std::vector<MacDisplay> listDisplays();

class MacHost {
 public:
  struct Options {
    uint32_t display = 0; // 0: the main display
    int maxWidth = 0, maxHeight = 0;
    int fps = 60;
    bool audio = true;
    // Explicit experimental HDR/PQ opt-in; SDR remains the interoperable default.
    bool hdr = false;
    // The picture's format: false – H.265 (VideoToolbox, the default); true – lossless SLP1 (BGRA8 sRGB
    // SDR, every pixel exact, only for a fast network; hdr is not used with it).
    bool lossless = false;
  };
  struct Info {
    std::string encoder = "VideoToolbox HEVC";
    bool hardware = false;
    bool ended = false; // system stop or permission withdrawn, must start a new share
    int width = 0, height = 0;
    double fps = 0, encodeMs = 0;
    uint64_t dropped = 0; // captured frames superseded before encoding
    std::string error;
    std::string audioLayout;
    int audioBuffers = 0, audioPackets = 0; // what ScreenCaptureKit gave / what went out
    std::string audioNote;                  // why sound did not go (diagnostics)
    uint64_t audioMissing = 0;              // samples (of one channel) lost where the capture had a gap
    sound::Source sound;                    // what the viewers are told of it (Engine::setSound)
  };

  explicit MacHost(Engine& engine);
  ~MacHost();
  void start(const Options& options);
  /** Another display from now on (0: the main one): the same share goes on with its picture. */
  void show(uint32_t display);
  void stop();
  void setStreaming(bool on);
  void keyframe();
  void setBitrate(double bps);
  Info info() const;

 private:
  friend struct MacHostStopTest;
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

}  // namespace ss
