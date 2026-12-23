// Sound on Windows. Sharer: everything the computer plays (WASAPI loopback, 5.1 / 7.1 too), lossless
// (FLAC, common/flac_sender.h) in 1.25 ms packets, a channel pair at a time – and/or, for the viewers of a
// gaming session, Opus (common/opus_audio.h: stereo, 2.5 ms frames): each only while someone takes it. Viewer:
// the packets are decoded and placed by their timestamps, wait only as long as the network makes them
// (common/audio_ring.h), and are played through WASAPI at whatever rate and on however many speakers there are.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ss {

class AudioCapture {
 public:
  /** pair, channels (all of them), FLAC packet, timestamp (µs) – from the capture thread. */
  using Packet = std::function<void(int pair, int channels, const uint8_t* data, size_t n, double tsUs)>;
  /** One Opus packet, timestamp (µs) – from the capture thread. */
  using OpusPacket = std::function<void(const uint8_t* data, size_t n, double tsUs)>;
  /** wanted: which the viewers take now (kAudioFlac | kAudioOpus – Engine::audioWanted); none given: FLAC. */
  explicit AudioCapture(Packet packet, OpusPacket opus = {}, std::function<int()> wanted = {}, int opusKbps = 256);
  ~AudioCapture();
  /** "" or why there is no sound (yet: it goes on trying). */
  std::string start();
  void stop();
  /** The sound's rate and channels, while there is any … */
  std::string layout() const;
  /** … and why there is none. */
  std::string error() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class AudioPlayer {
 public:
  AudioPlayer();
  ~AudioPlayer();
  /** One sound packet (FLAC or Opus): sub = pair | channels << 4 (as sent), ts in µs – any thread. */
  void push(int sub, const uint8_t* data, size_t n, double tsUs);
  std::string status() const;
  void setVolume(float volume); // 0..1
  /** Spatial sound for headphones (common/spatial.h). */
  void setSpatial(bool on);
  void reset();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ss
