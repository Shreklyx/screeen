#include "audio_ring.h"

#include "flac_sender.h"
#include "opus_audio.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace ss {

namespace {
const int kStart = 5;    // ms: the wait to start with (more than what the first packet needs)
const int kMost = 100;   // ms: the longest wait
const int kSlack = 2;    // ms: so much more than needed is left alone
const int kUnsure = 50;  // ms: … while little is known (the first half second)
const int kAlone = 8;    // ms: a hold-up so much longer than all others counts as one on its own
const int kKept = 3;     // ms: what was played stays for so long
const int kFade = 2;     // ms: going on from another place is crossfaded
const int kWindow = 500; // ms: the packets' lateness is noted window by window
const int kHair = 16;    // samples: never quite to the last one
// A packet's time is on the sharer's own clock, in µs: since that computer was started (a Mac), or since 1970 – every
// Windows sharer up to 2.2.155, 1.8e15 by now. It only has to be one that can be counted with: this is the year 2286.
// (The limit was 1e15 for a while, and nobody heard anything of a Windows computer.)
const double kLastTs = 1e16;
bool validTs(double tsUs) { return std::isfinite(tsUs) && std::abs(tsUs) < kLastTs; }
const float K = 0.70710678f;
float soft(float x) { return x > 0.9f ? 0.9f + 0.1f * std::tanh((x - 0.9f) / 0.1f) : x < -0.9f ? -0.9f + 0.1f * std::tanh((x + 0.9f) / 0.1f) : x; }
}  // namespace

AudioRing::AudioRing() : read_(LLONG_MIN), end_(LLONG_MIN) { forget(); }

AudioRing::~AudioRing() = default;

void AudioRing::configure(int ch, int rate, bool opus) {
  rate_ = rate;
  opus_ = opus;
  if (!opus) opusRx_.reset();
  channels_ = ch;
  present_.assign(size_t(rate), 0);
  ring_.assign(size_t(ch), std::vector<float>(size_t(rate), 0.0f));
  read_ = end_ = grid_ = LLONG_MIN;
  behind_ = 0;
  fade_ = 0;
  forget();
}

/** Where a packet begins, from its time. The packets of a sound follow each other without a step, but their times are
 *  rounded (since 1970 to a quarter of a µs, 0.05 samples at 192 kHz): near a half that would put one of them a sample
 *  off, over the one before it or after a hole. So a packet that is as good as in line with the last one is in line. */
long long AudioRing::onGrid(double tsUs, int frames) {
  long long at = llround(tsUs * rate_ / 1e6);
  if (grid_ != LLONG_MIN && gridFrames_ == frames) {
    const long long near = frames / 8;
    const long long off = (((at - grid_ + near) % frames) + frames) % frames - near;
    if (off <= near) at -= off;
  }
  grid_ = at;
  gridFrames_ = frames;
  return at;
}

/** What was measured says nothing any more. */
void AudioRing::forget() {
  now_ = Late();
  late_.fill(Late());
  window_ = windows_ = 0;
  windowFor_ = 0;
}

/** How late a packet comes that nothing held up: the middle one of the windows' earliest. (Not the earliest of all:
 *  while the device itself stood still, everything seemed to come early.) */
long long AudioRing::onTime() const {
  std::array<long long, kWindows> all;
  size_t n = 0;
  for (const Late& l : late_)
    if (!l.none()) all[n++] = l.earliest;
  if (!n) return LLONG_MAX;
  std::nth_element(all.begin(), all.begin() + long(n / 2), all.begin() + long(n));
  return all[n / 2];
}

/** Over all windows. */
AudioRing::Late AudioRing::seen() const {
  Late all;
  for (const Late& l : late_) all.add(l);
  return all;
}

/** Nothing before the packet at `at` is played: the first one, one after a long silence, or the sharer's time
 *  changed (it started again). */
