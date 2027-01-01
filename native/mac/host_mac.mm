#include "host_mac.h"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <VideoToolbox/VideoToolbox.h>
#include <mach/mach_time.h>

#include "at_work.h"
#include "flac_sender.h"
#include "frame_pacer.h"
#include "opus_audio.h"
#include "hevc_annexb.h"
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

std::pair<int, int> pixelSize(CGDirectDisplayID id) {
  CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
  if (!mode) return {int(CGDisplayPixelsWide(id)), int(CGDisplayPixelsHigh(id))};
  std::pair<int, int> s{int(CGDisplayModeGetPixelWidth(mode)), int(CGDisplayModeGetPixelHeight(mode))};
  CGDisplayModeRelease(mode);
  return s;
}

/** How many pictures a second the screen shows (0: it does not say). */
double refreshRate(CGDirectDisplayID id) {
  CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
  if (!mode) return 0;
  const double hz = CGDisplayModeGetRefreshRate(mode);
  CGDisplayModeRelease(mode);
  return std::isfinite(hz) ? hz : 0;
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

@interface SSStreamOutput : NSObject <SCStreamOutput, SCStreamDelegate> {
 @public
  std::atomic<bool> over; // (its stream was given up: what still comes of it is not looked at)
}
@property(nonatomic) std::weak_ptr<ss::MacHostImplBase> owner;
@end

@implementation SSStreamOutput
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
  auto o = self.owner.lock();
  if (!o || over || !CMSampleBufferIsValid(sample)) return;
  if (type == SCStreamOutputTypeScreen) o->onVideo(sample);
  else o->onAudio(sample);
}
- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
  auto o = self.owner.lock();
  if (o && !over) o->onStopped(error);
}
@end

