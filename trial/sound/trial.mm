// Which way brings a Mac's own sound sooner: ScreenCaptureKit (as now), or a Core Audio process tap? A second process
// plays clicks and writes down when each is due at the speaker; both ways listen at once. Prints the blocks' sizes, how
// long after that time a click is here, and how old the oldest sample of a block is (what a player has to wait for).
#import <AppKit/AppKit.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMedia/CoreMedia.h>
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
template <class T> static OSStatus get(AudioObjectID o, AudioObjectPropertySelector p, T& v, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  AudioObjectPropertyAddress a = {p, scope, kAudioObjectPropertyElementMain};
  UInt32 n = sizeof v;
  return AudioObjectGetPropertyData(o, &a, 0, nullptr, &n, &v);
}

struct Path {
  std::string name;
  std::mutex mu;
  std::map<int, int> sizes;
  long sounding = 0, jumps = 0, pictures = 0;
  double rate = 0, lastLoud = -1e9, next = -1;
  struct Click { double stamp, here; };
  std::vector<Click> clicks;
  std::vector<std::pair<double, double>> blocks; // the first sample's stamp, when it came
  void block(const float* x, size_t n, size_t stride, double first, double r) {
    const double t = nowMs();
    std::lock_guard<std::mutex> l(mu);
    sizes[int(n)]++;
    rate = r;
    if (next > 0 && std::abs(first - next) > 1500 / r) jumps++;
    next = first + double(n) * 1000 / r;
    blocks.push_back({first, t});
    for (size_t i = 0; i < n; i++) {
      const float v = std::abs(x[i * stride]);
      if (v > 0) sounding++;
      if (v < 0.2f) continue;
      const double stamp = first + double(i) * 1000 / r;
      if (stamp - lastLoud > 200) clicks.push_back({stamp, t});
      lastLoud = stamp;
    }
  }
  void say(const std::vector<double>& due) {
    std::lock_guard<std::mutex> l(mu);
    std::string s;
    for (auto& [n, c] : sizes) s += std::to_string(n) + "×" + std::to_string(c) + " ";
    std::vector<double> here, shift, oldest;
    for (auto& c : clicks) {
      double best = NAN;
      for (double d : due) if (std::isnan(best) || std::abs(d - c.here) < std::abs(best - c.here)) best = d;
      if (std::isnan(best) || std::abs(best - c.here) > 200) continue;
      here.push_back(c.here - best);
      shift.push_back(best - c.stamp);
    }
    const double by = at(shift, 0.5);
    if (!shift.empty()) for (auto& [first, t] : blocks) oldest.push_back(t - (first + by));
    printf("%-34s %.0f Hz, blocks %s| %zu clicks, here %.1f ms after they are due (p95 %.1f) | a block's oldest sample: %.1f ms after (p95 %.1f, p99 %.1f) | stamps %.1f ms off, %ld samples not silent, jumps %ld, pictures %ld\n", name.c_str(), rate,
           s.c_str(), here.size(), at(here, 0.5), at(here, 0.95), at(oldest, 0.5), at(oldest, 0.95), at(oldest, 0.99), by, sounding, jumps, pictures);
  }
};
static Path sck;

@interface Out : NSObject <SCStreamOutput, SCStreamDelegate>
@end
@implementation Out
- (void)stream:(SCStream*)s didOutputSampleBuffer:(CMSampleBufferRef)b ofType:(SCStreamOutputType)type {
  if (type != SCStreamOutputTypeAudio) { sck.pictures++; return; }
  AudioBufferList* list = (AudioBufferList*)alloca(sizeof(AudioBufferList) + 8 * sizeof(AudioBuffer));
  CMBlockBufferRef held = nullptr;
  if (CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(b, nullptr, list, sizeof(AudioBufferList) + 8 * sizeof(AudioBuffer), nullptr, nullptr, 0, &held) != noErr) return;
  const auto* f = CMAudioFormatDescriptionGetStreamBasicDescription(CMSampleBufferGetFormatDescription(b));
  sck.block((const float*)list->mBuffers[0].mData, size_t(CMSampleBufferGetNumSamples(b)), list->mNumberBuffers > 1 ? 1 : f->mChannelsPerFrame, CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(b)) * 1000, f->mSampleRate);
  if (held) CFRelease(held);
}
- (void)stream:(SCStream*)s didStopWithError:(NSError*)e { printf("ScreenCaptureKit stopped: %s\n", e.description.UTF8String); }
@end

