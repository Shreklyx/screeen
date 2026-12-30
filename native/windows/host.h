// The sharer's pipeline on Windows: a thread captures the chosen screen, and while a viewer is
// connected encodes each new image – in H.265 (NVENC on an NVIDIA card, the GPU's own Media Foundation
// encoder on Intel / AMD, software as the last resort) or, when the sharer chose it, losslessly (SLP1) –
// and hands it to the engine; the system sound beside.
#pragma once

#include <windows.h>

#include <memory>
#include <string>

#include "engine.h"

namespace ss {

class HostPipeline {
 public:
  struct Options {
    RECT monitor{};
    int maxWidth = 0, maxHeight = 0; // the picture is never larger (keeps the aspect)
    int fps = 60;
    bool audio = true;
    // the picture's format: false – H.265 (the GPU's encoder); true – lossless SLP1 (every pixel exact,
    // only for a fast network). The sharer chooses; the engine is told the same (EngineConfig.losslessVideo).
    bool lossless = false;
  };
  struct Info {
    std::string encoder; // "NVENC", "Intel Quick Sync", "szoftveres"
    bool hardware = false;
    int width = 0, height = 0;
    double fps = 0, encodeMs = 0;
    std::string error;       // why the picture cannot go (empty: all right)
    std::string note;        // what to know about the picture ("10 bites kijelző – a megosztott kép 8 bites")
    std::string audioLayout; // "7.1", "5.1", "sztereó"; empty without sound
    std::string audioError;  // why there is no sound (no output device, …)
  };

  explicit HostPipeline(Engine& engine);
  ~HostPipeline();
  void start(const Options& options);
  /** Another screen from now on (a monitor's place on the desktop): the same share goes on with its picture. */
  void show(const RECT& monitor);
  void stop();
  /** The engine says whether anybody watches (encode only then). */
  void setStreaming(bool on);
  void keyframe();
  void setBitrate(double bps);
  Info info() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ss
