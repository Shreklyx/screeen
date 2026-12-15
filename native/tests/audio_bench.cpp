// The sound paths side by side, measured on the machine this runs on (no number here is assumed):
//   raw PCM (float32, 1.25 ms packets – what the FLAC sender falls back to when the sound is not exact 24-bit),
//   FLAC (our own, 1.25 ms packets, each with the one before it),
//   Opus restricted low-delay at 2.5 / 5 ms frames and 192 / 256 / 320 kbit/s (each with the one before it).
// For each: the delay the format itself adds (the packet's own length, plus for Opus the look-ahead –
// found by sending a click and finding it in what comes out), what it puts on the wire (with the copies
// and our 16-byte media header + 16-byte AEAD tag + IPv4/UDP 28 bytes per packet), and the time to
// encode and decode one second (this CPU, one thread). Network wait (the jitter buffer) is the same for
// all of them and is not counted. Usage: audio_bench [seconds=10]
#include "flac_sender.h"
#include "lossless.h"
#include "opus_audio.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
const double kPi = 3.14159265358979323846;
const int kOverhead = 16 + 16 + 28; // our media header, the AEAD tag, IPv4 + UDP

std::vector<float> music(int frames, bool exact24) {
  std::vector<float> v(size_t(frames) * 2);
  uint32_t x = 99;
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < 2; ++c) {
      x = x * 1664525u + 1013904223u;
      double s = 0.25 * std::sin(2 * kPi * 220 * i / 48000.0 + c) + 0.12 * std::sin(2 * kPi * 1760 * i / 48000.0) +
                 0.05 * std::sin(2 * kPi * 7040 * i / 48000.0 * (1 + 0.1 * std::sin(i / 4800.0))) + (double(x >> 8) / 16777216.0 - 0.5) * 0.01;
      if (exact24) s = std::round(s * 8388608.0) / 8388608.0;
      v[size_t(i) * 2 + c] = float(s);
    }
  return v;
}

