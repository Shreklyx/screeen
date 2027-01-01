// What the tests of the Mac app's windows beside the main one share („Fájlok”, „Indítás és BIOS”): pictures of them, the sheets –
// not shown, answered here –, looking for what is there. After test_kit.h.
#pragma once

#import <objc/runtime.h>

static NSString* folder = nil; // for the pictures

static void draw(NSView* v, NSString* name) {
  if (!folder) return;
  [v.window layoutIfNeeded];
  [v.window displayIfNeeded];
  const CGFloat k = 2;
  NSBitmapImageRep* b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:NSInteger(v.bounds.size.width * k) pixelsHigh:NSInteger(v.bounds.size.height * k)
                                                             bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
  b.size = v.bounds.size;
  [v.effectiveAppearance performAsCurrentDrawingAppearance:^{
    NSGraphicsContext* g = [NSGraphicsContext graphicsContextWithBitmapImageRep:b];
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = g;
    [[NSColor colorWithWhite:0.14 alpha:1] set];
    NSRectFill(v.bounds);
    [NSGraphicsContext restoreGraphicsState];
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:b];
  }];
  [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[folder stringByAppendingPathComponent:[name stringByAppendingString:@".png"]] atomically:YES];
}

/* ---- the sheets: not shown; the one that is up waits for its answer here */

static NSAlert* up = nil;
static void (^upDone)(NSModalResponse) = nil;
static NSWindow* upOn = nil;

static void sheetsHere() {
  method_setImplementation(class_getInstanceMethod(NSAlert.class, @selector(beginSheetModalForWindow:completionHandler:)),
                           imp_implementationWithBlock(^(NSAlert* a, NSWindow* w, void (^done)(NSModalResponse)) {
                             [a layout];
                             up = a, upDone = done, upOn = w;
                           }));
  method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(sheetParent)), imp_implementationWithBlock(^NSWindow*(NSWindow* w) { return up && w == up.window ? upOn : nil; }));
  method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(endSheet:returnCode:)), imp_implementationWithBlock(^(NSWindow*, NSWindow*, NSModalResponse r) {
                             void (^done)(NSModalResponse) = upDone;
                             up = nil, upDone = nil;
                             if (done) done(r);
                           }));
  method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(makeKeyAndOrderFront:)), imp_implementationWithBlock(^(id, id) {}));
}
static void press(NSInteger button) { // (0: the first)
  void (^done)(NSModalResponse) = upDone;
  up = nil, upDone = nil;
  if (done) done(NSAlertFirstButtonReturn + button);
}
static NSString* said() { return up ? [NSString stringWithFormat:@"%@\n%@", up.messageText, up.informativeText] : @""; }

/* ---- looking for things */

template <typename T>
static T* first(NSView* v, bool (^is)(T*)) {
  if (v.hidden) return nil;
  if ([v isKindOfClass:[T class]] && (!is || is((T*)v))) return (T*)v;
  for (NSView* s in v.subviews)
    if (T* f = first<T>(s, is)) return f;
  return nil;
}
static bool within(NSView* v, NSString* text) {
  if (v.hidden) return false;
  if ([v isKindOfClass:NSTextField.class] && [((NSTextField*)v).stringValue containsString:text]) return true;
  if ([v isKindOfClass:NSButton.class] && [((NSButton*)v).title containsString:text]) return true;
  for (NSView* s in v.subviews)
    if (within(s, text)) return true;
  return false;
}