void AudioRing::restart(long long at, int frames) {
  // (after a silence the packets are as late as before it – not when it is another clock that tells their time)
  const long long late = clock_ - at - frames;
  Late known = seen();
  known.add(now_);
  bool same = !known.none() && late > known.earliest - ms(kMost) && late < known.latest + ms(kMost);
  long long from = same ? clock_ - wait().needed - ms(0.5) : 0;
  // (an output that stands still, or is not there, moves no clock: what was measured with it leads nowhere near)
  if (same && (from > at + frames || from < at - 2 * ms(kMost) - period_)) same = false;
  if (!same) {
    forget();
    from = at - std::max<long long>(ms(kStart), period_);
  }
  if (read_ != LLONG_MIN) playedTo(end_);
  std::fill(present_.begin(), present_.end(), 0);
  read_ = from;
  end_ = start_ = kept_ = at;
  behind_ = fade_ = 0;
  dry_ = false;
}

/** How far behind the device's clock the sound has to stay to have its packets in time: as far as the latest one
 *  was, a packet and a hair. A hold-up much longer than any other does not count: its gap has been, and a wait for
 *  the next would only keep the sound late – until there is a next. */
AudioRing::Wait AudioRing::wait() const {
  int top = 0;
  for (int i = 1; i < kWindows; ++i)
    if (late_[size_t(i)].latest > late_[size_t(top)].latest) top = i;
  long long late = late_[size_t(top)].latest, other = LLONG_MIN, calmest = LLONG_MAX;
  if (late == LLONG_MIN) return {packet_ + kHair + period_, 0};
  for (int i = 0; i < kWindows; ++i) {
    if (late_[size_t(i)].none()) continue; // (nothing came then)
    const int apart = std::abs(i - top);
    if (std::min(apart, kWindows - apart) > 1) other = std::max(other, late_[size_t(i)].latest); // (one can be in two windows)
    calmest = std::min(calmest, late_[size_t(i)].latest);
  }
  if (other != LLONG_MIN && late - other > ms(kAlone) + (other - calmest)) late = other;
  late = std::min(late, seen().earliest + ms(kMost));
  // (a packet can come right after the device asked: until that has been seen, a period more – and one packet more
  // where every period takes the same number of packets, so they always come at the same time in it)
  return {late + packet_ + (period_ % packet_ ? kHair : packet_) + (windows_ ? 0 : period_), std::max(0LL, late - calmest)};
}

/** Goes on `by` samples further (or back), crossfaded: no click. */
void AudioRing::jump(long long by) {
  fade_ = int(ms(kFade));
  faded_ = 0;
  tail_.assign(size_t(fade_) * size_t(channels_), 0.0f);
  for (int i = 0; i < fade_; ++i) {
    const size_t idx = wrap(read_ + i);
    for (int c = 0; c < channels_; ++c)
      if (present_[idx] >> c & 1) tail_[size_t(i) * size_t(channels_) + size_t(c)] = ring_[size_t(c)][idx];
  }
  if (by > 0) playedTo(read_ + by);
  read_ += by;
}

/** Up to here nothing is played any more: no sample twice, but for the little it can go back. What was not played
 *  yet is counted. */
void AudioRing::playedTo(long long at) {
  // (there is one second of it, however far apart the two are)
  for (long long a = std::max(read_, at - rate_); a < at; ++a) skipped_ += present_[wrap(a)] != 0;
  const long long gone = at - ms(kKept);
  for (kept_ = std::max(kept_, gone - rate_); kept_ < gone; ++kept_) present_[wrap(kept_)] = 0;
}

void AudioRing::push(int sub, const uint8_t* data, size_t n, double tsUs) {
  std::lock_guard<std::mutex> l(mu_);
  flow_.received++;
  flow_.receivedAt = sound::nowMs();
  if (!take(sub, data, n, tsUs)) flow_.refused++;
}

