// How evenly the pictures were shown (common/shown_pace.h): the whole run counts, not its best moment.
#include <cmath>
#include <cstdio>

#include "shown_pace.h"

using ss::ShownPace;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED (line %d): %s\n", __LINE__, #x); failures++; } } while (0)
static bool near(double a, double b, double by) { return std::abs(a - b) <= by; }

int main() {
  ShownPace p;
  CHECK(p.summary().frames == 0 && p.summary(5000).fps == 0 && p.summary().longestMs == 0);
  p.shown(1000);
  CHECK(p.summary().frames == 1 && p.summary().fps == 0 && p.summary().stalls == 0);
  CHECK(p.summary(3000).stalls == 1 && near(p.summary(3000).longestMs, 2000, 0.01) && p.summary(3000).fps == 0); // (one picture, then nothing)

  // a minute at 60 FPS
  p.clear();
  double t = 5000;
  for (int i = 0; i <= 3600; i++) p.shown(t + i * 1000.0 / 60);
  ShownPace::Summary s = p.summary();
  CHECK(s.frames == 3601 && near(s.seconds, 60, 0.01) && near(s.fps, 60, 0.01));
  CHECK(near(s.medianMs, 16.67, 0.51) && near(s.p95Ms, 16.67, 0.51) && near(s.p99Ms, 16.67, 0.51) && near(s.longestMs, 16.67, 0.01) && s.stalls == 0);

  // half of it at 60, the other half at 20: the best second would say 60, the run says 40
  p.clear();
  t = 0;
  for (int i = 0; i < 1800; i++) p.shown(t += 1000.0 / 60);
  for (int i = 0; i < 600; i++) p.shown(t += 50);
  s = p.summary();
  CHECK(near(s.fps, 40, 0.1) && near(s.medianMs, 16.67, 0.51) && near(s.p95Ms, 50, 0.51) && s.stalls == 0);

  // it stands for two seconds in the middle, and then for good
  p.clear();
  t = 0;
  for (int i = 0; i < 300; i++) p.shown(t += 20);
  p.shown(t += 2000);
  for (int i = 0; i < 300; i++) p.shown(t += 20);
  s = p.summary();
  CHECK(s.stalls == 1 && near(s.stalledMs, 2000, 0.01) && near(s.longestMs, 2000, 0.01) && near(s.p95Ms, 20.5, 0.51));
  s = p.summary(t + 9000);
  CHECK(s.stalls == 2 && near(s.stalledMs, 11000, 0.01) && near(s.longestMs, 9000, 0.01));
  CHECK(near(s.fps, 600.0 / (0.02 * 599 + 2 + 9), 0.1)); // (a picture that has frozen is no even one)

  // the longest ones have their own length; time never runs backwards into a number
  p.clear();
  p.shown(1000);
  p.shown(1700);
  p.shown(1600);
  s = p.summary();
  CHECK(near(s.p99Ms, 700, 0.01) && near(s.medianMs, 0.5, 0.51) && s.stalls == 1);

  // a day of it: still the same size, and the numbers hold
  p.clear();
  t = 0;
  for (int i = 0; i < 5184000; i++) p.shown(t += i % 100 ? 1000.0 / 60 : 30);
  s = p.summary();
  CHECK(s.frames == 5184000 && near(s.p95Ms, 16.67, 0.51) && near(s.p99Ms, 30, 14) && sizeof p < 4096);

  if (failures) return 1;
  std::puts("the pace of the pictures: ok");
  return 0;
}
