// What the app's own tests give it instead of this Mac's own: the keychain, the clipboard, the screen and its sound, the
// input that goes to it, the permissions, the folders, the login item, the place in the menu bar. Nothing of this Mac's is
// read, changed or asked for.
//
// Included before main_mac.mm, which is compiled into those tests (its own includes come first here, so that the names
// below are the app's only).
#pragma once
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreImage/CoreImage.h>
#import <QuartzCore/QuartzCore.h>
#import <Security/Security.h>
#import <ServiceManagement/ServiceManagement.h>
#import <VideoToolbox/VideoToolbox.h>
#import <objc/runtime.h>

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "clip_mac.h"
#include "files_window.h"
#include "host_mac.h"
#include "inject_mac.h"
#include "start_links.h"

/* ---- the keychain: /usr/bin/false until standInKeychain() */

static NSString* securityTool = @"/usr/bin/false";

/** A keychain of the test's own, a folder: `security`, as far as the app uses it, on files there. A file "locked" in it:
 *  nothing can be read, as while the real one is locked. */
static NSString* standInKeychain() {
  NSString* dir = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
  [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
  securityTool = [dir stringByAppendingPathComponent:@"security"];
  [@"#!/bin/bash\n"
    "# add-generic-password -U -s S -a A -w HEX | delete-generic-password -s S -a A (on the standard input: -i), find-generic-password -s S -a A -w\n"
    "cd \"$(dirname \"$0\")\"\n"
    "if [ \"$1\" = -i ]; then read -r cmd a b c d e f g; else cmd=$1; shift; a=$1; b=$2; c=$3; d=$4; fi\n"
    "[ -f locked ] && exit 36\n" // (errSecInteractionNotAllowed, as the tool ends)
    "case $cmd in\n"
    "  add-generic-password) printf '%s\\n' \"$g\" > \"$c.$e\";;\n"
    "  delete-generic-password) rm -f \"$b.$d\";;\n"
    "  find-generic-password) [ -f \"$b.$d\" ] || exit 44; cat \"$b.$d\";;\n"
    "esac\n" writeToFile:securityTool atomically:YES encoding:NSUTF8StringEncoding error:nil];
  [NSFileManager.defaultManager setAttributes:@{NSFilePosixPermissions : @0700} ofItemAtPath:securityTool error:nil];
  return dir;
}

#define SS_SECURITY_TOOL securityTool
#define SecItemCopyMatching(query, result) errSecItemNotFound
#define SecItemAdd(attributes, result) errSecNotAvailable
#define SecItemUpdate(query, attributes) errSecItemNotFound
#define SecItemDelete(query) errSecItemNotFound

/* ---- the clipboard: one of the test's own */

@interface StandInPasteboard : NSObject
@property(class, readonly) NSPasteboard* generalPasteboard;
@end
@implementation StandInPasteboard
+ (NSPasteboard*)generalPasteboard {
  static NSPasteboard* own = [NSPasteboard pasteboardWithUniqueName];
  return own;
}
@end

/** What the app has copied last ("": nothing). */
static NSString* copied() { return [StandInPasteboard.generalPasteboard stringForType:NSPasteboardTypeString] ?: @""; }

#define NSPasteboard StandInPasteboard

static ss::ClipAccess standInClip = ss::ClipAccess::Yes; // (Beillesztés más appokból)
static int standInLooks = 0;
static ss::ClipAccess standInClipAccess(id) { return standInClip; }
static void standInClipLook(id) { // (the user said: ask me)
  standInLooks++;
  if (standInClip == ss::ClipAccess::New) standInClip = ss::ClipAccess::Ask;
}
#define macClipAccess standInClipAccess
#define macClipLook standInClipLook

/* ---- the menu bar: an item that is on no screen */

@interface StandInStatusButton : NSButton
@property BOOL appearsDisabled;
@end
@implementation StandInStatusButton
@end

@interface StandInStatusItem : NSObject
@property(readonly) StandInStatusButton* button;
@property(strong) NSMenu* menu;
@end
@implementation StandInStatusItem
- (instancetype)init {
  if ((self = [super init])) _button = [[StandInStatusButton alloc] initWithFrame:NSMakeRect(0, 0, 24, 24)];
  return self;
}
@end

@interface StandInStatusBar : NSObject
@property(class, readonly) StandInStatusBar* systemStatusBar;
@end
@implementation StandInStatusBar
+ (StandInStatusBar*)systemStatusBar { return [self new]; }
- (NSStatusItem*)statusItemWithLength:(CGFloat)length { return (NSStatusItem*)[StandInStatusItem new]; }
- (void)removeStatusItem:(NSStatusItem*)item {}
@end

#define NSStatusBar StandInStatusBar

/* ---- the permissions, the screen and its sound, the input */

static bool standInScreen = true, standInAccess = true; // (Képernyőfelvétel, Kisegítő hozzáférés)
static bool standInCaptureEnded = false;

namespace ss {
// this Mac's displays, as the test has them – and what became of the choice (all on the main thread)
static std::vector<MacDisplay> standInDisplays{{11, "1. képernyő (2560×1440) – fő", 2560, 1440}, {12, "2. képernyő (1080×1920)", 1080, 1920}};
static std::vector<MacDisplay> standInListDisplays() { return standInDisplays; }
static uint32_t standInShown = 0, standInPointed = 0; // (whose picture is taken, where the pointer goes)
static int standInShows = 0;

/** The sharer's picture: none is taken. */
class StandInHost {
 public:
  using Options = MacHost::Options;
  using Info = MacHost::Info;
  explicit StandInHost(Engine&) {}
  void start(const Options& o) { standInShown = o.display; }
  void show(uint32_t display) {
    standInShown = display;
    ++standInShows;
  }
  void stop() {}
  void setStreaming(bool) {}
  void keyframe() {}
  void setBitrate(double) {}
  Info info() const {
    Info i;
    i.ended = standInCaptureEnded;
    return i;
  }
};
/** What would have been pressed here: only counted, and the text kept. */
class StandInInjector {
 public:
  void setDisplay(uint32_t display) { standInPointed = display; }
  void apply(const input::Event& e) {
    ++posted_;
    if (e.type != input::kText) return;
    std::lock_guard<std::mutex> l(mu_);
    text_ += e.text;
  }
  static std::pair<double, double> keyRepeat() { return {300, 50}; }
  std::string text() {
    std::lock_guard<std::mutex> l(mu_);
    return text_;
  }
  static std::string blocked() { return standInAccess ? "" : "permission"; }
  long posted() const { return posted_.load(); }

 private:
  std::atomic<long> posted_{0};
  std::mutex mu_;
  std::string text_;
};
}  // namespace ss

static bool standInScreenAccess() { return standInScreen; }
static bool standInTrusted(CFDictionaryRef = nullptr) { return standInAccess; }

#define listDisplays standInListDisplays
#define MacHost StandInHost
#define MacInjector StandInInjector
#define CGPreflightScreenCaptureAccess standInScreenAccess
#define CGRequestScreenCaptureAccess standInScreenAccess
#define AXIsProcessTrusted standInTrusted
#define AXIsProcessTrustedWithOptions standInTrusted

/* ---- the quiet connections of „Indítás és BIOS”: written down – and made only where a test has somebody to connect with */

namespace ss::power {
static bool standInQuietReal = false;
static std::map<std::string, Links::Says> standInQuiet; // those that are on: the room, and who hears why there is none yet
static std::shared_ptr<void> standInQuietly(EngineConfig config, const std::string& room, Links::Says says) {
  standInQuiet[room] = says;
  const std::shared_ptr<void> real = standInQuietReal ? quietly(std::move(config), room, std::move(says)) : nullptr;
  return std::shared_ptr<void>(&standInQuiet, [room, real](void*) { standInQuiet.erase(room); });
}
}  // namespace ss::power
#define quietly standInQuietly

/* ---- the folders: this one's, gone with the test – and what the app would keep about its transfers, in there too */

static NSString* standInFolder() {
  static NSString* dir = nil;
  if (dir) return dir;
  char real[PATH_MAX]; // (as the exchange names it: without the link that a temporary folder's path has in it)
  dir = [@(realpath(NSTemporaryDirectory().fileSystemRepresentation, real) ?: "/private/tmp") stringByAppendingPathComponent:[@"ss-mac-test-" stringByAppendingString:NSUUID.UUID.UUIDString]];
  for (NSString* one in @[ @"notes", @"Letöltések", @"Asztal", @"Dokumentumok" ])
    [NSFileManager.defaultManager createDirectoryAtPath:[dir stringByAppendingPathComponent:one] withIntermediateDirectories:YES attributes:nil error:nil];
  atexit([] { [NSFileManager.defaultManager removeItemAtPath:dir error:nil]; });
  return dir;
}
static NSString* standInNotes() { return [standInFolder() stringByAppendingPathComponent:@"notes"]; }
static std::vector<ss::places::Place> standInUsual() {
  std::vector<ss::places::Place> all;
  for (NSString* one in @[ @"Letöltések", @"Asztal", @"Dokumentumok" ]) all.push_back({[standInFolder() stringByAppendingPathComponent:one].UTF8String, one.UTF8String});
  return all;
}
static std::map<std::string, std::string> standInRefused; // folder → why macOS does not let it be opened
static std::atomic<int> standInTried{0};
static std::string standInTry(const std::string& path) {
  standInTried++;
  const auto no = standInRefused.find(path);
  return no == standInRefused.end() ? "" : no->second;
}

#define macFilesNotes standInNotes
#define macUsualFolders standInUsual
#define macTryFolder standInTry

/* ---- the question for a folder: answered at once, with this one (nil: Mégse) */

static NSString* standInChosen = nil;

@interface StandInOpenPanel : NSObject
@property BOOL canChooseDirectories, canChooseFiles, canCreateDirectories, allowsMultipleSelection;
@property(copy) NSString *prompt, *message;
@property(copy) NSURL* directoryURL;
@property(readonly) NSURL* URL;
@property(readonly) NSArray<NSURL*>* URLs;
@property(class) StandInOpenPanel* last;
@end
@implementation StandInOpenPanel
static StandInOpenPanel* lastPanel = nil;
+ (StandInOpenPanel*)last { return lastPanel; }
+ (void)setLast:(StandInOpenPanel*)p { lastPanel = p; }
+ (instancetype)openPanel { return lastPanel = [self new]; }
- (void)beginSheetModalForWindow:(NSWindow*)window completionHandler:(void (^)(NSModalResponse))done {
  if (standInChosen) _URL = [NSURL fileURLWithPath:standInChosen isDirectory:YES];
  _URLs = _URL ? @[ _URL ] : @[];
  dispatch_async(dispatch_get_main_queue(), ^{ done(self->_URL ? NSModalResponseOK : NSModalResponseCancel); });
}
@end

#define NSOpenPanel StandInOpenPanel

/* ---- how long a question about control waits for its answer: the app's own time, or the test's */

static double standInAnswerMs = ss::kControlAnswerMs;
#define kControlAnswerMs standInAnswerMs

/* ---- the login item: on or off here only (launchd is not asked either) */

static SMAppServiceStatus standInLogin API_AVAILABLE(macos(13.0)) = SMAppServiceStatusNotRegistered;

API_AVAILABLE(macos(13.0))
@interface StandInAppService : NSObject
@property(readonly) SMAppServiceStatus status;
@end

@implementation StandInAppService {
  bool _earlier; // (the item of the versions before: never on here)
}
+ (instancetype)agentServiceWithPlistName:(NSString*)plist {
  StandInAppService* s = [self new];
  s->_earlier = [plist hasSuffix:@".agent.plist"];
  return s;
}
+ (void)openSystemSettingsLoginItems {}
- (SMAppServiceStatus)status { return _earlier ? SMAppServiceStatusNotRegistered : standInLogin; }
- (BOOL)registerAndReturnError:(NSError**)error {
  standInLogin = SMAppServiceStatusEnabled;
  return YES;
}
- (BOOL)unregisterAndReturnError:(NSError**)error {
  if (!_earlier) standInLogin = SMAppServiceStatusNotRegistered;
  return YES;
}
- (void)unregisterWithCompletionHandler:(void (^)(NSError*))handler {
  [self unregisterAndReturnError:nil];
  handler(nil);
}
@end

#define SMAppService StandInAppService
#define SMJobCopyDictionary(domain, name) (CFDictionaryRef(nullptr))

/** A test that breaks says why and ends (no crash report is left on this Mac for it). */
static void failInWords() {
  NSSetUncaughtExceptionHandler([](NSException* e) {
    printf("FAIL  %s\n", e.description.UTF8String);
    for (NSString* line in e.callStackSymbols) printf("      %s\n", line.UTF8String);
    fflush(stdout);
    _exit(1);
  });
}
