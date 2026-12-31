#import "clip_mac.h"

#import <ApplicationServices/ApplicationServices.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>

namespace ss {

namespace {

// (nspasteboard.org: what a password manager marks a password with, and what is only there for a moment)
NSPasteboardType const kConcealed = @"org.nspasteboard.ConcealedType", kTransient = @"org.nspasteboard.TransientType";
NSPasteboardType const kSign = @"hu.mozizas.screenshare.files"; // the other computer's files: nothing for another app

/** Pictures that are turned into PNG, the best first (what is there as PNG is taken as it is). */
NSArray<NSPasteboardType>* pictures() { return @[ NSPasteboardTypeTIFF, UTTypeJPEG.identifier, UTTypeHEIC.identifier, UTTypeGIF.identifier, UTTypeBMP.identifier ]; }

std::string u(NSString* s) { return s ? std::string(s.UTF8String ?: "") : std::string(); }
NSString* ns(const std::string& s) { return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding] ?: @""; }
Bytes bytes(NSData* d) { const auto* p = static_cast<const uint8_t*>(d.bytes); return Bytes(p, p + d.length); }

/** Lines that end as they do everywhere but on Windows and on very old Macs. */
std::string lines(std::string s) {
  if (s.find('\r') == std::string::npos) return s;
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '\r') out += s[i];
    else if (i + 1 >= s.size() || s[i + 1] != '\n') out += '\n';
  }
  return out;
}

/** The folder that Finder shows in its window in front, when it is in front; the desktop, when that is. */
std::string finderFolder() {
  NSRunningApplication* front = NSWorkspace.sharedWorkspace.frontmostApplication;
  if (![front.bundleIdentifier isEqualToString:@"com.apple.finder"] || !AXIsProcessTrusted()) return "";
  auto get = [](AXUIElementRef of, CFStringRef what) -> id {
    CFTypeRef v = nullptr;
    return AXUIElementCopyAttributeValue(of, what, &v) == kAXErrorSuccess ? CFBridgingRelease(v) : nil;
  };
  const AXUIElementRef app = AXUIElementCreateApplication(front.processIdentifier);
  id const finder = CFBridgingRelease(app);
  AXUIElementSetMessagingTimeout(app, 0.4f); // (each answer: this is the main thread)
  id at = get(app, kAXFocusedUIElementAttribute);
  for (int up = 0; at && up < 40; up++) { // (from what is chosen there up to its window)
    if (CFGetTypeID((__bridge CFTypeRef)at) != AXUIElementGetTypeID()) return "";
    NSString* role = get((__bridge AXUIElementRef)at, kAXRoleAttribute);
    if ([role isEqual:(__bridge NSString*)kAXWindowRole]) {
      NSString* where = get((__bridge AXUIElementRef)at, kAXDocumentAttribute);
      NSURL* url = [where isKindOfClass:NSString.class] ? [NSURL URLWithString:where] : nil;
      return url.isFileURL ? u(url.path.precomposedStringWithCanonicalMapping) : ""; // (a search, AirDrop: no folder)
    }
    if ([role isEqual:(__bridge NSString*)kAXApplicationRole]) break;
    at = get((__bridge AXUIElementRef)at, kAXParentAttribute);
  }
  (void)finder;
  return at ? u([NSSearchPathForDirectoriesInDomains(NSDesktopDirectory, NSUserDomainMask, YES).firstObject precomposedStringWithCanonicalMapping]) : "";
}

class MacBoard : public clip::Board {
 public:
  explicit MacBoard(NSPasteboard* p) : p_(p) {}

  uint64_t number() override { return uint64_t(p_.changeCount); }
  bool mayRead(bool pressed) override { return pressed || macClipAccess(p_) == ClipAccess::Yes; }