namespace ss {

struct MacHost::Impl : MacHostImplBase, std::enable_shared_from_this<MacHost::Impl> {
  Engine& engine;
  Options opts;
  dispatch_queue_t captureQueue = dispatch_queue_create("ss.capture", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  dispatch_queue_t videoQueue = dispatch_queue_create("ss.video", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  dispatch_queue_t audioQueue = dispatch_queue_create("ss.audio", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  SCStream* stream = nil;
  SSStreamOutput* output = nil;
  dispatch_source_t timer = nil;
  std::atomic<bool> streaming{false}, wantKey{true}, running{false};
  AtWork work; // (while somebody watches)
  bool disposed = false; // videoQueue only, the owner may release engine after stop()
  int restarts = 0;
  double restartsSince = 0;
  std::atomic<int> opening{0}; // (which start the system's answer belongs to: only the last one opens a stream)
  std::atomic<double> bitrate{20e6};
  // the newest picture of the screen, from the capture's queue to the video queue: never a line of them – while the
  // encoder works the next one waits here, and a newer one takes its place
  std::mutex freshMu;
  CVPixelBufferRef fresh = nullptr;
  double freshCapture = 0, freshCame = 0;
  // on the video queue
  VTCompressionSessionRef encoder = nullptr;
  double appliedBitrate = 0;
  bool lowLatency = false; // the encoder runs in VideoToolbox's low-latency rate control
  FramePacer pacer;        // when a picture goes to the encoder
  CVPixelBufferRef lastImage = nullptr;
  double lastCapture = 0; // when the screen showed it
  size_t captureWidth = 0, captureHeight = 0;
  int64_t lastPts = 0;
  double encoderTime = 0; // the encoder's own clock, in µs (see encode)
  int encoded = 0;
  double encSum = 0, statsAt = 0;
  // sound
  std::vector<float> pending, raw;
  int captureRate = 48000, captureChannels = 2; // (as asked for; what comes in another format is sent in that)
  double nextSourceTs = -1;
  double pendingTs = -1;
  std::unique_ptr<FlacSender> flac; // the sound: lossless (FLAC, our own encoder)
  std::unique_ptr<OpusSender> opus; // … and/or Opus for gaming sessions' viewers (common/opus_audio.h)
  bool flacOn = false, opusOn = false; // (made only while a viewer takes it; started afresh when it was not)
  // what can be said of it (audioQueue)
  static constexpr int64_t kSoundLookMs = 500;
  sound::Blocks blocks;
  dispatch_source_t soundTimer = nil;
  mutable std::mutex mu;
  Info info;

  explicit Impl(Engine& e) : engine(e) {}
  ~Impl() override {
    closeEncoder();
    if (lastImage) CVPixelBufferRelease(lastImage);
    if (fresh) CVPixelBufferRelease(fresh);
  }

  void setInfo(const std::function<void(Info&)>& fn) {
    std::lock_guard<std::mutex> l(mu);
    fn(info);
  }

  /** What this Mac's sound does, for its own window and for the viewers (on audioQueue; the owner may release the engine
   *  after stop()). */
  void saySound(const sound::Source& now) {
    if (!running) return;
    {
      std::lock_guard<std::mutex> l(mu);
      if (info.sound == now) return;
      info.sound = now;
    }
    engine.setSound(now);
  }
  void tellSound(const sound::Source now) { // (by value: a block keeps only the address of what is passed by reference)
    auto self = shared_from_this();
    dispatch_async(audioQueue, ^{ self->saySound(now); });
  }

  /** The stream that is being opened now carries the sound: from here on its blocks say how it does (audioQueue). Whether
   *  ScreenCaptureKit hands any over while nothing plays, Apple does not say: without one the sound is only „listening”. */
  void watchSound() {
    unwatchSound();
    blocks.open(sound::nowMs());
    std::weak_ptr<Impl> self = shared_from_this();
    soundTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, audioQueue);
    dispatch_source_set_timer(soundTimer, DISPATCH_TIME_NOW, uint64_t(kSoundLookMs) * NSEC_PER_MSEC, 50 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(soundTimer, ^{
      if (auto me = self.lock()) me->saySound(me->blocks.at(sound::nowMs()));
    });
    dispatch_resume(soundTimer);
  }
  void unwatchSound() {
    if (soundTimer) dispatch_source_cancel(soundTimer);
    soundTimer = nil;
  }

  void start(const Options& o) {
    opts = o;
    if (!running) return; // a pending retry cannot restart a stopped capture
    tellSound(sound::Source::of(o.audio ? sound::Source::State::Starting : sound::Source::State::Off));
    auto self = shared_from_this();
    const int mine = ++opening;
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                               onScreenWindowsOnly:YES
                                                 completionHandler:^(SCShareableContent* content, NSError* error) {
                                                   if (!self->running || mine != self->opening) return;
                                                   if (!content && self->terminalError(error)) return;
                                                   if (!content && self->restarts > 0) // (starting again: a locked screen has none yet)
                                                     return dispatch_async(self->videoQueue, ^{ self->retry(); });
                                                   if (!content) return self->failStart("no-screen-access");
                                                   // on the video queue, as stop() is
                                                   dispatch_async(self->videoQueue, ^{
                                                     if (self->running && mine == self->opening) self->open(content);
                                                   });
                                                 }];
  }

  void fail(const std::string& why) {
    setInfo([&](Info& i) { i.error = why; });
  }
  /** The capture itself did not start: then there is no sound either (it comes with the picture). */
  void failStart(const std::string& why) {
    fail(why);
    if (!opts.audio) return;
    auto self = shared_from_this();
    const sound::Source none = sound::Source::failed({why == "no-screen-access" ? "permission" : "picture", ""});
    dispatch_async(audioQueue, ^{
      self->unwatchSound();
      self->saySound(none);
    });
  }

  struct FrameContext { double capture, pts; bool again = false; };
  static void encodedFrame(void* ref, void* source, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
    auto* self = static_cast<Impl*>(ref);
    std::unique_ptr<FrameContext> context(static_cast<FrameContext*>(source));
    // left out by the encoder (no sample comes with it): never a reference, the stream goes on without it. A keyframe
    // for it would make the rate overshoot more, the next picture be left out for that, and so on without end
    if (status == noErr && (flags & kVTEncodeInfo_FrameDropped)) return;
    if (!context || status != noErr || !sample) { self->wantKey = true; return; }
    auto* attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    bool key = attachments && CFArrayGetCount(attachments) && !CFDictionaryContainsKey((CFDictionaryRef)CFArrayGetValueAtIndex(attachments,0), kCMSampleAttachmentKey_NotSync);
    auto fmt = CMSampleBufferGetFormatDescription(sample);
    size_t count = 0, n = 0; int header = 0; const uint8_t* ps = nullptr;
    if (!fmt || CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt,0,&ps,&n,&count,&header) != noErr || header != 4) { self->wantKey = true; return; }
    std::vector<uint8_t> out;
    if (key) {
      for (size_t i=0; i<count; ++i) {
        if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt,i,&ps,&n,nullptr,nullptr) != noErr || n > hevc::maxAccessUnit-out.size()-4) { self->wantKey = true; return; }
        hevc::appendAnnexB(out,ps,n);
      }
    }
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    size_t size = block ? CMBlockBufferGetDataLength(block) : 0;
    if (!size || size > hevc::maxAccessUnit - out.size()) { self->wantKey = true; return; }
    std::vector<uint8_t> bytes(size);
    if (CMBlockBufferCopyDataBytes(block,0,size,bytes.data()) != noErr) { self->wantKey = true; return; }
    for (size_t i=0; i<size;) {
      if (size-i<4) { self->wantKey = true; return; }
      size_t len=(size_t(bytes[i])<<24)|(size_t(bytes[i+1])<<16)|(size_t(bytes[i+2])<<8)|bytes[i+3]; i+=4;
      if (!len || len>size-i) { self->wantKey = true; return; }
      hevc::appendAnnexB(out,bytes.data()+i,len); i+=len;
    }
    if (self->running && self->streaming) self->engine.sendVideo(out.data(),out.size(),key,context->capture,context->pts,context->again);
  }
  void closeEncoder() {
    if (!encoder) return;
    VTCompressionSessionCompleteFrames(encoder,kCMTimeInvalid);
    VTCompressionSessionInvalidate(encoder); CFRelease(encoder); encoder=nullptr;
  }
  bool updateEncoderRate() {
    double bps=std::clamp(bitrate.load(),1e6,800e6);
    if (appliedBitrate == bps) return true;
    if (VTSessionSetProperty(encoder,kVTCompressionPropertyKey_AverageBitRate,(__bridge CFNumberRef)@(int64_t(bps)))!=noErr) return false;
    // the hard cap is best effort (not every encoder takes it), with room for a keyframe: 1.5× the average over a second
    VTSessionSetProperty(encoder,kVTCompressionPropertyKey_DataRateLimits,(__bridge CFArrayRef)@[@(int64_t(bps/8*1.5)),@1]);
    appliedBitrate=bps; return true;
  }
  OSType pixelFormat() const {
    if (opts.lossless) return kCVPixelFormatType_32BGRA;
    return opts.hdr ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
  }
  const char* encoderName() const {
    if (opts.lossless) return "SLP1 · BGRA8 sRGB SDR";
    if (opts.hdr) return lowLatency ? "VideoToolbox HEVC Main10 / PQ (experimental) · low latency" : "VideoToolbox HEVC Main10 / PQ (experimental)";
    return lowLatency ? "VideoToolbox HEVC Main / NV12 · low latency" : "VideoToolbox HEVC Main / NV12";
  }
  /** The HEVC session: the usual real-time one. VideoToolbox's low-latency rate control is the slower one for HEVC
   *  (measured on an M4: 8 ms a picture against 5.7 in 1080p; in 4K 20 against 11, more than a frame's time at
   *  60 FPS), and on a slow line it leaves pictures out and lets a sudden change grow bigger. SS_VT_LOW_LATENCY=1
   *  opens it where this Mac has it, to compare. */
  bool openEncoder(int w,int h) {
    if (getenv("SS_VT_LOW_LATENCY") && openEncoder(w,h,true)) return true;
    return openEncoder(w,h,false);
  }
  bool openEncoder(int w,int h,bool fast) {
    closeEncoder(); appliedBitrate=0; lowLatency=false;
    NSMutableDictionary* spec=[@{(__bridge NSString*)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder:@YES} mutableCopy];
    if (fast) spec[(__bridge NSString*)kVTVideoEncoderSpecification_EnableLowLatencyRateControl]=@YES;
    NSDictionary* attrs=@{(__bridge NSString*)kCVPixelBufferPixelFormatTypeKey:@(pixelFormat()), (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey:@{}, (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey:@YES};
    if (VTCompressionSessionCreate(nullptr,w,h,kCMVideoCodecType_HEVC,(__bridge CFDictionaryRef)spec,(__bridge CFDictionaryRef)attrs,nullptr,encodedFrame,this,&encoder)!=noErr) { encoder=nullptr; return false; }
    // no frame held back in the encoder (best effort: an encoder that does not take it keeps its own)
    VTSessionSetProperty(encoder,kVTCompressionPropertyKey_MaxFrameDelayCount,(__bridge CFNumberRef)@0);
    NSDictionary* props=@{(__bridge NSString*)kVTCompressionPropertyKey_RealTime:@YES, (__bridge NSString*)kVTCompressionPropertyKey_AllowFrameReordering:@NO, (__bridge NSString*)kVTCompressionPropertyKey_ProfileLevel:(__bridge NSString*)(opts.hdr ? kVTProfileLevel_HEVC_Main10_AutoLevel : kVTProfileLevel_HEVC_Main_AutoLevel), (__bridge NSString*)kVTCompressionPropertyKey_ExpectedFrameRate:@(opts.fps), (__bridge NSString*)kVTCompressionPropertyKey_MaxKeyFrameInterval:@(opts.fps*3600)}; // (keyframes only when we ask for one: see FramePacer)
    if (opts.hdr) {
      NSDictionary* color=@{(__bridge NSString*)kVTCompressionPropertyKey_ColorPrimaries:(__bridge NSString*)kCVImageBufferColorPrimaries_ITU_R_2020, (__bridge NSString*)kVTCompressionPropertyKey_TransferFunction:(__bridge NSString*)kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ, (__bridge NSString*)kVTCompressionPropertyKey_YCbCrMatrix:(__bridge NSString*)kCVImageBufferYCbCrMatrix_ITU_R_2020};
      if (VTSessionSetProperties(encoder,(__bridge CFDictionaryRef)color)!=noErr) { closeEncoder(); return false; }
    }
    if (VTSessionSetProperties(encoder,(__bridge CFDictionaryRef)props)!=noErr || !updateEncoderRate() || VTCompressionSessionPrepareToEncodeFrames(encoder)!=noErr) { closeEncoder(); return false; }
    lowLatency=fast;
    return true;
  }

  void open(SCShareableContent* content) {
    CGDirectDisplayID wanted = opts.display ? opts.display : CGMainDisplayID();
    SCDisplay* display = nil;
    for (SCDisplay* d in content.displays)
      if (d.displayID == wanted) display = d;
    if (!display) return restarts > 0 ? retry() : failStart("display-not-found"); // (asleep, being reconnected: it comes back)
    auto [srcW, srcH] = pixelSize(display.displayID);
    double scale = 1;
    if (opts.maxWidth > 0 && opts.maxHeight > 0) {
      bool landscape = srcW >= srcH;
      double mw = landscape ? opts.maxWidth : opts.maxHeight, mh = landscape ? opts.maxHeight : opts.maxWidth;
      scale = std::max({1.0, srcW / mw, srcH / mh});
    }
    int w = std::max(2, int(srcW / scale) & ~1), h = std::max(2, int(srcH / scale) & ~1);
    if (uint64_t(w) * h * 4 > 64u * 1024 * 1024) return failStart(opts.lossless ? "lossless-frame-too-large" : "hevc-frame-too-large");
    if (opts.lossless) {
      // (the lossless picture: SDR only, no encoder to open – each frame is read back as it is)
      setInfo([&](Info& i) { i.hardware = false; i.encoder = encoderName(); });
    } else {
      if (opts.hdr) {
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
        if (@available(macOS 15.0, *)) {} else return failStart("HDR requires macOS 15 or newer");
#else
        return failStart("HDR requires macOS 15 SDK");
#endif
      }
      if (!openEncoder(w,h)) return failStart("hevc-hardware-encoder-unavailable");
      setInfo([&](Info& i) { i.hardware = true; i.encoder = encoderName(); });
    }
    SCStreamConfiguration* cfg = [SCStreamConfiguration new];
    captureWidth = size_t(w);
    captureHeight = size_t(h);
    cfg.width = captureWidth;
    cfg.height = captureHeight;
    cfg.minimumFrameInterval = CMTimeMake(int64_t(captureInterval(refreshRate(display.displayID), opts.fps) * 1000), 1000000);
    cfg.pixelFormat = pixelFormat();
    if (opts.lossless) {
      cfg.colorSpaceName = kCGColorSpaceSRGB;
    } else {
      cfg.colorSpaceName = opts.hdr ? kCGColorSpaceITUR_2100_PQ : kCGColorSpaceITUR_709;
      cfg.colorMatrix = opts.hdr ? kCVImageBufferYCbCrMatrix_ITU_R_2020 : kCVImageBufferYCbCrMatrix_ITU_R_709_2;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
      if (@available(macOS 15.0, *)) { if (opts.hdr) cfg.captureDynamicRange = SCCaptureDynamicRangeHDRCanonicalDisplay; }
#endif
    }
    cfg.showsCursor = YES;
    // the surfaces there are: the one in the encoder, the last one, the newest one waiting, and two for the system to
    // go on with (fewer: while the encoder works the capture would have none, and leave the screen's next picture out)
    cfg.queueDepth = 5;
    bool audio = false;
    sound::Failure noSound{"version", ""};
    if (@available(macOS 13.0, *)) {
      if (opts.audio) {
        // ScreenCaptureKit gives 48 kHz stereo whatever the output is set to (before, an output at another rate –
        // 44.1 kHz headphones, 96 kHz speakers – or with more channels meant no sound at all)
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
    if (![stream addStreamOutput:output type:SCStreamOutputTypeScreen sampleHandlerQueue:captureQueue error:&err]) return failStart("capture-failed");
    if (audio) {
      if (@available(macOS 13.0, *)) audio = [stream addStreamOutput:output type:SCStreamOutputTypeAudio sampleHandlerQueue:audioQueue error:&err];
      if (!audio) noSound = {"open", std::to_string(err.code)};
    }
    dispatch_sync(audioQueue, ^{
      if (audio) {
        flac.reset(new FlacSender(captureChannels, captureRate));
        opus.reset(new OpusSender(captureChannels, 120, opus_audio::kDefaultKbps, captureRate));
        watchSound();
      } else if (opts.audio) {
        saySound(sound::Source::failed(noSound));
      }
    });
    setInfo([&](Info& i) {
      i.width = w;
      i.height = h;
      i.audioLayout = audio ? std::to_string(captureRate) + " Hz, " + std::to_string(captureChannels) + " csatorna" : "";
      i.audioNote = opts.audio && !audio ? "A rendszer hangja nem rögzíthető." : "";
      i.error.clear(); // (started again after a stop)
    });
    engine.setEncoder(encoderName(), !opts.lossless);
    engine.setEncoderStats(0, w, h, opts.fps);
    auto self = shared_from_this();
    [stream startCaptureWithCompletionHandler:^(NSError* error) {
      if (!error || !self->running || self->terminalError(error)) return;
      if (self->restarts > 0) return dispatch_async(self->videoQueue, ^{ self->retry(); });
      self->failStart("capture-failed");
    }];
    pacer.setFps(opts.fps);
    pacer.setSharpen(opts.lossless ? 0 : FramePacer::kSharpen);
    startTimer();
  }

  /** The timer of the video queue: set by turn() to when the next picture goes (strict: macOS is not to put it off to
   *  save power). */
  void startTimer() {
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, videoQueue);
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, DISPATCH_TIME_FOREVER, 0);
    std::weak_ptr<Impl> weak = shared_from_this();
    dispatch_source_set_event_handler(timer, ^{
      if (auto s = weak.lock()) s->turn();
    });
    dispatch_resume(timer);
  }

  /** From any thread: something changed (a viewer came, a keyframe is asked for) – the video queue looks at once. */
  void nudge() {
    auto self = shared_from_this();
    dispatch_async(videoQueue, ^{ self->turn(); });
  }

  struct Going { CVPixelBufferRef image; double capture, started; bool key, again; }; // (again: not a new one)

  /** On the video queue: the picture whose turn it is goes – the newest one, or, while the screen stands still
   *  (ScreenCaptureKit sends nothing then), the last one again (see FramePacer), for a keyframe at once. Then the
   *  timer waits for the next one's turn. */
  void turn() {
    if (!streaming) pacer.reset(); // (what waited is old by the time somebody watches again)
    if (!running || !streaming || !lastImage) return;
    double now = nowMs();
    if (pacer.wait(now, wantKey) <= 0) {
      // (the same one again: the screen shows it now. With the time it was captured first, the viewer would take the
      // rest for a queue on the line, and the bitrate would fall to the least there is)
      const bool again = !pacer.fresh();
      const Going going{lastImage, again ? now : lastCapture, now, wantKey.exchange(false), again};
      const double line = encode(going), done = nowMs();
      pacer.went(now, done, going.key, line); // (also when it failed: the next try at the next turn)
      now = done;
    }
    if (timer) dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, int64_t(pacer.wait(now, wantKey) * NSEC_PER_MSEC)), DISPATCH_TIME_FOREVER, 0);
  }

