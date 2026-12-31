#include "host.h"

#include <atomic>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

#include "at_work.h"
#include "audio.h"
#include "capture.h"
#include "clock.h"
#include "encoder.h"
#include "frame_pacer.h"
#include "pixel_lossless.h"

namespace ss {

namespace {

/** The captured pictures, each at its turn (frame_pacer.h) – in either format. */
class Turns {
 public:
  Turns(ScreenCapture& capture, int fps, int sharpen) : cap_(capture), pacer_(fps) { pacer_.setSharpen(sharpen); }

  /** Waits a little for the screen's next picture, or for the turn of the one that came. 1: one goes now
   *  (`at`, `capture`), 0: not yet, -1: the screen changed (it is to be opened again). */
  int next(const std::atomic<bool>& streaming, const std::atomic<bool>& key) {
    // (a new picture ends the wait; a keyframe asked for meanwhile is seen within 5 ms)
    const double patience = !streaming || !have_ ? 50 : std::clamp(pacer_.wait(nowMs(), key), 1.0, 5.0);
    double taken = 0;
    const int got = cap_.acquire(unsigned(std::ceil(patience)), taken);
    if (got < 0) return -1;
    at = nowMs();
    if (got > 0) {
      have_ = true;
      if (got == 1) pacer_.came(at);
      else pacer_.pointer(at);
      if (got == 1 || !image_) taken_ = taken; // (the pointer moved while a picture waits: that one's time)
      image_ |= got == 1;
    }
    if (!streaming) { // (nobody watches: the newest one is kept, and goes when somebody comes)
      pacer_.reset();
      image_ = false;
      return 0;
    }
    if (!have_ || pacer_.wait(at, key) > 0) return 0;
    again = !pacer_.fresh();
    capture = again ? at : taken_;
    return 1;
  }

  /** The encoder is done with it. `lineMs`: how long the line takes to carry it (the lossless format). */
  void went(bool key, double lineMs = 0) {
    pacer_.went(at, nowMs(), key, lineMs);
    image_ = false;
  }

  double at = 0;      // when it was found to go
  double capture = 0; // when the screen showed it (the same one again: now)
  bool again = false; // the same one as before

 private:
  ScreenCapture& cap_;
  FramePacer pacer_;
  bool have_ = false, image_ = false; // there is a picture; a new one (not just the pointer) waits
  double taken_ = 0;
};

}  // namespace

struct HostPipeline::Impl {
  Engine& engine;
  Options opts;
  std::thread thread;
  std::atomic<bool> quit{false}, streaming{false}, wantKey{true};
  std::atomic<bool> moved{false}; // (another monitor was chosen: the capture opens again, there)
  std::atomic<double> bitrate{20e6};
  AtWork work; // (while somebody watches)
  mutable std::mutex mu;
  Info info;
  std::unique_ptr<AudioCapture> audio;

  explicit Impl(Engine& e) : engine(e) {}

  void setInfo(const std::function<void(Info&)>& fn) {
    std::lock_guard<std::mutex> l(mu);
    fn(info);
  }

  /** The lossless picture (SLP1): the captured texture read back, every pixel exact. Its pace is the
   *  frame rate or the line, whichever is slower (a frame is never made smaller). false: it cannot go. */
  bool runLossless(ScreenCapture& cap) {
    if (uint64_t(cap.width()) * cap.height() > (64u << 20) / 4) {
      setInfo([](Info& i) { i.error = "lossless-frame-too-large"; }); return false;
    }
    D3D11_TEXTURE2D_DESC desc{}; cap.frame()->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(cap.device()->CreateTexture2D(&desc, nullptr, &staging))) {
      setInfo([](Info& i) { i.error = "lossless-staging-failed"; }); return false;
    }
    engine.setEncoder("SLP1 RGB lossless", false);
    engine.setEncoderStats(0, cap.width(), cap.height(), opts.fps);
    const int bits = cap.bitsPerColor();
    setInfo([&](Info& i) {
      i.encoder = "SLP1 RGB lossless"; i.hardware = false; i.width = cap.width(); i.height = cap.height(); i.error.clear();
      i.note = bits > 8 ? std::to_string(bits) + " bites kijelző – a megosztott kép 8 bites" : std::string();
    });
    Turns turns(cap, opts.fps, 0);
    double statsAt = nowMs(), total = 0;
    int count = 0;
    while (!quit && !moved) {
      const int turn = turns.next(streaming, wantKey);
      if (turn < 0) break;
      if (!turn) continue;
      const double start = turns.at;
      wantKey = false; // (each one is whole; asked for from here on: one more)
      cap.render();
      cap.context()->CopyResource(staging.Get(), cap.frame());
      D3D11_MAPPED_SUBRESOURCE map{};
      if (FAILED(cap.context()->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) break;
      auto bytes = pixel::encode(static_cast<const uint8_t*>(map.pData), cap.width(), cap.height(), map.RowPitch);
      cap.context()->Unmap(staging.Get(), 0);
      if (bytes.empty()) { setInfo([](Info& i) { i.error = "lossless-encode-failed"; }); return false; }
      turns.went(true, bytes.size() * 8000.0 / std::max(1e6, bitrate.load()));
      engine.sendLosslessVideo(std::move(bytes), turns.capture, start * 1000);
      total += nowMs() - start; ++count;
      if (start - statsAt >= 1000) {
        double ms = total / count, fps = count * 1000.0 / (start - statsAt);
        engine.setEncoderStats(ms, cap.width(), cap.height(), opts.fps);
        setInfo([&](Info& i) { i.encodeMs = ms; i.fps = fps; });
        total = 0; count = 0; statsAt = start;
      }
    }
    return true;
  }

