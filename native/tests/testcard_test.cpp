// The test card: read back exactly, scaled, noisy; and what must not pass for it.
#include "testcard.h"

#include <cstdio>
#include <random>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

using namespace card;

static std::vector<uint8_t> scaled(const View& v, int w, int h) { // (each pixel the mean of what it covers)
  std::vector<uint8_t> out(size_t(w) * h * 4, 255);
  for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
    const int x0 = x * v.width / w, x1 = std::max(x0 + 1, (x + 1) * v.width / w), y0 = y * v.height / h, y1 = std::max(y0 + 1, (y + 1) * v.height / h);
    for (int c = 0; c < 3; ++c) {
      int sum = 0;
      for (int yy = y0; yy < y1; ++yy) for (int xx = x0; xx < x1; ++xx) sum += v.at(xx, yy)[c];
      out[(size_t(y) * w + x) * 4 + c] = uint8_t(sum / ((x1 - x0) * (y1 - y0)));
    }
  }
  return out;
}

int main(int argc, char** argv) {
  const std::string run = "run-20261229-212020-ab12cd";
  if (argc == 6) { // testcard_test OUT.bgra W H FRAME CLICKS: one picture for the other readers' tests
    Painter p(std::atoi(argv[2]), std::atoi(argv[3]), run);
    const View v = p.frame(uint32_t(std::atoll(argv[4])), uint8_t(std::atoi(argv[5])));
    std::FILE* f = std::fopen(argv[1], "wb");
    if (!f) return 1;
    const bool ok = std::fwrite(v.data, 1, v.stride * size_t(v.height), f) == v.stride * size_t(v.height);
    return std::fclose(f) || !ok;
  }
  for (const auto& [w, h] : {std::pair{640, 360}, {1280, 720}, {1366, 768}, {1920, 1200}, {2560, 1440}, {3840, 2160}}) {
    Painter p(w, h, run);
    for (uint32_t n : {0u, 1u, 35u, 36u, 37u, 123456u, 0xffffffffu}) {
      Id id;
      const View v = p.frame(n, uint8_t(n % 251));
      CHECK(read(v, 0, 0, p.unit(), id));
      CHECK(id.run == runOf(run) && id.frame == n && id.clicks == uint8_t(n % 251));
      CHECK(whole(v, 0, 0, p.unit(), n) && !whole(v, 0, 0, p.unit(), n + 3));
    }
    CHECK(chartError(p.view(), 0, 0, p.unit()) == 0);
    // painted from the id alone it is the same; one step on it is not
    Painter again(w, h, run);
    p.frame(77, 3);
    CHECK(compare(p.view(), 0, 0, again.frame(77, 3), p.whole()).pixels == 0);
    CHECK(compare(p.view(), 0, 0, again.frame(78, 3), p.whole()).pixels > 0);
    CHECK(compare(p.view(), 0, 0, again.frame(77, 4), p.target()).pixels == size_t(p.target().w) * p.target().h);
    // only what moving() names has changed between two frames
    std::vector<uint8_t> before(p.view().data, p.view().data + p.view().stride * size_t(h));
    p.frame(90, 9);
    View old{before.data(), w, h, size_t(w) * 4};
    size_t inside = 0;
    for (const Area& a : p.moving()) inside += compare(p.view(), 0, 0, old, a).pixels;
    CHECK(inside > 0 && inside == compare(p.view(), 0, 0, old, {0, 0, w, h}).pixels);
  }
  // half the size, two thirds, with noise, darker (limited range shown as full), somewhere in a larger picture
  Painter p(1280, 720, run);
  p.frame(4242, 5);
  for (const auto& [w, h] : {std::pair{640, 360}, {853, 480}, {1920, 1080}, {427, 240}}) {
    auto px = scaled(p.view(), w, h);
    const View v{px.data(), w, h, size_t(w) * 4};
    Id id;
    CHECK(read(v, 0, 0, w / 80.0, id) && id.frame == 4242 && id.clicks == 5);
    CHECK(whole(v, 0, 0, w / 80.0, 4242));
  }
  std::mt19937 rng(7);
  std::vector<uint8_t> px(p.view().data, p.view().data + 1280 * 720 * 4);
  for (auto& b : px) b = uint8_t(std::clamp(16 + int(b) * 219 / 255 + int(rng() % 41) - 20, 0, 255));
  Id id;
  CHECK(read({px.data(), 1280, 720, 5120}, 0, 0, 16, id) && id.frame == 4242);
  std::vector<uint8_t> big(1920 * 1080 * 4, 90);
  for (int y = 0; y < 720; ++y) std::memcpy(&big[(size_t(y + 200) * 1920 + 300) * 4], p.view().at(0, y), 5120);
  const View desk{big.data(), 1920, 1080, 7680};
  CHECK(read(desk, 300, 200, 16, id) && id.frame == 4242 && compare(desk, 300, 200, p.view(), p.whole()).pixels == 0);
  CHECK(!read(desk, 0, 0, 24, id));                  // not there
  CHECK(!read(desk, 1000, 700, 16, id));             // beyond the edge
  std::fill(big.begin(), big.end(), uint8_t(0));
  CHECK(!read(desk, 300, 200, 16, id));              // black
  std::fill(big.begin(), big.end(), uint8_t(255));
  CHECK(!read(desk, 300, 200, 16, id));              // white
  // one wrong cell: refused
  std::memcpy(px.data(), p.view().data, px.size());
  for (int y = 16; y < 48; ++y) for (int x = 20 * 16; x < 21 * 16; ++x) for (int c = 0; c < 3; ++c) { auto& b = px[(size_t(y) * 1280 + x) * 4 + c]; b = uint8_t(255 - b); }
  CHECK(!read({px.data(), 1280, 720, 5120}, 0, 0, 16, id));

  // the series: new, again, back, missing, another run's, unreadable
  Series s(p.run());
  CHECK(s.add(true, {p.run(), 10, 0}, 0) == Series::kNew);
  CHECK(s.add(true, {p.run(), 11, 0}, 16) == Series::kNew);
  CHECK(s.add(true, {p.run(), 11, 0}, 33) == Series::kAgain);
  CHECK(s.add(true, {p.run(), 11, 1}, 40) == Series::kNew); // (only the click: a new picture, nothing missing)
  CHECK(s.add(true, {p.run(), 14, 1}, 66) == Series::kNew);
  CHECK(s.add(true, {p.run(), 13, 1}, 70) == Series::kBack);
  CHECK(s.add(true, {p.run() ^ 1, 15, 1}, 80) == Series::kForeign);
  CHECK(s.add(false, {}, 90) == Series::kUnreadable);
  CHECK(s.fresh == 4 && s.again == 1 && s.back == 1 && s.foreign == 1 && s.unreadable == 1 && s.missed == 2 && s.longestMs == 26);
  CHECK(quantile({5, 1, 3, 2, 4}, 0.5) == 3 && quantile({1, 2, 3, 4, 5}, 0.95) == 5 && std::isnan(quantile({}, 0.5)));
  // the clicks: each answered by the picture that shows it, one never
  uint8_t shown = 250;
  int hits = 0;
  Clicker c(5, [&](double x, double y) { CHECK(onTarget(x, y, 1280, 720)); ++hits; });
  for (int t = 0, due = -1; t < 6000 && !c.done(); t += 16) {
    const int before = hits;
    c.picture({1, uint32_t(t), shown}, t, 16, 1280, 720);
    if (hits != before && hits != 3) due = t + 48; // (the third is lost on its way)
    if (due >= 0 && t >= due) { ++shown; due = -1; }
  }
  CHECK(c.done() && c.ms.size() == 4 && c.lost == 1 && quantile(c.ms, 1) == 64);
  CHECK(!onTarget(0.1, 0.4, 1280, 720) && !onTarget(0.86, 0.9, 1280, 720));
  std::printf("%s\n", failures ? "FAILED" : "testcard ok");
  return failures != 0;
}
