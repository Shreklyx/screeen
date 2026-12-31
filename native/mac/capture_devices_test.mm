// Synthetic input only. No HID manager is started and no permission is requested.
#include "capture_mac.mm"
#include <cstdio>

namespace ss {
struct MacInputCaptureTest {
  static bool explicitSource() {
    using namespace input;
    std::vector<Event> sent;
    int releases = 0;
    MacInputCapture capture([&](const Event& e) { sent.push_back(e); }, [&] { ++releases; });
    auto& d = *capture.impl_;
    d.selectedMouse = 42;
    int ids[3];
    auto a = reinterpret_cast<IOHIDDeviceRef>(&ids[0]);
    auto b = reinterpret_cast<IOHIDDeviceRef>(&ids[1]);
    auto other = reinterpret_cast<IOHIDDeviceRef>(&ids[2]);
    Capabilities caps;
    caps.note(kPageDesktop, kUsageX, true);
    caps.note(kPageDesktop, kUsageY, true);
    caps.note(kPageButton, 1, false);
    d.mouse.add(a, caps, 41);
    d.mouse.add(other, caps, 0); // no registry token
    if (!d.mouse.devices.empty()) return false;
    d.mouse.add(b, caps, 42);
    if (d.mouse.devices.size() != 1) return false;
    d.onValue(d.mouse, a, kPageButton, 1, false, 1, 1);
    d.onValue(d.mouse, a, kPageDesktop, kUsageWheel, true, 1, 2);
    d.onValue(d.mouse, a, kPageDesktop, kUsageX, true, 23, 3);
    MacInputCapture::Impl::removed(&d.mouse, 0, nullptr, a);
    if (capture.mouseLost() || releases || !sent.empty()) return false;
    d.onValue(d.mouse, b, kPageDesktop, kUsageX, true, 3, 4);
    d.onValue(d.mouse, b, kPageDesktop, kUsageY, true, -6, 4);
    d.onValue(d.mouse, b, kPageDesktop, kUsageWheel, true, 1, 5);
    d.onValue(d.mouse, b, kPageButton, 1, false, 1, 6);
    if (sent.size() != 3 || sent[0].type != kMoveRel || sent[0].a != 3 || sent[0].b != -6 ||
        sent[1].type != kWheel || sent[1].a != 120 || sent[2].type != kButton || sent[2].b != 1) return false;
    d.onValue(d.mouse, b, kPageDesktop, kUsageY, true, 22, 7);
    MacInputCapture::Impl::removed(&d.mouse, 0, nullptr, b);
    d.onValue(d.mouse, a, kPageButton, 1, false, 1, 8);
    d.flushMove();
    return capture.mouseLost() && releases == 1 && sent.size() == 4 && sent.back().type == kState;
  }

