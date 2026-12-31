// Exercise the actual capture timer and delegate with synthetic frames: what becomes of them when the capture stops,
// and which one goes to the encoder, when, and with what time. And what is said of the sound: with synthetic blocks of it.
// This test target compiles the implementation here to see its private state.
// It never requests screen recording or connects to a server.
#include "host_mac.mm"

#include <cstdio>
#include <unistd.h>

namespace ss {
struct MacHostStopTest {
  /** A picture as ScreenCaptureKit hands it over, shown `ago` ms ago. */
  static CMSampleBufferRef sample(OSType format, double ago, size_t w = 64, size_t h = 32) {
    CVPixelBufferRef image = nullptr;
    NSDictionary* surface = @{(__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey : @{}};
    if (CVPixelBufferCreate(kCFAllocatorDefault, w, h, format, (__bridge CFDictionaryRef)surface, &image) != kCVReturnSuccess) return nullptr;
    CMVideoFormatDescriptionRef about = nullptr;
    CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, image, &about);
    CMSampleTimingInfo time = {kCMTimeInvalid, CMTimeMake(1, 60), kCMTimeInvalid};
    CMSampleBufferRef out = nullptr;
    CMSampleBufferCreateReadyWithImageBuffer(kCFAllocatorDefault, image, about, &time, &out);
    CFRelease(about);
    CVPixelBufferRelease(image);
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    const uint64_t shown = mach_absolute_time() - uint64_t(ago * 1e6 * tb.denom / tb.numer);
    auto info = (CFMutableDictionaryRef)CFArrayGetValueAtIndex(CMSampleBufferGetSampleAttachmentsArray(out, true), 0);
    CFDictionarySetValue(info, (__bridge CFStringRef)SCStreamFrameInfoStatus, (__bridge CFNumberRef)@(SCFrameStatusComplete));
    CFDictionarySetValue(info, (__bridge CFStringRef)SCStreamFrameInfoDisplayTime, (__bridge CFNumberRef)@(shown));
    return out;
  }

  static bool stop(bool lossless, NSInteger reason) {
    Engine engine(EngineConfig{}, EngineCallbacks{});
    MacHost host(engine);
    MacHost* shared = &host; // (a block would take a copy of it)
    auto s = host.impl_;
    s->opts.lossless = lossless;
    CMSampleBufferRef picture = sample(s->pixelFormat(), 0);
    if (!picture) return false;
    NSError* error = [NSError errorWithDomain:@"test" code:reason userInfo:nil];
    __block bool watched = false;
    // Deliver stop on the video queue itself. A synchronous drain here would deadlock.
    dispatch_sync(s->videoQueue, ^{
      s->running = true;
      s->captureWidth = 64;
      s->captureHeight = 32;
      s->lastImage = CVPixelBufferRetain(CMSampleBufferGetImageBuffer(picture));
      s->pacer.came(nowMs()); // (and one waits for its turn)
      s->startTimer();
      shared->setStreaming(true);
      watched = AtWork::now == 1; // (somebody watches: macOS must not)
      s->onVideo(picture); // one more is on its way to this queue
      s->onStopped(error);
      s->onStopped(error); // duplicate stop notifications are harmless
    });
    CFRelease(picture);
    for (int i = 0; i < 3; i++) dispatch_sync(s->videoQueue, ^{});
    const int atWork = AtWork::now; // (over: macOS may doze the app off again)
    host.setStreaming(true); // late viewer
    host.keyframe();
    dispatch_sync(s->videoQueue, ^{});
    const auto info = host.info();
    return watched && !atWork && AtWork::now == 0 && info.ended && info.error == (reason == SCStreamErrorUserDeclined ? "permission" : "capture-stopped") &&
           !s->running && !s->streaming && !s->timer && !s->pacer.fresh() && !s->lastImage && !s->fresh &&
           !s->encoder && s->encoded == 0;
  }

