// The test window's picture: it says which run and which frame it is, and can be painted again, pixel for pixel, from
// that alone. So whoever gets it – straight from the screen, out of a decoder, in a browser (test/browser/card.js reads
// the same) – can tell what is missing, late, repeated, torn, or of another colour. No system font: the same everywhere.
//
// 80 × 45 units (a unit is 16 pixels on 1280×720): a strip of 2 × 64 black and white cells (the run, the frame, the
// clicks, a checksum), the same for people to read, a colour chart, one-pixel patterns, the target to click, small
// Hungarian text light on dark and dark on light, a line that scrolls, and a square that moves fast.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace card {

struct Id {
  uint64_t run = 0; // (of the run's name: runOf)
  uint32_t frame = 0;
  uint8_t clicks = 0; // how often the target was clicked, modulo 256
};

/** BGRA, `stride` bytes a row. */
struct View {
  const uint8_t* data = nullptr;
  int width = 0, height = 0;
  size_t stride = 0;
  const uint8_t* at(int x, int y) const { return data + size_t(y) * stride + size_t(x) * 4; }
};
struct Area { int x = 0, y = 0, w = 0, h = 0; };

inline uint64_t runOf(const std::string& name) { // FNV-1a
  uint64_t h = 0xcbf29ce484222325ull;
  for (unsigned char c : name) h = (h ^ c) * 0x100000001b3ull;
  return h;
}

constexpr int kColumns = 80, kRows = 45, kMinUnit = 8;
/** The unit of a card on a w × h surface; the rest of the surface stays grey. */
inline int unitFor(int w, int h) { return std::min(w / kColumns, h / kRows); }

constexpr uint32_t kChart[24] = { // 0xRRGGBB
    0xff0000, 0x00ff00, 0x0000ff, 0x00ffff, 0xff00ff, 0xffff00, 0xffffff, 0x000000, 0xc08070, 0xe0b090, 0x604030, 0x408040,
    0x4060a0, 0x804080, 0xa06020, 0x208080, 0x101010, 0x303030, 0x505050, 0x707070, 0x909090, 0xb0b0b0, 0xd0d0d0, 0xf0f0f0};
constexpr uint32_t kTarget[8] = {0x20a040, 0xe02020, 0x2040e0, 0xf0d000, 0xd020d0, 0x00c0d0, 0xf08000, 0xf0f0f0};