static void spin(double s) { [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:s]]; }

/** The second process: 1 ms clicks every half second on the default output; when each is due at the speaker goes to stdout. */
static int player(double seconds) {
  AudioObjectID out = 0;
  get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, out);
  Float64 rate = 48000;
  get(out, kAudioDevicePropertyNominalSampleRate, rate);
  static std::mutex mu;
  static std::vector<double> due;
  __block long long at = 0;
  const long long half = (long long)(rate / 2);
  AudioDeviceIOProcID proc = nullptr;
  AudioDeviceCreateIOProcIDWithBlock(&proc, out, nil, ^(const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*, AudioBufferList* o, const AudioTimeStamp* when) {
    UInt32 frames = 0;
    for (UInt32 b = 0; b < o->mNumberBuffers; b++) {
      AudioBuffer& x = o->mBuffers[b];
      frames = x.mDataByteSize / 4 / std::max(1u, x.mNumberChannels);
      for (UInt32 i = 0; i < frames; i++) for (UInt32 c = 0; c < x.mNumberChannels; c++) ((float*)x.mData)[i * x.mNumberChannels + c] = (at + i) % half < rate / 1000 ? 0.8f : 0;
    }
    for (UInt32 i = 0; i < frames; i++) if ((at + i) % half == 0) { std::lock_guard<std::mutex> l(mu); due.push_back(msOf(when->mHostTime) + i * 1000 / rate); }
    at += frames;
  });
  AudioDeviceStart(out, proc);
  spin(seconds);
  AudioDeviceStop(out, proc);
  for (double d : due) printf("%.4f\n", d);
  return 0;
}

API_AVAILABLE(macos(14.2)) static void tapRound(const char* name, UInt32 frames, bool withDevice, double seconds, bool alsoSck) {
  AudioObjectID out = 0, tap = 0, dev = 0;
  get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, out);
  CFStringRef uid = nullptr, title = nullptr;
  Float64 rate = 0, r = 0;
  UInt32 own = 0, now = 0, latency = 0, safety = 0;
  get(out, kAudioDevicePropertyDeviceUID, uid);
  get(out, kAudioObjectPropertyName, title);
  get(out, kAudioDevicePropertyNominalSampleRate, rate);
  get(out, kAudioDevicePropertyBufferFrameSize, own);
  get(out, kAudioDevicePropertyLatency, latency, kAudioObjectPropertyScopeOutput);
  get(out, kAudioDevicePropertySafetyOffset, safety, kAudioObjectPropertyScopeOutput);
  CATapDescription* d = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses:@[]];
  d.name = @"trial";
  d.privateTap = YES;
  OSStatus s = AudioHardwareCreateProcessTap(d, &tap);
  NSMutableDictionary* a = [@{
    @(kAudioAggregateDeviceNameKey) : @"trial", @(kAudioAggregateDeviceUIDKey) : NSUUID.UUID.UUIDString, @(kAudioAggregateDeviceIsPrivateKey) : @YES,
    @(kAudioAggregateDeviceTapAutoStartKey) : @YES, @(kAudioAggregateDeviceTapListKey) : @[ @{@(kAudioSubTapUIDKey) : d.UUID.UUIDString} ],
  } mutableCopy];
  if (uid && withDevice) {
    a[@(kAudioAggregateDeviceMainSubDeviceKey)] = (__bridge NSString*)uid;
    a[@(kAudioAggregateDeviceSubDeviceListKey)] = @[ @{@(kAudioSubDeviceUIDKey) : (__bridge NSString*)uid} ];
  }
  OSStatus g = AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)a, &dev);
  AudioObjectPropertyAddress size = {kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  OSStatus z = AudioObjectSetPropertyData(dev, &size, 0, nullptr, sizeof frames, &frames);
  get(dev, kAudioDevicePropertyBufferFrameSize, now);
  get(dev, kAudioDevicePropertyNominalSampleRate, r);
  Path tapped;
  tapped.name = name;
  Path* into = &tapped;
  const double hz = r > 0 ? r : 48000;
  AudioDeviceIOProcID proc = nullptr;
  OSStatus p = AudioDeviceCreateIOProcIDWithBlock(&proc, dev, nil, ^(const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp* when, AudioBufferList*, const AudioTimeStamp*) {
    if (!in || !in->mNumberBuffers) return;
    const AudioBuffer& b = in->mBuffers[in->mNumberBuffers - 1]; // (the tap comes after the device's own inputs)
    if (b.mData && b.mNumberChannels) into->block((const float*)b.mData, b.mDataByteSize / 4 / b.mNumberChannels, b.mNumberChannels, msOf(when->mHostTime), hz);
  });
  OSStatus go = AudioDeviceStart(dev, proc);
  printf("-- output \"%s\" %.0f Hz, %u at a time, latency %u, safety %u | tap %d, aggregate %d (%.0f Hz, %u at a time, asked for %u: %d), proc %d, start %d\n", title ? [(__bridge NSString*)title UTF8String] : "none", rate, own, latency, safety, int(s), int(g), r, now, frames,
         int(z), int(p), int(go));
  spin(1);
  { std::lock_guard<std::mutex> l(sck.mu); sck.sizes.clear(); sck.clicks.clear(); sck.blocks.clear(); sck.sounding = sck.jumps = 0; sck.next = -1; }
  NSTask* play = [NSTask new];
  play.executableURL = NSBundle.mainBundle.executableURL;
  play.arguments = @[ @"player", [NSString stringWithFormat:@"%.1f", seconds] ];
  NSPipe* pipe = [NSPipe pipe];
  play.standardOutput = pipe;
  [play launchAndReturnError:nil];
  spin(seconds + 0.5);
  NSString* text = [[NSString alloc] initWithData:[pipe.fileHandleForReading readDataToEndOfFile] encoding:NSUTF8StringEncoding];
  std::vector<double> due;
  for (NSString* line in [text componentsSeparatedByString:@"\n"]) if (line.length) due.push_back(line.doubleValue);
  AudioDeviceStop(dev, proc);
  AudioDeviceDestroyIOProcID(dev, proc);
  AudioHardwareDestroyAggregateDevice(dev);
  AudioHardwareDestroyProcessTap(tap);
  if (alsoSck) sck.say(due);
  tapped.say(due);
}

