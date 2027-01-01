// The account first: until one is made or signed in to, a window shows only the gate – and the field for a guest's
// temporary invitation. Then the control panel (Kezelőpult): which computer is driven, the switch back, when and
// why; and the ways out.
//
// This target compiles the app's window here to drive it as it runs. The window is never shown, nothing is captured,
// the keychain is not touched. Usage:
//   mac_account_panel_test [FOLDER]   no server is asked and no setting is saved; with a folder, what the windows look
//                                     like is saved there (PNG)
//   mac_account_panel_test --live SERVER ROOM [FOLDER]   on a real server (see tests/mac_account_session.sh): a new
//                                     account, signing out and in, the account's computer from Gépek, paired, controlled;
//                                     its devices, its security, a sharing with an invitation's code to type
#import <CommonCrypto/CommonCrypto.h>

#include <functional>

#include "stand_ins.h"
#define SS_MAIN screenShareMain
#include "main_mac.mm"
#include "test_kit.h"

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
- (void)openStart:(NSMenuItem*)item;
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
- (void)profile;
- (NSMenu*)securityMenu;
- (NSMenu*)menuOfRoom:(NSString*)code;
- (NSMenu*)inviteChoices;
- (void)refreshAgent;
@end

/** Driving the other computer as startCapture and stopCapture: do – without reading this Mac's devices. */
@implementation SSWin (Driven)
- (void)driveIt {
  [self setValue:@YES forKey:@"capturing"];
  _engine->setDriving(true);
  [self updatePanel];
}
- (void)press:(const std::vector<int>&)keys { // (down in this order, up in the other)
  input::Event e;
  e.type = input::kKey, e.b = 1;
  for (const int k : keys) e.a = k, [self sendRemote:e];
  e.b = 0;
  for (auto k = keys.rbegin(); k != keys.rend(); ++k) e.a = *k, [self sendRemote:e];
}
@end

static NSString* folder = nil;
static NSURL* opened = nil; // (what the app would have shown its user elsewhere: in System Settings)

static void draw(NSView* v, NSString* name);

/** What has lost the space around it (nil: nothing): a row lower than its content and its margins together. */
static NSString* squeezed(NSView* v) {
  if (v.hiddenOrHasHiddenAncestor) return nil;
  if ([v isKindOfClass:NSStackView.class]) {
    NSStackView* s = (NSStackView*)v;
    const NSEdgeInsets in = s.edgeInsets;
    for (NSView* a in s.arrangedSubviews) {
      if (a.hidden || a.superview != s || !NSHeight(a.frame) || (!in.top && !in.bottom)) continue;
      const NSRect r = [a alignmentRectForFrame:a.frame];
      if (NSMinY(r) > in.bottom - 1.5 && NSHeight(s.bounds) - NSMaxY(r) > in.top - 1.5) continue;
      NSMutableArray* texts = [NSMutableArray array];
      readAll(s, texts);
      return [NSString stringWithFormat:@"%@ (%.1f under, %.1f over it)", [texts componentsJoinedByString:@" | "], NSMinY(r), NSHeight(s.bounds) - NSMaxY(r)];
    }
  }
  for (NSView* s in v.subviews)
    if (NSString* what = squeezed(s)) return what;
  return nil;
}

/** What the window looks like now (the glass without its blur: it is not on a screen). */
static void shot(SSWin* win, NSString* name) {
  runFor(folder ? 0.45 : 0.1); // (the fades, the springs)
  [win.window layoutIfNeeded];
  if (NSString* what = squeezed(win.window.contentView)) check(false, [NSString stringWithFormat:@"%@: a row is squeezed: %@", name, what].UTF8String);
  if (folder) draw(win.window.contentView.superview ?: win.window.contentView, name);
}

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

static NSSwitch* switched(NSView* v, NSString* label) { // (a switch, by what it says to whoever cannot see it)
  if (v.hiddenOrHasHiddenAncestor) return nil;
  if ([v isKindOfClass:NSSwitch.class] && [v.accessibilityLabel isEqualToString:label]) return (NSSwitch*)v;
  for (NSView* s in v.subviews)
    if (NSSwitch* one = switched(s, label)) return one;
  return nil;
}

static NSButton* described(NSView* v, NSString* label) { // (a button, by how what it says to whoever cannot see it begins)
  if (v.hiddenOrHasHiddenAncestor) return nil;
  if ([v isKindOfClass:NSButton.class] && [v.accessibilityLabel hasPrefix:label]) return (NSButton*)v;
  for (NSView* s in v.subviews)
    if (NSButton* b = described(s, label)) return b;
  return nil;
}

/* ---- the questions a window asks: not shown – answered here, as the test has it, or with Mégse */

static NSString* asked = @""; // what the last one said
static NSString* sheet = nil; // the next one's picture gets this name
static std::deque<std::function<NSArray<NSString*>*(NSAlert*)>> answers; // what is typed into the next ones, before their first button (nil: Mégse)

static void answer(NSArray<NSString*>* typed) {
  answers.push_back([typed](NSAlert*) { return typed; });
}

static void fieldsOf(NSView* v, NSMutableArray<NSTextField*>* into) {
  if ([v isKindOfClass:NSTextField.class] && ((NSTextField*)v).editable) [into addObject:(NSTextField*)v];
  for (NSView* s in v.subviews) fieldsOf(s, into);
}

static void answerQuestions() {
  method_setImplementation(class_getInstanceMethod(NSAlert.class, @selector(beginSheetModalForWindow:completionHandler:)),
                           imp_implementationWithBlock(^(NSAlert* a, NSWindow*, void (^done)(NSModalResponse)) {
                             asked = [NSString stringWithFormat:@"%@ %@", a.messageText, a.informativeText];
                             if (sheet) {
                               [a layout];
                               draw(a.window.contentView, sheet);
                               sheet = nil;
                             }
                             NSArray<NSString*>* typed = nil;
                             if (!answers.empty()) {
                               typed = answers.front()(a);
                               answers.pop_front();
                             }
                             NSMutableArray<NSTextField*>* fields = [NSMutableArray array];
                             if (a.accessoryView) fieldsOf(a.accessoryView, fields);
                             for (NSUInteger i = 0; i < typed.count && i < fields.count; i++) fields[i].stringValue = typed[i];
                             if (done) done(typed ? NSAlertFirstButtonReturn : NSAlertSecondButtonReturn);
                           }));
}

/* ---- the settings: nothing is saved – from `settingsHere` on, what is set is kept in memory, and read back */

static bool settingsHere = false;

static void setHere(NSString* key, id value) {
  if (!settingsHere) return;
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  NSMutableDictionary* all = [[ud volatileDomainForName:NSArgumentDomain] mutableCopy] ?: [NSMutableDictionary dictionary];
  all[key] = value;
  [ud removeVolatileDomainForName:NSArgumentDomain];
  [ud setVolatileDomain:all forName:NSArgumentDomain];
}

static void keepSettingsHere() {
  auto as = [](SEL save, id block) { method_setImplementation(class_getInstanceMethod(NSUserDefaults.class, save), imp_implementationWithBlock(block)); };
  as(@selector(setObject:forKey:), ^(id, id value, NSString* key) { setHere(key, value); });
  as(@selector(setBool:forKey:), ^(id, BOOL value, NSString* key) { setHere(key, @(value)); });
  as(@selector(setInteger:forKey:), ^(id, NSInteger value, NSString* key) { setHere(key, @(value)); });
  as(@selector(setDouble:forKey:), ^(id, double value, NSString* key) { setHere(key, @(value)); });
  as(@selector(removeObjectForKey:), ^(id, NSString* key) { setHere(key, nil); });
}

/* ---- an authenticator app: the picture read, its codes */

static NSString* scanned(NSView* v) { // (the QR code in there)
  if ([v isKindOfClass:NSImageView.class] && ((NSImageView*)v).image) {
    CIImage* picture = [CIImage imageWithData:((NSImageView*)v).image.TIFFRepresentation];
    CIDetector* d = [CIDetector detectorOfType:CIDetectorTypeQRCode context:nil options:@{CIDetectorAccuracy : CIDetectorAccuracyHigh}];
    for (CIFeature* f in [d featuresInImage:picture])
      if ([f isKindOfClass:CIQRCodeFeature.class]) return ((CIQRCodeFeature*)f).messageString;
  }
  for (NSView* s in v.subviews)
    if (NSString* text = scanned(s)) return text;
  return nil;
}

/** The six digits of an otpauth:// key now, or `steps` half minutes from now (RFC 6238, as those apps do). */
static NSString* codeOf(NSString* uri, int steps = 0) {
  NSString* secret = nil;
  for (NSURLQueryItem* q in [NSURLComponents componentsWithString:uri ?: @""].queryItems)
    if ([q.name isEqualToString:@"secret"]) secret = q.value;
  NSMutableData* key = [NSMutableData data];
  uint32_t bits = 0;
  int have = 0;
  for (NSUInteger i = 0; i < secret.length; i++) {
    const unichar c = [secret characterAtIndex:i];
    const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
    if (v < 0) continue;
    bits = bits << 5 | uint32_t(v);
    if ((have += 5) < 8) continue;
    const uint8_t b = uint8_t(bits >> (have -= 8));
    [key appendBytes:&b length:1];
  }
  const uint64_t step = CFSwapInt64HostToBig(uint64_t(time(nullptr) / 30 + steps));
  uint8_t mac[CC_SHA1_DIGEST_LENGTH];
  CCHmac(kCCHmacAlgSHA1, key.bytes, key.length, &step, sizeof step, mac);
  const int at = mac[19] & 15;
  const uint32_t n = (uint32_t(mac[at] & 0x7f) << 24 | uint32_t(mac[at + 1]) << 16 | uint32_t(mac[at + 2]) << 8 | mac[at + 3]) % 1000000;
  return [NSString stringWithFormat:@"%06u", n];
}

static void fillForm(SSWin* win, int tab, NSString* user, NSString* pw) { // (the gate: 0 – a new account, 1 – signing in)
  ((NSSegmentedControl*)[win valueForKey:@"gateTabs"]).selectedSegment = tab;
  [win gateTabChanged];
  ((NSTextField*)[win valueForKey:@"accUser"]).stringValue = user;
  ((NSTextField*)[win valueForKey:@"accPass"]).stringValue = pw;
  ((NSTextField*)[win valueForKey:@"accAgain"]).stringValue = pw;
  [win accountSubmit];
}

/** Signed in as anna, whose approved computer is "Irodai gép": what the profile and Gépek do with the account's devices and
 *  its security, what this Mac's own sharing does with an invitation's code, and a permanent room given up. */
