#include "capture_mac.h"

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#import <IOKit/IOKitLib.h>
#import <IOKit/IOMessage.h>
#import <IOKit/hid/IOHIDLib.h>
#import <IOKit/hid/IOHIDUsageTables.h>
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
#include <unordered_map>
#include <vector>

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

IOHIDManagerRef mouseManager() {
  return makeManager({{kPageDesktop, 0x02}, {kPageDesktop, 0x01}}); // mice, pointers
}

uint64_t mouseToken(IOHIDDeviceRef device) {
  const io_service_t service = IOHIDDeviceGetService(device);
  uint64_t token = 0;
  return service && IORegistryEntryGetRegistryEntryID(service, &token) == KERN_SUCCESS ? token : 0;
}

std::string displayProperty(IOHIDDeviceRef device, CFStringRef property) {
  CFTypeRef value = IOHIDDeviceGetProperty(device, property);
  char text[256];
  if (!value || CFGetTypeID(value) != CFStringGetTypeID() ||
      !CFStringGetCString(static_cast<CFStringRef>(value), text, sizeof text, kCFStringEncodingUTF8)) return {};
  std::string result(text);
  for (char& ch : result) if (static_cast<unsigned char>(ch) < 32 || ch == 127) ch = ' ';
  return result;
}

// Opening a manager succeeds even when there are no matching devices. Check
// the actual input elements before asking AppKit to suppress its own events.
struct Capabilities {
  bool keys = false, x = false, y = false, primary = false;
  bool mouse() const { return x && y && primary; }
  void note(uint32_t page, uint32_t usage, bool relative) {
    if (page == kPageKeyboard && usage >= 4 && usage < 0xE0) keys = true;
    if (page == kPageButton && usage == 1) primary = true;
    if (page == kPageDesktop && relative) {
      if (usage == kUsageX) x = true;
      if (usage == kUsageY) y = true;
    }
  }
};

Capabilities inspectDevice(IOHIDDeviceRef device) {
  Capabilities caps;
  CFTypeRef transport = IOHIDDeviceGetProperty(device, CFSTR(kIOHIDTransportKey));
  if (transport && CFEqual(transport, CFSTR(kIOHIDTransportVirtualValue))) return caps;
  const bool trackpad = IOHIDDeviceConformsTo(device, kHIDPage_Digitizer, kHIDUsage_Dig_TouchPad);
  CFArrayRef elements = IOHIDDeviceCopyMatchingElements(device, nullptr, kIOHIDOptionsTypeNone);
  if (!elements) return caps;
  for (CFIndex i = 0; i < CFArrayGetCount(elements); ++i) {
    auto el = (IOHIDElementRef)CFArrayGetValueAtIndex(elements, i);
    auto type = IOHIDElementGetType(el);
    if (type < kIOHIDElementTypeInput_Misc || type > kIOHIDElementTypeInput_ScanCodes) continue;
    caps.note(IOHIDElementGetUsagePage(el), IOHIDElementGetUsage(el), !trackpad && IOHIDElementIsRelative(el));
  }
  CFRelease(elements);
  return caps;
}

} // namespace

std::vector<MacInputCapture::MouseSource> MacInputCapture::mouseSources() {
  std::vector<MouseSource> result;
  // Only enumerate descriptors. Do not schedule the manager or read any input values.
  IOHIDManagerRef manager = mouseManager();
  if (!manager) return result;
  if (CFSetRef devices = IOHIDManagerCopyDevices(manager)) {
    CFSetApplyFunction(devices, [](const void* item, void* context) {
      auto device = (IOHIDDeviceRef)item;
      const auto token = mouseToken(device);
      if (!token || !inspectDevice(device).mouse()) return;
      auto name = displayProperty(device, CFSTR(kIOHIDProductKey));
      if (name.empty()) name = "HID-egér";
      const auto transport = displayProperty(device, CFSTR(kIOHIDTransportKey));
      if (!transport.empty()) name += " · " + transport;
      static_cast<std::vector<MouseSource>*>(context)->push_back({token, std::move(name)});
    }, &result);
    CFRelease(devices);
  }
  CFRelease(manager);
  std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.token < b.token; });
  return result;
}

