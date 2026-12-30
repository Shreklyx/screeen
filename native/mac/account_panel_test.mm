// The account first: until one is made or signed in to, a window shows only the gate – and the field for a guest's
// temporary invitation. Then the control panel (Kezelőpult): which computer is driven, the switch back, when and
// why; and the ways out.
//
// This target compiles the app's window here to drive it as it runs. The window is never shown, nothing is captured,
// the keychain is not touched. Usage:
//   mac_account_panel_test [FOLDER]   no server is asked and no setting is saved; with a folder, what the windows look
//                                     like is saved there (PNG)
//   mac_account_panel_test --live SERVER ROOM [FOLDER]   on a real server (see tests/mac_account_session.sh): a new
//                                     account, signing out and in, the account's computer from Gépek, paired, controlled
#import <AppKit/AppKit.h>
#import <Security/Security.h>
#import <objc/runtime.h>

#define SecItemCopyMatching(query, result) errSecItemNotFound
#define SecItemAdd(attributes, result) errSecNotAvailable
#define SecItemUpdate(query, attributes) errSecItemNotFound
#define SecItemDelete(query) errSecItemNotFound
#define SS_SECURITY_TOOL securityTool
@class NSString;
static NSString* securityTool = @"/usr/bin/false"; // (--live: a stand-in that keeps what it is given in a folder of its own)
#define main screenShareMain
#include "main_mac.mm"
#undef main

@interface SSWin (AccountPanelTest)
- (panel::Input)panelInput;
- (void)event:(const std::string&)text session:(int)session;
- (void)accountSubmit;
- (void)gateTabChanged;
- (void)watchAsGuest;
- (void)tabChanged;
- (void)openPane:(NSInteger)pane;
- (NSMenu*)menuOf:(const home::Computer&)c;
- (void)toggleOpensFull:(NSMenuItem*)item;
- (void)share;
- (void)join;
- (void)stopResuming;
- (void)updatePanel;
- (void)stopCapture:(panel::Stop)why;
- (void)controlPressed;
- (void)togglePanel:(id)sender;
- (void)toggleChat;
- (void)setWindowFrame:(NSRect)f animate:(BOOL)animate;
- (void)watch:(std::string)code;
- (void)show:(NSView*)v;
- (void)askDismiss;
- (void)askStop;
@end

static int failures = 0;
static NSString* folder = nil;

static NSView* seen = nil; // (--live: a failed check tells what can be read there)

static void readAll(NSView* v, NSMutableArray<NSString*>* into) {
  if (v.hiddenOrHasHiddenAncestor) return;
  NSString* t = [v isKindOfClass:NSButton.class] ? ((NSButton*)v).title : [v isKindOfClass:NSTextField.class] ? ((NSTextField*)v).stringValue : @"";
  if (t.length) [into addObject:t];
  for (NSView* s in v.subviews) readAll(s, into);
}