  /** On the capture's queue: the picture is put where the video queue finds it – nothing here waits for the encoder. */
  void onVideo(CMSampleBufferRef sample) override {
    if (!running) return;
    CFArrayRef atts = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (!atts || CFArrayGetCount(atts) == 0) return;
    NSDictionary* info = (__bridge NSDictionary*)CFArrayGetValueAtIndex(atts, 0);
    NSNumber* status = info[SCStreamFrameInfoStatus];
    if (!status || status.integerValue != SCFrameStatusComplete) return; // idle / blank frames carry no image
    CVPixelBufferRef image = CMSampleBufferGetImageBuffer(sample);
    if (!image) return;
    NSNumber* shown = info[SCStreamFrameInfoDisplayTime];
    const double came = nowMs(), capture = shown ? machToNowMs(shown.unsignedLongLongValue) : came;
    CVPixelBufferRef older;
    {
      std::lock_guard<std::mutex> l(freshMu);
      older = fresh;
      fresh = CVPixelBufferRetain(image);
      freshCapture = capture;
      freshCame = came;
    }
    if (older) { // (the video queue has been told of it already, and finds this one)
      CVPixelBufferRelease(older);
      if (streaming) setInfo([](Info& i) { ++i.dropped; });
      return;
    }
    auto self = shared_from_this();
    dispatch_async(videoQueue, ^{ self->takeFresh(); });
  }

