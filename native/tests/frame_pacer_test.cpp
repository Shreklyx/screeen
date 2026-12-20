// The sender's pacing (common/frame_pacer.h) on made-up screens: how long a picture waits for the encoder, how many
// go, what becomes of the last one before the screen stands still, and that the ones sent again to get it sharp are
// in nobody's way. Time is only counted, nothing sleeps.
#include "frame_pacer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <utility>
#include <vector>

using ss::FramePacer;

static int failures = 0, checks = 0;
#define CHECK(x)                                                \
  do {                                                          \
    ++checks;                                                   \
    if (!(x)) {                                                 \
      ++failures;                                               \
      std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #x); \
    }                                                           \
  } while (0)

struct Event {
  double at;
  bool picture; // else only the pointer moved
};

struct Result {
  std::vector<double> waits; // from a picture's arrival to the encoder, of those that went
  std::vector<double> went;  // when any of them went, the pointer's moves too
  std::vector<double> again; // when the same one went again
  int leftOut = 0;           // pictures
  double end = 0;            // when the last thing on the screen went
  double at(double part) const {
    std::vector<double> s = waits;
    std::sort(s.begin(), s.end());
    return s.empty() ? 0 : s[std::min(s.size() - 1, size_t(part * double(s.size())))];
  }
  double mean() const {
    double sum = 0;
    for (double w : waits) sum += w;
    return waits.empty() ? 0 : sum / double(waits.size());
  }
  /** The most that went in any second. */
  int most() const {
    std::vector<double> all = went;
    all.insert(all.end(), again.begin(), again.end());
    std::sort(all.begin(), all.end());
    int best = 0;
    for (size_t a = 0, b = 0; b < all.size(); b++) {
      while (all[b] - all[a] >= 1000) a++;
      best = std::max(best, int(b - a + 1));
    }
    return best;
  }
};

struct Sender {
  double fps = 60, encodeMs = 6;
  double hiccups = 0;   // how many of the pictures take much longer to encode
  bool windows = false; // it learns of a picture only when the encoder is done with the one before (the Mac: at once)
  int sharpen = FramePacer::kSharpen;
};

/** A sender as the apps' are: one picture at a time in the encoder, the newest one waits for its turn. */
static Result run(const std::vector<Event>& events, const Sender& s) {
  FramePacer pacer(s.fps);
  pacer.setSharpen(s.sharpen);
  std::mt19937 rng(11);
  std::uniform_real_distribution<double> part(0, 1);
  Result r;
  double now = 0, came = 0;
  bool picture = false; // a picture waits (not only the pointer's move)
  size_t i = 0;
  while (i < events.size() || pacer.fresh()) {
    const double goes = now + pacer.wait(now, false);
    if (i < events.size() && (events[i].at <= goes || (!i && !pacer.fresh()))) {
      now = std::max(now, events[i].at);
      for (; i < events.size() && events[i].at <= now; i++) { // (what came while the encoder worked)
        const double told = s.windows ? now : events[i].at;
        if (events[i].picture) {
          if (picture) ++r.leftOut;
          picture = true;
          came = events[i].at;
          pacer.came(told);
        } else {
          pacer.pointer(told);
        }
      }
      continue;
    }
    now = goes;
    if (picture) r.waits.push_back(now - came);
    if (pacer.fresh()) r.went.push_back(r.end = now);
    else r.again.push_back(now);
    picture = false;
    double took = s.encodeMs * (0.85 + 0.3 * part(rng));
    if (s.hiccups > 0 && part(rng) < s.hiccups) took += 8 + 14 * part(rng); // a busy computer, a big picture
    pacer.went(now, now + took, false);
    now += took;
  }
  return r;
}

/** A screen of `hz`, its pictures up to about `jitter` ms late, for `seconds` – and, at `pointerHz`, the pointer. */
static std::vector<Event> screen(double hz, double seconds, double jitter = 0.5, double pointerHz = 0) {
  std::mt19937 rng(7);
  std::normal_distribution<double> late(0, jitter);
  std::vector<Event> t;
  for (int i = 0; i < int(hz * seconds); i++) t.push_back({i * 1000 / hz + std::fabs(late(rng)), true});
  for (int i = 0; i < int(pointerHz * seconds); i++) t.push_back({0.4 + i * 1000 / pointerHz, false});
  std::sort(t.begin(), t.end(), [](const Event& a, const Event& b) { return a.at < b.at; });
  return t;
}

