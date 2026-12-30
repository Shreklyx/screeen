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

#include "sound_state.h"

namespace ss {

class AudioCapture {
 public:
  /** pair, channels (all of them), FLAC packet, timestamp (µs) – from the capture thread. */
  using Packet = std::function<void(int pair, int channels, const uint8_t* data, size_t n, double tsUs)>;
  /** One Opus packet, timestamp (µs) – from the capture thread. */
  using OpusPacket = std::function<void(const uint8_t* data, size_t n, double tsUs)>;
  /** How it goes: started, heard, silent, or the step that did not work (it goes on trying). */
  struct Info {
    sound::Source source;       // what the viewers are told
    std::string layout;         // "48000 Hz, 2 csatorna": while the output's sound is taken
    std::string output, other;  // the output that is listened to, and another one that plays while this one is silent (this
                                // computer's own names: for its own screen only)
    uint64_t blocks = 0, silent = 0; // what Windows gave, and how much of it had nothing audible in it
    uint64_t packets = 0;       // what was made of it for the viewers (FLAC and Opus)
    float level = 0;            // the loudest of the last moments
    double takenAt = 0, madeAt = 0; // when Windows gave something last, and when a packet was made (sound::nowMs; 0: never)
    bool polled = false;        // Windows does not say when there is something: looked at every few ms instead
    int opened = 0;             // how many times it was opened
  };
  /** The state changed (what the viewers are told) – from the capture thread. */
  using Told = std::function<void(const sound::Source&)>;
  /** wanted: which the viewers take now (kAudioFlac | kAudioOpus – Engine::audioWanted); none given: FLAC. */
  explicit AudioCapture(Packet packet, OpusPacket opus = {}, std::function<int()> wanted = {}, int opusKbps = 256, Told told = {});
  ~AudioCapture();
  /** Returns at once: what became of it is in info(). */
  void start();
  void stop();
  Info info() const;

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
  /** What came and what was handed to the output, and how the output is. */
  sound::Flow flow() const;
  sound::Output output() const;
  void setVolume(float volume); // 0..1
  /** Spatial sound for headphones (common/spatial.h). */
  void setSpatial(bool on);
  void reset();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ss
