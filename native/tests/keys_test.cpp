// The key tables: every usage once, every Windows key and Mac key read back as the usage it came from.
#include "hid_keys.h"

#include <cstdio>
#include <set>
#include <utility>

using namespace ss::keys;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

int main() {
  std::set<unsigned> usages;
  std::set<std::pair<unsigned, bool>> scancodes;
  int windows = 0, mac = 0;
  for (const Key& k : kKeys) {
    CHECK(usages.insert(k.usage).second);                    // a usage once
    CHECK(k.usage >= 4);                                     // (0–3: no key)
    CHECK(k.sc || k.vk);                                     // Windows can press every one
    if (k.sc) CHECK(scancodes.insert({k.sc, k.e0}).second);  // one Windows key, one usage
    CHECK(byUsage(k.usage) == &k);
    // a Windows viewer's key → the same usage
    CHECK(usageFromWindows(k.sc, k.e0, k.vk) == k.usage);
    ++windows;
    if (k.mac != kNoMac) {
      uint8_t back = usageFromMac(k.mac);
      // (the Mac's shared keys: Print Screen / Scroll Lock / Pause come back as F13–F15, International2 as Lang1)
      const bool shared = k.usage == 0x46 || k.usage == 0x47 || k.usage == 0x48 || k.usage == 0x88;
      CHECK(shared ? byUsage(back) && byUsage(back)->mac == k.mac : back == k.usage);
      ++mac;
    }
  }
  // what a game uses, as expected
  CHECK(byUsage(0x04)->sc == 0x1E && byUsage(0x04)->mac == 0x00);  // A
  CHECK(byUsage(0x1A)->sc == 0x11 && byUsage(0x1A)->mac == 0x0D);  // W
  CHECK(byUsage(0x2C)->sc == 0x39 && byUsage(0x2C)->mac == 0x31);  // Space
  CHECK(byUsage(0xE6)->sc == 0x38 && byUsage(0xE6)->e0);           // AltGr
  CHECK(byUsage(0xE2)->sc == 0x38 && !byUsage(0xE2)->e0);          // Alt
  CHECK(byUsage(0x58)->sc == 0x1C && byUsage(0x58)->e0);           // keypad Enter
  CHECK(byUsage(0x28)->sc == 0x1C && !byUsage(0x28)->e0);          // Enter
  CHECK(byUsage(0x52)->sc == 0x48 && byUsage(0x52)->e0);           // Up (not keypad 8)
  CHECK(byUsage(0x48)->vk == 0x13 && byUsage(0x53)->vk == 0x90);  // Pause, Num Lock
  CHECK(!byUsage(0) && !byUsage(3) && !byUsage(0xE8) && !byUsage(0xFF));
  CHECK(usageFromWindows(0x7F, false) == 0 && usageFromMac(0xFE) == 0);
  // left of the 1 (Hungarian 0), and beside the left Shift (Í): by the kind of the Mac's keyboard
  CHECK(usageFromMac(0x32) == 0x35 && usageFromMac(0x0A) == 0x64);
  CHECK(usageFromMac(0x0A, true) == 0x35 && usageFromMac(0x32, true) == 0x64 && usageFromMac(0x00, true) == 0x04);
  // the letters, digits, modifiers and arrows: all there
  for (unsigned u = 0x04; u <= 0x52; ++u) if (u != 0x32) CHECK(byUsage(u));
  for (unsigned u = 0xE0; u <= 0xE7; ++u) CHECK(byUsage(u) && byUsage(u)->mac != kNoMac);
  if (failures) return 1;
  std::printf("keys_test: ok (%d keys; %d on the Mac)\n", windows, mac);
  return 0;
}
