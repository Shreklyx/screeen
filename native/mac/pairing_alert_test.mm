// The always-available Mac asks its owner about a device that wants to be paired. Once the request is over (its time,
// the device, the sharing), the question must not wait for a yes any more: it turns into a note.
//
// This target compiles the app's agent here to drive it as it runs. Its questions stay transparent, no server is
// asked, the keychain is not touched and no setting is saved.
#import <AppKit/AppKit.h>
#import <Security/Security.h>
#import <objc/runtime.h>

#define SecItemCopyMatching(query, result) errSecItemNotFound
#define SecItemAdd(attributes, result) errSecNotAvailable
#define SecItemUpdate(query, attributes) errSecItemNotFound
#define SecItemDelete(query) errSecItemNotFound
#define SS_SECURITY_TOOL @"/usr/bin/false"
#define main screenShareMain
#include "main_mac.mm"
#undef main

@interface SSAgent (PairingAlertTest)
- (void)event:(const std::string&)text session:(int)session;
- (void)stop;
@end

static int failures = 0;

static void check(bool ok, const char* what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failures;
}

// once `ready` holds, does `what`: on the main thread, also while a question is up there
static void when(bool (^ready)(void), void (^what)(void)) {
  [NSRunLoop.mainRunLoop addTimer:[NSTimer timerWithTimeInterval:0.05 repeats:YES block:^(NSTimer* t) {
    if (!ready()) return;
    [t invalidate];
    what();
  }] forMode:NSRunLoopCommonModes];
}

