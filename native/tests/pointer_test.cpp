// common/pointer.h: what the viewer sees of a Windows computer's pointer on any background, and where a click lands.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

#include "../common/pointer.h"

using namespace ss::pointer;

static int checks = 0, failures = 0;
static void check(bool ok, const std::string& what) {
  ++checks;
  if (ok) return;
  ++failures;
  std::printf("FAIL  %s\n", what.c_str());
}

struct Rgb {
  int r = 0, g = 0, b = 0;
  bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
};

/** The screen's pixel under the pointer's (x, y), as it goes out. */
static Rgb seen(const Shape& s, int x, int y, Rgb on) {
  double c[3] = {on.b / 255.0, on.g / 255.0, on.r / 255.0};
  const size_t at = size_t(y) * size_t(s.width) + size_t(x);
  for (int i = 0; i < 3; i++) {
    if (!s.over.empty()) c[i] = laid(c[i], ((s.over[at] >> (8 * i)) & 0xFF) / 255.0, (s.over[at] >> 24) / 255.0);
    if (!s.turned.empty()) c[i] = turnedRound(c[i], ((s.turned[at] >> (8 * i)) & 0xFF) / 255.0);
  }
  auto byte = [](double v) { return int(std::lround(v * 255)); };
  return {byte(c[2]), byte(c[1]), byte(c[0])};
}

constexpr Rgb kBlack{0, 0, 0}, kWhite{255, 255, 255}, kPage{30, 30, 30}, kBlue{0, 120, 215};
static Rgb round(Rgb c) { return {255 - c.r, 255 - c.g, 255 - c.b}; }

/** Two masks from pictures of characters: '#' black, 'O' white, 'x' the screen turned round, '.' the screen as it is. */
static std::vector<uint8_t> masks(std::initializer_list<const char*> rows, uint32_t pitch) {
  const size_t h = rows.size();
  std::vector<uint8_t> data(pitch * h * 2);
  size_t y = 0;
  for (const char* row : rows) {
    for (size_t x = 0; row[x]; x++) {
      const uint8_t bit = uint8_t(0x80 >> (x % 8));
      if (row[x] == '.' || row[x] == 'x') data[y * pitch + x / 8] |= bit;
      if (row[x] == 'O' || row[x] == 'x') data[(y + h) * pitch + x / 8] |= bit;
    }
    ++y;
  }
  return data;
}

static std::vector<uint8_t> pixels(std::initializer_list<uint32_t> all) { // (0xAARRGGBB)
  std::vector<uint8_t> data;
  for (uint32_t c : all) for (int i = 0; i < 4; i++) data.push_back(uint8_t(c >> (8 * i)));
  return data;
}

static void shapes() {
  { // the text cursor: nothing but pixels that turn the screen round
    const auto data = masks({"xxx.xxx...", "...x......", "...x......", "xxx.xxx..."}, 4);
    Shape s;
    check(shapeFrom(Kind::Mono, 10, 8, 4, data.data(), data.size(), s) && s.width == 10 && s.height == 4, "the text cursor is a shape");
    check(s.over.empty() && !s.turned.empty(), "… of the turning kind only");
    for (Rgb on : {kBlack, kWhite, kPage, kBlue}) {
      check(seen(s, 3, 1, on) == round(on), "the text cursor is seen on every page, dark ones too");
      check(seen(s, 4, 1, on) == on && seen(s, 9, 3, on) == on, "… and beside it the page is as it was");
    }
  }
  { // an arrow of one bit: a black edge, white in it, wider than a byte
    const auto data = masks({"#...........", "##..........", "#O#.........", "#OO#.......x"}, 2);
    Shape s;
    check(shapeFrom(Kind::Mono, 12, 8, 2, data.data(), data.size(), s) && !s.over.empty() && !s.turned.empty(), "an arrow with a turning pixel: both layers");
    check(seen(s, 0, 3, kBlue) == kBlack && seen(s, 1, 3, kBlue) == kWhite && seen(s, 5, 0, kBlue) == kBlue && seen(s, 11, 3, kBlue) == round(kBlue), "… each pixel of its own kind");
  }
  { // the usual arrow: colours with a soft edge
    const auto data = pixels({0xFF000000, 0xFFFFFFFF, 0x80000000, 0x00000000});
    Shape s;
    check(shapeFrom(Kind::Color, 4, 1, 16, data.data(), data.size(), s) && s.turned.empty(), "a coloured arrow: one layer");
    check(seen(s, 0, 0, kBlue) == kBlack && seen(s, 1, 0, kBlue) == kWhite && seen(s, 3, 0, kBlue) == kBlue, "… its pixels, and the screen beside them");
    const Rgb soft = seen(s, 2, 0, kWhite);
    check(soft.r == 127 && soft.g == 127 && soft.b == 127, "… its soft shadow half of each");
  }
  { // colours with a mask: 0 puts the colour there, 0xFF turns the screen by it
    const auto data = pixels({0x00FF0000, 0xFFFFFFFF, 0xFF000000, 0x00000000});
    Shape s;
    check(shapeFrom(Kind::Masked, 4, 1, 16, data.data(), data.size(), s) && !s.over.empty() && !s.turned.empty(), "a masked one: both layers");
    for (Rgb on : {kBlack, kWhite, kPage, kBlue})
      check(seen(s, 0, 0, on) == Rgb{255, 0, 0} && seen(s, 1, 0, on) == round(on) && seen(s, 2, 0, on) == on && seen(s, 3, 0, on) == kBlack, "… put there, turned, left alone, black");
  }
  { // an empty one (a game's own way to hide it)
    const auto data = masks({"........", "........"}, 1);
    Shape s;
    check(shapeFrom(Kind::Mono, 8, 4, 1, data.data(), data.size(), s) && s.over.empty() && s.turned.empty(), "an empty pointer: nothing is drawn");
  }
  // what is no shape is not read
  Shape s;
  const std::vector<uint8_t> little(64);
  check(!shapeFrom(Kind::Color, 32, 32, 128, little.data(), little.size(), s), "less data than it says");
  check(!shapeFrom(Kind::Color, 4, 4, 8, little.data(), little.size(), s), "rows shorter than its width");
  check(!shapeFrom(Kind::Mono, 0, 8, 4, little.data(), little.size(), s) && !shapeFrom(Kind::Mono, 8, 1, 1, little.data(), little.size(), s), "no width, no height");
  check(!shapeFrom(Kind(3), 4, 4, 16, little.data(), little.size(), s) && !shapeFrom(Kind::Color, 4, 4, 16, nullptr, 64, s), "another kind, no data");
  check(!shapeFrom(Kind::Color, 0x40000001u, 1, 4, little.data(), little.size(), s), "a width that would not fit the count");
}