double secondsSince(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

struct Row {
  const char* name;
  double delayMs, wireKbps, encodeMsPerS, decodeMsPerS, snr;
  bool lossless;
};

void print(const Row& r) {
  std::printf("%-28s  %6.2f ms  %7.0f kbit/s  enc %6.2f ms/s  dec %6.2f ms/s  %s\n", r.name, r.delayMs, r.wireKbps, r.encodeMsPerS, r.decodeMsPerS,
              r.lossless ? "bit-exact" : (std::to_string(int(std::round(r.snr))) + " dB SNR").c_str());
}

Row flacRow(const std::vector<float>& pcm, int seconds, bool exact24) {
  ss::FlacSender tx(2);
  const int frames = int(pcm.size() / 2);
  size_t bytes = 0, packets = 0;
  std::vector<std::vector<uint8_t>> sent;
  auto t = std::chrono::steady_clock::now();
  for (int at = 0; at + 60 <= frames; at += 60)
    tx.send(pcm.data() + size_t(at) * 2, 60, [&](int, const uint8_t* d, size_t n) {
      bytes += n;
      ++packets;
      sent.emplace_back(d, d + n);
    });
  double enc = secondsSince(t);
  // decoding: the current frame of each packet (what the viewer plays when nothing was lost)
  float out[ss::lossless::kMaxFrames * 2];
  bool exact = true;
  size_t played = 0;
  t = std::chrono::steady_clock::now();
  for (const auto& p : sent) {
    const uint16_t h = uint16_t(p[0] | p[1] << 8);
    const size_t len = h & 0x3fff;
    int ch = 0, got;
    if (h & 0x8000) {
      got = int(len / 8);
      std::memcpy(out, p.data() + 2, len);
    } else {
      got = ss::lossless::decode(p.data() + 2, len, out, ss::lossless::kMaxFrames, &ch);
    }
    for (int i = 0; i < got * 2 && played * 2 + i < pcm.size(); ++i) exact = exact && out[i] == pcm[played * 2 + i];
    played += size_t(got);
  }
  double dec = secondsSince(t);
  Row r{exact24 ? "FLAC (24-bit exact sound)" : "FLAC → raw f32 (float sound)", 1.25, (bytes + packets * kOverhead) * 8 / 1000.0 / seconds,
        enc * 1000 / seconds, dec * 1000 / seconds, 0, exact};
  return r;
}

Row opusRow(const char* name, const std::vector<float>& pcm, int seconds, int frameSamples, int kbps) {
  ss::OpusSender tx(2, frameSamples, kbps);
  ss::OpusReceiver rx;
  const int frames = int(pcm.size() / 2);
  std::vector<std::vector<uint8_t>> sent;
  size_t bytes = 0;
  auto t = std::chrono::steady_clock::now();
  for (int at = 0; at + 60 <= frames; at += 60)
    tx.send(pcm.data() + size_t(at) * 2, 60, at * 1e6 / 48000, [&](const uint8_t* d, size_t n, double) {
      bytes += n;
      sent.emplace_back(d, d + n);
    });
  double enc = secondsSince(t);
  std::vector<float> got;
  got.reserve(pcm.size());
  t = std::chrono::steady_clock::now();
  for (const auto& p : sent) rx.push(p.data(), p.size(), 0, [&](const ss::OpusReceiver::Frame& f) { got.insert(got.end(), f.pcm, f.pcm + f.frames * 2); });
  double dec = secondsSince(t);
  // the codec's own delay: a click through a fresh encoder and decoder, found in what comes out
  ss::OpusSender ctx(2, frameSamples, kbps);
  ss::OpusReceiver crx;
  std::vector<float> click(size_t(4800) * 2, 0.0f), back;
  click[size_t(960) * 2] = click[size_t(960) * 2 + 1] = 0.9f;
  ctx.send(click.data(), 4800, 0, [&](const uint8_t* d, size_t n, double) { crx.push(d, n, 0, [&](const ss::OpusReceiver::Frame& f) { back.insert(back.end(), f.pcm, f.pcm + f.frames * 2); }); });
  size_t peak = 0;
  for (size_t i = 0; i < back.size() / 2; ++i)
    if (std::abs(back[i * 2]) > std::abs(back[peak * 2])) peak = i;
  const int codecDelay = int(peak) - 960;
  double s = 0, e = 0;
  for (size_t i = 4800; i + size_t(codecDelay) < got.size() / 2 && i < pcm.size() / 2; ++i)
    for (int c = 0; c < 2; ++c) {
      double r = pcm[i * 2 + c], g = got[(i + size_t(codecDelay)) * 2 + c];
      s += r * r;
      e += (r - g) * (r - g);
    }
  Row r{name, frameSamples / 48.0 + codecDelay / 48.0, (bytes + sent.size() * kOverhead) * 8 / 1000.0 / seconds, enc * 1000 / seconds, dec * 1000 / seconds,
        10 * std::log10(s / std::max(e, 1e-20)), false};
  return r;
}

Row pcmRow(int seconds) {
  // raw float32 in 1.25 ms packets with the one before (what the FLAC sender sends when it cannot be FLAC)
  const double packets = seconds * 800.0;
  return Row{"raw PCM f32 (1.25 ms)", 1.25, (packets * (2 + 2 * 480 + kOverhead)) * 8 / 1000.0 / seconds, 0, 0, 0, true};
}
}  // namespace

int main(int argc, char** argv) {
  int seconds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 10;
  std::printf("%s · %d s of stereo music-like sound at 48 kHz · one thread\n", ss::opus_audio::version(), seconds);
  std::printf("%-28s  %9s  %14s  %16s  %16s\n", "path", "format delay", "on the wire", "encode", "decode");
  auto exact = music(48000 * seconds, true);
  auto floaty = music(48000 * seconds, false);
  print(pcmRow(seconds));
  print(flacRow(exact, seconds, true));
  print(flacRow(floaty, seconds, false));
  const int kbps[] = {192, 256, 320};
  for (int frame : {120, 240})
    for (int k : kbps) {
      char name[64];
      std::snprintf(name, sizeof name, "Opus %.1f ms %d kbit/s", frame / 48.0, k);
      print(opusRow(name, floaty, seconds, frame, k));
    }
  std::printf("(format delay: what the packet's length and the codec add; the network's wait comes on top for all of them)\n");
  return 0;
}
