#include "audio_ring.h"

#include "flac_sender.h"
#include "opus_audio.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace ss {

namespace {
const int kRate = 48000;
const int kRing = kRate; // one second
const int kMinTarget = 240, kMaxTarget = 4800; // to start with (5 ms; then see pull) … 100 ms
const int kFade = 96;                          // 2 ms: playing past what is too much is crossfaded
const int kWindow = kRate / 2;                 // the buffer's lowest level is looked at every half second
const float K = 0.70710678f;
size_t wrap(long long a) { return size_t(((a % kRing) + kRing) % kRing); }
float soft(float x) { return x > 0.9f ? 0.9f + 0.1f * std::tanh((x - 0.9f) / 0.1f) : x < -0.9f ? -0.9f + 0.1f * std::tanh((x + 0.9f) / 0.1f) : x; }
}  // namespace

AudioRing::AudioRing(bool strict) : strictWanted_(strict), strict_(strict), read_(LLONG_MIN), end_(LLONG_MIN) {}

AudioRing::~AudioRing() = default;

void AudioRing::configure(int ch, int rate, bool opus) {
  rate_ = rate;
  opus_ = opus;
  strict_ = strictWanted_ && !opus;
  if (!opus) opusRx_.reset();
  if (strict_) present_.assign(kRing, 0);
  channels_ = ch;
  ring_.assign(size_t(ch), std::vector<float>(kRing, 0.0f));
  read_ = end_ = LLONG_MIN;
  target_ = kMinTarget; // the least to start with: it grows only if the network makes it run dry
  calm_ = 0;
  since_ = -1;
  dryLen_ = dryEnd_ = 0;
  dryTarget_ = target_;
  behind_ = 0;
  low_ = LLONG_MAX;
  lowFor_ = 0;
}

void AudioRing::restart(long long at) {
  if (strict_) {
    if (end_ > read_) overflowFrames_ += uint64_t(end_ - std::max(read_, sourceStart_));
    std::fill(present_.begin(), present_.end(), 0);
    sourceStart_ = at;
  }
  for (std::vector<float>& r : ring_) std::fill(r.begin(), r.end(), 0.0f);
  read_ = at - target_;
  end_ = at;
  low_ = LLONG_MAX;
  lowFor_ = 0;
}

void AudioRing::push(int sub, const uint8_t* data, size_t n, double tsUs) {
  if (opus_audio::isOpus(sub)) {
    if (!data || !std::isfinite(tsUs) || std::abs(tsUs) > 1e15) return;
    std::lock_guard<std::mutex> l(mu_);
    if (!opus_ || channels_ != 2) configure(2, 48000, true);
    if (!opusRx_) opusRx_.reset(new OpusReceiver());
    opusRx_->push(data, n, tsUs, [&](const OpusReceiver::Frame& f) { place(0, 2, f.pcm, f.frames, f.tsUs); });
    return;
  }
  const int channels = sub >> 4;
  const int pair = sub & 3;
  if (!data || !std::isfinite(tsUs) || std::abs(tsUs) > 1e15 || n > FlacSender::kMaxPayload ||
      !(sub & kLossless) || channels < 1 || channels > 8 || pair * 2 >= channels) return;
  int rate = 48000;
  if (sub & kExplicitRate) {
    if (n < 6) return;
    uint32_t advertised = readAudioWord(data);
    if (advertised > 192000 || !supportedAudioRate(int(advertised))) return;
    rate = int(advertised);
    n -= 4;
    data += 4;
  }
  if (n < 2) return;
  const uint16_t header = uint16_t(data[0] | data[1] << 8);
  const size_t current = header & 0x3fff;
  if (!current || current > n - 2) return;
  const int pc = std::min(2, channels - pair * 2);
  std::lock_guard<std::mutex> l(mu_);
  auto play = [&](const uint8_t* d, size_t bytes, bool raw, bool previous) {
    float pcm[lossless::kMaxFrames * 2];
    int frames = 0;
    if (raw) {
      if (!bytes || bytes % (pc * 4) || bytes > size_t(lossless::kMaxFrames * pc * 4)) return;
      frames = int(bytes / (pc * 4));
      for (size_t i = 0; i < bytes / 4; ++i) {
        uint32_t word = readAudioWord(d + i * 4);
        std::memcpy(&pcm[i], &word, 4);
      }
    } else {
      int got = 0;
      if (rate != 48000 || !lossless::info(d, bytes, &got, &frames) || got != pc || frames > lossless::kMaxFrames) return;
      frames = lossless::decode(d, bytes, pcm, lossless::kMaxFrames, &got);
      if (frames <= 0) return;
    }
    if (channels != channels_ || rate != rate_ || opus_) configure(channels, rate);
    place(pair, pc, pcm, frames, tsUs - (previous ? frames * 1e6 / rate : 0));
  };
  if (n > 2 + current) play(data + 2 + current, n - 2 - current, header & 0x4000, true);
  play(data + 2, current, header & 0x8000, false);
}

