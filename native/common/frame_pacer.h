// When a captured picture goes to the encoder. The same on the Mac and on Windows; no system calls, no clock of
// its own (times in ms, given by the caller).
//
// A picture that comes at its time goes at once. The screen's pictures come a little early or a little late; a
// start time counted from the one before ("not sooner than a frame after the last") made most of them wait for it:
// one late picture held up all that followed, half a frame's time on average, and one was left out every few dozen.
// So only the average is kept: no more than the frame rate goes on – counted a hair faster than it is, so that a
// screen of the same rate never has to wait – and a late picture does not hold up the one after it.
//
// A screen faster than the frame rate: the pictures too many are left out, and the next one that may go goes as it
// comes. The last one before the screen stands still goes too, once nothing newer came for a while.
//
// The pointer alone (Windows tells its every move, up to thousands a second): it goes in between, but never so that
// the screen's next picture would have to wait for it – that one brings the pointer too.
//
// The screen stands still: its last picture goes again at the full pace for a while. The encoder gets it sharp with
// them step by step (a page that appears at once is blurry at first: one picture may only be so big), and they cost
// next to nothing on the line. They go when the screen's next picture is not to be expected, so that it finds the
// encoder free – in a film's or a game's pauses between two pictures too, where there is room for one. After that the
// same one again each second: a viewer sees that the line is alive.
//
// Keyframes go when a viewer needs one – it asks, and asks again until it comes – not by the clock: one is ten times
// as big as the others, and each time the pictures behind it waited until the line had carried it.
#pragma once

#include <algorithm>
#include <cmath>

namespace ss {

class FramePacer {
 public:
  explicit FramePacer(double fps = 60) { setFps(fps); }

  void setFps(double fps) {
    frame_ = 1000.0 / std::max(1.0, fps);
    reset();
  }

  /** How many times the same picture goes again at the full pace once the screen stands still (a lossless one: never,
   *  it is as sharp as it gets). */
  void setSharpen(int pictures) { sharpen_ = std::max(0, pictures); }
  static constexpr int kSharpen = 90;         // measured: sharp after 30–60, on a very slow line after 130
  static constexpr int kSharpenSoftware = 15; // (the processor encodes: it has other things to do)

  /** From the start: the next picture goes at once. */
  void reset() {
    due_ = came_ = changed_ = went_ = again_ = kLongAgo;
    since_ = shorter_ = longer_ = goes_ = free_ = 0;
    waiting_ = false;
  }

  /** A new picture of the screen came at `now` (it takes the place of one still waiting). */
  void came(double now) {
    const double since = now - came_, between = std::max(since, since_); // (the longer of the last two: they jitter)
    const double allowed = due_ - kLate * frame_;
    longer_ = between < kMoving ? between : since;
    shorter_ = std::min(since, since_);
    since_ = since;
    came_ = changed_ = now;
    waiting_ = true;
    if (now >= allowed) goes_ = now;
    // too soon. A screen faster than the frame rate: its next picture is nearly here and goes instead of this one
    else if (between < 0.9 * frame_) goes_ = std::max(allowed, now + 1.25 * between);
    else goes_ = allowed;
  }

  /** Only the pointer moved. */
  void pointer(double now) {
    changed_ = now;
    if (waiting_) return; // (the one that waits brings it)
    waiting_ = true;
    goes_ = std::max(now, due_);
    // the screen moves: its next picture is to come as the ones before it, or it has just stopped
    const double next = came_ + since_, missed = next + 0.25 * since_ + 1;
    if (since_ < kMoving && now < missed && goes_ + kRoom * frame_ > next) goes_ = std::max(goes_, missed);
  }

  /** A new one waits (else the last one goes again). */
  bool fresh() const { return waiting_; }

  /** In how many ms one goes (0: now) if nothing newer comes before. `key`: a keyframe was asked for. */
  double wait(double now, bool key) const {
    const double at = waiting_ ? goes_ : key ? went_ + 0.9 * frame_ : again_;
    return std::max(0.0, std::max(at, free_) - now);
  }

  /** One went: the encoder took it at `start` and was done at `end`. `lineMs`: how long the line takes to carry it
   *  (a picture whose size cannot be chosen). */
  void went(double start, double end, bool key, double lineMs = 0) {
    if (waiting_) due_ = std::min(std::max(due_, start) + kStep * frame_, start + 2 * frame_); // (the same again: no new one waits for that)
    went_ = start;
    free_ = start + lineMs;
    waiting_ = false;
    if (key) changed_ = start; // (it starts from a blurry one again)
    if (start - changed_ >= sharpen_ * frame_) {
      again_ = start + kStill;
      return;
    }
    again_ = between(std::max(start + 0.6 * frame_, end));
    // something moves: its next picture is to come as the ones before it. Before that only if the encoder is done by
    // then, else when it did not come
    const double missed = came_ + 1.25 * longer_ + 1;
    if (longer_ < kMoving && again_ < missed && again_ + (end - start) + 2 > came_ + shorter_) again_ = between(missed);
  }

 private:
  /** The first moment from `t` on that lies between two pictures of the screen: they come at its own pace, however
   *  long it stood still. */
  double between(double t) const { return came_ + (std::ceil((t - came_) / frame_ - kBetween) + kBetween) * frame_; }

  static constexpr double kLongAgo = -1e12;
  static constexpr double kStill = 1000;   // the screen stands still: its picture again this often
  static constexpr double kMoving = 100;   // pictures this close to each other: the screen moves
  static constexpr double kStep = 0.97;    // the pace: 3% over the frame rate (a "60 Hz" screen can be 60.05)
  static constexpr double kLate = 0.75;    // how late a picture may be, in frames, without holding up the next one
  static constexpr double kRoom = 0.4;     // the pointer's move goes this much before the screen's next picture, or not
  static constexpr double kBetween = 0.2;  // how long after the screen's picture was to be expected the same one goes again
  double frame_ = 1000.0 / 60;
  int sharpen_ = kSharpen;
  double due_ = kLongAgo;     // when the next one would be due, were they all on time
  double came_ = kLongAgo;    // when the screen's last picture came
  double since_ = 0;          // and how long after the one before it
  double shorter_ = 0;        // the last two of these
  double longer_ = 0;
  double changed_ = kLongAgo; // when something changed last, the pointer too
  double went_ = kLongAgo;    // when one went last
  double again_ = kLongAgo;   // when the same one goes again
  double goes_ = 0;           // when the one waiting goes
  double free_ = 0;           // when the line has carried the last one
  bool waiting_ = false;
};

/** How often a screen of `hz` (0: not known) is asked for its picture, in ms: every picture of it, or every second,
 *  third… one where that is still enough for the frame rate. A bit under that time, so that a picture that comes a
 *  hair early is not left out – that would be a gap, and the next one a frame late. */
inline double captureInterval(double hz, double fps) {
  const double frame = 1000.0 / std::max(1.0, fps);
  if (!(hz > fps)) return 0.9 * frame;
  const int every = std::max(1, int(hz / std::max(1.0, fps) + 0.05));
  return 0.9 * every * 1000.0 / hz;
}

}  // namespace ss
