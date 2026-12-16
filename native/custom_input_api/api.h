#pragma once
#include "../common/input.h"
#include <functional>
#include <cstdint>
#include <utility>
#include <cmath>
namespace ss::custom_input_api {
// Transport-independent API for authorized remote input sessions.
// This does not create physical HID events or circumvent game input restrictions.
class Session {
 public:
  using Apply = std::function<void(const ss::input::Event&)>;
  explicit Session(Apply apply) : apply_(std::move(apply)) {}
  void grant(uint64_t controller, double now_ms) {
    revoke();
    if (!std::isfinite(now_ms)) return;
    controller_=controller; active_=true; last_ms_=now_ms;
  }
  bool submit(uint64_t controller, const ss::input::Event& event, double now_ms) {
    tick(now_ms);
    if (!active_ || controller != controller_ || now_ms < last_ms_) return false;
    if (!ss::input::eventSize(event.type)) return false;
    if (event.type == ss::input::kMoveRel && (event.a < -32768 || event.a > 32767 || event.b < -32768 || event.b > 32767)) return false;
    if (event.type == ss::input::kButton && (event.a < 1 || event.a > 5 || (event.b != 0 && event.b != 1))) return false;
    if (event.type == ss::input::kKey && (event.a < 4 || event.a > 255 || (event.b != 0 && event.b != 1))) return false;
    last_ms_=now_ms;
    held_.note(event); // Single presses and full snapshots use the same state.
    apply_(event); return true;
  }
  void tick(double now_ms) {
    if (active_ && (!std::isfinite(now_ms) || now_ms-last_ms_ > ss::input::kQuietMs)) revoke();
  }
  void revoke() {
    if (!active_) return;
    const auto state = held_.state();
    active_=false; controller_=0; held_.clear();
    for (int b=ss::input::kLeft; b<=ss::input::kForward; ++b)
      if (state.buttons & (1u<<b)) apply_({ss::input::kButton, b, 0});
    for (int k=4; k<256; ++k)
      if (state.keys[k/8] & (1u<<(k%8))) apply_({ss::input::kKey, k, 0});
  }
  bool active() const { return active_; }
 private:
  Apply apply_; uint64_t controller_=0; bool active_=false; double last_ms_=0;
  ss::input::Held held_;
};
}