static bool wait(bool (^done)(void)) {
  NSDate* until = [NSDate dateWithTimeIntervalSinceNow:10];
  while (!done() && [until timeIntervalSinceNow] > 0)
    [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  return done();
}

// what the question on the screen says and offers: "text|text|[button]|[button]"
static NSString* shown(NSView* v) {
  if (v.hidden) return @"";
  if ([v isKindOfClass:NSButton.class]) return [NSString stringWithFormat:@"[%@]|", ((NSButton*)v).title];
  if ([v isKindOfClass:NSTextField.class]) return [((NSTextField*)v).stringValue stringByAppendingString:@"|"];
  NSString* all = @"";
  for (NSView* s in v.subviews) all = [all stringByAppendingString:shown(s)];
  return all;
}
static NSString* question() { return shown(NSApp.modalWindow.contentView); }
static bool asks(NSString* text) { return NSApp.modalWindow.visible && [question() containsString:text]; }

static NSButton* named(NSView* v, NSString* title) {
  if ([v isKindOfClass:NSButton.class] && [((NSButton*)v).title isEqualToString:title]) return (NSButton*)v;
  for (NSView* s in v.subviews)
    if (NSButton* b = named(s, title)) return b;
  return nil;
}

static void press(NSString* title) {
  [named(NSApp.modalWindow.contentView, title) performClick:nil];
  // (pressed from a timer: the question ends with the next event)
  [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0
                                  windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}

int main() {
  @autoreleasepool {
    netInit(); // (as main does: a closed pipe is an error, not a signal. The keychain tool's stand-in ends unread)
    NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
    const IMP nothing = imp_implementationWithBlock(^(id, void*, void*) {});
    method_setImplementation(class_getInstanceMethod(NSApplication.class, @selector(activateIgnoringOtherApps:)), nothing);
    for (SEL save : {@selector(setObject:forKey:), @selector(setBool:forKey:), @selector(setInteger:forKey:)})
      method_setImplementation(class_getInstanceMethod(NSUserDefaults.class, save), nothing);
    const Method alpha = class_getInstanceMethod(NSWindow.class, @selector(setAlphaValue:));
    const auto setAlpha = reinterpret_cast<void (*)(id, SEL, CGFloat)>(method_getImplementation(alpha));
    method_setImplementation(alpha, imp_implementationWithBlock(^(NSWindow* w, CGFloat) { setAlpha(w, @selector(setAlphaValue:), 0); }));
    const Method run = class_getInstanceMethod(NSAlert.class, @selector(runModal));
    const auto runModal = reinterpret_cast<NSModalResponse (*)(id, SEL)>(method_getImplementation(run));
    method_setImplementation(run, imp_implementationWithBlock(^NSModalResponse(NSAlert* a) {
      a.window.animationBehavior = NSWindowAnimationBehaviorNone;
      a.window.alphaValue = 0;
      a.window.ignoresMouseEvents = YES;
      return runModal(a, @selector(runModal));
    }));

    NSString* path = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    SSAgent* agent = [[SSAgent alloc] initSmoke:@[ @"", @"", @"http://127.0.0.1:1", @"", @"", path ]]; // (for its log)
    [agent setValue:@NO forKey:@"smoke"]; // (… but it asks, as it does for its owner)
    auto log = [path] { return [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil]; };
    // an event comes as the engine's do: through the main queue
    auto tell = [agent](const char* json) {
      const std::string text = json;
      const int session = [[agent valueForKey:@"session"] intValue];
      dispatch_async(dispatch_get_main_queue(), ^{ [agent event:text session:session]; });
    };
    auto ask = [tell](const char* id, const char* code) {
      tell((std::string("{\"type\":\"pair-request\",\"id\":\"") + id + "\",\"name\":\"Anna gépe\",\"code\":\"" + code + "\"}").c_str());
    };
    auto over = [tell](const char* id, const char* why) {
      tell((std::string("{\"type\":\"pair-closed\",\"id\":\"") + id + "\",\"why\":\"" + why + "\"}").c_str());
    };
    // all is answered, and the log ends so
    auto ended = [log](NSString* so) { return wait(^{ return !NSApp.modalWindow && [log() hasSuffix:so]; }); };
    __block NSString *first, *then;
    __block bool enter = true;
    // (a question that stays up holds the main thread: then this is the end)
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
      printf("FAIL  a question stays on the screen\n");
      fflush(stdout);
      _exit(1);
    });

    // answered in time
    ask("a", "111111");
    when(^{ return asks(@"111111"); }, ^{
      first = question();
      enter = [named(NSApp.modalWindow.contentView, @"Engedem").keyEquivalent isEqualToString:@"\r"];
      press(@"Engedem");
    });
    check(ended(@"PAIR-ANSWER yes\n") && [first containsString:@"[Engedem]"], "the owner is asked, and a yes is an answer");
    check(!enter, "Enter does not say yes");
    ask("b", "222222");
    when(^{ return asks(@"222222"); }, ^{ press(@"Nem engedem"); });
    check(ended(@"PAIR-ANSWER no\n"), "so is a no");

    // its time is over while the question is up
    ask("c", "333333");
    when(^{ return asks(@"333333"); }, ^{ over("c", "expired"); });
    when(^{ return asks(@"Letelt a két perc"); }, ^{
      then = question();
      press(@"Engedem"); // (too late: even if the click still gets there)
    });
    check(ended(@"PAIR-CLOSED expired\n"), "its time is over: nothing pressed is an answer any more");
    check(then && ![then containsString:@"333333"] && ![then containsString:@"[Engedem]"] && [then containsString:@"[Rendben]"],
          "… and the question is a note");

    // the device left and asks again: the new question can be answered, the old one cannot
    ask("d", "444444");
    when(^{ return asks(@"444444"); }, ^{
      over("d", "gone");
      ask("e", "555555");
    });
    when(^{ return asks(@"555555"); }, ^{
      first = question();
      press(@"Engedem");
    });
    then = nil;
    when(^{ return asks(@"nem érvényes"); }, ^{
      then = question();
      press(@"Rendben");
    });
    check(ended(@"PAIR-CLOSED gone\nPAIR-REQUEST Anna gépe\nPAIR-ANSWER yes\n") && [first containsString:@"[Engedem]"],
          "a device that left and came back is asked about again, and answered once");
    check(then && ![then containsString:@"[Engedem]"], "its first question is only a note");

    // the sharing stops under the question
    then = nil;
    ask("f", "666666");
    when(^{ return asks(@"666666"); }, ^{ [agent stop]; });
    when(^{ return asks(@"nem érvényes"); }, ^{
      then = question();
      press(@"Rendben");
    });
    check(wait(^{ return then && !NSApp.modalWindow; }) && [log() hasSuffix:@"PAIR-REQUEST Anna gépe\n"], "the sharing ended: the same");

    [NSFileManager.defaultManager removeItemAtPath:path error:nil];
  }
  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