  /** On the video queue: the newest picture is the one to go. */
  void takeFresh() {
    CVPixelBufferRef image;
    double capture, came;
    {
      std::lock_guard<std::mutex> l(freshMu);
      image = fresh;
      fresh = nullptr;
      capture = freshCapture;
      came = freshCame;
    }
    if (!image) return;
    if (!running) return CVPixelBufferRelease(image);
    if (lastImage) CVPixelBufferRelease(lastImage);
    lastImage = nullptr;
    if (CVPixelBufferGetPixelFormatType(image) != pixelFormat() || !CVPixelBufferGetIOSurface(image) ||
        CVPixelBufferGetWidth(image) != captureWidth || CVPixelBufferGetHeight(image) != captureHeight) {
      // The captured format changed. Never reuse an earlier image as a new capture.
      CVPixelBufferRelease(image);
      return fail("unexpected-capture-raster-or-format");
    }
    lastImage = image;
    lastCapture = capture;
    if (!streaming) return pacer.reset(); // (nobody watches: it is kept, and goes when somebody comes)
    if (pacer.fresh()) setInfo([](Info& i) { ++i.dropped; });
    pacer.came(came);
    turn();
  }

  /** The lossless picture (SLP1): the BGRA image as it is. Its pace is the frame rate or the line,
   *  whichever is slower (a lossless frame is never made smaller). */
  double encodeLossless(const Going& p) {
    CVPixelBufferRef image = p.image;
    if (CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return failed("capture-surface-unavailable");
    auto data = pixel::encode(static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(image)),
                              uint32_t(CVPixelBufferGetWidth(image)), uint32_t(CVPixelBufferGetHeight(image)), CVPixelBufferGetBytesPerRow(image));
    CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    if (data.empty()) return failed("lossless-encode-failed");
    const double line = data.size() * 8000.0 / std::max(1e6, bitrate.load());
    int64_t pts = std::max(lastPts + 1, int64_t(p.started * 1000));
    lastPts = pts;
    const double encodeMs = nowMs() - p.started;
    if (!running || !streaming) return line;
    engine.sendLosslessVideo(std::move(data), p.capture, double(pts));
    stats(encodeMs);
    return line;
  }