int main(int argc, char** argv) {
  @autoreleasepool {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc > 2 && !strcmp(argv[1], "player")) return player(atof(argv[2]));
    printf("== %s\n", argc > 1 ? argv[1] : "");
    [NSApplication sharedApplication].activationPolicy = NSApplicationActivationPolicyAccessory;
    static Out* out = [Out new];
    static SCStream* stream;
    sck.name = "ScreenCaptureKit";
    [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* c, NSError* e) {
      printf("ScreenCaptureKit: %zu displays%s\n", size_t(c.displays.count), e ? e.description.UTF8String : "");
      if (!c.displays.count) return;
      SCStreamConfiguration* cfg = [SCStreamConfiguration new];
      cfg.width = 1280; cfg.height = 720; cfg.minimumFrameInterval = CMTimeMake(1, 60);
      cfg.capturesAudio = YES; cfg.excludesCurrentProcessAudio = YES; cfg.sampleRate = 48000; cfg.channelCount = 2;
      stream = [[SCStream alloc] initWithFilter:[[SCContentFilter alloc] initWithDisplay:c.displays[0] excludingWindows:@[]] configuration:cfg delegate:out];
      [stream addStreamOutput:out type:SCStreamOutputTypeScreen sampleHandlerQueue:dispatch_queue_create("sckv", DISPATCH_QUEUE_SERIAL) error:nil];
      [stream addStreamOutput:out type:SCStreamOutputTypeAudio sampleHandlerQueue:dispatch_queue_create("sck", DISPATCH_QUEUE_SERIAL) error:nil];
      [stream startCaptureWithCompletionHandler:^(NSError* x) { printf("ScreenCaptureKit: %s\n", x ? x.description.UTF8String : "started"); }];
    }];
    spin(2);
    if (@available(macOS 14.2, *)) {
      tapRound("tap with the output, 128", 128, true, 8, true);
      tapRound("tap alone, 128", 128, false, 8, true);
      tapRound("tap alone, 64", 64, false, 6, false);
      tapRound("tap alone, 512", 512, false, 6, false);
    }
  }
  return 0;
}
