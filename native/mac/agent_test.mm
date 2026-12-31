// The always-available Mac: the app's agent in the menu bar. Its questions (a device that wants to be paired, a device that
// wants control) can be answered only as long as they are about something; its sign-in and its room are the app's to keep;
// what the owner allows in the app holds here at once.
//
// This target compiles the app's agent here to drive it as it runs. Its questions stay transparent, its place in the menu
// bar is on no screen, nothing is captured, no input is made, the keychain and the clipboard are the test's own. Usage:
//   mac_agent_test                 no server is asked
//   mac_agent_test --live SERVER   on a real server (tests/mac_agent_session.sh), with the account's other devices; the
//                                  settings are kept in a place of the test's own, as the app's are, and taken away again
#include "stand_ins.h"
#define SS_MAIN screenShareMain
#include "main_mac.mm"
#include "test_kit.h"

@implementation SSAgent (AgentTest)
- (void)logTo:(NSString*)path {
  _log = fopen(path.fileSystemRepresentation, "w");
}
- (NSString*)says { return _state; }
- (NSString*)code { return S(_code); }
- (long)pressed { return _injector ? _injector->posted() : 0; }
- (NSString*)typed { return _injector ? S(_injector->text()) : @""; }
/** The menu as it opens: "title|title|…", what is hidden left out. */
- (NSString*)menu {
  [self menuNeedsUpdate:_item.menu];
  NSMutableArray* titles = [NSMutableArray array];
  for (NSMenuItem* it in _item.menu.itemArray)
    if (!it.hidden && !it.separatorItem) [titles addObject:it.title];
  return [titles componentsJoinedByString:@"|"];
}
- (bool)choose:(NSString*)title {
  [self menuNeedsUpdate:_item.menu];
  return pick(_item.menu, title);
}
- (bool)dimmed { return _item.button.appearsDisabled; }
@end

/** Once `ready` holds, does `what`: on the main thread, also while a question is up there. */
static void when(bool (^ready)(void), void (^what)(void)) {
  [NSRunLoop.mainRunLoop addTimer:[NSTimer timerWithTimeInterval:0.05 repeats:YES block:^(NSTimer* t) {
    if (!ready()) return;
    [t invalidate];
    what();
  }] forMode:NSRunLoopCommonModes];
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

/** A button there, also one that does not show (any more). */
static NSButton* anyNamed(NSView* v, NSString* title) {
  if ([v isKindOfClass:NSButton.class] && [((NSButton*)v).title isEqualToString:title]) return (NSButton*)v;
  for (NSView* s in v.subviews)
    if (NSButton* b = anyNamed(s, title)) return b;
  return nil;
}

static void press(NSString* title) {
  [anyNamed(NSApp.modalWindow.contentView, title) performClick:nil];
  // (pressed from a timer: the question ends with the next event)
  [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0
                                  windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}

/** The next question that says this gets that answer. */
static void answer(NSString* text, NSString* button) {
  when(^{ return asks(text); }, ^{ press(button); });
}

/** As the app is, without anything of it on the screen. (A question that stays up holds the main thread: then, after
 *  `seconds`, this is the end.) */
static void unseen(double seconds) {
  netInit(); // (as main does: a closed pipe is an error, not a signal. The keychain tool's stand-in ends unread)
  failInWords();
  NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
  method_setImplementation(class_getInstanceMethod(NSApplication.class, @selector(activateIgnoringOtherApps:)), imp_implementationWithBlock(^(id, BOOL) {}));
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
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(seconds * NSEC_PER_SEC)), dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
    printf("FAIL  it does not come to its end\n");
    fflush(stdout);
    for (NSTask* t in others) [t terminate];
    _exit(1);
  });
}

static NSString* journal; // the agent's log
static NSString* logged() { return [NSString stringWithContentsOfFile:journal encoding:NSUTF8StringEncoding error:nil] ?: @""; }

/* ------------------------------------------------ no server: the questions */