struct MacInputCapture::Impl {
  std::function<void(const input::Event&)> send;
  std::function<void()> release;
  uint64_t selectedMouse = 0;
  std::atomic<bool> mouseLost{false}, deviceLost{false};
  struct Group {
    Impl* owner;
    bool keys;
    IOHIDManagerRef manager = nullptr;
    // Opaque references are local to this capture. No device ID goes on the wire.
    std::unordered_map<IOHIDDeviceRef, std::bitset<256>> devices;
    void add(IOHIDDeviceRef device, const Capabilities& caps, uint64_t token = 0) {
      if (keys ? caps.keys : (caps.mouse() && (!owner->selectedMouse || token == owner->selectedMouse)))
        devices.try_emplace(device);
    }
    bool held(uint32_t usage) const {
      for (const auto& device : devices) if (device.second[usage]) return true;
      return false;
    }
    bool changed(IOHIDDeviceRef device, uint32_t usage, bool down) {
      auto& state = devices.at(device);
      if (state[usage] == down) return false;
      state[usage] = down;
      // Releasing one keyboard's Shift must not lift another keyboard's Shift.
      for (const auto& other : devices) if (other.first != device && other.second[usage]) return false;
      return true;
    }
  };
  Group keyboard{this, true}, mouse{this, false};
  std::thread thread;
  CFRunLoopRef loop = nullptr;
  CFRunLoopObserverRef observer = nullptr;
  std::atomic<long long> count{0};
  std::atomic<bool> stopping{false};
  std::atomic<bool> done{true}; // (the thread has let go of its loop)

  // (the capture's thread only)
  bool released = false;
  long long pendX = 0, pendY = 0;
  bool hasX = false, hasY = false;
  uint64_t pendTs = 0;
  IOHIDDeviceRef pendMouse = nullptr;

  void out(const input::Event& e) {
    if (stopping) return;
    ++count;
    send(e);
  }