namespace detail {

// 5 × 7 letters, a row a byte; the accents go into two rows above
struct Glyph { char c; uint8_t rows[7]; };
constexpr Glyph kGlyphs[] = {
    {'a', {0, 0, 14, 1, 15, 17, 15}}, {'b', {16, 16, 22, 25, 17, 17, 30}}, {'c', {0, 0, 14, 16, 16, 17, 14}}, {'d', {1, 1, 13, 19, 17, 17, 15}},
    {'e', {0, 0, 14, 17, 31, 16, 14}}, {'f', {6, 9, 8, 28, 8, 8, 8}}, {'g', {0, 15, 17, 17, 15, 1, 14}}, {'h', {16, 16, 22, 25, 17, 17, 17}},
    {'i', {4, 0, 12, 4, 4, 4, 14}}, {'j', {2, 0, 6, 2, 2, 18, 12}}, {'k', {16, 16, 18, 20, 24, 20, 18}}, {'l', {12, 4, 4, 4, 4, 4, 14}},
    {'m', {0, 0, 26, 21, 21, 17, 17}}, {'n', {0, 0, 22, 25, 17, 17, 17}}, {'o', {0, 0, 14, 17, 17, 17, 14}}, {'p', {0, 0, 30, 17, 30, 16, 16}},
    {'q', {0, 0, 13, 19, 15, 1, 1}}, {'r', {0, 0, 22, 25, 16, 16, 16}}, {'s', {0, 0, 14, 16, 14, 1, 30}}, {'t', {8, 8, 28, 8, 8, 9, 6}},
    {'u', {0, 0, 17, 17, 17, 19, 13}}, {'v', {0, 0, 17, 17, 17, 10, 4}}, {'w', {0, 0, 17, 17, 21, 21, 10}}, {'x', {0, 0, 17, 10, 4, 10, 17}},
    {'y', {0, 0, 17, 17, 15, 1, 14}}, {'z', {0, 0, 31, 2, 4, 8, 31}}, {'0', {14, 17, 19, 21, 25, 17, 14}}, {'1', {4, 12, 4, 4, 4, 4, 14}},
    {'2', {14, 17, 1, 2, 4, 8, 31}}, {'3', {31, 2, 4, 2, 1, 17, 14}}, {'4', {2, 6, 10, 18, 31, 2, 2}}, {'5', {31, 16, 30, 1, 1, 17, 14}},
    {'6', {6, 8, 16, 30, 17, 17, 14}}, {'7', {31, 1, 2, 4, 8, 8, 8}}, {'8', {14, 17, 17, 14, 17, 17, 14}}, {'9', {14, 17, 17, 15, 1, 2, 12}},
    {'-', {0, 0, 0, 31, 0, 0, 0}}, {'.', {0, 0, 0, 0, 0, 12, 12}}, {',', {0, 0, 0, 0, 12, 4, 8}}, {':', {0, 12, 12, 0, 12, 12, 0}},
    {'I', {0, 0, 12, 4, 4, 4, 14}}, // (i without its dot, for í)
};
enum Accent { kNone, kAcute, kDots, kDouble };
constexpr uint8_t kAccents[4][2] = {{0, 0}, {2, 4}, {10, 0}, {9, 18}};

inline const uint8_t* rowsOf(char c) {
  for (const Glyph& g : kGlyphs) if (g.c == c) return g.rows;
  return nullptr;
}

/** The next letter of UTF-8 text: its base and accent (only what Hungarian lower case needs; anything else: a space). */
inline char next(const std::string& s, size_t& i, Accent& accent) {
  accent = kNone;
  const unsigned char c = static_cast<unsigned char>(s[i++]);
  if (c < 0x80) return char(c);
  const unsigned char d = i < s.size() ? static_cast<unsigned char>(s[i++]) : 0;
  if (c == 0xC3) switch (d) {
    case 0xA1: accent = kAcute; return 'a';
    case 0xA9: accent = kAcute; return 'e';
    case 0xAD: accent = kAcute; return 'I';
    case 0xB3: accent = kAcute; return 'o';
    case 0xB6: accent = kDots; return 'o';
    case 0xBA: accent = kAcute; return 'u';
    case 0xBC: accent = kDots; return 'u';
  }
  if (c == 0xC5 && d == 0x91) { accent = kDouble; return 'o'; }
  if (c == 0xC5 && d == 0xB1) { accent = kDouble; return 'u'; }
  return ' ';
}

inline uint16_t crc16(const uint8_t* p, size_t n) { // CCITT
  uint16_t r = 0xffff;
  for (size_t i = 0; i < n; ++i) {
    r = uint16_t(r ^ (p[i] << 8));
    for (int b = 0; b < 8; ++b) r = uint16_t(r & 0x8000 ? (r << 1) ^ 0x1021 : r << 1);
  }
  return r;
}

/** The strip's 16 bytes: a mark, the run, the frame, the clicks, the checksum of all that. */
inline void codeOf(const Id& id, uint8_t (&b)[16]) {
  b[0] = 0xB2;
  for (int i = 0; i < 8; ++i) b[1 + i] = uint8_t(id.run >> (56 - 8 * i));
  for (int i = 0; i < 4; ++i) b[9 + i] = uint8_t(id.frame >> (24 - 8 * i));
  b[13] = id.clicks;
  const uint16_t crc = crc16(b, 14);
  b[14] = uint8_t(crc >> 8);
  b[15] = uint8_t(crc);
}
constexpr int kStripX = 8, kStripY = 1; // (units; two rows of 64 cells, each 1 × 2)

}  // namespace detail

