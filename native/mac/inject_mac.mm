#include "inject_mac.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

#include <algorithm>
#include <bitset>
#include <chrono>
#include <cmath>

#include "../common/hid_keys.h"
#include "layout_mac.h"

namespace ss {

namespace {

double nowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/** The modifier a usage holds (both sides alike, as macOS's own flags). */
CGEventFlags modifierFlag(unsigned usage) {
  switch (usage) {
    case 0xE0: case 0xE4: return kCGEventFlagMaskControl;
    case 0xE1: case 0xE5: return kCGEventFlagMaskShift;
    case 0xE2: case 0xE6: return kCGEventFlagMaskAlternate;
    case 0xE3: case 0xE7: return kCGEventFlagMaskCommand;
    default: return 0;
  }
}

/** The flags a Mac keyboard itself puts on these keys (some apps look at them: arrows, the keypad, Fn keys). */
CGEventFlags keyFlags(uint8_t mac) {
  switch (mac) {
    case 0x7B: case 0x7C: case 0x7D: case 0x7E: // arrows
      return kCGEventFlagMaskNumericPad | kCGEventFlagMaskSecondaryFn;
    case 0x72: case 0x73: case 0x74: case 0x75: case 0x77: case 0x79: // Help, Home, Page Up, forward Delete, End, Page Down
    case 0x7A: case 0x78: case 0x63: case 0x76: case 0x60: case 0x61: case 0x62: case 0x64: // F1–F8
    case 0x65: case 0x6D: case 0x67: case 0x6F: case 0x69: case 0x6B: case 0x71: case 0x6A: // F9–F16
    case 0x40: case 0x4F: case 0x50: case 0x5A:                                             // F17–F20
      return kCGEventFlagMaskSecondaryFn;
    case 0x41: case 0x43: case 0x45: case 0x47: case 0x4B: case 0x4C: case 0x4E: case 0x51: // keypad
    case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: case 0x58: case 0x59:
    case 0x5B: case 0x5C: case 0x5F:
      return kCGEventFlagMaskNumericPad;
    default: return 0;
  }
}

struct ButtonInfo {
  CGEventType down, up, dragged;
  CGMouseButton button;
};

bool buttonInfo(int b, ButtonInfo& out) {
  switch (b) {
    case input::kLeft: out = {kCGEventLeftMouseDown, kCGEventLeftMouseUp, kCGEventLeftMouseDragged, kCGMouseButtonLeft}; return true;
    case input::kRight: out = {kCGEventRightMouseDown, kCGEventRightMouseUp, kCGEventRightMouseDragged, kCGMouseButtonRight}; return true;
    case input::kMiddle: out = {kCGEventOtherMouseDown, kCGEventOtherMouseUp, kCGEventOtherMouseDragged, kCGMouseButtonCenter}; return true;
    case input::kBack: out = {kCGEventOtherMouseDown, kCGEventOtherMouseUp, kCGEventOtherMouseDragged, CGMouseButton(3)}; return true;
    case input::kForward: out = {kCGEventOtherMouseDown, kCGEventOtherMouseUp, kCGEventOtherMouseDragged, CGMouseButton(4)}; return true;
    default: return false;
  }
}

}  // namespace

struct MacInjector::Impl {
  CGEventSourceRef source = nullptr;
  uint32_t buttons = 0;  // held: bit per input::Button
  std::bitset<256> mods; // held modifier usages
  bool caps = false;     // Caps Lock (toggled by its press)
  double clickInterval = 0.5;
  double lastDown = 0;
  int lastButton = 0, clicks = 0;
  CGPoint lastPos{};
  int wheelY = 0, wheelX = 0; // what is left over, in 1/120 of a notch