static void check(bool ok, const char* what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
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

/** What the window looks like now (the glass without its blur: it is not on a screen). */
static void shot(SSWin* win, NSString* name) {
  if (!folder) return;
  runFor(0.45); // (the fades, the springs)
  NSView* v = win.window.contentView.superview ?: win.window.contentView;
  [win.window layoutIfNeeded];
  [win.window displayIfNeeded];
  const CGFloat k = 2;
  NSBitmapImageRep* b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:NSInteger(v.bounds.size.width * k) pixelsHigh:NSInteger(v.bounds.size.height * k)
                                                             bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
  b.size = v.bounds.size;
  [win.window.effectiveAppearance performAsCurrentDrawingAppearance:^{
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

static bool within(NSView* v, NSString* text) { // (what can be read there now)
  if (v.hiddenOrHasHiddenAncestor) return false;
  if ([v isKindOfClass:NSTextField.class] && [((NSTextField*)v).stringValue containsString:text]) return true;
  if ([v isKindOfClass:NSButton.class] && [((NSButton*)v).title containsString:text]) return true;
  for (NSView* s in v.subviews)
    if (within(s, text)) return true;
  return false;
}

static int times(NSView* v, NSString* text) { // (in how many labels it can be read)
  if (v.hiddenOrHasHiddenAncestor) return 0;
  int n = [v isKindOfClass:NSTextField.class] && [((NSTextField*)v).stringValue containsString:text] ? 1 : 0;
  for (NSView* s in v.subviews) n += times(s, text);
  return n;
}

static NSButton* named(NSView* v, NSString* title) {
  if (v.hiddenOrHasHiddenAncestor) return nil;
  if ([v isKindOfClass:NSButton.class] && [((NSButton*)v).title isEqualToString:title]) return (NSButton*)v;
  for (NSView* s in v.subviews)
    if (NSButton* b = named(s, title)) return b;
  return nil;
}

static NSButton* described(NSView* v, NSString* label) { // (a button, by how what it says to whoever cannot see it begins)
  if (v.hiddenOrHasHiddenAncestor) return nil;
  if ([v isKindOfClass:NSButton.class] && [v.accessibilityLabel hasPrefix:label]) return (NSButton*)v;
  for (NSView* s in v.subviews)
    if (NSButton* b = described(s, label)) return b;
  return nil;
}

static bool wait(double seconds, bool (^done)(void)) {
  for (double t = 0; t < seconds && !done(); t += 0.05) runFor(0.05);
  return done();
}

/** On a real server: the account "anna" (jelszo-12345) is there, and its computer shares ROOM (code.key), remote control. */
static void live(const std::string& server, const std::string& room) {
  NSString* dir = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
  [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
  securityTool = [dir stringByAppendingPathComponent:@"security"];
  [@"#!/bin/bash\n"
    "# add-generic-password -U -s S -a A -w HEX | delete-generic-password -s S -a A (on the standard input: -i), find-generic-password -s S -a A -w\n"
    "cd \"$(dirname \"$0\")\"\n"
    "if [ \"$1\" = -i ]; then read -r cmd a b c d e f g; else cmd=$1; shift; a=$1; b=$2; c=$3; d=$4; fi\n"
    "case $cmd in\n"
    "  add-generic-password) printf '%s\\n' \"$g\" > \"$c.$e\";;\n"
    "  delete-generic-password) rm -f \"$b.$d\";;\n"
    "  find-generic-password) [ -f \"$b.$d\" ] && cat \"$b.$d\";;\n"
    "esac\n" writeToFile:securityTool atomically:YES encoding:NSUTF8StringEncoding error:nil];
  [NSFileManager.defaultManager setAttributes:@{NSFilePosixPermissions : @0700} ofItemAtPath:securityTool error:nil];
  savePassword(@"próba", nil, @"x");
  __block bool cameIn = false;
  dispatch_async(dispatch_get_main_queue(), ^{
    cameIn = true;
  });
  check([loadPassword(@"x") isEqualToString:@"próba"], "(the keychain's stand-in works)");
  check(!cameIn, "no event comes in while the keychain is read");
  savePassword(@"", nil, @"x");

  setenv("SS_SERVER", server.c_str(), 1);
  SSWin* win = [[SSWin alloc] initFrom:nil watch:NO];
  seen = win.window.contentView;
  auto view = [win](NSString* name) { return (NSView*)[win valueForKey:name]; };
  auto says = [win](NSString* text) { return within(win.window.contentView, text); };
  auto form = [win, view](int tab, NSString* user, NSString* pw) {
    ((NSSegmentedControl*)view(@"gateTabs")).selectedSegment = tab;
    [win gateTabChanged];
    ((NSTextField*)view(@"accUser")).stringValue = user;
    ((NSTextField*)view(@"accPass")).stringValue = pw;
    ((NSTextField*)view(@"accAgain")).stringValue = pw;
    [win accountSubmit];
  };
  NSString* bela = [@"bela-" stringByAppendingString:[NSUUID.UUID.UUIDString substringToIndex:6].lowercaseString];
  form(0, bela, @"jelszo-67890");
  check(wait(10, ^{ return !view(@"tabs").hidden; }) && !view(@"computersPane").hidden, "a new account, with no sharing password: in, at its computers");
  [win openPane:kProfilePane];
  check(says(bela) && says(@"Kijelentkezés"), "the profile says who is signed in");
  [win openPane:kComputersPane];
  check(wait(5, ^{ return says(@"Ez a gép"); }), "this Mac is its first computer");
  check(loadPassword(@"account-token").length > 20, "its sign-in is kept");
  gAccountEngine->account(Json::object().set("t", "account-logout"));
  check(wait(10, ^{ return (bool)view(@"tabs").hidden; }) && !loadPassword(@"account-token").length, "signed out: the gate, nothing kept");
  form(0, bela, @"jelszo-67890");
  check(wait(10, ^{ return says(@"már foglalt"); }), "the same name again: taken");
  form(1, @"anna", @"rossz-jelszo-1");
  check(wait(10, ^{ return says(@"Hibás felhasználónév vagy jelszó."); }) && view(@"tabs").hidden, "a wrong password: still outside");
  form(1, @"anna", @"jelszo-12345");
  check(wait(10, ^{ return named(view(@"computersPane"), @"Irányítás").enabled; }) && says(@"Irodai gép"), "signed in: the account's other computer is there to control");
  shot(win, @"elo-1-gepek");

  // from the list: in with the code alone – paired first, with the room's whole link
  [named(view(@"computersPane"), @"Irányítás") performClick:nil];
  check(wait(10, ^{ return named(view(@"panelView"), @"Párosítás a géppel") && says(@"Az első alkalommal"); }), "its room: the control panel opens, and offers pairing first");
  shot(win, @"elo-2-parositas");
  [win watch:room];
  [win setValue:@YES forKey:@"pairWhenIn"]; // (as the question for the link does)
  check(wait(20, ^{ return [[win valueForKey:@"picture"] boolValue]; }), "paired with the link, its owner said yes: the picture is here");
  check(wait(5, ^{ return named(view(@"panelView"), @"Irányítás kérése") != nil; }), "control can be asked for");
  [named(view(@"panelView"), @"Irányítás kérése") performClick:nil];
  check(wait(10, ^{ return named(view(@"panelView"), @"Távoli gép irányítása") != nil; }) && says(@"Megkaptad az irányítást"), "granted: the panel and its log say so");
  check(wait(5, ^{ return [S([win panelInput].pictureText) containsString:@"FPS"]; }), "the picture's numbers are in the panel");
  shot(win, @"elo-3-engedely");

  // once paired, the list is enough: in with the code alone, control asked for at once
  [named(view(@"panelView"), @"Kilépés a szobából") performClick:nil];
  [win openPane:kComputersPane];
  check(wait(5, ^{ return named(view(@"computersPane"), @"Irányítás").enabled; }), "back in the list");
  [named(view(@"computersPane"), @"Irányítás") performClick:nil];
  check(wait(15, ^{ return [[win valueForKey:@"picture"] boolValue] && named(view(@"panelView"), @"Távoli gép irányítása") != nil; }), "the second time: one button, and it can be controlled");

  // the same computer only watched: the picture comes, control is not even asked for – and can be, from inside
  [named(view(@"panelView"), @"Kilépés a szobából") performClick:nil];
  [win openPane:kComputersPane];
  check(wait(5, ^{ return named(view(@"computersPane"), @"Nézés").enabled; }), "back in the list once more");
  [named(view(@"computersPane"), @"Nézés") performClick:nil];
  check(wait(15, ^{ return [[win valueForKey:@"picture"] boolValue]; }), "Nézés: the picture is here");
  runFor(1.5);
  check(named(view(@"panelView"), @"Irányítás kérése") != nil && !named(view(@"panelView"), @"Távoli gép irányítása") && ![[win valueForKey:@"capturing"] boolValue],
        "… and no control was asked for: nothing of ours goes there until it is");

  gAccountEngine->account(Json::object().set("t", "account-logout"));
  check(wait(10, ^{ return view(@"home").superview && view(@"tabs").hidden; }), "signed out: the control ends, the gate is back");
  [win watch:room];
  check(wait(10, ^{ return view(@"home").superview && !says(@"Kezelőpult"); }), "without an account its room does not open");
  [win endSession];
  gAccountEngine.reset();
  [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
  [NSUserDefaults.standardUserDefaults removePersistentDomainForName:NSProcessInfo.processInfo.processName];
}

int main(int argc, char** argv) {
  @autoreleasepool {
    netInit(); // (as main does: a closed pipe is an error, not a signal. The keychain tool's stand-in ends unread)
    const bool onServer = argc > 3 && std::string(argv[1]) == "--live";
    if (argc > (onServer ? 4 : 1)) folder = @(argv[onServer ? 4 : 1]);
    NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
    NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    NSApp.applicationIconImage = [[NSImage alloc] initWithContentsOfFile:@SS_ICON]; // (this test is no bundle: the app's icon, for the pictures)
    const IMP nothing = imp_implementationWithBlock(^(id, void*, void*) {});
    method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(makeKeyAndOrderFront:)), nothing);
    if (onServer) {
      live(argv[2], argv[3]);
      printf("%s\n", failures ? "FAILED" : "all passed");
      return failures ? 1 : 0;
    }
    for (SEL save : {@selector(setObject:forKey:), @selector(setBool:forKey:), @selector(setInteger:forKey:), @selector(removeObjectForKey:)})
      method_setImplementation(class_getInstanceMethod(NSUserDefaults.class, save), nothing);
    [NSUserDefaults.standardUserDefaults registerDefaults:@{@"chatOpen" : @NO}];
    __block bool quit = false;
    method_setImplementation(class_getInstanceMethod(NSApplication.class, @selector(terminate:)), imp_implementationWithBlock(^(id, id) { quit = true; }));

    /* ---- the gate */

    SSWin* win = [[SSWin alloc] initFrom:nil watch:NO];
    auto view = [&win](NSString* name) { return (NSView*)[win valueForKey:name]; };
    auto type = [&win](NSString* field, NSString* text) { ((NSTextField*)[win valueForKey:field]).stringValue = text; };
    auto says = [&win](NSString* text) { return within(win.window.contentView, text); };
    // (its own engine is not heard: what happens there is told here)
    auto watch = [&win](const char* room) {
      [win testWatch:room server:"http://127.0.0.1:1"];
      [win setValue:@([[win valueForKey:@"session"] intValue] + 1000) forKey:@"session"];
    };
    auto tell = [&win](const char* json) { [win event:json session:[[win valueForKey:@"session"] intValue]]; };
    auto account = [](const char* json) { accountEvent(Json::parse(json)); };
    int status = 0;
    runSecurity(@[], [@"" stringByPaddingToLength:1 << 20 withString:@"x" startingAtIndex:0], &status); // (more than a pipe holds)
    check(status == 1, "the keychain's tool ends before it has read what it is given: the app goes on");
    check(!win.window.visible, "the window is not shown");
    check(says(@"Fiók létrehozása") && says(@"Jelszó újra") && says(@"Ideiglenes nézés"), "without an account: make one, sign in, or watch as a guest");
    check(view(@"tabs").hidden && view(@"profileButton").hidden && view(@"computersPane").hidden && view(@"roomsPane").hidden && view(@"sharePane").hidden && view(@"profilePane").hidden, "… and nothing else");
    shot(win, @"mac-01-fiok-letrehozasa");
    [win share];
    check(view(@"home").superview && !view(@"host").superview && ![win busy], "sharing does not start without one");

    type(@"accUser", @"An");
    type(@"accPass", @"rovid");
    [win accountSubmit];
    check(says(@"3–32 jel lehet"), "a short name is refused here already");
    type(@"accUser", @"Anna");
    [win accountSubmit];
    check(says(@"legalább 10 karakter"), "… so is a short password");
    type(@"accPass", @"tizenegy-karakter");
    type(@"accAgain", @"masik-jelszo-ez");
    [win accountSubmit];
    check(says(@"nem egyezik") && !gAccountBusy && !gAccountEngine, "… and two that differ; nothing was sent");
    shot(win, @"mac-02-hiba");

    ((NSSegmentedControl*)view(@"gateTabs")).selectedSegment = 1;
    [win gateTabChanged];
    check(says(@"Belépés") && !says(@"Jelszó újra") && !says(@"nem egyezik"), "signing in: a name and a password");
    shot(win, @"mac-03-belepes");
    account("{\"type\":\"account-error\",\"code\":\"account-auth\",\"wrong\":false}");
    check(says(@"Hibás felhasználónév vagy jelszó."), "a wrong password is said");
    account("{\"type\":\"account-error\",\"code\":\"account-code\",\"wrong\":false}");
    check(says(@"Hitelesítő kód") && !says(@"Hibás"), "an account with two steps: its code is asked for");
    gAccountCodeNeeded = false;

    // a guest: only with an invitation
    type(@"guestLink", @"abc123");
    [win watchAsGuest];
    check(says(@"Ez nem ideiglenes meghívó") && view(@"viewer").superview == nil, "a room's code does not let a guest in");
    shot(win, @"mac-04-vendeg-hiba");

    // the sign-in kept from last time, while the server does not answer
    gAccountResuming = true;
    account("{\"type\":\"status\",\"text\":\"Nem érem el a szervert. Újrapróbálom…\",\"kind\":\"warn\"}");
    check(says(@"Újrapróbálom") && says(@"Belépés másik fiókkal") && !says(@"Felhasználónév"), "the kept sign-in: it waits for the server, and says so");
    shot(win, @"mac-05-varakozas");
    [win stopResuming];
    check(says(@"Felhasználónév") && !gAccountResuming, "… or another account");

    /* ---- signed in */

    const char* anna = "{\"type\":\"account\",\"user\":\"anna\",\"computer\":\"mac\",\"totp\":false,\"computers\":["
                       "{\"id\":\"mac\",\"name\":\"Anna MacBookja\",\"os\":\"mac\",\"online\":true,\"rooms\":[]},"
                       "{\"id\":\"pc\",\"name\":\"ANNA-PC\",\"os\":\"windows\",\"online\":true,\"room\":\"abc123\",\"kind\":\"gaming\","
                       "\"rooms\":[{\"code\":\"abc123\",\"kind\":\"gaming\"},{\"code\":\"pcs777\",\"kind\":\"screen\"}]},"
                       "{\"id\":\"tv\",\"name\":\"Nappali\",\"os\":\"windows\",\"online\":true,\"room\":\"def456\",\"kind\":\"screen\"},"
                       "{\"id\":\"old\",\"name\":\"Régi gép\",\"os\":\"windows\",\"online\":false}]}";
    gAccountBusy = true; // (the form's button was pressed)
    account(anna);
    NSSegmentedControl* tabs = (NSSegmentedControl*)view(@"tabs");
    check(!says(@"Felhasználónév") && !tabs.hidden && tabs.selectedSegment == 0 && says(@"ANNA-PC"), "signed in: the account's computers");
    check(tabs.segmentCount == 3 && [[tabs labelForSegment:0] isEqualToString:@"Gépek"] && [[tabs labelForSegment:1] isEqualToString:@"Szobák"] && [[tabs labelForSegment:2] isEqualToString:@"Megosztás"],
          "three tabs: Gépek, Szobák, Megosztás");
    check(((NSTextField*)view(@"accPass")).stringValue.length == 0, "the password does not stay in its field");
    // a computer's button, by what it says for whoever cannot see it
    auto of = [&](NSString* what, NSString* computer) { return described(view(@"computersPane"), [NSString stringWithFormat:@"%@: %@", what, computer]); };
    check(of(@"Nézés", @"ANNA-PC").enabled && of(@"Irányítás", @"ANNA-PC").enabled, "one that can be controlled: Nézés and Irányítás apart");
    check(of(@"Nézés", @"Nappali").enabled && of(@"Irányítás", @"Nappali") && !of(@"Irányítás", @"Nappali").enabled && says(@"Most csak nézhető"), "one that only shares its screen: why it cannot be controlled is said");
    check(!of(@"Nézés", @"Régi gép").enabled && !of(@"Irányítás", @"Régi gép").enabled && says(@"Kapcsold be a gépet"), "one that is off: neither, and what helps");
    check(says(@"Mac · Ez a gép") && !of(@"Nézés", @"Anna MacBookja") && named(view(@"computersPane"), @"Beállítás…"), "this Mac: marked, nothing to open, its settings instead");
    check(times(view(@"computersPane"), @"ANNA-PC") == 1, "a computer that shares twice is there once");
    check(!says(@"Kijelentkezés") && !says(@"Szobakód") && !says(@"Indítás"), "… and nothing of the account, the rooms or the sharing beside them");
    shot(win, @"mac-06-gepek");

    // its other things: over the whole screen from the next time on (kept on this Mac), and out of the account
    const home::Computer pc = home::computers(gAccount)[1];
    NSMenu* more = [win menuOf:pc];
    check(more.itemArray.count == 3 && [more.itemArray[0].title isEqualToString:@"Megnyitás teljes képernyőn"] && more.itemArray[0].state == NSControlStateValueOff &&
              [more.itemArray[2].title isEqualToString:@"Eltávolítás a fiókból…"], "the dots: over the whole screen, and out of the account");

    tabs.selectedSegment = 1;
    [win tabChanged];
    check(says(@"Szobakód vagy meghívólink") && named(view(@"roomsPane"), @"Belépés") && !says(@"elszó"), "the rooms: a code or a link, and no password");
    check(described(view(@"roomsPane"), @"Belépés: ANNA-PC") && described(view(@"roomsPane"), @"Belépés: Nappali") && says(@"kód: pcs777") && !says(@"kód: abc123"),
          "… and what the account's computers share – not a computer's own background line");
    [named(view(@"roomsPane"), @"Belépés") performClick:nil];
    check(says(@"Írd be a szobakódot"), "nothing typed: said under the field");
    shot(win, @"mac-07-szobak");

    tabs.selectedSegment = 2;
    [win tabChanged];
    check(described(view(@"shareChoices"), @"Képernyőmegosztás. Te használod a gépet, a többiek nézik.") && described(view(@"shareChoices"), @"Távoli asztal. Az engedélyezett eszközről használhatod ezt a gépet.") &&
              described(view(@"shareChoices"), @"Játék. Válaszd ki, ki játszik.") && !says(@"Indítás") && !says(@"Minőség"), "sharing: first only what for, each with who is in control");
    shot(win, @"mac-08-megosztas");
    [described(view(@"shareChoices"), @"Játék.") performClick:nil];
    check(described(view(@"shareGames"), @"Távoli játék.") && described(view(@"shareGames"), @"Helyi játék – csak nézés.") && view(@"shareChoices").hidden, "a game: who plays");
    [described(view(@"shareGames"), @"Távoli játék.") performClick:nil];
    check(says(@"Windowsos gép tud megosztani") && !says(@"Indítás"), "a remote game: said that a Mac cannot share it, and what can");
    [named(view(@"sharePane"), @"Vissza") performClick:nil];
    [described(view(@"shareGames"), @"Helyi játék – csak nézés.") performClick:nil];
    check(says(@"Te játszol ezen a gépen") && says(@"Indítás") && says(@"Minőség") && !says(@"elszó"), "a game played here: then the picture, and the start; no password");
    shot(win, @"mac-08b-helyi-jatek");
    [named(view(@"sharePane"), @"Vissza") performClick:nil];
    [named(view(@"sharePane"), @"Vissza") performClick:nil];
    [described(view(@"shareChoices"), @"Távoli asztal.") performClick:nil];
    check(says(@"állandó elérés") && named(view(@"sharePane"), @"Állandó elérés beállítása"), "a remote desktop: this Mac's being always available, with the way there");
    [named(view(@"sharePane"), @"Állandó elérés beállítása") performClick:nil];
    check(!view(@"profilePane").hidden && tabs.selectedSegment == -1 && says(@"Kijelentkezés") && says(@"Bejelentkezéskor indul") && says(@"Biztonság"), "the profile: the account, its security, this Mac's settings; no tab is lit");
    shot(win, @"mac-08c-profil");
    [(NSButton*)view(@"profileButton") performClick:nil];
    check(view(@"profilePane").hidden && !view(@"computersPane").hidden && tabs.selectedSegment == 0, "… and back to the computers");

    /* ---- the control panel */

    watch("abc123");
    [win setWindowFrame:NSMakeRect(0, 0, 1180, 720) animate:NO];
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"gaming\"}");
    runFor(0.4);
    check(!view(@"panelView").hidden && says(@"Kezelőpult") && says(@"ANNA-PC"), "a room to control opens the control panel, with that computer's name");
    tell("{\"type\":\"view-state\",\"picture\":false,\"unpaired\":true,\"text\":\"Ehhez a géphez előbb párosítani kell az eszközödet (a gép tulajdonosa engedélyezi).\"}");
    check(says(@"Párosítás a géppel") && says(@"Az első alkalommal"), "not paired yet: that is offered first");
    shot(win, @"mac-09-parositas");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    check(says(@"A saját gépedet irányítod") && named(view(@"panelView"), @"Irányítás kérése"), "this Mac is driven; control can be asked for");
    tell("{\"type\":\"control\",\"state\":\"asked\"}");
    check(named(view(@"panelView"), @"Kérés visszavonása") != nil, "asked: it can be taken back");
    tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0}");
    check(named(view(@"panelView"), @"Távoli gép irányítása") && named(view(@"panelView"), @"Irányítás leadása"), "granted: it can start, or be given back");
    check(view(@"frame").hidden && view(@"note").hidden, "nothing around or over the picture yet");
    shot(win, @"mac-10-engedely");
    [win setValue:@YES forKey:@"rawMouse"];
    [win setValue:@YES forKey:@"rawKeys"];
    [win setValue:@YES forKey:@"capturing"]; // (as startCapture does, without reading this Mac's devices)
    [win updatePanel];
    check(says(@"A távoli gépet irányítod") && says(@"Vissza a saját gépedre: bal Control + bal Option") && says(@"A távoli gépre megy"), "driving the other computer: the panel says so, and how to come back");
    check(!view(@"frame").hidden && !view(@"note").hidden && !says(@"Vissza a saját gépemre"), "… the frame and the note too; a game holds the pointer, so there is no button for it");
    shot(win, @"mac-11-tavoli-gep");
    [win stopCapture:panel::Stop::Keys];
    check(says(@"A saját gépedet irányítod") && says(@"Kikapcsolt ") && says(@"mert megnyomtad: bal Control + bal Option") && view(@"frame").hidden, "back: when and why");
    check([((NSTextField*)view(@"noteSub")).stringValue hasPrefix:@"Minden visszakapcsolt"], "… the note says the same");
    check(named(view(@"panelView"), @"Irányítás folytatása") && !named(view(@"panelView"), @"Távoli gép irányítása") && [((NSButton*)view(@"controlButton")).title isEqualToString:@"Irányítás folytatása"],
          "… and it can go on, in the panel and in the bar");
    check(named(view(@"bar"), @"Kapcsolat bontása") != nil, "leaving is a button of its own");
    shot(win, @"mac-12-sajat-gep");
    [win setValue:@YES forKey:@"capturing"];
    [win updatePanel];
    tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Újracsatlakozás…\"}");
    check(![[win valueForKey:@"capturing"] boolValue] && says(@"megszakadt a kép"), "no picture: nothing goes there blindly");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    [win setValue:@YES forKey:@"capturing"];
    [win updatePanel];
    tell("{\"type\":\"control\",\"state\":\"off\",\"why\":\"locked\"}");
    check(![[win valueForKey:@"capturing"] boolValue] && says(@"a másik gép visszavette") && says(@"zárolva"), "taken back there: the same, with its reason");
    check(times(view(@"panelView"), @"képernyője zárolva") == 2, "… in the log too");

    // a remote desktop: the pointer can leave the picture, so there is a button too
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"remote\"}");
    tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0}");
    [win setValue:@YES forKey:@"capturing"];
    [win updatePanel];
    NSButton* back = named(view(@"panelView"), @"Vissza a saját gépemre");
    check(back && [((NSButton*)view(@"controlButton")).title isEqualToString:back.title], "a remote desktop: a button gives it back, in the panel and in the bar");
    [back performClick:nil];
    check(![[win valueForKey:@"capturing"] boolValue] && says(@"te kapcsoltad ki"), "… and it does");

    // a double click beside the picture is not for this window while the other computer is driven
    __block int fullScreens = 0;
    method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(toggleFullScreen:)), imp_implementationWithBlock(^(id, id) { ++fullScreens; }));
    auto doubleClick = [&] {
      [view(@"video") mouseDown:[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSMakePoint(600, 300) modifierFlags:0 timestamp:0 windowNumber:win.window.windowNumber
                                                    context:nil eventNumber:0 clickCount:2 pressure:1]];
    };
    [win setValue:@YES forKey:@"capturing"];
    doubleClick();
    const int whileDriving = fullScreens;
    [win stopCapture:panel::Stop::Button];
    doubleClick();
    check(whileDriving == 0 && fullScreens == 1, "a double click: full screen, but not while the other computer is driven");

    // the two side panels, and the picture between them – and what is typed in the chat stays here
    [win setValue:@YES forKey:@"capturing"];
    [win updatePanel];
    [win toggleChat];
    check(![[win valueForKey:@"capturing"] boolValue] && [win.window.firstResponder isKindOfClass:NSText.class], "the cursor in the chat: the keyboard is this Mac's again");
    runFor(0.4);
    check(!view(@"panelView").hidden && !view(@"chatPanel").hidden && view(@"video").bounds.size.width >= 420, "wide enough: the panel and the chat together");
    shot(win, @"mac-13-chat-is");
    [win toggleChat];
    runFor(0.4);
    [win setWindowFrame:NSMakeRect(0, 0, 860, 540) animate:NO];
    [win toggleChat];
    runFor(0.4);
    check(view(@"panelView").hidden && !view(@"chatPanel").hidden, "too narrow for both: the one just opened stays");
    [win togglePanel:nil];
    runFor(0.4);
    check(!view(@"panelView").hidden && view(@"chatPanel").hidden, "… either way");
    shot(win, @"mac-14-kicsi-ablak");

    // out: of the app, of the room
    [named(view(@"panelView"), @"Kilépés az appból") performClick:nil];
    check(quit, "the panel quits the app");
    [named(view(@"panelView"), @"Kilépés a szobából") performClick:nil];
    runFor(0.3);
    check(view(@"home").superview && !view(@"computersPane").hidden && !says(@"Felhasználónév"), "… and leaves the room");

    // a computer that opens over the whole screen: once, when its picture is here – not while it is only on its way
    fullScreens = 0;
    [win setValue:@YES forKey:@"fullAtPicture"];
    watch("abc123");
    check(![[win valueForKey:@"fullAtPicture"] boolValue], "a room opened by its code opens in the window");
    [win setValue:@YES forKey:@"fullAtPicture"]; // (as the computer's own button does, when it is set so)
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"gaming\"}");
    check(fullScreens == 0, "no picture yet: still in the window");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    check(fullScreens == 1, "its picture is here: over the whole screen");
    tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Újracsatlakozás…\"}");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    check(fullScreens == 1, "… once: a picture that comes back does not take the screen again");

    /* ---- sharing: who watches, sending everyone out, ending it */

    __block NSString* asked = @"";
    method_setImplementation(class_getInstanceMethod(NSAlert.class, @selector(beginSheetModalForWindow:completionHandler:)),
                             imp_implementationWithBlock(^(NSAlert* a, NSWindow*, void (^done)(NSModalResponse)) {
                               asked = [NSString stringWithFormat:@"%@ %@", a.messageText, a.informativeText];
                               if (done) done(NSAlertSecondButtonReturn); // (Mégse)
                             }));
    [win endSession];
    [win show:view(@"host")];
    tell("{\"type\":\"hosted\",\"code\":\"abc123\",\"link\":\"https://pelda.hu/#abc123.kulcs\",\"token\":\"t\",\"permanent\":true,\"changed\":false}");
    tell("{\"type\":\"viewers\",\"list\":[]}");
    check(view(@"dismissButton").hidden && says(@"Még nincs néző"), "sharing: nobody to send out while nobody watches");
    tell("{\"type\":\"viewers\",\"list\":[{\"id\":\"v1\",\"n\":1,\"name\":\"Béla\",\"state\":\"ok\",\"path\":\"direct\",\"fps\":60}]}");
    runFor(0.4);
    check(!view(@"dismissButton").hidden && says(@"Béla"), "someone watches: they can all be sent out");
    shot(win, @"mac-16-megosztas-kozben");
    [win askDismiss];
    check([asked containsString:@"Kilépteted az összes nézőt?"] && [asked containsString:@"Szünetnél a nézők bent maradnak"], "… asked first, and told apart from a pause");
    [win askStop];
    check([asked containsString:@"Minden néző kilép"] && [asked containsString:@"Az állandó szoba kódja megmarad"], "the end of a sharing in the permanent room: its code stays, and it is said so");
    tell("{\"type\":\"dismissed\",\"ok\":false}");
    check([asked containsString:@"nem sikerült kiléptetni"], "they could not be sent out: that is said, too");
    tell("{\"type\":\"hosted\",\"code\":\"def456\",\"link\":\"https://pelda.hu/#def456.kulcs\",\"token\":\"t\",\"permanent\":false,\"changed\":false}");
    [win askStop];
    check([asked containsString:@"a szoba bezárul"], "… of any other room: it closes");
    [win show:view(@"home")];

    /* ---- signed out: what the account opened ends, a guest's stays */

    watch("def456");
    tell("{\"type\":\"joined\",\"code\":\"def456\",\"kind\":\"screen\"}");
    runFor(0.4);
    check(view(@"panelView").hidden, "a room only to watch: the panel stays closed (K opens it)");
    account("{\"type\":\"account\",\"user\":null,\"reason\":\"signed-out\"}");
    runFor(0.3);
    check(view(@"viewer").superview == nil && says(@"mindenhol kijelentkeztél") && view(@"tabs").hidden, "signed out: the watching ends, the gate is back");
    watch("def456.aaaaaaaaaaaaaaaaaaaaaaaaaa~abcdefghijklmnopqrstuv");
    tell("{\"type\":\"joined\",\"code\":\"def456\",\"kind\":\"screen\",\"guest\":true,\"inviteExpires\":0}");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    [win togglePanel:nil];
    runFor(0.4);
    check(says(@"Ideiglenes nézés") && says(@"a megosztás végéig") && !says(@"Billentyűzet"), "a guest: how long, and nothing to control");
    shot(win, @"mac-15-vendeg");
    account("{\"type\":\"account\",\"user\":null,\"reason\":\"\"}");
    check(view(@"viewer").superview != nil, "a guest's watching does not end with an account");
    tell("{\"type\":\"join-error\",\"code\":\"invite\",\"invite\":true}");
    runFor(0.3);
    check(view(@"home").superview && says(@"meghívó lejárt"), "the invitation is over: said at the gate");

    [win endSession];
  }
  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
