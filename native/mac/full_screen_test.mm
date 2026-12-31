// The other computer's picture over the whole screen and back, the way back to this Mac (left Control + left Option), and
// when this Mac's own arrow is hidden – in the app's window as it runs.
//
// The window is never shown and nothing goes over the screen: macOS' part (the animation, which window has the keyboard,
// the pointer, the cursor) is played here, and so is the reading of this Mac's keyboards and mice. What a display really
// shows is not proved by this. No server is asked, the keychain is not touched and no setting is saved.
#include <vector>

#include "capture_mac.h"

#include "stand_ins.h"

namespace ss {
/** The raw reading's stand-in: what macOS lets it read is set here, and what it notices is told here. */
struct PlayedCapture {
  using Options = MacInputCapture::Options;
  using MouseSource = MacInputCapture::MouseSource;
  static inline bool allowed = false; // (Input Monitoring)
  static inline PlayedCapture* now = nullptr;
  std::function<void()> release;
  bool mouse = false, device = false;
  PlayedCapture(std::function<void(const input::Event&)>, std::function<void()> r) : release(std::move(r)) { now = this; }
  ~PlayedCapture() { if (now == this) now = nullptr; }
  std::string start(const Options& o) { return o.mouse ? allowed ? "keyboard,mouse" : "mouse" : allowed ? "keyboard" : ""; }
  void stop() {}
  bool mouseLost() const { return mouse; }
  bool deviceLost() const { return device; }
  long long sent() const { return 0; }
  static std::string keyboardAccess() { return allowed ? "granted" : "denied"; }
  static void requestKeyboardAccess() {}
  static std::vector<MouseSource> mouseSources() { return {}; }
};
/** … and of the watch over the keyboards that may not be read: one is pulled out when the test says so. */
struct PlayedWatch {
  static inline PlayedWatch* now = nullptr;
  std::function<void()> gone;
  explicit PlayedWatch(std::function<void()> g) : gone(std::move(g)) { now = this; }
  ~PlayedWatch() { if (now == this) now = nullptr; }
  static void pullOut() {
    const std::function<void()> tell = now->gone; // (it ends the watch)
    tell();
  }
};
}  // namespace ss

static int associated = 1; // (0: the pointer stands still)
#define MacInputCapture PlayedCapture
#define MacKeyboardWatch PlayedWatch
#define CGAssociateMouseAndMouseCursorPosition(on) (associated = (on))
#define main screenShareMain
#include "main_mac.mm"
#undef main

@interface SSWin (FullScreenTest)
- (void)event:(const std::string&)text session:(int)session;
- (NSEvent*)input:(NSEvent*)e;
- (NSRect)pictureRect;
- (void)barTick;
- (void)toggleChat;
- (void)sendRemote:(const input::Event&)e;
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

/* ---- what macOS does */

static NSWindow* inFront = nil;
static NSPoint mouseAt;       // in the window
static bool covered = false;  // another app's window is under the pointer
static NSRect letterbox;      // the picture, when it does not fill the view
static int hidden = 0, flashes = 0, wrong = 0; // [NSCursor hide] less unhide; how often it showed again; unbalanced calls

static struct Screen {
  enum { Window, Entering, Full, Leaving } at = Window;
  int toggles = 0, ignored = 0;
  bool silent = false; // macOS has not said yet that it begins
} screen;

static SSWin* win = nil;
static std::vector<input::Event> sent; // to the other computer

static NSNotification* note() { return [NSNotification notificationWithName:@"" object:win.window]; }

static void toggled() {
  ++screen.toggles;
  if (screen.at == Screen::Entering || screen.at == Screen::Leaving) return void(++screen.ignored);
  screen.at = screen.at == Screen::Window ? Screen::Entering : Screen::Leaving;
  if (screen.silent) return;
  if (screen.at == Screen::Entering) [win windowWillEnterFullScreen:note()];
  else [win windowWillExitFullScreen:note()];
}

/** The animation ends. */
static void arrive() {
  if (screen.at == Screen::Entering) {
    screen.at = Screen::Full;
    [win windowDidEnterFullScreen:note()];
  } else if (screen.at == Screen::Leaving) {
    screen.at = Screen::Window;
    [win windowDidExitFullScreen:note()];
  }
}