void AudioRing::write(int sub, const float* pcm, int frames, double tsUs) {
  int ch = std::max(1, std::min(8, sub >> 4));
  int pair = sub & 15;
  if (pair * 2 >= ch || frames <= 0) return;
  std::lock_guard<std::mutex> l(mu_);
  if (ch != channels_ || opus_) configure(ch);
  place(pair, std::min(2, ch - pair * 2), pcm, frames, tsUs);
}

void AudioRing::place(int pair, int pc, const float* pcm, int frames, double tsUs) {
  if (!std::isfinite(tsUs) || std::abs(tsUs) > 1e15 || !pcm || frames <= 0 || frames > lossless::kMaxFrames) return;
  lastPacket_ = frames;
  long long at = llround(tsUs * rate_ / 1e6);
  if (read_ == LLONG_MIN) {
    sourceStart_ = at;
    read_ = at - (strict_ ? rate_ / 200 : target_);
  }
  if (at + frames <= read_) {
    // too late, already played – but many far behind in a row: the sharer's time went back (it
    // started again), so from these on (before, the sound stayed away until its time caught up)
    if (at + frames > read_ - kMaxTarget - kRate / 10 || ++behind_ < 20) return;
    restart(at);
    since_ = -1;
  }
  behind_ = 0;
  if (since_ >= 0) {
    // sound after it ran dry (while dry and a little after: a burst can come out of order) – how late?
    // One from inside the gap (the network held it back) is as late as it is into the gap: the wait
    // grows by that much (the one that waited longest counts). One from after the gap (nothing was sent
    // – the sharer had nothing to play – or it was lost) is not late: no reason to wait longer
    // (before, a pause made the wait 100 ms for minutes)
    long long late = std::min(since_, dryEnd_ + since_ - at);
    if (late > 96) target_ = int(std::max<long long>(target_, std::min<long long>(kMaxTarget, dryTarget_ + late)));
  }
  if (at - read_ > kRing - 2048) restart(at); // far ahead (clock jump): start over
  for (int c = 0; c < pc; c++) {
    std::vector<float>& r = ring_[size_t(pair * 2 + c)];
    for (int i = 0; i < frames; i++) {
      long long a = at + i;
      if (a >= read_) {
        size_t idx = wrap(a);
        std::memcpy(&r[idx], pcm + i * pc + c, sizeof(float));
        if (strict_) present_[idx] |= uint8_t(1u << (pair * 2 + c));
      }
    }
  }
  if (at + frames > end_) end_ = at + frames;
}