  using Went = MacHost::Impl::Going;
  /** The real thing, but the encoder only notes what it gets. */
  struct Watched : MacHost::Impl {
    using MacHost::Impl::Impl;
    std::vector<Went> went; // on the video queue
    double encode(const Went& picture) override {
      went.push_back(picture);
      return 0;
    }
    std::vector<Went> seen() {
      __block std::vector<Went> out;
      dispatch_sync(videoQueue, ^{ out = went; });
      return out;
    }
    uint64_t dropped() {
      std::lock_guard<std::mutex> l(mu);
      return info.dropped;
    }
    void give(CMSampleBufferRef picture) { dispatch_sync(captureQueue, ^{ onVideo(picture); }); }
  };
#define EXPECT(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); ok = false; } } while (0)

  static bool pace() {
    bool ok = true;
    Engine engine(EngineConfig{}, EngineCallbacks{});
    auto s = std::make_shared<Watched>(engine);
    auto picture = [&](double ago) { return sample(s->pixelFormat(), ago); };
    dispatch_sync(s->videoQueue, ^{
      s->running = true;
      s->captureWidth = 64;
      s->captureHeight = 32;
      s->pacer.setSharpen(0); // (the same one again is looked at below)
      s->startTimer();
    });

    // nobody watches: nothing goes, the newest picture is kept
    CMSampleBufferRef first = picture(400);
    s->give(first);
    usleep(30000);
    EXPECT(s->seen().empty());
    // somebody comes: it goes at once – shown now, not when it was captured
    s->streaming = true;
    s->wantKey = true;
    s->nudge();
    auto seen = s->seen();
    EXPECT(seen.size() == 1 && seen[0].image == CMSampleBufferGetImageBuffer(first) && seen[0].capture == seen[0].started && seen[0].key);

    // three come while the encoder is busy: the newest one goes, with its own time, the other two never
    usleep(40000);
    CMSampleBufferRef three[3] = {picture(9), picture(6), picture(3)};
    dispatch_semaphore_t busy = dispatch_semaphore_create(0);
    dispatch_async(s->videoQueue, ^{ dispatch_semaphore_wait(busy, DISPATCH_TIME_FOREVER); });
    const double given = nowMs();
    for (auto p : three) s->give(p); // (and the capture never waits for the encoder: this would stand still)
    dispatch_semaphore_signal(busy);
    seen = s->seen();
    for (int i = 0; i < 3; i++) seen = s->seen();
    EXPECT(seen.size() == 2 && seen[1].image == CMSampleBufferGetImageBuffer(three[2]));
    EXPECT(seen.size() == 2 && seen[1].capture > given - 100 && seen[1].capture < seen[1].started && !seen[1].again);
    EXPECT(s->dropped() == 2);

    // the screen stands still: the same one again after a second, as the screen shows it now. (With the time of its
    // capture the viewer takes it for a queue a second long, and the sharer cuts the bitrate to the least there is)
    usleep(300000);
    EXPECT(s->seen().size() == 2);
    usleep(900000);
    seen = s->seen();
    EXPECT(seen.size() == 3 && seen[2].image == seen[1].image && seen[2].capture == seen[2].started && seen[2].again);
    EXPECT(seen.size() == 3 && seen[2].started - seen[1].started > 900);
    // a keyframe asked for meanwhile: at once
    usleep(100000);
    s->wantKey = true;
    s->nudge();
    seen = s->seen();
    EXPECT(seen.size() == 4 && seen[3].key && !seen[2].key && !s->wantKey);
    // nobody watches any more
    s->streaming = false;
    usleep(1200000);
    EXPECT(s->seen().size() == 4);

    // the screen stands still after a change: the same one at the full pace until it is sharp
    dispatch_sync(s->videoQueue, ^{ s->went.clear(); s->pacer.setSharpen(20); });
    s->streaming = true;
    CMSampleBufferRef page = picture(0);
    s->give(page);
    usleep(700000);
    seen = s->seen();
    std::printf("a still picture, 20 turns to get it sharp: it went %zu times\n", seen.size());
    EXPECT(seen.size() >= 5 && seen.size() <= 22); // (it takes its turns by the clock: a slow computer leaves some out)
    for (size_t i = 1; i < seen.size(); i++) EXPECT(seen[i].image == CMSampleBufferGetImageBuffer(page) && seen[i].capture == seen[i].started && seen[i].again && !seen[i].key);
    const size_t shown = seen.size();

    // a picture of another size is never sent as one of this
    CMSampleBufferRef other = sample(s->pixelFormat(), 0, 128, 64);
    s->give(other);
    for (int i = 0; i < 3; i++) seen = s->seen();
    EXPECT(seen.size() == shown && s->info.error == "unexpected-capture-raster-or-format");

    // a frame the encoder leaves out (no sample comes with it) asks for nothing; one that went wrong asks for a keyframe
    s->wantKey = false;
    MacHost::Impl::encodedFrame(s.get(), new MacHost::Impl::FrameContext{0, 0}, noErr, kVTEncodeInfo_FrameDropped, nullptr);
    EXPECT(!s->wantKey);
    MacHost::Impl::encodedFrame(s.get(), new MacHost::Impl::FrameContext{0, 0}, noErr, 0, nullptr);
    EXPECT(s->wantKey);
    s->wantKey = false;
    MacHost::Impl::encodedFrame(s.get(), new MacHost::Impl::FrameContext{0, 0}, kVTVideoEncoderMalfunctionErr, kVTEncodeInfo_FrameDropped, nullptr);
    EXPECT(s->wantKey);

    s->stop();
    EXPECT(!s->lastImage && !s->fresh && !s->timer);
    for (auto p : {first, three[0], three[1], three[2], page, other}) CFRelease(p);
    return ok;
  }

