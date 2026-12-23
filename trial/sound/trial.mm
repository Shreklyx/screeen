// Which way brings a Mac's own sound sooner: ScreenCaptureKit (as now), or a Core Audio process tap? Both listen at
// once to clicks another process plays. Prints the size of the blocks, how old they are, and which had each click first.
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMedia/CoreMedia.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <mach/mach_time.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <string>
#include <vector>

static double msOf(uint64_t t) {
  static mach_timebase_info_data_t tb = [] { mach_timebase_info_data_t i; mach_timebase_info(&i); return i; }();
  return double(t) * tb.numer / tb.denom / 1e6;
}
static double nowMs() { return msOf(mach_absolute_time()); }
static double at(std::vector<double> v, double q) {
  if (v.empty()) return NAN;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, size_t(q * double(v.size())))];
}

struct Path {
  const char* name;
  std::mutex mu;
  std::map<int, int> sizes;
  long samples = 0, sounding = 0, jumps = 0;
  double rate = 0, lastLoud = -1e9, next = -1;
  std::vector<double> clicks, ages;
  void block(const float* x, size_t n, size_t stride, double first, double r) {
    const double t = nowMs();
    std::lock_guard<std::mutex> l(mu);
    sizes[int(n)]++;
    samples += long(n);
    rate = r;
    if (next > 0 && std::abs(first - next) > 1500 / r) jumps++;
    next = first + double(n) * 1000 / r;
    ages.push_back(t - next);
    for (size_t i = 0; i < n; i++) {
      const float v = std::abs(x[i * stride]);
      if (v > 0) sounding++;
      if (v < 0.2f) continue;
      if (t - lastLoud > 200) clicks.push_back(t);
      lastLoud = t;
    }
  }
  void say() {
    std::lock_guard<std::mutex> l(mu);
    std::string s;
    for (auto& [n, c] : sizes) s += std::to_string(n) + "×" + std::to_string(c) + " ";
    printf("%-18s %.0f Hz, blocks: %s| a block's last sample is %.1f ms old when it comes (p95 %.1f) | %ld samples, %ld not silent, %zu clicks, time jumps %ld\n", name, rate, s.c_str(), at(ages, 0.5), at(ages, 0.95), samples, sounding,
           clicks.size(), jumps);
  }
};
static Path sck{"ScreenCaptureKit"}, tapped{"Core Audio tap"};

@interface Out : NSObject <SCStreamOutput, SCStreamDelegate>
@end
@implementation Out
- (void)stream:(SCStream*)s didOutputSampleBuffer:(CMSampleBufferRef)b ofType:(SCStreamOutputType)type {
  if (type != SCStreamOutputTypeAudio) return;
  AudioBufferList* list = (AudioBufferList*)alloca(sizeof(AudioBufferList) + 8 * sizeof(AudioBuffer));
  CMBlockBufferRef held = nullptr;
  if (CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(b, nullptr, list, sizeof(AudioBufferList) + 8 * sizeof(AudioBuffer), nullptr, nullptr, 0, &held) != noErr) return;
  const auto* f = CMAudioFormatDescriptionGetStreamBasicDescription(CMSampleBufferGetFormatDescription(b));
  sck.block((const float*)list->mBuffers[0].mData, size_t(CMSampleBufferGetNumSamples(b)), list->mNumberBuffers > 1 ? 1 : f->mChannelsPerFrame, CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(b)) * 1000, f->mSampleRate);
  if (held) CFRelease(held);
}
- (void)stream:(SCStream*)s didStopWithError:(NSError*)e { printf("ScreenCaptureKit stopped: %s\n", e.description.UTF8String); }
@end

template <class T> static OSStatus get(AudioObjectID o, AudioObjectPropertySelector p, T& v, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  AudioObjectPropertyAddress a = {p, scope, kAudioObjectPropertyElementMain};
  UInt32 n = sizeof v;
  return AudioObjectGetPropertyData(o, &a, 0, nullptr, &n, &v);
}