// Only timestamped source samples enter the ring. At an underrun the device
// receives silence; the source cursor stops at end_, so the next packet can
// still be delivered in order. Holes below end_ are counted per channel.
void AudioRing::pullExact(float* out, int outs, int n, int deviceRate) {
  deviceRate_ = deviceRate;
  deviceChannels_ = outs;
  if (rate_ != deviceRate || (outs < channels_ && !spatialOn_)) return;
  const bool spatial = spatialOn_ && rate_ == 48000 && outs >= 2;
  if (spatialOn_ && !spatial) return;
  const int count = int(std::min<long long>(n, std::max(0LL, end_ - read_)));
  if (spatial) {
    spatialIn_.resize(size_t(count * channels_));
    spatialOut_.resize(size_t(count * 2));
    if (spatial_.channels() != channels_) spatial_.configure(channels_);
    spatial_.setYaw(yaw_);
  }
  const float volume = volume_;
  for (int i = 0; i < count; ++i) {
    const size_t idx = wrap(read_ + i);
    for (int c = 0; c < channels_; ++c) {
      const bool valid = present_[idx] & (1u << c);
      if (!valid && read_ + i >= sourceStart_) ++unavailable_;
      const float sample = valid ? ring_[c][idx] : 0.0f;
      if (spatial) spatialIn_[i * channels_ + c] = sample;
      else out[i * outs + c] = volume == 1 ? sample : (volume == 0 ? 0.0f : sample * volume);
    }
    present_[idx] = 0;
  }
  if (spatial && count) {
    spatial_.process(spatialIn_.data(), count, spatialOut_.data());
    for (int i = 0; i < count; ++i)
      for (int c = 0; c < 2; ++c) out[i * outs + c] = volume == 0 ? 0 : spatialOut_[2 * i + c] * volume;
  }
  read_ += count;
}

std::string AudioRing::status() {
  std::lock_guard<std::mutex> l(mu_);
  if (!channels_) return {};
  std::string s = std::to_string(rate_) + " Hz, " + std::to_string(channels_) + " csatorna";
  if (opus_) {
    // (lossy: said so, never passed off as the lossless sound)
    s = "Opus (veszteséges, alacsony késleltetés) · " + s + " · várakozás " + std::to_string(target_ * 1000 / std::max(1, rate_)) + " ms";
    if (opusRx_ && opusRx_->recovered()) s += " · másolatból pótolt: " + std::to_string(opusRx_->recovered());
    if (opusRx_ && opusRx_->concealed()) s += " · elfedett (elveszett): " + std::to_string(opusRx_->concealed());
    if (opusRx_ && opusRx_->late()) s += " · késve érkezett: " + std::to_string(opusRx_->late());
  } else {
    s = "veszteségmentes (FLAC) · " + s;
  }
  if (!deviceRate_ || deviceRate_ != rate_ || (deviceChannels_ < channels_ && !spatialOn_) ||
      (spatialOn_ && (rate_ != 48000 || deviceChannels_ < 2))) s += " · nem támogatott hangkimenet";
  if (unavailable_) s += " · hiányzó minta: " + std::to_string(unavailable_);
  if (overflowFrames_) s += " · átugrott hangkeret: " + std::to_string(overflowFrames_);
  return s;
}

