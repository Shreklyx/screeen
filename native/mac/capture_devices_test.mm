// Synthetic input only. No HID manager is started and no permission is requested.
#include "capture_mac.mm"
#include <cstdio>

namespace ss {
struct MacInputCaptureTest {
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
};
} // namespace ss

int main() {
  if (!ss::MacInputCaptureTest::run(true) || !ss::MacInputCaptureTest::run(false)) {
    std::fprintf(stderr, "Mac input device state test failed\n");
    return 1;
  }
  return 0;
}
