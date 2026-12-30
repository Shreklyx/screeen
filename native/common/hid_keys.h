// Screen Share – remote control: one key, the same on every computer.
//
// The viewer sends USB HID keyboard usages (page 7) – the key's place, not its letter: the sharer's own keyboard
// layout makes the letter, as if the key were pressed there. Here: a usage → the Windows scancode (set 1, as
// SendInput takes it, with its E0 flag) and the Mac's virtual key code, and back (what a Windows or Mac viewer
// reads from its keyboard → the usage it sends).
//
// Not here, on purpose: the Ctrl+Alt+Del of Windows' secure desktop (no program may send it – nor do we), media
// and power keys (another usage page).
#pragma once

#include <cstddef>
#include <cstdint>

namespace ss::keys {

struct Key {
  uint8_t usage;   // HID usage (page 7)
  uint8_t sc;      // Windows set-1 scancode (0: none – use vk)
  bool e0;         // the scancode's E0 prefix (KEYEVENTF_EXTENDEDKEY)
  uint8_t vk;      // Windows virtual key, where a scancode alone is not enough (Pause, Num Lock); else 0
  uint8_t mac;     // the Mac's kVK_ code (0xFF: none; kVK_ANSI_A is 0)
};

constexpr uint8_t kNoMac = 0xFF;

// (in usage order)
constexpr Key kKeys[] = {
  {0x04, 0x1E, false, 0, 0x00}, {0x05, 0x30, false, 0, 0x0B}, {0x06, 0x2E, false, 0, 0x08}, {0x07, 0x20, false, 0, 0x02}, // A B C D
  {0x08, 0x12, false, 0, 0x0E}, {0x09, 0x21, false, 0, 0x03}, {0x0A, 0x22, false, 0, 0x05}, {0x0B, 0x23, false, 0, 0x04}, // E F G H
  {0x0C, 0x17, false, 0, 0x22}, {0x0D, 0x24, false, 0, 0x26}, {0x0E, 0x25, false, 0, 0x28}, {0x0F, 0x26, false, 0, 0x25}, // I J K L
  {0x10, 0x32, false, 0, 0x2E}, {0x11, 0x31, false, 0, 0x2D}, {0x12, 0x18, false, 0, 0x1F}, {0x13, 0x19, false, 0, 0x23}, // M N O P
  {0x14, 0x10, false, 0, 0x0C}, {0x15, 0x13, false, 0, 0x0F}, {0x16, 0x1F, false, 0, 0x01}, {0x17, 0x14, false, 0, 0x11}, // Q R S T
  {0x18, 0x16, false, 0, 0x20}, {0x19, 0x2F, false, 0, 0x09}, {0x1A, 0x11, false, 0, 0x0D}, {0x1B, 0x2D, false, 0, 0x07}, // U V W X
  {0x1C, 0x15, false, 0, 0x10}, {0x1D, 0x2C, false, 0, 0x06},                                                             // Y Z
  {0x1E, 0x02, false, 0, 0x12}, {0x1F, 0x03, false, 0, 0x13}, {0x20, 0x04, false, 0, 0x14}, {0x21, 0x05, false, 0, 0x15}, // 1 2 3 4
  {0x22, 0x06, false, 0, 0x17}, {0x23, 0x07, false, 0, 0x16}, {0x24, 0x08, false, 0, 0x1A}, {0x25, 0x09, false, 0, 0x1C}, // 5 6 7 8
  {0x26, 0x0A, false, 0, 0x19}, {0x27, 0x0B, false, 0, 0x1D},                                                             // 9 0
  {0x28, 0x1C, false, 0, 0x24}, // Enter
  {0x29, 0x01, false, 0, 0x35}, // Escape
  {0x2A, 0x0E, false, 0, 0x33}, // Backspace
  {0x2B, 0x0F, false, 0, 0x30}, // Tab
  {0x2C, 0x39, false, 0, 0x31}, // Space
  {0x2D, 0x0C, false, 0, 0x1B}, // - _
  {0x2E, 0x0D, false, 0, 0x18}, // = +
  {0x2F, 0x1A, false, 0, 0x21}, // [ {
  {0x30, 0x1B, false, 0, 0x1E}, // ] }
  {0x31, 0x2B, false, 0, 0x2A}, // \ |
  {0x33, 0x27, false, 0, 0x29}, // ; :
  {0x34, 0x28, false, 0, 0x27}, // ' "
  {0x35, 0x29, false, 0, 0x32}, // ` ~
  {0x36, 0x33, false, 0, 0x2B}, // , <
  {0x37, 0x34, false, 0, 0x2F}, // . >
  {0x38, 0x35, false, 0, 0x2C}, // / ?
  {0x39, 0x3A, false, 0, 0x39}, // Caps Lock
  {0x3A, 0x3B, false, 0, 0x7A}, {0x3B, 0x3C, false, 0, 0x78}, {0x3C, 0x3D, false, 0, 0x63}, {0x3D, 0x3E, false, 0, 0x76}, // F1–F4
  {0x3E, 0x3F, false, 0, 0x60}, {0x3F, 0x40, false, 0, 0x61}, {0x40, 0x41, false, 0, 0x62}, {0x41, 0x42, false, 0, 0x64}, // F5–F8
  {0x42, 0x43, false, 0, 0x65}, {0x43, 0x44, false, 0, 0x6D}, {0x44, 0x57, false, 0, 0x67}, {0x45, 0x58, false, 0, 0x6F}, // F9–F12
  {0x46, 0x37, true, 0, 0x69},  // Print Screen (the Mac: F13)
  {0x47, 0x46, false, 0, 0x6B}, // Scroll Lock (the Mac: F14)
  {0x48, 0, false, 0x13, 0x71}, // Pause (Windows: VK_PAUSE – its scancode is a sequence; the Mac: F15)
  {0x49, 0x52, true, 0, 0x72},  // Insert (the Mac: Help)
  {0x4A, 0x47, true, 0, 0x73},  // Home
  {0x4B, 0x49, true, 0, 0x74},  // Page Up
  {0x4C, 0x53, true, 0, 0x75},  // Delete (forward)
  {0x4D, 0x4F, true, 0, 0x77},  // End
  {0x4E, 0x51, true, 0, 0x79},  // Page Down
  {0x4F, 0x4D, true, 0, 0x7C},  // Right
  {0x50, 0x4B, true, 0, 0x7B},  // Left
  {0x51, 0x50, true, 0, 0x7D},  // Down
  {0x52, 0x48, true, 0, 0x7E},  // Up
  {0x53, 0, false, 0x90, 0x47}, // Num Lock (Windows: VK_NUMLOCK; the Mac: keypad Clear)
  {0x54, 0x35, true, 0, 0x4B},  // keypad /
  {0x55, 0x37, false, 0, 0x43}, // keypad *
  {0x56, 0x4A, false, 0, 0x4E}, // keypad -
  {0x57, 0x4E, false, 0, 0x45}, // keypad +
  {0x58, 0x1C, true, 0, 0x4C},  // keypad Enter
  {0x59, 0x4F, false, 0, 0x53}, {0x5A, 0x50, false, 0, 0x54}, {0x5B, 0x51, false, 0, 0x55}, // keypad 1 2 3
  {0x5C, 0x4B, false, 0, 0x56}, {0x5D, 0x4C, false, 0, 0x57}, {0x5E, 0x4D, false, 0, 0x58}, // keypad 4 5 6
  {0x5F, 0x47, false, 0, 0x59}, {0x60, 0x48, false, 0, 0x5B}, {0x61, 0x49, false, 0, 0x5C}, // keypad 7 8 9
  {0x62, 0x52, false, 0, 0x52}, // keypad 0
  {0x63, 0x53, false, 0, 0x41}, // keypad .
  {0x64, 0x56, false, 0, 0x0A}, // the key next to left Shift on ISO keyboards (Hungarian Í); the Mac: §
  {0x65, 0x5D, true, 0, 0x6E},  // Menu (Application)
  {0x67, 0x59, false, 0, 0x51}, // keypad =
  {0x68, 0x64, false, 0, 0x69}, {0x69, 0x65, false, 0, 0x6B}, {0x6A, 0x66, false, 0, 0x71}, {0x6B, 0x67, false, 0, 0x6A}, // F13–F16
  {0x6C, 0x68, false, 0, 0x40}, {0x6D, 0x69, false, 0, 0x4F}, {0x6E, 0x6A, false, 0, 0x50}, {0x6F, 0x6B, false, 0, 0x5A}, // F17–F20
  {0x70, 0x6C, false, 0, kNoMac}, {0x71, 0x6D, false, 0, kNoMac}, {0x72, 0x6E, false, 0, kNoMac}, {0x73, 0x76, false, 0, kNoMac}, // F21–F24
  {0x7F, 0x20, true, 0, 0x4A},  // Mute
  {0x80, 0x30, true, 0, 0x48},  // Volume Up
  {0x81, 0x2E, true, 0, 0x49},  // Volume Down
  {0x85, 0x7E, false, 0, 0x5F}, // keypad , (Brazil / JIS)
  {0x87, 0x73, false, 0, 0x5E}, // International1 (JIS Ro / _)
  {0x88, 0x70, false, 0, 0x68}, // International2 (JIS Katakana/Hiragana; the Mac: Kana)
  {0x89, 0x7D, false, 0, 0x5D}, // International3 (JIS Yen)
  {0x8A, 0x79, false, 0, kNoMac}, // International4 (Henkan)
  {0x8B, 0x7B, false, 0, kNoMac}, // International5 (Muhenkan)
  {0x90, 0x72, false, 0, 0x68}, // Lang1 (Korean Hangul / the Mac: Kana)
  {0x91, 0x71, false, 0, 0x66}, // Lang2 (Korean Hanja / the Mac: Eisu)
  {0xE0, 0x1D, false, 0, 0x3B}, // Left Control
  {0xE1, 0x2A, false, 0, 0x38}, // Left Shift
  {0xE2, 0x38, false, 0, 0x3A}, // Left Alt (Option)
  {0xE3, 0x5B, true, 0, 0x37},  // Left Windows (Command)
  {0xE4, 0x1D, true, 0, 0x3E},  // Right Control
  {0xE5, 0x36, false, 0, 0x3C}, // Right Shift
  {0xE6, 0x38, true, 0, 0x3D},  // Right Alt (AltGr; Option)
  {0xE7, 0x5C, true, 0, 0x36},  // Right Windows (Command)
};

/** The key for a usage; nullptr: not one we send or apply. */
inline const Key* byUsage(unsigned usage) {
  for (const Key& k : kKeys)
    if (k.usage == usage) return &k;
  return nullptr;
}

/** A Windows viewer's key (its scancode and E0 flag, as raw input gives them) → the usage; 0: none. */
inline uint8_t usageFromWindows(unsigned sc, bool e0, unsigned vk = 0) {
  if (vk == 0x13) return 0x48; // Pause
  if (vk == 0x90) return 0x53; // Num Lock
  for (const Key& k : kKeys)
    if (k.sc && k.sc == sc && k.e0 == e0) return k.usage;
  return 0;
}

/** A Mac viewer's key (NSEvent keyCode) → the usage; 0: none. `iso`: it was pressed on a keyboard with a key beside the
 *  left Shift (European ones) – there macOS gives the codes of that one and of the one left of the 1 the other way round. */
inline uint8_t usageFromMac(unsigned code, bool iso = false) {
  if (iso && code == 0x0A) return 0x35;
  if (iso && code == 0x32) return 0x64;
  // (one Mac key for two usages: the Mac has F13–F15 where a PC has Print Screen, Scroll Lock, Pause, and one Kana key)
  if (code == 0x69) return 0x68; // F13
  if (code == 0x6B) return 0x69; // F14
  if (code == 0x71) return 0x6A; // F15
  if (code == 0x68) return 0x90; // Kana
  for (const Key& k : kKeys)
    if (k.mac != kNoMac && k.mac == code) return k.usage;
  return 0;
}

}  // namespace ss::keys
