// Opus for gaming sessions (common/opus_audio.h): what is sent, what a lost packet becomes (decoded exactly
// from the next packet's copy, or concealed), late and repeated packets, a sender that starts again, bad
// packets – and the viewers' buffer playing it (common/audio_ring.h).
#include "audio_ring.h"
#include "flac_sender.h"
#include "opus_audio.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

using ss::AudioRing;
using ss::OpusReceiver;
using ss::OpusSender;

namespace {

int failures = 0, checks = 0;
#define CHECK(c, ...)                          \
  do {                                         \
    ++checks;                                  \
    if (!(c)) {                                \
      std::printf("FAIL line %d: ", __LINE__); \
      std::printf(__VA_ARGS__);                \
      std::printf("\n");                       \
      failures++;                              \
    }                                          \
  } while (0)

const double kPi = 3.14159265358979323846;

/** A second of music-like stereo (two tones and a little noise), interleaved. */
std::vector<float> signal(int frames, int channels = 2) {
  std::vector<float> v(size_t(frames) * channels);
  uint32_t x = 12345;
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      x = x * 1664525u + 1013904223u;
      float noise = (float(x >> 8) / 16777216.0f - 0.5f) * 0.02f;
      v[size_t(i) * channels + c] = 0.3f * float(std::sin(2 * kPi * 440 * i / 48000.0 + c)) + 0.15f * float(std::sin(2 * kPi * 3000 * i / 48000.0)) + noise;
    }
  return v;
}

struct Packet {
  std::vector<uint8_t> bytes;
  double ts;
};

std::vector<Packet> encode(const std::vector<float>& pcm, int channels, int frameSamples, int kbps = 256) {
  OpusSender tx(channels, frameSamples, kbps);
  std::vector<Packet> out;
  if (!tx.ok()) return out;
  // in uneven pieces, as a capture gives them
  const int frames = int(pcm.size() / channels);
  int at = 0, piece = 37;
  double ts = 1e6;
  while (at < frames) {
    int n = std::min(piece, frames - at);
    tx.send(pcm.data() + size_t(at) * channels, n, ts, [&](const uint8_t* d, size_t len, double t) { out.push_back({std::vector<uint8_t>(d, d + len), t}); });
    ts += n * 1e6 / 48000;
    at += n;
    piece = piece == 37 ? 211 : piece == 211 ? 5 : 37;
  }
  return out;
}

struct Decoded {
  std::vector<float> pcm; // stereo
  std::vector<double> ts;
  int frames = 0;
};

Decoded decode(OpusReceiver& rx, const std::vector<Packet>& packets, const std::set<size_t>& lost = {}) {
  Decoded d;
  for (size_t i = 0; i < packets.size(); ++i) {
    if (lost.count(i)) continue;
    rx.push(packets[i].bytes.data(), packets[i].bytes.size(), packets[i].ts, [&](const OpusReceiver::Frame& f) {
      d.pcm.insert(d.pcm.end(), f.pcm, f.pcm + size_t(f.frames) * 2);
      d.ts.push_back(f.tsUs);
      d.frames += f.frames;
    });
  }
  return d;
}

double snrDb(const std::vector<float>& ref, const std::vector<float>& got, int delay) {
  double s = 0, e = 0;
  const size_t frames = std::min(ref.size() / 2, got.size() / 2 - size_t(delay));
  for (size_t i = 4800; i < frames; ++i)
    for (int c = 0; c < 2; ++c) {
      double r = ref[i * 2 + c], g = got[(i + size_t(delay)) * 2 + c];
      s += r * r;
      e += (r - g) * (r - g);
    }
  return 10 * std::log10(s / std::max(e, 1e-20));
}

void sends() {
  auto pcm = signal(48000);
  auto packets = encode(pcm, 2, 120);
  CHECK(packets.size() == 400, "a second of 2.5 ms frames: %zu packets", packets.size());
  size_t most = 0, total = 0;
  for (size_t i = 0; i < packets.size(); ++i) {
    const auto& b = packets[i].bytes;
    most = std::max(most, b.size());
    total += b.size();
    CHECK(b.size() <= ss::opus_audio::kMaxPacket, "packet %zu: %zu bytes", i, b.size());
    CHECK((b[0] & 3) == 0, "packet %zu: frame size code %d", i, b[0] & 3);
    CHECK(i == 0 ? !(b[0] & 0x80) : (b[0] & 0x80) != 0, "packet %zu: the previous frame %s", i, i ? "missing" : "in the first");
    CHECK(uint16_t(b[1] | b[2] << 8) == uint16_t(i), "packet %zu: seq %d", i, b[1] | b[2] << 8);
    CHECK(std::abs(packets[i].ts - (1e6 + i * 2500.0)) < 0.01, "packet %zu: ts %.2f", i, packets[i].ts);
  }
  // 256 kbit/s, every frame twice: about 512 kbit/s of payload
  double kbps = total * 8 / 1000.0;
  CHECK(kbps > 300 && kbps < 700, "%.0f kbit/s on the wire (payload)", kbps);
  std::printf("opus: 2.5 ms frames at 256 kbit/s: %.0f kbit/s with the copies, largest packet %zu bytes\n", kbps, most);
}

