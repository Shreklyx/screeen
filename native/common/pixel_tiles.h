#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <string>

// SLP2 v1: independently transferable raw tiles. Multibyte pixel components are
// little endian. Do not normalize floats, unpack channels or transmit row padding.
namespace ss::tiles {
enum class Layout : uint8_t { BGRA8 = 1, RGB10A2, RGBA12in16, RGBA16, RGBA16F };
enum class Primaries : uint8_t { BT709 = 1, DisplayP3, BT2020 };
enum class Transfer : uint8_t { SRGB = 1, Linear, PQ, HLG };
enum class Range : uint8_t { Full = 1, Narrow };
enum class Alpha : uint8_t { Straight = 1, Premultiplied, Opaque };
struct Format {
  uint16_t width = 0, height = 0;
  Layout layout = Layout::BGRA8;
  Primaries primaries = Primaries::BT709;
  Transfer transfer = Transfer::SRGB;
  Range range = Range::Full;
  Alpha alpha = Alpha::Straight;
  // Canonical static metadata. The 24 ST 2086 bytes and four CTA-861.3
  // content-light bytes use big-endian fields. Present bits are 1 and 2.
  uint8_t hdrFlags = 0;
  std::array<uint8_t, 28> hdr{};
};
constexpr uint32_t kTileSize = 128;
constexpr size_t kHeader = 52;
size_t bytesPerPixel(Layout layout);
bool valid(const Format& format);
std::string profile(const Format& format);
bool matches(const Format& format, const uint8_t* packet, size_t length);
uint32_t count(const Format& format);
// Destination contains exactly one packet on success. RGB10A2 has R in
// bits 0..9 and A in 30..31. RGBA12in16 stores 12 significant low bits.
bool encode(const Format&, uint64_t frameId, uint32_t index, const uint8_t* src,
            size_t capacity, size_t stride, std::vector<uint8_t>& packet);
enum class Received { Rejected, Stale, Duplicate, Partial, Complete };
class Receiver {
 public:
  // The consumer provides one frame surface and an explicitly accepted format.
  // Read/present it only after Complete, before calling push again.
  Receiver(const Format&, uint8_t* surface, size_t capacity, size_t stride);
  Received push(const uint8_t* packet, size_t length);
  uint64_t incompleteFrames() const { return incomplete_; }
  uint64_t frameId() const { return current_; }
 private:
  Format accepted_;
  uint8_t* surface_;
  size_t stride_;
  std::vector<uint8_t> seen_;
  uint64_t current_ = 0, incomplete_ = 0;
  uint32_t received_ = 0;
};
}