  CGEventFlags flags() const {
    CGEventFlags f = 0;
    for (unsigned u = 0xE0; u <= 0xE7; ++u)
      if (mods[u]) f |= modifierFlag(u);
    if (caps) f |= kCGEventFlagMaskAlphaShift;
    return f;
  }
};

MacInjector::MacInjector() : impl_(new Impl) {
  impl_->source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
  impl_->clickInterval = NSEvent.doubleClickInterval;
  MacLayout::current(); // (read now, if this is the main thread; else by the time it is needed)
}

std::pair<double, double> MacInjector::keyRepeat() {
  const double delay = NSEvent.keyRepeatDelay * 1000, every = NSEvent.keyRepeatInterval * 1000;
  if (!(delay > 0) || !(every > 0) || delay > 10000 || every > 10000) return {0, 0}; // ("Off" is a very long time)
  return {delay, every};
}

MacInjector::~MacInjector() {
  if (impl_->source) CFRelease(impl_->source);
  delete impl_;
}

std::string MacInjector::blocked() { return CGPreflightPostEventAccess() ? "" : "permission"; }

void MacInjector::apply(const input::Event& e) {
  Impl& s = *impl_;
  auto post = [this](CGEventRef ev) {
    if (!ev) return;
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, kMark);
    if (instead) instead(ev);
    else CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    ++posted_;
  };
  auto current = [] {
    CGEventRef ev = CGEventCreate(nullptr);
    CGPoint p = ev ? CGEventGetLocation(ev) : CGPointZero;
    if (ev) CFRelease(ev);
    return p;
  };
  const uint32_t display = display_.load() ? display_.load() : CGMainDisplayID();
  const CGRect bounds = CGDisplayBounds(display); // (points, the global top-left origin, as the events take)
  auto clampToDisplay = [&](CGPoint p) {
    p.x = std::clamp(p.x, bounds.origin.x, bounds.origin.x + std::max(0.0, bounds.size.width - 1));
    p.y = std::clamp(p.y, bounds.origin.y, bounds.origin.y + std::max(0.0, bounds.size.height - 1));
    return p;
  };
  // a move while a button is held is a drag of that button (as the system makes it for a real mouse)
  auto move = [&](CGPoint to, int dx, int dy) {
    CGEventType type = kCGEventMouseMoved;
    CGMouseButton button = kCGMouseButtonLeft;
    for (int b = input::kLeft; b <= input::kForward; ++b) {
      ButtonInfo bi;
      if ((s.buttons & (1u << b)) && buttonInfo(b, bi)) {
        type = bi.dragged;
        button = bi.button;
        break;
      }
    }
    CGEventRef ev = CGEventCreateMouseEvent(s.source, type, to, button);
    if (!ev) return;
    CGEventSetIntegerValueField(ev, kCGMouseEventDeltaX, dx); // (games read the motion, not the position)
    CGEventSetIntegerValueField(ev, kCGMouseEventDeltaY, dy);
    CGEventSetFlags(ev, s.flags());
    post(ev);
  };