void decodesAndSoundsRight() {
  auto pcm = signal(48000);
  OpusSender probe(2, 120, 256);
  const int delay = probe.lookahead();
  CHECK(delay == 120, "restricted low delay: a 2.5 ms look-ahead (got %d samples)", delay);
  auto packets = encode(pcm, 2, 120, 256);
  OpusReceiver rx;
  Decoded d = decode(rx, packets);
  CHECK(d.frames == 48000, "decoded %d frames", d.frames);
  CHECK(rx.decoded() == 400 && !rx.recovered() && !rx.concealed() && !rx.late(), "counts %llu %llu %llu %llu",
        (unsigned long long)rx.decoded(), (unsigned long long)rx.recovered(), (unsigned long long)rx.concealed(), (unsigned long long)rx.late());
  double snr = snrDb(pcm, d.pcm, delay);
  CHECK(snr > 20, "SNR %.1f dB at 256 kbit/s", snr);
  std::printf("opus: SNR %.1f dB at 256 kbit/s (look-ahead %d samples = %.2f ms)\n", snr, delay, delay / 48.0);
  for (size_t i = 1; i < d.ts.size(); ++i) CHECK(std::abs(d.ts[i] - d.ts[i - 1] - 2500) < 0.01, "frame %zu: ts step %.2f", i, d.ts[i] - d.ts[i - 1]);
}

void oneLostIsExact() {
  auto pcm = signal(48000);
  auto packets = encode(pcm, 2, 120);
  OpusReceiver all, some, ref;
  Decoded a = decode(all, packets);
  std::set<size_t> lost = {10, 50, 51, 200, 202, 399};
  Decoded b = decode(some, packets, lost);
  // single losses (10, 200, 202) come back from the next packet's copy – exactly; 50 + 51: 50 concealed,
  // 51 from 52's copy; 399 (the last): nothing came after it
  CHECK(some.recovered() == 4, "recovered %llu", (unsigned long long)some.recovered());
  CHECK(some.concealed() == 1, "concealed %llu", (unsigned long long)some.concealed());
  CHECK(b.frames == 48000 - 120, "frames %d", b.frames);
  auto same = [&](const Decoded& x, size_t frame) { return std::memcmp(x.pcm.data() + frame * 240, b.pcm.data() + frame * 240, 240 * sizeof(float)) == 0; };
  CHECK(same(a, 10) && same(a, 9) && same(a, 11), "frame 10 (lost, from the copy) differs from the one sent");
  CHECK(!same(a, 50), "frame 50 was concealed – yet the same as the real one?");
  // after a concealed frame the decoder's state is its own: the same losses but the single ones (which the
  // copies give back) must decode to exactly the same sound
  Decoded c = decode(ref, packets, {50, 51, 399});
  bool all200 = c.frames == b.frames;
  for (size_t f = 0; all200 && f < size_t(c.frames / 120); ++f) all200 = same(c, f);
  CHECK(all200, "the single losses (from the copies) changed the sound");
  bool finite = true;
  for (float f : b.pcm) finite = finite && std::isfinite(f) && std::abs(f) < 2;
  CHECK(finite, "concealment made something out of range");
  CHECK(std::abs(b.ts[50] - packets[50].ts) < 0.01 && std::abs(b.ts[51] - packets[51].ts) < 0.01, "the made-up frames' times %.1f %.1f", b.ts[50], b.ts[51]);
}

void lateAndTwice() {
  auto packets = encode(signal(4800), 2, 120);
  OpusReceiver rx;
  int frames = 0;
  auto push = [&](size_t i) { return rx.push(packets[i].bytes.data(), packets[i].bytes.size(), packets[i].ts, [&](const OpusReceiver::Frame& f) { frames += f.frames; }); };
  push(0);
  push(1);
  push(3); // 2 from 3's copy
  CHECK(frames == 4 * 120 && rx.recovered() == 1, "frames %d", frames);
  push(2); // late: already played
  push(3); // twice
  CHECK(frames == 4 * 120 && rx.late() == 2, "late ones played: %d frames, late %llu", frames, (unsigned long long)rx.late());
  push(4);
  CHECK(frames == 5 * 120, "after the late ones: %d frames", frames);
}

