// The viewers' sound, shared by the native apps: packets are decoded and written into a ring by their timestamps
// (each channel pair arrives separately) and played as little late as the network lets them: how late the packets
// come is measured, and the sound waits just that long. What is in the ring beyond it is played past, so no delay
// stays – not after a hold-up, not from the two computers' clocks. The browsers' worklet (public/direct-audio.js)
// does the same.
// It plays on any output: the samples exactly as they were sent where the output runs at the sound's own rate,
// another rate is converted (resample.h), and fewer speakers get a downmix.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "resample.h"
#include "sound_state.h"
#include "spatial.h"

namespace ss {

class OpusReceiver;

class AudioRing {
 public:
  /** In a packet's sub (pair | channels << 4): the pair's sound is lossless (FLAC, see lossless.h), with
   *  the frame before it again. */
  static const int kLossless = 8;
  AudioRing();
  ~AudioRing();
  /** One sound packet (FLAC, see kLossless – or Opus, see opus_audio.h): sub = pair | channels << 4 (as
   *  sent), ts in µs – any thread. */
  void push(int sub, const uint8_t* data, size_t n, double tsUs);
  /** Sound already decoded (interleaved, the pair's channels) – what push does next; tests. */
  void write(int sub, const float* pcm, int frames, double tsUs);
  /** Fills out (outs channels, n frames, interleaved float at the device's rate) – the device's thread. */
  void pull(float* out, int outs, int n, int deviceRate = 48000);
  std::string status();
  /** What came, what became of it and what was handed on, as counted here (no sound is kept). */
  sound::Flow flow();
  void setVolume(float v);
  /** How many channels the sound has (as sent; 0 before the first packet). */
  int sourceChannels() {
    std::lock_guard<std::mutex> l(mu_);
    return channels_;
  }
  /** Spatial sound for headphones (spatial.h): the channels as speakers around the listener, to the
   *  device's first two channels. */
  void setSpatial(bool on);
  bool spatial() const { return spatialOn_; }
  /** Where the head looks (head tracking; radians, right positive): the speakers stay put. */
  void setYaw(float radians) { yaw_ = radians; }
  void reset();

 private:
  /** How late packets came: the latest one and the earliest one (see clock_). */
  struct Late {
    long long latest = LLONG_MIN, earliest = LLONG_MAX;
    bool none() const { return latest == LLONG_MIN; }
    void add(long long late) { latest = std::max(latest, late), earliest = std::min(earliest, late); }
    void add(const Late& o) { latest = std::max(latest, o.latest), earliest = std::min(earliest, o.earliest); }
  };
  struct Wait { long long needed, spread; };
  void configure(int channels, int rate = 48000, bool opus = false);
  bool take(int sub, const uint8_t* data, size_t n, double tsUs);
  void render(float* out, int outs, int frames);
  void mix(float* out, int outs, int frames, bool ending);
  void place(int pair, int pc, const float* pcm, int frames, double tsUs);
  long long onGrid(double tsUs, int frames);
  void restart(long long at, int frames);
  void forget();
  void jump(long long by);
  void playedTo(long long at);
  Wait wait() const;
  Late seen() const;
  long long onTime() const;
  /** So many of the sound's samples (of one channel) are this long. */
  long long ms(double t) const { return (long long)(t * rate_ / 1000); }
  size_t wrap(long long a) const { return size_t(((a % rate_) + rate_) % rate_); }

  std::mutex mu_;
  bool opus_ = false; // the sound now: Opus
  std::unique_ptr<OpusReceiver> opusRx_;
  int channels_ = 0, rate_ = 48000;
  int deviceRate_ = 0;
  Resampler resampler_;         // to the device's rate, when that is another
  std::vector<float> rendered_; // (what goes into it)
  std::vector<uint8_t> present_;         // the channels that are here, sample by sample
  std::vector<std::vector<float>> ring_; // one second, a channel each
  long long read_, end_;                 // the next sample to play, and the end of what has come
  long long start_ = 0;                  // the first one there was
  long long kept_ = 0;                   // what was played is kept a little: from here on
  uint64_t missing_ = 0, skipped_ = 0;   // samples that never came, frames played past
  int behind_ = 0;                       // packets far too late in a row
  long long grid_ = LLONG_MIN;           // where the last packet begins, and how long it is (see onGrid)
  int gridFrames_ = 0;
  // The wait: clock_ counts what the device has taken; a packet's lateness is how far that is past its end –
  // since the device last asked (now_), and in every half second of the last fifteen
  static const int kWindows = 30;
  long long clock_ = 0;
  Late now_;
  std::array<Late, kWindows> late_;
  int window_ = 0, windows_ = 0; // the one now, and how many there were
  long long windowFor_ = 0;
  int packet_ = 120, period_ = 0; // frames a packet brings, frames the device takes at once
  // going on from another place: what would have come (tail_, silence after a gap) fades into what does
  std::vector<float> tail_;
  int fade_ = 0, faded_ = 0;
  bool dry_ = false; // the last period was cut short
  sound::Flow flow_;
  sound::Peak in_, out_; // (levels: as the sound came, and as the output got it)
  std::atomic<float> volume_{1.0f};
  std::atomic<bool> spatialOn_{false};
  std::atomic<float> yaw_{0.0f};
  spatial::Renderer spatial_;
  std::vector<float> spatialIn_, spatialOut_;
};

}  // namespace ss