/** Somebody types: now and then a picture of the screen, 1 to 15 of its refreshes after the one before. */
static std::vector<Event> typing(double hz, int pictures, double jitter = 0.5) {
  std::mt19937 rng(5);
  std::normal_distribution<double> late(0, jitter);
  std::uniform_int_distribution<int> gap(1, 15);
  std::vector<Event> t;
  for (int i = 0, k = 0; i < pictures; i++, k += gap(rng)) t.push_back({k * 1000 / hz + std::fabs(late(rng)), true});
  return t;
}

/** A game that draws as fast as it can, on a screen that follows it: its pictures `least` to `most` ms apart. */
static std::vector<Event> game(double least, double most, double seconds) {
  std::mt19937 rng(3);
  std::uniform_real_distribution<double> gap(least, most);
  std::vector<Event> t;
  for (double at = 0; at < seconds * 1000; at += gap(rng)) t.push_back({at, true});
  return t;
}

int main() {
  const double seconds = 60;
  // a screen of the same rate, also one a hair slower or faster than it says: every picture goes, at once
  for (double hz : {60.0, 59.94, 60.05, 50.0, 30.0}) {
    for (bool windows : {false, true}) {
      Sender s;
      s.windows = windows;
      const Result r = run(screen(hz, seconds), s);
      if (!windows) std::printf("%6.2f Hz, 60 FPS: waits %.2f ms on average, %.1f at most, %d left out\n", hz, r.mean(), r.at(1), r.leftOut);
      CHECK(r.leftOut == 0);
      CHECK(r.at(0.99) == 0);
      CHECK(hz == 30 ? r.again.size() > 1700 : r.again.size() < 10); // (the same one once more where there is room)
    }
  }
  // a game that does not reach the frame rate, a screen that follows it: the same one again is not in its way
  for (auto [least, most] : std::vector<std::pair<double, double>>{{17, 19}, {18, 24}, {20, 30}, {16, 40}, {24, 26}}) {
    for (double encode : {3.0, 6.0, 10.8}) {
      Sender s;
      s.encodeMs = encode;
      const Result r = run(game(least, most, seconds), s);
      if (encode == 6) std::printf(" a game, %2.0f to %2.0f ms apart: waits %.2f ms on average, 95%% at most %.1f, %d left out\n", least, most, r.mean(), r.at(0.95), r.leftOut);
      CHECK(r.leftOut == 0);
      CHECK(r.mean() < (encode > 10 ? 1.2 : 0.5));
    }
  }
  {
    Sender s;
    s.fps = 120;
    s.encodeMs = 4;
    const Result r = run(screen(120, seconds, 0.2), s);
    CHECK(r.leftOut == 0 && r.at(0.99) == 0);
  }
  // now and then the encoder takes a frame longer: the pictures after it do not stay behind
  {
    Sender s;
    s.hiccups = 0.02;
    const Result r = run(screen(60, seconds), s);
    std::printf(" 60 Hz with hiccups: waits %.2f ms on average, 95%% at most %.1f, %d left out\n", r.mean(), r.at(0.95), r.leftOut);
    CHECK(r.at(0.95) == 0);
    CHECK(r.mean() < 0.5);
  }
  // one picture 10 ms late: the next one, on time, goes at once
  {
    FramePacer p(60);
    for (double at : {0.0, 26.7, 33.3, 50.0}) {
      p.came(at);
      CHECK(p.fresh() && p.wait(at, false) == 0);
      p.went(at, at + 5, false);
      CHECK(!p.fresh());
    }
  }
  // a faster screen: the frame rate is kept, and the pictures that go are fresh
  for (double hz : {75.0, 100.0, 120.0, 144.0, 165.0, 240.0}) {
    for (bool windows : {false, true}) {
      Sender s;
      s.encodeMs = 5;
      s.windows = windows;
      const Result r = run(screen(hz, seconds), s);
      const double fps = double(r.went.size()) / seconds;
      if (!windows) std::printf("%6.2f Hz, 60 FPS: %.1f go, waits %.2f ms on average, 95%% at most %.1f\n", hz, fps, r.mean(), r.at(0.95));
      CHECK(fps > 57 && fps < 62.5);
      CHECK(r.most() <= 64);
      CHECK(r.mean() < 0.6);
      CHECK(r.at(0.95) < 1);
    }
  }
  // the pointer moves too, as a fast mouse tells it: the screen's pictures go as if it did not, and the rate is kept
  for (double hz : {60.0, 50.0, 30.0, 24.0, 144.0}) {
    for (double mouse : {125.0, 1000.0, 8000.0}) {
      Sender s;
      s.encodeMs = 5;
      s.windows = true; // (only Windows tells)
      const Result r = run(screen(hz, seconds, 0.3, mouse), s);
      const double fps = double(r.went.size()) / seconds;
      if (mouse == 1000) std::printf("%6.2f Hz and a 1000 Hz mouse: %.1f go, the screen's wait %.2f ms on average, 95%% at most %.1f\n", hz, fps, r.mean(), r.at(0.95));
      CHECK(r.at(0.95) < 1);
      CHECK(r.mean() < 0.6);
      CHECK(hz > 60 || r.leftOut == 0);
      CHECK(fps < 62.5 && r.most() <= 64);
    }
  }
  // only the pointer moves: it goes as smoothly as the frame rate lets it, the last move too
  for (double mouse : {125.0, 1000.0, 8000.0}) {
    std::vector<Event> t{{0, true}};
    for (int i = 0; i < int(mouse * 5); i++) t.push_back({3000 + i * 1000 / mouse, false});
    Sender s;
    s.encodeMs = 5;
    s.windows = true;
    const Result r = run(t, s);
    const double fps = double(r.went.size() - 1) / 5;
    CHECK(fps > 55 && fps < 62.5);
    CHECK(r.went.size() > 1 && r.went[1] == 3000); // (the first move at once)
    CHECK(r.end >= t.back().at && r.end - t.back().at < 25);
    for (size_t i = 3; i < r.went.size(); i++) CHECK(r.went[i] - r.went[i - 1] < 25);
  }
  // somebody types: each picture finds the encoder free, though the same one goes again and again in between
  for (double encode : {3.0, 6.0, 10.8}) {
    for (bool windows : {false, true}) {
      Sender s;
      s.encodeMs = encode;
      s.windows = windows;
      const Result r = run(typing(60, 4000), s);
      if (!windows) std::printf(" typing, %4.1f ms an encode: waits %.2f ms on average, 99%% at most %.1f; %zu pictures, %zu times the same again\n", encode, r.mean(), r.at(0.99), r.went.size(), r.again.size());
      CHECK(r.leftOut == 0 && r.went.size() == 4000);
      CHECK(r.again.size() > 4000);
      CHECK(r.mean() < 0.2);
      CHECK(r.at(0.99) < 2);
      CHECK(r.most() <= 64);
    }
  }
  // … and an encoder that needs longer than a frame's time does not work on the same one without a break
  {
    Sender s;
    s.encodeMs = 19;
    const Result r = run(typing(60, 4000), s);
    std::printf(" typing, 19.0 ms an encode: waits %.2f ms on average, 95%% at most %.1f\n", r.mean(), r.at(0.95));
    CHECK(r.mean() < 4.5);
    CHECK(r.at(1) < 25);
  }
  // the screen stands still: the last picture, left waiting, goes too, within a frame's time or so
  for (double hz : {75.0, 120.0, 144.0, 240.0}) {
    const std::vector<Event> t = screen(hz, 0.5, 0.1);
    const Result r = run(t, Sender{});
    CHECK(r.end >= t.back().at && r.end - t.back().at < 25);
  }
  // … then the same one at the full pace until it is sharp, and each second after that
  for (int sharpen : {FramePacer::kSharpen, FramePacer::kSharpenSoftware, 0}) {
    FramePacer p(60);
    p.setSharpen(sharpen);
    p.came(0);
    p.went(0, 6, true);
    int fast = 0;
    double last = 0, slow = 0;
    for (int i = 0; i < 100; i++) {
      const double at = last + p.wait(last, false);
      if (at - last < 999) {
        CHECK(slow == 0);
        ++fast;
        const double phase = std::fmod(at, 1000.0 / 60);
        CHECK(phase > 2 && phase < 5); // (after the moment the screen's next picture would have come)
        CHECK(at - last < 21);
      } else {
        ++slow;
        CHECK(std::fabs(at - last - 1000) < 1e-6);
      }
      CHECK(!p.fresh());
      p.went(at, at + 6, false);
      last = at;
    }
    CHECK(std::abs(fast - sharpen) <= 1);
    CHECK(slow >= 9);
  }
  // a keyframe asked for: at once, but not two in one frame's time – and after it the picture gets sharp again
  {
    FramePacer p(60);
    p.came(0);
    p.went(0, 6, true);
    CHECK(p.wait(6, true) > 5 && p.wait(6, true) < 10.7);
    CHECK(p.wait(400, true) == 0);
    p.went(100000, 100006, false);
    CHECK(std::fabs(p.wait(100006, false) - 994) < 1e-6);
    CHECK(p.wait(100500, true) == 0);
    p.went(100500, 100506, true);
    CHECK(p.wait(100506, false) < 17);
    // a change on the screen right after the same one went again goes soon
    for (double after : {0.5, 2.0, 5.0, 12.0}) {
      FramePacer q(60);
      q.came(0);
      q.went(0, 6, true);
      q.went(5000, 5006, false);
      q.came(5000 + after);
      CHECK(q.wait(5000 + after, false) < 4);
    }
  }
  // an encoder slower than the frame rate: no queue, always the newest picture, less than a frame old
  {
    Sender s;
    s.encodeMs = 19.3;
    const Result r = run(screen(60, seconds), s);
    std::printf(" 60 Hz, 19.3 ms an encode: waits %.1f ms on average, %.1f at most\n", r.mean(), r.at(1));
    CHECK(r.at(1) < 18);
  }
  // the lossless format on a line that takes 40 ms for a picture: the next one goes when that has gone
  {
    FramePacer p(60);
    p.setSharpen(0);
    p.came(0);
    p.went(0, 10, true, 40);
    p.came(16.7);
    CHECK(std::fabs(p.wait(16.7, false) - 23.3) < 1e-6);
    CHECK(p.wait(16.7, true) > 23);
    p.came(33.3); // (the newest one takes its place)
    CHECK(p.wait(40, false) == 0);
  }
  // from the start again; and nothing the caller does makes it wait for long
  {
    FramePacer p(60);
    for (int i = 0; i < 2000; i++) {
      p.came(i * 0.1);
      p.went(i * 0.1, i * 0.1 + 0.05, false);
    }
    p.came(201);
    CHECK(p.wait(201, false) > 0 && p.wait(201, false) < 34);
    p.reset();
    CHECK(p.wait(202, false) == 0);
    p.went(202, 208, true); // (somebody came, the screen stood still all the time)
    CHECK(p.wait(208, false) > 0 && p.wait(208, false) < 25);
    p.reset();
    p.came(300);
    CHECK(p.wait(300, false) == 0);
  }
  // how often the screen is asked: every picture of it, or every second … that is still enough
  {
    const double f = 1000.0 / 60;
    CHECK(std::fabs(ss::captureInterval(0, 60) - 0.9 * f) < 1e-9);      // (not known)
    CHECK(std::fabs(ss::captureInterval(60, 60) - 0.9 * f) < 1e-9);
    CHECK(std::fabs(ss::captureInterval(59.94, 60) - 0.9 * f) < 1e-9);
    CHECK(std::fabs(ss::captureInterval(120, 60) - 0.9 * f) < 1e-9);
    CHECK(std::fabs(ss::captureInterval(119.88, 60) - 0.9 * 2000 / 119.88) < 1e-9);
    CHECK(std::fabs(ss::captureInterval(60, 120) - 0.9 * f / 2) < 1e-9);
    for (double hz : {75.0, 100.0, 144.0, 165.0, 240.0}) { // never so seldom that the frame rate is missed
      const double every = ss::captureInterval(hz, 60);
      const int nth = int(std::ceil(every * hz / 1000 - 1e-9));
      CHECK(hz / nth >= 60);
    }
  }
  std::printf("%s: %d checks, %d failed\n", failures ? "FAILED" : "ok", checks, failures);
  return failures ? 1 : 0;
}
