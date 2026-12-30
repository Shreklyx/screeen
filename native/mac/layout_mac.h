// Which key of this Mac writes a character: on the keyboard layout that is chosen now, whatever it is.
//
// Remote control sends keys by their place (common/hid_keys.h) and lets this Mac's layout make the letter. Two things
// need the way back. A character typed on a phone while Command or Control is held is a shortcut: the key has to be
// pressed that writes this character here (⌘Z is another key on a Hungarian layout than on an American one). And two keys
// have no place of their own in macOS: what a PC has left of the 1 and what it has beside the left Shift are the codes
// 0x0A and 0x32 – which is which depends on what the layout was drawn for.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>

namespace ss {

struct LayoutKey {
  uint16_t code = 0; // kVK_…
  bool shift = false, option = false;
};

class MacLayout {
 public:
  /** The layout chosen now; follows it when it changes. nullptr: not known yet (it is asked for on the main thread, where
   *  macOS wants that – called there, it is there at once). */
  static std::shared_ptr<const MacLayout> current();

  /** From a layout's own data ('uchr'), for this type of keyboard. */
  MacLayout(const void* uchr, uint32_t keyboardType);

  /** The key that writes this character alone; the one with the fewest modifiers. */
  std::optional<LayoutKey> keyFor(char32_t c) const;

  /** The code of the key at this place (a HID usage): `usual`, the table's, but for the two that change places. */
  uint16_t codeOf(unsigned usage, uint16_t usual) const;

 private:
  std::unordered_map<char32_t, LayoutKey> keys_;
  bool drawnForIso_ = false; // the key beside the left Shift is 0x32 (í, <), the one left of the 1 is 0x0A (0, ^)
};

/** A key pressed on this kind of keyboard (an event's own field): are those two keys' codes the other way round? */
bool isoKeyboard(uint32_t keyboardType);

}  // namespace ss
