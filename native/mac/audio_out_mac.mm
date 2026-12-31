#include "audio_out_mac.h"

#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMotion/CoreMotion.h>
#import <Foundation/Foundation.h>

#include <atomic>
#include <cmath>
#include <mutex>

#include "audio_ring.h"

namespace ss {

namespace {

constexpr int64_t kLookMs = 500;     // so often the output is looked at: another one chosen, one that got stuck
constexpr double kStuckMs = 1500;    // one that runs, and has asked for nothing for so long, is opened anew
constexpr double kAgainMs = 1000;    // what did not work is tried again so much later

/** Core Audio's own number: its four letters where it is made of them ('!hog'), as its headers write it. */
std::string codeOf(OSStatus status) {
  const uint32_t v = uint32_t(status);
  char c[5] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v), 0};
  for (int i = 0; i < 4; ++i)
    if (c[i] < 0x20 || c[i] > 0x7e) return std::to_string(status);
  return "'" + std::string(c) + "'";
}

/** What a call answered: the step that did not work, or – where the number says so – the reason. */
sound::Failure failure(const char* step, OSStatus status) {
  const char* why = step;
  switch (status) {
    case kAudioDevicePermissionsError: why = "busy"; break; // (another program has it for itself: "hog mode")
    case kAudioHardwareBadDeviceError:
    case kAudioHardwareBadObjectError: why = "gone"; break;
    case kAudioDeviceUnsupportedFormatError:
    case kAudioUnitErr_FormatNotSupported: why = "format"; break;
    case kAudioHardwareNotRunningError: why = "service"; break;
    default: break;
  }
  return {why, codeOf(status)};
}

AudioObjectPropertyAddress at(AudioObjectPropertySelector what, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  return {what, scope, 0}; // (0: the main element – its name changed between the systems' headers)
}

/** The output that is chosen in macOS (none: 0). */
AudioObjectID chosen() {
  AudioObjectID device = 0;
  UInt32 size = sizeof device;
  const AudioObjectPropertyAddress what = at(kAudioHardwarePropertyDefaultOutputDevice);
  return AudioObjectGetPropertyData(kAudioObjectSystemObject, &what, 0, nullptr, &size, &device) == noErr ? device : 0;
}

double rateOf(AudioObjectID device) {
  Float64 rate = 0;
  UInt32 size = sizeof rate;
  const AudioObjectPropertyAddress what = at(kAudioDevicePropertyNominalSampleRate);
  return AudioObjectGetPropertyData(device, &what, 0, nullptr, &size, &rate) == noErr ? rate : 0;
}

/** Its own sound is off, or its volume all the way down – only looked at: that is the user's own business. */
bool silenced(AudioObjectID device) {
  UInt32 muted = 0, size = sizeof muted;
  const AudioObjectPropertyAddress mute = at(kAudioDevicePropertyMute, kAudioObjectPropertyScopeOutput);
  if (AudioObjectHasProperty(device, &mute) && AudioObjectGetPropertyData(device, &mute, 0, nullptr, &size, &muted) == noErr && muted) return true;
  Float32 volume = 1;
  size = sizeof volume;
  // (kAudioHardwareServiceDeviceProperty_VirtualMainVolume, the one the menu bar's slider moves: named otherwise before macOS 12)
  const AudioObjectPropertyAddress loud = at('vmvc', kAudioObjectPropertyScopeOutput);
  return AudioObjectHasProperty(device, &loud) && AudioObjectGetPropertyData(device, &loud, 0, nullptr, &size, &volume) == noErr && volume <= 0;
}

}  // namespace

struct MacAudioOut::Impl : std::enable_shared_from_this<MacAudioOut::Impl> {
  AudioRing ring;
  // everything about the output happens here, never on the app's own thread: an output may take a second to wake up
  dispatch_queue_t queue = dispatch_queue_create("ss.audio.out", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
  dispatch_source_t timer = nil;
  AudioUnit unit = nullptr;
  int channels = 2, rate = 48000; // what the output is given
  AudioObjectID device = 0;       // the one it was opened for, and its own rate then
  double deviceRate = 0, openedAt = 0, againAt = 0;
  int deviceChannels = 0;
  mutable std::mutex mu;
  sound::Output now; // (under mu)

  /** The output takes the next moment's sound: on its own thread, which must never wait for anything of ours. */
  static OSStatus render(void* ref, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
    auto* self = static_cast<Impl*>(ref);
    self->ring.pull(static_cast<float*>(io->mBuffers[0].mData), self->channels, int(frames), self->rate);
    return noErr;
  }

  void start() {
    std::weak_ptr<Impl> self = weak_from_this();
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, uint64_t(kLookMs) * NSEC_PER_MSEC, 50 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(timer, ^{
      if (auto me = self.lock()) me->look();
    });
    dispatch_resume(timer);
  }

  /** Now and then: is the output still the chosen one, as it was, and does it ask for sound? */
  void look() {
    const double t = sound::nowMs();
    const AudioObjectID wanted = chosen();
    if (unit) {
      const bool another = wanted != device || (wanted && (rateOf(wanted) != deviceRate || int(formatOf(unit).mChannelsPerFrame) != deviceChannels));
      const double asked = std::max(ring.flow().askedAt, openedAt);
      if (!another && t - asked > kStuckMs) return failed({"stalled", ""}, t);
      if (another) {
        close();
        againAt = 0;
      }
    }
    if (!unit && t >= againAt) {
      if (!wanted) return failed({"output", ""}, t);
      const sound::Failure why = open(wanted);
      if (why) return failed(why, t);
      openedAt = sound::nowMs();
      std::lock_guard<std::mutex> l(mu);
      now.open = true;
      now.why = {};
      now.rate = int(deviceRate);
      now.channels = channels;
      ++now.opened;
    }
    if (unit) {
      const bool quiet = silenced(device);
      std::lock_guard<std::mutex> l(mu);
      now.muted = quiet;
    }
  }

  void failed(const sound::Failure& why, double t) {
    close();
    againAt = t + (why.step == "stalled" ? 0 : kAgainMs - double(kLookMs) / 2);
    std::lock_guard<std::mutex> l(mu);
    now.open = false;
    now.muted = false;
    now.why = why;
  }

  /** The output's own format (nothing in it: it cannot be read). */
  static AudioStreamBasicDescription formatOf(AudioUnit unit) {
    AudioStreamBasicDescription f = {};
    UInt32 size = sizeof f;
    if (AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &f, &size) != noErr) f = {};
    return f;
  }