void startsAgain() {
  auto first = encode(signal(9600), 2, 120);
  auto second = encode(signal(9600), 2, 240); // a new sender (seq from 0), 5 ms frames
  OpusReceiver rx;
  Decoded a = decode(rx, first);
  Decoded b = decode(rx, second);
  CHECK(a.frames == 9600 && b.frames == 9600, "frames %d %d", a.frames, b.frames);
  CHECK(!rx.concealed(), "a sender that starts again is no loss: %llu concealed", (unsigned long long)rx.concealed());
  CHECK(second.size() == 40 && (second[0].bytes[0] & 3) == 1, "5 ms frames: %zu packets", second.size());
}

void playsAnyClock() {
  // the viewers' buffer plays it whatever the sharer's clock says: since it was started (a Mac), since 1970 (Windows)
  for (double from : {0.0, 900e9, 1798663200696794.0}) {
    AudioRing ring;
    OpusSender tx(2);
    const std::vector<float> pcm = signal(120);
    std::vector<float> out(120 * 2);
    for (int k = 0; k < 80; ++k) {
      tx.send(pcm.data(), 120, from + k * 2500.0, [&](const uint8_t* d, size_t n, double ts) { ring.push(ss::opus_audio::kSub, d, n, ts); });
      if (k > 3) ring.pull(out.data(), 2, 120);
    }
    const ss::sound::Flow f = ring.flow();
    CHECK(f.received == 80 && !f.refused && f.played > 6000 && f.heardAt > 0, "Opus with a clock at %.0f: %llu of %llu packets refused, %llu samples played", from,
          (unsigned long long)f.refused, (unsigned long long)f.received, (unsigned long long)f.played);
  }
}

void refusesBadPackets() {
  auto packets = encode(signal(960), 2, 120);
  OpusReceiver rx;
  auto ok = [&](std::vector<uint8_t> b) { return rx.push(b.data(), b.size(), 0, [](const OpusReceiver::Frame&) {}); };
  std::vector<uint8_t> good = packets[1].bytes;
  CHECK(!ok({}), "empty");
  CHECK(!ok({0, 0, 0, 0, 0}), "header only");
  auto bad = good;
  bad[0] |= 2;
  CHECK(!ok(bad), "frame size code 2");
  bad = good;
  bad[0] |= 0x10;
  CHECK(!ok(bad), "unknown flag");
  bad = good;
  bad[3] = 0xff;
  bad[4] = 0xff;
  CHECK(!ok(bad), "length past the end");
  bad = good;
  bad[0] &= 0x7f; // says no copy, yet bytes follow
  CHECK(!ok(bad), "trailing bytes");
  bad.assign(2000, 0);
  CHECK(!ok(bad), "too large");
  CHECK(ok(good), "a good one after the bad ones");
  OpusSender wrong(2, 100);
  CHECK(!wrong.ok(), "a frame size Opus's low-delay mode has no 2.5/5 ms for");
  OpusSender slow(2, 120, 8);
  CHECK(!slow.ok(), "a bitrate below the floor");
}

void downmix() {
  // 5.1: FL FR FC LFE SL SR – the centre in both sides, the LFE left out
  std::vector<float> pcm(size_t(4800) * 6, 0.0f);
  for (int i = 0; i < 4800; ++i) {
    pcm[size_t(i) * 6 + 2] = 0.4f * float(std::sin(2 * kPi * 500 * i / 48000.0)); // centre
    pcm[size_t(i) * 6 + 3] = 0.9f;                                                 // LFE (dropped)
  }
  auto packets = encode(pcm, 6, 120);
  OpusReceiver rx;
  Decoded d = decode(rx, packets);
  double l = 0, r = 0, diff = 0;
  for (int i = 1200; i < d.frames; ++i) {
    l += d.pcm[size_t(i) * 2] * d.pcm[size_t(i) * 2];
    r += d.pcm[size_t(i) * 2 + 1] * d.pcm[size_t(i) * 2 + 1];
    diff += std::pow(d.pcm[size_t(i) * 2] - d.pcm[size_t(i) * 2 + 1], 2);
  }
  double rms = std::sqrt(l / (d.frames - 1200));
  CHECK(rms > 0.15 && rms < 0.25, "the centre at −3 dB in the left: rms %.3f (0.2 expected)", rms);
  CHECK(diff < 0.05 * l, "the centre the same in both sides");
}