void AudioRing::pull(float* out, int outs, int n, int deviceRate) {
  std::fill(out, out + size_t(n) * size_t(outs), 0.0f);
  std::lock_guard<std::mutex> l(mu_);
  if (read_ == LLONG_MIN || !channels_) return;
  if (strict_) return pullExact(out, outs, n, deviceRate);
  deviceRate_ = deviceRate;
  deviceChannels_ = outs;
  if (opus_ && deviceRate != rate_) return; // (said in status: this path does not resample)
  // The least wait there can be: one period of the device and one packet (and a hair) – with less, the
  // device would ask for sound whose packet is not here yet, every time. No more than that is kept
  // unless the network makes it run dry: a 2.7 ms period (Mac, Windows' low-latency engine) and 2.5 ms
  // packets: ~5 ms; a 1.3 ms one: ~4 ms; a 10 ms period: ~13 ms (and no click at the start any more).
  int floor = int(std::min<long long>(kMaxTarget, n + std::max(48, lastPacket_) + 16));
  if (target_ < floor) target_ = floor;
  long long buffered = end_ - read_;
  if (buffered < n) {
    // ran dry: since when, and where the sound ended, is kept (the packets that come decide what it was)
    if (since_ < 0) {
      since_ = dryLen_ = 0;
      dryEnd_ = end_;
      dryTarget_ = target_;
    }
    since_ += n;
    dryLen_ += n;
    calm_ = 0;
    low_ = LLONG_MAX;
    lowFor_ = 0;
    if (buffered <= 0) read_ = end_ - target_;
    return;
  }
  if (since_ >= 0 && (since_ += n) > dryLen_ + 2400) since_ = -1; // (50 ms on, what comes is not from the gap)
  // more than the wait needs – a burst after the network held packets back, the clocks' drift, a
  // wait that shrank – is played past: at once when much, else what the buffer never went below in
  // the last half second (before, up to 50 ms more stayed for good: the sound behind the picture)
  long long skip = 0;
  low_ = std::min(low_, buffered);
  lowFor_ += n;
  if (buffered > target_ + 2400) skip = buffered - target_;
  else if (lowFor_ >= kWindow && low_ > target_ + 240) skip = low_ - target_;
  if (skip > 0 || lowFor_ >= kWindow) { // (a new window: what was before a skip says nothing now)
    low_ = LLONG_MAX;
    lowFor_ = 0;
  }
  skip = std::max(0LL, std::min(skip, buffered - n));
  calm_ += n;
  if (calm_ > kRate * 3 && target_ > floor) {
    target_ = std::max(floor, target_ - 48);
    calm_ = 0;
  }
  float v = volume_;
  int ch = channels_;
  // spatial: every channel to the renderer, its two ears to the device's first two channels
  bool spatial = spatialOn_ && outs >= 2;
  if (spatial) {
    spatialIn_.resize(size_t(n) * size_t(ch));
    spatialOut_.resize(size_t(n) * 2);
    if (spatial_.channels() != ch) spatial_.configure(ch);
    spatial_.setYaw(yaw_);
  }
  for (int i = 0; i < n; i++) {
    size_t idx = wrap(read_ + skip + i), from = wrap(read_ + i);
    // (from where it was to where it goes, without a click)
    float w = skip && i < kFade ? (float(i) + 0.5f) / kFade : 1.0f;
    auto s = [&](int c) {
      if (c >= ch) return 0.0f;
      const std::vector<float>& r = ring_[size_t(c)];
      return w < 1 ? r[from] * (1 - w) + r[idx] * w : r[idx];
    };
    float* o = out + size_t(i) * size_t(outs);
    if (spatial) {
      for (int c = 0; c < ch; c++) spatialIn_[size_t(i) * size_t(ch) + size_t(c)] = s(c);
      continue;
    }
    if (ch == 1) {
      for (int k = 0; k < std::min(outs, 2); k++) o[k] = s(0);
    } else if (ch <= 2 || outs >= ch) {
      for (int k = 0; k < std::min(outs, ch); k++) o[k] = s(k);
    } else if (outs >= 6) {
      // 7.1 → 5.1: sides folded into the surrounds
      o[0] = s(0);
      o[1] = s(1);
      o[2] = s(2);
      o[3] = s(3);
      o[4] = soft(K * (s(4) + s(6)));
      o[5] = soft(K * (s(5) + s(7)));
    } else {
      o[0] = soft(s(0) + K * s(2) + K * s(4) + K * s(6));
      if (outs > 1) o[1] = soft(s(1) + K * s(2) + K * s(5) + K * s(7));
    }
    for (int k = 0; k < outs; k++) o[k] *= v;
  }
  if (spatial) {
    spatial_.process(spatialIn_.data(), n, spatialOut_.data());
    for (int i = 0; i < n; i++) {
      out[size_t(i) * size_t(outs)] = spatialOut_[size_t(i) * 2] * v;
      out[size_t(i) * size_t(outs) + 1] = spatialOut_[size_t(i) * 2 + 1] * v;
    }
  }
  // never play a sample twice (nor one played past)
  for (long long a = read_; a < read_ + skip + n; a++) {
    size_t idx = wrap(a);
    for (int c = 0; c < ch; c++) ring_[size_t(c)][idx] = 0;
  }
  read_ += skip + n;
}

void AudioRing::setSpatial(bool on) {
  std::lock_guard<std::mutex> l(mu_);
  if (on != spatialOn_) {
    spatial_.reset();
    spatialOn_ = on;
  }
}

void AudioRing::setVolume(float v) { volume_ = std::max(0.0f, std::min(1.0f, v)); }

void AudioRing::reset() {
  std::lock_guard<std::mutex> l(mu_);
  configure(std::max(1, channels_), rate_);
  unavailable_ = overflowFrames_ = 0;
}

}  // namespace ss