  double failed(const char* why) {
    wantKey = true;
    fail(why);
    return 0;
  }

  /** On the video queue: the picture goes through the encoder to the engine. Returns how long the line takes to carry
   *  it, in ms, where its size could not be chosen. (Virtual: the test looks on.) */
  virtual double encode(const Going& p) {
    if (opts.lossless) return encodeLossless(p);
    CVPixelBufferRef image=p.image;
    if (opts.hdr) {
      CFTypeRef tf=CVBufferGetAttachment(image,kCVImageBufferTransferFunctionKey,nullptr);
      CFTypeRef cp=CVBufferGetAttachment(image,kCVImageBufferColorPrimariesKey,nullptr);
      CFTypeRef mx=CVBufferGetAttachment(image,kCVImageBufferYCbCrMatrixKey,nullptr);
      if (!tf || !cp || !mx || !CFEqual(tf,kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ) || !CFEqual(cp,kCVImageBufferColorPrimaries_ITU_R_2020) || !CFEqual(mx,kCVImageBufferYCbCrMatrix_ITU_R_2020)) return failed("HDR capture color tags missing or incompatible");
    }
    if (!encoder || !updateEncoderRate()) return failed("hevc-rate-unsupported");
    // The encoder judges from the times it gets how fast it has to be. After seconds of one picture a second it took
    // its slower way, and when the screen moved again it needed 24 ms for a picture in 4K instead of 11 for the next
    // three seconds. So its clock goes on by no more than a frame's time from picture to picture
    const double since=lastPts?p.started*1000-double(lastPts):0;
    encoderTime+=std::clamp(since,1.0,1e6/opts.fps);
    int64_t pts=std::max(lastPts+1,int64_t(p.started*1000)); lastPts=pts;
    auto* context=new FrameContext{p.capture,double(pts),p.again};
    NSDictionary* options=p.key?@{(__bridge NSString*)kVTEncodeFrameOptionKey_ForceKeyFrame:@YES}:nil;
    OSStatus status=VTCompressionSessionEncodeFrame(encoder,image,CMTimeMake(int64_t(encoderTime),1000000),CMTimeMake(1,opts.fps),(__bridge CFDictionaryRef)options,context,nullptr);
    if(status!=noErr){ delete context; return failed("hevc-encode-failed"); }
    VTCompressionSessionCompleteFrames(encoder,kCMTimeInvalid);
    stats(nowMs()-p.started);
    return 0;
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
        (asbd->mFormatFlags & kAudioFormatFlagIsBigEndian) || asbd->mSampleRate != std::trunc(asbd->mSampleRate) || !supportedAudioRate(int(asbd->mSampleRate)) ||
        asbd->mChannelsPerFrame < 1 || asbd->mChannelsPerFrame > 8) {
      if (asbd) {
        char note[96];
        snprintf(note, sizeof note, "format %u/%x/%u bit/%.0f Hz", unsigned(asbd->mFormatID), unsigned(asbd->mFormatFlags), unsigned(asbd->mBitsPerChannel), asbd->mSampleRate);
        setInfo([&](Info& i) { i.audioNote = note; });
        char code[48];
        snprintf(code, sizeof code, "%.0f Hz, %u csatorna, %u bit", asbd->mSampleRate, unsigned(asbd->mChannelsPerFrame), unsigned(asbd->mBitsPerChannel));
        blocks.refused({"format", code}, sound::nowMs());
      } else {
        blocks.refused({"format", ""}, sound::nowMs());
      }
      return saySound(blocks.at(sound::nowMs()));
    }
    const int channels = int(asbd->mChannelsPerFrame);
    if (int(asbd->mSampleRate) != captureRate || channels != captureChannels) {
      captureRate = int(asbd->mSampleRate);
      captureChannels = channels;
      nextSourceTs = -1; // (from here on in this format)
      setInfo([&](Info& i) { i.audioLayout = std::to_string(captureRate) + " Hz, " + std::to_string(captureChannels) + " csatorna"; });
    }
    bool planar = (asbd->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    CMItemCount count = CMSampleBufferGetNumSamples(sample);
    if (count < 1 || count > captureRate || CMBlockBufferGetDataLength(block) != size_t(count) * channels * sizeof(float)) {
      setInfo([](Info& i) { i.audioNote = "Nem támogatott PCM elrendezés."; });
      blocks.refused({"format", std::to_string(int64_t(count)) + "/" + std::to_string(CMBlockBufferGetDataLength(block))}, sound::nowMs());
      return saySound(blocks.at(sound::nowMs()));
    }
    raw.resize(size_t(count) * channels);
    if (raw.empty() || CMBlockBufferCopyDataBytes(block, 0, raw.size() * sizeof(float), raw.data()) != noErr) return;
    size_t frames = raw.size() / size_t(channels);
    float peak = 0; // (a level to look at: no sound is kept)
    for (const float v : raw) peak = std::max(peak, std::abs(v));
    blocks.took(peak, sound::nowMs());
    saySound(blocks.at(sound::nowMs()));
    CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
    if (!CMTIME_IS_NUMERIC(pts)) return;
    double sourceTs = CMTimeGetSeconds(pts) * 1e6;
    if (nextSourceTs < 0 || std::abs(sourceTs - nextSourceTs) > 1e6 / captureRate) {
      // Timestamp discontinuity. Redundancy must never place a previous
      // block into a gap with an invented timestamp.
      const size_t lost = pending.size() / size_t(channels);
      if (lost) setInfo([&](Info& i) {
        i.audioMissing += lost;
        i.audioNote = "Megszakadt a rögzítés, kihagyott minták: " + std::to_string(i.audioMissing);
      });
      pending.clear();
      flac.reset(new FlacSender(channels, captureRate));
      opus.reset(new OpusSender(channels, 120, opus_audio::kDefaultKbps, captureRate));
      pendingTs = sourceTs;
    }
    nextSourceTs = sourceTs + frames * 1e6 / captureRate;
    for (size_t i = 0; i < frames; ++i)
      for (int c = 0; c < channels; ++c) pending.push_back(planar ? raw[size_t(c) * frames + i] : raw[i * channels + c]);
    const size_t blockSamples = FlacSender::kPacketFrames * channels;
    size_t at = 0;
    for (; pending.size() - at >= blockSamples; at += blockSamples) {
      if (!running) return;
      const int want = engine.audioWanted();
      if ((want & kAudioFlac) && !flacOn) flac.reset(new FlacSender(channels, captureRate));
      if ((want & kAudioOpus) && !opusOn && opus) opus->reset();
      flacOn = (want & kAudioFlac) != 0;
      opusOn = (want & kAudioOpus) != 0 && opus && opus->ok();
      if (flacOn) flac->send(pending.data() + at, FlacSender::kPacketFrames, [&](int pair, const uint8_t* d, size_t n) {
        if (running) engine.sendAudio(pair, channels, d, n, pendingTs);
      });
      if (opusOn) opus->send(pending.data() + at, FlacSender::kPacketFrames, pendingTs, [&](const uint8_t* d, size_t n, double ts) { if (running) engine.sendOpus(d, n, ts); });
      setInfo([](Info& i) { i.audioPackets++; });
      pendingTs += FlacSender::kPacketFrames * 1e6 / captureRate;
    }
    pending.erase(pending.begin(), pending.begin() + at);
  }

