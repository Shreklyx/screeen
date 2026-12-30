// What a controlling device's keys and text become on this Mac. The events are looked at here and none of them is posted:
// nothing is pressed or written on the computer this runs on.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

#include <cstdio>
#include <string>
#include <vector>

#include "inject_mac.h"
#include "layout_mac.h"

using namespace ss;

static int failures = 0;
#define CHECK(x)                                                    \
  do {                                                              \
    if (!(x)) {                                                     \
      std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #x);    \
      ++failures;                                                   \
    }                                                               \
  } while (0)

namespace {

struct Key {
  int code;
  bool down, repeat;
  uint64_t flags;
  std::string text; // what a program would read from it
};

constexpr uint64_t kHeld = kCGEventFlagMaskShift | kCGEventFlagMaskControl | kCGEventFlagMaskAlternate | kCGEventFlagMaskCommand;

/** An injector whose events come here. */
struct Desk {
  MacInjector in;
  std::vector<Key> keys;
  int others = 0;
  CGPoint at{};

  Desk() {
    in.instead = [this](CGEventRef e) {
      const CGEventType t = CGEventGetType(e);
      if (CGEventGetIntegerValueField(e, kCGEventSourceUserData) != MacInjector::kMark) ++failures;
      if (t == kCGEventKeyDown || t == kCGEventKeyUp) {
        UniChar c[32];
        UniCharCount n = 0;
        CGEventKeyboardGetUnicodeString(e, 32, &n, c);
        keys.push_back({int(CGEventGetIntegerValueField(e, kCGKeyboardEventKeycode)), t == kCGEventKeyDown,
                        CGEventGetIntegerValueField(e, kCGKeyboardEventAutorepeat) != 0, CGEventGetFlags(e) & kHeld,
                        [[NSString alloc] initWithCharacters:c length:n].UTF8String ?: ""});
      } else {
        ++others;
        at = CGEventGetLocation(e);
      }
    };
  }

  void key(unsigned usage, bool down, bool repeat = false) {
    input::Event e;
    e.type = input::kKey;
    e.a = int(usage);
    e.b = down;
    e.repeat = repeat;
    in.apply(e);
  }
  void type(const std::string& text) {
    input::Event e;
    e.type = input::kText;
    e.text = text;
    in.apply(e);
  }
  /** What the presses wrote, all of it. */
  std::string written() const {
    std::string s;
    for (const Key& k : keys)
      if (k.down) s += k.text;
    return s;
  }
};

/** One of the Mac's own layouts by its name ("com.apple.keylayout.Hungarian"); nullptr: this Mac does not have it. */
std::shared_ptr<MacLayout> layout(const char* id, uint32_t keyboard) {
  NSDictionary* which = @{(__bridge NSString*)kTISPropertyInputSourceID : @(id)};
  NSArray* found = CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)which, true));
  if (!found.count) return nullptr;
  auto data = static_cast<CFDataRef>(TISGetInputSourceProperty((__bridge TISInputSourceRef)found[0], kTISPropertyUnicodeKeyLayoutData));
  return data ? std::make_shared<MacLayout>(CFDataGetBytePtr(data), keyboard) : nullptr;
}

} // namespace

