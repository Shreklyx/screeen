#include "layout_mac.h"

#import <Carbon/Carbon.h>
#import <Foundation/Foundation.h>

#include <mutex>

namespace ss {

namespace {

std::mutex gMu;
std::shared_ptr<const MacLayout> gLayout; // (gMu)

/** Main thread only: macOS answers nowhere else. */
void readLayout() {
  TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
  if (!source) return;
  auto data = static_cast<CFDataRef>(TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData));
  if (data) {
    auto fresh = std::make_shared<const MacLayout>(CFDataGetBytePtr(data), LMGetKbdType());
    std::lock_guard<std::mutex> l(gMu);
    gLayout = std::move(fresh);
  }
  CFRelease(source);
}

void follow() {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    [NSDistributedNotificationCenter.defaultCenter addObserverForName:(__bridge NSString*)kTISNotifySelectedKeyboardInputSourceChanged
                                                               object:nil
                                                                queue:NSOperationQueue.mainQueue
                                                           usingBlock:^(NSNotification*) { readLayout(); }];
    readLayout();
  });
}

}  // namespace

std::shared_ptr<const MacLayout> MacLayout::current() {
  if (NSThread.isMainThread) follow();
  else {
    static std::once_flag asked;
    std::call_once(asked, [] { dispatch_async(dispatch_get_main_queue(), ^{ follow(); }); });
  }
  std::lock_guard<std::mutex> l(gMu);
  return gLayout;
}

MacLayout::MacLayout(const void* uchr, uint32_t keyboardType) {
  auto* layout = static_cast<const UCKeyboardLayout*>(uchr);
  auto written = [&](uint16_t code, uint32_t modifiers) -> char32_t {
    UInt32 dead = 0;
    UniChar c[4];
    UniCharCount n = 0;
    if (UCKeyTranslate(layout, code, kUCKeyActionDown, modifiers, keyboardType, kUCKeyTranslateNoDeadKeysMask, &dead, 4, &n, c) != noErr) return 0;
    if (n == 1 && !UCIsSurrogateHighCharacter(c[0])) return c[0];
    if (n == 2 && UCIsSurrogateHighCharacter(c[0])) return UCGetUnicodeScalarValueForSurrogatePair(c[0], c[1]);
    return 0;
  };
  // (the plain ones first: a character that is on the layout twice is pressed the simple way)
  constexpr uint32_t shift = shiftKey >> 8, option = optionKey >> 8;
  for (uint32_t with : {0u, shift, option, shift | option})
    for (uint16_t code = 0; code < 0x80; ++code) {
      if (code >= 0x41 && code <= 0x5C && code != 0x5D && code != 0x5E) continue; // (the keypad's: another key than the row's)
      const char32_t c = written(code, with);
      if (c < 0x20 || (c >= 0x7F && c < 0xA0) || (c >= 0xF700 && c < 0xF900)) continue;
      keys_.emplace(c, LayoutKey{code, (with & shift) != 0, (with & option) != 0});
    }
  const char32_t beside = written(kVK_ANSI_Grave, 0);
  drawnForIso_ = beside && beside != U'`';
}

std::optional<LayoutKey> MacLayout::keyFor(char32_t c) const {
  const auto it = keys_.find(c);
  if (it == keys_.end()) return std::nullopt;
  return it->second;
}

uint16_t MacLayout::codeOf(unsigned usage, uint16_t usual) const {
  if (!drawnForIso_) return usual;
  if (usage == 0x35) return kVK_ISO_Section;
  if (usage == 0x64) return kVK_ANSI_Grave;
  return usual;
}

bool isoKeyboard(uint32_t keyboardType) { return KBGetLayoutType(SInt16(keyboardType)) == kKeyboardISO; }

}  // namespace ss