static void questions() {
  for (SEL save : {@selector(setObject:forKey:), @selector(setBool:forKey:), @selector(setInteger:forKey:)}) // (no setting is saved)
    method_setImplementation(class_getInstanceMethod(NSUserDefaults.class, save), imp_implementationWithBlock(^(id, void*, void*) {}));
  SSAgent* agent = [[SSAgent alloc] initSmoke:nil];
  [agent logTo:journal];
  // an event comes as the engine's do: through the main queue
  auto tell = [agent](const std::string& json) {
    const std::string text = json; // (the block keeps this one)
    const int session = [[agent valueForKey:@"session"] intValue];
    dispatch_async(dispatch_get_main_queue(), ^{ [agent event:text session:session]; });
  };
  auto ask = [tell](const char* id, const char* code) {
    tell(std::string("{\"type\":\"pair-request\",\"id\":\"") + id + "\",\"name\":\"Anna gépe\",\"code\":\"" + code + "\"}");
  };
  auto over = [tell](const char* id, const char* why) {
    tell(std::string("{\"type\":\"pair-closed\",\"id\":\"") + id + "\",\"why\":\"" + why + "\"}");
  };
  // all is answered, and the log ends so
  auto ended = [](NSString* so) { return wait(10, ^{ return !NSApp.modalWindow && [logged() hasSuffix:so]; }); };
  __block NSString *first, *then;
  __block bool enter = true;

  // answered in time
  ask("a", "111111");
  when(^{ return asks(@"111111"); }, ^{
    first = question();
    enter = [anyNamed(NSApp.modalWindow.contentView, @"Engedem").keyEquivalent isEqualToString:@"\r"];
    press(@"Engedem");
  });
  check(ended(@"PAIR-ANSWER yes\n") && [first containsString:@"[Engedem]"], "a device wants to be paired: the owner is asked, and a yes is an answer");
  check(!enter, "Enter does not say yes");
  ask("b", "222222");
  answer(@"222222", @"Nem engedem");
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
  check(wait(10, ^{ return then && !NSApp.modalWindow; }) && [logged() hasSuffix:@"PAIR-REQUEST Anna gépe\n"], "the sharing ended: the same");

  /* ---- a device that is in wants control, and the owner wants to be asked */
  auto wants = [tell](const char* id, const char* prompt) {
    tell(std::string("{\"type\":\"control-request\",\"id\":\"") + id + "\",\"name\":\"Becenév\",\"device\":\"Anna telefonja\",\"prompt\":\"" + prompt + "\"}");
  };
  auto closes = [tell](const char* id, const char* prompt) {
    tell(std::string("{\"type\":\"control-closed\",\"id\":\"") + id + "\",\"prompt\":\"" + prompt + "\"}");
  };
  wants("v1", "p1");
  when(^{ return asks(@"szeretné irányítani"); }, ^{
    first = question();
    press(@"Engedem");
  });
  check(ended(@"CONTROL-ANSWER yes\n") && [first containsString:@"Anna telefonja szeretné irányítani ezt a Macet"] && ![first containsString:@"Becenév"],
        "a device wants control: asked by the device's own name, not by the one written in the chat");
  wants("v1", "p2");
  answer(@"szeretné irányítani", @"Nem");
  check(ended(@"CONTROL-ANSWER no\n"), "… and a no is a no");
  wants("v1", "p3");
  __block bool still = false;
  when(^{ return asks(@"szeretné irányítani"); }, ^{
    closes("v1", "p2"); // (an earlier question's: this one stays)
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
      still = asks(@"szeretné irányítani");
      closes("v1", "p3");
    });
  });
  check(ended(@"CONTROL-CLOSED v1\nCONTROL-CLOSED v1\n") && still, "nobody needs the answer any more: that question closes by itself, no other does");
  const double usual = standInAnswerMs;
  standInAnswerMs = 400;
  const double t0 = nowMs();
  wants("v1", "p4");
  check(wait(5, ^{ return asks(@"szeretné") || nowMs() - t0 > 300; }) && ended(@"CONTROL-CLOSED v1\n") && nowMs() - t0 < 3000, "its time is over: closed, as a no");
  standInAnswerMs = usual;
  // two at a time: the question about pairing is up first
  ask("g", "777777");
  when(^{ return asks(@"777777"); }, ^{
    wants("v1", "p5");
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 400 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
      still = asks(@"777777");
      press(@"Nem engedem");
    });
  });
  answer(@"szeretné irányítani", @"Engedem");
  check(ended(@"PAIR-ANSWER no\nCONTROL-ANSWER yes\n") && still, "a question that comes while another is up waits for it");
  wants("v1", "p6");
  when(^{ return asks(@"szeretné irányítani"); }, ^{ [agent stop]; });
  check(ended(@"CONTROL-ANSWER yes\n"), "the sharing ended under it: closed");
}

/* ------------------------------------------------ on a real server */

static NSString* own; // the test's settings, kept as the app's are

/** The app is another process: what the owner sets there is written so. */
static void theAppSets(NSArray<NSString*>* words) {
  NSTask* t = [NSTask launchedTaskWithExecutableURL:[NSURL fileURLWithPath:@"/usr/bin/defaults"] arguments:words error:nil terminationHandler:nil];
  wait(5, ^{ return (bool)!t.running; });
}

