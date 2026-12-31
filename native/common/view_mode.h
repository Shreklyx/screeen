// How the apps show another computer: on the Mac over the whole screen and back, and the way back to this Mac (left Control +
// left Option); on both when this computer's own arrow is out of sight. The rules alone, without a window, so that each can be
// tried (tests/view_mode_test.cpp); mac/main_mac.mm and windows/main.cpp do what they say.
#pragma once

#include <cstdint>

namespace ss::view {

constexpr uint32_t kLeftControl = 0x0001, kLeftOption = 0x0020; // (NSEvent's device flags: which side)

/** Left Control + left Option, whichever comes first: once for each time the two go down together. */
class WayBack {
 public:
  /** The window's own modifier event: true when it completes the two. */
  bool flags(uint32_t f) {
    if ((f & kLeftControl) && (f & kLeftOption)) return take();
    done_ = false;
    return false;
  }
  /** The raw reading (capture_mac) saw the two: true, unless the window's event was here first. */
  bool take() {
    if (done_) return false;
    return done_ = true;
  }

 private:
  bool done_ = false;
};

/** The window over the whole screen and back. macOS animates it, and hears nothing meanwhile: what is asked for then
 *  waits, and never turns the window the other way. enter() and leave() answer whether to toggle the window now. */
class FullScreen {
 public:
  enum class Phase { Window, Entering, Full, Leaving };
  Phase phase() const { return phase_; }
  /** From the first moment of going there to the first one of coming back. */
  bool on() const { return phase_ == Phase::Entering || phase_ == Phase::Full; }
  bool moving() const { return phase_ == Phase::Entering || phase_ == Phase::Leaving; }

  bool enter() const { return phase_ == Phase::Window; }
  bool leave(double nowMs) {
    if (phase_ == Phase::Entering) back_ = true; // (once it is there)
    if (phase_ != Phase::Full || (askedAt_ && nowMs - askedAt_ < 1500)) return false; // (asked already – but never only once)
    askedAt_ = nowMs;
    return true;
  }

  // what macOS says, whoever asked for it: its own ways out are never turned around
  void willEnter() { phase_ = Phase::Entering, back_ = false, askedAt_ = 0; }
  /** true: the way back was asked for meanwhile */
  bool didEnter() {
    phase_ = Phase::Full;
    const bool back = back_;
    back_ = false;
    return back;
  }
  void willLeave() { phase_ = Phase::Leaving; }
  void didLeave() { phase_ = Phase::Window, back_ = false, askedAt_ = 0; }
  void couldNotEnter() { didLeave(); }
  void couldNotLeave() { phase_ = Phase::Full, back_ = false, askedAt_ = 0; }

 private:
  Phase phase_ = Phase::Window;
  bool back_ = false;
  double askedAt_ = 0;
};

/** Where this computer's pointer is, and what the window does. */
struct Pointer {
  bool front = false;     // the window has the keyboard, and no question of its own over it
  bool picture = false;   // a live picture shows
  bool driving = false;   // our mouse and keyboard go to the other computer,
  bool held = false;      // … the pointer standing still (a remote game)
  bool full = false;      // over the whole screen
  bool over = false;      // over the picture's view: not another window, nor our own controls, chat or menu
  bool onPicture = false; // … on the picture, not on the black beside it
  bool cameBack = false;  // the way back was pressed: this computer's arrow, before the window is back
};

/** The other computer's pointer is in its picture (or a game hid it): ours must not show over it. */
inline bool arrowHidden(const Pointer& p) {
  if (!p.front || !p.picture) return false;
  if (p.driving && p.held) return true;
  if (p.cameBack || !p.over) return false;
  return p.full || (p.driving && p.onPicture);
}

}  // namespace ss::view