/** The square's left edge, in units: there and back, two units a frame. */
inline int squareAt(uint32_t frame) {
  constexpr int kWay = kColumns - 2 - 6;
  const int t = int((uint64_t(frame) * 2) % (2 * kWay));
  return 1 + (t < kWay ? t : 2 * kWay - t);
}

class Painter {
 public:
  Painter(int width, int height, std::string run) : name_(std::move(run)), run_(runOf(name_)), w_(width), h_(height), u_(unitFor(width, height)), px_(size_t(width) * size_t(height)) {
    still();
  }
  int unit() const { return u_; }
  uint64_t run() const { return run_; }
  View view() const { return {reinterpret_cast<const uint8_t*>(px_.data()), w_, h_, size_t(w_) * 4}; }
  Area whole() const { return {0, 0, kColumns * u_, kRows * u_}; }
  Area target() const { return units(59, 10, 20, 12); }
  /** What frame() changes. */
  std::vector<Area> moving() const { return {units(0, 0, 80, 10), target(), units(1, 32, 78, 12)}; }

  const View frame(uint32_t n, uint8_t clicks) {
    uint8_t code[16];
    detail::codeOf({run_, n, clicks}, code);
    for (int i = 0; i < 128; ++i) fill(units(detail::kStripX + i % 64, detail::kStripY + 2 * (i / 64), 1, 2), code[i / 8] >> (7 - i % 8) & 1 ? 0xffffff : 0);
    char line[160];
    std::snprintf(line, sizeof line, "zeylu pr\xC3\xB3" "bak\xC3\xA9p  %s  k\xC3\xA9p %08u  kattint\xC3\xA1s %u", name_.c_str(), unsigned(n), unsigned(clicks));
    const Area head = units(1, 6, 78, 3);
    fill(head, 0xf4f4f4);
    text(line, head.x + u_, head.y + u_ / 2, std::max(1, u_ / 8), 0x101010, head);
    fill(target(), kTarget[clicks % 8]);
    // the line that scrolls, four of its own pixels a frame
    const Area band = units(1, 32, 78, 3);
    const int scale = std::max(1, u_ / 8), step = 6 * scale, length = int(letters(kScroll)) * step;
    fill(band, 0x182028);
    const int shift = int((uint64_t(n) * uint64_t(4 * scale)) % uint64_t(length));
    for (int x = band.x - shift; x < band.x + band.w; x += length) text(kScroll, x, band.y + u_ / 2, scale, 0xffe080, band);
    // the square, over diagonal lines
    const Area field = units(1, 35, 78, 9);
    for (int y = 0; y < field.h; ++y) {
      uint32_t* row = &px_[size_t(field.y + y) * size_t(w_) + size_t(field.x)];
      for (int x = 0; x < field.w; ++x) row[x] = 0xff000000u | ((x + y) % (2 * u_) < u_ ? 0x203060 : 0x283a70);
    }
    fill(units(squareAt(n), 36, 6, 6), 0xff8000);
    return view();
  }

  static constexpr const char* kText = "\xC3\xA1rv\xC3\xADzt\xC5\xB1r\xC5\x91 t\xC3\xBCk\xC3\xB6rf\xC3\xBAr\xC3\xB3g\xC3\xA9p, 0123456789. a gyors barna r\xC3\xB3ka \xC3\xA1tugrik a lusta kutya felett: ";

 private:
  static constexpr const char* kScroll = "g\xC3\xB6rgetett sor: a bet\xC5\xB1k minden k\xC3\xA9pkock\xC3\xA1n arr\xC3\xA9" "bb mennek, \xC3\xA9s k\xC3\xB6zben olvashat\xC3\xB3k maradnak.   ";
  std::string name_;
  uint64_t run_;
  int w_, h_, u_;
  std::vector<uint32_t> px_; // 0xAARRGGBB: B, G, R, A in memory

