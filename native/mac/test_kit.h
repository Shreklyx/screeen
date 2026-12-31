// What the tests that compile the app's own code (main_mac.mm) share: what is checked, waiting for it, what is pressed – and,
// on a real server, the account's other devices.
#pragma once

static int failures = 0;

static NSView* seen = nil; // (a failed check tells what can be read there)

static void readAll(NSView* v, NSMutableArray<NSString*>* into) {
  if (v.hiddenOrHasHiddenAncestor) return;
  NSString* t = [v isKindOfClass:NSButton.class] ? ((NSButton*)v).title : [v isKindOfClass:NSTextField.class] ? ((NSTextField*)v).stringValue : @"";
  if (t.length) [into addObject:t];
  for (NSView* s in v.subviews) readAll(s, into);
}

static void check(bool ok, const char* what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  fflush(stdout);
  if (ok) return;
  ++failures;
  if (!seen) return;
  NSMutableArray* texts = [NSMutableArray array];
  readAll(seen, texts);
  printf("      (there: %s)\n", [texts componentsJoinedByString:@" | "].UTF8String);
}

static void runFor(double s) {
  NSDate* until = [NSDate dateWithTimeIntervalSinceNow:s];
  while ([until timeIntervalSinceNow] > 0)
    [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
}

static bool wait(double seconds, bool (^done)(void)) {
  const double until = nowMs() + seconds * 1000;
  while (nowMs() < until && !done()) runFor(0.05);
  return done();
}

static NSButton* named(NSView* v, NSString* title) {
  if (v.hiddenOrHasHiddenAncestor) return nil;
  if ([v isKindOfClass:NSButton.class] && [((NSButton*)v).title isEqualToString:title]) return (NSButton*)v;
  for (NSView* s in v.subviews)
    if (NSButton* b = named(s, title)) return b;
  return nil;
}

[[maybe_unused]] static bool pick(NSMenu* menu, NSString* title) { // (chosen in a menu that is not on the screen)
  for (NSMenuItem* it in menu.itemArray) {
    if (it.submenu && pick(it.submenu, title)) return true;
    if (![it.title isEqualToString:title] || !it.action || it.hidden || !it.enabled) continue;
    [NSApp sendAction:it.action to:it.target from:it];
    return true;
  }
  return false;
}

/* ---- on a real server: the account's other devices, played by ss-cli (SS_CLI, in SS_DIR: the script's own folder) */

static NSMutableArray<NSTask*>* others = [NSMutableArray array];

/** ss-cli with these words, its lines in SS_DIR/log; `asked`: what it is asked for meanwhile (--files). */
[[maybe_unused]] static NSTask* cli(NSString* log, NSArray<NSString*>* words, NSPipe* asked = nil) {
  NSString* dir = @(getenv("SS_DIR"));
  NSTask* t = [NSTask new];
  t.executableURL = [NSURL fileURLWithPath:@(getenv("SS_CLI"))];
  t.arguments = words;
  t.currentDirectoryURL = [NSURL fileURLWithPath:dir];
  NSString* path = [dir stringByAppendingPathComponent:log];
  [NSFileManager.defaultManager createFileAtPath:path contents:nil attributes:nil];
  t.standardOutput = [NSFileHandle fileHandleForWritingAtPath:path];
  if (asked) t.standardInput = asked;
  [t launchAndReturnError:nil];
  [others addObject:t];
  return t;
}
[[maybe_unused]] static void ended(NSTask* t) {
  wait(15, ^{ return (bool)!t.running; });
}
static NSString* logOf(NSString* log) {
  return [NSString stringWithContentsOfFile:[@(getenv("SS_DIR")) stringByAppendingPathComponent:log] encoding:NSUTF8StringEncoding error:nil] ?: @"";
}
[[maybe_unused]] static NSString* after(NSString* log, NSString* word) { // (what follows "WORD " at the start of a line)
  for (NSString* line in [logOf(log) componentsSeparatedByString:@"\n"])
    if ([line hasPrefix:[word stringByAppendingString:@" "]]) return [line substringFromIndex:word.length + 1];
  return @"";
}
