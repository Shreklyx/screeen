#pragma once
#include "../common/input.h"
#include <array>
#include <cstdint>
#include <algorithm>
namespace ss::hid {
// Standard HID mouse (5 buttons, 16-bit relative X/Y, vertical wheel), keyboard boot report.
// This encoder is transport-independent. It DOES NOT create a Windows HID device.
struct MouseReport { uint8_t buttons=0; int16_t dx=0,dy=0; int8_t wheel=0; };
struct KeyboardReport { uint8_t modifiers=0; uint8_t reserved=0; std::array<uint8_t,6> usages{}; };
class Reports {
 public:
  MouseReport mouse{};
  KeyboardReport keyboard{};
  std::array<bool,256> held{};
  bool apply(const ss::input::Event& e) {
    switch(e.type) {
      case ss::input::kMoveRel:
        mouse.dx = clamp16(e.a); mouse.dy = clamp16(e.b); return true;
      case ss::input::kButton:
        if(e.a<1||e.a>5||(e.b!=0&&e.b!=1)) return false;
        if(e.b) mouse.buttons |= uint8_t(1u<<(e.a-1));
        else mouse.buttons &= uint8_t(~(1u<<(e.a-1)));
        return true;
      case ss::input::kWheel:
        mouse.wheel = static_cast<int8_t>(std::clamp(e.a/120,-127,127));return true;
      case ss::input::kKey:
        if(e.a<4||e.a>255||(e.b!=0&&e.b!=1)) return false;
        held[static_cast<size_t>(e.a)] = e.b!=0; rebuild(); return true;
      case ss::input::kState:
        // INPUT indexes bits by button number (1..5); HID starts at bit 0.
        mouse.buttons=uint8_t((e.buttons >> ss::input::kLeft) & 0x1f);
        for(size_t i=0;i<256;++i) held[i]=(e.keys[i/8]&(1u<<(i%8)))!=0;
        rebuild(); return true;
      default:return false;
    }
  }
  void clearTransient() { mouse.dx=0;mouse.dy=0;mouse.wheel=0; }
  void releaseAll() { mouse={};held.fill(false);rebuild(); }
 private:
  static int16_t clamp16(int32_t v) {return static_cast<int16_t>(std::clamp(v,-32768,32767));}
  void rebuild() {
    keyboard={};size_t n=0;
    for(size_t i=0xe0;i<=0xe7;++i) if(held[i]) keyboard.modifiers |= uint8_t(1u<<(i-0xe0));
    for(size_t i=4;i<256;++i) if(held[i] && (i<0xe0||i>0xe7)) {
      if(n<6) keyboard.usages[n++]=static_cast<uint8_t>(i);
      else {keyboard.usages.fill(1);break;} // HID ErrorRollOver, never silently drop keys.
    }
  }
};
}