  Area units(int x, int y, int w, int h) const { return {x * u_, y * u_, w * u_, h * u_}; }
  static size_t letters(const std::string& s) { size_t n = 0; for (unsigned char c : s) n += (c & 0xC0) != 0x80; return n; }
  void fill(const Area& a, uint32_t rgb) {
    for (int y = a.y; y < a.y + a.h; ++y) std::fill_n(&px_[size_t(y) * size_t(w_) + size_t(a.x)], a.w, 0xff000000u | rgb);
  }
  void text(const std::string& s, int x, int y, int scale, uint32_t rgb, const Area& in) {
    for (size_t i = 0; i < s.size() && x < in.x + in.w; x += 6 * scale) {
      detail::Accent accent;
      const uint8_t* rows = detail::rowsOf(detail::next(s, i, accent));
      if (!rows || x + 5 * scale <= in.x) continue;
      for (int r = 0; r < 9; ++r) {
        const uint8_t bits = r < 2 ? detail::kAccents[accent][r] : rows[r - 2];
        for (int c = 0; c < 5; ++c) {
          if (!(bits >> (4 - c) & 1)) continue;
          const int x0 = std::max(in.x, x + c * scale), x1 = std::min(in.x + in.w, x + (c + 1) * scale);
          const int y0 = y + r * scale, y1 = std::min(in.y + in.h, y0 + scale);
          for (int yy = y0; yy < y1; ++yy) for (int xx = x0; xx < x1; ++xx) px_[size_t(yy) * size_t(w_) + size_t(xx)] = 0xff000000u | rgb;
        }
      }
    }
  }
  void still() {
    std::fill(px_.begin(), px_.end(), 0xff707070u);
    if (u_ < kMinUnit) return;
    fill(units(0, 0, 80, 45), 0xffffff);
    fill(units(2, 1, 4, 4), 0); // (dark on the left, light on the right: which way round it is)
    for (int i = 0; i < 24; ++i) fill(units(1 + 4 * (i % 8), 10 + 4 * (i / 8), 4, 4), kChart[i]);
    // one-pixel patterns: |, –, a checkerboard, coloured lines
    const Area p = units(35, 10, 22, 12);
    for (int y = 0; y < p.h; ++y) for (int x = 0; x < p.w; ++x) {
      const bool right = x >= p.w / 2, low = y >= p.h / 2;
      const uint32_t c = !low ? ((right ? y : x) & 1 ? 0xffffff : 0) : !right ? ((x ^ y) & 1 ? 0xffffff : 0) : x % 4 ? 0 : (x / 4) % 3 == 0 ? 0xff0000 : (x / 4) % 3 == 1 ? 0x00ff00 : 0x4040ff;
      px_[size_t(p.y + y) * size_t(w_) + size_t(p.x + x)] = 0xff000000u | c;
    }
    // small text: as small as the letters are, and twice that; dark on light, light on dark
    for (int side = 0; side < 2; ++side) {
      const Area a = units(side ? 40 : 1, 23, 39, 8);
      fill(a, side ? 0x202020 : 0xfafafa);
      std::string s;
      while (letters(s) < size_t(a.w / 6 + 90)) s += kText;
      for (int y = a.y + 2, line = 0; y + 9 <= a.y + a.h; ++line) {
        const int scale = y < a.y + a.h / 2 ? 1 : 2;
        if (y + 9 * scale > a.y + a.h) break;
        text(s.substr(size_t(line % 2 ? 0 : 27)), a.x + 4, y, scale, side ? 0xf0f0f0 : 0x101010, a);
        y += 11 * scale;
      }
    }
  }
};

/* ---- reading ---- */

inline int luma(const uint8_t* p) { return (p[2] * 54 + p[1] * 183 + p[0] * 19) >> 8; }

/** The middle of a box, averaged. */
inline double middle(const View& v, double x, double y, double w, double h) {
  const int x0 = int(x + w * 0.3), x1 = std::max(x0 + 1, int(x + w * 0.7)), y0 = int(y + h * 0.3), y1 = std::max(y0 + 1, int(y + h * 0.7));
  if (x0 < 0 || y0 < 0 || x1 > v.width || y1 > v.height) return -1;
  int sum = 0;
  for (int yy = y0; yy < y1; ++yy) for (int xx = x0; xx < x1; ++xx) sum += luma(v.at(xx, yy));
  return double(sum) / ((x1 - x0) * (y1 - y0));
}