static void security(SSWin* win, const std::string& server) {
  NSString* srv = S(server);
  auto view = [win](NSString* name) { return (NSView*)[win valueForKey:name]; };
  auto says = [win](NSString* text) { return within(win.window.contentView, text); };
  NSArray* asPc = @[ @"account", @"--server", srv, @"--token-file", @"pc.token", @"--device-key", @"pc.key", @"--device-name", @"Irodai gép", @"--seconds", @"1" ];
  [win openPane:kComputersPane];

  // the yes comes from the computer that has one; another device of the account gets it from here
  ended(cli(@"approve.log", [asPc arrayByAddingObjectsFromArray:@[ @"--approve", [NSString stringWithFormat:@"%@:jelszo-12345", S(macComputerId())] ]]));
  check(wait(5, ^{ return !says(@"jóváhagyásra vár"); }), "approved there: the notice is gone here at once");
  ended(cli(@"phone.log", @[ @"account", @"--server", srv, @"--login", @"anna:jelszo-12345", @"--device-key", @"phone.key", @"--device-name", @"Béla telefonja", @"--token-file", @"phone.token", @"--seconds", @"1" ]));
  check(wait(5, ^{ return says(@"Új eszköz lépett be a fiókodba, és jóváhagyásra vár: Béla telefonja") && named(view(@"computersPane"), @"Engedélyezés"); }), "a new sign-in elsewhere: said above the computers, with what settles it");
  shot(win, @"elo-4-uj-eszkoz");
  answer(@[ @"rossz-jelszo-1" ]);
  answer(@[ @"jelszo-12345" ]);
  sheet = @"elo-5-engedelyezed";
  [named(view(@"computersPane"), @"Engedélyezés") performClick:nil];
  check(wait(5, ^{ return !says(@"jóváhagyásra vár"); }) && [asked containsString:@"Hibás jelszó"], "allowed here: a wrong password is asked for again, the right one does it");
  [win profile];
  check(times(view(@"devices"), @"Jóváhagyva") == 3 && says(@"Béla telefonja") && says(@"Irodai gép"), "the profile lists the account's three devices, all approved now");
  shot(win, @"elo-6-eszkozok");
  answer(@[ @"jelszo-12345" ]);
  [described(view(@"devices"), @"Eltávolítás…: Béla telefonja") performClick:nil];
  check(wait(5, ^{ return !within(view(@"devices"), @"Béla telefonja"); }) && [asked containsString:@"Azonnal kijelentkezik"], "taken off: gone from the list");

  // the authenticator app: its key read from the picture, a wrong code first
  NSString* uri = nil;
  answers.push_back([&uri](NSAlert* a) { uri = scanned(a.accessoryView); return @[ @"000000" ]; });
  answers.push_back([&uri](NSAlert* a) { return [scanned(a.accessoryView) isEqualToString:uri] ? @[ codeOf(uri, -1) ] : nil; });
  sheet = @"elo-7-hitelesito-kod";
  check(pick([win securityMenu], @"Hitelesítő kód bekapcsolása…"), "(the menu has it)");
  check(wait(10, ^{ return says(@"hitelesítő kód: be"); }) && [uri hasPrefix:@"otpauth://totp/"] && [asked containsString:@"Hibás kód"],
        "the authenticator: the picture can be scanned, a wrong code is asked for again with the same key, the right one turns it on");
  answers.push_back([&uri](NSAlert*) { return @[ @"jelszo-12345", codeOf(uri) ]; });
  check(pick([win securityMenu], @"Hitelesítő kód kikapcsolása…") && wait(10, ^{ return says(@"hitelesítő kód: ki"); }), "… and off again, with the password and a code");

  // a sharing of this Mac's (no picture is taken): in the permanent room, with an invitation that can be typed
  [win openPane:kSharePane];
  [described(view(@"shareChoices"), @"Képernyőmegosztás.") performClick:nil];
  ((NSSwitch*)view(@"permanent")).state = NSControlStateValueOn;
  [win share];
  check(wait(10, ^{ return ((NSButton*)view(@"inviteButton")).enabled; }) && !view(@"deleteRoomButton").hidden, "sharing in the permanent room: it can be given up right there");
  NSString* code = ((NSTextField*)view(@"roomCode")).stringValue;
  pick([win inviteChoices], @"Beírható kóddal is (link nélkül, például telefonon bediktálva)");
  answer(@[]);
  sheet = @"elo-8-meghivo-kodja";
  check(pick([win inviteChoices].itemArray[1].submenu, @"1 óráig"), "(the invitation's menu has it)");
  __block NSString* pass = nil;
  check(wait(10, ^{
          NSRange at = [asked rangeOfString:@"[a-z2-9]{5}-[a-z2-9]{5}" options:NSRegularExpressionSearch];
          if (at.length) pass = [asked substringWithRange:at];
          return (bool)pass;
        }) && [asked containsString:@"Most látod utoljára"], "an invitation with a code to type: shown once, as it is told on");
  check(wait(10, ^{ return [[win inviteChoices].itemArray.lastObject.title containsString:@"beírható kóddal is"]; }), "… and listed as such"); // (the list comes by itself)
  NSTask* guest = cli(@"guest.log", @[ @"view", @"--server", srv, @"--code", [pass ?: @"" stringByReplacingOccurrencesOfString:@"-" withString:@""], @"--name", @"Vendég Vera", @"--seconds", @"20" ]);
  check(wait(15, ^{ return within(view(@"viewersGroup"), @"Vendég Vera"); }), "with that code alone, and no account: the guest is in");
  shot(win, @"elo-9-megosztas");
  answer(@[]);
  [named(view(@"host"), @"Állandó szoba törlése…") performClick:nil];
  check(wait(10, ^{ return says(@"A szobát törölték, ezért a megosztás véget ért."); }) && [asked containsString:code], "the permanent room given up from there: the sharing is over, and says why");
  check(wait(5, ^{ return [logOf(@"guest.log") containsString:@"\"reason\":\"deleted\""]; }), "… the guest hears it too");
  [guest terminate];
  check(![NSUserDefaults.standardUserDefaults dictionaryForKey:@"permanentRoomCode"], "… and this Mac does not want it back");

  // somebody else's room, by a typed code: from Szobák, and – without an account – at the gate
  cli(@"host.log", @[ @"host", @"--server", srv, @"--account-token-file", @"pc.token", @"--device-key", @"pc.key", @"--kind", @"screen", @"--pattern", @"--invite", @"600:5:5::short", @"--seconds", @"60" ]);
  check(wait(10, ^{ return (bool)after(@"host.log", @"PASS").length; }), "(a room with such an invitation)");
  NSString* typed = S(home::passText(U(after(@"host.log", @"PASS"))));
  [win openPane:kRoomsPane];
  ((NSTextField*)view(@"code")).stringValue = [typed uppercaseString];
  [named(view(@"roomsPane"), @"Belépés") performClick:nil];
  check(wait(15, ^{ return [[win valueForKey:@"picture"] boolValue]; }) && [win.window.title isEqualToString:@"Ideiglenes nézés"], "a code told on the phone, typed under Szobák: the picture is here");
  shot(win, @"elo-10-ideiglenes");
  check(![[NSUserDefaults.standardUserDefaults persistentDomainForName:NSProcessInfo.processInfo.processName].description containsString:after(@"host.log", @"PASS")], "… and the code is written down nowhere");
  [win endSession];
  [win show:view(@"home")];
  gAccountEngine->account(Json::object().set("t", "account-logout"));
  check(wait(10, ^{ return (bool)view(@"tabs").hidden; }), "(signed out)");
  ((NSTextField*)view(@"guestLink")).stringValue = typed;
  [win watchAsGuest];
  check(wait(15, ^{ return [[win valueForKey:@"picture"] boolValue]; }) && [[win valueForKey:@"guest"] boolValue], "… and at the gate, without an account: the same, as a guest");
  [win endSession];
  [win show:view(@"home")];
  fillForm(win, 1, @"anna", @"jelszo-12345");
  check(wait(10, ^{ return !view(@"tabs").hidden; }), "(signed in again)");

  // the password: the others are out, this Mac stays in – with a sign-in of its own
  NSString* before = loadPassword(@"account-token");
  answer(@[ @"jelszo-12345", @"uj-jelszo-67890", @"mas-jelszo-67890" ]);
  answer(@[ @"jelszo-12345", @"uj-jelszo-67890", @"uj-jelszo-67890" ]);
  answer(@[]);
  sheet = @"elo-11-jelszo";
  check(pick([win securityMenu], @"Jelszó módosítása…") && wait(10, ^{ return [asked containsString:@"Új jelszavad van"]; }), "another password, typed twice the same: it is that now");
  check(loadPassword(@"account-token").length > 20 && ![loadPassword(@"account-token") isEqualToString:before] && !view(@"tabs").hidden, "… this Mac stays signed in, with a new sign-in kept");
  ended(cli(@"pc-out.log", asPc));
  check([logOf(@"pc-out.log") containsString:@"ACCOUNT - expired"], "… the other computer has to sign in again");
  answer(@[ @"uj-jelszo-67890" ]);
  check(pick([win securityMenu], @"Kijelentkezés minden eszközön…") && wait(10, ^{ return (bool)view(@"tabs").hidden; }) && says(@"mindenhol kijelentkeztél") && !loadPassword(@"account-token").length,
        "signed out everywhere: here too, and nothing is kept");
}