  static bool run(bool unplug) {
    using namespace input;
    std::vector<Event> sent;
    int releases = 0;
    MacInputCapture capture([&](const Event& e) { sent.push_back(e); }, [&] { ++releases; });
    auto& d = *capture.impl_;
    // Opaque test handles are used as map keys only.
    int ids[3];
    auto a = reinterpret_cast<IOHIDDeviceRef>(&ids[0]);
    auto b = reinterpret_cast<IOHIDDeviceRef>(&ids[1]);
    auto other = reinterpret_cast<IOHIDDeviceRef>(&ids[2]);
    Capabilities caps;
    caps.note(kPageDesktop, kUsageX, false);
    caps.note(kPageDesktop, kUsageY, false);
    caps.note(kPageButton, 1, false);
    d.mouse.add(other, caps);
    d.keyboard.add(other, caps);
    if (!d.mouse.devices.empty() || !d.keyboard.devices.empty()) return false;
    caps.note(kPageDesktop, kUsageX, true);
    d.mouse.add(other, caps);
    if (!d.mouse.devices.empty()) return false;
    caps.note(kPageDesktop, kUsageY, true);
    caps.note(kPageKeyboard, 4, false);
    for (auto device : {a, b}) {
      d.keyboard.add(device, caps);
      d.mouse.add(device, caps);
    }
    // An unknown pointer and the wrong page on a composite device are ignored.
    d.onValue(d.mouse, other, kPageButton, 1, false, 1, 0);
    d.onValue(d.keyboard, a, kPageButton, 1, false, 1, 0);
    d.onValue(d.mouse, a, kPageKeyboard, 4, false, 1, 0);
    MacInputCapture::Impl::removed(&d.mouse, 0, nullptr, other);
    if (!sent.empty() || releases) return false;

    // One move per device even if the two reports share a timestamp.
    d.onValue(d.mouse, a, kPageDesktop, kUsageX, true, 9, 1);
    d.onValue(d.mouse, b, kPageDesktop, kUsageY, true, -2, 1);
    d.onValue(d.mouse, b, kPageDesktop, kUsageX, true, 4, 1);
    d.flushMove();
    if (sent.size() != 2 || sent[0].a != 9 || sent[0].b || sent[1].a != 4 || sent[1].b != -2) return false;

    // A held key or button has a single down/up pair across both devices.
    for (bool keys : {false, true}) {
      auto& group = keys ? d.keyboard : d.mouse;
      auto press = [&](IOHIDDeviceRef dev, bool down) {
        d.onValue(group, dev, keys ? kPageKeyboard : kPageButton, keys ? 4 : 1, false, down, 2);
      };
      sent.clear();
      press(a, true);
      press(b, true);
      press(a, false);
      if (sent.size() != 1 || sent.front().b != 1) return false;
      press(b, false);
      if (sent.size() != 2 || sent.back().b != 0) return false;
    }

    // A lost device and the escape chord both release immediately and prevent
    // late callbacks from pressing anything before the main thread stops capture.
    sent.clear();
    d.onValue(d.keyboard, a, kPageKeyboard, 0xE0, false, 1, 3);
    d.onValue(d.mouse, b, kPageButton, 1, false, 1, 4);
    if (unplug) {
      d.onValue(d.mouse, b, kPageDesktop, kUsageX, true, 10, 5);
      MacInputCapture::Impl::removed(&d.mouse, 0, nullptr, b);
    } else {
      d.onValue(d.keyboard, b, kPageKeyboard, 0xE2, false, 1, 5);
    }
    MacInputCapture::Impl::removed(&d.keyboard, 0, nullptr, a);
    d.onValue(d.keyboard, b, kPageKeyboard, 4, false, 1, 6);
    d.flushMove();
    Held held;
    for (const auto& event : sent) held.note(event);
    return releases == 1 && sent.size() == 3 && sent.back().type == kState && !held.any();
  }

  // Left Control + left Option in either order, on one keyboard or across two: the reading ends at the second key, once,
  // and nothing stays held there. The right-hand ones and one of each side (Windows' AltGr) are only keys.
  static bool wayBack() {
    using namespace input;
    int ids[2];
    IOHIDDeviceRef boards[] = {reinterpret_cast<IOHIDDeviceRef>(&ids[0]), reinterpret_cast<IOHIDDeviceRef>(&ids[1])};
    for (uint32_t first : {0xE0, 0xE2, 0xE4, 0xE6}) for (uint32_t second : {0xE0, 0xE2, 0xE4, 0xE6}) for (int other : {0, 1}) {
      if (first == second) continue;
      std::vector<Event> sent;
      int releases = 0;
      MacInputCapture capture([&](const Event& e) { sent.push_back(e); }, [&] { ++releases; });
      auto& d = *capture.impl_;
      Capabilities caps;
      caps.note(kPageKeyboard, 4, false);
      for (auto board : boards) d.keyboard.add(board, caps);
      d.onValue(d.keyboard, boards[0], kPageKeyboard, first, false, 1, 1);
      if (releases || sent.size() != 1 || sent[0].a != int(first) || !sent[0].b) return false; // (alone, each is its own key)
      d.onValue(d.keyboard, boards[other], kPageKeyboard, second, false, 1, 2);
      const bool back = (first == 0xE0 && second == 0xE2) || (first == 0xE2 && second == 0xE0);
      if (releases != back) return false;
      if (!back) continue;
      // Option went first: Control follows it before everything is let go of, or a menu would open there.
      if (sent.size() != (first == 0xE2 ? 3 : 2) || sent.back().type != kState) return false;
      if (first == 0xE2 && (sent[1].type != kKey || sent[1].a != 0xE0 || !sent[1].b)) return false;
      const size_t before = sent.size();
      d.onValue(d.keyboard, boards[other], kPageKeyboard, second, false, 0, 3);
      d.onValue(d.keyboard, boards[other], kPageKeyboard, second, false, 1, 4);
      if (releases != 1 || sent.size() != before) return false;
    }
    return true;
  }