  switch (e.type) {
    case input::kMoveRel: {
      const CGPoint from = current();
      move(clampToDisplay(CGPointMake(from.x + e.a, from.y + e.b)), e.a, e.b);
      break;
    }
    case input::kMoveAbs: {
      // 0…65535 on the shared picture → that point of the shared display (to its last half point: the last pixel of one
      // with two to a point, and still inside the last one of any other – pointer.h, so every pixel is the one that was meant)
      const CGPoint from = current();
      CGPoint to = CGPointMake(bounds.origin.x + double(std::clamp(e.a, 0, 65535)) * std::max(0.0, bounds.size.width - 0.5) / 65535.0,
                               bounds.origin.y + double(std::clamp(e.b, 0, 65535)) * std::max(0.0, bounds.size.height - 0.5) / 65535.0);
      move(to, int(std::lround(to.x - from.x)), int(std::lround(to.y - from.y)));
      break;
    }
    case input::kButton: {
      ButtonInfo bi;
      if (!buttonInfo(e.a, bi)) return;
      const bool down = e.b != 0;
      const CGPoint at = current();
      if (down) {
        // a double (triple…) click: the same button again soon, near the same place (macOS counts it from this)
        const double t = nowSec();
        const bool again = s.lastButton == e.a && t - s.lastDown <= s.clickInterval &&
                           std::fabs(at.x - s.lastPos.x) <= 4 && std::fabs(at.y - s.lastPos.y) <= 4;
        s.clicks = again ? s.clicks + 1 : 1;
        s.lastDown = t;
        s.lastButton = e.a;
        s.lastPos = at;
        s.buttons |= 1u << e.a;
      } else {
        if (!(s.buttons & (1u << e.a))) return; // (not held: nothing to let go)
        s.buttons &= ~(1u << e.a);
      }
      CGEventRef ev = CGEventCreateMouseEvent(s.source, down ? bi.down : bi.up, at, bi.button);
      if (!ev) return;
      CGEventSetIntegerValueField(ev, kCGMouseEventClickState, s.lastButton == e.a ? std::max(1, s.clicks) : 1);
      CGEventSetIntegerValueField(ev, kCGMouseEventButtonNumber, int64_t(bi.button));
      CGEventSetFlags(ev, s.flags());
      post(ev);
      break;
    }
    case input::kWheel: {
      // in notches (lines), the rest kept for the next one: a slow trackpad's small steps add up, none is lost
      s.wheelY += e.a;
      s.wheelX += e.b;
      const int lines = s.wheelY / 120, cols = s.wheelX / 120;
      s.wheelY -= lines * 120;
      s.wheelX -= cols * 120;
      if (!lines && !cols) return;
      // Windows' sign: up and right are positive; the Mac's: up is positive, the horizontal wheel goes the other way
      CGEventRef ev = CGEventCreateScrollWheelEvent2(s.source, kCGScrollEventUnitLine, 2, lines, -cols, 0);
      if (!ev) return;
      CGEventSetFlags(ev, s.flags());
      post(ev);
      break;
    }
    case input::kText: {
      // The key that writes the character, where the layout has it on one (what a program sees is then what the keyboard
      // would have sent); any other character – an emoji, a letter of another layout – on no key of its own. With Control,
      // Option or Command held it is a shortcut: that key with them.
      const auto layout = MacLayout::current();
      const CGEventFlags held = s.flags();
      const bool shortcut = (held & (kCGEventFlagMaskControl | kCGEventFlagMaskAlternate | kCGEventFlagMaskCommand)) != 0;
      auto press = [&](CGKeyCode code, CGEventFlags flags, const UniChar* c, size_t n) {
        for (bool down : {true, false}) {
          CGEventRef ev = CGEventCreateKeyboardEvent(s.source, code, down);
          if (!ev) return;
          CGEventSetFlags(ev, flags);
          if (c) CGEventKeyboardSetUnicodeString(ev, n, c);
          post(ev);
        }
      };
      @autoreleasepool {
        NSString* text = [[NSString alloc] initWithBytes:e.text.data() length:e.text.size() encoding:NSUTF8StringEncoding];
        [text enumerateSubstringsInRange:NSMakeRange(0, text.length)
                                 options:NSStringEnumerationByComposedCharacterSequences
                              usingBlock:^(NSString* one, NSRange, NSRange, BOOL*) {
                                UniChar c[20]; // (as much as one key event is known to carry)
                                if (shortcut) {
                                  if (one.length != 1) return;
                                  const char32_t letter = [one.lowercaseString characterAtIndex:0];
                                  auto key = layout ? layout->keyFor(letter) : std::nullopt;
                                  if (!key || key->option) { // (not on this layout – Command+C on a Cyrillic one –: its Latin place)
                                    const keys::Key* k = letter >= 'a' && letter <= 'z' ? keys::byUsage(4 + letter - 'a') : nullptr;
                                    if (!k) return;
                                    key = LayoutKey{k->mac};
                                  }
                                  press(key->code, held | (key->shift ? kCGEventFlagMaskShift : 0), nullptr, 0);
                                  return;
                                }
                                for (NSUInteger at = 0; at < one.length; at += 20) {
                                  const NSUInteger n = std::min<NSUInteger>(20, one.length - at);
                                  [one getCharacters:c range:NSMakeRange(at, n)];
                                  const auto key = layout && one.length == 1 ? layout->keyFor(c[0]) : std::nullopt;
                                  const bool own = key && !key->option;
                                  press(own ? key->code : 0, own && key->shift ? kCGEventFlagMaskShift : 0, c, n);
                                }
                              }];
      }
      break;
    }
    case input::kKey: {
      const keys::Key* k = keys::byUsage(unsigned(e.a));
      if (!k || k->mac == keys::kNoMac) return;
      const bool down = e.b != 0;
      const CGEventFlags mod = modifierFlag(unsigned(e.a));
      if (mod || e.a == 0x39) {
        // Shift, Control, Option, Command and Caps Lock: the held modifiers change (macOS's flags-changed event)
        if (mod) {
          if (s.mods[size_t(e.a)] == down) return;
          s.mods[size_t(e.a)] = down;
        } else {
          if (!down) return; // (Caps Lock turns on and off with its press)
          s.caps = !s.caps;
        }
        CGEventRef ev = CGEventCreateKeyboardEvent(s.source, CGKeyCode(k->mac), down);
        if (!ev) return;
        CGEventSetType(ev, kCGEventFlagsChanged);
        CGEventSetFlags(ev, s.flags());
        post(ev);
        return;
      }
      // (left of the 1, beside the left Shift: which code that is depends on the layout)
      const auto layout = MacLayout::current();
      const uint16_t code = layout ? layout->codeOf(unsigned(e.a), k->mac) : k->mac;
      CGEventRef ev = CGEventCreateKeyboardEvent(s.source, CGKeyCode(code), down);
      if (!ev) return;
      CGEventSetFlags(ev, s.flags() | keyFlags(k->mac));
      if (e.repeat) CGEventSetIntegerValueField(ev, kCGKeyboardEventAutorepeat, 1);
      post(ev);
      break;
    }
    case input::kState: break; // (the receiver turns these into presses and releases)
    case input::kPad: break;   // (macOS has no virtual game controller for apps: inputPads says 0, so none are sent)
  }
}

}  // namespace ss