  // Only on videoQueue. A timer or a new viewer must never resurrect the previous image.
  void discardVideo() {
    if (timer) dispatch_source_cancel(timer);
    timer = nil;
    closeEncoder();
    if (lastImage) { CVPixelBufferRelease(lastImage); lastImage = nullptr; }
    pacer.reset();
    std::lock_guard<std::mutex> l(freshMu);
    if (fresh) { CVPixelBufferRelease(fresh); fresh = nullptr; }
  }

  bool terminalError(NSError* error) {
    const bool permission = error.code == SCStreamErrorUserDeclined;
    if (!permission && error.code != SCStreamErrorUserStopped) return false;
    // Close the send gate on the callback thread, then drain the encoders on
    // their own queues. This callback may race stop() or run on videoQueue.
    if (!running.exchange(false)) return true;
    streaming = false;
    work.set(false);
    auto self = shared_from_this();
    const sound::Source over = permission ? sound::Source::failed({"permission", ""}) : sound::Source::of(sound::Source::State::Off);
    dispatch_async(videoQueue, ^{
      if (self->disposed) return;
      self->engine.setLive(false);
      if (self->opts.audio) self->engine.setSound(over);
      self->stream = nil;
      self->discardVideo();
      dispatch_sync(self->audioQueue, ^{
        self->unwatchSound();
        self->flac.reset();
        self->opus.reset();
        self->pending.clear();
        self->raw.clear();
      });
      self->setInfo([&](Info& i) {
        i.ended = true;
        i.error = permission ? "permission" : "capture-stopped";
        i.audioLayout.clear();
        i.audioNote.clear();
        if (self->opts.audio) i.sound = over;
      });
    });
    return true;
  }