/** From the viewer's pixel to the shared computer's, and back out of Windows' own calculation. */
static void places() {
  auto cut = [](int wire, int size) { return int(int64_t(wire) * (size - 1) / 65535); }; // (a sharer from before)
  for (int remote : {800, 1024, 1366, 1920, 2560, 3440, 3840, 5120, 7680}) {
    for (int here : {333, 640, 853, 1024, 1366, 1920, 2560, 3024, 3840, 5120}) {
      int wrong = 0, before = -1;
      const double k = double(remote) / here; // (our pixel i shows the remote ones from i*k to (i+1)*k)
      for (int i = 0; i < here; i++) {
        const int px = pixelUnder(i, here, remote), wire = toWire(px, remote);
        if (px + 1 <= i * k || px >= (i + 1) * k || px < before) ++wrong;
        if (here == remote && px != i) ++wrong;
        if (wire < 0 || wire > 65535 || fromWire(wire, remote) != px || cut(wire, remote) != px) ++wrong;
        before = px;
      }
      const std::string sizes = std::to_string(remote) + " shown " + std::to_string(here) + " wide";
      check(!wrong, sizes + ": each pixel means one that is seen there (" + std::to_string(wrong) + " wrong)");
      check(pixelUnder(0, here, remote) == 0 && pixelUnder(here - 1, here, remote) == remote - 1 && toWire(0, remote) == 0 && toWire(remote - 1, remote) == 65535, sizes + ": both edges are reached");
    }
  }
  // macOS tells 1/256 of a point: exactly the pixel that is drawn there, and every one of them can be pointed at
  for (int remote : {800, 1366, 1920, 3840, 5120, 7680}) {
    for (double here : {987.75, 1366.0, 1920.0, 3024.0, 3840.0}) {
      const double k = remote / here, step = 1 / 256.0;
      int wrong = 0, last = -1, missed = 0;
      for (double at = 0; at < here; at += step) {
        const int px = pixelAt(at, here, remote);
        if (px > at * k + 1e-3 || px + 1 < at * k - 1e-3 || px < last) ++wrong;
        missed += px > last + 1;
        last = px;
      }
      char sizes[64];
      std::snprintf(sizes, sizeof sizes, "%d shown %g wide", remote, here);
      check(!wrong && !missed && last == remote - 1, std::string(sizes) + ": the pixel that is drawn there, none left out (" + std::to_string(wrong) + " wrong, " + std::to_string(missed) + " missed)");
    }
  }
  // the whole of a bigger screen shared in a smaller picture: still the place that is seen
  int off = 0;
  for (int i = 0; i < 1920; i++) {
    const int there = fromWire(toWire(pixelUnder(i, 1920, 1920), 1920), 3840);
    if (there < 2 * i || there > 2 * i + 1) ++off;
  }
  check(!off, "a 4K screen shared in Full HD: the click lands on what is seen (" + std::to_string(off) + " wrong)");
  check(pixelUnder(-5, 100, 200) == 0 && pixelUnder(400, 100, 200) == 199 && pixelUnder(3, 0, 100) == 0 && pixelUnder(3, 100, 0) == 0, "beside the picture: its edge");
  check(pixelAt(-5, 100, 200) == 0 && pixelAt(400, 100, 200) == 199 && pixelAt(3, 0, 100) == 0 && pixelAt(3, 100, 0) == 0 && pixelAt(NAN, 100, 100) == 0, "… with fractions as well");
  check(toWire(-3, 100) == 0 && toWire(300, 100) == 65535 && toWire(5, 1) == 0 && toWire(5, 0) == 0, "… on the way too");
  check(fromWire(-1, 100) == 0 && fromWire(70000, 100) == 99 && fromWire(5, 1) == 0, "… and from a stranger");
  for (int desktop : {1024, 1366, 1920, 3840, 5760, 7680, 15360, 32000}) { // (several screens side by side)
    int wrong = 0;
    for (int px = 0; px < desktop; px++) {
      const long n = forSendInput(px, desktop);
      if (n < 0 || n > 65535 || (n * int64_t(desktop)) >> 16 != px) ++wrong;
    }
    check(!wrong, "Windows comes to the same pixel of a desktop " + std::to_string(desktop) + " wide (" + std::to_string(wrong) + " wrong)");
  }
}

int main() {
  shapes();
  places();
  std::printf("the pointer: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
