// The viewers' sound buffer in the apps (common/audio_ring.cpp): what it plays and when – the same
// cases as the browsers' worklet's tests (test/direct-audio.test.js), with a 10 ms device period – and the
// rate conversion under it (common/resample.h).
#include "audio_ring.h"
#include "flac_sender.h"
#include "resample.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using ss::AudioRing;

namespace {

int failures = 0;
#define CHECK(c, ...)                                  \
  do {                                                 \
    if (!(c)) {                                        \
      std::printf("FAIL line %d: ", __LINE__);         \
      std::printf(__VA_ARGS__);                        \
      std::printf("\n");                               \
      failures++;                                      \
    }                                                  \
  } while (0)

const int kStereo = 0 | (2 << 4); // pair 0 of a stereo stream (as sent)
const double kPi = 3.14159265358979323846;

/** n 5 ms packets of one value from ms on. */
void feed(AudioRing& r, double ms, float value, int n = 1) {
  std::vector<float> pcm(240 * 2, value);
  for (int k = 0; k < n; k++) r.write(kStereo, pcm.data(), 240, (ms + k * 5) * 1000);
}

/** The device: asks for 10 ms at a time; play returns the left channel of what came out. */
struct Device {
  double owed = 0;
  std::vector<float> play(AudioRing& r, double ms) {
    const int period = 480;
    std::vector<float> got, out(size_t(period) * 2);
    for (owed += ms * 48; owed >= period; owed -= period) {
      r.pull(out.data(), 2, period);
      for (int i = 0; i < period; i++) got.push_back(out[size_t(i) * 2]);
    }
    return got;
  }
};

long long firstOf(const std::vector<float>& v, float x) {
  for (size_t i = 0; i < v.size(); i++)
    if (v[i] == x) return (long long)i;
  return -1;
}

/** How long (ms) a packet fed now takes to be heard: packets in real time first. */
double delayAfter(AudioRing& r, Device& d, double& ms) {
  feed(r, ms, 0.75f);
  std::vector<float> got;
  for (int i = 0; i < 40; i++) {
    std::vector<float> part = d.play(r, 5);
    got.insert(got.end(), part.begin(), part.end());
    ms += 5;
    feed(r, ms, 0.25f);
  }
  long long at = firstOf(got, 0.75f);
  return at < 0 ? 1e9 : at / 48.0;
}

void pauseKeepsTheWait() {
  // the sharer had nothing to play (Windows sends nothing then): the sound after it is not later
  AudioRing r;
  Device d;
  feed(r, 0, 0.5f, 4);
  d.play(r, 20);
  d.play(r, 2000);
  double ms = 2020;
  double delay = delayAfter(r, d, ms);
  CHECK(delay < 25, "after a pause the sound came %.0f ms late (the wait grew)", delay);
}

void timeGoingBack() {
  // the sharer again (its clock 10 s earlier): the sound is back at once, not when its time catches up
  AudioRing r;
  Device d;
  double ms = 10000;
  for (int i = 0; i < 40; i++, ms += 5) {
    feed(r, ms, 0.5f);
    d.play(r, 5);
  }
  std::vector<float> got;
  for (int i = 0; i < 60; i++) {
    feed(r, i * 5.0, 0.75f);
    std::vector<float> part = d.play(r, 5);
    got.insert(got.end(), part.begin(), part.end());
  }
  long long at = firstOf(got, 0.75f);
  CHECK(at >= 0 && at < 48 * 150, "after the sharer's time went back the sound came %s", at < 0 ? "never" : (std::to_string(at / 48) + " ms later").c_str());
}

void noDelayStays() {
  // 40 ms more than the wait arrive at once (a burst after the network held them back), then packets
  // in real time: that delay is played past, the sound is not left behind the picture
  AudioRing r;
  Device d;
  feed(r, 0, 0.5f, 8);
  double ms = 40;
  for (int i = 0; i < 300; i++, ms += 5) {
    feed(r, ms, 0.5f);
    d.play(r, 5);
  }
  double delay = delayAfter(r, d, ms);
  CHECK(delay < 25, "a sound 1.5 s after the burst came %.0f ms late", delay);
}

void latePacketsDropped() {
  AudioRing r;
  Device d;
  double ms = 0;
  for (int i = 0; i < 40; i++, ms += 5) {
    feed(r, ms, 0.5f);
    d.play(r, 5);
  }
  feed(r, ms - 150, 0.75f); // long gone
  std::vector<float> got = d.play(r, 30);
  CHECK(firstOf(got, 0.75f) < 0, "a packet from 150 ms ago was played");
}

void skipsCrossfaded() {
  // a slow sine 60 ms ahead of what is needed, then in real time: no sample jumps where it is played past
  AudioRing r;
  Device d;
  auto write = [&](double ms) {
    std::vector<float> pcm(240 * 2);
    for (int i = 0; i < 240; i++) pcm[size_t(i) * 2] = pcm[size_t(i) * 2 + 1] = float(std::sin((ms * 48 + i) / 48000.0 * 2 * kPi * 50));
    r.write(kStereo, pcm.data(), 240, ms * 1000);
  };
  for (double ms = 0; ms < 70; ms += 5) write(ms);
  std::vector<float> got;
  for (double ms = 70; ms < 1070; ms += 5) {
    write(ms);
    std::vector<float> part = d.play(r, 5);
    got.insert(got.end(), part.begin(), part.end());
  }
  float worst = 0;
  for (size_t i = 1; i < got.size(); i++)
    if (got[i - 1] != 0 && got[i] != 0) worst = std::max(worst, std::fabs(got[i] - got[i - 1]));
  CHECK(worst < 0.05f, "a jump of %.3f in the sound", worst);
}

void losslessWithLostPackets() {
  // the sharer's lossless sound (FLAC with the frame before again): every fifth packet lost, yet what is
  // played is the sound, sample for sample (24-bit), without a gap
  AudioRing r;
  Device d;
  ss::FlacSender sender(2);
  std::vector<float> sent;
  int packets = 0;
  auto write = [&](double ms) {
    std::vector<float> pcm(120 * 2);
    for (int i = 0; i < 120; i++) {
      double t = (ms * 48 + i) / 48000.0;
      pcm[size_t(i) * 2] = float(std::round(0.5 * std::sin(t * 2 * kPi * 440) * 8388608) / 8388608);
      pcm[size_t(i) * 2 + 1] = float(std::round(0.3 * std::sin(t * 2 * kPi * 660) * 8388608) / 8388608);
    }
    for (int i = 0; i < 120; i++) sent.push_back(pcm[size_t(i) * 2]);
    for(auto& x:pcm)if(x==0)x=0.0f; // canonical integer PCM zero
    sender.send(pcm.data(), 120, [&](int pair, const uint8_t* data, size_t n) {
      if (packets++ % 5 == 4) return; // (lost)
      r.push(pair | 2 << 4, data, n, ms * 1000);
    });
  };
  std::vector<float> got;
  for (double ms = 0; ms < 2000; ms += 2.5) {
    write(ms);
    if (ms >= 10) {
      std::vector<float> part = d.play(r, 2.5);
      got.insert(got.end(), part.begin(), part.end());
    }
  }
  // from 300 ms on: no silence where a packet was lost – its sound came with the next one (a lost packet
  // would leave 120 samples of silence). Once at most: a packet lost just before the device asks for its
  // 10 ms is the first time the buffer is a frame short – it grows then (and stays so).
  size_t runs = 0, run = 0, sound = 0;
  for (size_t i = 48 * 300; i < got.size(); i++) {
    if (got[i] != 0) {
      sound++;
      run = 0;
    } else if (++run == 16) {
      runs++;
    }
  }
  std::printf("     lossless, every fifth packet lost: %zu samples of sound, %zu gaps\n", sound, runs);
  CHECK(sound > 70000 && runs <= 1, "lossless with every fifth packet lost: %zu gaps of silence", runs);
}

void float32LosslessPackets() {
  AudioRing ring; ss::FlacSender sender(2);
  const int samples=60; std::vector<float> pcm(samples*2);
  const float value=0.123456791f;
  for(int n=0;n<40;++n){
    std::fill(pcm.begin(),pcm.end(),value);
    sender.send(pcm.data(),samples,[&](int pair,const uint8_t* data,size_t bytes){
      uint16_t head=uint16_t(data[0]|data[1]<<8);
      CHECK((head&0x8000)&&((head&0x3fff)==480),"raw float32 payload exact");
      CHECK(bytes<=1100,"packet fits MTU");
      if(n>0)CHECK(head&0x4000,"raw previous packet present");
      if(n%5!=4)ring.push(pair|2<<4,data,bytes,n*1250.0);
    });
  }
  std::vector<float> out(480*2);ring.pull(out.data(),2,480);
  size_t exact=0;for(float x:out)if(x==value)++exact;
  CHECK(exact>300,"float32 recovered with exact values (%zu)",exact);
}

void spatialEars() {
  // spatial on: sound only in the left channel is heard by both ears – the left one louder (the right
  // one hears it around the head)
  AudioRing r;
  r.setSpatial(true);
  std::vector<float> got;
  for (double ms = 0; ms < 200; ms += 5) {
    std::vector<float> pcm(240 * 2, 0.0f);
    for (int i = 0; i < 240; i++) pcm[size_t(i) * 2] = float(0.4 * std::sin((ms * 48 + i) * 2 * kPi * 3000 / 48000));
    r.write(kStereo, pcm.data(), 240, ms * 1000);
  }
  std::vector<float> out(480 * 2);
  double left = 0, right = 0;
  for (int k = 0; k < 10; k++) {
    r.pull(out.data(), 2, 480);
    for (int i = 0; i < 480; i++) {
      left += out[size_t(i) * 2] * out[size_t(i) * 2];
      right += out[size_t(i) * 2 + 1] * out[size_t(i) * 2 + 1];
    }
  }
  CHECK(left > 0 && right > 0 && left > right * 2, "spatial: left %.3f, right %.3f", left, right);
}

// Switch while the stream is running, then compare the bypass output with the original samples.
void liveSpatialSwitch() {
  AudioRing ring;
  constexpr int frames = 480;
  std::vector<float> pcm(2 * frames), out(2 * frames);
  for (int i = 0; i < frames; ++i) pcm[2 * i] = 0.25f;
  auto next = [&, block = 0]() mutable {
    ring.write(kStereo, pcm.data(), frames, block++ * 10000.0);
    ring.pull(out.data(), 2, frames);
  };
  CHECK(!ring.spatial(), "new viewer starts with spatial processing off");
  ring.write(kStereo, pcm.data(), frames, -10000.0); // (what the wait needs)
  for (int k = 0; k < 4; ++k) next();
  CHECK(out == pcm, "initial stereo samples must be exact");
  ring.setSpatial(true);
  next();
  bool rightEar = false;
  for (int i = 0; i < frames; ++i) rightEar |= std::abs(out[2 * i + 1]) > 0.001f;
  CHECK(rightEar, "switching on must feed the headphone renderer");
  ring.setSpatial(false);
  next();
  CHECK(out == pcm, "switching off must restore exact stereo immediately");
}

/** Where the sharers' clocks start: a Mac tells the time since it was started, a Windows computer with an app up to
 *  2.2.155 the one since 1970 – its sound was thrown away for four weeks, all of it (one limit was too small). */
const double kClocks[] = {0, 900e9, 1798663200696794.0, 4102444800e6};

void exactAtItsOwnRate() {
  // an output at the sound's own rate plays every sample as it was sent, bit for bit – a lost packet's too
  const uint32_t values[] = {0x3e800000u, 0x7fc04321u, 1, 0x3f123456u, 0xbf800000u, 0x80000001u};
  for (double from : kClocks) for (int rate : {44100, 48000, 96000, 192000}) {
    for (int ch : {1, 2, 6, 8}) {
      AudioRing ring;
      ss::FlacSender sender(ch, rate);
      const int blocks = rate / 800, frames = 60, period = 64;
      std::vector<float> original(size_t(blocks * frames * ch)), got, out(size_t(period * ch));
      for (size_t i = 0; i < original.size(); ++i) std::memcpy(&original[i], &values[i % 6], 4);
      int played = 0;
      for (int k = 0; k < blocks; ++k) {
        sender.send(original.data() + k * frames * ch, frames, [&](int pair, const uint8_t* d, size_t n) {
          CHECK(n <= ss::FlacSender::kMaxPayload, "bounded packet");
          if (k != 14) ring.push(pair | (ch << 4), d, n, from + k * frames * 1e6 / rate);
        });
        for (; played + period <= (k - 4) * frames; played += period) {
          ring.pull(out.data(), ch, period, rate);
          got.insert(got.end(), out.begin(), out.end());
        }
      }
      size_t lead = 0;
      const float silence[8] = {};
      while (lead < got.size() && !std::memcmp(&got[lead], silence, size_t(ch) * 4)) lead += size_t(ch);
      CHECK(got.size() - lead > original.size() / 2 && !std::memcmp(&got[lead], original.data(), (got.size() - lead) * 4),
            "%d Hz, %d channels, a clock at %.0f: %zu of %zu samples, not each as it was sent", rate, ch, from, got.size() - lead, original.size());
    }
  }
}

/** How much of `got` (one channel at `rate`) is the sine of f Hz it should be, in dB over all else. */
double purity(const std::vector<float>& got, double f, double rate) {
  double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0, xx = 0;
  for (size_t i = 0; i < got.size(); ++i) {
    const double s = std::sin(2 * kPi * f * double(i) / rate), c = std::cos(2 * kPi * f * double(i) / rate), x = got[i];
    ss += s * s, sc += s * c, cc += c * c, xs += x * s, xc += x * c, xx += x * x;
  }
  const double det = ss * cc - sc * sc, a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
  double rest = 0;
  for (size_t i = 0; i < got.size(); ++i) {
    const double e = got[i] - a * std::sin(2 * kPi * f * double(i) / rate) - b * std::cos(2 * kPi * f * double(i) / rate);
    rest += e * e;
  }
  return 10 * std::log10((xx - rest) / std::max(rest, 1e-30));
}

void everyOutputPlays() {
  // Speakers set to another rate than the sharer's (96 kHz on a Mac, 44.1 on a PC) – before, silence. A second of a
  // 1 kHz sine comes in real time; every output plays it, clean, without a gap, no later than one at the same rate.
  for (int from : {48000, 44100, 96000}) {
    double own = 0;
    for (int to : {from, 48000, 44100, 88200, 96000, 192000, 16000}) {
      AudioRing ring;
      ss::FlacSender sender(2, from);
      const int period = to / 375, frames = 60; // 2.7 ms periods, 1.25 ms packets (at 48 kHz)
      std::vector<float> got, out(size_t(period) * 2), pcm(size_t(frames) * 2);
      long long sent = 0, played = 0;
      while (played < to * 5 / 4) {
        for (; double(sent) / from <= double(played) / to; sent += frames) {
          for (int i = 0; i < frames; ++i)
            pcm[size_t(i) * 2] = pcm[size_t(i) * 2 + 1] = float(0.5 * std::sin(2 * kPi * 1000 * double(sent + i) / from));
          sender.send(pcm.data(), frames, [&](int pair, const uint8_t* d, size_t n) { ring.push(pair | 2 << 4, d, n, double(sent) * 1e6 / from); });
        }
        ring.pull(out.data(), 2, period, to);
        for (int i = 0; i < period; ++i) got.push_back(out[size_t(i) * 2 + 1]);
        played += period;
      }
      size_t lead = 0;
      while (lead < got.size() && std::abs(got[lead]) < 0.01f) ++lead;
      const double late = double(lead) * 1000 / to;
      if (to == from && own == 0) own = late;
      const std::vector<float> tone(got.begin() + to * 3 / 5, got.end()); // (after half a second it knows the least wait)
      const double db = purity(tone, 1000, to);
      std::printf("     %d Hz on an output at %d Hz: %.1f dB, heard after %.1f ms\n", from, to, db, late);
      CHECK(db > 80, "%d Hz on %d Hz: only %.1f dB clean", from, to, db);
      CHECK(late < own + 2, "%d Hz on %d Hz: %.1f ms late, %.1f at the same rate", from, to, late, own);
    }
  }
}

void fewerSpeakers() {
  // 7.1 on two speakers, stereo on one: nothing is left out
  for (int rate : {48000, 96000}) {
    AudioRing eight, two;
    std::vector<float> pcm(480 * 2), out(960 * 2), one(960);
    for (int k = 0; k < 10; ++k) {
      for (int pair = 0; pair < 4; ++pair) {
        std::fill(pcm.begin(), pcm.end(), pair == 1 ? 0.0f : 0.1f); // (the centre silent)
        eight.write(pair | 8 << 4, pcm.data(), 480, k * 10000.0);
      }
      for (int i = 0; i < 480; ++i) pcm[size_t(i) * 2] = 0.2f, pcm[size_t(i) * 2 + 1] = 0.4f;
      two.write(kStereo, pcm.data(), 480, k * 10000.0);
      if (k < 3) continue;
      eight.pull(out.data(), 2, rate / 100, rate);
      two.pull(one.data(), 1, rate / 100, rate);
    }
    CHECK(std::abs(out[400] - (0.1f + 0.2f * 0.70710678f)) < 1e-3f, "7.1 on two speakers at %d Hz: %.3f", rate, out[400]);
    CHECK(std::abs(one[200] - 0.3f) < 1e-3f, "stereo on one speaker at %d Hz: %.3f", rate, one[200]);
  }
}

struct Heard {
  double late = 0;  // how old the sound was at the end (ms)
  double oldest = 0; // … and at most, from `from` on
  int gaps = 0;     // how often it was broken from `from` on
  int shown = -1;   // the wait it says it has, at the end (ms)
};

/** 1.25 ms packets over a network (`late`: how long the one made at t takes, ms), a device that takes 128 samples at
 *  a time by a clock `ppm` faster than the sharer's, and does not while `stopped` – one that `catchesUp` takes at once
 *  then what it did not. Every sample says when it was made. */
Heard listen(double seconds, double from, const std::function<double(double)>& late, double ppm = 0, const std::function<bool(double)>& stopped = nullptr,
             bool catchesUp = false) {
  AudioRing r;
  Heard h;
  const int frames = 60, period = 128;
  std::vector<float> pcm(size_t(frames) * 2), out(size_t(period) * 2);
  double arrives = 0, before = 0;
  long long sent = 0, clock = 0, silent = 0;
  int owed = 0;
  auto due = [&] { return std::max(arrives, (double(sent + frames) / 48 + late(double(sent + frames) / 48000)) / 1000); };
  for (double t = 0; t < seconds; clock += period, t = double(clock) / (48000 * (1 + ppm * 1e-6))) {
    for (; due() <= t; sent += frames) {
      arrives = due(); // (in order)
      for (int i = 0; i < frames; ++i) pcm[size_t(i) * 2] = pcm[size_t(i) * 2 + 1] = float((sent + i) % (1 << 20) + 1) / (1 << 21);
      r.write(kStereo, pcm.data(), frames, double(sent) * 1e6 / 48000);
    }
    if (stopped && stopped(t)) { owed += catchesUp; continue; }
    for (; owed; --owed) r.pull(out.data(), 2, period);
    r.pull(out.data(), 2, period);
    for (int i = 0; i < period; ++i) {
      const double x = double(out[size_t(i) * 2]) * (1 << 21);
      const bool sure = x == before + 1 && x == std::floor(x); // (not in a crossfade)
      before = x;
      if (x == 0) { ++silent; continue; }
      if (silent > 8 && t >= from) ++h.gaps;
      silent = 0;
      if (!sure) continue;
      const double now = (t + i / 48000.0) * 48000;
      h.late = (now - (x - 1) - std::floor((now - (x - 1)) / (1 << 20)) * (1 << 20)) / 48;
      if (t >= from) h.oldest = std::max(h.oldest, h.late);
    }
  }
  const std::string says = r.status(), word = "várakozás ";
  if (const size_t at = says.find(word); at != std::string::npos) h.shown = std::atoi(says.c_str() + at + word.size());
  return h;
}

void delayGoesAgain() {
  // the lossless sound kept every delay it once got, for good (2.2.143) – now it is as late as the network makes it
  const auto calm = [](double) { return 1.0; };
  const Heard cable = listen(3, 1, calm);
  std::printf("     on a cable: %.1f ms\n", cable.late);
  CHECK(cable.late < 7 && cable.gaps == 0, "on a cable %.1f ms late, %d gaps", cable.late, cable.gaps);
  CHECK(cable.shown >= 1 && cable.shown < 7, "on a cable it says %d ms", cable.shown);
  // the network holds everything back for 150 ms, once: one gap, then as before – at once
  const Heard once = listen(3, 1.9, [](double t) { return t >= 2 && t < 2.15 ? 1 + (2.15 - t) * 1000 : 1; });
  CHECK(once.gaps == 1 && once.oldest < 12, "after a hold-up of 150 ms: %.1f ms late, %d gaps", once.oldest, once.gaps);
  // … and 30 ms every second: from the third on it waits for them, and nothing is broken any more
  const Heard often = listen(12, 4, [](double t) { const double m = std::fmod(t, 1); return m < 0.03 ? 1 + (0.03 - m) * 1000 : 1; });
  CHECK(often.gaps == 0 && often.oldest < 40, "with 30 ms every second: %.1f ms late, %d gaps", often.oldest, often.gaps);
  // … from now on every packet 50 ms later
  const Heard longer = listen(6, 2.5, [](double t) { return t >= 2 ? 51 : 1; });
  CHECK(longer.gaps == 0 && longer.oldest < 60, "with a way 50 ms longer: %.1f ms late, %d gaps", longer.oldest, longer.gaps);
  // … nothing at all for 1.5 s, then everything
  const Heard stuck = listen(9, 6, [](double t) { return t >= 2 && t < 3.5 ? 1 + (3.5 - t) * 1000 : 1; });
  CHECK(stuck.gaps == 0 && stuck.oldest < 12, "after 1.5 s without network: %.1f ms late, %d gaps", stuck.oldest, stuck.gaps);
  // the two computers' clocks are never the same: over two minutes neither a gap nor a growing delay
  for (double ppm : {-200.0, 200.0}) {
    const Heard h = listen(120, 1, calm, ppm);
    CHECK(h.oldest < 12 && h.gaps == 0, "a clock %.0f ppm off: %.1f ms late at most, %d gaps", ppm, h.oldest, h.gaps);
  }
  // the speaker stops for 0.3 s (another output is chosen): what came meanwhile is played past
  const Heard output = listen(4, 2.35, calm, 0, [](double t) { return t >= 2 && t < 2.3; });
  CHECK(output.oldest < 12 && output.gaps == 0, "after the output was changed: %.1f ms late, %d gaps", output.oldest, output.gaps);
  CHECK(output.shown >= 1 && output.shown < 12, "after the output was changed it says %d ms", output.shown);
  // … it is held up for 50 ms, and catches up: nothing is late then, and it says so
  const Heard held = listen(5, 3, calm, 0, [](double t) { return t >= 2 && t < 2.05; }, true);
  CHECK(held.oldest < 12 && held.gaps == 0, "after the speaker was held up: %.1f ms late, %d gaps", held.oldest, held.gaps);
  CHECK(held.shown >= 1 && held.shown < 12, "after the speaker was held up it says %d ms", held.shown);
}

void convertsInAnyPieces() {
  // the same sound whatever pieces it comes and goes in, and exactly as long
  for (auto [from, to] : {std::pair<int, int>{96000, 48000}, {44100, 48000}, {192000, 48000}, {48000, 44100}, {47999, 48000}}) {
    std::vector<float> in(size_t(from) / 2 * 2);
    for (size_t i = 0; i < in.size() / 2; ++i) in[i * 2] = float(0.4 * std::sin(2 * kPi * 997 * double(i) / from)), in[i * 2 + 1] = float(i % 1000) / 1000;
    std::vector<float> whole, parts;
    ss::Resampler a, b;
    a.configure(2, from, to);
    a.write(in.data(), int(in.size() / 2));
    whole.resize(size_t(a.available()) * 2);
    a.read(whole.data(), a.available());
    b.configure(2, from, to);
    size_t at = 0;
    for (int piece = 1; at < in.size() / 2; piece = piece * 7 % 997) {
      const int take = int(std::min<size_t>(size_t(piece), in.size() / 2 - at));
      CHECK(std::abs(b.position() - double(parts.size() / 2) * from / to) < 1e-6, "%d to %d Hz: the place is not where it should be", from, to);
      b.write(in.data() + at * 2, take);
      at += size_t(take);
      const int n = b.available();
      CHECK(b.missing(n) == 0 && b.missing(n + 1) > 0, "%d to %d Hz: %d frames there, %d more needed for one more", from, to, n, b.missing(n + 1));
      parts.resize(parts.size() + size_t(n) * 2);
      b.read(parts.data() + parts.size() - size_t(n) * 2, n);
    }
    CHECK(whole == parts, "%d to %d Hz: another sound in pieces", from, to);
    const double missing = double(to) / 2 - double(whole.size() / 2); // (what waits for its neighbours)
    CHECK(missing >= 0 && missing < 20 * std::max(1.0, double(to) / from), "%d to %d Hz: %.0f frames short", from, to, missing);
    std::vector<float> left;
    for (size_t i = 200; i < whole.size() / 2; ++i) left.push_back(whole[i * 2]);
    CHECK(purity(left, 997, to) > 80, "%d to %d Hz: only %.1f dB clean", from, to, purity(left, 997, to));
  }
}

void counted() {
  // every step is counted where it happens: what came, what no sound could be made of, what was handed to the output –
  // and how loud it was there, with the volume on it
  AudioRing ring;
  ss::FlacSender sender(2);
  std::vector<float> pcm(60 * 2), out(480 * 2);
  int k = 0;
  auto send = [&](float value, int packets) {
    for (const int until = k + packets; k < until; ++k) {
      std::fill(pcm.begin(), pcm.end(), value);
      sender.send(pcm.data(), 60, [&](int pair, const uint8_t* d, size_t n) { ring.push(pair | 2 << 4, d, n, k * 1250.0); });
    }
  };
  ss::sound::Flow f = ring.flow();
  CHECK(!f.received && f.receivedAt == 0 && f.askedAt == 0, "nothing has come yet");
  ring.pull(out.data(), 2, 480);
  f = ring.flow();
  CHECK(f.askedAt > 0 && !f.played && f.playedAt == 0 && f.heardAt == 0, "the output asked, and there was nothing");
  send(0, 16);
  ring.pull(out.data(), 2, 480);
  f = ring.flow();
  CHECK(f.received == 16 && !f.refused && f.decoded >= 960 && f.played > 0 && f.audibleAt == 0 && f.heardAt == 0 && f.level == 0,
        "silence was sent: %llu packets, %llu samples, %llu played, level %.4f", (unsigned long long)f.received, (unsigned long long)f.decoded, (unsigned long long)f.played, f.level);
  send(0.25f, 16);
  ring.setVolume(0.5f);
  for (int i = 0; i < 3; ++i) ring.pull(out.data(), 2, 480);
  CHECK(!ring.flow().dry, "a gap was counted while there was sound");
  ring.pull(out.data(), 2, 480);
  f = ring.flow();
  CHECK(f.audibleAt > 0 && f.heardAt > 0 && std::abs(f.level - 0.25f) < 1e-6f && std::abs(f.out - 0.125f) < 1e-3f, "level %.4f, at the output %.4f", f.level, f.out);
  CHECK(f.dry >= 1, "the output ran out of sound, and it was not counted");
  const uint64_t dry = f.dry;
  ring.pull(out.data(), 2, 480);
  CHECK(ring.flow().dry == dry, "one gap was counted twice");
  // muted here: it is decoded, and nothing audible goes out
  AudioRing quiet;
  quiet.setVolume(0);
  for (int n = 0; n < 16; ++n) {
    std::fill(pcm.begin(), pcm.end(), 0.5f);
    sender.send(pcm.data(), 60, [&](int pair, const uint8_t* d, size_t bytes) { quiet.push(pair | 2 << 4, d, bytes, n * 1250.0); });
  }
  quiet.pull(out.data(), 2, 480);
  f = quiet.flow();
  CHECK(f.audibleAt > 0 && f.heardAt == 0 && f.out == 0, "muted, and still %.4f at the output", f.out);
  // what is no sound: damaged, for another app, at a time that is none
  const uint8_t junk[8] = {255, 63, 1, 2, 3, 4, 5, 6};
  ring.push(2 << 4 | AudioRing::kLossless, junk, sizeof junk, 0);
  ring.push(2 << 4, junk, sizeof junk, 0);
  std::fill(pcm.begin(), pcm.end(), 0.5f);
  for (double ts : {double(NAN), double(INFINITY), 1e17})
    sender.send(pcm.data(), 60, [&](int pair, const uint8_t* d, size_t bytes) { ring.push(pair | 2 << 4, d, bytes, ts); });
  CHECK(ring.flow().refused == 5, "%llu refused of 5", (unsigned long long)ring.flow().refused);
}

void inLine() {
  // the times of packets are rounded on their way, and may drift a little from the samples (Windows sharers up to 2.2.155
  // added a rounded 1360.54 µs for every packet at 44.1 kHz): no sample is lost or doubled for it but once in seconds
  for (double part : {0.0, 0.3, 0.448, 0.4999, 0.5, 0.52, 0.9}) for (int rate : {44100, 48000, 192000}) {
    AudioRing ring;
    ss::FlacSender sender(1, rate);
    const int frames = 60, blocks = rate / 60 * 2;
    double ts = std::floor(1798663200696794.0 * rate / 1e6) * 1e6 / rate + part * 1e6 / rate;
    std::vector<float> pcm(frames), out(64);
    long long wrong = 0, heard = 0, n = 0;
    float last = 0;
    for (int k = 0; k < blocks; ++k) {
      for (float& x : pcm) x = float(++n % 4096 + 1) / 8192; // (every sample one step above the one before)
      sender.send(pcm.data(), frames, [&](int pair, const uint8_t* d, size_t bytes) { ring.push(pair | 1 << 4, d, bytes, ts); });
      ts += frames * 1e6 / rate; // (as they did: rounded again every time)
      if (k < 8) continue;
      ring.pull(out.data(), 1, frames, rate);
      for (int i = 0; i < frames; ++i) {
        const float step = out[size_t(i)] - last;
        if (k > blocks * 2 / 3 && step != 1.0f / 8192 && step != 1.0f / 8192 - 0.5f) ++wrong; // (the wait has settled)
        last = out[size_t(i)];
        heard += last != 0;
      }
    }
    CHECK(heard > blocks * frames * 9 / 10 && wrong <= 2, "%d Hz, %.4f past a sample: %lld wrong steps in %lld samples", rate, part, wrong, heard);
  }
}

void nobodyListens() {
  // the output is missing, or stands still: what comes is let go, and costs next to nothing (it once counted every sample
  // since the sharer's clock began – for hours, and the connection's own thread with it). When an output is there, it plays
  for (double from : kClocks) {
    AudioRing ring;
    ss::FlacSender sender(2);
    std::vector<float> pcm(60 * 2, 0.25f), out(480 * 2);
    long long k = 0;
    const auto send = [&](int packets) {
      for (int i = 0; i < packets; ++i, ++k)
        sender.send(pcm.data(), 60, [&](int pair, const uint8_t* d, size_t n) { ring.push(pair | 2 << 4, d, n, from + double(k) * 1250.0); });
    };
    const auto start = std::chrono::steady_clock::now();
    const auto spent = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    int played = 0;
    for (int part = 0; part < 3 && spent() < 2; ++part) {
      for (int i = 0; i < 40 && spent() < 2; ++i) send(80); // 4 s of sound, and nobody asks for any
      for (int i = 0; i < 100 && spent() < 2; ++i) {        // … then an output does, for a second
        send(8);
        ring.pull(out.data(), 2, 480);
        played += i >= 10 && out[0] == 0.25f && out[958] == 0.25f;
      }
    }
    CHECK(spent() < 2, "a clock at %.0f: %.1f s went by with nothing played", from, spent());
    CHECK(played >= 260, "a clock at %.0f: after no output for a while only %d of 270 periods played", from, played);
  }
}

}  // namespace

int main() {
  counted();
  nobodyListens();
  inLine();
  exactAtItsOwnRate();
  everyOutputPlays();
  fewerSpeakers();
  delayGoesAgain();
  convertsInAnyPieces();
  liveSpatialSwitch();
  spatialEars();
  losslessWithLostPackets();
  float32LosslessPackets();
  pauseKeepsTheWait();
  timeGoingBack();
  noDelayStays();
  latePacketsDropped();
  skipsCrossfaded();
  if (failures) {
    std::printf("%d failed\n", failures);
    return 1;
  }
  std::printf("audio ring: all passed\n");
  return 0;
}