/** One packet's sound into the ring. False: there is none in it that could be played. */
bool AudioRing::take(int sub, const uint8_t* data, size_t n, double tsUs) {
  if (!data || !validTs(tsUs)) return false;
  if (opus_audio::isOpus(sub)) {
    if (!opus_ || channels_ != 2) configure(2, 48000, true);
    if (!opusRx_) opusRx_.reset(new OpusReceiver());
    return opusRx_->push(data, n, tsUs, [&](const OpusReceiver::Frame& f) { place(0, 2, f.pcm, f.frames, f.tsUs); });
  }
  const int channels = sub >> 4;
  const int pair = sub & 3;
  if (n > FlacSender::kMaxPayload || !(sub & kLossless) || channels < 1 || channels > 8 || pair * 2 >= channels) return false;
  int rate = 48000;
  if (sub & kExplicitRate) {
    if (n < 6) return false;
    uint32_t advertised = readAudioWord(data);
    if (advertised > 192000 || !supportedAudioRate(int(advertised))) return false;
    rate = int(advertised);
    n -= 4;
    data += 4;
  }
  if (n < 2) return false;
  const uint16_t header = uint16_t(data[0] | data[1] << 8);
  const size_t current = header & 0x3fff;
  if (!current || current > n - 2) return false;
  const int pc = std::min(2, channels - pair * 2);
  bool any = false;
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
    any = true;
  };
  if (n > 2 + current) play(data + 2 + current, n - 2 - current, header & 0x4000, true);
  play(data + 2, current, header & 0x8000, false);
  return any;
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
  if (!validTs(tsUs) || !pcm || frames <= 0 || frames > lossless::kMaxFrames) return;
  const double now = sound::nowMs();
  float top = 0;
  for (int i = 0; i < frames * pc; ++i) top = std::max(top, std::abs(pcm[i]));
  in_.add(top, now);
  if (pair == 0) flow_.decoded += uint64_t(frames);
  flow_.decodedAt = now;
  if (top >= sound::kAudible) flow_.audibleAt = now;
  packet_ = frames;
  const long long at = onGrid(tsUs, frames), end = at + frames;
  if (read_ == LLONG_MIN) {
    restart(at, frames);
  } else if (end <= read_) {
    // too late, already played – but many far behind in a row: the sharer's time went back (it
    // started again), so from these on (before, the sound stayed away until its time caught up)
    if (end > read_ - ms(kMost + 100) || ++behind_ < 20) return;
    restart(at, frames);
  } else if (at - read_ > rate_ - ms(43)) {
    restart(at, frames); // more than there is room for
    if (end <= read_) return;
  }
  behind_ = 0;
  const uint8_t bits = uint8_t((pc == 2 ? 3u : 1u) << (pair * 2));
  if ((present_[wrap(end - 1)] & bits) != bits) now_.add(clock_ - end); // (not what the packet before has brought already)
  for (int i = 0; i < frames; i++) {
    if (at + i < read_) continue;
    const size_t idx = wrap(at + i);
    for (int c = 0; c < pc; c++) std::memcpy(&ring_[size_t(pair * 2 + c)][idx], pcm + i * pc + c, sizeof(float));
    present_[idx] |= bits;
  }
  if (end > end_) end_ = end;
}

sound::Flow AudioRing::flow() {
  std::lock_guard<std::mutex> l(mu_);
  const double now = sound::nowMs();
  flow_.level = in_.value(now);
  flow_.out = out_.value(now);
  return flow_;
}

