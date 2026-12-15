// Low-latency game sound: Opus (libopus, Xiph.Org, BSD licence) in CELT's restricted low-delay mode –
// 48 kHz stereo, 2.5 or 5 ms frames, 192–320 kbit/s. Lossy: used only in sessions that asked for it (the
// "hevc-opus-v1" profile – gaming); screen sharing, cinema and remote desktop keep the lossless FLAC.
//
// What it costs and what it saves (tests/audio_bench measures it on the machine it runs on):
//   delay   a 2.5 ms frame plus the encoder's 2.5 ms look-ahead – more than FLAC's 1.25 ms frames;
//   size    about 0.25–0.32 Mbit/s with the redundant copy, against FLAC's ~1.5–3 Mbit/s stereo.
//
// A packet (the sound stream's sub: kSub – stereo, the lossless bit clear):
//   [flags][seq: u16 LE][length of this frame: u16 LE][this frame][the frame before it, when it fits]
//   flags bits 0–1: the frame's size (0: 2.5 ms, 1: 5 ms); bit 7: the frame before it follows.
// CELT has no in-band FEC, so the frame before rides along: one lost packet is decoded exactly from
// the next one; more than one in a row is concealed (opus_decode with no data – PLC).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

struct OpusEncoder;
struct OpusDecoder;

namespace ss {
namespace opus_audio {
constexpr int kRate = 48000;
constexpr int kSub = (2 << 4) | 4;          // stereo, pair 0, no lossless bit (8): Opus
constexpr bool isOpus(int sub) { return sub == kSub; }
constexpr size_t kMaxPacket = 1100;
constexpr size_t kHeader = 5;
constexpr int kMinKbps = 64, kMaxKbps = 510, kDefaultKbps = 256;
constexpr uint8_t kHasPrevious = 0x80;
/** The frame sizes this sends (samples at 48 kHz): 120 (2.5 ms) or 240 (5 ms). */
constexpr int frameSamplesOf(int code) { return code == 0 ? 120 : code == 1 ? 240 : 0; }
/** The library's version ("libopus 1.5.2"). */
const char* version();
}  // namespace opus_audio

class OpusSender {
 public:
  /** channels: what the capture has (1–8; more than two are folded to stereo); frameSamples 120 or 240;
   *  rate: the capture's (8–192 kHz) – Opus is 48 kHz, so other rates are resampled (windowed sinc, 8 taps a
   *  side: ~0.17 ms more at 44.1 kHz). */
  OpusSender(int channels, int frameSamples = 120, int kbps = opus_audio::kDefaultKbps, int rate = opus_audio::kRate);
  ~OpusSender();
  OpusSender(const OpusSender&) = delete;
  OpusSender& operator=(const OpusSender&) = delete;
  bool ok() const { return enc_ != nullptr; }
  int frameSamples() const { return frame_; }
  /** The encoder's look-ahead (samples): the delay it adds beyond the frame. */
  int lookahead() const;
  /** Interleaved float at 48 kHz, any number of frames; tsUs: when pcm[0] was captured. A packet goes to
   *  fn(data, n, tsUs of its frame) each time a whole frame is there. Returns the packets made, -1 on error. */
  template <typename Fn>
  int send(const float* pcm, int frames, double tsUs, Fn&& fn) {
    if (!enc_ || !pcm || frames < 0) return -1;
    int made = 0;
    take(pcm, frames, tsUs);
    while (int(pending_.size()) >= frame_ * 2) {
      size_t n = encodeOne();
      double ts = pendingTs_;
      pending_.erase(pending_.begin(), pending_.begin() + frame_ * 2);
      pendingTs_ += frame_ * 1e6 / opus_audio::kRate;
      if (!n) return -1;
      fn(packet_, n, ts);
      ++made;
    }
    return made;
  }
  /** A new stream (a gap in the capture): what waits is dropped, the next packet has no previous frame. */
  void reset();

 private:
  void take(const float* pcm, int frames, double tsUs);
  size_t encodeOne();
  void resample();
  OpusEncoder* enc_ = nullptr;
  int channels_, frame_, code_, rate_;
  std::vector<float> in_;      // stereo at the capture's rate, not yet resampled (rate_ != 48 kHz)
  double inTs_ = 0;            // when in_[0] was captured (µs)
  double pos_ = 0;             // the next output sample's place in in_ (input samples)
  std::vector<float> pending_; // stereo at 48 kHz
  double pendingTs_ = 0;
  uint16_t seq_ = 0;
  std::vector<uint8_t> previous_;
  uint8_t packet_[opus_audio::kMaxPacket];
};

class OpusReceiver {
 public:
  OpusReceiver();
  ~OpusReceiver();
  OpusReceiver(const OpusReceiver&) = delete;
  OpusReceiver& operator=(const OpusReceiver&) = delete;
  bool ok() const { return dec_ != nullptr; }
  struct Frame {
    const float* pcm; // stereo, interleaved
    int frames;
    double tsUs;
    bool concealed; // made up by the decoder (the packet never came)
  };
  /** One packet (as sent): the frames it gives, in order, to out. Returns false for a malformed one. A
   *  packet older than what was already played (late, or a duplicate) gives nothing. */
  template <typename Fn>
  bool push(const uint8_t* d, size_t n, double tsUs, Fn&& fn) {
    out_.clear();
    if (!decodePacket(d, n, tsUs)) return false;
    for (const Out& o : out_) fn(Frame{pcm_.data() + o.offset, o.frames, o.tsUs, o.concealed});
    return true;
  }
  uint64_t decoded() const { return decoded_; }
  uint64_t recovered() const { return recovered_; } // lost, decoded from the next packet's copy
  uint64_t concealed() const { return concealed_; } // lost, made up
  uint64_t late() const { return late_; }           // came after its time (dropped)
  void reset();

 private:
  struct Out {
    size_t offset;
    int frames;
    double tsUs;
    bool concealed;
  };
  bool decodePacket(const uint8_t* d, size_t n, double tsUs);
  bool decode(const uint8_t* d, size_t n, int frames, double tsUs);
  OpusDecoder* dec_ = nullptr;
  bool started_ = false;
  uint16_t next_ = 0;
  std::vector<float> pcm_;
  std::vector<Out> out_;
  uint64_t decoded_ = 0, recovered_ = 0, concealed_ = 0, late_ = 0;
};

}  // namespace ss