int main() {
  @autoreleasepool {
    // the layouts: the key of a character, and the two keys whose codes depend on what the layout was drawn for
    const uint32_t ansi = 40, iso = 41;
    CHECK(!isoKeyboard(ansi) && isoKeyboard(iso));
    for (uint32_t keyboard : {ansi, iso}) {
      if (auto us = layout("com.apple.keylayout.US", keyboard)) {
        CHECK(us->keyFor('z') && us->keyFor('z')->code == kVK_ANSI_Z && !us->keyFor('z')->shift);
        CHECK(us->keyFor('Z') && us->keyFor('Z')->shift && us->keyFor('Z')->code == kVK_ANSI_Z);
        CHECK(us->keyFor('1') && us->keyFor('1')->code == kVK_ANSI_1); // (the row's, not the keypad's)
        CHECK(!us->keyFor(U'ű') && !us->keyFor(U'😀'));
        CHECK(us->codeOf(0x35, 0x32) == 0x32 && us->codeOf(0x64, 0x0A) == 0x0A && us->codeOf(0x04, 0x00) == 0x00);
      } else std::puts("(no US layout on this Mac: not looked at)");
      if (auto hu = layout("com.apple.keylayout.Hungarian", keyboard)) {
        CHECK(hu->keyFor('z') && hu->keyFor('z')->code == kVK_ANSI_Y); // (QWERTZ: another place)
        CHECK(hu->keyFor(U'ű') && !hu->keyFor(U'ű')->shift && !hu->keyFor(U'ű')->option);
        CHECK(hu->keyFor('@') && hu->keyFor('@')->option);
        CHECK(hu->codeOf(0x35, 0x32) == 0x0A && hu->codeOf(0x64, 0x0A) == 0x32);
        // left of the 1 a Hungarian keyboard writes 0, beside the left Shift í
        CHECK(hu->keyFor('0') && hu->keyFor('0')->code == 0x0A);
        CHECK(hu->keyFor(U'í') && hu->keyFor(U'í')->code == 0x32);
      } else std::puts("(no Hungarian layout on this Mac: not looked at)");
    }

    const auto mine = MacLayout::current(); // (the main thread: known at once)
    CHECK(mine != nullptr);

    { // text is written as it is, whatever the layout: accents, letters of another alphabet, emoji, long ones
      Desk d;
      const std::string text = "Árvíztűrő tükörfúrógép, 1+1=2? Привет 😀👨‍👩‍👧‍👦🇭🇺 e\u0301";
      d.type(text);
      CHECK(d.written() == text);
      CHECK(!d.keys.empty() && d.keys.size() % 2 == 0);
      for (size_t i = 0; i + 1 < d.keys.size(); i += 2) {
        CHECK(d.keys[i].down && !d.keys[i + 1].down && d.keys[i].code == d.keys[i + 1].code);
        CHECK((d.keys[i].flags & ~uint64_t(kCGEventFlagMaskShift)) == 0); // (nothing else is held by it)
      }
      CHECK(d.others == 0);
      std::string much;
      for (int i = 0; i < 24; ++i) much += "őű 0123";
      Desk m;
      m.type(much);
      CHECK(m.written() == much);
    }
    { // a held Shift does not change the text; one with Command, Control or Option is a shortcut: the key that writes it here
      Desk d;
      d.key(0xE1, true);
      d.keys.clear();
      d.type("a");
      CHECK(d.written() == "a");
      d.key(0xE1, false);
      d.key(0xE3, true);
      d.keys.clear();
      d.type("c");
      CHECK(d.keys.size() == 2 && d.keys[0].down && !d.keys[1].down);
      CHECK(!d.keys.empty() && (d.keys[0].flags & kHeld) == kCGEventFlagMaskCommand);
      if (mine && mine->keyFor('c') && !d.keys.empty()) CHECK(d.keys[0].code == mine->keyFor('c')->code);
      d.keys.clear();
      d.type("C"); // (a phone writes its first letter as a capital: ⌘C all the same, not ⇧⌘C)
      CHECK(d.keys.size() == 2 && (d.keys[0].flags & kHeld) == kCGEventFlagMaskCommand);
      d.keys.clear();
      d.type("😀"); // (no key has it: nothing happens)
      CHECK(d.keys.empty());
      d.type("c\u0301");
      CHECK(d.keys.empty());
      d.key(0xE3, false);
      d.keys.clear();
      d.type("c");
      CHECK(d.written() == "c" && !d.keys.empty() && d.keys[0].flags == 0);
    }
    { // a key held down there repeats here: marked as macOS marks its own
      Desk d;
      d.key(0x2A, true);
      d.key(0x2A, true, true);
      d.key(0x2A, true, true);
      d.key(0x2A, false);
      CHECK(d.keys.size() == 4);
      if (d.keys.size() == 4) {
        CHECK(d.keys[0].code == kVK_Delete && !d.keys[0].repeat && d.keys[1].repeat && d.keys[2].repeat);
        CHECK(d.keys[1].down && d.keys[2].down && !d.keys[3].down && !d.keys[3].repeat);
      }
      // the two keys that change places: as the layout chosen here wants them
      d.keys.clear();
      d.key(0x35, true);
      d.key(0x35, false);
      if (mine && d.keys.size() == 2) CHECK(d.keys[0].code == mine->codeOf(0x35, 0x32) && d.keys[1].code == d.keys[0].code);
    }
    { // a chosen screen: absolute places land on it
      Desk d;
      const CGRect main = CGDisplayBounds(CGMainDisplayID());
      input::Event e;
      e.type = input::kMoveAbs;
      e.a = e.b = 0;
      d.in.setDisplay(CGMainDisplayID());
      d.in.apply(e);
      CHECK(d.others == 1 && std::abs(d.at.x - main.origin.x) < 1 && std::abs(d.at.y - main.origin.y) < 1);
      e.a = e.b = 65535;
      d.in.apply(e);
      CHECK(d.others == 2 && std::abs(d.at.x - (CGRectGetMaxX(main) - 1)) < 1.01 && std::abs(d.at.y - (CGRectGetMaxY(main) - 1)) < 1.01);
    }
    const auto repeat = MacInjector::keyRepeat();
    CHECK((repeat.first == 0 && repeat.second == 0) || (repeat.first >= 10 && repeat.second >= 1));
  }
  if (!failures) std::puts("mac_inject_test: ok");
  return failures ? 1 : 0;
}
