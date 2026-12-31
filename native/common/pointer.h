// The mouse pointer of a computer that is shared, watched and driven: its shape as Windows gives it, and its place on the
// way from the viewer's picture to the pixel it means there. The rules alone, for every system (tests/pointer_test.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ss::pointer {

/* ---- its shape */

/** How Desktop Duplication gives it (DXGI_OUTDUPL_POINTER_SHAPE_TYPE has these numbers). */
enum class Kind : uint32_t { Mono = 1, Color = 2, Masked = 4 };

/** The pointer in the picture that goes out, as two layers. `over` is laid on the screen by its alpha. `turned` turns the
 *  screen's colours round where it is not black (Windows' exclusive or): the text cursor and some of the resizing ones are
 *  made of nothing else. (Drawn as black, they were lost on a dark page – and the viewer has no other pointer there.)
 *  A layer with nothing in it is empty. Pixels: B, G, R, A in memory. */
struct Shape {
  int width = 0, height = 0;
  std::vector<uint32_t> over, turned;
};

/** `height` as Windows says it: of the one-bit kind both masks', one under the other. False: not a shape (nothing is read
 *  past `size`). */
inline bool shapeFrom(Kind kind, uint32_t width, uint32_t height, uint32_t pitch, const uint8_t* data, size_t size, Shape& out) {
  out = {};
  const bool mono = kind == Kind::Mono;
  if (!mono && kind != Kind::Color && kind != Kind::Masked) return false;
  const uint32_t rows = height, h = mono ? height / 2 : height;
  if (!data || !width || !h || width > 1024 || h > 1024 || pitch < (mono ? (width + 7) / 8 : width * 4) || uint64_t(pitch) * rows > size) return false;
  std::vector<uint32_t> over(size_t(width) * h), turned(size_t(width) * h);
  bool any = false, turns = false;
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < width; x++) {
      uint32_t& o = over[size_t(y) * width + x];
      uint32_t& t = turned[size_t(y) * width + x];
      if (mono) {
        const uint8_t bit = uint8_t(0x80 >> (x % 8));
        const bool keep = data[size_t(y) * pitch + x / 8] & bit, flip = data[size_t(y + h) * pitch + x / 8] & bit;
        if (!keep) o = flip ? 0xFFFFFFFF : 0xFF000000;
        else if (flip) t = 0xFFFFFFFF;
      } else {
        const uint8_t* p = data + size_t(y) * pitch + size_t(x) * 4;
        const uint32_t rgb = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16;
        if (kind == Kind::Color) o = rgb | uint32_t(p[3]) << 24;
        else if (!p[3]) o = rgb | 0xFF000000;
        else if (rgb) t = rgb | 0xFF000000;
      }
      any = any || (o >> 24);
      turns = turns || (t & 0xFFFFFF);
    }
  }
  out.width = int(width);
  out.height = int(h);
  if (any) out.over = std::move(over);
  if (turns) out.turned = std::move(turned);
  return true;
}

/** What the two layers do to one colour of the screen (0…1), as the GPU blends them (windows/gpu.h) – for the tests. */
inline double laid(double screen, double layer, double alpha) { return layer * alpha + screen * (1 - alpha); }
inline double turnedRound(double screen, double layer) { return layer * (1 - screen) + screen * (1 - layer); }

/* ---- its place */

/** Which pixel of the shared picture (`remote` wide) is drawn under our pointer. `at`: from the edge of the picture here,
 *  `size`: the whole of it, both in this display's pixels – `at` with its fractions: macOS tells 1/256 of a point, so every
 *  pixel of a picture that is drawn smaller can be pointed at. */
inline int pixelAt(double at, double size, int remote) {
  if (!(at > 0) || !(size > 0) || remote <= 1) return 0;
  return int(std::floor(std::clamp(at * remote / size + 1e-6, 0.0, remote - 1.0)));
}

/** … where only whole pixels are told (Windows). It is one of those drawn under that pixel of ours, and the first and the last
 *  one can be reached: a bar that comes in at the edge of the screen waits for exactly those. (public/remote-control.js does
 *  the same.) */
inline int pixelUnder(int at, int size, int remote) {
  if (size <= 1 || remote <= 1) return 0;
  const double px = remote >= size ? double(at) * (remote - 1) / (size - 1) + 1e-6 : (at + 0.5) * remote / size;
  return int(std::floor(std::clamp(px, 0.0, remote - 1.0)));
}

/** That pixel as it goes over: 0…65535, the ends at the two edges. Both a sharer that takes the nearest pixel and an older one
 *  that cut it down come to the same. */
inline int toWire(int pixel, int remote) {
  return remote > 1 ? int((int64_t(std::clamp(pixel, 0, remote - 1)) * 65535 + remote - 2) / (remote - 1)) : 0;
}

/** The pixel it means on a screen of `size`: the nearest one. (Cut down instead, every second place of an older viewer was a
 *  pixel off.) */
inline int fromWire(int place, int size) {
  return size > 1 ? int((int64_t(std::clamp(place, 0, 65535)) * (size - 1) + 32767) / 65535) : 0;
}

/** That pixel for Windows' SendInput (MOUSEEVENTF_ABSOLUTE): it cuts the desktop's `size` into 65536 parts and takes the
 *  pixel a part falls into – the middle of ours, so that it is the same one. */
inline long forSendInput(int pixel, int size) { return size > 0 ? long((int64_t(pixel) * 2 + 1) * 32768 / size) : 0; }

}  // namespace ss::pointer