  bool read(clip::Content& c) override {
    @autoreleasepool {
      NSArray<NSPasteboardType>* types = p_.types;
      if (!types.count) return true; // (nothing on it)
      auto has = [&](NSPasteboardType t) { return bool([types containsObject:t]); };
      c.hidden = has(kConcealed) || has(kTransient);
      if (has(NSPasteboardTypeFileURL)) {
        NSArray<NSURL*>* urls = [p_ readObjectsForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
        for (NSURL* one in urls) {
          NSString* path = (one.filePathURL ?: one).path;
          if (path.length) c.files.push_back(u(path.precomposedStringWithCanonicalMapping));
        }
        if (c.files.empty()) c.closed = true;
        return true;
      }
      c.text = lines(u([p_ stringForType:NSPasteboardTypeString]));
      c.html = u([p_ stringForType:NSPasteboardTypeHTML]);
      c.rtf = [&] {
        const Bytes b = bytes([p_ dataForType:NSPasteboardTypeRTF]);
        const bool plain = std::none_of(b.begin(), b.end(), [](uint8_t x) { return x >= 0x80; }); // (as it should be)
        return plain ? std::string(b.begin(), b.end()) : std::string();
      }();
      if (c.text.empty()) { // (with text, a picture is only how that looks)
        if (NSData* png = [p_ dataForType:NSPasteboardTypePNG]) {
          c.picture = bytes(png);
        } else if (NSPasteboardType t = [p_ availableTypeFromArray:pictures()]) {
          c.raw = bytes([p_ dataForType:t]);
          c.rawKind = c.raw.empty() ? 0 : 1;
        }
      }
      c.other = c.empty();
      // (there is something of ours to take, and nothing came: macOS did not give it)
      c.closed = c.other && [p_ availableTypeFromArray:[@[ NSPasteboardTypeString, NSPasteboardTypeHTML, NSPasteboardTypeRTF, NSPasteboardTypePNG ] arrayByAddingObjectsFromArray:pictures()]] &&
                 macClipAccess(p_) != ClipAccess::Yes;
      return true;
    }
  }

  bool write(const clip::Content& c) override {
    @autoreleasepool {
      // (a password stays on this Mac: not to the iPhone beside it either)
      [p_ prepareForNewContentsWithOptions:c.hidden ? NSPasteboardContentsCurrentHostOnly : 0];
      if (!c.files.empty()) {
        NSMutableArray<NSURL*>* urls = [NSMutableArray array];
        for (const std::string& path : c.files) [urls addObject:[NSURL fileURLWithPath:ns(path)]];
        return [p_ writeObjects:urls];
      }
      NSPasteboardItem* item = [NSPasteboardItem new];
      if (c.sign) [item setData:[NSData dataWithBytes:"1" length:1] forType:kSign];
      if (!c.text.empty()) [item setString:ns(c.text) forType:NSPasteboardTypeString];
      if (!c.html.empty()) [item setString:ns(c.html) forType:NSPasteboardTypeHTML];
      if (!c.rtf.empty()) [item setData:[NSData dataWithBytes:c.rtf.data() length:c.rtf.size()] forType:NSPasteboardTypeRTF];
      if (!c.picture.empty()) [item setData:[NSData dataWithBytes:c.picture.data() length:c.picture.size()] forType:NSPasteboardTypePNG]; // (macOS makes a TIFF of it for those that want one)
      if (!item.types.count) return true;
      if (c.hidden) [item setString:@"" forType:kConcealed];
      return [p_ writeObjects:@[ item ]];
    }
  }

  std::string front() override { return p_ == NSPasteboard.generalPasteboard ? finderFolder() : ""; }

  void fit(clip::Content& c) override {
    if (c.rawKind) c.picture = macPng(c.raw);
    c.raw.clear(), c.raw.shrink_to_fit(), c.rawKind = 0;
  }

 private:
  NSPasteboard* p_;
};

} // namespace

ClipAccess macClipAccess(NSPasteboard* of) {
  if (@available(macOS 15.4, *)) {
    switch (of.accessBehavior) {
      case NSPasteboardAccessBehaviorDefault: return ClipAccess::New;
      case NSPasteboardAccessBehaviorAsk: return ClipAccess::Ask;
      case NSPasteboardAccessBehaviorAlwaysDeny: return ClipAccess::No;
      case NSPasteboardAccessBehaviorAlwaysAllow: break;
    }
  }
  return ClipAccess::Yes;
}

Bytes macPng(const Bytes& picture) {
  @autoreleasepool {
    NSData* in = [NSData dataWithBytesNoCopy:const_cast<uint8_t*>(picture.data()) length:picture.size() freeWhenDone:NO];
    const CGImageSourceRef from = CGImageSourceCreateWithData((__bridge CFDataRef)in, nullptr);
    if (!from) return {};
    id const kept = CFBridgingRelease(from);
    NSDictionary* is = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(from, 0, nullptr));
    const double w = [is[(__bridge NSString*)kCGImagePropertyPixelWidth] doubleValue], h = [is[(__bridge NSString*)kCGImagePropertyPixelHeight] doubleValue];
    if (w < 1 || h < 1 || w > 65535 || h > 65535 || w * h > 100e6) return {};
    NSMutableData* out = [NSMutableData data];
    const CGImageDestinationRef to = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)out, (__bridge CFStringRef)UTTypePNG.identifier, 1, nullptr);
    if (!to) return {};
    id const made = CFBridgingRelease(to);
    CGImageDestinationAddImageFromSource(to, from, 0, nullptr);
    const bool good = CGImageDestinationFinalize(to);
    (void)kept, (void)made;
    return good ? bytes(out) : Bytes();
  }
}

std::shared_ptr<clip::Board> macBoard(NSPasteboard* of) { return std::make_shared<MacBoard>(of); }

void macClipLook(NSPasteboard* of) { (void)[of stringForType:NSPasteboardTypeString]; }

clip::Setup macClipboard(NSPasteboard* of) {
  clip::Setup s;
  s.board = macBoard(of ?: [NSPasteboard pasteboardWithUniqueName]);
  s.onBoard = [](std::function<void()> fn) {
    auto kept = std::make_shared<std::function<void()>>(std::move(fn));
    dispatch_async(dispatch_get_main_queue(), ^{ (*kept)(); });
  };
  return s;
}

} // namespace ss