std::string AudioRing::status() {
  std::lock_guard<std::mutex> l(mu_);
  if (!channels_) return {};
  std::string s = std::to_string(rate_) + " Hz, " + std::to_string(channels_) + " csatorna";
  // from a packet's coming (one that is not late) to its being heard
  const long long usual = onTime();
  const std::string wait = " · várakozás " + std::to_string(usual == LLONG_MAX ? kStart : (clock_ - read_ - usual) * 1000 / rate_) + " ms";
  if (opus_) {
    // (lossy: said so, never passed off as the lossless sound)
    s = "Opus (veszteséges, alacsony késleltetés) · " + s + wait;
    if (opusRx_ && opusRx_->recovered()) s += " · másolatból pótolt: " + std::to_string(opusRx_->recovered());
    if (opusRx_ && opusRx_->concealed()) s += " · elfedett (elveszett): " + std::to_string(opusRx_->concealed());
    if (opusRx_ && opusRx_->late()) s += " · késve érkezett: " + std::to_string(opusRx_->late());
  } else {
    s = "veszteségmentes (FLAC) · " + s + wait;
  }
  if (deviceRate_ && deviceRate_ != rate_) s += " · a hangszóró: " + std::to_string(deviceRate_) + " Hz";
  if (missing_) s += " · hiányzó minta: " + std::to_string(missing_);
  if (skipped_) s += " · átugrott hangkeret: " + std::to_string(skipped_);
  return s;
}

void AudioRing::pull(float* out, int outs, int n, int deviceRate) {
  std::fill(out, out + size_t(n) * size_t(outs), 0.0f);
  std::lock_guard<std::mutex> l(mu_);
  const double now = sound::nowMs();
  flow_.askedAt = now;
  if (read_ == LLONG_MIN || !channels_ || deviceRate <= 0) return;
  // (what the output gets, at its own rate and with the volume on it)
  const auto handed = [&] {
    float top = 0;
    for (size_t i = 0; i < size_t(n) * size_t(outs); ++i) top = std::max(top, std::abs(out[i]));
    out_.add(top, now);
    if (top >= sound::kAudible) flow_.heardAt = now;
  };
  deviceRate_ = deviceRate;
  if (deviceRate == rate_) {
    render(out, outs, n);
    return handed();
  }
  // the output runs at another rate: as many of the sound's samples as its next period takes, converted
  if (!resampler_.is(outs, rate_, deviceRate)) resampler_.configure(outs, rate_, deviceRate);
  const int take = resampler_.missing(n);
  rendered_.assign(size_t(take) * size_t(outs), 0.0f);
  if (take) render(rendered_.data(), outs, take);
  resampler_.write(rendered_.data(), take);
  resampler_.read(out, n);
  handed();
}

/** The next n samples of the sound, at its own rate (out: silence as it comes in). */
void AudioRing::render(float* out, int outs, int n) {
  period_ = n;
  if (!now_.none()) {
    // so much earlier than any before: the device had stopped for a while (another output was chosen), or the
    // sharer's clock was set – what was measured until then is over
    const Late known = seen();
    if (!known.none() && now_.earliest < known.earliest - ms(20)) {
      const long long late = now_.earliest;
      forget();
      now_.add(late);
    }
    late_[size_t(window_)].add(now_);
    now_ = Late();
  }
  const bool counted = (windowFor_ += n) >= ms(kWindow);
  if (counted) { // the next window
    window_ = (window_ + 1) % kWindows;
    late_[size_t(window_)] = Late();
    windowFor_ = 0;
    ++windows_;
  }
  const long long behind = clock_ - read_;
  const Wait w = wait();
  if (behind > w.needed + ms(windows_ ? kSlack : kUnsure) + w.spread / 2 && clock_ + n - end_ <= w.needed) {
    jump(behind - w.needed - ms(0.5) - w.spread / 4); // more than it needs, and the packets are on time: past it
  } else if (behind < w.needed && end_ - read_ >= n && (counted || dry_)) {
    jump(-std::min(w.needed - behind + ms(1.5), ms(kKept))); // less (after a gap; or the clocks drift): a little back
  }
  // what there is – when that is less than asked for, it fades out, and what comes next fades in
  const int have = int(std::max(0LL, std::min<long long>(n, end_ - read_)));
  if (have) mix(out, outs, have, have < n);
  if (have) {
    flow_.played += uint64_t(have);
    flow_.playedAt = sound::nowMs();
  }
  if (have < n && !dry_) flow_.dry++;
  if ((dry_ = have < n)) {
    fade_ = int(ms(kFade));
    faded_ = 0;
    tail_.assign(size_t(fade_) * size_t(channels_), 0.0f);
  }
  read_ += have;
  playedTo(read_);
  clock_ += n;
}

