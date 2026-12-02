// Each channel pair carries a current frame and (when it fits) the previous frame.
// At source rates other than 48 kHz the pair flag includes kExplicitRate, the
// packet starts with the 32-bit LE sample rate and both frames contain raw F32LE.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>
#include "lossless.h"

namespace ss {
constexpr bool supportedAudioRate(int rate) { return rate >= 8000 && rate <= 192000; }
constexpr int kExplicitRate = 4;
constexpr uint32_t readAudioWord(const uint8_t* d) {
  return uint32_t(d[0]) | (uint32_t(d[1]) << 8) | (uint32_t(d[2]) << 16) | (uint32_t(d[3]) << 24);
}
inline void writeAudioWord(uint8_t* d, uint32_t word) {
  for (int j = 0; j < 4; ++j) d[j] = uint8_t(word >> (j * 8));
}

class FlacSender {
 public:
  static constexpr int kLosslessPair = 8;
  static constexpr size_t kMaxPayload = 1100;
  static constexpr int kPacketFrames = 60;
  explicit FlacSender(int channels, int rate = 48000)
      : channels_(channels), rate_(rate), last_(channels >= 1 && channels <= 8 ? (channels + 1) / 2 : 0), raw_(last_.size()) {}

  template<typename Fn> bool send(const float* pcm, int frames, Fn fn) {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559, "IEEE float32 required");
    if (!pcm || last_.empty() || !supportedAudioRate(rate_) || frames < 1 || frames > lossless::kMaxFrames) return false;
    const size_t prefix = rate_ == 48000 ? 0 : 4;
    if (size_t(frames * std::min(2, channels_) * 4) + prefix + 2 > kMaxPayload) return false;
    uint8_t packet[kMaxPayload];
    if (prefix) writeAudioWord(packet, uint32_t(rate_));
    uint8_t* header = packet + prefix;
    uint8_t* payload = header + 2;
    float samples[lossless::kMaxFrames * 2];
    for (size_t pair = 0; pair < last_.size(); ++pair) {
      const int ch = std::min(2, channels_ - int(pair) * 2);
      bool exact24 = !prefix;
      for (int i = 0; i < frames; ++i) {
        for (int c = 0; c < ch; ++c) {
          const float& sample = pcm[i * channels_ + pair * 2 + c];
          std::memcpy(samples + i * ch + c, &sample, 4);
          if (!exact24) continue;
          double v = double(sample) * 8388608.0;
          exact24 = std::isfinite(v) && v >= -8388608.0 && v <= 8388607.0 && std::trunc(v) == v && !(v == 0 && std::signbit(sample));
        }
      }
      size_t n = exact24 ? lossless::encode(samples, ch, frames, payload, kMaxPayload - prefix - 2, number_) : 0;
      const bool raw = n == 0;
      if (raw) {
        n = size_t(frames * ch * 4);
        for (size_t i = 0; i < n / 4; ++i) {
          uint32_t bits;
          std::memcpy(&bits, samples + i, 4);
          writeAudioWord(payload + 4 * i, bits);
        }
      }
      uint16_t flags = uint16_t(n) | (raw ? 0x8000 : 0);
      size_t total = prefix + 2 + n;
      auto& prev = last_[pair];
      if (!prev.empty() && total + prev.size() <= kMaxPayload) {
        if (raw_[pair]) flags |= 0x4000;
        std::memcpy(packet + total, prev.data(), prev.size());
        total += prev.size();
      }
      header[0] = uint8_t(flags);
      header[1] = uint8_t(flags >> 8);
      prev.assign(payload, payload + n);
      raw_[pair] = raw;
      fn(int(pair) | kLosslessPair | (prefix ? kExplicitRate : 0), packet, total);
    }
    ++number_;
    return true;
  }
 private:
  int channels_, rate_;
  std::vector<std::vector<uint8_t>> last_;
  std::vector<bool> raw_;
  uint32_t number_ = 0;
};
}  // namespace ss