/** This computer, as the account's other devices see it in the end (list.log: the app's own sign-in, left open). */
static Json listed(const std::string& id) {
  Json last;
  for (NSString* l in [logOf(@"list.log") componentsSeparatedByString:@"\n"]) {
    Json list;
    if ([l hasPrefix:@"COMPUTERS "]) list = Json::parse(U([l substringFromIndex:10]));
    else if ([l hasPrefix:@"EVENT {\"type\":\"account\""]) list = Json::parse(U([l substringFromIndex:6]))["computers"];
    else continue;
    for (const Json& c : list.items())
      if (c["id"].str() == id) last = c;
  }
  return last;
}

static void live(NSString* srv) {
  own = NSProcessInfo.processInfo.processName;
  [NSUserDefaults.standardUserDefaults removePersistentDomainForName:own];
  NSString* keys = standInKeychain();
  NSString* locked = [keys stringByAppendingPathComponent:@"locked"];
  setenv("SS_SERVER", srv.UTF8String, 1);
  const std::string me = macComputerId();
  auto cut = [](NSString* log, NSString* word) { return [after(log, word) componentsSeparatedByString:@" "].firstObject ?: @""; };

  // the app on this Mac, signed in: with this Mac's own key, and with what the keychain keeps for both
  [[NSData dataWithBytes:macDeviceKey().secret.data() length:32] writeToFile:[@(getenv("SS_DIR")) stringByAppendingPathComponent:@"mac.key"] atomically:YES];
  NSArray* app = @[ @"account", @"--server", srv, @"--device-key", @"mac.key", @"--device-name", @"Anna Macje", @"--token-file", @"mac.token" ];
  NSArray* phone = @[ @"account", @"--server", srv, @"--device-key", @"phone.key", @"--device-name", @"Anna telefonja", @"--token-file", @"phone.token" ];
  NSArray* second = @[ @"--seconds", @"1" ];
  auto run = [&](NSString* log, NSArray* who, NSArray* words) { ended(cli(log, [[who arrayByAddingObjectsFromArray:words] arrayByAddingObjectsFromArray:second])); };
  auto keepSignIn = [] { savePassword([logOf(@"mac.token") stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet], nil, @"account-token"); };
  run(@"app.log", app, @[ @"--register", @"anna:jelszo-12345" ]);
  keepSignIn();
  check(loadPassword(@"account-token").length > 20, "(the app is signed in, its sign-in kept)");
  cli(@"list.log", [app arrayByAddingObjectsFromArray:@[ @"--seconds", @"90" ]]);

  // the keychain is locked as the agent starts
  [NSData.data writeToFile:locked atomically:YES];
  SSAgent* agent = [[SSAgent alloc] initSmoke:nil];
  [agent logTo:journal];
  [agent applicationDidFinishLaunching:[NSNotification notificationWithName:NSApplicationDidFinishLaunchingNotification object:NSApp]];
  auto says = [agent](NSString* text) { return wait(8, ^{ return [[agent says] containsString:text]; }); };
  auto log = [](NSString* text) { return wait(8, ^{ return [logged() containsString:text]; }); };
  auto seenAs = [&me](const char* what, const Json& value) { return wait(6, ^{ return listed(me)[what].dump() == value.dump(); }); };
  check(says(@"a kulcskarika most nem olvasható") && agent.dimmed, "the keychain is locked: said so, nothing is given up");
  [agent checkToken];
  check([logged() rangeOfString:@"ROOM "].length == 0, "… and looked at again later");
  [NSFileManager.defaultManager removeItemAtPath:locked error:nil];
  [agent checkToken];
  check(says(@"Elérhető: a fiókod eszközei a Gépek fülön látják") && !agent.dimmed, "unlocked: signed in with what the app keeps, and available");
  NSString* room = [agent code];
  check(room.length == 6 && [loadPassword(@"agent-room") hasPrefix:[room stringByAppendingString:@";"]], "its room is kept");
  check(seenAs("always", true) && listed(me)["room"].str() == U(room) && !listed(me)["own"].b(true) && listed(me)["needs"].str("?").empty(), "the account's other devices see it: always available, only paired devices let in, nothing missing");
  standInScreen = false;
  [agent menu];
  check(seenAs("needs", "capture") && [[agent menu] containsString:@"Képernyőfelvétel: nincs engedély"], "without the permission for the screen: they see what it waits for");
  standInScreen = true;
  [agent menu];
  check(seenAs("needs", ""), "… and that it does not any more");

  // another device of the account: it waits for a yes, and the menu says so
  run(@"phone-login.log", phone, @[ @"--login", @"anna:jelszo-12345" ]);
  NSString* phoneId = cut(@"phone-login.log", @"DEVICE");
  check(wait(5, ^{ return [[agent menu] containsString:@"Új eszköz vár a jóváhagyásodra…"]; }), "a new sign-in to the account: the menu says that it waits");
  run(@"approve.log", app, @[ @"--approve", [phoneId stringByAppendingString:@":jelszo-12345"] ]);
  check(wait(5, ^{ return ![[agent menu] containsString:@"jóváhagyásodra"]; }), "… until it has its yes");

  // who comes in: set in the app, another process
  NSArray* watch = @[ @"view", @"--server", srv, @"--code", room, @"--kind", @"remote", @"--follow-kind", @"--own-devices", @"--device-key", @"phone.key", @"--device-name", @"Anna telefonja",
                      @"--account-token-file", @"phone.token", @"--name", @"Becenév", @"--hevc" ];
  auto view = [&](NSString* name, NSArray* words, int seconds) { return cli(name, [[watch arrayByAddingObjectsFromArray:words] arrayByAddingObjectsFromArray:@[ @"--seconds", @(seconds).stringValue ]]); };
  auto told = [](NSString* name, NSString* text) { return wait(8, ^{ return [logOf(name) containsString:text]; }); };
  NSTask* v = view(@"refused.log", @[], 20);
  check(told(@"refused.log", @"Ez a gép nem engedi be ezt az eszközt") && told(@"refused.log", @"\"unpaired\":true") && [[agent says] hasPrefix:@"Elérhető: a fiókod"], "approved in the account, but this Mac lets only paired ones in: refused, and told why");
  [v terminate];
  theAppSets(@[ @"write", own, @"ownDevices", @"-bool", @"true" ]);
  check(seenAs("own", true), "allowed in the app: in force here at once");
  v = view(@"control.log", @[ @"--control", @"200", @"--keep-control", @"--hold-at-end", @"--screen", @"1", @"--type", @"Őszi eső: 1+1 😀" ], 30);
  check(log(@"CONTROL on") && says(@"Anna telefonja irányítja ezt a Macet") && seenAs("busy", "Anna telefonja"), "the phone comes in without pairing, and controls: named by the device, here and in the others' lists");
  check(wait(5, ^{ return [agent pressed] > 200; }) && [[agent menu] containsString:@"Irányítás visszavétele|Kapcsolat bontása"], "what it does arrives; the menu can end it");
  // another of its screens, and what the phone's keyboard writes; then that screen is unplugged
  // (a program's arguments may go there with their accents apart: the same text, as people read it)
  check(wait(8, ^{ return [[agent typed] compare:@"Őszi eső: 1+1 😀"] == NSOrderedSame; }), "the text typed on the phone arrives as text");
  if ([[agent typed] compare:@"Őszi eső: 1+1 😀"] != NSOrderedSame) printf("      it was: '%s'\n", [agent typed].UTF8String);
  check(standInShown == 12 && standInPointed == 12 && standInShows == 1 && log(@"SCREEN 2/2") && told(@"control.log", @"\"screen\":1,\"screens\":2,\"type\":\"screens\""),
        "the phone asks for the other screen: its picture is taken, and the pointer goes there");
  const auto both = standInDisplays;
  auto plugged = [](std::vector<MacDisplay> now) {
    standInDisplays = now;
    [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidChangeScreenParametersNotification object:NSApp];
  };
  plugged({both[0]});
  check(standInShown == 11 && standInPointed == 11 && told(@"control.log", @"\"screen\":0,\"screens\":1"), "that screen is unplugged: the main one takes its place, and the phone hears of it");
  const int shows = standInShows;
  plugged(both);
  check(standInShows == shows && standInShown == 11 && told(@"control.log", @"\"screen\":0,\"screens\":2"), "plugged in again: only the choice is back");
  plugged({{11, "1. képernyő (1920×1080) – fő", 1920, 1080}, both[1]});
  check(standInShows == shows + 1 && standInShown == 11, "the shared one gets another size: its picture starts again in that");
  plugged(both);
  theAppSets(@[ @"write", own, @"agentControl", @"-bool", @"false" ]);
  check(log(@"CONTROL off disabled") && says(@"Elérhető – most Anna telefonja nézi") && told(@"control.log", @"\"why\":\"disabled\""), "control turned off in the app: over at once, it only watches");
  theAppSets(@[ @"write", own, @"agentControl", @"-bool", @"true" ]);
  check([agent choose:@"Kapcsolat bontása"] && log(@"DISMISSED ok") && says(@"Elérhető: a fiókod") && told(@"control.log", @"kiléptetett"), "sent out from the menu: it is gone, and is told so");
  [v terminate];

  // files: none until the app turns them on – and then in the folders given there, shown in the menu, stopped here or there
  NSFileManager* fm = NSFileManager.defaultManager;
  NSString *given = [standInFolder() stringByAppendingPathComponent:@"Asztal"], *taken = [@(realpath(getenv("SS_DIR"), nullptr)) stringByAppendingPathComponent:@"telefon"];
  [fm createDirectoryAtPath:taken withIntermediateDirectories:YES attributes:nil error:nil];
  NSMutableData* film = [NSMutableData dataWithLength:24000000]; // (more than what may be on its way at once)
  arc4random_buf(film.mutableBytes, film.length);
  [film writeToFile:[given stringByAppendingPathComponent:@"Nagy film.mov"] atomically:YES];
  [@"titok" writeToFile:[standInFolder() stringByAppendingPathComponent:@"titok.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
  const std::string place = places::id(U(given));
  NSPipe* phoneAsks = [NSPipe pipe];
  auto ask = [&](const Json& r) { [phoneAsks.fileHandleForWriting writeData:[S(r.dump() + "\n") dataUsingEncoding:NSUTF8StringEncoding]]; };
  auto get = [&](int n, const char* name) { return Json::object().set("do", "get").set("ask", n).set("place", place).set("way", Json::array()).set("names", Json::array().push(name)).set("to", U(taken)); };
  v = cli(@"files.log", [watch arrayByAddingObjectsFromArray:@[ @"--files", @"phone-notes", @"--disk-mbps", @"6", @"--seconds", @"45" ]], phoneAsks);
  auto fromMac = [&](NSString* text) { return told(@"files.log", text); };
  check(fromMac(@"\"why\":\"off\"") && says(@"Elérhető – most Anna telefonja nézi"), "files are not turned on: the phone is told so");
  theAppSets(@[ @"write", own, @"agentPlaces", @"-string", S(places::text({{U(given), "Közös"}})) ]);
  theAppSets(@[ @"write", own, @"agentFiles", @"-bool", @"true" ]);
  check(fromMac(@"\"files\":true") && fromMac(@"\"name\":\"Közös\""), "turned on in the app: the phone sees that folder, without coming in again");
  ask(get(1, "Nagy film.mov"));
  __block NSString* menu = @"";
  check(says(@"nézi · fájlmásolás folyik") && log(@"FILES begin") && wait(5, ^{ return [(menu = [agent menu]) containsString:@"Asztal → Anna telefonja"]; }) && [menu containsString:@"Átvitel leállítása"],
        "a film goes to the phone: said here, with the way to stop it");
  printf("      (menu: %s)\n", menu.UTF8String);
  check([agent choose:@"Átvitel leállítása"] && fromMac(@"\"why\":\"stopped\"") && log(@"FILES end") && says(@"Elérhető – most Anna telefonja nézi") && ![[agent menu] containsString:@"Átvitel leállítása"],
        "stopped from the menu: over at once, and the phone is told why");
  check(![fm fileExistsAtPath:[taken stringByAppendingPathComponent:@"Nagy film.mov"]], "… there is no file under its name yet");
  NSString* made = nil;
  for (NSString* l in [logOf(@"files.log") componentsSeparatedByString:@"\n"])
    if ([l hasPrefix:@"FILES "] && [l containsString:@"\"what\":\"made\""]) made = S(Json::parse(U([l substringFromIndex:6]))["id"].str(""));
  ask(Json::object().set("do", "go").set("id", U(made)));
  check(wait(15, ^{ return [[fm contentsAtPath:[taken stringByAppendingPathComponent:@"Nagy film.mov"]] isEqualToData:film]; }), "it goes on when the phone wants it to: all of it, byte for byte");
  ask(Json::object().set("do", "get").set("ask", 2).set("place", place).set("way", Json::array().push("..")).set("names", Json::array().push("titok.txt")).set("to", U(taken)));
  check(fromMac(@"\"why\":\"name\"") && ![fm fileExistsAtPath:[taken stringByAppendingPathComponent:@"titok.txt"]],
        "a file beside that folder: not for the phone");
  theAppSets(@[ @"write", own, @"agentView", @"-bool", @"false" ]);
  check(says(@"Anna telefonja kapcsolódott, a képernyőt nem látja") && fromMac(@"nem engedi a képernyő nézését"), "the screen is not to be seen any more: the phone stays, and is told");
  [@"kicsi" writeToFile:[given stringByAppendingPathComponent:@"kicsi.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
  ask(get(3, "kicsi.txt"));
  check(wait(8, ^{ return [fm fileExistsAtPath:[taken stringByAppendingPathComponent:@"kicsi.txt"]]; }), "… files are allowed apart from it");
  theAppSets(@[ @"write", own, @"agentView", @"-bool", @"true" ]);
  check(says(@"Elérhető – most Anna telefonja nézi"), "(to be seen again)");
  ask(get(4, "Nagy film.mov").set("way", Json::array()));
  check(wait(5, ^{ return [logOf(@"files.log") containsString:@"\"what\":\"ask\""]; }), "the same film once more: the phone is asked, nothing is written over");
  theAppSets(@[ @"write", own, @"agentFiles", @"-bool", @"false" ]);
  check(wait(5, ^{ return [logOf(@"files.log") componentsSeparatedByString:@"\"why\":\"off\""].count > 2; }), "files turned off in the app: no more, at once");
  [v terminate];
  [phoneAsks.fileHandleForWriting closeFile];
  check(says(@"Elérhető: a fiókod"), "(it leaves)");

  // one clipboard with whoever controls this Mac (the test's own one here, a made-up one there), on until it is turned off
  auto board = StandInPasteboard.generalPasteboard;
  auto copyHere = [&](NSString* text) {
    [board clearContents];
    [board setString:text forType:NSPasteboardTypeString];
  };
  theAppSets(@[ @"write", own, @"agentFiles", @"-bool", @"true" ]);
  copyHere(@"ez még a kapcsolat előttről van");
  NSPipe* phoneDoes = [NSPipe pipe];
  auto does = [&](NSString* json) { [phoneDoes.fileHandleForWriting writeData:[[json stringByAppendingString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding]]; };
  v = cli(@"clip.log", [watch arrayByAddingObjectsFromArray:@[ @"--files", @"clip-notes", @"--clip", @"--control", @"200", @"--keep-control", @"--seconds", @"45" ]], phoneDoes);
  auto fromHere = [&](NSString* text) { return told(@"clip.log", text); };
  check(says(@"Anna telefonja irányítja") && log(@"CLIPBOARD with Anna telefonja") && [[agent menu] containsString:@"Közös a vágólap vele: Anna telefonja|Közös vágólap kikapcsolása"], "the phone controls this Mac: they have one clipboard, the menu says with whom, and can end it");
  __block long presses = -1;
  wait(10, ^{ // (what --control presses is over)
    const long now = [agent pressed];
    const bool still = now == presses && now > 200;
    presses = now;
    runFor(0.3);
    return still;
  });
  does(@"{\"drive\":true}");
  copyHere(@"a Macen másolva: őű 😀");
  check(fromHere(@"\"text\":\"a Macen másolva: őű 😀\"") && ![logOf(@"clip.log") containsString:@"kapcsolat előttről"], "copied here: it is on the phone's clipboard, too; what was copied before it came is not");
  presses = [agent pressed];
  does(@"{\"board\":{\"text\":\"a telefonon másolva\"}}");
  does(@"{\"keys\":\"+227 +25 -25 -227\"}");
  check(wait(8, ^{ return [copied() isEqualToString:@"a telefonon másolva"] && [agent pressed] >= presses + 4; }), "copied on the phone, pasted here: this Mac's clipboard has it before the keys are pressed");
  [board clearContents];
  [board writeObjects:@[ [NSURL fileURLWithPath:[given stringByAppendingPathComponent:@"kicsi.txt"]], [NSURL fileURLWithPath:[standInFolder() stringByAppendingPathComponent:@"titok.txt"]] ]];
  check(fromHere(@"\"kicsi.txt\"") && fromHere(@"\"outside\":1") && ![logOf(@"clip.log") containsString:@"titok.txt"], "files copied here: the one in a folder that is allowed can be taken there – of the other one only that there is one");
  check([agent choose:@"Közös vágólap kikapcsolása"] && told(@"clip.log", @"\"why\":\"off\"") && !agentClipOn() && wait(5, ^{ return ![[agent menu] containsString:@"Közös a vágólap"]; }), "ended from the menu: over at once, the phone hears it, and it stays off");
  copyHere(@"ez már csak a Macé");
  runFor(1.2);
  check(![logOf(@"clip.log") containsString:@"ez már csak a Macé"] && says(@"Anna telefonja irányítja"), "… what is copied here from then on stays here; the phone still controls");
  theAppSets(@[ @"write", own, @"agentClipboard", @"-bool", @"true" ]);
  check(wait(8, ^{ return [[agent menu] containsString:@"Közös a vágólap vele"]; }), "turned on in the app: shared again, without coming in once more");
  copyHere(@"ez megint mindkettőé");
  check(fromHere(@"ez megint mindkettőé"), "… so what is copied goes there again");
  [v terminate];
  [phoneDoes.fileHandleForWriting closeFile];
  check(says(@"Elérhető: a fiókod") && ![[agent menu] containsString:@"Közös a vágólap"], "it leaves: this Mac's clipboard is its own");
  theAppSets(@[ @"write", own, @"agentFiles", @"-bool", @"false" ]);

  // taken back while it controls
  v = view(@"again.log", @[ @"--control", @"200", @"--keep-control" ], 30);
  check(says(@"Anna telefonja irányítja") && [agent choose:@"Irányítás visszavétele"] && log(@"CONTROL off taken") && says(@"Elérhető – most Anna telefonja nézi"), "control taken back from the menu: it watches on");
  [agent screenLocked];
  check(says(@"Elérhető, a képernyő zárolva") && seenAs("locked", true), "the screen locked: the others see it");
  [agent screenUnlocked];
  check(says(@"Anna telefonja nézi") && seenAs("locked", false), "… and that it is open again");
  theAppSets(@[ @"write", own, @"ownDevices", @"-bool", @"false" ]);
  check(says(@"Elérhető: a fiókod") && told(@"again.log", @"\"unpaired\":true") && seenAs("own", false), "not allowed any more: out at once");
  [v terminate];

  // the owner wants to be asked first
  theAppSets(@[ @"write", own, @"ownDevices", @"-bool", @"true" ]);
  check([agent choose:@"Az eszközeim kérdés nélkül irányíthatják"] && seenAs("own", true), "(the menu's switch: asked each time from now on)");
  when(^{ return asks(@"Anna telefonja szeretné irányítani ezt a Macet"); }, ^{ press(@"Engedem"); });
  v = view(@"asked.log", @[ @"--control", @"200", @"--keep-control" ], 30);
  check(log(@"CONTROL-ANSWER yes") && says(@"Anna telefonja irányítja"), "the owner is asked, says yes: it controls");
  [v terminate];
  check(says(@"Elérhető: a fiókod"), "(it leaves)");
  __block NSTask* gone = view(@"leaves.log", @[ @"--control", @"200", @"--keep-control" ], 30);
  __block bool up = false;
  when(^{ return asks(@"Anna telefonja szeretné irányítani ezt a Macet"); }, ^{
    up = true;
    [gone terminate];
  });
  check(log(@"CONTROL-CLOSED") && up && !NSApp.modalWindow && [[logged() componentsSeparatedByString:@"CONTROL-ANSWER"] count] == 2, "it leaves while the question is up: that closes, unanswered");
  check([agent choose:@"Az eszközeim kérdés nélkül irányíthatják"] && [NSUserDefaults.standardUserDefaults boolForKey:@"agentUnattended"], "(not asked any more)");
  theAppSets(@[ @"write", own, @"ownDevices", @"-bool", @"false" ]);

  // a device paired from the menu, and the pairing taken back in the app
  run(@"tablet-login.log", @[ @"account", @"--server", srv, @"--device-key", @"tablet.key", @"--device-name", @"Tablet", @"--token-file", @"tablet.token" ], @[ @"--login", @"anna:jelszo-12345" ]);
  answer(@"A szoba linkje a vágólapon van", @"OK");
  check([agent choose:@"Eszköz párosítása…"] && [copied() containsString:[room stringByAppendingString:@"."]], "pairing opened from the menu: the link is on the clipboard");
  __block bool code = false;
  when(^{ return asks(@"Tablet párosítást kér ezzel a Mackel"); }, ^{
    code = [question() rangeOfString:@"Ellenőrző kód: [0-9]{3} ?[0-9]{3}" options:NSRegularExpressionSearch].length > 0;
    press(@"Engedem");
  });
  v = cli(@"tablet.log", @[ @"view", @"--server", srv, @"--code", [copied() componentsSeparatedByString:@"#"].lastObject, @"--kind", @"remote", @"--follow-kind", @"--pair", @"--trust-file", @"tablet.trust",
                            @"--device-key", @"tablet.key", @"--device-name", @"Tablet", @"--account-token-file", @"tablet.token", @"--hevc", @"--seconds", @"30" ]);
  check(says(@"Elérhető – most Tablet nézi") && code && [[NSUserDefaults.standardUserDefaults dictionaryForKey:@"agentPaired"][cut(@"tablet.log", @"DEVICE")] isEqual:@"Tablet"], "paired with a yes here: it is in, and kept");
  theAppSets(@[ @"delete", own, @"agentPaired" ]);
  check(says(@"Elérhető: a fiókod") && told(@"tablet.log", @"\"unpaired\":true"), "the pairing taken back in the app: out at once");
  [v terminate];

  // its room given up in the account: a new one
  run(@"delete.log", phone, @[ @"--delete-room", room ]);
  check(log(@"CLOSED deleted") && wait(12, ^{ return [agent code].length == 6 && ![[agent code] isEqualToString:room] && [[agent says] hasPrefix:@"Elérhető"]; }), "its room given up in the account: it makes a new one");
  room = [agent code];
  check([loadPassword(@"agent-room") hasPrefix:[room stringByAppendingString:@";"]] && wait(5, ^{ return listed(me)["room"].str() == U(room); }), "… kept, and listed");

  // the app gets a new password: every other sign-in ends, the agent's with them
  NSString* before = loadPassword(@"account-token");
  run(@"password.log", app, @[ @"--new-password", @"jelszo-12345:uj-jelszo-67890" ]);
  check(says(@"Szünetel: kijelentkeztél a fiókodból") && agent.dimmed, "another password: this sign-in is over, and it says so");
  check([loadPassword(@"account-token") isEqualToString:before], "what the app keeps is not touched");
  [agent checkToken];
  check([[agent says] hasPrefix:@"Szünetel: kijelentkeztél"], "… and the same one is not tried again");
  keepSignIn();
  [agent checkToken];
  check(says(@"Elérhető: a fiókod") && [[agent code] isEqualToString:room], "the app has kept its new one: available again, in the same room");

  // signed out in the app, and in again; then taken off the account; then a sign-in the server does not know
  savePassword(@"", nil, @"account-token");
  [agent checkToken];
  check(says(@"Szünetel: lépj be a fiókodba a Zeylu appban") && agent.dimmed, "signed out in the app: it waits for the next sign-in");
  keepSignIn();
  [agent checkToken];
  check(says(@"Elérhető: a fiókod"), "… and takes that up");
  run(@"phone-again.log", phone, @[ @"--login", @"anna:uj-jelszo-67890" ]);
  run(@"remove.log", phone, @[ @"--remove-device", [S(me) stringByAppendingString:@":uj-jelszo-67890"] ]);
  check(says(@"ezt a Macet eltávolították a fiókodból"), "taken off the account: over, and it says why");
  savePassword([@"" stringByPaddingToLength:43 withString:@"x" startingAtIndex:0], nil, @"account-token");
  [agent checkToken];
  check(says(@"a belépésed lejárt"), "a sign-in the server does not know: said so");
  check([logged() rangeOfString:@"Nincs kapcsolat a szerverrel"].length == 0, "it never said that the server is away: it was not");

  // turned off from the menu
  __block bool quit = false;
  method_setImplementation(class_getInstanceMethod(NSApplication.class, @selector(terminate:)), imp_implementationWithBlock(^(id, id) { quit = true; }));
  if (@available(macOS 13.0, *)) {
    standInLogin = SMAppServiceStatusEnabled;
    check([agent choose:@"Állandó elérés kikapcsolása"] && quit && standInLogin == SMAppServiceStatusNotRegistered, "turned off from the menu: it ends, and does not start again at the next login");
  }
  NSString* kept = [NSUserDefaults.standardUserDefaults persistentDomainForName:own].description;
  check(![kept containsString:before] && ![logged() containsString:before] && ![logged() containsString:@"uj-jelszo"], "no sign-in and no password in the settings or in the log");
  for (NSTask* t in others) [t terminate];
  [NSUserDefaults.standardUserDefaults removePersistentDomainForName:own];
  [NSFileManager.defaultManager removeItemAtPath:keys error:nil];
}

int main(int argc, char** argv) {
  @autoreleasepool {
    const bool onServer = argc > 2 && std::string(argv[1]) == "--live";
    unseen(onServer ? 100 : 30);
    journal = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    if (onServer) {
      journal = [@(getenv("SS_DIR")) stringByAppendingPathComponent:@"agent.log"];
      live(@(argv[2]));
    } else {
      questions();
      [NSFileManager.defaultManager removeItemAtPath:journal error:nil];
    }
  }
  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
