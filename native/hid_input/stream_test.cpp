// In-memory reports only. Run in both debug and release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "hid_stream.h"
#include <cassert>
#include <vector>

using namespace ss::input;
using Bytes = std::vector<uint8_t>;

struct Recorder {
  std::vector<Bytes> reports;
  uint8_t reject = 0;
  bool operator()(const uint8_t* p, size_t n) {
    assert((n == 7 && p[0] == 1) || (n == 9 && p[0] == 2 && p[2] == 0));
    reports.emplace_back(p, p + n);
    return p[0] != reject;
  }
};

int main() {
  ss::hid::Stream stream;
  Recorder out;
  assert(stream.apply({kMoveRel, -32768, 32767}, out));
  assert(out.reports.back() == Bytes({1, 0, 0, 128, 255, 127, 0}));
  assert(stream.apply({kButton, kLeft, 1}, out));
  assert(out.reports.back() == Bytes({1, 1, 0, 0, 0, 0, 0}));

  out.reports.clear();
  for (int step : {50, -20, 89}) assert(stream.apply({kWheel, step, 0}, out));
  assert(stream.apply({kWheel, 0, 120}, out));
  assert(out.reports.empty());
  assert(stream.apply({kWheel, 1, 0}, out));
  assert(out.reports.back() == Bytes({1, 1, 0, 0, 0, 0, 1}));
  assert(stream.apply({kWheel, -32768, 0}, out));
  assert(out.reports.size() == 4);
  assert(out.reports[1][6] == 129 && out.reports[2][6] == 129 && out.reports[3][6] == 237);
  assert(stream.apply({kWheel, -112, 0}, out)); // -8 remaining from the previous event
  assert(out.reports.back()[6] == 255);
  assert(stream.apply({kButton, kRight, 1}, out));
  assert(out.reports.back() == Bytes({1, 3, 0, 0, 0, 0, 0}));

  Held state;
  state.note({kButton, kForward, 1});
  state.note({kKey, 0xe1, 1});
  for (int usage = 4; usage <= 10; ++usage) state.note({kKey, usage, 1});
  out.reports.clear();
  assert(stream.apply(state.state(), out));
  assert(out.reports.size() == 2);
  assert(out.reports[0] == Bytes({1, 16, 0, 0, 0, 0, 0}));
  assert(out.reports[1] == Bytes({2, 2, 0, 1, 1, 1, 1, 1, 1}));
  assert(stream.apply({kKey, 5, 0}, out));
  assert(out.reports.back() == Bytes({2, 2, 0, 4, 6, 7, 8, 9, 10}));

  out.reports.clear();
  for (const Event& e : {Event{kButton, 6, 1}, Event{kButton, 1, 2}, Event{kMoveAbs, 0, 0},
                         Event{kKey, 3, 1}, Event{kKey, 256, 1}, Event{kKey, 5, -1},
                         Event{kMoveRel, 1, 32768}, Event{kWheel, -32769, 0}, Event{kState, 0, 0, 1}})
    assert(!stream.apply(e, out));
  Event invalid{kState};
  invalid.keys[0] = 4;
  assert(!stream.apply(invalid, out));
  assert(out.reports.empty());

  for (uint8_t failed : {1, 2, 0}) {
    assert(stream.apply({kWheel, 119, 0}, out));
    out.reports.clear();
    out.reject = failed;
    assert(stream.release(out) == (failed == 0));
    assert(out.reports.size() == 2);
    assert(out.reports[0] == Bytes({1, 0, 0, 0, 0, 0, 0}));
    assert(out.reports[1] == Bytes({2, 0, 0, 0, 0, 0, 0, 0, 0}));
    out.reject = 0;
    assert(stream.apply({kWheel, 1, 0}, out));
    assert(out.reports.size() == 2);
    assert(stream.apply({kWheel, -1, 0}, out));
  }
  out.reject = 1;
  assert(!stream.apply({kMoveRel, 100, -200}, out));
  out.reject = 0;
  assert(stream.apply({kButton, kLeft, 1}, out));
  assert(out.reports.back() == Bytes({1, 1, 0, 0, 0, 0, 0}));
}
