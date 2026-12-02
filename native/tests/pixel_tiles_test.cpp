#include "pixel_tiles.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace ss::tiles;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failure at line %d\n", __LINE__); std::exit(1); } } while (0)

void roundTrip(Layout layout, uint16_t w, uint16_t h) {
  Format f;
  f.width = w; f.height = h; f.layout = layout;
  f.primaries = Primaries::BT2020; f.transfer = Transfer::PQ; f.hdrFlags = 3;
  for (size_t i = 0; i < f.hdr.size(); ++i) f.hdr[i] = uint8_t(i * 83);
  const size_t row = w * bytesPerPixel(layout), stride = row + 9;
  std::vector<uint8_t> source(h * stride, 0xee), dest(h * stride, 0xdd), packet;
  for (size_t y = 0; y < h; ++y)
    for (size_t x = 0; x < row; ++x) source[y * stride + x] = uint8_t((x * 53 + y) ^ (x >> 7));
  Receiver rx(f, dest.data(), dest.size(), stride);
  const auto tiles = count(f);
  CHECK(tiles > 1);
  auto make = [&](uint64_t id, unsigned i) {
    CHECK(encode(f, id, i, source.data(), source.size(), stride, packet));
    CHECK(packet.size() <= kHeader + 128 * 128 * 8);
  };
  make(42, 0);
  CHECK(rx.push(packet.data(), packet.size() - 1) == Received::Rejected);
  auto bad = packet;
  bad[20] = uint8_t(Transfer::Linear);
  CHECK(rx.push(bad.data(), bad.size()) == Received::Rejected);
  CHECK(rx.push(packet.data(), packet.size()) == Received::Partial);
  CHECK(rx.push(packet.data(), packet.size()) == Received::Duplicate);
  for (auto i = tiles; i > 0; --i) {
    make(43, i - 1);
    CHECK(rx.push(packet.data(), packet.size()) == (i == 1 ? Received::Complete : Received::Partial));
  }
  CHECK(rx.incompleteFrames() == 1);
  make(42, 1);
  CHECK(rx.push(packet.data(), packet.size()) == Received::Stale);
  CHECK(!encode(f, 44, tiles, source.data(), source.size(), stride, packet));
  CHECK(!encode(f, 44, 0, source.data(), source.size() - 10, stride, packet));
  for (size_t y = 0; y < h; ++y) {
    CHECK(std::equal(source.data() + y * stride, source.data() + y * stride + row, dest.data() + y * stride));
    for (size_t x = row; x < stride; ++x) CHECK(dest[y * stride + x] == 0xdd);
  }
  std::printf("%ux%u layout %u: %u reversed tiles, %zu bytes exact, row padding intact\n",
              w, h, unsigned(layout), tiles, row * h);
}
int main() {
  for (auto layout : {Layout::BGRA8, Layout::RGB10A2, Layout::RGBA12in16, Layout::RGBA16, Layout::RGBA16F})
    roundTrip(layout, 269, 131);
  roundTrip(Layout::RGBA16F, 7680, 4320);
  Format f; f.width = 8192; f.height = 8192;
  CHECK(!valid(f));
}