/** Which picture this is: the card lies at x0, y0 and its unit is `unit` pixels here (a scaled picture: any number). */
inline bool read(const View& v, double x0, double y0, double unit, Id& id) {
  if (!v.data || unit < 2) return false;
  const double dark = middle(v, x0 + 2 * unit, y0 + unit, 4 * unit, 4 * unit), light = middle(v, x0 + 73 * unit, y0 + unit, 4 * unit, 4 * unit);
  if (dark < 0 || light - dark < 80) return false;
  uint8_t b[16] = {};
  for (int i = 0; i < 128; ++i) {
    const double m = middle(v, x0 + (detail::kStripX + i % 64) * unit, y0 + (detail::kStripY + 2 * (i / 64)) * unit, unit, 2 * unit);
    if (m > (dark + light) / 2) b[i / 8] = uint8_t(b[i / 8] | (0x80 >> i % 8));
  }
  if (b[0] != 0xB2 || detail::crc16(b, 14) != uint16_t(b[14] << 8 | b[15])) return false;
  id = Id();
  for (int i = 0; i < 8; ++i) id.run = id.run << 8 | b[1 + i];
  for (int i = 0; i < 4; ++i) id.frame = id.frame << 8 | b[9 + i];
  id.clicks = b[13];
  return true;
}

struct Difference {
  size_t pixels = 0;   // not the same
  int worst = 0;       // the largest difference of one colour of one pixel
  int x = -1, y = -1;  // the first
  double psnr = INFINITY;
};
/** `got` against `want` (its top left corner lies at x0, y0 of `got`), in an area of `want`. */
inline Difference compare(const View& got, int x0, int y0, const View& want, const Area& a) {
  Difference d;
  double sum = 0;
  for (int y = a.y; y < a.y + a.h; ++y) for (int x = a.x; x < a.x + a.w; ++x) {
    const uint8_t *p = got.at(x0 + x, y0 + y), *q = want.at(x, y);
    int worst = 0;
    for (int c = 0; c < 3; ++c) { const int e = std::abs(p[c] - q[c]); worst = std::max(worst, e); sum += double(e) * e; }
    if (!worst) continue;
    if (!d.pixels++) { d.x = x; d.y = y; }
    d.worst = std::max(d.worst, worst);
  }
  if (sum > 0) d.psnr = 10 * std::log10(65025.0 * 3 * a.w * a.h / sum);
  return d;
}

/** The colour chart: the largest distance of a patch's middle from what it should be (0…255; -1: outside). */
inline double chartError(const View& v, double x0, double y0, double unit) {
  double worst = 0;
  for (int i = 0; i < 24; ++i) {
    const double x = x0 + (1 + 4 * (i % 8)) * unit, y = y0 + (10 + 4 * (i / 8)) * unit;
    const int ax = int(x + 1.5 * unit), bx = std::max(ax + 1, int(x + 2.5 * unit)), ay = int(y + 1.5 * unit), by = std::max(ay + 1, int(y + 2.5 * unit));
    if (ax < 0 || ay < 0 || bx > v.width || by > v.height) return -1;
    for (int c = 0; c < 3; ++c) {
      double sum = 0;
      for (int yy = ay; yy < by; ++yy) for (int xx = ax; xx < bx; ++xx) sum += v.at(xx, yy)[c];
      worst = std::max(worst, std::abs(sum / ((bx - ax) * (by - ay)) - double(kChart[i] >> (8 * c) & 255)));
    }
  }
  return worst;
}

