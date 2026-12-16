#include "capture_mac.h"

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#import <IOKit/hid/IOHIDLib.h>
#import <IOKit/hidsystem/IOHIDLib.h>

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <future>
#include <mutex>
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

/* ------------------------------------------------ game controllers */

namespace {

int16_t axis(float v) { return int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * (v < 0 ? 32768.0f : 32767.0f))); }
uint8_t trigger(float v) { return uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); }

input::Pad padState(GCExtendedGamepad* g) {
  input::Pad p;
  auto bit = [&](GCControllerButtonInput* b, uint16_t m) { if (b && b.pressed) p.buttons |= m; };
  bit(g.dpad.up, input::kPadUp);
  bit(g.dpad.down, input::kPadDown);
  bit(g.dpad.left, input::kPadLeft);
  bit(g.dpad.right, input::kPadRight);
  bit(g.buttonA, input::kPadA);
  bit(g.buttonB, input::kPadB);
  bit(g.buttonX, input::kPadX);
  bit(g.buttonY, input::kPadY);
  bit(g.leftShoulder, input::kPadLeftShoulder);
  bit(g.rightShoulder, input::kPadRightShoulder);
  bit(g.leftThumbstickButton, input::kPadLeftThumb);
  bit(g.rightThumbstickButton, input::kPadRightThumb);
  bit(g.buttonMenu, input::kPadStart);
  bit(g.buttonOptions, input::kPadBack);
  if (@available(macOS 11.0, *)) bit(g.buttonHome, input::kPadGuide);
  p.lt = trigger(g.leftTrigger.value);
  p.rt = trigger(g.rightTrigger.value);
  p.lx = axis(g.leftThumbstick.xAxis.value);
  p.ly = axis(g.leftThumbstick.yAxis.value); // (up positive, as XInput)
  p.rx = axis(g.rightThumbstick.xAxis.value);
  p.ry = axis(g.rightThumbstick.yAxis.value);
  return p;
}

} // namespace

struct MacPadReader::Impl {
  std::function<void(const input::Event&)> send;
  dispatch_queue_t queue = nil;
  id connectObserver = nil, disconnectObserver = nil;
  std::mutex mu;
  NSMutableArray<GCController*>* slots = nil; // (index: the pad's number; NSNull: free)
  input::Pad last[input::kMaxPads];
  std::atomic<long long> count{0};
  std::atomic<bool> on{false};

  void out(int i, const input::Pad& p) {
    if (!on) return;
    if (last[i] == p) return;
    last[i] = p;
    input::Event e;
    e.type = input::kPad;
    e.a = i;
    e.pad = p;
    ++count;
    send(e);
  }

  void attach(GCController* c) {
    if (!c.extendedGamepad) return;
    int index = -1;
    {
      std::lock_guard<std::mutex> l(mu);
      for (NSUInteger i = 0; i < slots.count; ++i) if (slots[i] == (id)c) return;
      for (NSUInteger i = 0; i < slots.count; ++i)
        if (slots[i] == (id)NSNull.null) { slots[i] = c; index = int(i); break; }
    }
    if (index < 0) return; // (four already)
    c.handlerQueue = queue;
    Impl* d = this;
    const int i = index;
    c.extendedGamepad.valueChangedHandler = ^(GCExtendedGamepad* g, GCControllerElement*) { d->out(i, padState(g)); };
    dispatch_async(queue, ^{ d->out(i, padState(c.extendedGamepad)); });
  }

  void detach(GCController* c) {
    int index = -1;
    {
      std::lock_guard<std::mutex> l(mu);
      for (NSUInteger i = 0; i < slots.count; ++i)
        if (slots[i] == (id)c) { slots[i] = (id)NSNull.null; index = int(i); }
    }
    if (index < 0) return;
    c.extendedGamepad.valueChangedHandler = nil;
    Impl* d = this;
    const int i = index;
    dispatch_async(queue, ^{ d->out(i, input::Pad()); }); // (gone: neutral there)
  }
};

MacPadReader::MacPadReader(std::function<void(const input::Event&)> send) : impl_(new Impl) { impl_->send = std::move(send); }
MacPadReader::~MacPadReader() { stop(); }

void MacPadReader::start() {
  Impl* d = impl_.get();
  if (d->on) return;
  d->on = true;
  d->count = 0;
  for (auto& p : d->last) p = input::Pad();
  dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0);
  d->queue = dispatch_queue_create("ss.pads", attr);
  d->slots = [NSMutableArray arrayWithObjects:NSNull.null, NSNull.null, NSNull.null, NSNull.null, nil];
  for (GCController* c in GCController.controllers) d->attach(c);
  d->connectObserver = [NSNotificationCenter.defaultCenter addObserverForName:GCControllerDidConnectNotification object:nil queue:nil
                                                                   usingBlock:^(NSNotification* n) { d->attach(n.object); }];
  d->disconnectObserver = [NSNotificationCenter.defaultCenter addObserverForName:GCControllerDidDisconnectNotification object:nil queue:nil
                                                                      usingBlock:^(NSNotification* n) { d->detach(n.object); }];
}

void MacPadReader::stop() {
  Impl* d = impl_.get();
  if (!d->on) return;
  if (d->connectObserver) [NSNotificationCenter.defaultCenter removeObserver:d->connectObserver];
  if (d->disconnectObserver) [NSNotificationCenter.defaultCenter removeObserver:d->disconnectObserver];
  d->connectObserver = d->disconnectObserver = nil;
  NSArray* slots;
  {
    std::lock_guard<std::mutex> l(d->mu);
    slots = [d->slots copy];
  }
  for (id c in slots)
    if (c != (id)NSNull.null) ((GCController*)c).extendedGamepad.valueChangedHandler = nil;
  d->on = false;
  dispatch_sync(d->queue, ^{}); // (a handler under way has finished: nothing is sent after this)
  d->slots = nil;
  d->queue = nil;
}

int MacPadReader::connected() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  int n = 0;
  for (id c in impl_->slots) if (c != (id)NSNull.null) ++n;
  return n;
}

long long MacPadReader::sent() const { return impl_->count.load(); }

} // namespace ss
