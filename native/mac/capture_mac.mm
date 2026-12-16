#include "capture_mac.h"

#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/hid/IOHIDLib.h>
#import <IOKit/hidsystem/IOHIDLib.h>

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <bitset>
#include <chrono>
#include <future>
#include <thread>

namespace ss {

namespace {

constexpr uint32_t kPageDesktop = 0x01, kPageKeyboard = 0x07, kPageButton = 0x09, kPageConsumer = 0x0C;
constexpr uint32_t kUsageX = 0x30, kUsageY = 0x31, kUsageWheel = 0x38, kUsagePan = 0x238;

CFDictionaryRef matching(int page, int usage) {
  CFMutableDictionaryRef d = CFDictionaryCreateMutable(kCFAllocatorDefault, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFNumberRef p = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &page);
  CFNumberRef u = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &usage);
  CFDictionarySetValue(d, CFSTR(kIOHIDDeviceUsagePageKey), p);
  CFDictionarySetValue(d, CFSTR(kIOHIDDeviceUsageKey), u);
  CFRelease(p);
  CFRelease(u);
  return d;
}

/** A manager for these devices, or null. */
IOHIDManagerRef makeManager(std::initializer_list<std::pair<int, int>> devices) {
  IOHIDManagerRef m = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
  if (!m) return nullptr;
  CFMutableArrayRef list = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
  for (const auto& d : devices) {
    CFDictionaryRef one = matching(d.first, d.second);
    CFArrayAppendValue(list, one);
    CFRelease(one);
  }
  IOHIDManagerSetDeviceMatchingMultiple(m, list);
  CFRelease(list);
  return m;
}

int16_t clamp16(long long v) { return int16_t(std::clamp<long long>(v, -32768, 32767)); }

} // namespace

struct MacInputCapture::Impl {
  std::function<void(const input::Event&)> send;
  std::function<void()> release;
  Options opt;
  IOHIDManagerRef keyboard = nullptr, mouse = nullptr;
  std::thread thread;
  CFRunLoopRef loop = nullptr;
  CFRunLoopObserverRef observer = nullptr;
  std::atomic<long long> count{0};
  std::atomic<bool> done{true}; // (the thread has let go of its loop)

  // (the capture's thread only)
  std::bitset<256> held;
  bool released = false;
  long long pendX = 0, pendY = 0;
  bool hasX = false, hasY = false;
  uint64_t pendTs = 0;

  void out(const input::Event& e) {
    ++count;
    send(e);
  }

  /** The X and Y of one report as one move (they come one after the other with the same time). */
  void flushMove() {
    if (!hasX && !hasY) return;
    input::Event e;
    e.type = input::kMoveRel;
    e.a = clamp16(pendX);
    e.b = clamp16(pendY);
    pendX = pendY = 0;
    hasX = hasY = false;
    if (e.a || e.b) out(e);
  }

  void onValue(IOHIDValueRef value) {
    IOHIDElementRef el = IOHIDValueGetElement(value);
    if (!el) return;
    const uint32_t page = IOHIDElementGetUsagePage(el), usage = IOHIDElementGetUsage(el);
    const long long v = IOHIDValueGetIntegerValue(value);
    const uint64_t ts = IOHIDValueGetTimeStamp(value);
    if (page == kPageDesktop && (usage == kUsageX || usage == kUsageY)) {
      if (!opt.mouse || !IOHIDElementIsRelative(el)) return; // (a tablet's absolute place: not a mouse's motion)
      bool& has = usage == kUsageX ? hasX : hasY;
      if ((hasX || hasY) && (ts != pendTs || has)) flushMove(); // (a new report)
      (usage == kUsageX ? pendX : pendY) += v;
      has = true;
      pendTs = ts;
      return;
    }
    flushMove(); // (the order stays: a move before the click that followed it)
    input::Event e;
    if (page == kPageKeyboard) {
      if (!opt.keyboard || usage < 0x04 || usage > 0xE7) return; // (0–3: the keyboard's error states)
      const bool down = v != 0;
      if (held[usage] == down) return; // (only changes: a key reported twice is pressed once)
      held[usage] = down;
      if (held[0xE0] && held[0xE2]) { // left Ctrl + left Option: back to this Mac (that key is not sent)
        if (!released) {
          released = true;
          if (release) release();
        }
        return;
      }
      e.type = input::kKey;
      e.a = int(usage);
      e.b = down;
      return out(e);
    }
    if (!opt.mouse) return;
    if (page == kPageButton && usage >= 1 && usage <= 5) {
      static const input::Button map[] = {input::kLeft, input::kRight, input::kMiddle, input::kBack, input::kForward};
      e.type = input::kButton;
      e.a = map[usage - 1];
      e.b = v != 0;
      return out(e);
    }
    if (page == kPageDesktop && usage == kUsageWheel && v) {
      e.type = input::kWheel;
      e.a = clamp16(v * 120); // (a notch: 120, as on Windows; up is positive on both)
      return out(e);
    }
    if (page == kPageConsumer && usage == kUsagePan && v) {
      e.type = input::kWheel;
      e.b = clamp16(v * 120);
      return out(e);
    }
  }

