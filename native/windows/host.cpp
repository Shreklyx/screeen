#include "host.h"

#include <atomic>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

#include "audio.h"
#include "capture.h"
#include "clock.h"
#include "pixel_lossless.h"

namespace ss {

struct HostPipeline::Impl {
  Engine& engine;
  Options opts;
  std::thread thread;
  std::atomic<bool> quit{false}, streaming{false}, wantKey{true};
  std::atomic<double> bitrate{20e6};
  mutable std::mutex mu;
  Info info;
  std::unique_ptr<AudioCapture> audio;

  explicit Impl(Engine& e) : engine(e) {}

  void setInfo(const std::function<void(Info&)>& fn) {
    std::lock_guard<std::mutex> l(mu);
    fn(info);
  }

  void run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    ScreenCapture cap;
    int failures = 0;
    while (!quit) {
      std::string why = cap.open(opts.monitor, opts.maxWidth, opts.maxHeight);
      if (!why.empty()) {
        setInfo([&](Info& i) { i.error = why; });
        if (++failures > 50) break;
        cap.close(); Sleep(200); continue;
      }
      if (uint64_t(cap.width()) * cap.height() > (64u << 20) / 4) {
        setInfo([](Info& i) { i.error = "lossless-frame-too-large"; }); break;
      }
      D3D11_TEXTURE2D_DESC desc{}; cap.frame()->GetDesc(&desc);
      desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.MiscFlags = 0;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Texture2D> staging;
      if (FAILED(cap.device()->CreateTexture2D(&desc, nullptr, &staging))) {
        setInfo([](Info& i) { i.error = "lossless-staging-failed"; }); break;
      }
      failures = 0;
      engine.setEncoder("SLP1 RGB lossless", false);
      engine.setEncoderStats(0, cap.width(), cap.height(), opts.fps);
      const int bits = cap.bitsPerColor();
      setInfo([&](Info& i) {
        i.encoder = "SLP1 RGB lossless"; i.hardware = false; i.width = cap.width(); i.height = cap.height(); i.error.clear();
        i.note = bits > 8 ? std::to_string(bits) + " bites kijelző – a megosztott kép 8 bites" : std::string();
      });
      double interval = 1000.0 / std::max(1, opts.fps), nextAt = 0, last = -1e9, capture = 0, statsAt = nowMs(), total = 0;
      int count = 0; bool have = false, pending = false;
      while (!quit) {
        double t = 0;
        unsigned wait = streaming && have ? unsigned(std::clamp(nextAt - nowMs(), 1.0, 20.0)) : 50;
        int result = cap.acquire(wait, t);
        if (result < 0) break;
        if (result > 0) { have = pending = true; capture = t; }
        double start = nowMs();
        if (!streaming || !have || start < nextAt || (!pending && !wantKey && start-last < 1000)) continue;
        cap.render();
        cap.context()->CopyResource(staging.Get(), cap.frame());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(cap.context()->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) break;
        auto bytes = pixel::encode(static_cast<const uint8_t*>(map.pData), cap.width(), cap.height(), map.RowPitch);
        cap.context()->Unmap(staging.Get(), 0);
        if (bytes.empty()) { setInfo([](Info& i) { i.error = "lossless-encode-failed"; }); break; }
        nextAt = start + std::max(interval, bytes.size() * 8000.0 / std::max(1e6, bitrate.load()));
        engine.sendLosslessVideo(std::move(bytes), pending ? capture : start, start * 1000);
        pending = false; wantKey = false; last = start;
        total += nowMs()-start; ++count;
        if (start-statsAt >= 1000) {
          double ms = total / count, rate = count * 1000.0 / (start-statsAt);
          engine.setEncoderStats(ms, cap.width(), cap.height(), opts.fps);
          setInfo([&](Info& i) { i.encodeMs=ms; i.fps=rate; });
          total=0; count=0; statsAt=start;
        }
      }
      staging.Reset(); cap.close(); if (!quit) Sleep(50);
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
  impl_->info = Info{};
  impl_->thread = std::thread([this] { impl_->run(); });
  if (options.audio) {
    Engine* engine = &impl_->engine;
    impl_->audio.reset(new AudioCapture([engine](int pair, int channels, const uint8_t* d, size_t n, double ts) { engine->sendAudio(pair, channels, d, n, ts); }));
    std::string why = impl_->audio->start();
    std::string layout = why.empty() ? impl_->audio->layout() : "";
    impl_->setInfo([&](Info& i) {
      i.audioLayout = layout;
      i.audioError = why;
    });
    if (!why.empty()) impl_->audio.reset();
  }
}

void HostPipeline::stop() {
  impl_->quit = true;
  if (impl_->thread.joinable()) impl_->thread.join();
  impl_->audio.reset();
}

void HostPipeline::setStreaming(bool on) {
  impl_->streaming = on;
  if (on) impl_->wantKey = true;
}

void HostPipeline::keyframe() { impl_->wantKey = true; }

void HostPipeline::setBitrate(double bps) { impl_->bitrate = bps; }

HostPipeline::Info HostPipeline::info() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  Info result = impl_->info;
  if (impl_->audio) result.audioLayout = impl_->audio->layout();
  return result;
}

}  // namespace ss