/** On a real server: the account "anna" (jelszo-12345) is there, and its computer shares ROOM (code.key), remote control. */
static void live(const std::string& server, const std::string& room) {
  NSString* own = NSProcessInfo.processInfo.processName; // (its settings are kept, as the app's are – and taken away again)
  [NSUserDefaults.standardUserDefaults removePersistentDomainForName:own];
  NSString* dir = standInKeychain();
  savePassword(@"próba", nil, @"x");
  __block bool cameIn = false;
  dispatch_async(dispatch_get_main_queue(), ^{
    cameIn = true;
  });
  check([loadPassword(@"x") isEqualToString:@"próba"], "(the keychain's stand-in works)");
  check(!cameIn, "no event comes in while the keychain is read");
  savePassword(@"", nil, @"x");

  // this Mac's own key: a keychain that cannot be read for the moment does not cost it (what is paired with it would be lost)
  savePassword(S(base64Encode(X25519::generate().secret.data(), 32)), nil, @"device-key");
  NSString *locked = [dir stringByAppendingPathComponent:@"locked"], *key = loadPassword(@"device-key");
  [NSData.data writeToFile:locked atomically:YES];
  const std::string stranger = macComputerId();
  const bool said = gDeviceNotKept;
  [NSFileManager.defaultManager removeItemAtPath:locked error:nil];
  const std::string me = macComputerId();
  check(said && !gDeviceNotKept && me != stranger && macComputerId() == me && [loadPassword(@"device-key") isEqualToString:key],
        "a locked keychain: this Mac's key is not written over, and is this Mac's again once it can be read");

  setenv("SS_SERVER", server.c_str(), 1);
  SSWin* win = [[SSWin alloc] initFrom:nil watch:NO];
  seen = win.window.contentView;
  auto view = [win](NSString* name) { return (NSView*)[win valueForKey:name]; };
  auto says = [win](NSString* text) { return within(win.window.contentView, text); };
  auto form = [win](int tab, NSString* user, NSString* pw) { fillForm(win, tab, user, pw); };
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
  check(says(@"még jóváhagyásra vár") && !named(view(@"computersPane"), @"Engedélyezés"), "… with the password alone: this Mac waits for a yes, which is not given here");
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

  // files: one from there to here, one from here to there – each only under its name once all of it is here and its sum fits
  NSFileManager* fm = NSFileManager.defaultManager;
  NSString *shared = [@(getenv("SS_DIR")) stringByAppendingPathComponent:@"kozos"], *mine = S(standInUsual()[0].path);
  NSData* big = [fm contentsAtPath:[shared stringByAppendingPathComponent:@"Nyári képek.zip"]];
  check(wait(10, ^{ return within(view(@"panelView"), @"Másolhatsz"); }) && big.length > 1000000, "files: its owner allows a folder, the panel says so");
  [win showFiles:nil];
  SSFilesWindow* files = [win valueForKey:@"files"];
  auto rowOf = [&](bool there, const char* name) {
    const std::vector<filepanel::Row>& rows = files.panel.side(there).rows;
    const auto at = std::find_if(rows.begin(), rows.end(), [&](const filepanel::Row& r) { return r.name == name; });
    return at == rows.end() ? -1 : int(at - rows.begin());
  };
  auto table = [&](bool there) {
    return (NSTableView*)[[files valueForKey:there ? @"far" : @"here"] valueForKey:@"table"];
  };
  const bool offered = wait(10, ^{ return rowOf(true, "Közös") >= 0; });
  seen = files.window.contentView; // (a failed check tells what is in there)
  check(offered && rowOf(true, "Csak innen") >= 0 && files.panel.side(false).path == U(mine), "its folders are offered; on this side the downloads (the test's own)");
  check(within(files.window.contentView, @"Irodai gép") && within(files.window.contentView, S(macComputerName())), "both computers are named");
  auto openThere = [&](const char* name) {
    [table(true) selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(rowOf(true, name))] byExtendingSelection:NO];
    [[files valueForKey:@"far"] performSelector:@selector(openChosen)]; // (as Return does)
  };
  openThere("Csak innen");
  check(wait(10, ^{ return files.panel.side(true).place.length() && !files.panel.side(true).loading; }) && !files.panel.cannot(true).empty(), "one of them only to be copied from: nothing can be put there, and it says so");
  [[files valueForKey:@"far"] performSelector:@selector(goUp)];
  check(wait(10, ^{ return rowOf(true, "Közös") >= 0; }), "(back to its folders)");
  openThere("Közös");
  check(wait(10, ^{ return rowOf(true, "Nyári képek.zip") >= 0; }) && files.panel.cannot(true).empty(), "the other one, both ways: what is in it");
  auto copy = [&](bool toThere, const char* name) {
    [table(!toThere) selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(rowOf(!toThere, name))] byExtendingSelection:NO];
    [NSNotificationCenter.defaultCenter postNotificationName:NSTableViewSelectionDidChangeNotification object:table(!toThere)];
    [named(files.window.contentView, S(filepanel::Panel::copyLabel(toThere))) performClick:nil];
  };
  copy(false, "Nyári képek.zip");
  NSString* here = [mine stringByAppendingPathComponent:@"Nyári képek.zip"];
  check(wait(20, ^{ return [[fm contentsAtPath:here] isEqualToData:big]; }) && [big isEqualToData:[fm contentsAtPath:[shared stringByAppendingPathComponent:@"Nyári képek.zip"]]], "copied here: byte for byte, and still there");
  check(wait(10, ^{ return within(files.window.contentView, @"Kész, ellenőrizve"); }) && [win filesRunning] == 0, "… the window says it is done and checked");
  [@"tőlem, neked\n" writeToFile:[mine stringByAppendingPathComponent:@"levél.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
  [[files valueForKey:@"here"] performSelector:@selector(refresh)];
  check(wait(10, ^{ return rowOf(false, "levél.txt") >= 0; }), "a new file on this side: there once it is refreshed");
  copy(true, "levél.txt");
  check(wait(20, ^{ return [[NSString stringWithContentsOfFile:[shared stringByAppendingPathComponent:@"levél.txt"] encoding:NSUTF8StringEncoding error:nil] isEqualToString:@"tőlem, neked\n"]; }), "copied there, too");
  check(wait(10, ^{ return rowOf(true, "levél.txt") >= 0; }), "… and is in that folder's list by itself");
  runFor(0.3);
  draw(files.window.contentView, @"elo-3b-fajlok");
  seen = win.window.contentView;

  // one clipboard for the two, while the other computer is driven from here (this Mac's is the test's own, that one's made up)
  auto board = StandInPasteboard.generalPasteboard;
  auto there = [](NSString* json) { // (what its user does there)
    const int f = open([@(getenv("SS_DIR")) stringByAppendingPathComponent:@"pc.in"].fileSystemRepresentation, O_WRONLY | O_NONBLOCK);
    NSData* line = [[json stringByAppendingString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
    check(f >= 0 && write(f, line.bytes, line.length) == ssize_t(line.length), "(told to the other computer)");
    if (f >= 0) close(f);
  };
  auto realPath = [](NSString* path) { return @(realpath(path.fileSystemRepresentation, nullptr) ?: ""); };
  auto pastes = [] { return int([logOf(@"pc.log") componentsSeparatedByString:@"\nPASTED "].count) - 1; };
  auto pasted = [&](NSString* text) { return [[logOf(@"pc.log") componentsSeparatedByString:@"\nPASTED "].lastObject containsString:text]; };
  auto copyHere = [&](NSString* text) {
    [board clearContents];
    [board setString:text forType:NSPasteboardTypeString];
  };
  NSView *panelView = view(@"panelView"), *note = view(@"note");
  const std::vector<int> paste = {227, 25}; // (⌘V)
  copyHere(@"ezt még előtte másoltam ide");
  check(wait(10, ^{ return within(panelView, @"Közös") && within(panelView, @"Amit az egyik gépen másolsz"); }), "one clipboard for the two: the panel says so");
  check(pastes() == 0 && copied().length, "(nothing has gone there by itself)");
  [win driveIt];
  [win press:paste];
  check(wait(10, ^{ return pastes() == 1; }) && pasted(@"ezt még előtte másoltam ide"), "driven: ⌘V there pastes what was copied here before");
  check(wait(5, ^{ return within(note, @"Beillesztve ide: Irodai gép") && within(note, @"Innen: ez a Mac"); }), "… said where from and where to");
  check([logOf(@"pc.log") containsString:@"\"key\":224"] && ![logOf(@"pc.log") containsString:@"\"key\":227"], "… it got its own Ctrl for our ⌘");
  there(@"{\"board\":{\"text\":\"ott másoltam: ékezet és 😀\"}}");
  check(wait(10, ^{ return [copied() isEqualToString:@"ott másoltam: ékezet és 😀"]; }), "copied there: it is on this Mac's clipboard");
  check(wait(5, ^{ return within(note, @"Másolva innen: Irodai gép"); }), "… and it is said where from");
  [win press:paste];
  check(wait(10, ^{ return pastes() == 2; }) && pasted(@"ott másoltam"), "… and is still theirs, too: pasted there it is the same");

  // files copied there: into a folder chosen here – and by themselves, for ⌘V in the Finder, once this Mac is driven again
  NSString *photos = [shared stringByAppendingPathComponent:@"Nyári képek.zip"], *desk = S(standInUsual()[1].path);
  there([NSString stringWithFormat:@"{\"board\":{\"files\":[\"%@\"]}}", realPath(photos)]);
  check(wait(10, ^{ return named(note, @"Mentés ide…") && named(panelView, @"1 fájl mentése ide…"); }), "a file copied there: it can be saved here");
  standInChosen = desk;
  [named(note, @"Mentés ide…") performClick:nil];
  check(wait(20, ^{ return [[fm contentsAtPath:[desk stringByAppendingPathComponent:@"Nyári képek.zip"]] isEqualToData:big]; }), "… into the folder that is chosen, byte for byte");
  [win stopCapture:panel::Stop::Button];
  __block NSURL* fetched = nil;
  check(wait(20, ^{
          fetched = [board readObjectsForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}].firstObject;
          return (bool)fetched;
        }) && [fetched.lastPathComponent.precomposedStringWithCanonicalMapping isEqualToString:@"Nyári képek.zip"] && [[fm contentsAtPath:fetched.path] isEqualToData:big] && [fetched.path containsString:standInNotes()],
        "back at this Mac: the file itself is on its clipboard, too");
  check(wait(5, ^{ return within(note, @"Itt is beillesztheted (⌘V)"); }), "… and it is said");

  // files copied here: ⌘V there copies them into the folder that is in front
  NSString* letter = [mine stringByAppendingPathComponent:@"levél.txt"];
  [board clearContents];
  [board writeObjects:@[ [NSURL fileURLWithPath:letter] ]];
  [win driveIt];
  [win press:paste];
  check(wait(10, ^{ return within(note, @"Nyiss meg ott egy mappát"); }) && pastes() == 2, "no folder is open there: nothing is pasted, and it says what to do");
  [fm createDirectoryAtPath:[shared stringByAppendingPathComponent:@"Ide"] withIntermediateDirectories:YES attributes:nil error:nil];
  there([NSString stringWithFormat:@"{\"front\":\"%@\"}", realPath([shared stringByAppendingPathComponent:@"Ide"])]);
  runFor(0.3);
  [win press:paste];
  check(wait(20, ^{ return [[NSString stringWithContentsOfFile:[shared stringByAppendingPathComponent:@"Ide/levél.txt"] encoding:NSUTF8StringEncoding error:nil] isEqualToString:@"tőlem, neked\n"]; }), "a folder in front there: the file is in it");
  check(wait(5, ^{ return within(note, @"Másolás ide: Irodai gép, Ide"); }) && pastes() == 2, "… said where to; its apps get no paste of their own");

  // kept apart: with this Mac's switch, and by the other computer's owner
  [switched(panelView, @"Közös vágólap") performClick:nil];
  copyHere(@"ez itt marad");
  there(@"{\"board\":{\"text\":\"ez ott marad\"}}");
  [win press:paste];
  check(wait(10, ^{ return pastes() == 3 && within(panelView, @"Ezen a gépen kikapcsoltad"); }) && pasted(@"ez ott marad") && [copied() isEqualToString:@"ez itt marad"], "switched off here: each has its own, and a paste there is that computer's");
  [switched(panelView, @"Közös vágólap") performClick:nil];
  check(wait(5, ^{ return [win panelInput].clip == "on"; }), "on again: the two agree on it once more");
  copyHere(@"ez már átmehet");
  [win press:paste];
  check(wait(10, ^{ return pastes() == 4; }) && pasted(@"ez már átmehet"), "… and what is copied here can be pasted there");
  there([NSString stringWithFormat:@"{\"policy\":{\"files\":true,\"clipboard\":false,\"places\":[{\"id\":\"k\",\"name\":\"Közös\",\"path\":\"%@\",\"read\":true,\"write\":true}]}}", realPath(shared)]);
  check(wait(10, ^{ return within(panelView, @"A másik gép gazdája kapcsolhatja be"); }), "its owner keeps it apart: seen here at once");
  copyHere(@"ez sem megy át");
  [win press:paste];
  check(wait(10, ^{ return pastes() == 5; }) && !pasted(@"ez sem megy át"), "… and nothing of this Mac's clipboard goes there");
  [win stopCapture:panel::Stop::Button];
  shot(win, @"elo-3c-vagolap");

  // the same computer only watched: the picture comes, control is not even asked for – and can be, from inside
  [named(view(@"panelView"), @"Kilépés a szobából") performClick:nil];
  check(![win valueForKey:@"files"], "out of the room: its files window goes with it");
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

  form(1, @"anna", @"jelszo-12345");
  check(wait(10, ^{ return !view(@"tabs").hidden; }), "signed in again");
  security(win, server);
  [win endSession];
  for (NSTask* t in others) [t terminate];
  gAccountEngine.reset();
  [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
  [NSUserDefaults.standardUserDefaults removePersistentDomainForName:own];
}

/* ---- a restart of the account's other computer, asked for in the app, on a real server (mac_start_session.sh): that one is
        ended in the middle and started again, as its system would */

static NSString* computersLog() { // (all of its starts)
  NSMutableString* all = [NSMutableString string];
  for (int n = 1; n < 10; n++) [all appendString:logOf([NSString stringWithFormat:@"pc%d.log", n])];
  return all;
}
/** Whether its connections went down and up again since this was made (a moment that a look now and then can miss). */
static std::string* openOnes() {
  std::string* all = new std::string; // (the test's own, to its end)
  [NSNotificationCenter.defaultCenter addObserverForName:kFilesTold object:nil queue:nil usingBlock:^(NSNotification*) {
    if (gFilesTold["type"].str("") == "power" && gFilesTold["what"].str("") == "of") *all += !gFilesTold["open"].b(false) ? '-' : gFilesTold["can"].b(false) ? '+' : '.';
  }];
  return all;
}
static int counted(NSString* line) { return int([[@"\n" stringByAppendingString:computersLog()] componentsSeparatedByString:[@"\n" stringByAppendingString:line]].count) - 1; }

static void restarts(const std::string& server, const std::string& room) {
  NSString* own = NSProcessInfo.processInfo.processName;
  [NSUserDefaults.standardUserDefaults removePersistentDomainForName:own];
  NSString* dir = standInKeychain();
  setenv("SS_SERVER", server.c_str(), 1);
  power::standInQuietReal = true;
  SSWin* win = [[SSWin alloc] initFrom:nil watch:NO];
  SSApp* app = [SSApp new]; // (only holds the windows here)
  [app setValue:[NSMutableArray arrayWithObject:win] forKey:@"windows"];
  NSApp.delegate = app;
  seen = win.window.contentView;
  auto view = [win](NSString* name) { return (NSView*)[win valueForKey:name]; };
  auto picture = [win] { return [[win valueForKey:@"picture"] boolValue]; };
  NSView *panelView = view(@"panelView"), *note = view(@"note");
  NSTextField* instead = (NSTextField*)view(@"overlayText");

  fillForm(win, 1, @"anna", @"jelszo-12345");
  check(wait(10, ^{ return named(view(@"computersPane"), @"Irányítás").enabled; }), "signed in: the account's Windows computer is there");
  const home::Computer pc = home::computers(gAccount)[0].own ? home::computers(gAccount)[1] : home::computers(gAccount)[0];
  [win watch:room];
  [win setValue:@YES forKey:@"pairWhenIn"];
  check(wait(20, ^{ return picture(); }) && wait(5, ^{ return named(panelView, @"Indítás és BIOS…") != nil; }), "paired with it once: its picture, and „Indítás és BIOS” in the panel");

  // what it says of itself: looked up there when this is pressed, and only then
  [named(panelView, @"Indítás és BIOS…") performClick:nil];
  SSStartWindow* start = [gStarts windowOf:pc.id];
  NSView* inStart = start.window.contentView;
  seen = inStart;
  check(start && wait(10, ^{ return within(inStart, @"Kapcsolódva. Az asztala elérhető."); }) && power::standInQuiet.empty(), "its window, over the connection that is there");
  const int looked = counted(@"LOOKED");
  check(wait(5, ^{ return named(inStart, @"Kompatibilitás ellenőrzése").enabled; }), "it can be looked at");
  [named(inStart, @"Kompatibilitás ellenőrzése") performClick:nil];
  check(wait(10, ^{ return counted(@"LOOKED") == looked + 1 && within(inStart, @"Utolsó ellenőrzés: ma"); }) && within(inStart, @"Gep 1") && within(inStart, @"05. 12."), "… what it found out about itself, and when");
  check(within(inStart, @"Ezen a gépen a Windows indulása előtti kép és vezérlés nem érhető el a Zeyluból.") && !named(inStart, @"BIOS megnyitása távolról").enabled, "… its BIOS cannot be seen from here: said first, and nothing pretends it can");
  draw(inStart, @"elo-5-inditas");

  // a restart: asked first; the window with its desktop stays, and its picture comes back into it
  asked = @"";
  [named(inStart, @"Újraindítás és visszakapcsolódás") performClick:nil];
  runFor(0.5);
  check([asked containsString:@"Mentsd el a gépen a nyitott munkáidat"] && counted(@"RESTART") == 0, "Mégse: nothing is asked of it");
  answer(@[]);
  [named(inStart, @"Újraindítás és visszakapcsolódás") performClick:nil];
  seen = win.window.contentView;
  check(wait(10, ^{ return counted(@"RESTART windows") == 1; }), "yes: it is asked to start again");
  check(wait(10, ^{ return within(note, @"A gép újraindul"); }) && picture(), "… it took it: said over its picture");
  check(wait(20, ^{ return !picture() && [instead.stringValue containsString:@"A kapcsolat az újraindítással megszűnt"]; }) && view(@"viewer").superview && !named(panelView, @"Párosítás a géppel"),
        "its program has ended: why there is no picture, in its place; the window stays, and nobody has to pair again");
  check(wait(5, ^{ return !home::computerSharing(gAccount, codeOnly(room)) && within(panelView, @"Irodai gép") && named(panelView, @"Indítás és BIOS…"); }), "… it is still said which one it is, and its steps can be opened");
  [win.window layoutIfNeeded];
  runFor(0.3);
  shot(win, @"elo-6-ujraindul");
  check(wait(40, ^{ return picture(); }), "it is back: its picture, in the same window, by itself");
  check(wait(5, ^{ return within(note, @"A gép újraindult"); }), "… and it is said");
  check(counted(@"RESTART") == 1 && counted(@"ROOM ") == 2 && [win computer] == pc.id, "it was asked once, and has the room it had");
  check(wait(5, ^{ return within(inStart, @"Megérkezett az első friss kép") && within(inStart, @"Kép nélkül:"); }), "its steps, with how long there was no picture");
  draw(inStart, @"elo-7-visszatert");
  check(wait(10, ^{ return named(panelView, @"Irányítás kérése") || named(panelView, @"Távoli gép irányítása") || named(panelView, @"Irányítás folytatása"); }), "… and it can be controlled again");

  // the same without its desktop: a connection of its own, that takes no picture – and its firmware's menu, with somebody at it
  const std::string* open = openOnes();
  [win endSession];
  [win show:view(@"home")];
  seen = inStart;
  check(wait(10, ^{ return open->find('-') != std::string::npos && open->find('+', open->find('-')) != std::string::npos; }) && power::standInQuiet.size() == 1 && within(inStart, @"Kapcsolódva."),
        "out of its room: that connection ends, and the window gets one of its own");
  check(wait(10, ^{ return [computersLog() containsString:@"\"quiet\":true"]; }), "… which that computer knows to need no picture");
  answers.push_back([](NSAlert* a) {
    [(NSButton*)a.accessoryView setState:NSControlStateValueOn]; // (somebody is at it)
    return @[];
  });
  asked = @"";
  check(wait(5, ^{ return named(inStart, @"Újraindítás az UEFI-be – helyi kezeléssel").enabled; }), "its firmware's menu: only with somebody at it");
  [named(inStart, @"Újraindítás az UEFI-be – helyi kezeléssel") performClick:nil];
  check([asked containsString:@"A Windows leállásakor megszűnik a távoli kép. A BIOS-ból a PC-nél tudsz kilépni."], "… which is said before");
  check(wait(10, ^{ return counted(@"RESTART firmware") == 1; }) && wait(20, ^{ return within(inStart, @"A kapcsolat megszűnt. A BIOS-ból a PC-nél tudsz kilépni."); }), "it goes: what is known, and nothing that is not");
  check(wait(40, ^{ return named(inStart, @"Asztal megnyitása") != nil; }), "it is back: its desktop can be opened from here");
  check(!view(@"viewer").superview, "(no window took it by itself)");
  [named(inStart, @"Asztal megnyitása") performClick:nil];
  seen = win.window.contentView;
  check(wait(20, ^{ return picture(); }) && counted(@"RESTART") == 2, "… and is: once more its picture, no second request");
  check(wait(5, ^{ return power::standInQuiet.empty(); }), "one connection with it is enough");
  [start close];
  [win endSession];
  NSApp.delegate = nil;
  gStarts = nil;
  gAccountEngine.reset();
  [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
  [NSUserDefaults.standardUserDefaults removePersistentDomainForName:own];
}

int main(int argc, char** argv) {
  @autoreleasepool {
    netInit(); // (as main does: a closed pipe is an error, not a signal. The keychain tool's stand-in ends unread)
    failInWords();
    const std::string what = argc > 3 ? argv[1] : "";
    const bool onServer = what == "--live" || what == "--live-start";
    if (argc > (onServer ? 4 : 1)) folder = @(argv[onServer ? 4 : 1]);
    NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
    NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    NSApp.applicationIconImage = [[NSImage alloc] initWithContentsOfFile:@SS_ICON]; // (this test is no bundle: the app's icon, for the pictures)
    const IMP nothing = imp_implementationWithBlock(^(id, void*, void*) {});
    method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(makeKeyAndOrderFront:)), nothing);
    answerQuestions();
    method_setImplementation(class_getInstanceMethod(object_getClass(NSWorkspace.sharedWorkspace), @selector(openURL:)), imp_implementationWithBlock(^BOOL(id, NSURL* u) {
                               opened = u;
                               return YES;
                             }));
    if (onServer) {
      (what == "--live" ? live : restarts)(argv[2], argv[3]);
      printf("%s\n", failures ? "FAILED" : "all passed");
      return failures ? 1 : 0;
    }
    setenv("SS_SERVER", "http://127.0.0.1:1", 1); // (nobody is there)
    keepSettingsHere();
    [NSUserDefaults.standardUserDefaults registerDefaults:@{@"chatOpen" : @NO}];
    __block bool quit = false;
    method_setImplementation(class_getInstanceMethod(NSApplication.class, @selector(terminate:)), imp_implementationWithBlock(^(id, id) { quit = true; }));

    /* ---- the gate */

    SSWin* win = [[SSWin alloc] initFrom:nil watch:NO];
    seen = win.window.contentView;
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
    check(more.itemArray.count == 5 && [more.itemArray[0].title isEqualToString:@"Indítás és BIOS…"] && [more.itemArray[2].title isEqualToString:@"Megnyitás teljes képernyőn"] && more.itemArray[2].state == NSControlStateValueOff &&
              [more.itemArray[4].title isEqualToString:@"Eltávolítás a fiókból…"], "the dots: its start and its BIOS, over the whole screen, and out of the account");
    check([[win menuOf:home::computers(gAccount)[3]].itemArray[0].title isEqualToString:@"Indítás és BIOS…"], "… one that is off as well: it may be woken");
    home::Computer otherMac = pc;
    otherMac.os = "mac";
    check([win menuOf:otherMac].itemArray.count == 3 && ![[win menuOf:otherMac].itemArray[0].title containsString:@"BIOS"], "… another Mac has nothing of the kind");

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
    check(view(@"notice").hidden && view(@"devicesTitle").hidden, "a server from before the devices: nothing is said of them");

    /* ---- the account's devices, its security, what this Mac lets in */

    settingsHere = true;
    auto household = [&](const char* mac, const char* more, bool code) { // (this Mac approved or not; other devices; an authenticator)
      account((std::string("{\"type\":\"account\",\"user\":\"anna\",\"computer\":\"mac\",\"device\":\"mac\",\"passkeys\":[],\"totp\":") + (code ? "true" : "false") + ",\"devices\":["
               "{\"id\":\"mac\",\"name\":\"Anna MacBookja\",\"os\":\"mac\",\"added\":1798000000000,\"seen\":1798600000000,\"approved\":" + mac + "}" + more + "],"
               "\"computers\":[{\"id\":\"mac\",\"name\":\"Anna MacBookja\",\"os\":\"mac\",\"online\":true,\"rooms\":[]},"
               "{\"id\":\"pc\",\"name\":\"ANNA-PC\",\"os\":\"windows\",\"online\":true,\"room\":\"abc123\",\"kind\":\"gaming\",\"always\":true,\"own\":true,\"approved\":true,\"rooms\":[{\"code\":\"abc123\",\"kind\":\"gaming\"}]}],"
               "\"rooms\":[{\"code\":\"mmm777\",\"kind\":\"screen\",\"permanent\":true,\"sharing\":false,\"live\":false,\"computer\":null}]}").c_str());
    };
    const char* pcYes = ",{\"id\":\"pc\",\"name\":\"ANNA-PC\",\"os\":\"windows\",\"added\":1797000000000,\"seen\":1798600000000,\"approved\":true}";
    const char* phoneAsks = ",{\"id\":\"pc\",\"name\":\"ANNA-PC\",\"os\":\"windows\",\"added\":1797000000000,\"seen\":1798600000000,\"approved\":true}"
                            ",{\"id\":\"tel\",\"name\":\"Anna telefonja\",\"os\":\"web\",\"added\":1798590000000,\"seen\":1798600000000,\"approved\":false}";
    household("false", "", false);
    check(says(@"még nincs jóváhagyott eszköz") && named(view(@"notice"), @"Hitelesítő kód bekapcsolása…"), "no approved device at all: what makes this one the first is right there");
    shot(win, @"mac-20-nincs-jovahagyott");
    household("false", pcYes, false);
    check(says(@"még jóváhagyásra vár") && !named(view(@"notice"), @"Engedélyezés"), "this Mac waits: said, with where the yes is given");
    shot(win, @"mac-21-jovahagyasra-var");
    household("true", phoneAsks, true);
    check(within(view(@"notice"), @"Anna telefonja") && named(view(@"notice"), @"Engedélyezés") && named(view(@"notice"), @"Eltávolítás…"), "another device waits: allowed or taken off right there");
    shot(win, @"mac-22-uj-eszkoz");

    standInLogin = SMAppServiceStatusEnabled;
    setHere(kAgentPaired, @{@"kulcs-1" : @"Béla telefonja", @"kulcs-2" : @"Nappali PC"});
    [win profile];
    check(((NSSwitch*)view(@"ownSwitch")).state == NSControlStateValueOff && ((NSSwitch*)view(@"controlSwitch")).state == NSControlStateValueOn &&
              within(view(@"alwaysNote"), @"Csak azok az eszközök érik el, amelyeket ezzel a Mackel párosítottál."),
          "always available from before: the account's devices do not come in until that is turned on");
    check(says(@"Anna telefonja") && says(@"Böngésző · Jóváhagyásra vár") && within(view(@"paired"), @"Béla telefonja") && within(view(@"paired"), @"Nappali PC") && !says(@"Egyik sincs még beállítva"), "the profile: the devices, and what is paired with this Mac");
    shot(win, @"mac-23-profil-eszkozok");
    NSScrollView* scroller = win.window.contentView.subviews.firstObject.enclosingScrollView;
    for (NSView* v = view(@"accWho"); v && !scroller; v = v.superview) scroller = v.enclosingScrollView;
    const CGFloat room = win.window.screen ? NSHeight(win.window.screen.visibleFrame) : NSHeight(NSScreen.mainScreen.visibleFrame);
    check(scroller && NSHeight(win.window.frame) <= room, "however long the lists: the window fits on the screen");
    [scroller.contentView scrollToPoint:NSMakePoint(0, NSHeight(scroller.documentView.frame) - NSHeight(scroller.contentView.bounds))];
    [scroller reflectScrolledClipView:scroller.contentView];
    shot(win, @"mac-24-profil-lent");

    auto flip = [&](NSString* name) {
      NSSwitch* s = (NSSwitch*)view(name);
      s.state = s.state == NSControlStateValueOn ? NSControlStateValueOff : NSControlStateValueOn;
      [NSApp sendAction:s.action to:s.target from:s];
    };
    flip(@"ownSwitch"); // (asked, and Mégse)
    check([asked containsString:@"párosítás nélkül"] && [asked containsString:@"a szerver mondja meg"] && ((NSSwitch*)view(@"ownSwitch")).state == NSControlStateValueOff && !ownDevicesComeIn(),
          "letting the account's own devices in: what changes in trust is said first; without a yes it stays off");
    answer(@[]);
    sheet = @"mac-25-parositas-nelkul";
    flip(@"ownSwitch");
    check(ownDevicesComeIn() && within(view(@"alwaysNote"), @"A fiókodban jóváhagyott eszközeid párosítás nélkül érik el"), "… with it: on");
    flip(@"ownSwitch");
    check(!ownDevicesComeIn(), "… and off again at once, without a question");
    flip(@"controlSwitch");
    check(!agentControlOn() && ((NSSwitch*)view(@"controlSwitch")).state == NSControlStateValueOff, "this Mac only to be watched");
    flip(@"controlSwitch");
    flip(@"viewSwitch");
    check(!agentViewOn() && agentControlOn() && !((NSSwitch*)view(@"controlSwitch")).enabled && ((NSSwitch*)view(@"controlSwitch")).state == NSControlStateValueOff, "not even to be watched: then nobody drives it either – what was chosen for that is kept");
    flip(@"viewSwitch");
    check(agentViewOn() && ((NSSwitch*)view(@"controlSwitch")).enabled && ((NSSwitch*)view(@"controlSwitch")).state == NSControlStateValueOn, "… and is there again with it");

    // one clipboard with whoever controls this Mac: on from the beginning, off with a switch of its own
    NSSwitch* clipboard = (NSSwitch*)view(@"clipSwitch");
    check(agentClipOn() && clipboard.enabled && clipboard.state == NSControlStateValueOn && within(view(@"agentGroup"), S(places::kClip)) && within(view(@"agentGroup"), S(places::kClipHint)), "the clipboard: shared with whoever controls this Mac");
    flip(@"controlSwitch");
    check(!clipboard.enabled && clipboard.state == NSControlStateValueOff && agentClipOn(), "nobody controls it: no clipboard either – what was chosen for that is kept");
    flip(@"controlSwitch");
    flip(@"clipSwitch");
    check(!agentClipOn() && clipboard.enabled && clipboard.state == NSControlStateValueOff && agentControlOn(), "controlled, but its clipboard stays its own");
    flip(@"clipSwitch");
    check(agentClipOn() && !within(view(@"agentGroup"), @"Beillesztés más appokból"), "… and shared again; what macOS already allows is not in the way");
    standInClip = ClipAccess::New;
    [win refreshAgent];
    NSButton* allow = named(view(@"agentGroup"), @"Engedélyezés…");
    check(allow && within(view(@"agentGroup"), @"amit itt másolsz, nem megy át"), "macOS has not let the app read what is copied: said, with what is missing because of it");
    [scroller.contentView scrollToPoint:NSMakePoint(0, NSMaxY([view(@"agentGroup") convertRect:view(@"agentGroup").bounds toView:scroller.documentView]) - NSHeight(scroller.contentView.bounds) + 40)];
    [scroller reflectScrolledClipView:scroller.contentView];
    shot(win, @"mac-29b-vagolap-engedelye");
    [allow performClick:nil];
    check(standInLooks == 1 && [opened.absoluteString hasSuffix:@"Privacy_Pasteboard"] && named(view(@"agentGroup"), @"Beállítások…"), "… pressed: looked once, so that macOS has the app in its list, and that list is opened");
    [named(view(@"agentGroup"), @"Beállítások…") performClick:nil];
    check(standInLooks == 1, "… once: afterwards it only opens the list");
    standInClip = ClipAccess::Yes;
    [win refreshAgent];
    check(!within(view(@"agentGroup"), @"Beillesztés más appokból"), "allowed there: nothing more is said of it");

    // files: off until the owner turns them on; then which folders, and which way
    auto places = [&] { return view(@"places"); };
    check(!agentFilesOn() && ((NSSwitch*)view(@"filesSwitch")).state == NSControlStateValueOff && places().hidden && !says(@"Az eszközeid által elérhető mappák"), "no files until the owner says so, and nothing about folders");
    const std::string papers = standInUsual()[2].path;
    standInRefused = {{papers, "denied"}};
    flip(@"filesSwitch");
    check(agentFilesOn() && within(places(), @"Letöltések") && within(places(), @"Asztal") && within(places(), @"Dokumentumok") && says(@"Az eszközeid által elérhető mappák"), "files on: the usual folders, to begin with");
    check(wait(5, ^{ return within(places(), @"A macOS nem engedi megnyitni."); }) && standInTried == 3 && times(places(), @"A macOS nem engedi megnyitni.") == 1,
          "… each opened once right then, while the owner is at the Mac: the one that macOS refuses says where that is allowed");
    [scroller.contentView scrollToPoint:NSMakePoint(0, NSMaxY([places() convertRect:places().bounds toView:scroller.documentView]) - NSHeight(scroller.contentView.bounds) + 60)];
    [scroller reflectScrolledClipView:scroller.contentView];
    shot(win, @"mac-29-fajlok-engedelye");
    standInRefused.clear();
    [win refreshAgent]; // (back from System Settings)
    check(wait(5, ^{ return !within(places(), @"A macOS nem engedi megnyitni."); }), "allowed there meanwhile: seen by itself");
    NSPopUpButton* way = (NSPopUpButton*)described(places(), @"Irány: Asztal");
    [way selectItemAtIndex:1];
    [NSApp sendAction:way.action to:way.target from:way];
    check(agentPlaces().size() == 3 && agentPlaces()[1].read && !agentPlaces()[1].write && agentPlaces()[0].write, "one folder: only to be copied from");
    [described(places(), @"Mappa elvétele: Dokumentumok") performClick:nil];
    check(agentPlaces().size() == 2 && !within(places(), @"Dokumentumok"), "one taken off the list");
    asked = @"";
    [win addPlaces:@[ S(papers + "/Számlák") ]];
    check(agentPlaces().size() == 3 && !asked.length && within(places(), @"Számlák") && agentPlaces()[2].read && agentPlaces()[2].write, "one more, chosen by the owner");
    [win addPlaces:@[ S(papers + "/Számlák") ]];
    check(agentPlaces().size() == 3 && [asked containsString:@"Ezt a mappát nem adtuk hozzá"], "the same once more: not twice, and it says why");
    [win addPlaces:@[ NSHomeDirectory(), S(papers) ]];
    check(agentPlaces().size() == 4 && agentPlaces()[3].path == papers && [asked containsString:@"Biztosan ezt a mappát adod meg?"], "the whole home folder: what that means is asked first; without a yes only the next one is added");
    while (!agentPlaces().empty()) [described(places(), @"Mappa elvétele: ") performClick:nil];
    check(within(places(), S(places::kNoFolders)) && named(places(), S(places::kAdd)), "none left: said so, with the way to add one");
    flip(@"filesSwitch");
    check(!agentFilesOn() && places().hidden, "files off: the list goes, what is in it is kept for later");
    setHere(kAgentPlaces, nil);
    answer(@[]);
    [described(view(@"paired"), @"Párosítás megszüntetése: Béla telefonja") performClick:nil];
    NSDictionary* left = [NSUserDefaults.standardUserDefaults dictionaryForKey:kAgentPaired];
    check(left.count == 1 && left[@"kulcs-2"] && !within(view(@"paired"), @"Béla telefonja"), "one pairing taken back: the other stays");

    // always-on access turned on for the first time: the account's own devices come in with it, as the words under it say
    setHere(kAgentPaired, nil);
    setHere(kOwnDevices, nil);
    standInLogin = SMAppServiceStatusNotRegistered;
    [win refreshAgent];
    check(within(view(@"alwaysNote"), @"Bekapcsolva") && within(view(@"alwaysNote"), @"párosítás nélkül érik el") && !within(view(@"agentGroup"), @"Saját eszközeim"), "off: what it will be like, before it is turned on");
    [named(view(@"agentGroup"), @"Bekapcsolás") performClick:nil];
    check(standInLogin == SMAppServiceStatusEnabled && ownDevicesComeIn() && within(view(@"agentGroup"), @"Saját eszközeim párosítás nélkül"), "on: and so it is");

    // the account's security: what the menu has, and an answer that comes from the server
    check([[win securityMenu].itemArray.firstObject.title isEqualToString:@"Hitelesítő kód kikapcsolása…"] && says(@"hitelesítő kód: be"), "the security menu follows what is on");
    startAccount("http://127.0.0.1:1");
    gAccountRun++; // (its engine is not heard: what it hears is told here)
    answer(@[ @"mostani-jelszo", @"rovid", @"rovid" ]);
    pick([win securityMenu], @"Jelszó módosítása…");
    check([asked containsString:@"legalább 10 karakter legyen"] && gAccountAsks.empty(), "a new password that is too short: not even sent");
    answer(@[ @"rossz-jelszo-1" ]);
    [described(view(@"devices"), @"Engedélyezés: Anna telefonja") performClick:nil];
    account("{\"type\":\"account-error\",\"code\":\"account-auth\",\"wrong\":false,\"to\":\"device-approve\"}");
    check([asked containsString:@"Hibás jelszó. Próbáld újra."] && gAccountAsks.empty() && !view(@"tabs").hidden, "a wrong password: asked once more, where it was asked");
    answer(@[ @"jo-jelszo-123" ]);
    [described(view(@"devices"), @"Engedélyezés: Anna telefonja") performClick:nil];
    account("{\"type\":\"account-error\",\"code\":\"device\",\"wrong\":false,\"to\":\"device-approve\"}");
    check([asked containsString:@"Nem sikerült engedélyezni"] && [asked containsString:@"csak egy már jóváhagyott eszközödön"], "… and why it is refused, if that is not it");

    // the permanent room that nobody shares in now: still listed, and given up from there
    [win openPane:kRoomsPane];
    setHere(@"permanentRoomCode", @{@"code" : @"mmm777", @"token" : @"t"});
    check(within(view(@"roomsPane"), @"mmm777") && described(view(@"roomsPane"), @"További műveletek: mmm777"), "Szobák: the permanent room without a sharing is there, too");
    shot(win, @"mac-26-szobak-allando");
    answer(@[]);
    pick([win menuOfRoom:@"mmm777"], @"Állandó szoba törlése…");
    check([asked containsString:@"mmm777"] && [asked containsString:@"minden meghívója megszűnik"] && gAccountAsks.size() == 1, "given up: what goes with it is said first");
    account("{\"type\":\"room-deleted\",\"code\":\"mmm777\",\"to\":\"room-delete\"}");
    check(gAccountAsks.empty() && ![NSUserDefaults.standardUserDefaults dictionaryForKey:@"permanentRoomCode"], "… and the next sharing here does not want it back");
    [win openPane:kComputersPane];
    settingsHere = false;
    [NSUserDefaults.standardUserDefaults removeVolatileDomainForName:NSArgumentDomain];
    standInLogin = SMAppServiceStatusNotRegistered;

    // a computer that would let this Mac in, if somebody said yes to it: the panel says that, not the pairing alone
    household("false", pcYes, false);
    watch("abc123");
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"gaming\"}");
    tell("{\"type\":\"view-state\",\"picture\":false,\"unpaired\":true,\"text\":\"\"}");
    runFor(0.4);
    check(wait(10, ^{ return (bool)within(view(@"panelView"), @"Ez az eszköz még jóváhagyásra vár"); }), "its panel: this device waits for a yes");
    shot(win, @"mac-27-jovahagyas-a-pulton");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    tell("{\"type\":\"control\",\"state\":\"denied\",\"why\":\"disabled\"}");
    check(says(@"a tulajdonosa kikapcsolta rajta az irányítást"), "a computer only to be watched: said so, when control is asked for");
    tell("{\"type\":\"control\",\"state\":\"denied\",\"why\":\"view\"}");
    check(says(@"nem engedi a képernyő nézését, így irányítani sem lehet"), "… and one that is not even to be watched now");
    [win endSession];
    [win show:view(@"home")];
    account(anna);

    /* ---- the control panel */

    watch("abc123");
    [win setWindowFrame:NSMakeRect(0, 0, 1180, 720) animate:NO];
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"gaming\"}");
    runFor(0.4);
    check(wait(10, ^{ return !view(@"panelView").hidden && says(@"Kezelőpult") && says(@"ANNA-PC"); }), "a room to control opens the control panel, with that computer's name");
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

    // files between the two computers: from the bar, the control panel and the menu – one window
    NSMenuItem* menuFiles = [[NSMenuItem alloc] initWithTitle:@"" action:@selector(showFiles:) keyEquivalent:@""];
    auto files = [&](const std::string& json) { [win filesEvent:Json::parse(json).set("type", "files")]; };
    auto window = [&] { return (SSFilesWindow*)[win valueForKey:@"files"]; };
    check(view(@"filesButton").hidden && !within(view(@"panelView"), @"Fájlok") && ![win validateMenuItem:menuFiles], "a computer that has nothing to do with files: no button, no row, nothing in the menu");
    [NSNotificationCenter.defaultCenter removeObserver:win name:kFilesTold object:nil]; // (what its exchange tells is told here, too)
    tell("{\"type\":\"files-with\",\"host\":\"PC\"}");
    check(!view(@"filesButton").hidden && within(view(@"panelView"), @"Nem érhető el") && [win validateMenuItem:menuFiles], "one that knows files: the button is there; whether it lets us is not known yet");
    files("{\"what\":\"there\",\"host\":\"PC\",\"files\":false,\"why\":\"off\",\"places\":[]}");
    check(within(view(@"panelView"), S(filewords::noFiles("off"))), "its owner does not allow files: said so");
    files("{\"what\":\"there\",\"host\":\"MASIK\",\"files\":true,\"places\":[{\"id\":\"a\",\"name\":\"Letöltések\",\"read\":true,\"write\":true}]}");
    check(!within(view(@"panelView"), @"Másolhatsz"), "what another computer allows is not this one's");
    files("{\"what\":\"there\",\"host\":\"PC\",\"files\":true,\"places\":[]}");
    check(within(view(@"panelView"), S(filewords::noFiles("none"))), "allowed, but no folder given: that, too");
    files("{\"what\":\"there\",\"host\":\"PC\",\"files\":true,\"os\":\"windows\",\"name\":\"Irodai gép\",\"places\":[{\"id\":\"a\",\"name\":\"Letöltések\",\"read\":true,\"write\":true}]}");
    check(within(view(@"panelView"), @"Másolhatsz") && [view(@"filesButton").toolTip containsString:@"⌘J"], "allowed: files can be copied");
    setHere(kFilesHere, nil);
    [(NSButton*)view(@"filesButton") performClick:nil];
    SSFilesWindow* first = window();
    check(first && [first.window.title containsString:@"Irodai gép"] && first.pasteboard == StandInPasteboard.generalPasteboard && first.panel.side(false).path == standInUsual()[0].path,
          "the button: a window of its own, with that computer's name; on this side the downloads");
    [named(view(@"panelView"), @"Fájlok…") performClick:nil];
    [win showFiles:nil];
    check(window() == first, "… the same one from the panel and from the menu");
    files("{\"what\":\"transfers\",\"list\":[{\"id\":\"t1\",\"host\":\"PC\",\"state\":\"moving\",\"name\":\"Nyaralás\",\"bytes\":\"1000000\",\"safe\":\"340000\"},{\"id\":\"t2\",\"host\":\"MASIK\",\"state\":\"moving\",\"name\":\"Más\",\"bytes\":\"1000\",\"safe\":\"0\"}]}");
    check(within(view(@"panelView"), @"1 átvitel, 34%") && [win filesRunning] == 1, "one is on its way: the panel says how far, only this connection's");
    [win.window layoutIfNeeded];
    shot(win, @"mac-30-fajlok-a-savban");
    asked = @"";
    [named(view(@"bar"), @"Kapcsolat bontása") performClick:nil];
    check([asked containsString:@"Bontod a kapcsolatot?"] && [asked containsString:@"onnan folytatódik, ahol tartott"] && view(@"viewer").superview, "leaving meanwhile: asked first, and that nothing is lost; Mégse stays");
    asked = @"";
    check(![win windowShouldClose:win.window] && [asked containsString:@"Bezárod?"] && view(@"viewer").superview, "… closing the window: the same");
    files("{\"what\":\"ask\",\"id\":\"t1\",\"host\":\"PC\",\"list\":[]}");
    check(window() == first, "a question about it goes into the window that is open");
    [first.window performClose:nil];
    if (window()) [first windowWillClose:[NSNotification notificationWithName:NSWindowWillCloseNotification object:first.window]]; // (it was never on the screen)
    check(!window(), "(that window closed)");
    [win setValue:@YES forKey:@"capturing"];
    files("{\"what\":\"ask\",\"id\":\"t2\",\"host\":\"PC\",\"list\":[]}");
    check(!window() && within(view(@"note"), @"Egy fájlátvitel a válaszodra vár"), "a question while the other computer is driven: a note over the picture, no window takes the keyboard");
    [win setValue:@NO forKey:@"capturing"];
    files("{\"what\":\"ask\",\"id\":\"t3\",\"host\":\"PC\",\"list\":[]}");
    SSFilesWindow* second = window();
    check(second && second != first, "… when this Mac has the keyboard: its window opens with it");
    [second close];
    files("{\"what\":\"ask\",\"id\":\"t3\",\"host\":\"PC\",\"list\":[]}");
    check(!window(), "… once: it is not opened again and again for the same one");
    files("{\"what\":\"transfers\",\"list\":[]}");
    check([win filesRunning] == 0 && within(view(@"panelView"), @"Másolhatsz"), "nothing on its way any more");
    [win updatePanel];

    // one clipboard for the two
    settingsHere = true;
    auto clip = [&](const std::string& json) { [win filesEvent:Json::parse(json).set("type", "clip")]; };
    auto copiedThere = [&](const char* rest) { clip(std::string("{\"what\":\"came\",\"host\":\"PC\",\"kept\":true,") + rest + "}"); };
    NSView* note = view(@"note");
    NSView* says_ = view(@"panelView");
    check(!within(says_, @"Vágólap"), "nothing is known of the other computer's clipboard: nothing is said");
    clip("{\"what\":\"there\",\"host\":\"MASIK\",\"on\":true}");
    check(!within(says_, @"Vágólap"), "… what another computer allows is not this one's");
    clip("{\"what\":\"there\",\"host\":\"PC\",\"on\":false,\"why\":\"off\"}");
    check(within(says_, @"Vágólap") && within(says_, @"Külön") && within(says_, @"A másik gép gazdája kapcsolhatja be"), "its owner keeps it apart: said so, with who can change it");
    clip("{\"what\":\"there\",\"host\":\"PC\",\"on\":true}");
    check(within(says_, @"Közös") && within(says_, @"Amit az egyik gépen másolsz, a másikon beillesztheted"), "shared: what it is good for");
    copiedThere("\"kind\":\"text\",\"lines\":1,\"signs\":12");
    check(within(note, @"Másolva innen: Irodai gép") && within(note, @"Szöveg, 12 karakter. Itt is beillesztheted (⌘V).") && within(says_, @"Onnan ide: szöveg, 12 karakter") && ((NSView*)view(@"noteButton")).hidden,
          "something copied there: said over the picture and in the panel; there is nothing to press");
    auto takes = [&](NSView* v) { // (what gets a click in the middle of v)
      [win.window layoutIfNeeded];
      return [note hitTest:[note.superview convertPoint:NSMakePoint(NSMidX(v.bounds), NSMidY(v.bounds)) fromView:v]];
    };
    check(!takes(note) && !takes(view(@"noteTitle")), "… its clicks are the picture's");
    copiedThere("\"kind\":\"files\",\"count\":3,\"folders\":0,\"bytes\":\"2100000\",\"outside\":0,\"files\":[[\"a\",[\"Nyár\"],[\"egy.jpg\",\"kettő.jpg\",\"három.jpg\"]]]");
    NSButton* save = (NSButton*)view(@"noteButton");
    check(!save.hidden && [save.title isEqualToString:@"Mentés ide…"] && within(note, @"3 fájl, 2,1 MB") && takes(save) == save && !takes(view(@"noteTitle")), "files copied there: they can be saved here with one press, which only this button takes");
    check(named(says_, @"3 fájl mentése ide…") != nil, "… and from the panel, after the note is gone");
    [win.window layoutIfNeeded];
    shot(win, @"mac-31-vagolap");
    [save performClick:nil];
    check(StandInOpenPanel.last && [StandInOpenPanel.last.message containsString:@"3 fájl, 2,1 MB"] && !StandInOpenPanel.last.canChooseFiles, "which folder: asked then");
    runFor(0.1);
    check(wait(10, ^{ return named(says_, @"3 fájl mentése ide…") != nil; }), "… Mégse: they can still be saved");
    standInChosen = S(standInUsual()[1].path);
    gFilesTold = Json();
    [named(says_, @"3 fájl mentése ide…") performClick:nil];
    check(wait(5, ^{ return within(note, @"Mentés ide: Asztal"); }) && !named(says_, @"3 fájl mentése ide…") && [((NSButton*)view(@"noteButton")).title isEqualToString:@"Fájlok…"], "a folder chosen: said where they go, with the way to follow them");
    check(wait(5, ^{ return gFilesTold["what"].str("") == "refused"; }), "(that computer is not really there)");
    [win filesEvent:gFilesTold];
    check(within(note, @"A másolás nem indult el") && within(note, @"Most nincs kapcsolat ezzel a géppel.") && named(says_, @"3 fájl mentése ide…"), "… it could not even begin: that is said over the picture, too, and it can be tried again");
    tell("{\"type\":\"paste\",\"state\":\"no\",\"why\":\"closed-here\"}");
    opened = nil;
    check(within(note, @"A macOS nem adta át, amit itt másoltál") && [((NSButton*)view(@"noteButton")).title isEqualToString:@"Beállítások…"], "a paste that macOS did not let us make: why, and what helps");
    [(NSButton*)view(@"noteButton") performClick:nil];
    check([opened.absoluteString hasSuffix:@"Privacy_Pasteboard"], "… its button opens just that list");
    NSSwitch* shared = (NSSwitch*)switched(says_, @"Közös vágólap");
    check(shared && shared.state == NSControlStateValueOn && !switched(says_, @"⌘ helyett Ctrl megy át"), "a switch of this Mac's own for it; none about keys while the other system is not known");
    [shared performClick:nil];
    check(!settingOn(kClipUse, true) && within(says_, @"Ezen a gépen kikapcsoltad") && switched(says_, @"Közös vágólap").state == NSControlStateValueOff && within(says_, @"Kikapcsoltad a közös vágólapot"), "… off: in force at once, and written down when");
    [switched(says_, @"Közös vágólap") performClick:nil];
    check(settingOn(kClipUse, true) && within(says_, @"Ott másoltad: 3 fájl, 2,1 MB"), "… and on again, with what was copied last");
    tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0,\"os\":\"mac\"}");
    check(!switched(says_, @"⌘ helyett Ctrl megy át"), "another Mac: ⌘ is ⌘ there");
    tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0,\"os\":\"windows\"}");
    NSSwitch* keys = switched(says_, @"⌘ helyett Ctrl megy át");
    check(keys && keys.state == NSControlStateValueOn, "a Windows computer: its own shortcuts for ours, to be switched off");
    [keys performClick:nil];
    check(!settingOn(kShortcuts, true) && switched(says_, @"⌘ helyett Ctrl megy át").state == NSControlStateValueOff, "… and it can be");
    check(!named(says_, @"Beillesztés sima szövegként"), "pasting there: only while it is driven –");
    [win setValue:@YES forKey:@"capturing"];
    [win updatePanel];
    check(named(says_, @"Beillesztés sima szövegként") != nil, "… then without its looks, too");
    [win.window layoutIfNeeded];
    shot(win, @"mac-32-vagolap-kapcsoloi");
    [win setValue:@NO forKey:@"capturing"];
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"gaming\"}");
    tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0,\"os\":\"windows\"}");
    check(!within(says_, @"Vágólap") && !switched(says_, @"Közös vágólap"), "a game: its keys are the game's, there is no clipboard");
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"remote\"}");
    tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0}");
    settingsHere = false;
    [NSUserDefaults.standardUserDefaults removeVolatileDomainForName:NSArgumentDomain];
    [win updatePanel];

    // its own start: one window for each computer, from the row, the panel and the note – and a restart leaves this window open
    SSApp* app = [SSApp new]; // (only holds the windows here)
    [app setValue:[NSMutableArray arrayWithObject:win] forKey:@"windows"];
    NSApp.delegate = app;
    files("{\"what\":\"there\",\"host\":\"PC\",\"files\":true,\"os\":\"mac\",\"name\":\"Irodai Mac\",\"places\":[]}");
    check(!named(says_, @"Indítás és BIOS…"), "another Mac: nothing of its start in the panel");
    tell("{\"type\":\"files-with\",\"host\":\"pc\"}");
    files("{\"what\":\"there\",\"host\":\"pc\",\"files\":true,\"os\":\"windows\",\"name\":\"ANNA-PC\",\"places\":[]}");
    check(named(says_, @"Indítás és BIOS…") != nil, "a Windows computer: a button for it");
    check(!gStarts, "(nothing of it was needed so far)");
    [named(says_, @"Indítás és BIOS…") performClick:nil];
    SSStartWindow* start = [gStarts windowOf:"pc"];
    check(start && [start.window.title containsString:@"ANNA-PC"], "… it opens a window of its own, with that computer's name");
    [win openStart:[win menuOf:pc].itemArray[0]];
    check([gStarts windowOf:"pc"] == start, "… the same one from its row");
    runFor(0.3);
    check(power::standInQuiet.empty(), "this window has a connection with it: no second one is made");
    auto power = [&](const std::string& rest) { // (as the exchange tells it: to the app, and to this window)
      gFilesTold = Json::parse("{\"type\":\"power\",\"what\":\"of\",\"host\":\"pc\"," + rest + "}");
      [NSNotificationCenter.defaultCenter postNotificationName:kFilesTold object:nil];
      [win filesEvent:gFilesTold];
    };
    auto goes = [&](const char* state, const char* more = "") {
      power(std::string("\"open\":true,\"can\":true,\"os\":\"windows\",\"name\":\"ANNA-PC\",\"way\":{\"how\":\"windows\",\"state\":\"") + state + "\",\"times\":[[\"sent\",1000],[\"" + state + "\",2000]]" + more + "}");
    };
    NSView* inStart = start.window.contentView;
    seen = inStart;
    power("\"open\":true,\"can\":true,\"os\":\"windows\",\"name\":\"ANNA-PC\",\"report\":{\"facts\":{\"at\":1000,\"boot\":\"uefi\"},\"rows\":[{\"id\":\"restart\",\"state\":\"yes\"}]}");
    NSButton* restart = named(inStart, @"Újraindítás és visszakapcsolódás");
    check(restart && restart.enabled, "it can be asked to start again");
    gFilesTold = Json();
    asked = @"";
    [restart performClick:nil];
    check([asked containsString:@"Újraindul"] || asked.length > 20, "… which is asked first");
    runFor(0.3);
    check(gFilesTold.isNull(), "Mégse: nothing was sent");
    answer(@[]);
    [restart performClick:nil];
    check(wait(5, ^{ return gFilesTold["way"]["state"].str("") == "no"; }) && gFilesTold["way"]["why"].str("") == "offline" && gFilesTold["host"].str("") == "pc",
          "yes: the app's exchange was asked – which has no connection with it here, and says so");
    goes("sent");
    check([[win valueForKey:@"picture"] boolValue] && within(inStart, @"Kérés elküldve") && !restart.enabled, "asked: its picture stays as long as there is one, and it is asked once");
    seen = win.window.contentView;
    goes("going");
    check(within(note, @"A gép újraindul") && within(note, @"magától visszajön"), "it goes: said over its picture");
    NSButton* steps = (NSButton*)view(@"noteButton");
    check(!steps.hidden && [steps.title isEqualToString:@"Lépések"], "… with the way to its steps");
    goes("waits");
    check(within(note, @"A Windows még nem állt le") && within(note, @"Ezt a gépnél kell eldönteni."), "a program there waits for its user: said too");
    [win.window layoutIfNeeded];
    shot(win, @"mac-33-ujrainditas-megy");
    goes("gone");
    tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Megszakadt a kapcsolat.\"}");
    NSTextField* instead = (NSTextField*)view(@"overlayText");
    check([instead.stringValue containsString:@"A kapcsolat az újraindítással megszűnt"] && view(@"viewer").superview, "its picture is gone: why, in its place, and that it comes back; the window stays");
    check(!named(view(@"panelView"), @"Párosítás a géppel") && view(@"controlButton").hidden, "… and nobody is told to pair with it again");
    [win.window layoutIfNeeded];
    runFor(0.3);
    shot(win, @"mac-34-ujrainditas-kozben");
    goes("back");
    check([instead.stringValue containsString:@"A gép újra jelentkezett"] && [instead.stringValue containsString:@"bejelentkezés"], "it is there again, and waits for its user");
    goes("desk");
    check([instead.stringValue isEqualToString:@"A gép újra jelentkezett. Kép betöltése…"], "its desktop is open again");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    goes("seen");
    check(within(note, @"A gép újraindult") && within(note, @"Az asztala újra itt van."), "its first new picture: said");
    goes("no", ",\"why\":\"users\"");
    check(!within(note, @"elmaradt"), "what is told of a restart that is over already is no news");
    goes("sent");
    goes("no", ",\"why\":\"users\"");
    check(within(note, @"Az újraindítás elmaradt"), "a restart that was not done: why");
    tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Megszakadt a kapcsolat.\"}");
    check([instead.stringValue isEqualToString:@"Megszakadt a kapcsolat."], "no restart is on its way: what the engine says");
    goes("gone");
    tell("{\"type\":\"join-error\",\"code\":\"device\"}");
    tell("{\"type\":\"view-state\",\"picture\":false,\"text\":\"Ez a gép csak a fiókod saját eszközeit engedi be.\"}");
    check([instead.stringValue containsString:@"csak a fiókod saját eszközeit"], "refused for good meanwhile: that is said, not that the picture comes back by itself");
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"remote\"}");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    goes("seen");
    // (one that is off, with this Mac on its network or not: its window is there, and what it says is kept)
    [win openStart:[win menuOf:home::computers(gAccount)[3]].itemArray[0]];
    SSStartWindow* off = [gStarts windowOf:"old"];
    check(off && off != start && within(off.window.contentView, @"Ébresztés") && within(off.window.contentView, @"Régi gép"), "a computer that is off: its own window");
    [start close];
    [off close];
    runFor(0.1);
    check(wait(10, ^{ return ![gStarts windowOf:"pc"] && ![gStarts windowOf:"old"]; }), "closed: gone");
    [gStarts open:"old"];
    account("{\"type\":\"account\",\"user\":\"anna\",\"computer\":\"mac\",\"totp\":false,\"computers\":[{\"id\":\"mac\",\"name\":\"Anna MacBookja\",\"os\":\"mac\",\"online\":true,\"rooms\":[]}]}");
    check(![gStarts windowOf:"old"], "a computer that is no longer in the account: its window goes");
    account(anna);
    tell("{\"type\":\"control\",\"state\":\"granted\",\"pads\":0}");
    [win updatePanel];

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
    [win.window layoutIfNeeded];
    NSView* controls = view(@"bar");
    check(named(controls, @"Irányítás folytatása") && named(controls, @"Teljes képernyő") && named(controls, @"Kapcsolat bontása"), "given back: drive on, the whole screen and leaving are in the bar, by name");
    shot(win, @"mac-12b-visszavett");
    auto wide = [&](int w) {
      [win setWindowFrame:NSMakeRect(0, 0, w, 720) animate:NO];
      [win.window layoutIfNeeded];
      [win barTick];
      [win.window layoutIfNeeded];
      return named(controls, @"Teljes képernyő") != nil;
    };
    // (1024: as wide as a small screen – no window is wider there. The volume can still be set)
    const bool small = wide(1024) && named(controls, @"Irányítás folytatása") && named(controls, @"Kapcsolat bontása") && view(@"volume").window;
    const bool narrow = wide(860), again = wide(1024), after = wide(1024);
    if (!small || narrow || !again || !after) printf("      (small %d, narrow %d, again %d, after %d: the picture is %.0f wide, the bar %.0f)\n", small, narrow, again, after, view(@"video").bounds.size.width, controls.bounds.size.width);
    check(small, "a small screen, the panel open: all three are still there by name");
    check(!narrow && again && after && named(controls, @"Kapcsolat bontása"), "a narrow window's bar has less in it, a wide one's all of it again");
    [named(controls, @"Teljes képernyő") performClick:nil];
    check(fullScreens == 2, "… and the name is the button as well");

    // the two side panels, and the picture between them – and what is typed in the chat stays here
    [win setValue:@YES forKey:@"capturing"];
    [win updatePanel];
    [win toggleChat];
    check(![[win valueForKey:@"capturing"] boolValue] && [win.window.firstResponder isKindOfClass:NSText.class], "the cursor in the chat: the keyboard is this Mac's again");
    runFor(0.4);
    check(wait(10, ^{ return !view(@"panelView").hidden && !view(@"chatPanel").hidden && view(@"video").bounds.size.width >= 420; }), "wide enough: the panel and the chat together");
    shot(win, @"mac-13-chat-is");
    [win toggleChat];
    runFor(0.4);
    [win setWindowFrame:NSMakeRect(0, 0, 860, 540) animate:NO];
    [win toggleChat];
    runFor(0.4);
    check(wait(10, ^{ return view(@"panelView").hidden && !view(@"chatPanel").hidden; }), "too narrow for both: the one just opened stays");
    [win togglePanel:nil];
    runFor(0.4);
    check(wait(10, ^{ return !view(@"panelView").hidden && view(@"chatPanel").hidden; }), "… either way");
    shot(win, @"mac-14-kicsi-ablak");

    // out: of the app, of the room
    [named(view(@"panelView"), @"Kilépés az appból") performClick:nil];
    check(quit, "the panel quits the app");
    [named(view(@"panelView"), @"Kilépés a szobából") performClick:nil];
    runFor(0.3);
    check(wait(10, ^{ return view(@"home").superview && !view(@"computersPane").hidden && !says(@"Felhasználónév"); }), "… and leaves the room");

    // the computer's start without its desktop: a connection of its own, as long as that window is open
    [win openStart:[win menuOf:pc].itemArray[0]];
    start = [gStarts windowOf:"pc"];
    check(start && power::standInQuiet.size() == 1 && power::standInQuiet.count("abc123"), "no window is connected with it: a quiet connection, into its control room");
    power("\"open\":false,\"can\":false,\"why\":\"offline\"");
    power::standInQuiet["abc123"]("Ez a gép most nem fogad kapcsolatot.");
    runFor(0.1);
    seen = start.window.contentView;
    check(wait(10, ^{ return within(seen, @"Ez a gép most nem fogad kapcsolatot."); }), "… why there is none: said there");
    power::standInQuiet["abc123"]("");
    runFor(0.1);
    check(wait(10, ^{ return !within(seen, @"nem fogad kapcsolatot"); }), "… and not any more");
    seen = win.window.contentView;
    start.onAction("open", false);
    check(view(@"viewer").superview && [win busy], "its desktop: in the window that is free");
    [win setValue:@([[win valueForKey:@"session"] intValue] + 1000) forKey:@"session"]; // (its own engine is not heard)
    tell("{\"type\":\"joined\",\"code\":\"abc123\",\"kind\":\"gaming\"}");
    tell("{\"type\":\"files-with\",\"host\":\"pc\"}");
    check(power::standInQuiet.empty() && [gStarts windowOf:"pc"] == start, "… which has the connection now: the quiet one ends");
    [win endSession];
    [win show:view(@"home")];
    check(power::standInQuiet.count("abc123") == 1, "… and comes back when that window leaves it");
    [start close];
    check(power::standInQuiet.empty(), "nobody looks: none");
    NSApp.delegate = nil;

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

    [win endSession];
    [win show:view(@"host")];
    tell("{\"type\":\"hosted\",\"code\":\"abc123\",\"link\":\"https://pelda.hu/#abc123.kulcs\",\"token\":\"t\",\"permanent\":true,\"changed\":false}");
    tell("{\"type\":\"viewers\",\"list\":[]}");
    check(view(@"dismissButton").hidden && says(@"Még nincs néző"), "sharing: nobody to send out while nobody watches");
    tell("{\"type\":\"viewers\",\"list\":[{\"id\":\"v1\",\"n\":1,\"name\":\"Béla\",\"state\":\"ok\",\"path\":\"direct\",\"fps\":60}]}");
    runFor(0.4);
    check(wait(10, ^{ return !view(@"dismissButton").hidden && says(@"Béla"); }), "someone watches: they can all be sent out");
    shot(win, @"mac-16-megosztas-kozben");
    [win askDismiss];
    check([asked containsString:@"Kilépteted az összes nézőt?"] && [asked containsString:@"Szünetnél a nézők bent maradnak"], "… asked first, and told apart from a pause");
    [win askStop];
    check([asked containsString:@"Minden néző kilép"] && [asked containsString:@"Az állandó szoba kódja megmarad"], "the end of a sharing in the permanent room: its code stays, and it is said so");
    tell("{\"type\":\"dismissed\",\"ok\":false}");
    check([asked containsString:@"nem sikerült kiléptetni"], "they could not be sent out: that is said, too");
    check(!view(@"deleteRoomButton").hidden, "… it can be given up there, too");
    answer(@[]);
    sheet = @"mac-28-meghivo-kod";
    tell("{\"type\":\"invite\",\"id\":\"i1\",\"link\":\"https://pelda.hu/#abc123.kulcs~tok\",\"code\":\"482913\",\"pass\":\"k7x2pq9m4t\",\"expires\":0,\"uses\":1}");
    check([asked containsString:@"k7x2p-q9m4t"] && [asked containsString:@"482913"] && [asked containsString:@"Most látod utoljára"] && [asked containsString:@"A link biztosabb"],
          "an invitation: its code to type and its entry code are shown once, together");
    tell("{\"type\":\"hosted\",\"code\":\"def456\",\"link\":\"https://pelda.hu/#def456.kulcs\",\"token\":\"t\",\"permanent\":false,\"changed\":false}");
    [win askStop];
    check([asked containsString:@"a szoba bezárul"] && view(@"deleteRoomButton").hidden, "… of any other room: it closes");
    [win show:view(@"home")];

    /* ---- signed out: what the account opened ends, a guest's stays */

    watch("def456");
    tell("{\"type\":\"joined\",\"code\":\"def456\",\"kind\":\"screen\"}");
    runFor(0.4);
    check(wait(10, ^{ return (bool)view(@"panelView").hidden; }), "a room only to watch: the panel stays closed (K opens it)");
    account("{\"type\":\"account\",\"user\":null,\"reason\":\"device-removed\"}");
    check(view(@"viewer").superview == nil && says(@"Ezt a Macet eltávolították a fiókodból"), "this Mac taken off the account: said so, at the gate");
    account(anna);
    watch("def456");
    account("{\"type\":\"account\",\"user\":null,\"reason\":\"signed-out\"}");
    runFor(0.3);
    check(wait(10, ^{ return view(@"viewer").superview == nil && says(@"mindenhol kijelentkeztél") && view(@"tabs").hidden; }), "signed out: the watching ends, the gate is back");
    watch("def456.aaaaaaaaaaaaaaaaaaaaaaaaaa~abcdefghijklmnopqrstuv");
    tell("{\"type\":\"joined\",\"code\":\"def456\",\"kind\":\"screen\",\"guest\":true,\"inviteExpires\":0}");
    tell("{\"type\":\"view-state\",\"picture\":true}");
    [win togglePanel:nil];
    runFor(0.4);
    check(wait(10, ^{ return says(@"Ideiglenes nézés") && says(@"a megosztás végéig") && !says(@"Billentyűzet"); }), "a guest: how long, and nothing to control");
    shot(win, @"mac-15-vendeg");
    account("{\"type\":\"account\",\"user\":null,\"reason\":\"\"}");
    check(view(@"viewer").superview != nil, "a guest's watching does not end with an account");
    tell("{\"type\":\"join-error\",\"code\":\"invite\",\"invite\":true}");
    runFor(0.3);
    check(wait(10, ^{ return view(@"home").superview && says(@"meghívó lejárt"); }), "the invitation is over: said at the gate");
    watch("k7x2pq9m4t");
    check([win.window.title isEqualToString:@"Ideiglenes nézés"] && !says(@"k7x2pq9m4t"), "with a typed code: the window does not show it about");
    tell("{\"type\":\"join-error\",\"code\":\"invite\",\"invite\":true}");
    runFor(0.3);
    check(wait(10, ^{ return (bool)says(@"Ez az ideiglenes kód nem jó, lejárt, elfogyott vagy visszavonták."); }), "… and one that is no good is told as what it is");

    [win endSession];
  }
  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