static void front(NSWindow* w) {
  NSWindow* was = inFront;
  inFront = w;
  if (was && was != w) [was.delegate windowDidResignKey:note()];
  if (w && was != w) [w.delegate windowDidBecomeKey:note()];
}

/** (NSEvent makes no wheel events of a window.) */
@interface PlayedWheel : NSEvent
@property NSPoint at;
@end
@implementation PlayedWheel
- (NSEventType)type { return NSEventTypeScrollWheel; }
- (NSWindow*)window { return win.window; }
- (NSPoint)locationInWindow { return self.at; }
- (CGFloat)scrollingDeltaX { return 0; }
- (CGFloat)scrollingDeltaY { return 1; }
- (BOOL)hasPreciseScrollingDeltas { return NO; }
- (BOOL)isDirectionInvertedFromDevice { return NO; }
@end

/* ---- what the user does */

static NSView* part(NSString* name) { return (NSView*)[win valueForKey:name]; }
static bool driving() { return [[win valueForKey:@"capturing"] boolValue]; }
static void tell(const char* json) { [win event:json session:[[win valueForKey:@"session"] intValue]]; }

/** As the app does: its monitor first, then the view under the pointer. */
static NSEvent* give(NSEvent* e) {
  e = [win input:e];
  NSView* video = part(@"video");
  if (!e || (e.type != NSEventTypeLeftMouseDown && e.type != NSEventTypeMouseMoved)) return e;
  if (e.type == NSEventTypeMouseMoved) [video mouseMoved:e]; // (its tracking area covers what lies over it too)
  else if ([part(@"viewer") hitTest:[part(@"viewer").superview convertPoint:e.locationInWindow fromView:nil]] == video) [video mouseDown:e];
  return e;
}

static NSEvent* mouse(NSEventType type, NSPoint at, int clicks = 1) {
  mouseAt = at;
  return give([NSEvent mouseEventWithType:type location:at modifierFlags:0 timestamp:0 windowNumber:win.window.windowNumber context:nil eventNumber:0
                               clickCount:clicks pressure:type == NSEventTypeLeftMouseDown]);
}
static void move(NSPoint at) { mouse(NSEventTypeMouseMoved, at); }
static void drag(NSPoint at) { mouse(NSEventTypeLeftMouseDragged, at); }
static void wheel(NSPoint at) { // (one notch up)
  mouseAt = at;
  PlayedWheel* e = [PlayedWheel new];
  e.at = at;
  give(e);
}
static void click(NSPoint at, int clicks = 1) {
  mouse(NSEventTypeLeftMouseDown, at, clicks);
  mouse(NSEventTypeLeftMouseUp, at, clicks);
}

static NSEvent* key(NSString* c, unsigned short code, bool repeat = false) {
  auto e = [&](NSEventType t, bool r) {
    return [NSEvent keyEventWithType:t location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:win.window.windowNumber context:nil
                          characters:c charactersIgnoringModifiers:c isARepeat:r keyCode:code];
  };
  NSEvent* left = give(e(NSEventTypeKeyDown, repeat));
  give(e(NSEventTypeKeyUp, false));
  return left;
}

constexpr uint32_t kCtl = 0x0001, kOpt = 0x0020, kRightCtl = 0x2000, kRightOpt = 0x0040;
/** The modifiers that are down now, and the key that changed. */
static NSEvent* modifiers(uint32_t f, unsigned short code) {
  NSUInteger all = f;
  if (f & (kCtl | kRightCtl)) all |= NSEventModifierFlagControl;
  if (f & (kOpt | kRightOpt)) all |= NSEventModifierFlagOption;
  return give([NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:NSEventModifierFlags(all) timestamp:0
                           windowNumber:win.window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:code]);
}
static void wayBackDown(bool optionFirst) {
  if (optionFirst) modifiers(kOpt, 0x3A), modifiers(kOpt | kCtl, 0x3B);
  else modifiers(kCtl, 0x3B), modifiers(kCtl | kOpt, 0x3A);
}
static void wayBackUp() { modifiers(kOpt, 0x3B), modifiers(0, 0x3A); }

static NSPoint inVideo(double x, double y) { // (parts of its size, from its bottom left)
  NSView* v = part(@"video");
  return [v convertPoint:NSMakePoint(NSMinX(v.bounds) + v.bounds.size.width * x, NSMinY(v.bounds) + v.bounds.size.height * y) toView:nil];
}
static NSPoint onBar() { return [part(@"bar") convertPoint:NSMakePoint(4, NSMidY(part(@"bar").bounds)) toView:nil]; }