  void onStopped(NSError* error) override {
    if (!running || terminalError(error)) return;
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
    const int since = opening;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(delay * NSEC_PER_SEC)), videoQueue, ^{
      if (self->running && since == self->opening) self->again(); // (not when it was opened anew meanwhile)
    });
  }

  /** The stream is given up and opened again, as the options say now. On the video queue. */
  void again() {
    if (output) output->over = true;
    if (stream) [stream stopCaptureWithCompletionHandler:nil]; // (one that has stopped by itself: nothing happens)
    stream = nil;
    output = nil;
    discardVideo();
    dispatch_sync(audioQueue, ^{ // (the sound's encoder is used there)
      unwatchSound();
      flac.reset();
      pending.clear();
      nextSourceTs = pendingTs = -1;
    });
    wantKey = true;
    start(opts);
  }

  void show(uint32_t display) {
    auto self = shared_from_this();
    dispatch_async(videoQueue, ^{
      if (!self->running || self->disposed) return;
      self->opts.display = display;
      self->restarts = 0;
      self->again();
    });
  }

  void stop() {
    running = false;
    streaming = false;
    work.set(false);
    // on the video queue: whatever runs there finishes first, nothing reaches the engine after
    dispatch_sync(videoQueue, ^{
      disposed = true;
      if (stream) [stream stopCaptureWithCompletionHandler:nil];
      stream = nil;
      discardVideo();
    });
    dispatch_sync(audioQueue, ^{ unwatchSound(); });
  }
};

MacHost::MacHost(Engine& engine) : impl_(std::make_shared<Impl>(engine)) {}
MacHost::~MacHost() { stop(); }

void MacHost::start(const Options& options) {  // (macOS 12.3+: the app's minimum)
  impl_->running = true;
  impl_->restarts = 0; // (a new share: a failure to start is told, not tried again)
  impl_->start(options);
}

void MacHost::show(uint32_t display) { impl_->show(display); }

void MacHost::stop() { impl_->stop(); }

void MacHost::setStreaming(bool on) {
  impl_->streaming = on && impl_->running;
  impl_->work.set(impl_->streaming);
  if (impl_->streaming) keyframe();
}

void MacHost::keyframe() {
  impl_->wantKey = true;
  impl_->nudge();
}
void MacHost::setBitrate(double bps) { impl_->bitrate = bps; }

MacHost::Info MacHost::info() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  return impl_->info;
}

}  // namespace ss
