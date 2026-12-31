// What a viewer's trial run proved, for its result (--smoke-view in both apps): the pictures of all of the run, not of its
// best second, and whether the sound was heard – handed to an output that runs, not just received. Numbers and words only:
// neither the picture nor the sound is kept.
#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

#include "../common/shown_pace.h"
#include "../common/sound_state.h"
#include "json.h"

namespace ss {

/** Looked at every tenth of a second or so while it runs. */
class SoundWatch {
 public:
  void look(const sound::Here& h, double now) {
    told_ = sound::tell(h, now);
    here_ = h;
    if (at_ > 0) ms_[sound::nameOf(told_.state)] += now - at_;
    at_ = now;
  }
  /** {state, text, detail, ms: {playing: 8200, …}, source, received, refused, decoded, played, dry, level, out, rate, channels,
   *   opened} – level and out: the loudest of the last moments, 0..1. */
  Json result() const {
    Json r = Json::object(), ms = Json::object();
    for (const auto& kv : ms_) ms.set(kv.first, std::round(kv.second));
    r.set("state", sound::nameOf(told_.state)).set("text", told_.text).set("detail", told_.detail).set("ms", ms);
    r.set("source", sound::nameOf(here_.source.state));
    const sound::Flow& f = here_.flow;
    r.set("received", double(f.received)).set("refused", double(f.refused)).set("decoded", double(f.decoded)).set("played", double(f.played)).set("dry", double(f.dry));
    r.set("level", std::round(f.level * 1000) / 1000).set("out", std::round(f.out * 1000) / 1000);
    r.set("rate", here_.output.rate).set("channels", here_.output.channels).set("opened", here_.output.opened);
    return r;
  }

 private:
  sound::Told told_;
  sound::Here here_;
  std::map<std::string, double> ms_;
  double at_ = 0;
};

inline Json toJson(const ShownPace::Summary& p) {
  const auto round = [](double v) { return std::round(v * 100) / 100; };
  return Json::object().set("frames", double(p.frames)).set("seconds", round(p.seconds)).set("fps", round(p.fps)).set("medianMs", round(p.medianMs))
      .set("p95Ms", round(p.p95Ms)).set("p99Ms", round(p.p99Ms)).set("longestMs", round(p.longestMs)).set("stalls", double(p.stalls)).set("stalledMs", round(p.stalledMs));
}

}  // namespace ss