/** n samples from read_ on, for `outs` speakers; `ending`: nothing follows them for now. */
void AudioRing::mix(float* out, int outs, int n, bool ending) {
  const float v = volume_;
  const int ch = channels_, last = int(std::min<long long>(n, ms(kFade)));
  // spatial: every channel to the renderer, its two ears to the device's first two channels (its head model is
  // made for 48 kHz: sound far from that plays as it is)
  const bool spatial = spatialOn_ && outs >= 2 && rate_ >= 44100 && rate_ <= 48000;
  if (spatial) {
    spatialIn_.resize(size_t(n) * size_t(ch));
    spatialOut_.resize(size_t(n) * 2);
    if (spatial_.channels() != ch) spatial_.configure(ch);
    spatial_.setYaw(yaw_);
  }
  for (int i = 0; i < n; i++) {
    const size_t idx = wrap(read_ + i);
    float s[8] = {};
    for (int c = 0; c < ch; c++) {
      if (present_[idx] >> c & 1) s[c] = ring_[size_t(c)][idx];
      else if (read_ + i >= start_) ++missing_;
    }
    if (faded_ < fade_) {
      const float w = (float(faded_) + 0.5f) / float(fade_);
      for (int c = 0; c < ch; c++) s[c] = tail_[size_t(faded_) * size_t(ch) + size_t(c)] * (1 - w) + s[c] * w;
      ++faded_;
    }
    if (ending && n - i <= last)
      for (int c = 0; c < ch; c++) s[c] *= (float(n - i) - 0.5f) / float(last);
    if (spatial) {
      std::memcpy(&spatialIn_[size_t(i) * size_t(ch)], s, size_t(ch) * sizeof(float));
      continue;
    }
    float* o = out + size_t(i) * size_t(outs);
    if (ch == 1) {
      for (int k = 0; k < std::min(outs, 2); k++) o[k] = s[0];
    } else if (ch == 2 && outs == 1) {
      o[0] = (s[0] + s[1]) / 2;
    } else if (ch <= 2 || outs >= ch) {
      for (int k = 0; k < std::min(outs, ch); k++) o[k] = s[k];
    } else if (outs >= 6) {
      // 7.1 → 5.1: sides folded into the surrounds
      o[0] = s[0];
      o[1] = s[1];
      o[2] = s[2];
      o[3] = s[3];
      o[4] = soft(K * (s[4] + s[6]));
      o[5] = soft(K * (s[5] + s[7]));
    } else {
      const float left = soft(s[0] + K * s[2] + K * s[4] + K * s[6]), right = soft(s[1] + K * s[2] + K * s[5] + K * s[7]);
      o[0] = outs > 1 ? left : (left + right) / 2;
      if (outs > 1) o[1] = right;
    }
    if (v != 1) // (at full volume every sample as it was sent)
      for (int k = 0; k < outs; k++) o[k] *= v;
  }
  if (spatial) {
    spatial_.process(spatialIn_.data(), n, spatialOut_.data());
    for (int i = 0; i < n; i++) {
      out[size_t(i) * size_t(outs)] = spatialOut_[size_t(i) * 2] * v;
      out[size_t(i) * size_t(outs) + 1] = spatialOut_[size_t(i) * 2 + 1] * v;
    }
  }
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
  resampler_.configure(1, rate_, rate_); // (made for the output again at its next pull, with nothing old in it)
  missing_ = skipped_ = 0;
}

}  // namespace ss