static NSButton* named(NSView* v, NSString* title) {
  if (v.hiddenOrHasHiddenAncestor) return nil;
  if ([v isKindOfClass:NSButton.class] && [((NSButton*)v).title isEqualToString:title]) return (NSButton*)v;
  for (NSView* s in v.subviews)
    if (NSButton* b = named(s, title)) return b;
  return nil;
}

static NSString* noteTitle() { return part(@"note").hidden ? @"" : ((NSTextField*)part(@"noteTitle")).stringValue; }

/** Every key and button that went down there came up again (an empty state lets go of all). */
static bool nothingHeld() {
  input::Held held;
  for (const auto& e : sent) held.note(e);
  return !held.any();
}
/** What went there since `from`: P a place, d a button down, u up, w the wheel, k a key, 0 everything let go. */
static std::string trail(size_t from = 0) {
  std::string t;
  for (size_t i = from; i < sent.size(); i++) {
    const auto& e = sent[i];
    t += e.type == input::kMoveAbs ? 'P' : e.type == input::kButton ? e.b ? 'd' : 'u' : e.type == input::kWheel ? 'w' : e.type == input::kKey ? 'k' : e.type == input::kState ? '0' : '?';
  }
  return t;
}
/** The last place told is that part of the picture (from its top left). */
static bool placeIs(double x, double y) {
  for (size_t i = sent.size(); i-- > 0;)
    if (sent[i].type == input::kMoveAbs) return std::abs(sent[i].a / 65535.0 - x) < 0.01 && std::abs(sent[i].b / 65535.0 - y) < 0.01;
  return false;
}
static bool went(int usage) {
  for (const auto& e : sent) if (e.type == input::kKey && e.a == usage && e.b) return true;
  return false;
}

static void room(const char* kind, bool granted) {
  [win testWatch:"abc123" server:"http://127.0.0.1:1"];
  [win setValue:@([[win valueForKey:@"session"] intValue] + 1000) forKey:@"session"]; // (its own engine is not heard)
  [win.window setFrame:NSMakeRect(0, 0, 1180, 720) display:NO];
  tell([NSString stringWithFormat:@"{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"%s\"}", kind].UTF8String);
  tell("{\"type\":\"view-state\",\"picture\":true}");
  if (granted) tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0}");
  runFor(0.5);
  [win.window layoutIfNeeded];
  sent.clear();
}

static void fullScreen() { // (from the window, with the bar's button)
  [(NSButton*)[win valueForKey:@"fullButton"] performClick:nil];
  arrive();
}