void resamples() {
  // a 44.1 kHz capture (Windows' mix format can be): a 1 kHz tone comes out a 1 kHz tone at 48 kHz, on time
  const int frames = 44100;
  std::vector<float> pcm(size_t(frames) * 2);
  for (int i = 0; i < frames; ++i) pcm[size_t(i) * 2] = pcm[size_t(i) * 2 + 1] = 0.5f * float(std::sin(2 * kPi * 1000 * i / 44100.0));
  OpusSender tx(2, 120, 256, 44100);
  OpusReceiver rx;
  CHECK(tx.ok(), "44.1 kHz sender");
  std::vector<float> out;
  std::vector<double> ts;
  for (int at = 0; at < frames; at += 441)
    tx.send(pcm.data() + size_t(at) * 2, 441, 1e6 + at * 1e6 / 44100, [&](const uint8_t* d, size_t n, double t) {
      ts.push_back(t);
      rx.push(d, n, t, [&](const OpusReceiver::Frame& f) { out.insert(out.end(), f.pcm, f.pcm + f.frames * 2); });
    });
  CHECK(out.size() / 2 > 47000 && out.size() / 2 <= 48000, "%zu frames at 48 kHz from a second at 44.1", out.size() / 2);
  bool even = true;
  for (size_t i = 1; i < ts.size(); ++i) even = even && std::abs(ts[i] - ts[i - 1] - 2500) < 0.5;
  CHECK(even && !ts.empty() && std::abs(ts[0] - 1e6) < 1, "the packets' times: first %.1f", ts.empty() ? 0.0 : ts[0]);
  // the tone's frequency: zero crossings in the middle half second
  int crossings = 0;
  for (size_t i = 12000; i < 36000; ++i) crossings += (out[(i - 1) * 2] < 0) != (out[i * 2] < 0);
  CHECK(std::abs(crossings - 1000) <= 4, "%d zero crossings in 0.5 s (1000 for 1 kHz)", crossings);
  double rms = 0;
  for (size_t i = 12000; i < 36000; ++i) rms += out[i * 2] * out[i * 2];
  rms = std::sqrt(rms / 24000);
  CHECK(std::abs(rms - 0.3536) < 0.03, "the tone's level %.3f (0.354)", rms);
}

/** The device asks for 2.5 ms at a time; packets come as they are made, some lost. */
void ringPlaysOpus() {
  AudioRing ring; // (strict, as the apps make it: Opus plays with the adaptive wait anyway)
  auto pcm = signal(48000);
  auto packets = encode(pcm, 2, 120);
  std::vector<float> out(120 * 2), got;
  for (size_t i = 0; i < packets.size(); ++i) {
    if (i % 25 != 7) ring.push(ss::opus_audio::kSub, packets[i].bytes.data(), packets[i].bytes.size(), packets[i].ts);
    ring.pull(out.data(), 2, 120);
    got.insert(got.end(), out.begin(), out.end());
  }
  std::string status = ring.status();
  CHECK(status.find("Opus") != std::string::npos && status.find("veszteséges") != std::string::npos, "status: %s", status.c_str());
  CHECK(status.find("pótolt") != std::string::npos, "the copies used are shown: %s", status.c_str());
  // the sound plays (not silence) after the start, with a wait of a few ms at most
  size_t first = 0;
  while (first < got.size() / 2 && std::abs(got[first * 2]) < 1e-3) ++first;
  CHECK(first < 48 * 10, "the first sound after %.1f ms", first / 48.0);
  size_t silent = 0;
  for (size_t i = 4800; i < got.size() / 2; ++i) silent += std::abs(got[i * 2]) < 1e-6;
  CHECK(silent < 200, "%zu silent samples while it played (losses should be filled)", silent);
  std::printf("ring: %s · first sound after %.2f ms\n", status.c_str(), first / 48.0);
  // lossless again (a FLAC session): strict again, said so
  ss::FlacSender flac(2);
  std::vector<float> one(120, 0.25f);
  flac.send(one.data(), 60, [&](int sub, const uint8_t* d, size_t n) { ring.push(sub | (2 << 4), d, n, 3e6); });
  status = ring.status();
  CHECK(status.find("FLAC") != std::string::npos && status.find("Opus") == std::string::npos, "after FLAC: %s", status.c_str());
}

}  // namespace

int main() {
  std::printf("%s\n", ss::opus_audio::version());
  sends();
  decodesAndSoundsRight();
  oneLostIsExact();
  lateAndTwice();
  startsAgain();
  playsAnyClock();
  refusesBadPackets();
  downmix();
  resamples();
  ringPlaysOpus();
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