  /** A block of sound as ScreenCaptureKit hands it over: 20 ms, one channel after the other. */
  static CMSampleBufferRef block(double at, float level, int rate = 48000, int channels = 2, int bits = 32, size_t bytes = 0) {
    AudioStreamBasicDescription f = {};
    f.mSampleRate = rate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = (bits == 32 ? kAudioFormatFlagIsFloat : kAudioFormatFlagIsSignedInteger) | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
    f.mChannelsPerFrame = UInt32(channels);
    f.mBitsPerChannel = UInt32(bits);
    f.mBytesPerFrame = f.mBytesPerPacket = UInt32(bits / 8);
    f.mFramesPerPacket = 1;
    CMAudioFormatDescriptionRef about = nullptr;
    if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &f, 0, nullptr, 0, nullptr, nullptr, &about) != noErr) return nullptr;
    const CMItemCount frames = rate / 50;
    const size_t n = bytes ? bytes : size_t(frames) * size_t(channels) * size_t(bits / 8);
    CMBlockBufferRef data = nullptr;
    CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, n, kCFAllocatorDefault, nullptr, 0, n, kCMBlockBufferAssureMemoryNowFlag, &data);
    std::vector<float> v(n / 4 + 1);
    for (size_t i = 0; i < v.size(); i++) v[i] = i % 2 ? level : -level;
    CMBlockBufferReplaceDataBytes(v.data(), data, 0, n);
    CMSampleBufferRef out = nullptr;
    CMAudioSampleBufferCreateReadyWithPacketDescriptions(kCFAllocatorDefault, data, about, frames, CMTimeMakeWithSeconds(at / 1000, 1000000), nullptr, &out);
    CFRelease(about);
    CFRelease(data);
    return out;
  }

  /** What this Mac says of its sound, from the capture's start to its end. */
  static bool sound() {
    bool ok = true;
    using State = sound::Source::State;
    Engine engine(EngineConfig{}, EngineCallbacks{});
    auto s = std::make_shared<Watched>(engine);
    auto now = [&] {
      __block MacHost::Info out;
      dispatch_sync(s->audioQueue, ^{
        std::lock_guard<std::mutex> l(s->mu);
        out = s->info;
      });
      return out;
    };
    auto until = [&](double ms, State wanted) {
      const double end = nowMs() + ms;
      while (nowMs() < end && now().sound.state != wanted) usleep(10000);
      return now().sound.state == wanted;
    };
    double at = 5000; // (the capture's own clock)
    // `ms` of sound, in real time
    auto play = [&](double ms, float level) {
      for (const double end = nowMs() + ms; nowMs() < end; at += 20, usleep(18000)) {
        CMSampleBufferRef b = block(at, level);
        dispatch_sync(s->audioQueue, ^{ s->onAudio(b); });
        CFRelease(b);
      }
    };
    auto one = [&](CMSampleBufferRef b) {
      dispatch_sync(s->audioQueue, ^{ s->onAudio(b); });
      CFRelease(b);
    };
    s->running = true;
    s->opts.audio = true;
    s->tellSound(sound::Source::of(State::Starting));
    EXPECT(now().sound.state == State::Starting);
    dispatch_sync(s->audioQueue, ^{
      s->flac.reset(new FlacSender(2, 48000));
      s->opus.reset(new OpusSender(2, 120, opus_audio::kDefaultKbps, 48000));
      s->watchSound();
    });
    // it runs, and the system hands nothing over: not called silent, and no fault
    EXPECT(now().sound.state == State::Starting && until(3500, State::Listening));
    play(100, 0);
    EXPECT(now().sound.state == State::Silent);
    play(60, 0.25f);
    EXPECT(now().sound.state == State::On && now().audioMissing == 0);
    at += 100; // (a hole: what waited for its packet is lost, and counted)
    play(60, 0.25f);
    EXPECT(now().sound.state == State::On && now().audioMissing <= 60);
    one(block(at, 0.25f, 48000, 2, 16)); // (whole numbers: we have none of that kind)
    EXPECT((now().sound == sound::Source::failed({"format", "48000 Hz, 2 csatorna, 16 bit"})) && !now().audioNote.empty());
    one(block(at, 0.25f, 48000, 2, 32, 960 * 4)); // (one channel is missing)
    EXPECT((now().sound == sound::Source::failed({"format", "960/3840"})));
    play(60, 0.25f);
    EXPECT(now().sound.state == State::On);
    one(block(at += 40, 0.25f, 44100, 1)); // (another format goes on as it is)
    EXPECT(now().sound.state == State::On && now().audioLayout == "44100 Hz, 1 csatorna");
    EXPECT(until(3500, State::Listening)); // (nothing more comes)
    // opened again: from the beginning
    dispatch_sync(s->audioQueue, ^{ s->watchSound(); });
    EXPECT(until(1000, State::Starting));
    // the picture did not start: neither does the sound
    s->failStart("hevc-hardware-encoder-unavailable");
    EXPECT((now().sound == sound::Source::failed({"picture", ""})));
    s->failStart("no-screen-access");
    EXPECT((now().sound == sound::Source::failed({"permission", ""})));
    s->stop();
    s->tellSound(sound::Source::of(State::On)); // (the engine may be gone by now)
    EXPECT(now().sound.state == State::Failed && !s->soundTimer);

    // stopped by the system, or in its menu
    for (NSInteger reason : {SCStreamErrorUserStopped, SCStreamErrorUserDeclined}) {
      auto h = std::make_shared<Watched>(engine);
      h->running = true;
      h->opts.audio = true;
      dispatch_sync(h->audioQueue, ^{ h->watchSound(); });
      h->onStopped([NSError errorWithDomain:@"test" code:reason userInfo:nil]);
      dispatch_sync(h->videoQueue, ^{});
      const sound::Source said = h->info.sound;
      EXPECT(reason == SCStreamErrorUserDeclined ? said == sound::Source::failed({"permission", ""}) : said.state == State::Off);
      EXPECT(!h->soundTimer);
      h->stop();
    }
    if (ok) std::printf("the sharing Mac's sound: every state said as it is\n");
    return ok;
  }
#undef EXPECT
};
}  // namespace ss

int main() {
  @autoreleasepool {
    for (bool lossless : {false, true})
      for (NSInteger reason : {SCStreamErrorUserStopped, SCStreamErrorUserDeclined})
        if (!ss::MacHostStopTest::stop(lossless, reason)) {
          std::printf("FAILED: the stop, lossless %d, reason %ld\n", lossless, long(reason));
          return 1;
        }
    const bool sound = ss::MacHostStopTest::sound();
    return ss::MacHostStopTest::pace() && sound ? 0 : 1;
  }
}
