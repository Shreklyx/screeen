// What a sharer says of its sound (common/sound_state.h, Source), as it goes to the viewers in a control message:
// {"sound": {"state": "failed", "step": "busy", "code": "0x8889000A"}} – no name of an output or of anything else on that
// computer. What comes is another computer's word: only what is known is taken, and no longer than it can be.
#pragma once

#include "../common/sound_state.h"
#include "json.h"

namespace ss::sound {

inline Json toJson(const Source& s) {
  Json j = Json::object();
  j.set("state", nameOf(s.state));
  if (s.state == Source::State::Failed) {
    j.set("step", s.why.step.substr(0, 16));
    if (!s.why.code.empty()) j.set("code", s.why.code.substr(0, 48));
  }
  if (s.state == Source::State::Silent && s.elsewhere) j.set("elsewhere", true);
  return j;
}

inline Source sourceFrom(const Json& j) {
  Source s;
  if (!j.isObject() || !j["state"].isString()) return s;
  s.state = stateOf(j["state"].str());
  const auto word = [](const Json& v, size_t most) {
    std::string w;
    if (v.isString())
      for (const char c : v.str())
        if (w.size() < most && c >= 0x20 && c < 0x7f) w += c;
    return w;
  };
  if (s.state == Source::State::Failed) {
    s.why.step = word(j["step"], 16);
    if (s.why.step.empty()) s.why.step = "start"; // (it did not work, whatever it was)
    s.why.code = word(j["code"], 48);
  }
  s.elsewhere = s.state == Source::State::Silent && j["elsewhere"].b(false);
  return s;
}

}  // namespace ss::sound
