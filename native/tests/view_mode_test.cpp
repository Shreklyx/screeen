// The rules of common/view_mode.h alone: the way back (left Control + left Option), the window over the whole screen and
// back, and when this Mac's own arrow is hidden.
#include <cstdio>
#include <initializer_list>

#include "../common/view_mode.h"

using namespace ss::view;

static int failures = 0;
static void check(bool ok, const char* what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failures;
}

int main() {
  constexpr uint32_t kRightControl = 0x2000, kRightOption = 0x0040, kLeftShift = 0x0002, kLeftCommand = 0x0008;
  constexpr uint32_t both = kLeftControl | kLeftOption;

  { // the two keys
    WayBack w;
    check(!w.flags(kLeftControl) && w.flags(both), "Control, then Option: at the second one");
    check(!w.flags(both) && !w.flags(both | kLeftShift) && !w.flags(both), "held down: only once");
    check(!w.flags(kLeftOption) && !w.flags(0), "let go of: nothing more");
    check(!w.flags(kLeftOption) && w.flags(both), "Option, then Control: the same");
    check(!w.flags(kLeftControl) && w.flags(both), "one of them pressed again: once more");
    w.flags(0);
    bool other = false;
    for (uint32_t f : {kRightControl | kRightOption, kLeftControl | kRightOption, kRightControl | kLeftOption, // (AltGr: left Control + right Option)
                       kLeftControl | kLeftShift, kLeftOption | kLeftCommand, kLeftControl, kLeftOption, 0u})
      other = other || w.flags(f);
    check(!other, "the right-hand ones, one of each side and other pairs: never");
    check(w.take() && !w.flags(both), "seen in the raw reading first: the window's event does not repeat it");
    w.flags(0);
    check(w.flags(both) && !w.take(), "… nor the other way round");
  }

  { // the window
    using Phase = FullScreen::Phase;
    FullScreen s;
    check(s.enter() && !s.leave(1000) && !s.on(), "in a window: only one way to go");
    s.willEnter();
    check(!s.enter() && s.on() && s.moving(), "on the way there: not asked for again");
    check(!s.didEnter() && s.phase() == Phase::Full && !s.enter(), "there; asking for it again is no way out");
    check(s.leave(2000) && !s.leave(2001) && !s.leave(3400), "the way back: asked for once");
    check(s.leave(3600), "… but again, if macOS did not answer");
    s.willLeave();
    check(!s.on() && !s.leave(3700) && !s.enter(), "on the way back: nothing turns it around");
    s.didLeave();
    check(s.enter() && s.phase() == Phase::Window, "back in its window");

    s.willEnter();
    check(!s.leave(5000) && !s.leave(5001) && s.didEnter(), "the way back asked for on the way there: carried out once it is there");
    check(s.leave(5002), "… right away");
    s.willLeave();
    s.couldNotLeave();
    check(s.phase() == Phase::Full && s.leave(5003), "it could not leave: it can be asked again at once");
    s.willLeave();
    s.didLeave();
    s.willEnter();
    s.leave(6000);
    s.couldNotEnter();
    check(s.phase() == Phase::Window && s.enter(), "it could not go there: a window as before");
    s.willEnter();
    check(!s.didEnter(), "… and what was asked for then is forgotten");
    s.willLeave(); // (macOS' own way: the green button, its menu)
    s.didLeave();
    check(s.phase() == Phase::Window, "a way out of macOS' own is not turned around");
  }

  { // the arrow
    Pointer seen;
    seen.front = seen.picture = seen.over = seen.onPicture = true;
    auto with = [&](auto change) {
      Pointer p = seen;
      change(p);
      return arrowHidden(p);
    };
    check(!arrowHidden(seen), "watching in a window: this Mac's arrow is there");
    check(with([](Pointer& p) { p.full = true; }) && with([](Pointer& p) { p.full = true, p.onPicture = false; }), "over the whole screen: hidden, over the black beside the picture too");
    check(with([](Pointer& p) { p.driving = true; }) && !with([](Pointer& p) { p.driving = true, p.onPicture = false; }), "driving in a window: hidden over the picture only");
    check(!with([](Pointer& p) { p.full = p.driving = true, p.over = p.onPicture = false; }), "over our own controls: there");
    check(with([](Pointer& p) { p.driving = p.held = true, p.over = p.onPicture = false; }), "a remote game holds the pointer: hidden wherever it stands");
    check(!with([](Pointer& p) { p.full = p.cameBack = true; }), "the way back: there at once, before the window is back");
    check(!with([](Pointer& p) { p.full = p.driving = p.held = true, p.front = false; }), "another window or app: always there");
    check(!with([](Pointer& p) { p.full = p.driving = p.held = true, p.picture = false; }), "no picture: there");
  }

  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