  void run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    ScreenCapture cap;
    int failures = 0;
    while (!quit) {
      moved = false;
      RECT monitor;
      {
        std::lock_guard<std::mutex> l(mu);
        monitor = opts.monitor;
      }
      std::string why = cap.open(monitor, opts.maxWidth, opts.maxHeight);
      if (!why.empty()) {
        // (the lock screen, UAC's question, a monitor being switched on: it comes back – looked for as long as it takes)
        setInfo([&](Info& i) { i.error = why; });
        cap.close();
        for (int naps = ++failures > 25 ? 5 : 1; naps > 0 && !quit && !moved; --naps) Sleep(200);
        continue;
      }
      if (opts.lossless) {
        failures = 0;
        if (!runLossless(cap)) break;
        cap.close(); if (!quit) Sleep(50);
        continue;
      }
      auto rate = [&] { return int(std::clamp(bitrate.load(), 1000000.0, 800000000.0)); };
      std::unique_ptr<VideoEncoder> encoder;
      int applied = rate();
      auto tryEncoder = [&](std::unique_ptr<VideoEncoder> candidate) {
        if (!candidate) return false;
        if (!candidate->open(cap.device(), cap.context(), cap.frame(), cap.width(), cap.height(), opts.fps, applied).empty()) return false;
        encoder = std::move(candidate); return true;
      };
      if (!(cap.nvidia() && tryEncoder(createNvencEncoder())) && !tryEncoder(createMfEncoder(cap.adapterLuid(), true)) && !tryEncoder(createMfEncoder(cap.adapterLuid(), false))) {
        setInfo([](Info& i) { i.error = "hevc-encoder-unavailable"; }); break;
      }
      failures = 0;
      engine.setEncoder(encoder->name(), encoder->hardware());
      engine.setEncoderStats(0, cap.width(), cap.height(), opts.fps);
      const int bits = cap.bitsPerColor();
      setInfo([&](Info& i) {
        i.encoder = encoder->name(); i.hardware = encoder->hardware(); i.width = cap.width(); i.height = cap.height(); i.error.clear();
        i.note = bits > 8 ? std::to_string(bits) + " bites kijelző – a megosztott kép 8 bites" : std::string();
      });
      Turns turns(cap, opts.fps, encoder->hardware() ? FramePacer::kSharpen : FramePacer::kSharpenSoftware);
      wantKey = true; // (a new encoder: nothing before it to go on from)
      double statsAt = nowMs(), total = 0;
      int count = 0;
      while (!quit && !moved) {
        const int turn = turns.next(streaming, wantKey);
        if (turn < 0) break;
        if (!turn) continue;
        const double start = turns.at;
        cap.render();
        if (rate() != applied) { applied = rate(); encoder->setBitrate(applied); }
        const bool key = wantKey.exchange(false);
        if (!encoder->encode(key, turns.capture, [&](const uint8_t* d, size_t n, bool isKey, double capMs) {
          engine.sendVideo(d, n, isKey, capMs, start * 1000, turns.again);
        })) { setInfo([](Info& i) { i.error = "hevc-encode-failed"; }); break; }
        turns.went(key);
        total += nowMs()-start; ++count;
        if (start-statsAt >= 1000) {
          double ms = total / count, rate = count * 1000.0 / (start-statsAt);
          engine.setEncoderStats(ms, cap.width(), cap.height(), opts.fps);
          setInfo([&](Info& i) { i.encodeMs=ms; i.fps=rate; });
          total=0; count=0; statsAt=start;
        }
      }
      encoder.reset(); cap.close(); if (!quit) Sleep(50);
    }
    cap.close(); CoUninitialize();
  }
};

HostPipeline::HostPipeline(Engine& engine) : impl_(new Impl(engine)) {}
HostPipeline::~HostPipeline() { stop(); }

void HostPipeline::start(const Options& options) {
  stop();
  impl_->opts = options;
  impl_->quit = false;
  impl_->work.set(impl_->streaming);
  impl_->info = Info{};
  impl_->thread = std::thread([this] { impl_->run(); });
  if (options.audio) {
    Engine* engine = &impl_->engine;
    impl_->audio.reset(new AudioCapture([engine](int pair, int channels, const uint8_t* d, size_t n, double ts) { engine->sendAudio(pair, channels, d, n, ts); },
                                        [engine](const uint8_t* d, size_t n, double ts) { engine->sendOpus(d, n, ts); },
                                        [engine] { return engine->audioWanted(); }, 256,
                                        [engine](const sound::Source& s) { engine->setSound(s); }));
    impl_->audio->start();
  } else {
    impl_->engine.setSound(sound::Source::of(sound::Source::State::Off));
  }
}

void HostPipeline::show(const RECT& monitor) {
  {
    std::lock_guard<std::mutex> l(impl_->mu);
    impl_->opts.monitor = monitor;
  }
  impl_->moved = true;
}

void HostPipeline::stop() {
  impl_->quit = true;
  impl_->work.set(false);
  if (impl_->thread.joinable()) impl_->thread.join();
  impl_->audio.reset();
}

void HostPipeline::setStreaming(bool on) {
  impl_->streaming = on;
  impl_->work.set(on);
  if (on) impl_->wantKey = true;
}

void HostPipeline::keyframe() { impl_->wantKey = true; }

void HostPipeline::setBitrate(double bps) { impl_->bitrate = bps; }

HostPipeline::Info HostPipeline::info() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  Info result = impl_->info;
  if (impl_->audio) result.sound = impl_->audio->info();
  else result.sound.source.state = sound::Source::State::Off;
  return result;
}

}  // namespace ss
