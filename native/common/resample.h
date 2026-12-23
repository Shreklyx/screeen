// Sound from one sample rate to another, as little late as it can be: a windowed (Kaiser) sinc, 16 samples a side
// at the lower of the two rates (0.33 ms at 48 kHz). What goes in and what comes out are any number of frames; the
// place between two samples is counted in whole numbers, so the two rates never drift apart.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <vector>

namespace ss {

class Resampler {
 public:
  /** Interleaved sound of `channels`, from `from` Hz to `to` Hz; starts afresh. */
  void configure(int channels, int from, int to) {
    channels_ = channels;
    from_ = from;
    to_ = to;
    const int g = std::gcd(from, to);
    num_ = from / g; // a frame out is num_/den_ frames in
    den_ = to / g;
    const double scale = std::min(1.0, double(to) / from); // (slower out: what it cannot hold is filtered off)
    half_ = int(std::ceil(kHalf / scale));
    phases_ = int(std::min<long long>(den_, kPhases));
    table_.resize(size_t(phases_) * size_t(2 * half_));
    for (int p = 0; p < phases_; ++p) {
      float* row = &table_[size_t(p) * size_t(2 * half_)];
      double sum = 0;
      for (int i = 0; i < 2 * half_; ++i) sum += row[i] = float(kernel((i - half_ + 1 - double(p) / phases_) * scale));
      for (int i = 0; i < 2 * half_; ++i) row[i] = float(row[i] / sum);
    }
    reset();
  }
  bool is(int channels, int from, int to) const { return channels_ == channels && from_ == from && to_ == to; }

  void reset() {
    in_.assign(size_t(half_ - 1) * size_t(channels_), 0.0f); // (silence before the first sample)
    base_ = place_ = taken_ = 0;
  }

  /** How many more frames in it takes for `n` frames out. */
  int missing(int n) const { return n < 1 ? 0 : int(std::max(0LL, base_ + (place_ + (n - 1LL) * num_) / den_ + 2 * half_ - have())); }

  /** How many frames out there are now. */
  int available() const {
    const long long room = have() - 2 * half_ + 1 - base_; // whole frames the window can still go on
    return room <= 0 ? 0 : int((room * den_ - place_ + num_ - 1) / num_);
  }

  void write(const float* pcm, int frames) { in_.insert(in_.end(), pcm, pcm + size_t(frames) * size_t(channels_)); }

  /** The next `n` frames (n <= available()). */
  void read(float* out, int n) {
    const int taps = 2 * half_;
    for (int k = 0; k < n; ++k) {
      const float* row = &table_[size_t(place_ * phases_ / den_) * size_t(taps)];
      const float* in = &in_[size_t(base_) * size_t(channels_)];
      for (int c = 0; c < channels_; ++c) {
        float sum = 0;
        for (int i = 0; i < taps; ++i) sum += row[i] * in[size_t(i) * size_t(channels_) + size_t(c)];
        *out++ = sum;
      }
      place_ += num_;
      base_ += place_ / den_;
      place_ %= den_;
    }
    // what no frame needs any more goes
    if (base_ > 0) {
      in_.erase(in_.begin(), in_.begin() + base_ * channels_);
      taken_ += base_;
      base_ = 0;
    }
  }

  /** Where the next frame out is, in frames in since the start. */
  double position() const { return double(taken_ + base_) + double(place_) / den_; }

 private:
  static constexpr int kHalf = 16, kPhases = 1024;
  static double bessel(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 40; ++k) sum += term *= x * x / (4.0 * k * k);
    return sum;
  }
  static double kernel(double x) {
    if (std::abs(x) >= kHalf) return 0;
    const double px = 3.14159265358979323846 * x, w = x / kHalf;
    return (std::abs(x) < 1e-9 ? 1 : std::sin(px) / px) * bessel(8 * std::sqrt(1 - w * w));
  }
  long long have() const { return (long long)(in_.size() / size_t(channels_)); }

  int channels_ = 0, from_ = 0, to_ = 0, half_ = 1, phases_ = 1;
  long long num_ = 1, den_ = 1;
  std::vector<float> table_; // a row of weights for every place between two samples
  std::vector<float> in_;    // what waits, from the first frame the window still needs
  long long base_ = 0, place_ = 0, taken_ = 0; // the window's start in in_, and its place there (in 1/den_)
};

}  // namespace ss