/** Is the square where this frame has it? (the strip of one frame and the square of another: a torn picture) */
inline bool whole(const View& v, double x0, double y0, double unit, uint32_t frame) {
  const auto orange = [&](int column) {
    const int x = int(x0 + (column + 0.5) * unit), y = int(y0 + 39 * unit);
    if (x < 0 || y < 0 || x >= v.width || y >= v.height) return false;
    const uint8_t* p = v.at(x, y);
    return p[2] > 160 && p[0] < 100;
  };
  const int at = squareAt(frame);
  return orange(at + 1) && orange(at + 4) && !(at > 2 && orange(at - 2)) && !(at + 7 < kColumns - 2 && orange(at + 7));
}

/* ---- one picture after the other ---- */

/** What came, in order. A picture that shows the same frame again is no new one, and none that cannot be read is good. */
class Series {
 public:
  explicit Series(uint64_t run) : run_(run) {}
  enum What { kNew, kAgain, kBack, kForeign, kUnreadable };
  What add(bool readable, const Id& id, double nowMs, bool torn = false) {
    if (!readable) { ++unreadable; return kUnreadable; }
    if (id.run != run_) { ++foreign; return kForeign; }
    if (torn) ++this->torn;
    if (fresh && id.frame == last.frame && id.clicks == last.clicks) { ++again; return kAgain; }
    if (fresh && int32_t(id.frame - last.frame) < 0) { ++back; return kBack; }
    if (fresh) { missed += id.frame - last.frame ? id.frame - last.frame - 1 : 0; longestMs = std::max(longestMs, nowMs - lastMs_); } else firstMs = nowMs;
    last = id;
    lastMs_ = nowMs;
    ++fresh;
    return kNew;
  }
  double seconds() const { return fresh > 1 ? (lastMs_ - firstMs) / 1000 : 0; }
  double fps() const { return seconds() > 0 ? double(fresh - 1) / seconds() : 0; }
  uint64_t fresh = 0, again = 0, back = 0, foreign = 0, unreadable = 0, torn = 0, missed = 0;
  double longestMs = 0, firstMs = 0;
  Id last;

 private:
  uint64_t run_;
  double lastMs_ = 0;
};

/** Clicks on the target and waits for the picture that shows it: the way there and back, as the one who clicks sees it.
 *  `click` gets the place on the picture, 0…1 each way. Fed with every picture that could be read. */
class Clicker {
 public:
  Clicker(int wanted, std::function<void(double x, double y)> click) : wanted_(wanted), click_(std::move(click)) {}
  void picture(const Id& id, double nowMs, double unit, int width, int height) {
    if (waiting_ && id.clicks == expected_) { ms.push_back(nowMs - sentAt_); waiting_ = false; nextAt_ = nowMs + pause(); }
    else if (waiting_ && nowMs - sentAt_ > 2000) { ++lost; waiting_ = false; nextAt_ = nowMs; }
    if (waiting_ || done() || nowMs < nextAt_) return;
    waiting_ = true;
    expected_ = uint8_t(id.clicks + 1);
    sentAt_ = nowMs;
    click_(69 * unit / width, 16 * unit / height);
  }
  bool done() const { return int(ms.size() + lost) >= wanted_; }
  std::vector<double> ms;
  size_t lost = 0; // no answer within two seconds

 private:
  double pause() { seed_ = seed_ * 1103515245u + 12345u; return 90 + (seed_ >> 16) % 80; } // (never in step with the pictures)
  int wanted_;
  std::function<void(double, double)> click_;
  bool waiting_ = false;
  uint8_t expected_ = 0;
  double sentAt_ = 0, nextAt_ = 0;
  uint32_t seed_ = 1;
};

/** The application's side: was the target hit? (x, y: 0…1 on the picture) */
inline bool onTarget(double x, double y, int width, int height) {
  const double u = unitFor(width, height), px = x * width, py = y * height;
  return px >= 59 * u && px < 79 * u && py >= 10 * u && py < 22 * u;
}

/** p50, p95 … of what was measured; NaN: nothing was. */
inline double quantile(std::vector<double> v, double q) {
  if (v.empty()) return NAN;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, size_t(std::ceil(q * double(v.size()))) - (q > 0 ? 1 : 0))];
}

}  // namespace card
