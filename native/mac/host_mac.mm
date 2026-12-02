#include "host_mac.h"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMedia/CoreMedia.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <VideoToolbox/VideoToolbox.h>
#include <mach/mach_time.h>

#include "flac_sender.h"
#include "pixel_lossless.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <vector>

#include "clock.h"

namespace ss {

namespace {

double machToMs(uint64_t t) {
  static mach_timebase_info_data_t tb = [] {
    mach_timebase_info_data_t i;
    mach_timebase_info(&i);
    return i;
  }();
  return double(t) * tb.numer / tb.denom / 1e6;
}

/** A mach time (as ScreenCaptureKit's display times) on the engine's clock. */
double machToNowMs(uint64_t t) { return nowMs() - (machToMs(mach_absolute_time()) - machToMs(t)); }

// Request the default output's mix rate and channel count from ScreenCaptureKit.
// It may reject them or return another format. Both cases disable this audio path.
bool outputMixFormat(int& rate, int& channels) {
  AudioObjectPropertyAddress addr = {kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  AudioDeviceID id = kAudioObjectUnknown;
  UInt32 size = sizeof id;
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, &id) != noErr) return false;
  addr = {kAudioDevicePropertyStreamFormat, kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain};
  AudioStreamBasicDescription fmt = {};
  size = sizeof fmt;
  if (AudioObjectGetPropertyData(id, &addr, 0, nullptr, &size, &fmt) != noErr ||
      !std::isfinite(fmt.mSampleRate) || fmt.mSampleRate < 8000 || fmt.mSampleRate > 192000 ||
      std::trunc(fmt.mSampleRate) != fmt.mSampleRate || fmt.mChannelsPerFrame < 1 || fmt.mChannelsPerFrame > 2) return false;
  rate = int(fmt.mSampleRate);
  channels = int(fmt.mChannelsPerFrame);
  // ScreenCaptureKit's documented audio capture rates.
  return rate == 8000 || rate == 16000 || rate == 24000 || rate == 48000;
}

std::pair<int, int> pixelSize(CGDirectDisplayID id) {
  CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
  if (!mode) return {int(CGDisplayPixelsWide(id)), int(CGDisplayPixelsHigh(id))};
  std::pair<int, int> s{int(CGDisplayModeGetPixelWidth(mode)), int(CGDisplayModeGetPixelHeight(mode))};
  CGDisplayModeRelease(mode);
  return s;
}



}  // namespace

std::vector<MacDisplay> listDisplays() {
  CGDirectDisplayID ids[16];
  uint32_t count = 0;
  CGGetActiveDisplayList(16, ids, &count);
  std::vector<MacDisplay> out;
  for (uint32_t i = 0; i < count; i++) {
    auto [w, h] = pixelSize(ids[i]);
    bool main = ids[i] == CGMainDisplayID();
    std::string name = std::to_string(i + 1) + ". képernyő (" + std::to_string(w) + "×" + std::to_string(h) + ")" + (main ? " – fő" : "");
    out.push_back({ids[i], name, w, h});
  }
  std::stable_sort(out.begin(), out.end(), [](const MacDisplay& a, const MacDisplay& b) { return a.id == CGMainDisplayID() && b.id != CGMainDisplayID(); });
  return out;
}

}  // namespace ss

/* ------------------------------------------------ ScreenCaptureKit output → the pipeline */

namespace ss {
struct MacHostImplBase {
  virtual ~MacHostImplBase() = default;
  virtual void onVideo(CMSampleBufferRef sample) = 0;
  virtual void onAudio(CMSampleBufferRef sample) = 0;
  virtual void onStopped(NSError* error) = 0;
};
}  // namespace ss

@interface SSStreamOutput : NSObject <SCStreamOutput, SCStreamDelegate>
@property(nonatomic) std::weak_ptr<ss::MacHostImplBase> owner;
@end

@implementation SSStreamOutput
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
  auto o = self.owner.lock();
  if (!o || !CMSampleBufferIsValid(sample)) return;
  if (type == SCStreamOutputTypeScreen) o->onVideo(sample);
  else o->onAudio(sample);
}
- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
  auto o = self.owner.lock();
  if (o) o->onStopped(error);
}
@end