  // The built-in keyboard and one on a cable, a mouse button held: the cable is pulled out. All that is held there is let go
  // at once and only once; the rest of it stays here. Taken again with the built-in one alone, it works, the way back too.
  static bool pulledOut() {
    using namespace input;
    int ids[3];
    auto builtIn = reinterpret_cast<IOHIDDeviceRef>(&ids[0]), cable = reinterpret_cast<IOHIDDeviceRef>(&ids[1]), pointer = reinterpret_cast<IOHIDDeviceRef>(&ids[2]);
    Capabilities keys, moves;
    keys.note(kPageKeyboard, 4, false);
    moves.note(kPageDesktop, kUsageX, true);
    moves.note(kPageDesktop, kUsageY, true);
    moves.note(kPageButton, 1, false);
    for (bool byKeys : {false, true}) { // (… or the way back is pressed while the button is held)
      std::vector<Event> sent;
      int releases = 0;
      MacInputCapture capture([&](const Event& e) { sent.push_back(e); }, [&] { ++releases; });
      auto& d = *capture.impl_;
      d.keyboard.add(builtIn, keys);
      d.keyboard.add(cable, keys);
      d.mouse.add(pointer, moves);
      d.onValue(d.keyboard, builtIn, kPageKeyboard, 0x1A, false, 1, 1);
      d.onValue(d.keyboard, cable, kPageKeyboard, 0x07, false, 1, 2);
      d.onValue(d.mouse, pointer, kPageButton, 1, false, 1, 3);
      if (sent.size() != 3 || releases) return false;
      if (byKeys) {
        d.onValue(d.keyboard, builtIn, kPageKeyboard, 0xE0, false, 1, 4);
        d.onValue(d.keyboard, builtIn, kPageKeyboard, 0xE2, false, 1, 5);
      } else {
        MacInputCapture::Impl::removed(&d.keyboard, 0, nullptr, cable);
      }
      if (releases != 1 || capture.deviceLost() == byKeys || sent.back().type != kState) return false;
      const size_t before = sent.size();
      d.onValue(d.keyboard, builtIn, kPageKeyboard, 0x1A, false, 0, 6);
      d.onValue(d.keyboard, builtIn, kPageKeyboard, 0x04, false, 1, 7);
      d.onValue(d.mouse, pointer, kPageDesktop, kUsageX, true, 5, 8);
      d.onValue(d.mouse, pointer, kPageButton, 1, false, 0, 9);
      d.onValue(d.mouse, pointer, kPageButton, 1, false, 1, 10);
      d.flushMove();
      Held held;
      for (const auto& e : sent) held.note(e);
      if (releases != 1 || sent.size() != before || held.any()) return false;
    }
    std::vector<Event> sent;
    int releases = 0;
    MacInputCapture again([&](const Event& e) { sent.push_back(e); }, [&] { ++releases; });
    auto& d = *again.impl_;
    d.keyboard.add(builtIn, keys);
    d.onValue(d.keyboard, builtIn, kPageKeyboard, 0x04, false, 1, 1);
    d.onValue(d.keyboard, builtIn, kPageKeyboard, 0x04, false, 0, 2);
    if (sent.size() != 2 || releases) return false;
    d.onValue(d.keyboard, builtIn, kPageKeyboard, 0xE2, false, 1, 3);
    d.onValue(d.keyboard, builtIn, kPageKeyboard, 0xE0, false, 1, 4);
    return releases == 1 && !again.deviceLost();
  }

