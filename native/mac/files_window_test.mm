// The „Fájlok” window of the Mac app (files_window.mm): what the exchange tells is played, what is pressed is looked at – the
// requests it becomes, the sheets, copy and paste, dragging. No window is shown, no file is copied, the Mac's own clipboard is
// not touched. Usage: mac_files_window_test [a folder for pictures of it]
#import "files_window.h"

#import <objc/runtime.h>

#include <cmath>
#include <vector>

#include "clock.h"
#include "views_mac.h"

using namespace ss;
#include "test_kit.h"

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

static bool isFile(NSURL* u, NSString* path) { return [u.path.precomposedStringWithCanonicalMapping isEqualToString:path]; }

/** Something is dragged over a list. */
@interface Dragged : NSObject <NSDraggingInfo>
@property(strong) NSPasteboard* draggingPasteboard;
@property(strong) id draggingSource;
@end
@implementation Dragged
@synthesize draggingFormation, animatesToDestination, numberOfValidItemsForDrop, springLoadingHighlight;
- (NSWindow*)draggingDestinationWindow { return nil; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationCopy; }
- (NSPoint)draggingLocation { return NSZeroPoint; }
- (NSPoint)draggedImageLocation { return NSZeroPoint; }
- (NSImage*)draggedImage { return nil; }
- (NSInteger)draggingSequenceNumber { return 1; }
- (void)slideDraggedImageTo:(NSPoint)p {}
- (void)enumerateDraggingItemsWithOptions:(NSDraggingItemEnumerationOptions)o forView:(NSView*)v classes:(NSArray<Class>*)c searchOptions:(NSDictionary*)s usingBlock:(void (^)(NSDraggingItem*, NSInteger, BOOL*))b {}
- (void)resetSpringLoading {}
@end