  /** Opens the output that is chosen now and starts it. No step: it runs. */
  sound::Failure open(AudioObjectID wanted) {
    device = wanted;
    deviceRate = rateOf(wanted);
    const AudioComponentDescription d = {kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
    const AudioComponent comp = AudioComponentFindNext(nullptr, &d);
    if (!comp) return {"service", ""};
    if (const OSStatus s = AudioComponentInstanceNew(comp, &unit); s != noErr) return unit = nullptr, failure("open", s);
    // the device's channel count (2 for most; 6 / 8 for surround outputs) and rate: at its own rate every sample is the one
    // that was sent. Where it cannot be read, or is one we have no sound for (faster than 192 kHz, no whole number), it gets
    // 48 kHz stereo, and macOS converts – before, such an output stayed silent and nobody was told
    const AudioStreamBasicDescription dev = formatOf(unit);
    deviceChannels = int(dev.mChannelsPerFrame);
    const bool known = dev.mChannelsPerFrame >= 1 && dev.mSampleRate >= 8000 && dev.mSampleRate <= 192000 && std::trunc(dev.mSampleRate) == dev.mSampleRate;
    sound::Failure why = give(known ? int(dev.mSampleRate) : 48000, known ? int(std::min<UInt32>(8, dev.mChannelsPerFrame)) : 2);
    if (why && known && (rate != 48000 || channels != 2)) why = give(48000, 2); // (… and where it does not take its own)
    if (why) return why;
    const AURenderCallbackStruct cb = {render, this};
    if (const OSStatus s = AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb); s != noErr) return failure("event", s);
    // a small device buffer: ~1.3 ms (the sound buffer waits one of these and a packet: ~4 ms)
    const UInt32 frames = 64;
    AudioUnitSetProperty(unit, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Global, 0, &frames, sizeof frames);
    if (const OSStatus s = AudioUnitInitialize(unit); s != noErr) return failure("open", s);
    if (const OSStatus s = AudioOutputUnitStart(unit); s != noErr) return failure("start", s);
    return {};
  }

  sound::Failure give(int hz, int n) {
    rate = hz;
    channels = n;
    AudioStreamBasicDescription fmt = {};
    fmt.mSampleRate = rate;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    fmt.mChannelsPerFrame = UInt32(channels);
    fmt.mBitsPerChannel = 32;
    fmt.mBytesPerFrame = fmt.mBytesPerPacket = UInt32(4 * channels);
    fmt.mFramesPerPacket = 1;
    const OSStatus s = AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &fmt, sizeof fmt);
    return s == noErr ? sound::Failure{} : failure("format", s);
  }

  void close() {
    if (!unit) return;
    AudioOutputUnitStop(unit); // (after this nothing is asked for any more)
    AudioUnitUninitialize(unit);
    AudioComponentInstanceDispose(unit);
    unit = nullptr;
    std::lock_guard<std::mutex> l(mu);
    now.open = false;
  }

  void stop() {
    dispatch_sync(queue, ^{
      if (timer) dispatch_source_cancel(timer);
      timer = nil;
      close();
    });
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
};

MacAudioOut::MacAudioOut() : impl_(std::make_shared<Impl>()) { impl_->start(); }
MacAudioOut::~MacAudioOut() {
  *impl_->alive = false;
  impl_->track(false);
  impl_->stop();
}
void MacAudioOut::push(int sub, const uint8_t* data, size_t n, double tsUs) { impl_->ring.push(sub, data, n, tsUs); }
std::string MacAudioOut::status() const { return impl_->ring.status(); }
void MacAudioOut::setVolume(float v) { impl_->ring.setVolume(v); }

void MacAudioOut::setSpatial(bool on) {
  impl_->ring.setSpatial(on);
  impl_->track(on);
}

sound::Flow MacAudioOut::flow() const { return impl_->ring.flow(); }
sound::Output MacAudioOut::output() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  return impl_->now;
}

}  // namespace ss