  // Without the permission to read the keyboards: which of the registry's devices they are, and that one going away is told
  // once, on the main thread, and not in the middle of the registry's own call.
  static bool watched() {
    using Watch = MacKeyboardWatch::Impl;
    auto pairs = [](std::vector<std::pair<int, int>> all) {
      NSMutableArray* a = [NSMutableArray array];
      for (auto [page, usage] : all) [a addObject:@{@kIOHIDDeviceUsagePageKey : @(page), @kIOHIDDeviceUsageKey : @(usage)}];
      return a;
    };
    auto keyboard = [](id p, NSString* transport) { return Watch::isKeyboard((__bridge CFTypeRef)p, (__bridge CFTypeRef)transport); };
    if (!keyboard(pairs({{1, 6}}), @"USB") || !keyboard(pairs({{0xFF00, 11}, {1, 2}, {1, 6}}), @"FIFO") || !keyboard(pairs({{1, 6}}), @"SPI") ||
        !keyboard(pairs({{1, 6}, {1, 2}}), @"Bluetooth Low Energy") || !keyboard(pairs({{1, 6}}), nil)) return false;
    if (keyboard(pairs({{1, 2}}), @"USB") || keyboard(pairs({{12, 1}}), @"USB") || keyboard(pairs({{1, 6}}), @"Virtual") || keyboard(pairs({}), @"USB") ||
        keyboard(nil, @"USB") || keyboard(@"1,6", @"USB") || keyboard(@[ @"x", @{}, @{@kIOHIDDeviceUsagePageKey : @"1"} ], @"USB")) return false;

    auto runMain = [] {
      NSDate* until = [NSDate dateWithTimeIntervalSinceNow:0.05];
      while ([until timeIntervalSinceNow] > 0) [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:until];
    };
    int told = 0;
    const CFAbsoluteTime began = CFAbsoluteTimeGetCurrent();
    std::unique_ptr<MacKeyboardWatch> watch(new MacKeyboardWatch([&] { ++told; }));
    std::printf("keyboards watched here: %d, set up in %.1f ms\n", watch->count(), (CFAbsoluteTimeGetCurrent() - began) * 1000);
    Watch* d = watch->impl_.get();
    Watch::changed(d, 0, kIOMessageServiceIsAttemptingOpen, nullptr);
    runMain();
    if (told) return false;
    Watch::changed(d, 0, kIOMessageServiceIsTerminated, nullptr);
    Watch::changed(d, 0, kIOMessageServiceIsTerminated, nullptr); // (a keyboard is often more than one device)
    if (told) return false;
    watch.reset();
    runMain();
    return told == 1;
  }

  // A controller's state arrives as it is, and what is held on it is let go when the reading stops.
  static bool controller() {
    using namespace input;
    std::vector<Event> sent;
    MacPadReader pads([&](const Event& e) { sent.push_back(e); });
    pads.start();
    GCController* c = [GCController controllerWithExtendedGamepad];
    [c.extendedGamepad.leftThumbstick setValueForXAxis:1 yAxis:-1];
    [c.extendedGamepad.rightTrigger setValue:1];
    [c.extendedGamepad.buttonA setValue:1];
    [NSNotificationCenter.defaultCenter postNotificationName:GCControllerDidConnectNotification object:c];
    if (pads.connected() < 1) return false;
    pads.stop(); // (waits for the reader's queue)
    const Event* held = nullptr; // (a real controller on this Mac would have another number)
    for (const auto& e : sent)
      if (e.pad.lx == 32767 && e.pad.ly == -32768 && e.pad.rt == 255 && e.pad.buttons == kPadA) held = &e;
    if (!held) return false;
    const Event* last = nullptr;
    for (const auto& e : sent) if (e.a == held->a) last = &e;
    return last > held && last->type == kPad && last->pad.neutral();
  }
};
} // namespace ss

int main() {
  if (!ss::MacInputCaptureTest::controller()) {
    std::fprintf(stderr, "Mac game controller test failed\n");
    return 1;
  }
  if (!ss::MacInputCaptureTest::wayBack()) {
    std::fprintf(stderr, "Mac way back (left Control + left Option) test failed\n");
    return 1;
  }
  if (!ss::MacInputCaptureTest::pulledOut()) {
    std::fprintf(stderr, "Mac keyboard pulled out test failed\n");
    return 1;
  }
  if (!ss::MacInputCaptureTest::watched()) {
    std::fprintf(stderr, "Mac keyboard watch test failed\n");
    return 1;
  }
  if (!ss::MacInputCaptureTest::explicitSource() || !ss::MacInputCaptureTest::run(true) || !ss::MacInputCaptureTest::run(false)) {
    std::fprintf(stderr, "Mac input device state test failed\n");
    return 1;
  }
  return 0;
}
