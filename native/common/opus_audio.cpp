#include "opus_audio.h"

#include <opus.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ss {

namespace opus_audio {
const char* version() { return opus_get_version_string(); }
}  // namespace opus_audio

namespace {
const float K = 0.70710678f; // (−3 dB) the centre and the surrounds folded into the two sides
float soft(float x) { return x > 0.9f ? 0.9f + 0.1f * std::tanh((x - 0.9f) / 0.1f) : x < -0.9f ? -0.9f + 0.1f * std::tanh((x + 0.9f) / 0.1f) : x; }
}  // namespace

OpusSender::OpusSender(int channels, int frameSamples, int kbps, int rate)
    : channels_(channels), frame_(frameSamples), code_(frameSamples == 120 ? 0 : frameSamples == 240 ? 1 : -1), rate_(rate) {
  if (channels < 1 || channels > 8 || code_ < 0 || kbps < opus_audio::kMinKbps || kbps > opus_audio::kMaxKbps || rate < 8000 || rate > 192000) return;
  int err = 0;
  enc_ = opus_encoder_create(opus_audio::kRate, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
  if (err != OPUS_OK || !enc_) {
    enc_ = nullptr;
    return;
  }
  opus_encoder_ctl(enc_, OPUS_SET_BITRATE(kbps * 1000));
  opus_encoder_ctl(enc_, OPUS_SET_VBR(1));
  opus_encoder_ctl(enc_, OPUS_SET_VBR_CONSTRAINT(1)); // (no bursts the network would have to wait for)
  opus_encoder_ctl(enc_, OPUS_SET_COMPLEXITY(10));
  opus_encoder_ctl(enc_, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
  pending_.reserve(size_t(frame_) * 4 + 1024);
}

OpusSender::~OpusSender() {
  if (enc_) opus_encoder_destroy(enc_);
}

int OpusSender::lookahead() const {
  opus_int32 n = 0;
  if (enc_) opus_encoder_ctl(enc_, OPUS_GET_LOOKAHEAD(&n));
  return int(n);
}

void OpusSender::reset() {
  pending_.clear();
  in_.clear();
  pos_ = 0;
  previous_.clear();
  if (enc_) opus_encoder_ctl(enc_, OPUS_RESET_STATE);
}

void OpusSender::take(const float* pcm, int frames, double tsUs) {
  // a jump in the capture's time (more than 20 ms off where the waiting sound ends): a new stream
  const bool resampling = rate_ != opus_audio::kRate;
  if (!pending_.empty() || !in_.empty()) {
    double expected = resampling ? inTs_ + double(in_.size() / 2) * 1e6 / rate_ : pendingTs_ + double(pending_.size() / 2) * 1e6 / opus_audio::kRate;
    if (!(std::abs(tsUs - expected) <= 20000)) reset();
  }
  // (bounded: never more than a second waits)
  if (pending_.size() + in_.size() + size_t(frames) * 2 > size_t(opus_audio::kRate) * 4) reset();
  frames = std::min(frames, opus_audio::kRate);
  if (resampling) {
    if (in_.empty()) inTs_ = tsUs;
  } else if (pending_.empty()) {
    pendingTs_ = tsUs;
  }
  std::vector<float>& to = resampling ? in_ : pending_;
  const int ch = channels_;
  for (int i = 0; i < frames; ++i) {
    const float* s = pcm + size_t(i) * size_t(ch);
    float l, r;
    if (ch == 1) {
      l = r = s[0];
    } else if (ch == 2) {
      l = s[0];
      r = s[1];
    } else {
      // FL FR FC LFE (BL BR) (SL SR) – the LFE left out, as a stereo downmix does
      float side[2] = {0, 0};
      for (int c = 4; c < ch; ++c) side[c % 2] += K * s[c];
      l = soft(s[0] + K * s[2] + side[0]);
      r = soft(s[1] + K * s[2] + side[1]);
    }
    to.push_back(std::isfinite(l) ? l : 0.0f);
    to.push_back(std::isfinite(r) ? r : 0.0f);
  }
  if (resampling) resample();
}

// To 48 kHz: a windowed (Lanczos) sinc, 8 taps a side – widened to a low-pass below 24 kHz when the capture is faster.
void OpusSender::resample() {
  const double step = double(rate_) / opus_audio::kRate;
  const double scale = std::min(1.0, 1.0 / step);
  const int half = int(std::ceil(8 / scale));
  const long long have = (long long)(in_.size() / 2);
  auto kernel = [&](double x) {
    x *= scale;
    if (std::abs(x) < 1e-9) return 1.0;
    if (std::abs(x) >= 8) return 0.0;
    const double px = 3.14159265358979323846 * x;
    return 8 * std::sin(px) * std::sin(px / 8) / (px * px);
  };
  while ((long long)std::floor(pos_) + half + 1 < have) {
    if (pending_.empty()) pendingTs_ = inTs_ + pos_ * 1e6 / rate_;
    const long long base = (long long)std::floor(pos_);
    double l = 0, r = 0, w = 0;
    for (long long k = base - half + 1; k <= base + half; ++k) {
      const double kw = kernel(pos_ - double(k));
      const long long at = std::max(0LL, k); // (before the first sample: the first again)
      l += kw * in_[size_t(at) * 2];
      r += kw * in_[size_t(at) * 2 + 1];
      w += kw;
    }
    pending_.push_back(float(l / w));
    pending_.push_back(float(r / w));
    pos_ += step;
  }
  // what no output needs any more goes
  const long long drop = std::max(0LL, (long long)std::floor(pos_) - half);
  if (drop > 0) {
    in_.erase(in_.begin(), in_.begin() + drop * 2);
    pos_ -= double(drop);
    inTs_ += double(drop) * 1e6 / rate_;
  }
}

size_t OpusSender::encodeOne() {
  using namespace opus_audio;
  const opus_int32 n = opus_encode_float(enc_, pending_.data(), frame_, packet_ + kHeader, opus_int32(kMaxPacket - kHeader));
  if (n <= 0) return 0;
  size_t total = kHeader + size_t(n);
  uint8_t flags = uint8_t(code_);
  if (!previous_.empty() && total + previous_.size() <= kMaxPacket) {
    std::memcpy(packet_ + total, previous_.data(), previous_.size());
    total += previous_.size();
    flags |= kHasPrevious;
  }
  packet_[0] = flags;
  packet_[1] = uint8_t(seq_);
  packet_[2] = uint8_t(seq_ >> 8);
  packet_[3] = uint8_t(n);
  packet_[4] = uint8_t(n >> 8);
  previous_.assign(packet_ + kHeader, packet_ + kHeader + n);
  ++seq_;
  return total;
}

OpusReceiver::OpusReceiver() {
  int err = 0;
  dec_ = opus_decoder_create(opus_audio::kRate, 2, &err);
  if (err != OPUS_OK) dec_ = nullptr;
}

OpusReceiver::~OpusReceiver() {
  if (dec_) opus_decoder_destroy(dec_);
}

void OpusReceiver::reset() {
  started_ = false;
  if (dec_) opus_decoder_ctl(dec_, OPUS_RESET_STATE);
}

bool OpusReceiver::decode(const uint8_t* d, size_t n, int frames, double tsUs) {
  const size_t offset = pcm_.size();
  pcm_.resize(offset + size_t(frames) * 2);
  const int got = opus_decode_float(dec_, d, opus_int32(n), pcm_.data() + offset, frames, 0);
  if (got != frames) {
    pcm_.resize(offset);
    return false;
  }
  out_.push_back(Out{offset, frames, tsUs, d == nullptr});
  return true;
}

bool OpusReceiver::decodePacket(const uint8_t* d, size_t n, double tsUs) {
  using namespace opus_audio;
  pcm_.clear();
  if (!dec_ || !d || n <= kHeader || n > kMaxPacket || !std::isfinite(tsUs)) return false;
  const uint8_t flags = d[0];
  const int frames = frameSamplesOf(flags & 3);
  if (!frames || (flags & 0x7c)) return false;
  const uint16_t seq = uint16_t(d[1] | d[2] << 8);
  const size_t len = size_t(d[3] | d[4] << 8);
  if (!len || len > n - kHeader) return false;
  const uint8_t* cur = d + kHeader;
  const uint8_t* prev = nullptr;
  size_t prevLen = 0;
  if (flags & kHasPrevious) {
    prev = cur + len;
    prevLen = n - kHeader - len;
    if (!prevLen) return false;
  } else if (n != kHeader + len) {
    return false;
  }
  const double step = frames * 1e6 / kRate;
  auto current = [&] {
    if (!decode(cur, len, frames, tsUs)) return false;
    ++decoded_;
    next_ = uint16_t(seq + 1);
    return true;
  };
  if (!started_) {
    started_ = true;
    return current();
  }
  const int diff = int16_t(uint16_t(seq - next_));
  if (diff < 0 && diff >= -64) { // late, or twice: already played (or made up)
    ++late_;
    return true;
  }
  if (diff < 0 || diff > 50) { // far off: the sender started again (or 125 ms+ lost) – a fresh decoder
    opus_decoder_ctl(dec_, OPUS_RESET_STATE);
    return current();
  }
  for (int k = diff; k >= 1; --k) {
    const double ts = tsUs - k * step;
    if (k == 1 && prev && decode(prev, prevLen, frames, ts)) {
      ++recovered_;
      continue;
    }
    if (!decode(nullptr, 0, frames, ts)) return false;
    ++concealed_;
  }
  return current();
}

}  // namespace ss