int main(int argc, char** argv) {
  @autoreleasepool {
    if (argc > 1) folder = @(argv[1]);
    NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
    NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    sheetsHere();

    std::vector<Json> asked;
    auto took = [&]() { // (what was asked for since the last time, without the numbers)
      std::string all;
      for (const Json& r : asked) {
        Json one = Json::object();
        for (const auto& k : r.fields())
          if (k.first != "ask" && k.first != "hidden") one.set(k.first, k.second);
        all += (all.empty() ? "" : " ") + one.dump();
      }
      asked.clear();
      return U(S(all).precomposedStringWithCanonicalMapping); // (a file's URL has its accents apart; the exchange puts them together)
    };
    double number = -1; // (the last request's)
    SSFilesWindow* win = [[SSFilesWindow alloc] initWithHost:"pc" name:"Irodai gép" own:"Anna MacBookja" home:@"/Users/anna/Letöltések" ask:[&](const Json& r) {
      asked.push_back(r);
      if (r.has("ask")) number = r["ask"].num();
    }];
    NSPasteboard* board = [NSPasteboard pasteboardWithUniqueName];
    win.pasteboard = board;
    __block NSString* opened = @"";
    win.openFolder = ^(NSString* path) { opened = path; };
    __block NSString* now = @"";
    win.onFolder = ^(NSString* path) { now = path; };
    NSView* view = win.window.contentView;
    seen = view;
    auto tell = [&](const std::string& json) { [win event:Json::parse(json).set("type", "files")]; };
    auto answered = [&](double ask, const std::string& rows, const std::string& rest = "") {
      tell("{\"what\":\"answer\",\"ask\":" + std::to_string(long(ask)) + ",\"rows\":" + rows + ",\"end\":true" + rest + "}");
    };
    NSTableView* near = first<NSTableView>(view, ^bool(NSTableView* t) { return [t.accessibilityLabel hasPrefix:@"Ennek"]; });
    NSTableView* far = first<NSTableView>(view, ^bool(NSTableView* t) { return [t.accessibilityLabel hasPrefix:@"A másik"]; });
    auto cell = [](NSTableView* t, NSInteger row, NSInteger column) { return ((NSTableCellView*)[t viewAtColumn:column row:row makeIfNecessary:YES]).textField.stringValue; };
    auto choose = [](NSTableView* t, std::initializer_list<int> rows) {
      NSMutableIndexSet* s = [NSMutableIndexSet indexSet];
      for (int r : rows) [s addIndex:NSUInteger(r)];
      [t selectRowIndexes:s byExtendingSelection:NO];
    };
    auto key = [&](NSTableView* t, unichar c, NSEventModifierFlags f = 0) {
      NSString* s = [NSString stringWithCharacters:&c length:1];
      NSEvent* e = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:f timestamp:0 windowNumber:win.window.windowNumber context:nil characters:s
                 charactersIgnoringModifiers:s isARepeat:NO keyCode:0];
      [win.window makeFirstResponder:t];
      if (!(f & NSEventModifierFlagCommand) || ![win.window.contentView performKeyEquivalent:e]) [t keyDown:e];
    };
    auto shot = [&](NSString* name) {
      if (folder) runFor(0.2);
      draw(view.superview ?: view, name);
    };

    /* ---- the two folders */

    check([win.window.title isEqualToString:@"Fájlok – Irodai gép"] && within(view, @"Irodai gép") && within(view, @"Ez a gép: Anna MacBookja"), "both computers are named, and the window too");
    check(took() == "{\"do\":\"list\",\"here\":\"/Users/anna/Letöltések\"} {\"do\":\"state\"}", "this Mac's folder is asked for, and what the other one allows");
    check(within(view, @"Most nincs kapcsolat ezzel a géppel.") && within(view, @"Még nem másoltál semmit"), "nothing there yet: said");
    answered(1, R"([["Nyaralás","d","0",1798664700000,false],["számla.pdf","f","182000",1798699980000,false],["előadás.key","f","48000000",1798600000000,false],[".rejtett","f","12",1798600000000,true],["régi hivatkozás","l","0",1798600000000,false],["telepítő.dmg","x","734003200",1798500000000,false]])",
             R"(,"path":"/Users/anna/Letöltések","free":"11800000000")");
    check(near.numberOfRows == 6 && [cell(near, 0, 0) isEqualToString:@"Nyaralás"] && [cell(near, 2, 0) isEqualToString:@"előadás.key"] && [cell(near, 2, 1) isEqualToString:@"48 MB"] && within(view, @"Szabad hely: 11,8 GB") && within(view, @"6 elem"),
          "a folder's list: folders first, sizes, the room that is left");
    tell(R"({"what":"there","host":"pc","files":true,"os":"windows","name":"IRODAI-PC","places":[{"id":"d","name":"Letöltések","path":"C:\\Users\\anna\\Downloads","read":true,"write":true,"free":"512000000000"},{"id":"k","name":"Közös képek","path":"D:\\Képek","read":true,"write":false,"free":"64000000000"}]})");
    check(far.numberOfRows == 2 && [cell(far, 0, 0) isEqualToString:@"Letöltések  oda és vissza"] && [cell(far, 1, 0) isEqualToString:@"Közös képek  csak onnan ide"] && within(view, @"IRODAI-PC"), "the folders its owner allows, and which way");
    took();
    NSButton* there = first<NSButton>(view, ^bool(NSButton* b) { return [b.title isEqualToString:@"Másolás a másik gépre"]; });
    NSButton* here = first<NSButton>(view, ^bool(NSButton* b) { return [b.title isEqualToString:@"Másolás erre a gépre"]; });
    choose(near, {1, 2});
    check(!there.enabled && within(view, @"Nyiss meg egy mappát a másik gépen.") && within(view, @"6 elem · 2 kijelölve"), "no folder is open there: nothing can be copied yet, and it says why");
    shot(@"fajlok-1-mappak");
    choose(far, {0});
    key(far, NSCarriageReturnCharacter);
    check(took() == R"({"do":"list","host":"pc","place":"d","way":[]})", "Return opens a folder");
    answered(number, R"([["Munka","d","0",1798664700000,false],["jelentés.docx","f","20480",1798699980000,false],["zene.flac","f","31000000",1798699980000,false]])", R"(,"path":"C:\\Users\\anna\\Downloads","free":"511000000000")");
    check(there.enabled && within(view, @"Ide: IRODAI-PC: Letöltések") && within(view, @"Ide: Ez a gép: /Users/anna/Letöltések"), "… and by the buttons it can be read from where to where");
    shot(@"fajlok-2-ket-oldal");
    [there performClick:nil];
    check(took() == R"({"do":"put","from":["/Users/anna/Letöltések/előadás.key","/Users/anna/Letöltések/számla.pdf"],"host":"pc","place":"d","way":[]})" ||
              asked.empty(), "the chosen files are asked for with that folder");
    choose(far, {});
    check(!here.enabled, "nothing chosen: that button does nothing");

    // what is chosen stays chosen, wherever it comes in the list again
    choose(near, {1});
    [win event:Json::parse(R"({"type":"files","what":"transfers","list":[]})")];
    NSString* one = cell(near, 1, 0);
    [near.delegate tableView:near didClickTableColumn:near.tableColumns[1]];
    check(near.selectedRowIndexes.count == 1 && [cell(near, near.selectedRow, 0) isEqualToString:one] && [cell(near, 1, 0) isEqualToString:@"telepítő.dmg"], "ordered by size: the same file stays chosen");
    [near.delegate tableView:near didClickTableColumn:near.tableColumns[0]];

    // a file is never started from here
    took();
    choose(near, {1});
    key(near, NSCarriageReturnCharacter);
    check(took().empty(), "Return on a file: nothing is opened or started");
    key(near, NSUpArrowFunctionKey, NSEventModifierFlagCommand);
    check(took() == R"({"do":"list","here":"/Users/anna"})", "Cmd+Up: the folder above");
    answered(number, R"([["Letöltések","d","0",1798664700000,false]])", R"(,"path":"/Users/anna","free":"11800000000")");
    check([now isEqualToString:@"/Users/anna"], "the folder that is open is remembered for the next time");
    check(near.selectedRowIndexes.count == 1 && [cell(near, near.selectedRow, 0) isEqualToString:@"Letöltések"], "… and the one that was left is chosen there: it goes on from it");
    key(near, NSDownArrowFunctionKey, NSEventModifierFlagCommand);
    check(took() == R"({"do":"list","here":"/Users/anna/Letöltések"})", "Cmd+Down: into it");
    check(!near.selectedRowIndexes.count && !here.enabled && near.alphaValue == 1, "what was chosen goes with its folder, and nothing can be copied of the old rows");
    key(near, NSCarriageReturnCharacter);
    choose(near, {0});
    [here performClick:nil];
    [(id)near copy:nil];
    check(took().empty() && !here.enabled, "… not even when one of them is pressed before the new ones are here");
    wait(2, ^{ return (bool)(near.alphaValue < 1); });
    check(near.alphaValue < 0.5, "when they take long, it is seen that these are not the new folder's");
    shot(@"fajlok-2b-lassu-mappa");
    answered(number, R"([["számla.pdf","f","182000",1798699980000,false],["Nyaralás","d","0",1798664700000,false],["hiv","l","0",0,false]])", R"(,"path":"/Users/anna/Letöltések","free":"11800000000")");

    check(near.alphaValue == 1 && !near.selectedRowIndexes.count, "… until they come: nothing is chosen of them by an old name");

    /* ---- copy and paste */

    choose(near, {2});
    [win.window makeFirstResponder:near];
    [(id)near copy:nil];
    NSArray<NSURL*>* urls = [board readObjectsForClasses:@[ NSURL.class ] options:nil];
    check(urls.count == 1 && isFile(urls[0], @"/Users/anna/Letöltések/számla.pdf") && within(view, @"1 elem kijelölve."), "copied here: the Finder could paste it, too");
    [(id)far paste:nil];
    check(took() == R"({"do":"put","from":["/Users/anna/Letöltések/számla.pdf"],"host":"pc","place":"d","way":[]})", "… pasted in the other list: a transfer there");
    choose(far, {0, 1});
    [(id)far copy:nil];
    NSString* text = [[board.pasteboardItems.firstObject types] componentsJoinedByString:@" "];
    check(board.pasteboardItems.count == 1 && [text isEqualToString:@"hu.mozizas.screenshare.far-rows"] && ![board stringForType:text].length, "the other computer's files are not on the clipboard: no name, no path, no content");
    [(id)near paste:nil];
    check(took() == R"({"do":"get","host":"pc","names":["Munka","jelentés.docx"],"place":"d","to":"/Users/anna/Letöltések","way":[]})", "… pasted here: a transfer to this Mac");
    [(id)far paste:nil];
    check(took().empty() && within(view, @"Nincs másolt fájl. Jelölj ki egyet ennek a gépnek az oldalán"), "… not onto the computer it is on");
    [board clearContents];
    [board writeObjects:@[ [NSURL fileURLWithPath:@"/Users/anna/Asztal/kép 1.png"] ]];
    [(id)near paste:nil];
    check(took().empty() && within(view, @"Nincs másolt fájl a másik gépről."), "copied in the Finder since: that is the last one now, the old one is not pasted late");
    [(id)far paste:nil];
    check(took() == R"({"do":"put","from":["/Users/anna/Asztal/kép 1.png"],"host":"pc","place":"d","way":[]})", "… and it goes to the other computer");
    [board clearContents];
    [board setString:@"csak szöveg" forType:NSPasteboardTypeString];
    [(id)far paste:nil];
    check(took().empty(), "a text on the clipboard is no file");

    /* ---- dragging */

    Dragged* drag = [Dragged new];
    drag.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
    id<NSTableViewDataSource> nearRows = near.dataSource, farRows = far.dataSource;
    id<NSPasteboardWriting> file = [nearRows tableView:near pasteboardWriterForRow:2], far1 = [farRows tableView:far pasteboardWriterForRow:1];
    check([(NSObject*)file isKindOfClass:NSURL.class] && isFile((NSURL*)file, @"/Users/anna/Letöltések/számla.pdf") && ![nearRows tableView:near pasteboardWriterForRow:1], "dragged out of this Mac's list: the file itself – a link is not");
    check([[(NSObject*)far1 isKindOfClass:NSPasteboardItem.class] ? [(NSPasteboardItem*)far1 types] : @[] isEqualToArray:@[ @"hu.mozizas.screenshare.far-rows" ]], "out of the other's: only a mark for this window");
    drag.draggingSource = near;
    choose(near, {2});
    check([farRows tableView:far validateDrop:drag proposedRow:0 proposedDropOperation:NSTableViewDropOn] == NSDragOperationCopy && [nearRows tableView:near validateDrop:drag proposedRow:0 proposedDropOperation:NSTableViewDropOn] == NSDragOperationNone,
          "from here to there: copied, never moved; within one list: nothing");
    [farRows tableView:far acceptDrop:drag row:-1 dropOperation:NSTableViewDropOn];
    check(took() == R"({"do":"put","from":["/Users/anna/Letöltések/számla.pdf"],"host":"pc","place":"d","way":[]})", "… dropped there: a transfer");
    drag.draggingSource = far;
    choose(far, {2});
    [nearRows tableView:near acceptDrop:drag row:-1 dropOperation:NSTableViewDropOn];
    check(took() == R"({"do":"get","host":"pc","names":["zene.flac"],"place":"d","to":"/Users/anna/Letöltések","way":[]})", "… and the other way");
    drag.draggingSource = nil; // (the Finder)
    [drag.draggingPasteboard clearContents];
    [drag.draggingPasteboard writeObjects:@[ [NSURL fileURLWithPath:@"/Volumes/Ruca/film.mkv"], [NSURL fileURLWithPath:@"/Volumes/Ruca/Képek"] ]];
    check([nearRows tableView:near validateDrop:drag proposedRow:0 proposedDropOperation:NSTableViewDropOn] == NSDragOperationNone, "from the Finder onto this Mac's own list: nothing (that is the Finder's)");
    [farRows tableView:far acceptDrop:drag row:-1 dropOperation:NSTableViewDropOn];
    check(took() == R"({"do":"put","from":["/Volumes/Ruca/film.mkv","/Volumes/Ruca/Képek"],"host":"pc","place":"d","way":[]})", "… onto the other computer's: sent there");

    /* ---- a new folder, a search, hidden files */

    [first<NSButton>(view, ^bool(NSButton* b) { return [b.toolTip hasPrefix:@"Új mappa"]; }) performClick:nil];
    check([said() containsString:@"Itt: Ez a gép: /Users/anna/Letöltések"], "a new folder: asked for its name, and said where");
    ((NSTextField*)up.accessoryView).stringValue = @" Új képek ";
    press(0);
    check(took() == R"({"do":"folder","here":"/Users/anna/Letöltések","name":"Új képek"})", "… made there");
    answered(number, "[]", R"(,"name":"Új képek")");
    took();
    key(far, '.', NSEventModifierFlagCommand | NSEventModifierFlagShift);
    check(asked.size() == 1 && asked[0]["hidden"].b(false), "hidden files, with the Finder's own keys");
    took();
    NSSearchField* look = first<NSSearchField>(view, nil);
    look.stringValue = @"nyar";
    [NSApp sendAction:look.action to:look.target from:look];
    check(took() == R"({"do":"find","here":"/Users/anna/Letöltések","text":"nyar"})", "a search in the folder that is open");
    answered(number, R"([["nyár.jpg","f","3100000",1798699980000,false,["Nyaralás","2026"]]])");
    check([cell(near, 0, 0) isEqualToString:@"nyár.jpg  Nyaralás / 2026"], "… what it finds is told with the folder it is in");
    choose(near, {0});
    [there performClick:nil];
    check(took() == R"({"do":"put","from":["/Users/anna/Letöltések/Nyaralás/2026/nyár.jpg"],"host":"pc","place":"d","way":[]})", "… and copied from there");
    shot(@"fajlok-3-kereses");

    /* ---- what is on its way */

    took();
    tell(R"({"what":"transfers","list":[
      {"id":"egy","put":true,"name":"Nyaralás","more":1,"host":"pc","hostName":"IRODAI-PC","placeName":"Letöltések","here":"","way":["Munka"],"state":"moving","why":"","files":412,"done":127,"bytes":"3400000000","safe":"1200000000","rate":48000000,"leftMs":46000},
      {"id":"ketto","put":false,"name":"zene.flac","more":0,"host":"pc","hostName":"IRODAI-PC","placeName":"Letöltések","here":"/Users/anna/Letöltések","way":[],"state":"waiting","why":"offline","files":1,"done":0,"bytes":"31000000","safe":"0"},
      {"id":"harom","put":false,"name":"jelentés.docx","more":0,"host":"pc","hostName":"IRODAI-PC","placeName":"Letöltések","here":"/Users/anna/Letöltések","way":[],"state":"done","why":"","files":1,"done":1,"bytes":"20480","safe":"20480","ended":1798699980000},
      {"id":"negy","put":true,"name":"Fotók","more":0,"host":"pc","hostName":"IRODAI-PC","placeName":"Letöltések","here":"","way":[],"state":"failed","why":"some","files":20,"done":18,"bad":2,"left":1,"bytes":"90000000","safe":"80000000","ended":1798664700000}]})");
    check(within(view, @"2 átvitel, 34%") && within(view, @"Nyaralás és még 1 elem") && within(view, @"Ez a gép → IRODAI-PC: Letöltések / Munka") && within(view, @"1,2 GB / 3,4 GB a lemezen · 127 / 412 fájl · 48 MB/s"),
          "a transfer: from where to where, how much is safely there, how fast, how long");
    check(within(view, @"Vár: Nincs kapcsolat a másik géppel.") && within(view, @"Kész, ellenőrizve: 1 fájl") && within(view, @"2 fájl nem jött át, 18 igen."), "… what it waits for; what was checked; what did not come");
    shot(@"fajlok-4-atvitelek");
    auto inCard = [&](NSString* title, NSString* action) {
      NSView* card = first<NSView>(view, ^bool(NSView* v) { return [v isKindOfClass:NSClassFromString(@"SSTransferCard")] && within(v, title); });
      return named(card, action);
    };
    [inCard(@"Nyaralás", @"Szünet") performClick:nil];
    [inCard(@"Fotók", @"A hibásak újra") performClick:nil];
    [inCard(@"jelentés.docx", @"Mappa megnyitása") performClick:nil];
    check(took() == R"({"do":"pause","id":"egy"} {"do":"retry","id":"negy"})" && [opened isEqualToString:@"/Users/anna/Letöltések"], "paused; only the failed ones again; the folder is opened, not the file");
    NSButton* stop = inCard(@"Nyaralás", @"Megszakítás");
    [stop performClick:nil];
    check(took().empty() && [said() containsString:@"Az eddig átvitt 1,2 GB félkész rész törlődik. Az eredeti fájlok megmaradnak."], "given up: it is said first what is lost with it");
    press(1);
    check(took().empty(), "… Mégse: it goes on");
    [stop performClick:nil];
    press(0);
    check(took() == R"({"do":"cancel","id":"egy"})", "… Megszakítás: given up");
    [inCard(@"zene.flac", @"Megszakítás") performClick:nil];
    check(took() == R"({"do":"cancel","id":"ketto"})" && !up, "nothing of it is there yet: given up at once");
    [inCard(@"Fotók", @"Részletek…") performClick:nil];
    tell(R"({"what":"details","id":"negy","bad":[["Fotók/1.jpg","busy"],["Fotók/2.jpg","changed"]],"left":[["Fotók/link","link"]],"leftMore":0})");
    check([said() containsString:@"Ami nem jött át: Fotók"] && [((NSTextView*)((NSScrollView*)up.accessoryView).documentView).string containsString:@"Fotók/1.jpg\nEgy másik program használja."], "which ones did not come, and why");
    press(0);
    took();
    [named(view, @"Befejezettek eltávolítása") performClick:nil];
    check(took() == R"({"do":"forget","id":"harom"} {"do":"forget","id":"negy"})", "what is over leaves the list");

    /* ---- names that are taken there */

    const std::string asking = R"({"what":"transfers","list":[{"id":"egy","put":true,"name":"Nyaralás","more":0,"host":"pc","hostName":"IRODAI-PC","placeName":"Letöltések","here":"","way":[],"state":"asking","files":4,"bytes":"400","safe":"0"}]})";
    const std::string question = R"({"what":"ask","host":"pc","id":"egy","put":true,"name":"Nyaralás","more":0,"need":"400","free":"5000000","short":false,"count":3,"list":[[1,"Nyaralás/a.jpg","3200000",1798699980000,"3100000",1798664700000,"same"],[2,"Nyaralás/b.jpg","100",1798699980000,"100",0,"same"],[3,"Nyaralás/c.jpg","100",0,"100",0,"same"]]})";
    tell(asking);
    tell(question);
    check([said() containsString:@"„a.jpg” már van a másik gépen"] && [said() containsString:@"Jön: 3,2 MB, 2026. 12. 31."] && [said() containsString:@"Ott van: 3,1 MB"], "a name that is taken there: asked, with both files' size and time");
    draw(up.window.contentView, @"fajlok-5-kerdes");
    auto option = [](NSString* title) { return first<NSButton>(up.accessoryView, ^bool(NSButton* b) { return [b.title hasPrefix:title]; }); };
    check(option(@"Mindkettő megtartása").state == NSControlStateValueOn && option(@"Felülírás").state == NSControlStateValueOff, "… what loses nothing is chosen at first");
    [option(@"Átnevezés") performClick:nil];
    NSTextField* name = first<NSTextField>(up.accessoryView, ^bool(NSTextField* t) { return t.editable; });
    check([name.stringValue isEqualToString:@"a.jpg"] && !option(@"A többire is").enabled, "… renamed: the name can be typed; not for all of them");
    name.stringValue = @"a/b.jpg";
    press(0);
    check(up && [said() containsString:@"„a.jpg”"] && within(view, @"Ilyen név nem adható") && took().empty(), "… a name that cannot be: said, and asked again");
    [option(@"Átnevezés") performClick:nil];
    first<NSTextField>(up.accessoryView, ^bool(NSTextField* t) { return t.editable; }).stringValue = @"nyár.jpg";
    press(0);
    check(up && [said() containsString:@"„b.jpg” már van"] && took().empty(), "… then the next one");
    [option(@"Felülírás") performClick:nil];
    [option(@"A többire is") performClick:nil];
    press(0);
    check(!up && took() == R"({"do":"choose","id":"egy","one":[[1,"both","nyár.jpg"],[2,"replace"]],"rest":"replace"})", "… and all the others the same way");
    tell(question);
    press(1);
    check(!up && took().empty(), "Később: it waits");
    tell(asking);
    check(!up, "… and does not come up again by itself");
    [inCard(@"Nyaralás", @"Választás…") performClick:nil];
    check(up != nil, "… only when its button is pressed");
    tell(R"({"what":"transfers","list":[{"id":"egy","put":true,"name":"Nyaralás","host":"pc","state":"cancelled","files":4,"bytes":"400","safe":"0"}]})");
    check(!up && took().empty(), "answered in another window meanwhile: this one's question goes");
    tell(asking);
    tell(R"({"what":"ask","host":"pc","id":"egy","put":false,"name":"Nyaralás","more":0,"need":"50000000000","free":"11800000000","short":true,"count":0,"list":[]})");
    check([said() containsString:@"Nincs elég szabad hely"] && [said() containsString:@"50 GB kellene, és 11,8 GB a szabad"] && [up.buttons[0].title isEqualToString:@"Újra megnézem"], "no room: how much it needs, before anything is written");
    press(2);
    took();

    /* ---- the rights are taken back; the window goes */

    tell(R"({"what":"there","host":"pc","files":false,"why":"off","places":[]})");
    check(within(view, @"Ezen a gépen nincs engedélyezve a fájlátvitel.") && !there.enabled && far.numberOfRows == 0, "its owner switches it off: said, its files are gone from here");
    shot(@"fajlok-6-kikapcsolva");
    [win.window setContentSize:NSMakeSize(740, 520)];
    tell(R"({"what":"there","host":"pc","files":true,"places":[{"id":"d","name":"Letöltések","read":true,"write":true}]})");
    [win.window layoutIfNeeded];
    check(NSWidth(near.enclosingScrollView.frame) > 280 && NSWidth(far.enclosingScrollView.frame) > 280 && NSHeight(near.enclosingScrollView.frame) > 100, "in the smallest window both lists can still be used");
    shot(@"fajlok-7-kicsi-ablak");
    __block int closed = 0;
    win.onClosed = ^{ closed++; };
    [win close];
    [win close];
    took();
    tell(R"({"what":"there","host":"pc","files":true,"places":[]})");
    check(closed == 1 && took().empty(), "closed: told once, and nothing is asked for any more");

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
  }
}
