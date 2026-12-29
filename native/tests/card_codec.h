// The app's own way of a picture – pacing and hardware encoder at the sharer, hardware decoder and drawing at the
// viewer – with the test card put in where the screen's capture would be. For ss-cli: what it measures between two
// computers is then the real codec of each (native/mac/card_codec_mac.mm; the other systems have none here yet).
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "engine.h"
#include "testcard.h"

namespace card {

struct Sharer {
  virtual ~Sharer() = default;
  virtual void picture(const View& v, double shownMs) = 0; // as if the screen had shown it then
  virtual void setStreaming(bool on) = 0;
  virtual void keyframe() = 0;
  virtual void setBitrate(double bps) = 0;
  virtual ss::Json about() const = 0; // the encoder, whether it is hardware, how long a picture takes
};
struct Player {
  virtual ~Player() = default;
  virtual void push(const uint8_t* data, size_t n, bool key, double captureMs) = 0;
  virtual void detach() = 0; // no more calls after this
  virtual ss::Json about() const = 0;
};
/** Every decoded picture, when it went to the screen (a thread of the decoder's). */
using Seen = std::function<void(const View& picture, double captureMs)>;

#ifdef SS_CARD_CODEC
std::unique_ptr<Sharer> openSharer(ss::Engine& engine, int width, int height, int fps, std::string& why);
std::unique_ptr<Player> openPlayer(Seen seen, std::function<double()> clockOffset, std::function<void()> needKeyframe);
#else
inline std::unique_ptr<Sharer> openSharer(ss::Engine&, int, int, int, std::string& why) { why = "no H.265 encoder in this build"; return nullptr; }
inline std::unique_ptr<Player> openPlayer(Seen, std::function<double()>, std::function<void()>) { return nullptr; }
#endif

}  // namespace card