namespace ss {

struct MacHost::Impl : MacHostImplBase, std::enable_shared_from_this<MacHost::Impl> {
  Engine& engine;
  Options opts;
  dispatch_queue_t videoQueue = dispatch_queue_create("ss.video", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  dispatch_queue_t audioQueue = dispatch_queue_create("ss.audio", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  SCStream* stream = nil;
  SSStreamOutput* output = nil;
  dispatch_source_t timer = nil;
  std::atomic<bool> streaming{false}, wantKey{true}, running{false};
  int restarts = 0;
  double restartsSince = 0;
  std::atomic<double> bitrate{20e6};
  double nextSend = 0;
  // on the video queue
  CVPixelBufferRef lastImage = nullptr;
  bool pendingImage = false;
  double pendingCapture = 0;
  size_t captureWidth = 0, captureHeight = 0;
  double lastEncode = -1e9, lastKey = -1e9, interval = 1000.0 / 60;
  int64_t lastPts = 0;
  int encoded = 0;
  double encSum = 0, statsAt = 0;
  // sound
  std::vector<float> pending, raw;
  int captureRate = 0, captureChannels = 0;
  double nextSourceTs = -1;
  double pendingTs = -1;
  std::unique_ptr<FlacSender> flac; // the sound: lossless (FLAC, our own encoder)
  mutable std::mutex mu;
  Info info;

  explicit Impl(Engine& e) : engine(e) {}
  ~Impl() override {
    if (lastImage) CVPixelBufferRelease(lastImage);
  }

  void setInfo(const std::function<void(Info&)>& fn) {
    std::lock_guard<std::mutex> l(mu);
    fn(info);
  }

  void start(const Options& o) {
    opts = o;
    interval = 1000.0 / o.fps;
    running = true;
    auto self = shared_from_this();
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                               onScreenWindowsOnly:YES
                                                 completionHandler:^(SCShareableContent* content, NSError* error) {
                                                   if (!self->running) return;
                                                   if (!content && error.code != -3801 && self->restarts > 0) // (starting again: a locked screen has none yet)
                                                     return dispatch_async(self->videoQueue, ^{ self->retry(); });
                                                   if (!content) return self->fail(error.code == -3801 ? "permission" : "no-screen-access");
                                                   // on the video queue, as stop() is
                                                   dispatch_async(self->videoQueue, ^{
                                                     if (self->running) self->open(content);
                                                   });
                                                 }];
  }

  void fail(const std::string& why) {
    setInfo([&](Info& i) { i.error = why; });
  }

  void open(SCShareableContent* content) {
    CGDirectDisplayID wanted = opts.display ? opts.display : CGMainDisplayID();
    SCDisplay* display = nil;
    for (SCDisplay* d in content.displays)
      if (d.displayID == wanted) display = d;
    if (!display) return restarts > 0 ? retry() : fail("display-not-found"); // (asleep, being reconnected: it comes back)
    auto [srcW, srcH] = pixelSize(display.displayID);
    double scale = 1;
    if (opts.maxWidth > 0 && opts.maxHeight > 0) {
      bool landscape = srcW >= srcH;
      double mw = landscape ? opts.maxWidth : opts.maxHeight, mh = landscape ? opts.maxHeight : opts.maxWidth;
      scale = std::max({1.0, srcW / mw, srcH / mh});
    }
    int w = std::max(1, int(srcW / scale)), h = std::max(1, int(srcH / scale));
    if (uint64_t(w) * h * 4 > 64u * 1024 * 1024) return fail("lossless-frame-too-large");
    setInfo([](Info& i) { i.hardware = false; i.encoder = "SLP1 · BGRA8 sRGB SDR"; });
    SCStreamConfiguration* cfg = [SCStreamConfiguration new];
    captureWidth = size_t(w);
    captureHeight = size_t(h);
    cfg.width = captureWidth;
    cfg.height = captureHeight;
    // a bit under the frame time, so that a screen frame that comes a hair early (timing jitter) is
    // not left out – that would be a gap, and the next image a frame late
    cfg.minimumFrameInterval = CMTimeMake(9, opts.fps * 10);
    cfg.pixelFormat = kCVPixelFormatType_32BGRA;
    cfg.colorSpaceName = kCGColorSpaceSRGB;
    cfg.showsCursor = YES;
    cfg.queueDepth = 3;
    bool audio = false;
    if (@available(macOS 13.0, *)) {
      if (opts.audio && outputMixFormat(captureRate, captureChannels)) {
        cfg.capturesAudio = YES;
        cfg.excludesCurrentProcessAudio = YES;
        cfg.sampleRate = captureRate;
        cfg.channelCount = captureChannels;
        audio = true;
      }
    }
    output = [SSStreamOutput new];
    output.owner = shared_from_this();
    SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
    stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:output];
    NSError* err = nil;
    if (![stream addStreamOutput:output type:SCStreamOutputTypeScreen sampleHandlerQueue:videoQueue error:&err]) return fail("capture-failed");
    if (audio) {
      if (@available(macOS 13.0, *)) audio = [stream addStreamOutput:output type:SCStreamOutputTypeAudio sampleHandlerQueue:audioQueue error:&err];
      if (audio) flac.reset(new FlacSender(captureChannels, captureRate));
    }
    setInfo([&](Info& i) {
      i.width = w;
      i.height = h;
      i.audioLayout = audio ? std::to_string(captureRate) + " Hz, " + std::to_string(captureChannels) + " csatorna" : "";
      i.audioNote = opts.audio && !audio ? "A rendszerhang formátuma nem rögzíthető veszteségmentesen." : "";
      i.error.clear(); // (started again after a stop)
    });
    engine.setEncoder("SLP1 RGB lossless", false);
    engine.setEncoderStats(0, w, h, opts.fps);
    auto self = shared_from_this();
    [stream startCaptureWithCompletionHandler:^(NSError* error) {
      if (!error) return;
      if (error.code != -3801 && self->restarts > 0) return dispatch_async(self->videoQueue, ^{ self->retry(); });
      self->fail(error.code == -3801 ? "permission" : "capture-failed");
    }];
    // the screen stands still (ScreenCaptureKit sends no new image): the last one again at its turn – a
    // steady frame rate (the viewers' FPS does not fall to 0; a still picture costs a few hundred bytes a
    // frame), a keyframe asked for goes at once
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, videoQueue);
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 0), uint64_t(interval / 3 * NSEC_PER_MSEC), NSEC_PER_MSEC);
    std::weak_ptr<Impl> weak = self;
    dispatch_source_set_event_handler(timer, ^{
      auto s = weak.lock();
      if (!s || !s->streaming || !s->lastImage) return;
      double since = nowMs() - s->lastEncode;
      if (s->pendingImage || since >= 1000 || s->wantKey) s->encode(s->lastImage, s->pendingCapture);
    });
    dispatch_resume(timer);
  }

  void onVideo(CMSampleBufferRef sample) override {
    if (!running) return;
    CFArrayRef atts = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (!atts || CFArrayGetCount(atts) == 0) return;
    NSDictionary* info = (__bridge NSDictionary*)CFArrayGetValueAtIndex(atts, 0);
    NSNumber* status = info[SCStreamFrameInfoStatus];
    if (!status || status.integerValue != SCFrameStatusComplete) return; // idle / blank frames carry no image
    CVPixelBufferRef image = CMSampleBufferGetImageBuffer(sample);
    if (!image) return;
    if (CVPixelBufferGetPixelFormatType(image) != kCVPixelFormatType_32BGRA ||
        CVPixelBufferGetWidth(image) != captureWidth || CVPixelBufferGetHeight(image) != captureHeight) {
      // The captured format changed. Never reuse an earlier image as a new capture.
      if (lastImage) { CVPixelBufferRelease(lastImage); lastImage = nullptr; }
      pendingImage = false;
      fail("unexpected-capture-raster-or-format");
      return;
    }
    if (streaming && pendingImage) setInfo([](Info& i) { ++i.dropped; });
    NSNumber* shown = info[SCStreamFrameInfoDisplayTime];
    double capture = shown ? machToNowMs(shown.unsignedLongLongValue) : nowMs();
    if (lastImage) CVPixelBufferRelease(lastImage);
    lastImage = CVPixelBufferRetain(image);
    pendingImage = true; pendingCapture = capture;
    if (streaming) encode(image, capture);
  }

  void encode(CVPixelBufferRef image, double capture) {
    const double started = nowMs();
    if (started < nextSend || started - lastEncode < interval * 0.90) return;
    if (CVPixelBufferGetPixelFormatType(image) != kCVPixelFormatType_32BGRA) return;
    if (CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return fail("capture-surface-unavailable");
    auto data = pixel::encode(static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(image)),
                              uint32_t(CVPixelBufferGetWidth(image)), uint32_t(CVPixelBufferGetHeight(image)), CVPixelBufferGetBytesPerRow(image));
    CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    if (data.empty()) { fail("lossless-encode-failed"); return; }
    wantKey = false; pendingImage = false;
    lastEncode = started;
    const double budget = std::max(1e6, bitrate.load());
    nextSend = started + std::max(interval, data.size() * 8000.0 / budget);
    int64_t pts = std::max(lastPts + 1, int64_t(started * 1000));
    lastPts = pts;
    const double encodeMs = nowMs() - started;
    engine.sendLosslessVideo(std::move(data), capture, double(pts));
    stats(encodeMs);
  }

  void stats(double ms) {
    std::lock_guard<std::mutex> l(mu);
    encSum += ms;
    encoded++;
    double now = nowMs();
    if (now - statsAt >= 1000) {
      info.encodeMs = encSum / std::max(1, encoded);
      info.fps = statsAt ? encoded * 1000.0 / (now - statsAt) : 0;
      engine.setEncoderStats(info.encodeMs, info.width, info.height, opts.fps);
      encSum = 0;
      encoded = 0;
      statsAt = now;
    }
  }

  void onAudio(CMSampleBufferRef sample) override {
    if (!flac || !running) return;
    setInfo([](Info& i) { i.audioBuffers++; });
    // float PCM straight from the block: one channel after the other (non-interleaved, as
    // ScreenCaptureKit gives it) or interleaved – the format description says which
    CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sample);
    const AudioStreamBasicDescription* asbd = fmt ? CMAudioFormatDescriptionGetStreamBasicDescription(fmt) : nullptr;
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    if (!asbd || !block || asbd->mFormatID != kAudioFormatLinearPCM || !(asbd->mFormatFlags & kAudioFormatFlagIsFloat) || asbd->mBitsPerChannel != 32 ||
        (asbd->mFormatFlags & kAudioFormatFlagIsBigEndian) || asbd->mSampleRate != captureRate || asbd->mChannelsPerFrame != UInt32(captureChannels)) {
      if (asbd) {
        char note[96];
        snprintf(note, sizeof note, "format %u/%x/%u bit/%.0f Hz", unsigned(asbd->mFormatID), unsigned(asbd->mFormatFlags), unsigned(asbd->mBitsPerChannel), asbd->mSampleRate);
        setInfo([&](Info& i) { i.audioNote = note; });
      }
      return;
    }
    int channels = std::max<int>(1, int(asbd->mChannelsPerFrame));
    bool planar = (asbd->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    CMItemCount count = CMSampleBufferGetNumSamples(sample);
    if (count < 1 || count > captureRate || CMBlockBufferGetDataLength(block) != size_t(count) * channels * sizeof(float)) {
      setInfo([](Info& i) { i.audioNote = "Nem támogatott PCM elrendezés."; });
      return;
    }
    raw.resize(size_t(count) * channels);
    if (raw.empty() || CMBlockBufferCopyDataBytes(block, 0, raw.size() * sizeof(float), raw.data()) != noErr) return;
    size_t frames = raw.size() / size_t(channels);
    CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
    if (!CMTIME_IS_NUMERIC(pts)) return;
    double sourceTs = CMTimeGetSeconds(pts) * 1e6;
    if (nextSourceTs < 0 || std::abs(sourceTs - nextSourceTs) > 1e6 / captureRate) {
      // Timestamp discontinuity. Redundancy must never place a previous
      // block into a gap with an invented timestamp.
      if (!pending.empty()) setInfo([&](Info& i) { i.audioNote = "Megszakadt a rögzítés, kihagyott minták: " + std::to_string(pending.size()); });
      pending.clear();
      flac.reset(new FlacSender(channels, captureRate));
      pendingTs = sourceTs;
    }
    nextSourceTs = sourceTs + frames * 1e6 / captureRate;
    for (size_t i = 0; i < frames; ++i)
      for (int c = 0; c < channels; ++c) pending.push_back(planar ? raw[size_t(c) * frames + i] : raw[i * channels + c]);
    const size_t blockSamples = FlacSender::kPacketFrames * channels;
    size_t at = 0;
    for (; pending.size() - at >= blockSamples; at += blockSamples) {
      flac->send(pending.data() + at, FlacSender::kPacketFrames, [&](int pair, const uint8_t* d, size_t n) {
        engine.sendAudio(pair, channels, d, n, pendingTs);
      });
      setInfo([](Info& i) { i.audioPackets++; });
      pendingTs += FlacSender::kPacketFrames * 1e6 / captureRate;
    }
    pending.erase(pending.begin(), pending.begin() + at);
  }

  void onStopped(NSError* error) override {
    // not allowed (-3801), or stopped by the person from the menu bar (-3817): that is the end
    if (error.code == -3801 || error.code == -3817 || !running) return fail(error.code == -3801 ? "permission" : "capture-stopped");
    auto self = shared_from_this();
    dispatch_async(videoQueue, ^{ self->retry(); });
  }

  /** Stopped by the system (the display changed, slept or woke, the sound's capture failed, the screen is
   *  locked…): the picture and the sound start again in a second – and while that keeps failing, every
   *  5 s until it works: a share never stops for good by itself (before, after the fifth time in a
   *  minute the picture stood still until the share was started again). On the video queue. */
  void retry() {
    if (!running) return;
    double now = nowMs();
    if (now - restartsSince > 60000) {
      restarts = 0;
      restartsSince = now;
    }
    double delay = ++restarts > 5 ? 5 : 1;
    auto self = shared_from_this();
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(delay * NSEC_PER_SEC)), videoQueue, ^{
      if (!self->running) return;
      if (self->timer) dispatch_source_cancel(self->timer);
      self->timer = nil;
      self->stream = nil;
      self->nextSend = 0;
      if (self->lastImage) { CVPixelBufferRelease(self->lastImage); self->lastImage = nullptr; }
      self->pendingImage = false;
      dispatch_sync(self->audioQueue, ^{ // (the sound's encoder is used there)
        self->flac.reset();
        self->pending.clear();
        self->nextSourceTs = self->pendingTs = -1;
      });
      self->wantKey = true;
      self->start(self->opts);
    });
  }

  void stop() {
    running = false;
    streaming = false;
    // on the video queue: whatever runs there finishes first, nothing reaches the engine after
    dispatch_sync(videoQueue, ^{
      if (timer) dispatch_source_cancel(timer);
      timer = nil;
      if (stream) [stream stopCaptureWithCompletionHandler:nil];
      stream = nil;
    });
    dispatch_sync(audioQueue, ^{});
  }
};

MacHost::MacHost(Engine& engine) : impl_(std::make_shared<Impl>(engine)) {}
MacHost::~MacHost() { stop(); }

void MacHost::start(const Options& options) {  // (macOS 12.3+: the app's minimum)
  impl_->restarts = 0; // (a new share: a failure to start is told, not tried again)
  impl_->start(options);
}

void MacHost::stop() { impl_->stop(); }

void MacHost::setStreaming(bool on) {
  impl_->streaming = on;
  if (on) impl_->wantKey = true;
}

void MacHost::keyframe() { impl_->wantKey = true; }
void MacHost::setBitrate(double bps) { impl_->bitrate = bps; }

MacHost::Info MacHost::info() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  return impl_->info;
}

}  // namespace ss
