#include "player_mac.h"

#import <AudioToolbox/AudioToolbox.h>
#import <CoreMotion/CoreMotion.h>
#import <CoreMedia/CoreMedia.h>
#import <AppKit/AppKit.h>
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>
#import <CoreVideo/CVMetalTexture.h>
#import <CoreVideo/CVMetalTextureCache.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <array>
#include <mutex>
#include <vector>

#include "audio_ring.h"
#include "pixel_lossless.h"
#include <cstring>
#include "clock.h"

namespace ss {

/* ------------------------------------------------ picture */

namespace {
// The decoded frame (BGRA) is letterboxed into the drawable. Scaled
// with care: smaller on the screen, each screen pixel is the average of the picture's pixels under it
// (one bilinear sample shimmers and makes text ragged); larger, bicubic (Catmull-Rom, sharper than
// bilinear); at 1:1 each pixel is the picture's own. look.zw is the picture-to-screen pixel ratio.
NSString* const kShader = @"#include <metal_stdlib>\n"
                           "using namespace metal;\n"
                           "struct V { float4 pos [[position]]; float2 uv; };\n"
                           "constexpr sampler smp(filter::linear, address::clamp_to_edge);\n"
                           "vertex V vs(uint id [[vertex_id]], constant float4& rect [[buffer(0)]]) {\n"
                           "  float2 c = float2(float(id & 1), float(id >> 1));\n"
                           "  V o;\n"
                           "  o.pos = float4(mix(rect.x, rect.z, c.x) * 2 - 1, 1 - mix(rect.y, rect.w, c.y) * 2, 0, 1);\n"
                           "  o.uv = c;\n"
                           "  return o;\n"
                           "}\n"
                           "float3 bicubic(texture2d<float> t, float2 uv, float2 size) {\n"
                           "  float2 p = uv * size, t1 = floor(p - 0.5) + 0.5, f = p - t1;\n"
                           "  float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);\n"
                           "  float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w12 = w1 + w2;\n"
                           "  float2 a = (t1 - 1) / size, b = (t1 + w2 / w12) / size, c = (t1 + 2) / size;\n"
                           "  return (t.sample(smp, float2(a.x, a.y)).rgb * w0.x + t.sample(smp, float2(b.x, a.y)).rgb * w12.x + t.sample(smp, float2(c.x, a.y)).rgb * w3.x) * w0.y +\n"
                           "         (t.sample(smp, float2(a.x, b.y)).rgb * w0.x + t.sample(smp, float2(b.x, b.y)).rgb * w12.x + t.sample(smp, float2(c.x, b.y)).rgb * w3.x) * w12.y +\n"
                           "         (t.sample(smp, float2(a.x, c.y)).rgb * w0.x + t.sample(smp, float2(b.x, c.y)).rgb * w12.x + t.sample(smp, float2(c.x, c.y)).rgb * w3.x) * w3.y;\n"
                           "}\n"
                           "fragment float4 fs(V i [[stage_in]], texture2d<float> tex [[texture(0)]], constant float4& look [[buffer(0)]]) {\n"
                           "  float2 size = float2(float(tex.get_width()), float(tex.get_height())), r = look.zw;\n"
                           "  float3 c = float3(0);\n"
                           "  if (max(r.x, r.y) > 1.01) {\n"
                           "    int2 n = int2(clamp(ceil(r - 0.01), float2(1), float2(4)));\n"
                           "    float2 gap = r / (float2(n) * size), start = i.uv - gap * (float2(n) - 1) * 0.5;\n"
                           "    for (int b = 0; b < n.y; b++)\n"
                           "      for (int a = 0; a < n.x; a++) c += tex.sample(smp, start + gap * float2(float(a), float(b))).rgb;\n"
                           "    c /= float(n.x * n.y);\n"
                           "  } else if (min(r.x, r.y) < 0.99) {\n"
                           "    c = bicubic(tex, i.uv, size);\n"
                           "  } else {\n"
                           "    c = tex.sample(smp, i.uv).rgb;\n"
                           "  }\n"
                           "  return float4(saturate(c) * look.x, 1);\n"
                           "}\n";
}  // namespace

struct MacPlayer::Impl : std::enable_shared_from_this<MacPlayer::Impl> {
  CALayer* layer = nil;
  dispatch_queue_t queue = dispatch_queue_create("ss.decode", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  std::mutex inbox;
  std::vector<uint8_t> pendingFrame;
  double pendingCapture = 0;
  bool scheduled = false, accepting = true;
  CVPixelBufferPoolRef pool = nullptr;
  uint32_t poolWidth = 0, poolHeight = 0;
  CVPixelBufferRef shown = nullptr;
  id<MTLDevice> device = nil;
  id<MTLCommandQueue> commands = nil;
  id<MTLRenderPipelineState> pipeline = nil;
  CAMetalLayer* metal = nil;
  CVMetalTextureCacheRef cache = nullptr;

  mutable std::mutex mu;
  Stats stats;
  std::atomic<uint64_t> dropped{0};
  std::atomic<uint64_t> rejected{0};
  std::array<double, 240> presented{};
  size_t presentationIndex = 0, presentationCount = 0;
  double lastTimedCapture = -1;
  int frames = 0;
  double statsAt = 0;

  ~Impl() {
    if (shown) CVPixelBufferRelease(shown);
    if (pool) CFRelease(pool);
    if (cache) CFRelease(cache);
  }

  /** On the main thread, at the start. */
  bool makeMetal(CALayer* host) {
    device = MTLCreateSystemDefaultDevice();
    if (!device) return false;
    NSError* err = nil;
    id<MTLLibrary> lib = [device newLibraryWithSource:kShader options:nil error:&err];
    if (!lib) return false;
    MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:@"vs"];
    d.fragmentFunction = [lib newFunctionWithName:@"fs"];
    d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    pipeline = [device newRenderPipelineStateWithDescriptor:d error:&err];
    commands = [device newCommandQueue];
    if (!pipeline || !commands || CVMetalTextureCacheCreate(nullptr, nullptr, device, nullptr, &cache) != kCVReturnSuccess) return false;
    metal = [CAMetalLayer layer];
    metal.device = device;
    metal.pixelFormat = MTLPixelFormatBGRA8Unorm;
    metal.colorspace = NSColorSpace.sRGBColorSpace.CGColorSpace;
    metal.framebufferOnly = YES;
    metal.opaque = YES;
    metal.displaySyncEnabled = NO; // present now (it may tear rather than wait)
    metal.maximumDrawableCount = 2;
    metal.allowsNextDrawableTimeout = YES;
    metal.contentsScale = NSScreen.mainScreen.backingScaleFactor ?: 2;
    metal.actions = @{@"bounds" : NSNull.null, @"position" : NSNull.null, @"frame" : NSNull.null, @"contents" : NSNull.null};
    metal.frame = host.bounds;
    metal.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    [host addSublayer:metal];
    return true;
  }