  static void callback(void* ctx, IOReturn, void*, IOHIDValueRef value) { static_cast<Impl*>(ctx)->onValue(value); }
};

MacInputCapture::MacInputCapture(std::function<void(const input::Event&)> send, std::function<void()> release) : impl_(new Impl) {
  impl_->send = std::move(send);
  impl_->release = std::move(release);
}

MacInputCapture::~MacInputCapture() { stop(); }

std::string MacInputCapture::keyboardAccess() {
  switch (IOHIDCheckAccess(kIOHIDRequestTypeListenEvent)) {
    case kIOHIDAccessTypeGranted: return "granted";
    case kIOHIDAccessTypeDenied: return "denied";
    default: return "unknown";
  }
}

void MacInputCapture::requestKeyboardAccess() { IOHIDRequestAccess(kIOHIDRequestTypeListenEvent); }

long long MacInputCapture::sent() const { return impl_->count.load(); }

std::string MacInputCapture::start(const Options& o) {
  stop();
  Impl* d = impl_.get();
  d->opt = o;
  d->held.reset();
  d->released = false;
  d->hasX = d->hasY = false;
  d->pendX = d->pendY = 0;
  d->count = 0;
  // each kind its own manager: one that cannot be opened (the keyboard without Input Monitoring) does not take the
  // other with it
  if (o.keyboard && keyboardAccess() == "granted") {
    d->keyboard = makeManager({{kPageDesktop, 0x06}, {kPageDesktop, 0x07}}); // keyboards, keypads
    if (d->keyboard) IOHIDManagerRegisterInputValueCallback(d->keyboard, &Impl::callback, d);
  }
  if (o.mouse) {
    d->mouse = makeManager({{kPageDesktop, 0x02}, {kPageDesktop, 0x01}}); // mice, pointers
    if (d->mouse) IOHIDManagerRegisterInputValueCallback(d->mouse, &Impl::callback, d);
  }
  if (!d->keyboard && !d->mouse) return "";
  d->done = false;
  std::promise<std::string> opened;
  auto result = opened.get_future();
  d->thread = std::thread([d, &opened] {
    pthread_setname_np("ss-input-capture");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0); // (input first: ahead of the picture's threads)
    d->loop = CFRunLoopGetCurrent();
    std::string got;
    auto open = [&](IOHIDManagerRef& m, const char* name) {
      if (!m) return;
      IOHIDManagerScheduleWithRunLoop(m, d->loop, kCFRunLoopDefaultMode);
      if (IOHIDManagerOpen(m, kIOHIDOptionsTypeNone) == kIOReturnSuccess) {
        got += got.empty() ? name : std::string(",") + name;
      } else {
        IOHIDManagerUnscheduleFromRunLoop(m, d->loop, kCFRunLoopDefaultMode);
        CFRelease(m);
        m = nullptr;
      }
    };
    open(d->keyboard, "keyboard");
    open(d->mouse, "mouse");
    // what one pass of the loop brought (one report's X and Y) goes out before the thread sleeps again
    d->observer = CFRunLoopObserverCreateWithHandler(kCFAllocatorDefault, kCFRunLoopBeforeWaiting, true, 0, ^(CFRunLoopObserverRef, CFRunLoopActivity) { d->flushMove(); });
    CFRunLoopAddObserver(d->loop, d->observer, kCFRunLoopDefaultMode);
    const bool any = d->keyboard || d->mouse;
    opened.set_value(got);
    if (any) CFRunLoopRun();
    CFRunLoopRemoveObserver(d->loop, d->observer, kCFRunLoopDefaultMode);
    CFRelease(d->observer);
    d->observer = nullptr;
    for (IOHIDManagerRef* m : {&d->keyboard, &d->mouse}) {
      if (!*m) continue;
      IOHIDManagerClose(*m, kIOHIDOptionsTypeNone);
      IOHIDManagerUnscheduleFromRunLoop(*m, d->loop, kCFRunLoopDefaultMode);
      CFRelease(*m);
      *m = nullptr;
    }
    d->done = true;
  });
  const std::string got = result.get();
  if (got.empty()) { // (nothing opened: the thread ends by itself)
    d->thread.join();
    d->loop = nullptr;
  }
  return got;
}

void MacInputCapture::stop() {
  Impl* d = impl_.get();
  if (!d->thread.joinable()) return;
  // (until the thread is out of its loop: a stop that came before the loop ran is said again)
  while (!d->done.load()) {
    CFRunLoopStop(d->loop);
    CFRunLoopWakeUp(d->loop);
    if (!d->done.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  d->thread.join();
  d->loop = nullptr;
}

} // namespace ss
