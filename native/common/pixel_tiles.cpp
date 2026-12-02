#include "pixel_tiles.h"
#include "../core/bytes.h"
#include <algorithm>
#include <cstring>

namespace ss::tiles {
size_t bytesPerPixel(Layout layout) {
  switch (layout) {
    case Layout::BGRA8: case Layout::RGB10A2: return 4;
    case Layout::RGBA12in16: case Layout::RGBA16: case Layout::RGBA16F: return 8;
    default: return 0;
  }
}

bool valid(const Format& f) {
  if (!f.width || !f.height || f.width > 8192 || f.height > 8192 ||
      uint32_t(f.width) * f.height > 8192u * 4320 || !bytesPerPixel(f.layout) ||
      f.primaries < Primaries::BT709 || f.primaries > Primaries::BT2020 ||
      f.transfer < Transfer::SRGB || f.transfer > Transfer::HLG ||
      f.range < Range::Full || f.range > Range::Narrow ||
      f.alpha < Alpha::Straight || f.alpha > Alpha::Opaque || f.hdrFlags > 3) return false;
  for (size_t i = 0; i < f.hdr.size(); ++i)
    if (!(f.hdrFlags & (i < 24 ? 1 : 2)) && f.hdr[i]) return false;
  return true;
}

static uint32_t tileSpan(uint16_t samples) { return (samples + kTileSize - 1) / kTileSize; }
uint32_t count(const Format& f) {
  return valid(f) ? tileSpan(f.width) * tileSpan(f.height) : 0;
}

static bool fits(const Format& f, size_t capacity, size_t stride) {
  const size_t row = f.width * bytesPerPixel(f.layout);
  return valid(f) && stride >= row && capacity >= row &&
         size_t(f.height - 1) <= (capacity - row) / stride;
}

struct Region { size_t offset, row, rows; };
static Region region(const Format& f, uint32_t index, size_t stride) {
  const uint32_t columns = tileSpan(f.width);
  const uint32_t x = index % columns * kTileSize, y = index / columns * kTileSize;
  const size_t bpp = bytesPerPixel(f.layout);
  return {y * stride + x * bpp, std::min(kTileSize, f.width - x) * bpp,
          std::min(kTileSize, f.height - y)};
}

// Fixed format descriptor starts at byte 14, immediately following tile index.
// Repeating the descriptor permits independent validation and out-of-order arrival.
static void descriptor(const Format& f, uint8_t* p) {
  putU16(p, f.width); putU16(p + 2, f.height);
  p[4] = uint8_t(f.layout); p[5] = uint8_t(f.primaries); p[6] = uint8_t(f.transfer);
  p[7] = uint8_t(f.range); p[8] = uint8_t(f.alpha); p[9] = f.hdrFlags;
  std::memcpy(p + 10, f.hdr.data(), f.hdr.size());
}

std::string profile(const Format& f) {
  if (!valid(f)) return {};
  uint8_t desc[kHeader - 14];
  descriptor(f, desc);
  return "slp2-flac-f32-v1-" + toHex(desc, sizeof desc);
}

bool matches(const Format& f, const uint8_t* p, size_t n) {
  if (!valid(f) || !p || n < kHeader || std::memcmp(p, "SLP2", 4) || !getU64(p + 4)) return false;
  uint8_t desc[kHeader - 14];
  descriptor(f, desc);
  const auto index = getU16(p + 12);
  if (index >= count(f) || std::memcmp(p + 14, desc, sizeof desc)) return false;
  const auto tile = region(f, index, 0);
  return n == kHeader + tile.row * tile.rows;
}

bool encode(const Format& f, uint64_t frameId, uint32_t index, const uint8_t* src,
            size_t capacity, size_t stride, std::vector<uint8_t>& out) {
  out.clear();
  if (!src || !frameId || !fits(f, capacity, stride) || index >= count(f)) return false;
  const auto tile = region(f, index, stride);
  out.resize(kHeader + tile.row * tile.rows);
  std::memcpy(out.data(), "SLP2", 4);
  putU64(out.data() + 4, frameId); putU16(out.data() + 12, uint16_t(index));
  descriptor(f, out.data() + 14);
  for (size_t y = 0; y < tile.rows; ++y)
    std::memcpy(out.data() + kHeader + y * tile.row, src + tile.offset + y * stride, tile.row);
  return true;
}

Receiver::Receiver(const Format& f, uint8_t* surface, size_t capacity, size_t stride)
    : accepted_(f), surface_(surface), stride_(stride),
      seen_(surface && fits(f, capacity, stride) ? count(f) : 0, 0) {}

Received Receiver::push(const uint8_t* p, size_t n) {
  if (seen_.empty() || !matches(accepted_, p, n)) return Received::Rejected;
  const auto id = getU64(p + 4);
  const auto index = getU16(p + 12);
  const auto tile = region(accepted_, index, stride_);
  if (id < current_) return Received::Stale;
  if (id > current_) {
    if (current_ && received_ < seen_.size()) ++incomplete_;
    current_ = id;
    received_ = 0;
    std::fill(seen_.begin(), seen_.end(), 0);
  }
  if (seen_[index]) return Received::Duplicate;
  for (size_t y = 0; y < tile.rows; ++y)
    std::memcpy(surface_ + tile.offset + y * stride_, p + kHeader + y * tile.row, tile.row);
  seen_[index] = 1;
  return ++received_ == seen_.size() ? Received::Complete : Received::Partial;
}
}
