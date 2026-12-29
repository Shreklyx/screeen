// The test card through this Mac's own pipeline (tests/card_codec.h): the app's pacer and VideoToolbox encoder, its
// decoder and its Metal drawing. The implementations are compiled in here to reach their insides, as the tests do;
// no screen is recorded and no permission asked for.
#include "host_mac.mm"
#include "player_mac.mm"

#include <Accelerate/Accelerate.h>

#include "../tests/card_codec.h"

namespace ss {
struct MacHostStopTest { static auto impl(MacHost& h) { return h.impl_; } };
struct MacPlayerTest { static auto impl(MacPlayer& p) { return p.impl_; } };
}  // namespace ss

namespace card {
namespace {

const uint8_t kBgra[4] = {3, 2, 1, 0};
const vImage_YpCbCrPixelRange kVideo = {16, 128, 235, 240, 235, 16, 240, 16};

vImage_Buffer plane(CVPixelBufferRef image, size_t i) {
  return {CVPixelBufferGetBaseAddressOfPlane(image, i), CVPixelBufferGetHeightOfPlane(image, i), CVPixelBufferGetWidthOfPlane(image, i), CVPixelBufferGetBytesPerRowOfPlane(image, i)};
}

class MacSharer : public Sharer {
 public:
  explicit MacSharer(ss::Engine& engine) : host_(engine), s_(ss::MacHostStopTest::impl(host_)) {
    vImageConvert_ARGBToYpCbCr_GenerateConversion(kvImage_ARGBToYpCbCrMatrix_ITU_R_709_2, &kVideo, &toYuv_, kvImageARGB8888, kvImage420Yp8_CbCr8, kvImageNoFlags);
    mach_timebase_info(&tb_);
  }
  ~MacSharer() override {
    host_.stop();
    if (pool_) CFRelease(pool_);
  }
  bool open(int w, int h, int fps) {
    NSDictionary* attrs = @{(__bridge NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange), (__bridge NSString*)kCVPixelBufferWidthKey : @(w),
                            (__bridge NSString*)kCVPixelBufferHeightKey : @(h), (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey : @{}, (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey : @YES};
    if (CVPixelBufferPoolCreate(nullptr, nullptr, (__bridge CFDictionaryRef)attrs, &pool_) != kCVReturnSuccess) return false;
    __block bool ok = false;
    auto s = s_;
    dispatch_sync(s->videoQueue, ^{
      s->opts.fps = fps;
      s->captureWidth = size_t(w);
      s->captureHeight = size_t(h);
      if (!s->openEncoder(w, h)) return;
      s->running = true;
      s->setInfo([&](ss::MacHost::Info& i) { i.hardware = true; i.encoder = s->encoderName(); i.width = w; i.height = h; });
      s->engine.setEncoder(s->encoderName(), true);
      s->engine.setEncoderStats(0, w, h, fps);
      s->pacer.setFps(fps);
      s->pacer.setSharpen(ss::FramePacer::kSharpen);
      s->startTimer();
      ok = true;
    });
    return ok;
  }
  void picture(const View& v, double shownMs) override {
    CVPixelBufferRef image = nullptr;
    if (CVPixelBufferPoolCreatePixelBuffer(nullptr, pool_, &image) != kCVReturnSuccess) return;
    CVPixelBufferLockBaseAddress(image, 0);
    const vImage_Buffer from = {const_cast<uint8_t*>(v.data), vImagePixelCount(v.height), vImagePixelCount(v.width), v.stride}, y = plane(image, 0), uv = plane(image, 1);
    vImageConvert_ARGB8888To420Yp8_CbCr8(&from, &y, &uv, &toYuv_, kBgra, kvImageNoFlags);
    CVPixelBufferUnlockBaseAddress(image, 0);
    CMVideoFormatDescriptionRef about = nullptr;
    CMVideoFormatDescriptionCreateForImageBuffer(nullptr, image, &about);
    CMSampleTimingInfo time = {kCMTimeInvalid, CMTimeMake(1, 60), kCMTimeInvalid};
    CMSampleBufferRef sample = nullptr;
    CMSampleBufferCreateReadyWithImageBuffer(nullptr, image, about, &time, &sample);
    const uint64_t shown = mach_absolute_time() - uint64_t(std::max(0.0, ss::nowMs() - shownMs) * 1e6 * tb_.denom / tb_.numer);
    auto info = (CFMutableDictionaryRef)CFArrayGetValueAtIndex(CMSampleBufferGetSampleAttachmentsArray(sample, true), 0);
    CFDictionarySetValue(info, (__bridge CFStringRef)SCStreamFrameInfoStatus, (__bridge CFNumberRef) @(SCFrameStatusComplete));
    CFDictionarySetValue(info, (__bridge CFStringRef)SCStreamFrameInfoDisplayTime, (__bridge CFNumberRef) @(shown));
    s_->onVideo(sample);
    CFRelease(sample);
    CFRelease(about);
    CVPixelBufferRelease(image);
  }
  void setStreaming(bool on) override { host_.setStreaming(on); }
  void keyframe() override { host_.keyframe(); }
  void setBitrate(double bps) override { host_.setBitrate(bps); }
  ss::Json about() const override {
    const auto i = host_.info();
    return ss::Json::object().set("encoder", i.encoder).set("hardware", i.hardware).set("encodeMs", i.encodeMs).set("fps", i.fps).set("dropped", double(i.dropped)).set("error", i.error);
  }

 private:
  ss::MacHost host_;
  decltype(ss::MacHostStopTest::impl(host_)) s_;
  vImage_ARGBToYpCbCr toYuv_{};
  mach_timebase_info_data_t tb_{};
  CVPixelBufferPoolRef pool_ = nullptr;
};

class MacCardPlayer : public Player {
 public:
  MacCardPlayer(Seen seen, std::function<double()> clockOffset, std::function<void()> needKeyframe) : player_([CALayer layer]) {
    player_.clockOffset = std::move(clockOffset);
    player_.needKeyframe = std::move(needKeyframe);
    vImageConvert_YpCbCrToARGB_GenerateConversion(kvImage_YpCbCrToARGBMatrix_ITU_R_709_2, &kVideo, &toRgb_, kvImage420Yp8_CbCr8, kvImageARGB8888, kvImageNoFlags);
    ss::MacPlayerTest::impl(player_)->seen = [this, seen = std::move(seen)](CVPixelBufferRef image, double capture) {
      const int w = int(CVPixelBufferGetWidth(image)), h = int(CVPixelBufferGetHeight(image));
      if (CVPixelBufferGetPixelFormatType(image) != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange || CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return;
      px_.resize(size_t(w) * size_t(h) * 4);
      const vImage_Buffer y = plane(image, 0), uv = plane(image, 1), to = {px_.data(), vImagePixelCount(h), vImagePixelCount(w), size_t(w) * 4};
      vImageConvert_420Yp8_CbCr8ToARGB8888(&y, &uv, &to, &toRgb_, kBgra, 255, kvImageNoFlags);
      CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
      seen({px_.data(), w, h, size_t(w) * 4}, capture);
    };
  }
  void push(const uint8_t* d, size_t n, bool key, double captureMs) override { player_.push(d, n, key, captureMs); }
  void detach() override { player_.detach(); }
  ss::Json about() const override {
    const auto s = player_.stats();
    return ss::Json::object().set("decoder", "VideoToolbox HEVC").set("hardware", s.hardware).set("metal", s.metal).set("dropped", double(s.dropped)).set("rejected", double(s.rejected));
  }

 private:
  ss::MacPlayer player_;
  vImage_YpCbCrToARGB toRgb_{};
  std::vector<uint8_t> px_;
};

}  // namespace

std::unique_ptr<Sharer> openSharer(ss::Engine& engine, int width, int height, int fps, std::string& why) {
  auto s = std::make_unique<MacSharer>(engine);
  if (s->open(width, height, fps)) return s;
  why = "VideoToolbox gives no H.265 encoder for this size";
  return nullptr;
}
std::unique_ptr<Player> openPlayer(Seen seen, std::function<double()> clockOffset, std::function<void()> needKeyframe) {
  return std::make_unique<MacCardPlayer>(std::move(seen), std::move(clockOffset), std::move(needKeyframe));
}

}  // namespace card