  void endCapture() {
    if (released || stopping) return;
    released = true;
    hasX = hasY = false;
    keyboard.devices.clear();
    mouse.devices.clear();
    // Let go immediately, even while the main thread is still handling UI work.
    out(input::Event{input::kState});
    if (release) release();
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

  void onValue(Group& group, IOHIDDeviceRef device, uint32_t page, uint32_t usage, bool relative, long long v, uint64_t ts) {
    // A composite device can be in both managers. Each page has only one source.
    if (released || group.keys != (page == kPageKeyboard) || !group.devices.count(device)) return;
    if (page == kPageDesktop && (usage == kUsageX || usage == kUsageY)) {
      if (!relative) return;
      bool& has = usage == kUsageX ? hasX : hasY;
      if ((hasX || hasY) && (device != pendMouse || ts != pendTs || has)) flushMove();
      (usage == kUsageX ? pendX : pendY) += v;
      has = true;
      pendTs = ts;
      pendMouse = device;
      return;
    }
    flushMove(); // (the order stays: a move before the click that followed it)
    input::Event e;
    if (page == kPageKeyboard) {
      if (usage < 0x04 || usage > 0xE7) return; // (0–3: the keyboard's error states)
      const bool down = v != 0;
      if (!group.changed(device, usage, down)) return;
      if (keyboard.held(0xE0) && keyboard.held(0xE2)) { // left Ctrl + left Option
        // (Option let go of alone would open the menu of the program there; with Ctrl after it, it does not)
        if (usage == 0xE0) out([] { input::Event k; k.type = input::kKey; k.a = 0xE0; k.b = true; return k; }());
        return endCapture();
      }
      e.type = input::kKey;
      e.a = int(usage);
      e.b = down;
      return out(e);
    }
    if (page == kPageButton && usage >= 1 && usage <= 5) {
      if (!group.changed(device, usage, v != 0)) return;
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

  static void added(void* ctx, IOReturn status, void*, IOHIDDeviceRef device) {
    Group& group = *static_cast<Group*>(ctx);
    if (status == kIOReturnSuccess && device && !group.owner->released && !group.devices.count(device))
      group.add(device, inspectDevice(device), !group.keys && group.owner->selectedMouse ? mouseToken(device) : 0);
  }
  static void removed(void* ctx, IOReturn, void*, IOHIDDeviceRef device) {
    Group& group = *static_cast<Group*>(ctx);
    if (!group.devices.count(device)) return;
    if (group.owner->selectedMouse && group.owner->mouse.devices.count(device)) group.owner->mouseLost = true;
    group.owner->deviceLost = true;
    group.owner->endCapture();
  }
  static void callback(void* ctx, IOReturn status, void*, IOHIDValueRef value) {
    Group& group = *static_cast<Group*>(ctx);
    if (status != kIOReturnSuccess || !value || group.owner->released || group.owner->stopping) return;
    IOHIDElementRef el = IOHIDValueGetElement(value);
    if (!el) return;
    const uint32_t page = IOHIDElementGetUsagePage(el);
    // Never read a composite keyboard's values through the mouse manager.
    if (group.keys ? page != kPageKeyboard : (page != kPageButton && page != kPageDesktop && page != kPageConsumer)) return;
    IOHIDDeviceRef device = IOHIDElementGetDevice(el);
    if (!group.devices.count(device)) return;
    if (IOHIDValueGetLength(value) > CFIndex(sizeof(CFIndex))) return;
    group.owner->onValue(group, device, page, IOHIDElementGetUsage(el),
                         IOHIDElementIsRelative(el), IOHIDValueGetIntegerValue(value), IOHIDValueGetTimeStamp(value));
  }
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
bool MacInputCapture::mouseLost() const { return impl_->mouseLost.load(); }
bool MacInputCapture::deviceLost() const { return impl_->deviceLost.load(); }

std::string MacInputCapture::start(const Options& o) {
  stop();
  Impl* d = impl_.get();
  d->stopping = false;
  d->released = false;
  d->selectedMouse = o.mouseToken;
  d->mouseLost = d->deviceLost = false;
  d->hasX = d->hasY = false;
  d->pendX = d->pendY = 0;
  d->pendMouse = nullptr;
  d->count = 0;
  // each kind its own manager: one that cannot be opened (the keyboard without Input Monitoring) does not take the
  // other with it
  if (o.keyboard && keyboardAccess() == "granted")
    d->keyboard.manager = makeManager({{kPageDesktop, 0x06}, {kPageDesktop, 0x07}}); // keyboards, keypads
  if (o.mouse) d->mouse.manager = mouseManager();
  if (!d->keyboard.manager && !d->mouse.manager) return "";
  d->done = false;
  std::promise<std::string> opened;
  auto result = opened.get_future();
  d->thread = std::thread([d, opened = std::move(opened)]() mutable {
    pthread_setname_np("ss-input-capture");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0); // (input first: ahead of the picture's threads)
    d->loop = CFRunLoopGetCurrent();
    CFRetain(d->loop); // stop() can race the thread leaving its run loop
    std::string got;
    auto close = [&](Impl::Group& group) {
      IOHIDManagerRef& m = group.manager;
      if (!m) return;
      group.devices.clear();
      IOHIDManagerUnscheduleFromRunLoop(m, d->loop, kCFRunLoopDefaultMode);
      IOHIDManagerClose(m, kIOHIDOptionsTypeNone);
      CFRelease(m);
      m = nullptr;
    };
    auto open = [&](Impl::Group& group, const char* name) {
      IOHIDManagerRef& m = group.manager;
      if (!m) return;
      IOHIDManagerRegisterDeviceMatchingCallback(m, &Impl::added, &group);
      IOHIDManagerRegisterDeviceRemovalCallback(m, &Impl::removed, &group);
      IOHIDManagerRegisterInputValueCallback(m, &Impl::callback, &group);
      IOHIDManagerScheduleWithRunLoop(m, d->loop, kCFRunLoopDefaultMode);
      if (IOHIDManagerOpen(m, kIOHIDOptionsTypeNone) != kIOReturnSuccess) return close(group);
      if (CFSetRef devices = IOHIDManagerCopyDevices(m)) {
        CFSetApplyFunction(devices, [](const void* item, void* context) {
          Impl::added(context, kIOReturnSuccess, nullptr, (IOHIDDeviceRef)item);
        }, &group);
        CFRelease(devices);
      }
      if (group.devices.empty()) return close(group);
      got += got.empty() ? name : std::string(",") + name;
    };
    open(d->keyboard, "keyboard");
    open(d->mouse, "mouse");
    if (d->selectedMouse && !d->mouse.manager) {
      // No keyboard-only capture or system pointer fallback if the chosen mouse is unavailable.
      close(d->keyboard);
      got.clear();
    }
    // what one pass of the loop brought (one report's X and Y) goes out before the thread sleeps again
    d->observer = CFRunLoopObserverCreateWithHandler(kCFAllocatorDefault, kCFRunLoopBeforeWaiting, true, 0, ^(CFRunLoopObserverRef, CFRunLoopActivity) { d->flushMove(); });
    CFRunLoopAddObserver(d->loop, d->observer, kCFRunLoopDefaultMode);
    const bool any = d->keyboard.manager || d->mouse.manager;
    opened.set_value(got);
    if (any) {
      CFRunLoopRun();
      d->endCapture(); // also covers an unexpected loss of the run loop's last source
    }
    CFRunLoopRemoveObserver(d->loop, d->observer, kCFRunLoopDefaultMode);
    CFRelease(d->observer);
    d->observer = nullptr;
    close(d->keyboard);
    close(d->mouse);
    d->done = true;
  });
  const std::string got = result.get();
  if (got.empty()) { // (nothing opened: the thread ends by itself)
    d->thread.join();
    CFRelease(d->loop);
    d->loop = nullptr;
  }
  return got;
}

void MacInputCapture::stop() {
  Impl* d = impl_.get();
  if (!d->thread.joinable()) return;
  d->stopping = true;
  // (until the thread is out of its loop: a stop that came before the loop ran is said again)
  while (!d->done.load()) {
    CFRunLoopStop(d->loop);
    CFRunLoopWakeUp(d->loop);
    if (!d->done.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  d->thread.join();
  CFRelease(d->loop);
  d->loop = nullptr;
}

/* ------------------------------------------------ a keyboard that goes away */

struct MacKeyboardWatch::Impl {
  std::function<void()> gone;
  IONotificationPortRef port = nullptr;
  std::vector<io_object_t> watched;

  /** From the registry's own words about a device: is it a keyboard, and a real one? */
  static bool isKeyboard(CFTypeRef pairs, CFTypeRef transport) {
    if (transport && CFEqual(transport, CFSTR(kIOHIDTransportVirtualValue))) return false;
    if (!pairs || CFGetTypeID(pairs) != CFArrayGetTypeID()) return false;
    auto number = [](CFTypeRef one, CFStringRef key) {
      int v = 0;
      CFTypeRef n = one && CFGetTypeID(one) == CFDictionaryGetTypeID() ? CFDictionaryGetValue((CFDictionaryRef)one, key) : nullptr;
      return n && CFGetTypeID(n) == CFNumberGetTypeID() && CFNumberGetValue((CFNumberRef)n, kCFNumberIntType, &v) ? v : 0;
    };
    for (CFIndex i = 0; i < CFArrayGetCount((CFArrayRef)pairs); i++) {
      CFTypeRef one = CFArrayGetValueAtIndex((CFArrayRef)pairs, i);
      if (number(one, CFSTR(kIOHIDDeviceUsagePageKey)) == int(kPageDesktop) && number(one, CFSTR(kIOHIDDeviceUsageKey)) == 0x06) return true;
    }
    return false;
  }
  static bool isKeyboard(io_service_t device) {
    CFTypeRef pairs = IORegistryEntryCreateCFProperty(device, CFSTR(kIOHIDDeviceUsagePairsKey), kCFAllocatorDefault, 0);
    CFTypeRef transport = IORegistryEntryCreateCFProperty(device, CFSTR(kIOHIDTransportKey), kCFAllocatorDefault, 0);
    const bool yes = isKeyboard(pairs, transport);
    if (pairs) CFRelease(pairs);
    if (transport) CFRelease(transport);
    return yes;
  }

  static void changed(void* ctx, io_service_t, natural_t message, void*) {
    if (message != kIOMessageServiceIsTerminated) return;
    std::function<void()> tell;
    std::swap(tell, static_cast<Impl*>(ctx)->gone); // (once)
    if (tell) dispatch_async(dispatch_get_main_queue(), ^{ tell(); }); // (not in here: it may end this watch)
  }

  void watch(io_service_t service) {
    io_object_t note = 0;
    if (IOServiceAddInterestNotification(port, service, kIOGeneralInterest, &Impl::changed, this, &note) == KERN_SUCCESS) watched.push_back(note);
  }
};

MacKeyboardWatch::MacKeyboardWatch(std::function<void()> gone) : impl_(new Impl) {
  Impl* d = impl_.get();
  d->gone = std::move(gone);
  d->port = IONotificationPortCreate(MACH_PORT_NULL);
  if (!d->port) return;
  IONotificationPortSetDispatchQueue(d->port, dispatch_get_main_queue());
  io_iterator_t all = 0;
  if (IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching(kIOHIDDeviceKey), &all) != KERN_SUCCESS) return;
  while (io_service_t device = IOIteratorNext(all)) {
    if (Impl::isKeyboard(device)) d->watch(device);
    IOObjectRelease(device);
  }
  IOObjectRelease(all);
}

MacKeyboardWatch::~MacKeyboardWatch() {
  for (io_object_t note : impl_->watched) IOObjectRelease(note);
  if (impl_->port) IONotificationPortDestroy(impl_->port);
}

int MacKeyboardWatch::count() const { return int(impl_->watched.size()); }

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
  dispatch_sync(d->queue, ^{ // (a handler under way has finished)
    for (int i = 0; i < input::kMaxPads; ++i) d->out(i, input::Pad()); // (what was held on them is let go there)
    d->on = false;                                                     // (nothing is sent after this)
  });
  d->slots = nil;
  d->queue = nil;
}

bool MacPadReader::any() {
  for (GCController* c in GCController.controllers)
    if (c.extendedGamepad) return true;
  return false;
}

int MacPadReader::connected() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  int n = 0;
  for (id c in impl_->slots) if (c != (id)NSNull.null) ++n;
  return n;
}

long long MacPadReader::sent() const { return impl_->count.load(); }

} // namespace ss