API_AVAILABLE(macos(14.2)) static void startTap(UInt32 frames) {
  AudioObjectID out = 0, tap = 0, dev = 0;
  get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, out);
  CFStringRef uid = nullptr, name = nullptr;
  Float64 rate = 0;
  UInt32 own = 0;
  get(out, kAudioDevicePropertyDeviceUID, uid);
  get(out, kAudioObjectPropertyName, name);
  get(out, kAudioDevicePropertyNominalSampleRate, rate);
  get(out, kAudioDevicePropertyBufferFrameSize, own);
  printf("output: %s, %.0f Hz, %u samples at a time\n", name ? [(__bridge NSString*)name UTF8String] : "none", rate, own);
  CATapDescription* d = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses:@[]];
  d.name = @"trial";
  d.privateTap = YES;
  OSStatus s = AudioHardwareCreateProcessTap(d, &tap);
  AudioStreamBasicDescription f = {};
  get(tap, kAudioTapPropertyFormat, f);
  printf("tap: %d, %.0f Hz, %u channels, flags %x\n", int(s), f.mSampleRate, f.mChannelsPerFrame, f.mFormatFlags);
  NSMutableDictionary* a = [@{
    @(kAudioAggregateDeviceNameKey) : @"trial", @(kAudioAggregateDeviceUIDKey) : NSUUID.UUID.UUIDString, @(kAudioAggregateDeviceIsPrivateKey) : @YES,
    @(kAudioAggregateDeviceTapAutoStartKey) : @YES, @(kAudioAggregateDeviceTapListKey) : @[ @{@(kAudioSubTapUIDKey) : d.UUID.UUIDString} ],
  } mutableCopy];
  if (uid && !getenv("NO_DEVICE")) {
    a[@(kAudioAggregateDeviceMainSubDeviceKey)] = (__bridge NSString*)uid;
    a[@(kAudioAggregateDeviceSubDeviceListKey)] = @[ @{@(kAudioSubDeviceUIDKey) : (__bridge NSString*)uid} ];
  }
  s = AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)a, &dev);
  AudioObjectPropertyAddress size = {kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  OSStatus z = AudioObjectSetPropertyData(dev, &size, 0, nullptr, sizeof frames, &frames);
  UInt32 now = 0;
  Float64 r = 0;
  get(dev, kAudioDevicePropertyBufferFrameSize, now);
  get(dev, kAudioDevicePropertyNominalSampleRate, r);
  AudioDeviceIOProcID proc = nullptr;
  const double hz = r > 0 ? r : 48000;
  OSStatus p = AudioDeviceCreateIOProcIDWithBlock(&proc, dev, nil, ^(const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp* when, AudioBufferList*, const AudioTimeStamp*) {
    if (!in || !in->mNumberBuffers) return;
    const AudioBuffer& b = in->mBuffers[in->mNumberBuffers - 1]; // (the tap comes after the device's own inputs)
    if (!b.mData || !b.mNumberChannels) return;
    tapped.block((const float*)b.mData, b.mDataByteSize / 4 / b.mNumberChannels, b.mNumberChannels, msOf(when->mHostTime), hz);
  });
  OSStatus go = AudioDeviceStart(dev, proc);
  printf("aggregate: %d, %.0f Hz, %u samples at a time (asked for %u: %d), proc %d, start %d\n", int(s), r, now, frames, int(z), int(p), int(go));
}

int main(int argc, char** argv) {
  @autoreleasepool {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    printf("== %s\n", argc > 1 ? argv[1] : "");
    // clicks: 1 ms every half second
    const int rate = 48000, seconds = 14;
    NSMutableData* wav = [NSMutableData data];
    auto u32 = [&](uint32_t v) { [wav appendBytes:&v length:4]; };
    auto u16 = [&](uint16_t v) { [wav appendBytes:&v length:2]; };
    [wav appendBytes:"RIFF" length:4]; u32(36 + rate * seconds * 4); [wav appendBytes:"WAVEfmt " length:8]; u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
    [wav appendBytes:"data" length:4]; u32(rate * seconds * 4);
    for (int i = 0; i < rate * seconds; i++) { const int16_t v = i % (rate / 2) < 48 ? 26000 : 0; u16(uint16_t(v)); u16(uint16_t(v)); }
    NSString* file = [NSTemporaryDirectory() stringByAppendingPathComponent:@"clicks.wav"];
    [wav writeToFile:file atomically:YES];

    static Out* out = [Out new];
    static SCStream* stream;
    [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* c, NSError* e) {
      if (!c.displays.count) { printf("ScreenCaptureKit: %s\n", e ? e.description.UTF8String : "no display"); return; }
      SCStreamConfiguration* cfg = [SCStreamConfiguration new];
      cfg.width = 64; cfg.height = 64; cfg.minimumFrameInterval = CMTimeMake(1, 1);
      cfg.capturesAudio = YES; cfg.sampleRate = 48000; cfg.channelCount = 2;
      stream = [[SCStream alloc] initWithFilter:[[SCContentFilter alloc] initWithDisplay:c.displays[0] excludingWindows:@[]] configuration:cfg delegate:out];
      [stream addStreamOutput:out type:SCStreamOutputTypeAudio sampleHandlerQueue:dispatch_queue_create("sck", DISPATCH_QUEUE_SERIAL) error:nil];
      [stream startCaptureWithCompletionHandler:^(NSError* x) { if (x) printf("ScreenCaptureKit: %s\n", x.description.UTF8String); }];
    }];
    if (@available(macOS 14.2, *)) startTap(argc > 2 ? UInt32(atoi(argv[2])) : 128);
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:2]];
    NSTask* play = [NSTask launchedTaskWithLaunchPath:@"/usr/bin/afplay" arguments:@[ file ]];
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:10]];
    [play terminate];
    sck.say();
    tapped.say();
    std::vector<double> sooner;
    for (double c : sck.clicks) {
      double best = NAN;
      for (double t : tapped.clicks) if (std::isnan(best) || std::abs(t - c) < std::abs(best - c)) best = t;
      if (std::abs(best - c) < 200) sooner.push_back(c - best);
    }
    printf("the tap has a click sooner by: p50 %.1f ms, least %.1f, most %.1f (%zu clicks)\n", at(sooner, 0.5), at(sooner, 0), at(sooner, 1), sooner.size());
  }
  return 0;
}