int main() {
  @autoreleasepool {
    netInit();
    NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
    auto instead = [](Class c, SEL s, id block) { method_setImplementation(class_getInstanceMethod(c, s), imp_implementationWithBlock(block)); };
    instead(NSWindow.class, @selector(makeKeyAndOrderFront:), ^(id, id) {});
    instead(NSWindow.class, @selector(isKeyWindow), ^BOOL(NSWindow* w) { return w == inFront; });
    instead(NSWindow.class, @selector(toggleFullScreen:), ^(id, id) { toggled(); });
    instead(NSWindow.class, @selector(mouseLocationOutsideOfEventStream), ^NSPoint(id) { return mouseAt; });
    instead(object_getClass(NSWindow.class), @selector(windowNumberAtPoint:belowWindowWithWindowNumber:), ^NSInteger(id, NSPoint, NSInteger) {
      return covered ? -7 : inFront.windowNumber;
    });
    instead(object_getClass(NSCursor.class), @selector(hide), ^(id) { if (++hidden > 1) ++wrong; });
    instead(object_getClass(NSCursor.class), @selector(unhide), ^(id) { ++flashes; if (--hidden < 0) ++wrong; });
    instead(SSWin.class, @selector(sendRemote:), ^(id, const input::Event& e) { sent.push_back(e); });
    const IMP whole = class_getMethodImplementation(SSWin.class, @selector(pictureRect));
    instead(SSWin.class, @selector(pictureRect), ^NSRect(id w) {
      return NSIsEmptyRect(letterbox) ? ((NSRect(*)(id, SEL))whole)(w, @selector(pictureRect)) : letterbox;
    });
    for (SEL save : {@selector(setObject:forKey:), @selector(setBool:forKey:), @selector(setInteger:forKey:), @selector(removeObjectForKey:)})
      instead(NSUserDefaults.class, save, ^(id, void*, void*) {});
    [NSUserDefaults.standardUserDefaults registerDefaults:@{@"chatOpen" : @NO}];

    win = [[SSWin alloc] initFrom:nil watch:NO];
    accountEvent(Json::parse("{\"type\":\"account\",\"user\":\"anna\",\"computer\":\"mac\",\"totp\":false,\"computers\":[]}"));
    front(win.window);

    /* ---- watching only */

    room("screen", false);
    const NSPoint middle = inVideo(0.5, 0.5);
    move(middle);
    check(!win.window.visible && mouse(NSEventTypeMouseMoved, middle).window == win.window, "the window is not shown; the events are its own");
    check(!hidden, "watching in a window: this Mac's arrow is there");
    click(middle, 2);
    check(screen.toggles == 1 && hidden == 1, "a double click: over the whole screen, and the arrow goes at once");
    arrive();
    check([noteTitle() isEqualToString:@"Vissza ablakba – bal ⌃ + bal ⌥"] && [((NSTextField*)part(@"noteSub")).stringValue containsString:@"bal Control és a bal Option"],
          "there: how to come back, with the keys' names too");
    check(part(@"bar").hidden, "… and the controls are out of the way");
    flashes = 0;
    for (int i = 0; i <= 200; i++) move(inVideo(0.02 + 0.96 * (i % 41) / 40, 0.2 + 0.75 * (i % 17) / 16));
    for (int i = 0; i < 8; i++) [win barTick];
    check(hidden == 1 && !flashes && part(@"bar").hidden, "the mouse moves all over the picture: no arrow for a moment, no controls");
    for (bool repeat : {false, true}) key(@"f", 0x03, repeat), key(@"\x1b", 0x35, repeat);
    click(middle, 2);
    mouse(NSEventTypeRightMouseDown, middle);
    mouse(NSEventTypeRightMouseUp, middle);
    check(screen.toggles == 1 && sent.empty(), "F, Esc, held down too, and a double click: no way out, and nothing goes there");
    letterbox = NSInsetRect(part(@"video").bounds, 120, 0); // (black beside the picture)
    for (NSPoint p : {middle, inVideo(0.02, 0.5)}) {
      click(p, 2);
      wheel(p);
      mouse(NSEventTypeLeftMouseDown, p);
      drag(middle);
      mouse(NSEventTypeLeftMouseUp, middle);
      mouse(NSEventTypeOtherMouseDown, p);
      mouse(NSEventTypeOtherMouseUp, p);
    }
    check(screen.toggles == 1 && sent.empty() && hidden == 1, "… nor do the wheel, a drag, the other buttons, on the black beside the picture either");
    letterbox = NSZeroRect;
    move(onBar());
    check(!part(@"bar").hidden && !hidden, "at the bottom the controls come up, and the arrow with them");
    move(middle);
    check(hidden == 1, "back on the picture: hidden again");
    covered = true;
    runFor(0.06);
    move(middle);
    check(!hidden, "another app's window over the picture: the arrow is there");
    covered = false;
    move(middle);
    const double top = win.window.frame.size.height;
    move(NSMakePoint(middle.x, top - 0.5));
    check(!hidden && screen.toggles == 1, "at the top edge, where macOS' menu comes down: the arrow, but no way out");
    move(NSMakePoint(middle.x, top - 30));
    const bool overTitle = !hidden;
    move(middle);
    check(overTitle && hidden == 1, "… on the title under it too; then hidden again");

    modifiers(kRightCtl, 0x3E), modifiers(kRightCtl | kRightOpt, 0x3D), modifiers(0, 0x3D);
    modifiers(kCtl, 0x3B), modifiers(kCtl | kRightOpt, 0x3D), modifiers(0, 0x3D); // (Windows' AltGr)
    modifiers(kRightCtl, 0x3E), modifiers(kRightCtl | kOpt, 0x3A), modifiers(0, 0x3A);
    check(screen.toggles == 1 && hidden == 1, "the right-hand Control and Option, and one of each side: no way back");
    const id engine = [win valueForKey:@"session"];
    modifiers(kCtl, 0x3B);
    const bool alone = screen.toggles == 1;
    modifiers(kCtl | kOpt, 0x3A);
    check(alone && screen.toggles == 2 && !hidden, "left Control + left Option: the arrow at once, and the way back, at the second key");
    modifiers(kCtl | kOpt, 0x3A);
    move(middle);
    wayBackUp();
    wayBackDown(true); // (again, while it is still on its way)
    wayBackUp();
    key(@"f", 0x03);
    click(middle, 2);
    check(screen.toggles == 2 && !hidden, "held, pressed again, F or a double click on the way: still that one way back");
    arrive();
    check([engine isEqual:[win valueForKey:@"session"]] && [[win valueForKey:@"picture"] boolValue] && sent.empty() && !driving(), "in the window: the same room and picture, still only watching");
    check(!part(@"bar").hidden && named(part(@"bar"), @"Kapcsolat bontása") && named(part(@"bar"), @"Teljes képernyő") && part(@"controlButton").hidden,
          "… and the controls are there: the whole screen, leaving – and no control, as there is no right to it");
    wayBackDown(false);
    wayBackUp();
    check(screen.toggles == 2, "in a window, watching: the keys do nothing");

    /* ---- a remote desktop, with and without Input Monitoring */

    for (bool allowed : {true, false}) {
      printf("---- a remote desktop, %s\n", allowed ? "the keyboard read raw" : "the window's own key events");
      PlayedCapture::allowed = allowed;
      room("remote", true);
      screen.toggles = 0;
      const NSPoint at = inVideo(0.4, 0.5);
      move(at);
      check(!hidden, "not driven yet: the arrow is there");
      click(at);
      check(driving() && hidden == 1, "a click on the picture: driven, and only its own pointer shows");
      check(nothingHeld(), "… and that click does not reach it");
      check(trail() == "P" && placeIs(0.4, 0.5), "… but its place does, without the mouse moving: its pointer is where ours was");
      sent.clear();
      mouse(NSEventTypeLeftMouseDown, at);
      mouse(NSEventTypeLeftMouseUp, at);
      const std::string still = trail();
      sent.clear();
      mouse(NSEventTypeRightMouseDown, inVideo(0.7, 0.25)); // (a touch pad's tap: no motion before it)
      mouse(NSEventTypeRightMouseUp, inVideo(0.7, 0.25));
      check(still == "Pdu" && trail() == "Pdu" && placeIs(0.7, 0.75), "a press: its place goes first, whatever moved the pointer there meanwhile");
      sent.clear();
      wheel(inVideo(0.7, 0.25));
      wheel(inVideo(0.2, 0.6));
      wheel(inVideo(0.2, 0.6));
      check(trail() == "wPww" && placeIs(0.2, 0.4), "the wheel turns what is under the pointer");
      sent.clear();
      mouse(NSEventTypeLeftMouseDown, at);
      drag(inVideo(0.5, 0.5));
      mouse(NSEventTypeLeftMouseUp, inVideo(0.6, 0.5));
      check(trail() == "PdPPu" && placeIs(0.6, 0.5), "a drag ends where the button came up");
      letterbox = NSInsetRect(part(@"video").bounds, 120, 0); // (black beside the picture)
      move(inVideo(0.02, 0.5));
      const bool there = !hidden;
      sent.clear();
      click(inVideo(0.02, 0.5));
      check(there && sent.empty(), "on the black beside it, in a window: this Mac's arrow, and a click there is not for it");
      move(at);
      mouse(NSEventTypeLeftMouseDown, at);
      mouse(NSEventTypeLeftMouseDragged, inVideo(0.01, 0.5));
      check(sent.back().type == input::kMoveAbs && sent.back().a == 0, "a drag that leaves the picture goes on along its edge");
      mouse(NSEventTypeLeftMouseUp, inVideo(0.01, 0.5));
      check(nothingHeld(), "… and its button comes up there");

      // over the whole screen; macOS takes the keyboard from the window for a moment meanwhile
      move(at);
      [(NSButton*)[win valueForKey:@"fullButton"] performClick:nil];
      front(nil);
      front(win.window);
      sent.clear();
      arrive();
      const double whole = part(@"video").bounds.size.width;
      check(driving() && hidden == 1 && trail() == "P" && placeIs((0.4 * whole - 120) / (whole - 240), 0.5), "over the whole screen: its pointer is under the hidden arrow at once");
      move(at);
      check(screen.toggles == 1 && driving() && hidden == 1, "the bar's button: over the whole screen, still driven");
      check([noteTitle() hasPrefix:@"Vissza ablakba"], "… and how to come back is what the note says");
      sent.clear();
      if (!allowed) {
        key(@"\x1b", 0x35);
        key(@"f", 0x03);
        check(went(0x29) && went(0x09), "Esc and F are the other computer's");
      } else {
        check(!key(@"\x1b", 0x35) && !key(@"f", 0x03) && sent.empty(), "Esc and F are read raw: the window's copies go nowhere");
      }
      sent.clear();
      click(at, 2);
      int presses = 0;
      for (const auto& e : sent) presses += e.type == input::kButton && e.b;
      check(presses == 1 && screen.toggles == 1 && nothingHeld(), "so is a double click");
      sent.clear();
      flashes = 0;
      move(inVideo(0.02, 0.5));
      move(inVideo(0.02, 0.9));
      check(hidden == 1 && !flashes && sent.size() == 2 && sent.back().a == 0, "over the black beside the picture: no arrow, the pointer slides along the edge");
      move(onBar());
      check(part(@"bar").hidden && hidden == 1, "at the bottom its own taskbar is reached, not our controls");
      letterbox = NSZeroRect;

      // the display beside this one
      sent.clear();
      move(NSMakePoint(win.window.frame.size.width + 400, 300));
      const bool besideThere = !hidden && sent.empty() && driving();
      move(at);
      check(besideThere && hidden == 1 && trail() == "P" && screen.toggles == 1, "on the other display: the arrow is there, nothing goes over; back on the picture hidden again");

      // the way back, a button held on the picture
      move(at);
      sent.clear();
      mouse(NSEventTypeLeftMouseDown, at);
      if (allowed) {
        dispatch_sync(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ PlayedCapture::now->release(); }); // (seen on the reading's own thread)
        runFor(0.05);
      }
      wayBackDown(true);
      check(!driving() && !hidden && screen.toggles == 2 && nothingHeld(), "the way back: this Mac's keyboard, mouse and arrow first, nothing stays held there");
      if (!allowed) check(sent.size() >= 3 && sent[sent.size() - 2].type == input::kKey && sent[sent.size() - 2].a == 0xE0 && sent.back().type == input::kState,
                          "… Option went there alone: Control follows it, so that it opens no menu there");
      const size_t before = sent.size();
      mouse(NSEventTypeLeftMouseDragged, at);
      mouse(NSEventTypeLeftMouseUp, at);
      click(at);
      check(!driving() && sent.size() == before, "the held button, or a click on the way: control is not taken again");
      wayBackUp();
      arrive();
      check(screen.at == Screen::Window && screen.toggles == 2, "in the window, after one toggle");
      check([((NSButton*)[win valueForKey:@"controlButton"]).title isEqualToString:@"Irányítás folytatása"], "it can be driven on");
      check(named(part(@"bar"), @"Irányítás folytatása") && named(part(@"bar"), @"Teljes képernyő") && named(part(@"bar"), @"Kapcsolat bontása"), "… and the three are there to choose from: drive on, the whole screen, leave");
      [(NSButton*)[win valueForKey:@"controlButton"] performClick:nil];
      check(driving(), "… with that button");

      // another app, the picture lost, the device gone, the other side takes it back
      fullScreen();
      move(at);
      check(driving() && hidden == 1, "(over the whole screen again)");
      front(nil);
      check(!driving() && !hidden && nothingHeld(), "another app comes to the front: everything is this Mac's at once");
      front(win.window);
      move(at);
      check(!driving() && hidden == 1 && screen.at == Screen::Full, "back here: only watching, until it is taken again");
      click(at);
      check(driving(), "… with a click");
      tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Újracsatlakozás…\"}");
      check(!driving() && !hidden, "the connection is lost: the arrow is there at once, without the mouse moving");
      wayBackDown(false);
      check(screen.toggles == 4 && !hidden, "… and the way back works without a picture");
      wayBackUp();
      arrive();
      tell("{\"type\":\"view-state\",\"picture\":true}");
      if (allowed) {
        click(at);
        PlayedCapture::now->device = true;
        PlayedCapture::now->release();
        runFor(0.05);
        check(!driving() && !hidden && screen.toggles == 4 && !PlayedWatch::now, "a keyboard unplugged: this Mac's again, and the window stays as it is");
      } else {
        click(at);
        key(@"a", 0x00);
        const bool watched = driving() && PlayedWatch::now;
        PlayedWatch::pullOut();
        check(watched && !driving() && !hidden && nothingHeld() && screen.toggles == 4 && !PlayedWatch::now, "a keyboard unplugged that may not be read: the same");
      }
      click(at);
      tell("{\"type\":\"control\",\"state\":\"off\",\"why\":\"locked\"}");
      check(!driving() && !hidden && nothingHeld(), "the other computer takes it back: the same");
      click(at);
      check(!driving(), "… and a click does not take it again without its permission");
    }

    /* ---- a remote game, with and without Input Monitoring */

    NSPoint at;
    for (bool allowed : {true, false}) {
      printf("---- a remote game, %s\n", allowed ? "the keyboard read raw" : "the window's own key events");
      PlayedCapture::allowed = allowed;
      room("gaming", true);
      screen = {};
      at = inVideo(0.5, 0.5);
      click(at);
      check(driving() && hidden == 1 && !associated, "driven: the pointer stands still, the arrow is hidden");
      check(sent.empty(), "… and no place is told: a game takes the motion");
      fullScreen();
      flashes = 0;
      sent.clear();
      key(@"\x1b", 0x35);
      check(went(0x29) == !allowed, "Esc is the game's (read raw, or from the window)");
      click(at);
      for (int i = 0; i < 100; i++) move(at);
      for (int i = 0; i < 8; i++) [win barTick];
      check(driving() && hidden == 1 && !flashes && part(@"bar").hidden && screen.toggles == 1, "Esc, clicks and motion in the game: no arrow, no controls, no way out");
      if (allowed) PlayedCapture::now->release();
      wayBackDown(!allowed);
      check(!driving() && associated && !hidden && screen.toggles == 2 && nothingHeld(), "the way back: the pointer moves again and shows");
      runFor(0.05); // (the raw reading's word comes after the window's event)
      wayBackUp();
      check(screen.toggles == 2 && screen.ignored == 0, "seen twice, raw and by the window: still one way back");
      arrive();

      // the keyboard goes: the two keys that give the pointer back are on it
      click(at);
      fullScreen();
      if (!driving()) click(at);
      const bool before = driving() && hidden == 1 && !associated;
      if (allowed) {
        PlayedCapture::now->device = true;
        PlayedCapture::now->release();
        runFor(0.05);
      } else {
        PlayedWatch::pullOut();
      }
      check(before && !driving() && associated && nothingHeld() && screen.at == Screen::Full && !part(@"bar").hidden, "the keyboard is pulled out: the pointer is this Mac's again, and the controls show");
      move(onBar());
      NSButton* back = (NSButton*)[win valueForKey:@"fullButton"]; // (its name beside it only where there is room)
      const bool offered = [back.toolTip hasPrefix:@"Vissza ablakba"] && !back.hiddenOrHasHiddenAncestor && !hidden;
      [back performClick:nil];
      arrive();
      check(offered && screen.at == Screen::Window && !driving(), "… and the mouse alone is enough to come back into the window");
    }
    PlayedCapture::allowed = true;

    /* ---- what can go wrong with the window */

    printf("---- the window\n");
    room("remote", true);
    screen = {};
    at = inVideo(0.5, 0.5);
    move(at);
    key(@"f", 0x03);
    wayBackDown(false); // (before it is there)
    wayBackUp();
    const int asked = screen.toggles;
    check(!hidden, "the way back on the way there: the arrow at once");
    arrive();
    check(asked == 1 && screen.toggles == 2 && screen.at == Screen::Leaving, "… and the window turns back once it is there");
    arrive();

    click(at);
    [(NSButton*)[win valueForKey:@"fullButton"] performClick:nil];
    screen.at = Screen::Window;
    [win windowDidFailToEnterFullScreen:win.window];
    check(screen.toggles == 3 && !part(@"bar").hidden, "it could not go over the whole screen: a window with its controls");
    fullScreen();
    check(screen.toggles == 4 && screen.at == Screen::Full, "… and it can be tried again");
    if (!driving()) click(at);
    wayBackDown(false);
    wayBackUp();
    screen.at = Screen::Full;
    [win windowDidFailToExitFullScreen:win.window];
    move(at);
    check(!driving() && !hidden && screen.toggles == 5, "it could not come back: the mouse and the arrow are this Mac's all the same");
    wayBackDown(true);
    wayBackUp();
    check(screen.toggles == 6, "… and the next press tries again");
    arrive();

    fullScreen();
    const int own = screen.toggles;
    screen.at = Screen::Leaving; // (the green button, or macOS' menu)
    [win windowWillExitFullScreen:note()];
    wayBackDown(false);
    wayBackUp();
    arrive();
    check(screen.toggles == own && screen.at == Screen::Window && !hidden, "macOS' own way out is left to it");

    fullScreen();
    screen.silent = true; // (it is asked for, but macOS has not begun yet)
    wayBackDown(false);
    wayBackUp();
    wayBackDown(true);
    wayBackUp();
    screen.silent = false;
    [win windowWillExitFullScreen:note()];
    arrive();
    check(screen.toggles == own + 2 && !screen.ignored, "two presses before macOS begins: one way back");

    // the chat
    fullScreen();
    [win toggleChat];
    runFor(0.4);
    const bool typing = [win.window.firstResponder isKindOfClass:NSText.class];
    sent.clear();
    const bool kept = key(@"f", 0x03) != nil && sent.empty();
    key(@"\x1b", 0x35);
    check(typing && kept && screen.at == Screen::Full && ![win.window.firstResponder isKindOfClass:NSText.class], "the chat: what is typed stays here; Esc goes back to the picture, not out");
    move([part(@"chatPanel") convertPoint:NSMakePoint(NSMidX(part(@"chatPanel").bounds), NSMidY(part(@"chatPanel").bounds)) toView:nil]);
    const bool overChat = !hidden;
    move(inVideo(0.5, 0.5));
    check(overChat && hidden == 1, "over the chat the arrow is there, over the picture it is not");
    [win toggleChat];
    runFor(0.4);
    wayBackDown(false);
    wayBackUp();
    arrive();

    // again and again: one press, one way back
    int mistakes = 0;
    for (int i = 0; i < 25; i++) {
      const int from = screen.toggles;
      move(inVideo(0.5, 0.5));
      if (i % 2 && !driving()) click(inVideo(0.5, 0.5));
      if (i % 3 == 0) click(inVideo(0.5, 0.5), 2);
      if (screen.at == Screen::Window) [(NSButton*)[win valueForKey:@"fullButton"] performClick:nil];
      arrive();
      if (screen.at != Screen::Full || !hidden) ++mistakes;
      key(@"\x1b", 0x35);
      wayBackDown(i % 2);
      if (hidden || driving() || screen.toggles != from + 2) ++mistakes;
      modifiers(kCtl | kOpt, 0x3A);
      wayBackUp();
      arrive();
      if (screen.at != Screen::Window || !nothingHeld() || ![[win valueForKey:@"picture"] boolValue]) ++mistakes;
    }
    check(!mistakes && !screen.ignored, "25 times there and back: one press, one way back, nothing held, the room kept");

    // two windows: the arrow follows the one in front
    fullScreen();
    move(inVideo(0.5, 0.5));
    SSWin* other = [[SSWin alloc] initFrom:nil watch:YES];
    const int before = hidden;
    front(other.window);
    check(before == 1 && !hidden, "another window of ours in front: the arrow is there");
    front(win.window);
    check(hidden == 1, "… and back: hidden again");

    // out of the room
    NSButton* leave = nil;
    move(onBar());
    leave = named(part(@"bar"), @"Kapcsolat bontása");
    const int last = screen.toggles;
    move(inVideo(0.5, 0.5));
    [leave performClick:nil];
    check(leave && screen.toggles == last + 1 && !hidden, "the room is left: the window comes back by itself, with the arrow");
    arrive();
    runFor(0.3);
    check(part(@"home").superview != nil && part(@"viewer").superview == nil && !part(@"bar").hidden, "… and shows the start");

    room("screen", false);
    fullScreen();
    move(inVideo(0.5, 0.5));
    const int over = hidden;
    [win windowWillClose:note()];
    check(over == 1 && !hidden && !wrong, "the window closes: the arrow is there; each hiding was undone exactly once");
    [other endSession];
  }
  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