  bool drawMetal(CVPixelBufferRef image, double capture) {
    if (!metal || !pipeline) return false;
    CGSize size = metal.bounds.size;
    CGFloat scale = metal.contentsScale;
    CGSize px = CGSizeMake(std::max<CGFloat>(1, std::round(size.width * scale)), std::max<CGFloat>(1, std::round(size.height * scale)));
    if (!CGSizeEqualToSize(metal.drawableSize, px)) metal.drawableSize = px;
    size_t w = CVPixelBufferGetWidth(image), h = CVPixelBufferGetHeight(image);
    CVMetalTextureRef ref = nullptr;
    if (CVMetalTextureCacheCreateTextureFromImage(nullptr, cache, image, nullptr, MTLPixelFormatBGRA8Unorm, w, h, 0, &ref) != kCVReturnSuccess || !ref) return false;
    id<MTLTexture> tex = CVMetalTextureGetTexture(ref);
    id<CAMetalDrawable> drawable = tex ? [metal nextDrawable] : nil;
    if (!drawable) {
      CFRelease(ref);
      return false;
    }
    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLCommandBuffer> cb = [commands commandBuffer];
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
    if (!cb || !enc) { CFRelease(ref); return false; }
    // letterbox on whole pixels (at 1:1 each pixel the picture's own)
    double k = std::min(px.width / double(w), px.height / double(h));
    double dw = std::max(1.0, std::round(w * k)), dh = std::max(1.0, std::round(h * k));
    double x0 = std::floor((px.width - dw) / 2), y0 = std::floor((px.height - dh) / 2);
    float rect[4] = {float(x0 / px.width), float(y0 / px.height), float((x0 + dw) / px.width), float((y0 + dh) / px.height)};
    float look[4] = {1.0f, 0, float(w / dw), float(h / dh)};
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:rect length:sizeof rect atIndex:0];
    [enc setFragmentTexture:tex atIndex:0];
    [enc setFragmentBytes:look length:sizeof look atIndex:0];
    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [enc endEncoding];
    if (capture > 0 && capture != lastTimedCapture) {
      lastTimedCapture = capture;
      std::weak_ptr<Impl> weak = shared_from_this();
      [drawable addPresentedHandler:^(id<MTLDrawable> d) {
        auto self = weak.lock();
        if (!self || d.presentedTime <= 0) return;
        // Core Animation host time -> engine monotonic timeline. Clock offset to sender
        // is applied in stats(). This is drawable presentation, not panel response.
        const double elapsed = nowMs() + 1000 * (d.presentedTime - CACurrentMediaTime()) - capture;
        std::lock_guard<std::mutex> l(self->mu);
        self->presented[self->presentationIndex] = elapsed;
        self->presentationIndex = (self->presentationIndex + 1) % self->presented.size();
        self->presentationCount = std::min(self->presentationCount + 1, self->presented.size());
      }];
    }
    [cb presentDrawable:drawable];
    CVMetalTextureRef keep = ref;
    CVPixelBufferRef keepImage = CVPixelBufferRetain(image);
    [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
      CVPixelBufferRelease(keepImage);
      CFRelease(keep);
    }];
    [cb commit];
    return true;
  }

  bool preparePool(uint32_t w, uint32_t h) {
    if (pool && w == poolWidth && h == poolHeight) return true;
    if (pool) { CFRelease(pool); pool = nullptr; }
    NSDictionary* attrs = @{
      (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
      (__bridge NSString*)kCVPixelBufferWidthKey: @(w),
      (__bridge NSString*)kCVPixelBufferHeightKey: @(h),
      (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey: @{},
      (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey: @YES
    };
    poolWidth = w;
    poolHeight = h;
    return CVPixelBufferPoolCreate(nullptr, nullptr, (__bridge CFDictionaryRef)attrs, &pool) == kCVReturnSuccess;
  }

  void decode(const std::vector<uint8_t>& data, double capture) {
    uint32_t w, h;
    if (!pixel::dimensions(data.data(), data.size(), w, h) || w > 16384 || h > 16384) { ++rejected; return; }
    if (!preparePool(w, h)) { ++dropped; return; }
    NSDictionary* limits = @{(__bridge NSString*)kCVPixelBufferPoolAllocationThresholdKey: @3};
    CVPixelBufferRef image = nullptr;
    if (CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(nullptr, pool, (__bridge CFDictionaryRef)limits, &image) != kCVReturnSuccess) {
      ++dropped;
      return;
    }
    if (CVPixelBufferLockBaseAddress(image, 0) == kCVReturnSuccess) {
      auto* dst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(image));
      bool valid = pixel::decodeInto(data.data(), data.size(), dst, CVPixelBufferGetDataSize(image), CVPixelBufferGetBytesPerRow(image));
      CVPixelBufferUnlockBaseAddress(image, 0);
      if (valid) show(image, capture);
      else ++rejected;
    } else ++dropped;
    CVPixelBufferRelease(image);
  }

  void drain() {
    for (;;) {
      std::vector<uint8_t> data;
      double capture;
      {
        std::lock_guard<std::mutex> lock(inbox);
        if (pendingFrame.empty()) { scheduled = false; return; }
        data.swap(pendingFrame);
        capture = pendingCapture;
      }
      @autoreleasepool { decode(data, capture); }
    }
  }

  void show(CVPixelBufferRef image, double capture) {
    if (metal) {
      if (!drawMetal(image, capture)) { ++dropped; return; }
    } else {
      IOSurfaceRef surface = CVPixelBufferGetIOSurface(image);
      if (!surface) { ++dropped; return; }
      [CATransaction begin];
      [CATransaction setDisableActions:YES];
      layer.contents = (__bridge id)surface;
      [CATransaction commit];
      [CATransaction flush];
      CVPixelBufferRetain(image);
      if (shown) CVPixelBufferRelease(shown);
      shown = image;
    }
    double now = nowMs();
    std::lock_guard<std::mutex> l(mu);
    ++frames;
    stats.width = int(CVPixelBufferGetWidth(image));
    stats.height = int(CVPixelBufferGetHeight(image));
    if (now - statsAt >= 1000) {
      stats.fps = statsAt ? frames * 1000.0 / (now - statsAt) : 0;
      frames = 0;
      statsAt = now;
    }
  }
};

MacPlayer::MacPlayer(CALayer* layer) : impl_(std::make_shared<Impl>()) {
  impl_->layer = layer;
  layer.contentsGravity = kCAGravityResizeAspect; // the whole picture, its aspect kept
  layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
  layer.contents = nil;
  impl_->makeMetal(layer);
}

MacPlayer::~MacPlayer() {
  detach();
  [impl_->metal removeFromSuperlayer];
}

void MacPlayer::detach() {
  {
    std::lock_guard<std::mutex> lock(impl_->inbox);
    impl_->accepting = false;
    impl_->pendingFrame.clear();
  }
  dispatch_sync(impl_->queue, ^{});
}

void MacPlayer::push(const uint8_t* data, size_t n, bool, double captureMs) {
  uint32_t w, h;
  if (!pixel::dimensions(data, n, w, h) || w > 16384 || h > 16384) { ++impl_->rejected; return; }
  std::lock_guard<std::mutex> lock(impl_->inbox);
  if (!impl_->accepting) return;
  if (!impl_->pendingFrame.empty()) ++impl_->dropped;
  impl_->pendingFrame.assign(data, data + n);
  impl_->pendingCapture = captureMs;
  if (!impl_->scheduled) {
    impl_->scheduled = true;
    auto s = impl_;
    dispatch_async(s->queue, ^{ s->drain(); });
  }
}

MacPlayer::Stats MacPlayer::stats() const {
  Stats st;
  std::vector<double> samples;
  {
    std::lock_guard<std::mutex> lock(impl_->mu);
    st = impl_->stats;
    samples.assign(impl_->presented.begin(), impl_->presented.begin() + impl_->presentationCount);
  }
  const double off = clockOffset ? clockOffset() : NAN;
  if (!samples.empty() && std::isfinite(off)) {
    std::sort(samples.begin(), samples.end());
    auto percentile = [&](size_t p) { return samples[(samples.size() * p + 99) / 100 - 1] + off; };
    st.latencyMs = percentile(50);
    st.latency95Ms = percentile(95);
    st.latency99Ms = percentile(99);
  }
  st.dropped = impl_->dropped.load();
  st.rejected = impl_->rejected.load();
  st.metal = impl_->metal != nil;
  return st;
}

/* ------------------------------------------------ sound */

struct MacAudioOut::Impl {
  AudioRing ring;
  AudioUnit unit = nullptr;
  int channels = 2, rate = 48000;

  static OSStatus render(void* ref, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
    auto* self = static_cast<Impl*>(ref);
    self->ring.pull(static_cast<float*>(io->mBuffers[0].mData), self->channels, int(frames), self->rate);
    return noErr;
  }

  bool open() {
    AudioComponentDescription d = {kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
    AudioComponent comp = AudioComponentFindNext(nullptr, &d);
    if (!comp || AudioComponentInstanceNew(comp, &unit) != noErr) return false;
    // the device's channel count (2 for most; 6 / 8 for surround outputs)
    AudioStreamBasicDescription dev = {};
    UInt32 size = sizeof dev;
    if (AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &dev, &size) != noErr ||
        dev.mChannelsPerFrame < 1 || dev.mSampleRate < 8000 || dev.mSampleRate > 192000 || std::trunc(dev.mSampleRate) != dev.mSampleRate) return false;
    channels = int(std::min<UInt32>(8, dev.mChannelsPerFrame));
    rate = int(dev.mSampleRate);
    AudioStreamBasicDescription fmt = {};
    fmt.mSampleRate = rate;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    fmt.mChannelsPerFrame = UInt32(channels);
    fmt.mBitsPerChannel = 32;
    fmt.mBytesPerFrame = fmt.mBytesPerPacket = UInt32(4 * channels);
    fmt.mFramesPerPacket = 1;
    if (AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &fmt, sizeof fmt) != noErr) return false;
    AURenderCallbackStruct cb = {render, this};
    AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    // a small device buffer: ~1.3 ms (the sound buffer waits one of these and a packet: ~4 ms)
    UInt32 frames = 64;
    AudioUnitSetProperty(unit, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Global, 0, &frames, sizeof frames);
    return AudioUnitInitialize(unit) == noErr && AudioOutputUnitStart(unit) == noErr;
  }

  // head tracking (AirPods Pro / Max / 3rd generation, macOS 14+): where the head looks turns the speakers
  // the other way, so they stay put. Re-centred slowly: where the head rests is ahead again, as AirPods do.
  id motion = nil; // CMHeadphoneMotionManager
  std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

  void track(bool on) {
    if (@available(macOS 14.0, *)) {
      CMHeadphoneMotionManager* m = motion;
      if (!on) {
        if (m.deviceMotionActive) [m stopDeviceMotionUpdates];
        ring.setYaw(0);
        return;
      }
      if (!m) {
        m = [CMHeadphoneMotionManager new];
        motion = m;
      }
      if (!m.deviceMotionAvailable || m.deviceMotionActive) return;
      AudioRing* r = &ring;
      auto still = alive;
      __block double ref = NAN;
      [m startDeviceMotionUpdatesToQueue:NSOperationQueue.mainQueue
                             withHandler:^(CMDeviceMotion* dm, NSError*) {
                               if (!dm || !*still) return;
                               double yaw = dm.attitude.yaw; // (to the left is positive)
                               if (std::isnan(ref)) ref = yaw;
                               double turned = std::remainder(yaw - ref, 2 * M_PI);
                               ref += turned * 0.002; // (~8 s at its rate)
                               r->setYaw(float(-turned));
                             }];
    }
  }

  ~Impl() {
    *alive = false;
    track(false);
    if (unit) {
      AudioOutputUnitStop(unit);
      AudioUnitUninitialize(unit);
      AudioComponentInstanceDispose(unit);
    }
  }
};

MacAudioOut::MacAudioOut() : impl_(new Impl) { impl_->open(); }
MacAudioOut::~MacAudioOut() = default;
void MacAudioOut::push(int sub, const uint8_t* data, size_t n, double tsUs) { impl_->ring.push(sub, data, n, tsUs); }
std::string MacAudioOut::status() const { return impl_->ring.status(); }
void MacAudioOut::setVolume(float v) { impl_->ring.setVolume(v); }

void MacAudioOut::setSpatial(bool on) {
  impl_->ring.setSpatial(on);
  impl_->track(on);
}

}  // namespace ss
