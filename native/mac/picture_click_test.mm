// A click on the picture starts (and is part of) the remote control wherever it lands on it: what has faded
// out over the picture must not take it. The controls and a chat notification that shows keep their clicks. And what it
// means there is the pixel that is seen under it: on any size of picture, with black beside it, on any kind of display.
//
// This target compiles the app's window here to drive it as it runs. The window is never shown, nothing is
// captured, no server is asked, the keychain is not touched and no setting is saved.
#include "stand_ins.h"
#define main screenShareMain
#include "main_mac.mm"
#undef main

@interface SSWin (PictureClickTest)
- (void)show:(NSView*)v;
- (void)hidePop;
- (void)event:(const std::string&)text session:(int)session;
- (bool)onPicture:(NSEvent*)e;
- (NSEvent*)input:(NSEvent*)e;
- (NSRect)pictureRect;
@end

static int failures = 0;

static void check(bool ok, const char* what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failures;
}

static void runFor(double s) {
  NSDate* until = [NSDate dateWithTimeIntervalSinceNow:s];
  while ([until timeIntervalSinceNow] > 0)
    [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
}

int main() {
  @autoreleasepool {
    netInit(); // (as main does: a closed pipe is an error, not a signal. The keychain tool's stand-in ends unread)
    NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
    const IMP nothing = imp_implementationWithBlock(^(id, void*, void*) {});
    method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(makeKeyAndOrderFront:)), nothing);
    for (SEL save : {@selector(setObject:forKey:), @selector(setBool:forKey:), @selector(setInteger:forKey:)})
      method_setImplementation(class_getInstanceMethod(NSUserDefaults.class, save), nothing);
    [NSUserDefaults.standardUserDefaults registerDefaults:@{@"chatOpen" : @NO}]; // (closed: messages show over the picture)

    SSWin* win = [[SSWin alloc] initFrom:nil watch:NO];
    auto view = [win](NSString* name) { return (NSView*)[win valueForKey:name]; };
    auto tell = [win](const char* json) { [win event:json session:[[win valueForKey:@"session"] intValue]]; };
    auto lands = [win](NSView* on, NSPoint at) {
      NSEvent* e = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:[on convertPoint:at toView:nil] modifierFlags:0 timestamp:0
                                  windowNumber:win.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
      return bool([win onPicture:e]);
    };
    auto middle = [](NSView* v) { return NSMakePoint(NSMidX(v.bounds), NSMidY(v.bounds)); };

    [win show:view(@"viewer")];
    [win.window layoutIfNeeded];
    NSView *video = view(@"video"), *overlay = view(@"overlay"), *pop = view(@"pop"), *bar = view(@"bar");
    check(!win.window.visible, "the window is not shown");
    check(!lands(video, middle(video)), "no picture yet: nothing to click");

    // the longest status text, then the picture: the status fades out and stays where it was
    tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Csatlakozva. Kép betöltése… (a gép tulajdonosának engedélyeznie kell ezt az eszközt)\"}");
    [win.window layoutIfNeeded];
    const NSRect status = [overlay convertRect:overlay.bounds toView:video];
    check(status.size.width > 150 && status.size.height > 40, "the status has its place over the picture");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    runFor(0.8);
    bool all = true;
    for (int y = 0; y <= 8; y++)
      for (int x = 0; x <= 8; x++)
        all = all && lands(video, NSMakePoint(NSMinX(status) + status.size.width * x / 8, NSMinY(status) + status.size.height * y / 8));
    check(all, "the picture's middle takes the click, all over the faded status");
    check(lands(video, NSMakePoint(NSMidX(video.bounds), NSMaxY(video.bounds) - 60)) && lands(video, NSMakePoint(40, NSMidY(video.bounds))),
          "… and so does the rest of it");
    check(!lands(bar, middle(bar)), "the controls keep their clicks");
    NSView* close = [win.window standardWindowButton:NSWindowCloseButton];
    check(close && !lands(close, middle(close)), "… and so do the window's own buttons, over the picture as well");
    [win setValue:@YES forKey:@"barHidden"];
    check(lands(close, middle(close)), "… but not once they have faded away");
    [win setValue:@NO forKey:@"barHidden"];

    // a chat notification: its own while it shows, the picture's again once it is gone
    const char* said = "{\"type\":\"chat\",\"from\":\"a1\",\"name\":\"Anna\",\"text\":\"Szia, hallod a hangot is?\",\"mine\":false}";
    tell(said);
    [win.window layoutIfNeeded];
    runFor(0.4);
    const NSRect at = [pop convertRect:pop.bounds toView:video];
    const NSPoint there = NSMakePoint(NSMidX(at), NSMidY(at));
    const NSView* text = view(@"popText");
    check(text.frame.size.width >= text.intrinsicContentSize.width && text.intrinsicContentSize.width > 60 && at.size.height >= text.frame.size.height + 18,
          "a chat notification shows its whole text");
    check(!lands(video, there), "… and keeps its clicks");
    [win hidePop];
    runFor(0.9);
    check(lands(video, there), "faded out, it is out of the way");
    tell(said);
    runFor(0.3);
    [win hidePop];
    runFor(0.1);
    tell(said); // (while the last one is still fading)
    runFor(0.9);
    check(!pop.hidden && pop.alphaValue > 0.99 && !lands(video, there), "a new one during the fade stays");
    [win hidePop];
    runFor(0.9);

    // the picture goes and comes back
    tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Újracsatlakozás…\"}");
    runFor(0.5);
    check(!lands(video, middle(video)) && !overlay.hidden && overlay.alphaValue > 0.99, "the picture is gone: the status shows again");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    runFor(0.5);
    check(lands(video, middle(video)), "it is back: so is the click");

    // ---- which pixel of the other computer it means
    static NSSize its;
    static double dots = 1;
    static std::vector<input::Event> sent;
    auto instead = [](Class c, SEL s, id block) { method_setImplementation(class_getInstanceMethod(c, s), imp_implementationWithBlock(block)); };
    instead(SSWin.class, @selector(pictureSize), ^NSSize(id) { return its; });
    instead(SSWin.class, @selector(sendRemote:), ^(id, const input::Event& e) { sent.push_back(e); });
    instead(NSWindow.class, @selector(backingScaleFactor), ^CGFloat(id) { return dots; });
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"remote\"}");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    [win setValue:@YES forKey:@"capturing"];
    [win setValue:@YES forKey:@"barHidden"]; // (faded away)
    bar.hidden = YES;
    runFor(0.8);
    auto press = [&](NSPoint inVideo) {
      for (NSEventType t : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp})
        [win input:[NSEvent mouseEventWithType:t location:[video convertPoint:inVideo toView:nil] modifierFlags:0 timestamp:0 windowNumber:win.window.windowNumber
                                       context:nil eventNumber:0 clickCount:1 pressure:1]];
    };
    int off = 0, tried = 0, edges = 0, beside = 0, blackTried = 0;
    unsigned seed = 7;
    for (NSSize size : {NSMakeSize(1920, 1080), NSMakeSize(3840, 2160), NSMakeSize(2560, 1440), NSMakeSize(1366, 768), NSMakeSize(1080, 1920), NSMakeSize(3440, 1440), NSMakeSize(800, 600)}) {
      for (double scale : {1.0, 2.0}) {
        its = size;
        dots = scale;
        const NSRect r = [win pictureRect];
        const double w = r.size.width * scale, h = r.size.height * scale; // (in this display's pixels)
        auto one = [&](double x, double y) { // (from the picture's top left, in those)
          sent.clear();
          press(NSMakePoint(NSMinX(r) + x / scale, NSMaxY(r) - y / scale));
          ++tried;
          if (sent.size() != 3 || sent[0].type != input::kMoveAbs || sent[1].type != input::kButton || !sent[1].b || sent[2].type != input::kButton || sent[2].b) return void(++off);
          const int px = pointer::fromWire(sent[0].a, int(size.width)), py = pointer::fromWire(sent[0].b, int(size.height));
          const double kx = size.width / w, ky = size.height / h; // (its pixels to one of ours)
          if (px > (x + 0.01) * kx || px + 1 < (x - 0.01) * kx || py > (y + 0.01) * ky || py + 1 < (y - 0.01) * ky) ++off;
          if ((x == 0 && px) || (x > w - 0.02 && px != int(size.width) - 1) || (y == 0 && py) || (y > h - 0.02 && py != int(size.height) - 1)) ++edges;
        };
        const double end = scale / 256; // (as far as macOS lets the pointer go)
        for (double x : {0.0, w / 2, w - end}) for (double y : {end, h / 2, h - end}) one(x, y);
        for (int i = 0; i < 60; i++) one(w * (rand_r(&seed) / (RAND_MAX + 1.0)), h * (rand_r(&seed) / (RAND_MAX + 1.0)));
        // on the black beside it: not for the other computer
        const NSRect all = video.bounds;
        for (NSPoint p : {NSMakePoint(NSMinX(r) - 3, NSMidY(r)), NSMakePoint(NSMaxX(r) + 3, NSMidY(r)), NSMakePoint(NSMidX(r), NSMinY(r) - 3), NSMakePoint(NSMidX(r), NSMaxY(r) + 3)}) {
          if (!NSPointInRect(p, all)) continue;
          sent.clear();
          press(p);
          ++blackTried;
          beside += !sent.empty();
        }
      }
    }
    char what[128];
    snprintf(what, sizeof what, "%d clicks on 7 sizes of picture, on both kinds of display: each means the pixel that is seen there", tried);
    check(tried > 900 && !off, what);
    check(!edges, "… and the edges and corners are reached");
    check(blackTried >= 14 && !beside, "a click on the black beside the picture is not for it");
    [win setValue:@NO forKey:@"capturing"];

    [win endSession];
  }
  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
