#include "player_mac.h"

#import <AudioToolbox/AudioToolbox.h>
#import <CoreMotion/CoreMotion.h>
#import <CoreMedia/CoreMedia.h>
#import <VideoToolbox/VideoToolbox.h>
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
#include <deque>
#include "hevc_annexb.h"
#include "pixel_lossless.h"

#include "at_work.h"
#include "audio_ring.h"
#include <cstring>
#include "clock.h"

namespace ss {

/* ------------------------------------------------ picture */

namespace {
// The decoded NV12 frame (H.265) is converted on the GPU; a lossless frame (SLP1) is BGRA sRGB as it came,
// and BGRA is also the non-Metal fallback.
// The decoded frame is letterboxed into the drawable. Scaled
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
                           "}\n"
                           "fragment float4 fsNV12(V i [[stage_in]], texture2d<float> yTex [[texture(0)]], texture2d<float> uvTex [[texture(1)]], constant float4& matrix [[buffer(0)]], constant float4& look [[buffer(1)]]) {\n"
                           "  float2 size = float2(float(yTex.get_width()), float(yTex.get_height()));\n"
                           "  int2 n = int2(clamp(ceil(look.zw - 0.01), float2(1), float2(4)));\n"
                           "  float2 gap = look.zw / (float2(n) * size), start = i.uv - gap * (float2(n) - 1) * 0.5;\n"
                           "  float3 yuv = float3(0);\n"
                           "  for (int b = 0; b < n.y; ++b) for (int a = 0; a < n.x; ++a) {\n"
                           "    float2 pos = start + gap * float2(float(a),float(b));\n"
                           "    yuv += float3(yTex.sample(smp,pos).r, uvTex.sample(smp,pos).rg);\n"
                           "  }\n"
                           "  yuv /= float(n.x*n.y);\n"
                           "  float y = look.y > 0.5 ? (yuv.x * 65535.0/64.0 - 64.0)/876.0 : (yuv.x - 16.0/255.0) * (255.0/219.0);\n"
                           "  float2 uv = look.y > 0.5 ? (yuv.yz * 65535.0/64.0 - 512.0)/896.0 : (yuv.yz - 128.0/255.0) * (255.0/224.0);\n"
                           "  return float4(saturate(float3(y + matrix.x*uv.y, y + matrix.y*uv.x + matrix.z*uv.y, y + matrix.w*uv.x)), 1);\n"
                           "}\n";
}  // namespace

struct MacPlayer::Impl : std::enable_shared_from_this<MacPlayer::Impl> {
  AtWork work; // (as long as it watches)
  CALayer* layer = nil;
  dispatch_queue_t queue = dispatch_queue_create("ss.decode", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  std::mutex inbox;
  struct Encoded { std::vector<uint8_t> data; double capture; bool key; bool lossless; };
  std::deque<Encoded> pendingFrames;
  bool waitForKey = true;
  VTDecompressionSessionRef decoder = nullptr;
  CMVideoFormatDescriptionRef hevcFormat = nullptr;
  bool decodeNeedsKey = true;
  bool scheduled = false, accepting = true;
  double lastKeyAsk = -1e9; // (under inbox) a keyframe asked for at most every 250 ms
  CVPixelBufferRef shown = nullptr;
  id<MTLDevice> device = nil;
  id<MTLCommandQueue> commands = nil;
  id<MTLRenderPipelineState> pipeline = nil, planarPipeline = nil, hdrPipeline = nil;
  CFStringRef outputSpace = kCGColorSpaceITUR_709; // the drawable's colour space: H.265 SDR, PQ or sRGB (lossless)
  CVPixelBufferPoolRef pool = nullptr; // the lossless frames' images
  uint32_t poolWidth = 0, poolHeight = 0;
  CAMetalLayer* metal = nil;
  CVMetalTextureCacheRef cache = nullptr;
  std::function<void(CVPixelBufferRef, double capture)> seen; // (tests: each picture as it goes to the screen)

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
    closeDecoder();
    if (shown) CVPixelBufferRelease(shown);
    if (cache) CFRelease(cache);
    if (pool) CFRelease(pool);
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
    d.fragmentFunction = [lib newFunctionWithName:@"fsNV12"];
    planarPipeline = [device newRenderPipelineStateWithDescriptor:d error:&err];
    d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA16Float;
    hdrPipeline = [device newRenderPipelineStateWithDescriptor:d error:&err];
    commands = [device newCommandQueue];
    if (!pipeline || !planarPipeline || !commands || CVMetalTextureCacheCreate(nullptr, nullptr, device, nullptr, &cache) != kCVReturnSuccess) return false;
    metal = [CAMetalLayer layer];
    metal.device = device;
    metal.pixelFormat = MTLPixelFormatBGRA8Unorm;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceITUR_709);
    metal.colorspace = cs;
    if (cs) CGColorSpaceRelease(cs);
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
    const OSType format = CVPixelBufferGetPixelFormatType(image);
    const bool ten = format == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
    const bool planar = ten || format == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFTypeRef tf=CVBufferGetAttachment(image,kCVImageBufferTransferFunctionKey,nullptr);
    CFTypeRef cp=CVBufferGetAttachment(image,kCVImageBufferColorPrimariesKey,nullptr);
    CFTypeRef mx=CVBufferGetAttachment(image,kCVImageBufferYCbCrMatrixKey,nullptr);
    const bool pq = ten && tf && CFEqual(tf,kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ);
    if (ten && (!pq || !cp || !mx || !CFEqual(cp,kCVImageBufferColorPrimaries_ITU_R_2020) || !CFEqual(mx,kCVImageBufferYCbCrMatrix_ITU_R_2020) || !hdrPipeline)) return false;
    // (the lossless BGRA picture is sRGB, as captured: shown in sRGB, every pixel as it was)
    CFStringRef space = pq ? kCGColorSpaceITUR_2100_PQ : planar ? kCGColorSpaceITUR_709 : kCGColorSpaceSRGB;
    if (space != outputSpace) {
      CGColorSpaceRef cs=CGColorSpaceCreateWithName(space);
      if (!cs) return false;
      metal.colorspace=cs; CGColorSpaceRelease(cs);
      metal.pixelFormat=pq ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
      metal.wantsExtendedDynamicRangeContent=pq;
      outputSpace=space;
    }
    if (!planar && format != kCVPixelFormatType_32BGRA) return false;
    if (planar && CVPixelBufferGetPlaneCount(image) != 2) return false;
    if (!CVPixelBufferGetIOSurface(image)) return false;
    CVMetalTextureRef ref = nullptr, chroma = nullptr;
    if (CVMetalTextureCacheCreateTextureFromImage(nullptr, cache, image, nullptr, planar ? (ten ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm) : MTLPixelFormatBGRA8Unorm, w, h, 0, &ref) != kCVReturnSuccess || !ref) return false;
    if (planar && (CVMetalTextureCacheCreateTextureFromImage(nullptr, cache, image, nullptr, ten ? MTLPixelFormatRG16Unorm : MTLPixelFormatRG8Unorm, CVPixelBufferGetWidthOfPlane(image,1), CVPixelBufferGetHeightOfPlane(image,1), 1, &chroma) != kCVReturnSuccess || !chroma)) {
      CFRelease(ref); return false;
    }
    id<MTLTexture> tex = CVMetalTextureGetTexture(ref);
    id<MTLTexture> uvTex = chroma ? CVMetalTextureGetTexture(chroma) : nil;
    id<CAMetalDrawable> drawable = tex && (!planar || uvTex) ? [metal nextDrawable] : nil;
    if (!drawable) {
      CFRelease(ref); if (chroma) CFRelease(chroma);
      return false;
    }
    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLCommandBuffer> cb = [commands commandBuffer];
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
    if (!cb || !enc) { CFRelease(ref); if (chroma) CFRelease(chroma); return false; }
    // letterbox on whole pixels (at 1:1 each pixel the picture's own)
    double k = std::min(px.width / double(w), px.height / double(h));
    double dw = std::max(1.0, std::round(w * k)), dh = std::max(1.0, std::round(h * k));
    double x0 = std::floor((px.width - dw) / 2), y0 = std::floor((px.height - dh) / 2);
    float rect[4] = {float(x0 / px.width), float(y0 / px.height), float((x0 + dw) / px.width), float((y0 + dh) / px.height)};
    float look[4] = {1.0f, ten ? 1.0f : 0.0f, float(w / dw), float(h / dh)};
    [enc setRenderPipelineState:planar ? (pq ? hdrPipeline : planarPipeline) : pipeline];
    [enc setVertexBytes:rect length:sizeof rect atIndex:0];
    [enc setFragmentTexture:tex atIndex:0];
    if (planar) {
      float matrix[4] = {1.5748f, -0.187324f, -0.468124f, 1.8556f};
      CFTypeRef tag = CVBufferGetAttachment(image, kCVImageBufferYCbCrMatrixKey, nullptr);
      if (tag && CFEqual(tag,kCVImageBufferYCbCrMatrix_ITU_R_601_4)) {
        matrix[0]=1.402f; matrix[1]=-0.344136f; matrix[2]=-0.714136f; matrix[3]=1.772f;
      } else if (tag && CFEqual(tag,kCVImageBufferYCbCrMatrix_ITU_R_2020)) {
        matrix[0]=1.4746f; matrix[1]=-0.164553f; matrix[2]=-0.571353f; matrix[3]=1.8814f;
      }
      [enc setFragmentTexture:uvTex atIndex:1];
      [enc setFragmentBytes:matrix length:sizeof matrix atIndex:0];
      [enc setFragmentBytes:look length:sizeof look atIndex:1];
    } else [enc setFragmentBytes:look length:sizeof look atIndex:0];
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
      if (chroma) CFRelease(chroma);
    }];
    [cb commit];
    CVMetalTextureCacheFlush(cache, 0); // (textures no frame uses any more give their surfaces back)
    return true;
  }

  void closeDecoder() {
    if (decoder) { VTDecompressionSessionWaitForAsynchronousFrames(decoder); VTDecompressionSessionInvalidate(decoder); CFRelease(decoder); decoder=nullptr; }
    if (hevcFormat) { CFRelease(hevcFormat); hevcFormat=nullptr; }
    decodeNeedsKey=true;
  }
  struct Decoded { CVPixelBufferRef image = nullptr; OSStatus status = noErr; };
  static void decodedFrame(void*, void* ref, OSStatus status, VTDecodeInfoFlags, CVImageBufferRef image, CMTime, CMTime) {
    auto* out=static_cast<Decoded*>(ref);
    if (!out) return;
    out->status=status;
    if(status==noErr && image) out->image=CVPixelBufferRetain(image);
  }
  bool configureHevc(const std::vector<hevc::Nal>& nal) {
    const uint8_t* sets[3]={}; size_t sizes[3]={};
    for (auto& n:nal) if(n.type>=32&&n.type<=34){sets[n.type-32]=n.data;sizes[n.type-32]=n.size;}
    if(!sets[0]||!sets[1]||!sets[2]) return false;
    CMVideoFormatDescriptionRef fmt=nullptr;
    if(CMVideoFormatDescriptionCreateFromHEVCParameterSets(nullptr,3,sets,sizes,4,nullptr,&fmt)!=noErr) return false;
    auto dim=CMVideoFormatDescriptionGetDimensions(fmt);
    if(dim.width<=0||dim.height<=0||uint64_t(dim.width)*dim.height>16777216){CFRelease(fmt);return false;}
    if(decoder&&hevcFormat&&CMFormatDescriptionEqual(hevcFormat,fmt)){CFRelease(fmt);return true;}
    const bool main10=hevc::isMain10(nal);
    if (main10 && (!metal || !hdrPipeline)) { CFRelease(fmt); return false; }
    closeDecoder();
    NSDictionary* attrs=@{(__bridge NSString*)kCVPixelBufferPixelFormatTypeKey:@(main10 ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : (metal ? kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange : kCVPixelFormatType_32BGRA)), (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey:@{}, (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey:@YES};
    NSDictionary* spec=@{(__bridge NSString*)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder:@YES};
    VTDecompressionOutputCallbackRecord cb={decodedFrame,nullptr};
    if(VTDecompressionSessionCreate(nullptr,fmt,(__bridge CFDictionaryRef)spec,(__bridge CFDictionaryRef)attrs,&cb,&decoder)!=noErr){CFRelease(fmt);return false;}
    hevcFormat=fmt;
    VTSessionSetProperty(decoder,kVTDecompressionPropertyKey_RealTime,kCFBooleanTrue);
    CFTypeRef hw=nullptr;
    bool accelerated=VTSessionCopyProperty(decoder,kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,nullptr,&hw)==noErr&&hw&&CFEqual(hw,kCFBooleanTrue);
    if(hw) CFRelease(hw);
    {std::lock_guard<std::mutex> l(mu);stats.hardware=accelerated;}
    return true;
  }
  /** A frame could not be decoded: the frames after it cannot be either, so the next one that comes
   *  without being a keyframe asks the sharer for one (push), and the queued ones go. */
  void askKey() {
    decodeNeedsKey = true;
    std::lock_guard<std::mutex> l(inbox);
    if (accepting) waitForKey = true;
  }
  void decode(const std::vector<uint8_t>& data, double capture, bool key) {
    std::vector<hevc::Nal> nal;
    if(!hevc::parse(data.data(),data.size(),nal)){++rejected;askKey();return;}
    if(key && (!hevc::isIrap(nal)||!configureHevc(nal))){++rejected;askKey();return;}
    if(!decoder||(decodeNeedsKey&&!key)){++dropped;return;}
    std::vector<uint8_t> sampleBytes; sampleBytes.reserve(data.size());
    for(auto& n:nal){if(n.type>=32&&n.type<=34)continue;hevc::appendLength(sampleBytes,n.size);sampleBytes.insert(sampleBytes.end(),n.data,n.data+n.size);}
    if(sampleBytes.empty()||sampleBytes.size()>hevc::maxAccessUnit){++rejected;return;}
    CMBlockBufferRef block=nullptr; CMSampleBufferRef sample=nullptr;
    size_t size=sampleBytes.size();
    OSStatus status=CMBlockBufferCreateWithMemoryBlock(nullptr,nullptr,size,kCFAllocatorDefault,nullptr,0,size,0,&block);
    if(status==noErr)status=CMBlockBufferReplaceDataBytes(sampleBytes.data(),block,0,size);
    if(status==noErr)status=CMSampleBufferCreateReady(nullptr,block,hevcFormat,1,0,nullptr,1,&size,&sample);
    Decoded out;
    if(status==noErr)status=VTDecompressionSessionDecodeFrame(decoder,sample,0,&out,nullptr);
    if(status==noErr)status=VTDecompressionSessionWaitForAsynchronousFrames(decoder);
    if(sample)CFRelease(sample);if(block)CFRelease(block);
    // (a dead session – sleep, a GPU change – is made anew at the keyframe)
    if(status!=noErr||out.status!=noErr){++rejected;closeDecoder();askKey();}
    else{decodeNeedsKey=false;if(out.image)show(out.image,capture);}
    if(out.image)CVPixelBufferRelease(out.image);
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
    if (CVPixelBufferPoolCreate(nullptr, nullptr, (__bridge CFDictionaryRef)attrs, &pool) != kCVReturnSuccess) { pool = nullptr; return false; }
    poolWidth = w;
    poolHeight = h;
    return true;
  }
  /** The lossless picture (SLP1): every frame stands alone, decoded into a BGRA image. */
  void decodeLossless(const std::vector<uint8_t>& data, double capture) {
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
      Encoded frame;
      {
        std::lock_guard<std::mutex> lock(inbox);
        if(pendingFrames.empty()){scheduled=false;return;}
        frame=std::move(pendingFrames.front());pendingFrames.pop_front();
      }
      @autoreleasepool {
        if (frame.lossless) decodeLossless(frame.data, frame.capture);
        else decode(frame.data,frame.capture,frame.key);
      }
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
    if (seen) seen(image, capture);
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
  impl_->work.set(true);
  impl_->layer = layer;
  layer.contentsGravity = kCAGravityResizeAspect; // the whole picture, its aspect kept
  layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
  layer.contents = nil;
  impl_->makeMetal(layer);
}

MacPlayer::~MacPlayer() {
  detach();
  impl_->work.set(false);
  [impl_->metal removeFromSuperlayer];
}

void MacPlayer::detach() {
  {
    std::lock_guard<std::mutex> lock(impl_->inbox);
    impl_->accepting = false;
    impl_->pendingFrames.clear();
  }
  dispatch_sync(impl_->queue, ^{});
}

void MacPlayer::push(const uint8_t* data, size_t n, bool key, double captureMs) {
  if(!data){++impl_->rejected;return;}
  // the lossless picture (SLP1): every frame stands alone – only the newest waits
  uint32_t w=0,h=0;
  if(n>=4&&std::memcmp(data,"SLP1",4)==0){
    if(!pixel::dimensions(data,n,w,h)||w>16384||h>16384){++impl_->rejected;return;}
    std::lock_guard<std::mutex> lock(impl_->inbox);
    if(!impl_->accepting)return;
    impl_->dropped+=impl_->pendingFrames.size();
    impl_->pendingFrames.clear();
    impl_->waitForKey=true; // (H.265 after it starts at a keyframe)
    impl_->pendingFrames.push_back({std::vector<uint8_t>(data,data+n),captureMs,true,true});
    if(!impl_->scheduled){impl_->scheduled=true;auto s=impl_;dispatch_async(s->queue,^{s->drain();});}
    return;
  }
  // H.265: one Annex B access unit
  if(n<6||n>hevc::maxAccessUnit||!hevc::startCode(data,n,0)){++impl_->rejected;return;}
  bool ask=false;
  {
    std::lock_guard<std::mutex> lock(impl_->inbox);
    if(!impl_->accepting)return;
    if(impl_->pendingFrames.size()>=4){impl_->dropped+=impl_->pendingFrames.size();impl_->pendingFrames.clear();impl_->waitForKey=true;}
    if(impl_->waitForKey&&!key){
      ++impl_->dropped;
      // one request per 250 ms: every dropped frame asking would make the sharer send keyframe after keyframe
      double now=nowMs(); if(now-impl_->lastKeyAsk>250){impl_->lastKeyAsk=now;ask=true;}
    } else {
      impl_->waitForKey=false;
      impl_->pendingFrames.push_back({std::vector<uint8_t>(data,data+n),captureMs,key,false});
      if(!impl_->scheduled){impl_->scheduled=true;auto s=impl_;dispatch_async(s->queue,^{s->drain();});}
    }
  }
  if(ask&&needKeyframe)needKeyframe(); // (outside the lock: the engine may call back)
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
