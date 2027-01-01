// Zeylu for macOS – native (AppKit), without Electron or Chromium.
//
// A Mac app like the system's own: its standard controls (Liquid Glass on macOS 26), settings in
// rounded groups as in System Settings, questions in sheets, the standard About panel.
// First the account: until one is made or signed in to, nothing else shows – but the field for a temporary
// invitation, which lets a guest watch. Home: the account's computers (Gépek), rooms (Szobák), sharing the screen (display,
// quality, system sound), watching a room (code or link). Sharing: the room code and link, the viewers with
// their connection and latency. Watching: the window grows, the picture fills it, a floating glass bar over it
// that fades away (F / double click: full screen, S: statistics, M: mute), the control panel at its left
// (K: which computer the mouse and keyboard drive, what is on, what was switched off, when and why) and the
// chat at its right (C). The server is always mozizas.hu.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreImage/CoreImage.h>
#import <Security/Security.h>
#import <ServiceManagement/ServiceManagement.h>
#import <ApplicationServices/ApplicationServices.h>
#import <VideoToolbox/VideoToolbox.h>

#include <algorithm>
#include <climits>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <iterator>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sysexits.h>

#include "clock.h"
#include "disk.h"
#include "engine.h"
#include "exchange.h"
#include "host_mac.h"
#include "../common/control_panel.h"
#include "../common/file_places.h"
#include "../common/hid_keys.h"
#include "../common/pointer.h"
#include "capture_mac.h"
#include "channel.h"
#include "account_words.h"
#include "computers.h"
#include "room_code.h"
#include "update_feed.h"
#include "view_mode.h"
#include "views_mac.h"
#include "clip_mac.h"
#include "clip_words.h"
#include "files_window.h"
#include "start_links.h"
#include "start_window.h"
#include "inject_mac.h"
#include "layout_mac.h"
#include "audio_out_mac.h"
#include "player_mac.h"
#include "sound_json.h"
#include "view_proof.h"
#include "ws_bench.h"

#ifndef SS_VERSION
#define SS_VERSION "2.2.0"
#endif
#ifndef SS_BUILD
#define SS_BUILD "0"
#endif

namespace ss {
std::unique_ptr<WebSocket> openMacWebSocket(const std::string& url, WebSocketEvents events);
}
using namespace ss;

// (a test build has names of its own for everything this Mac knows an app by: core/channel.h, CMakeLists.txt)
static NSString* const kFeed = SS_PICK(@"https://github.com/Shreklyx/screeen/releases/download/desktop-latest", @"");
static NSString* const kSite = SS_PICK(@"https://mozizas.hu", @""); // (a test build: its own server's)
static NSString* const kAppName = SS_PICK(@"Zeylu", @"Zeylu Teszt");

/** Which server: the live one, or another that SS_SERVER tells (tests, troubleshooting). A test build remembers what it was
 *  told, or what was typed in: launchd starts its background part, which gets nothing told. */
static std::string serverToUse() {
  const char* told = getenv("SS_SERVER");
  if (!kTestBuild) return told ? told : kDefaultServer;
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if (told) [ud setObject:S(told) forKey:@"server"];
  NSString* kept = [ud stringForKey:@"server"];
  return kept.length ? U(kept) : kDefaultServer;
}
// closing the sharing's window, quitting while sharing: its room waits for the app
static NSString* const kKeptText = @"A szoba 10 percig megmarad, a nézők várnak benne: ha addig újra elindítod a Zeylut, ugyanott folytatódik a megosztás. "
                                   @"Végleg a Megosztás vége gombbal zárhatod be.";

// the compact window: content width, margins (the title bar is part of the window's content)
static const CGFloat kHomeWidth = 420, kHostWidth = 440, kSide = 30, kTop = 46, kBottom = 26;

struct Quality {
  const char* name;
  const char* hint;
  int w, h, fps;
  bool lossless = false; // the lossless picture (SLP1) instead of H.265
};
// the lossless picture: its own switch on the share screen ("Veszteségmentes kép"), always the original size
static const Quality kLosslessQuality = {"Eredeti RGB · 60 FPS", "Veszteségmentes kép (SLP1): eredeti méret, minden képpont pontos. Gyors hálózat kell hozzá, a hálózat az FPS-t korlátozhatja. A nézőnek is az asztali alkalmazás vagy egy WebAssemblyt futtató böngésző kell.", 0, 0, 60, true};
// the H.265 (HEVC) qualities
static const Quality kQualities[] = {
    {"4K · 60 FPS", "Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 3840, 2160, 60},
    {"4K · 120 FPS", "Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 3840, 2160, 120},
    {"1440p · 60 FPS", "Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 2560, 1440, 60},
    {"1440p · 120 FPS", "Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 2560, 1440, 120},
    {"1080p · 60 FPS", "Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 1920, 1080, 60},
    {"1080p · 120 FPS", "Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 1920, 1080, 120},
    {"720p · 60 FPS", "Választott rögzítési méret, H.265 HEVC. Az FPS hálózat- és hardverfüggő.", 1280, 720, 60},
    {"Eredeti", "A képernyő saját felbontása, H.265 HEVC, 60 FPS.", 0, 0, 60},
};

/** The H.265 quality chosen last (saved as "quality4"). H.265 is the default: with nothing saved, the
 *  screen's own size in H.265. Before: "quality3" (its first entry was the lossless picture, the rest these
 *  qualities) and "quality2" (all H.265; its first one, "Eredeti RGB", is "Eredeti" now). */
static NSInteger savedQuality() {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  NSInteger n = NSInteger(std::size(kQualities));
  auto clamp = [n](NSInteger i) { return std::min(std::max<NSInteger>(i, 0), n - 1); };
  if ([ud objectForKey:@"quality4"]) return clamp([ud integerForKey:@"quality4"]);
  NSString* old = [ud objectForKey:@"quality3"] ? @"quality3" : [ud objectForKey:@"quality2"] ? @"quality2" : nil;
  if (old && [ud integerForKey:old] > 0) return clamp([ud integerForKey:old] - 1);
  return n - 1;
}

/** The picture switch saved last: on = lossless (before: the first entry of "quality3"). */
static BOOL savedLossless() {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if ([ud objectForKey:@"lossless"]) return [ud boolForKey:@"lossless"];
  return [ud objectForKey:@"quality3"] && [ud integerForKey:@"quality3"] == 0;
}

/* ------------------------------------------------ the password in the Keychain */

// The keychain ties an item to the build that saved it: for an app signed without an Apple team its
// "partition" is the code's hash, so after every update macOS asked for the login password. The item
// is saved and read by Apple's security tool instead – one and the same program for every version of
// this app, and so never asked about. (In it: the password's UTF-8 as hex – printable, no quoting.)
// A copy of the app with another bundle id (a trial beside the installed one) keeps its own; the tests none.
#ifndef SS_SECURITY_TOOL
#define SS_SECURITY_TOOL @"/usr/bin/security"
#endif
static NSString* keychainService() {
  NSString* app = NSBundle.mainBundle.bundleIdentifier;
  return [app isEqualToString:@"hu.mozizas.screenshare.native"] ? @"hu.mozizas.screenshare" : app ?: @"hu.mozizas.screenshare.test";
}

/** /usr/bin/security with `args` (and `input` on its standard input): what it printed, its exit
 *  status in `status`, and in `errors` what it printed as errors. */
static NSString* runSecurity(NSArray<NSString*>* args, NSString* input, int* status, NSString** errors = nullptr) {
  *status = -1;
  NSTask* t = [NSTask new];
  t.executableURL = [NSURL fileURLWithPath:SS_SECURITY_TOOL];
  t.arguments = args;
  NSPipe* out = [NSPipe pipe];
  NSPipe* err = [NSPipe pipe];
  NSPipe* in = input ? [NSPipe pipe] : nil;
  t.standardOutput = out;
  t.standardError = err;
  if (in) t.standardInput = in;
  else t.standardInput = NSFileHandle.fileHandleWithNullDevice;
  // (not waitUntilExit: that runs the run loop meanwhile – events came in, and changed what the caller was working with)
  dispatch_semaphore_t ended = dispatch_semaphore_create(0);
  t.terminationHandler = ^(NSTask*) {
    dispatch_semaphore_signal(ended);
  };
  if (![t launchAndReturnError:nil]) return @"";
  if (in) {
    // (a tool that ends before it has read this: its status says so. Without `error:` that is an exception – the app's end)
    [in.fileHandleForWriting writeData:[input dataUsingEncoding:NSUTF8StringEncoding] error:nil];
    [in.fileHandleForWriting closeFile];
  }
  // (both read at once: a pipe that fills up would stop the tool)
  __block NSData* errData = nil;
  dispatch_group_t g = dispatch_group_create();
  dispatch_group_async(g, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    errData = [err.fileHandleForReading readDataToEndOfFile];
  });
  NSData* data = [out.fileHandleForReading readDataToEndOfFile];
  dispatch_group_wait(g, DISPATCH_TIME_FOREVER);
  dispatch_semaphore_wait(ended, DISPATCH_TIME_FOREVER);
  *status = t.terminationStatus;
  if (errors) *errors = [[NSString alloc] initWithData:errData ?: [NSData data] encoding:NSUTF8StringEncoding] ?: @"";
  return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"";
}

/** false (and why in `why`) when it could not be saved. */
static bool savePassword(NSString* pw, NSString** why = nullptr, NSString* account = @"share") {
  NSData* utf8 = [pw dataUsingEncoding:NSUTF8StringEncoding];
  NSMutableString* hex = [NSMutableString stringWithCapacity:utf8.length * 2];
  for (NSUInteger i = 0; i < utf8.length; i++) [hex appendFormat:@"%02x", ((const uint8_t*)utf8.bytes)[i]];
  // on its standard input (`-i`), not on the command line, where other programs could see it. (No -T:
  // the item's access stays the tool's own – setting it on an existing item is what asks.)
  NSString* cmd = pw.length ? [NSString stringWithFormat:@"add-generic-password -U -s %@ -a %@ -w %@\n", keychainService(), account, hex]
                            : [NSString stringWithFormat:@"delete-generic-password -s %@ -a %@\n", keychainService(), account];
  int status = 0;
  NSString* errors = @"";
  runSecurity(@[ @"-i" ], cmd, &status, &errors);
  // (-i ends well whatever a command did; a command that failed says so: "…: returned N")
  bool ok = status == 0 && (!pw.length || ![errors containsString:@"returned"]); // (nothing to delete: fine)
  if (why) *why = errors;
  return ok;
}

/** What is kept there: the account's sign-in ("account-token"), this Mac's own key ("device-key"), the agent's
 *  room – and from before the accounts the sharing password ("share": see accountEvent). Empty: nothing is kept – or
 *  (`unread`) it could not be looked at: the keychain is locked, or macOS refuses. */
static NSString* loadPassword(NSString* account = @"share", bool* unread = nullptr) {
  int status = 0;
  NSString* hex = [runSecurity(@[ @"find-generic-password", @"-s", keychainService(), @"-a", account, @"-w" ], nil, &status)
      stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
  if (unread) *unread = status != 0 && status != 44; // (44: the tool's word for "no such item")
  if (status != 0 || hex.length % 2) return @"";
  NSMutableData* utf8 = [NSMutableData dataWithLength:hex.length / 2];
  for (NSUInteger i = 0; i < utf8.length; i++) {
    unsigned byte = 0;
    if (sscanf([hex substringWithRange:NSMakeRange(i * 2, 2)].UTF8String, "%2x", &byte) != 1) return @"";
    ((uint8_t*)utf8.mutableBytes)[i] = (uint8_t)byte;
  }
  return [[NSString alloc] initWithData:utf8 encoding:NSUTF8StringEncoding] ?: @"";
}

/** The item earlier versions saved themselves (each version in a partition of its own): removed –
 *  never read, which is what asked for the login password. Without any question: where it would
 *  take one, it stays. */
static void dropOldPassword() {
  if (kTestBuild) return; // (the released app's)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  Boolean ui = true;
  SecKeychainGetUserInteractionAllowed(&ui);
  SecKeychainSetUserInteractionAllowed(false);
  NSDictionary* q = @{(__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword, (__bridge id)kSecAttrService : @"ScreenShare", (__bridge id)kSecAttrAccount : @"share"};
  SecItemDelete((__bridge CFDictionaryRef)q);
  SecKeychainSetUserInteractionAllowed(ui);
#pragma clang diagnostic pop
}

/** The passwords of rooms, from before the accounts: not used any more, so not kept either (once). */
static void dropRoomPasswords() {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if ([ud boolForKey:@"roomPasswordsDropped"]) return;
  [ud setBool:YES forKey:@"roomPasswordsDropped"];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    savePassword(@"", nullptr, @"room-access");
    savePassword(@"", nullptr, @"watch-access");
  });
}

/** The sharing password, from before the accounts: needed no more once one is signed in to (once – an old server asks again). */
static void dropSharePassword() {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if ([ud boolForKey:@"sharePasswordDropped"]) return;
  [ud setBool:YES forKey:@"sharePasswordDropped"];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    savePassword(@"");
  });
}

/* ------------------------------------------------ the rooms this app is in: rooms = {code: {host, token, pid, at}} */

// kept in its settings while it is in them: after a crash, an update or the Mac restarting the app goes
// back into them (the server keeps a room this long for its sharer)
static const double kRoomKeepS = 600;

struct SavedRoom {
  std::string code, token;
  bool host = false;
  int pid = 0;
  double at = 0; // (seconds since 1970: when the app was last surely in it)
};

static void saveRoom(const std::string& code, bool host, const std::string& token) {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  NSMutableDictionary* rooms = [[ud dictionaryForKey:@"rooms"] mutableCopy] ?: [NSMutableDictionary dictionary];
  rooms[S(code)] = @{@"host" : @(host), @"token" : S(token), @"pid" : @(getpid()), @"at" : @(NSDate.date.timeIntervalSince1970)};
  [ud setObject:rooms forKey:@"rooms"];
}

static void forgetRoom(const std::string& code) {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  NSMutableDictionary* rooms = [[ud dictionaryForKey:@"rooms"] mutableCopy];
  if (code.empty() || !rooms[S(code)]) return;
  [rooms removeObjectForKey:S(code)];
  [ud setObject:rooms forKey:@"rooms"];
}

static std::vector<SavedRoom> savedRooms() {
  std::vector<SavedRoom> out;
  NSDictionary* rooms = [NSUserDefaults.standardUserDefaults dictionaryForKey:@"rooms"];
  for (NSString* code in rooms) {
    NSDictionary* r = rooms[code];
    if (![r isKindOfClass:NSDictionary.class]) continue;
    SavedRoom s;
    s.code = U(code);
    s.host = [r[@"host"] boolValue];
    s.token = [r[@"token"] isKindOfClass:NSString.class] ? U(r[@"token"]) : "";
    s.pid = [r[@"pid"] intValue];
    s.at = [r[@"at"] doubleValue];
    out.push_back(s);
  }
  return out;
}

/** Is that process another copy of this app, still running (its rooms are its own)? */
static bool otherCopy(int pid) {
  if (pid <= 0 || pid == getpid()) return false;
  NSRunningApplication* a = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
  return a && !a.terminated && [a.bundleIdentifier isEqualToString:NSBundle.mainBundle.bundleIdentifier];
}

/** Quitting because the Mac shuts down, restarts or logs out (not ⌘Q): the quit event's reason. */
static bool systemQuit() {
  auto code = [](const char* s) { return FourCharCode(uint8_t(s[0])) << 24 | FourCharCode(uint8_t(s[1])) << 16 | FourCharCode(uint8_t(s[2])) << 8 | FourCharCode(uint8_t(s[3])); };
  NSAppleEventDescriptor* e = NSAppleEventManager.sharedAppleEventManager.currentAppleEvent;
  if (!e || e.eventClass != code("aevt") || e.eventID != code("quit")) return false;
  FourCharCode why = [e attributeDescriptorForKeyword:code("why?")].typeCodeValue;
  return why == code("shut") || why == code("rest") || why == code("rlgo") || why == code("logo");
}

/* ------------------------------------------------ this Mac's own signature (sign_local.sh) */

// macOS keeps what was allowed (screen and sound recording, the local network) for the app's signing
// identity. The builds are signed ad hoc – another identity for every version – so the
// app signs itself, and each update, with an identity of this Mac's own: asked once, remembered.
static NSString* const kSigningName = @"Screen Share Local Signing";

/** The signature of the app on the disk (nil: it cannot be read). */
static NSDictionary* appSignature() {
  SecStaticCodeRef code = nullptr;
  if (SecStaticCodeCreateWithPath((__bridge CFURLRef)NSBundle.mainBundle.bundleURL, kSecCSDefaultFlags, &code) != errSecSuccess || !code) return nil;
  CFDictionaryRef info = nullptr;
  const OSStatus got = SecCodeCopySigningInformation(code, kSecCSSigningInformation, &info);
  CFRelease(code);
  return got == errSecSuccess && info ? CFBridgingRelease(info) : nil;
}

static bool signedLocally() {
  NSArray* certs = appSignature()[(__bridge id)kSecCodeInfoCertificates];
  CFStringRef name = nullptr;
  if (!certs.count || SecCertificateCopyCommonName((__bridge SecCertificateRef)certs[0], &name) != errSecSuccess || !name) return false;
  const bool mine = [(__bridge NSString*)name isEqualToString:kSigningName];
  CFRelease(name);
  return mine;
}

/** What launchd starts for the always-available agent is to the byte what was built (its copy among the resources):
 *  macOS starts no other one (starter/starter.c). An update put in by a version up to 2.2.147 has it signed anew. */
static bool starterAsBuilt() {
  NSString *kept = [NSBundle.mainBundle pathForResource:@"Zeylu" ofType:nil], *used = [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"Contents/MacOS/Zeylu"];
  return !kept || [NSFileManager.defaultManager contentsEqualAtPath:kept andPath:used];
}

/** Opened from its disk image, or from where macOS puts a downloaded app for the moment: not installed (yet). */
static bool notInstalled() {
  NSString* app = NSBundle.mainBundle.bundlePath;
  return [app hasPrefix:@"/Volumes/"] || [app containsString:@"/AppTranslocation/"];
}

/** The helper, copied out of the app first: the app it is in gets replaced while it runs. */
static NSString* signingHelper() {
  NSString* src = [NSBundle.mainBundle pathForResource:@"sign_local" ofType:@"sh"];
  NSString* dst = [NSTemporaryDirectory() stringByAppendingPathComponent:@"screenshare-sign.sh"];
  [NSFileManager.defaultManager removeItemAtPath:dst error:nil];
  return src && [NSFileManager.defaultManager copyItemAtPath:src toPath:dst error:nil] ? dst : nil;
}

/** What sign_local.sh and the app leave for each other around an update. */
static NSString* updateState(NSString* name) {
  NSString* dir = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
  return [[dir stringByAppendingPathComponent:@"Screen Share"] stringByAppendingPathComponent:name];
}

/** Why the last update did not go in (nil: it did, or there was none). Told once. */
static NSString* updateOutcome() {
  NSString* file = updateState(@"update-outcome");
  NSString* why = [NSString stringWithContentsOfFile:file encoding:NSUTF8StringEncoding error:nil];
  if (why) [NSFileManager.defaultManager removeItemAtPath:file error:nil];
  return [why stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

static NSString* updateFailureText(NSString* why) {
  NSString* what = [why isEqualToString:@"package"]     ? @"A letöltött csomag sérült, vagy nem a Zeylu csomagja."
                   : [why isEqualToString:@"signature"] ? @"Az új verziót nem sikerült aláírni ezen a Macen."
                   : [why isEqualToString:@"place"]     ? @"Az új verzió nem fért el a lemezen, vagy a Zeylu fájljai zárolva vannak."
                   : [why isEqualToString:@"start"]     ? @"Az új verzió nem indult el."
                                                        : @"Az új verzió nem került a helyére.";
  return [NSString stringWithFormat:@"%@ Megmaradt az eddigi, működő verzió (%@).", what, @SS_VERSION];
}

/** Once the app has quit: `fresh` (an update; nil: a signed copy of this one) in its place, signed with
 *  this Mac's identity; then started again. If that cannot be done, this version stays and starts again. */
static bool swapAfterQuit(NSString* fresh) {
  NSString* helper = signingHelper();
  if (!helper) return false;
  NSString* pid = [NSString stringWithFormat:@"%d", NSProcessInfo.processInfo.processIdentifier];
  [NSTask launchedTaskWithLaunchPath:@"/bin/bash" arguments:@[ helper, @"swap", pid, NSBundle.mainBundle.bundlePath, fresh ?: @"-", @"1" ]];
  return true;
}

/* ------------------------------------------------ a large choice (Megosztás): a symbol, what it is, one sentence */

@interface SSChoice : NSButton
- (instancetype)initWithTitle:(NSString*)title text:(NSString*)text symbol:(NSString*)sym target:(id)target action:(SEL)action tag:(NSInteger)tag;
@end

@implementation SSChoice {
  BOOL _over;
}
- (instancetype)initWithTitle:(NSString*)title text:(NSString*)text symbol:(NSString*)sym target:(id)target action:(SEL)action tag:(NSInteger)tag {
  if ((self = [super initWithFrame:NSZeroRect])) {
    self.title = @"";
    self.bordered = NO;
    self.imagePosition = NSNoImage;
    [self setButtonType:NSButtonTypeMomentaryChange];
    self.target = target;
    self.action = action;
    self.tag = tag;
    self.translatesAutoresizingMaskIntoConstraints = NO;
    self.wantsLayer = YES;
    self.layer.cornerRadius = 12;
    self.layer.borderWidth = 1;
    self.accessibilityLabel = [NSString stringWithFormat:@"%@. %@", title, text];
    NSImageView* icon = [NSImageView imageViewWithImage:symbol(sym, 20)];
    icon.contentTintColor = NSColor.controlAccentColor;
    sizeTo(icon, 34, 30);
    NSStackView* words = vstack(@[ label(title, 15, NSFontWeightBold, NSColor.labelColor), label(text, 12, NSFontWeightRegular, NSColor.secondaryLabelColor, kHomeWidth - 120) ], 2);
    words.alignment = NSLayoutAttributeLeading;
    NSImageView* go = [NSImageView imageViewWithImage:symbol(@"chevron.right", 11, NSFontWeightSemibold)];
    go.contentTintColor = NSColor.tertiaryLabelColor;
    NSStackView* row = hstack(@[ icon, words, spacer(), go ], 12);
    setMargins(row, NSEdgeInsetsMake(15, 14, 15, 14));
    [self addSubview:row];
    pin(row, self);
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil]];
  }
  return self;
}
- (NSSize)intrinsicContentSize {
  return NSMakeSize(NSViewNoIntrinsicMetric, NSViewNoIntrinsicMetric); // (as tall as what is on it)
}
- (NSView*)hitTest:(NSPoint)p {
  return [super hitTest:p] ? self : nil; // (the words on it are the button, too)
}
- (void)mouseEntered:(NSEvent*)e {
  _over = YES;
  self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent*)e {
  _over = NO;
  self.needsDisplay = YES;
}
- (NSRect)focusRingMaskBounds {
  return self.bounds;
}
- (void)drawFocusRingMask {
  [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:12 yRadius:12] fill];
}
- (BOOL)wantsUpdateLayer {
  return YES;
}
- (void)updateLayer {
  const BOOL dark = [[self.effectiveAppearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]] isEqualToString:NSAppearanceNameDarkAqua];
  const CGFloat more = self.highlighted ? 0.08 : _over ? 0.045 : 0;
  self.layer.backgroundColor = [NSColor colorWithWhite:dark ? 1 : 0 alpha:(dark ? 0.075 : 0.035) + more].CGColor;
  self.layer.borderColor = [NSColor colorWithWhite:dark ? 1 : 0 alpha:dark ? 0.11 : 0.06].CGColor;
}
@end

/* ------------------------------------------------ the video view (double click: full screen) */

@interface SSVideoView : NSView
@property(copy) void (^onDoubleClick)(void);
@property(copy) void (^onMouseMove)(void);
@property(copy) void (^onPointer)(void); // the pointer came over it, moved there or left it
@end
@implementation SSVideoView {
  NSTrackingArea* _tracking;
}
- (instancetype)initWithFrame:(NSRect)r {
  if ((self = [super initWithFrame:r])) {
    self.layer = [CALayer layer]; // layer-hosting: the layer first, then wantsLayer
    self.wantsLayer = YES;
    self.layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
  }
  return self;
}
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_tracking) [self removeTrackingArea:_tracking];
  _tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil];
  [self addTrackingArea:_tracking];
}
- (void)mouseEntered:(NSEvent*)e {
  if (self.onPointer) self.onPointer();
}
- (void)mouseExited:(NSEvent*)e {
  if (self.onPointer) self.onPointer();
}
- (void)mouseMoved:(NSEvent*)e {
  if (self.onMouseMove) self.onMouseMove();
  if (self.onPointer) self.onPointer();
}
- (void)mouseDown:(NSEvent*)e {
  if (e.clickCount == 2 && self.onDoubleClick) self.onDoubleClick();
  if (self.onMouseMove) self.onMouseMove();
}
@end

/** Shown over the picture, for reading only: the clicks go to the picture under it. */
@interface SSPassThrough : NSView
@property(nonatomic, weak) NSView* pressed; // … but for this one of its views, while it shows
@end
@implementation SSPassThrough
- (NSView*)hitTest:(NSPoint)p {
  NSView* hit = self.pressed && !self.pressed.hiddenOrHasHiddenAncestor ? [super hitTest:p] : nil;
  return [hit isDescendantOf:self.pressed] ? hit : nil;
}
@end

/* ------------------------------------------------ one viewer in the sharer's list */

static NSString* pathName(const std::string& p) {
  static const std::map<std::string, std::string> names = {
      {"lan", "helyi hálózat"}, {"internet", "interneten át"}, {"relay", "a szerveren át"}, {"turn", "TURN relén át"}, {"tcp", "HTTPS-en át"}};
  auto it = names.find(p);
  return S(it == names.end() ? p : it->second);
}

static NSColor* latencyColor(double ms) {
  return ms < 40 ? NSColor.systemGreenColor : ms < 90 ? NSColor.systemOrangeColor : NSColor.systemRedColor;
}

@interface SSViewerRow : NSView
- (void)update:(const Json&)v;
@end

@implementation SSViewerRow {
  NSView* _dot;
  NSTextField *_name, *_sub, *_stats;
}
- (instancetype)init {
  if ((self = [super initWithFrame:NSZeroRect])) {
    self.translatesAutoresizingMaskIntoConstraints = NO;
    _dot = makeDot(NSColor.systemGreenColor);
    _name = label(@"", 13, NSFontWeightMedium, NSColor.labelColor);
    _sub = label(@"", 11, NSFontWeightRegular, NSColor.secondaryLabelColor);
    [_sub setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    _stats = label(@"", 11.5, NSFontWeightRegular, NSColor.secondaryLabelColor);
    _stats.font = [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightRegular];
    NSStackView* text = vstack(@[ _name, _sub ], 1);
    text.alignment = NSLayoutAttributeLeading;
    NSStackView* row = hstack(@[ _dot, text, spacer(), _stats ], 10);
    setMargins(row, NSEdgeInsetsMake(8, 12, 8, 12));
    [self addSubview:row];
    pin(row, self);
  }
  return self;
}

- (void)update:(const Json&)v {
  std::string state = v["state"].str("");
  bool connected = state == "connected";
  setDotColor(_dot, connected ? NSColor.systemGreenColor : state == "unsupported" ? NSColor.systemRedColor : state == "retrying" ? NSColor.systemOrangeColor : NSColor.tertiaryLabelColor);
  std::string name = v["name"].str("");
  _name.stringValue = name.empty() ? [NSString stringWithFormat:@"Néző #%d", int(v["n"].num())] : S(name);
  // the sound it gets, said (never switched silently): Opus (lossy, low delay) or lossless FLAC
  NSString* audio = v["audio"].str("") == "opus" ? @" · hang: Opus (veszteséges, gyors)" : v["audio"].str("") == "flac" ? @" · hang: FLAC (veszteségmentes)" : @"";
  if (v["audioWhy"].isString()) audio = [audio stringByAppendingFormat:@" – %@", S(v["audioWhy"].str(""))];
  if (v["guest"].b(false)) audio = [audio stringByAppendingString:@" · vendég (meghívóval), csak néz"];
  if (v["quiet"].b(false)) audio = @" · a képernyőt nem nézi"; // (it has the window about its start open)
  _sub.stringValue = connected                 ? [[@"közvetlen mód · " stringByAppendingString:pathName(v["path"].str(""))] stringByAppendingString:audio]
                     : state == "unsupported" ? [@"nem tud nézni: " stringByAppendingString:S(v["whyText"].str(""))]
                     : state == "retrying"    ? [@"kapcsolat újra… " stringByAppendingString:S(v["whyText"].str(""))]
                                              : @"kapcsolódik…";
  NSMutableAttributedString* s = [NSMutableAttributedString new];
  NSDictionary* plain = @{NSFontAttributeName : _stats.font, NSForegroundColorAttributeName : NSColor.secondaryLabelColor};
  auto add = [&](NSString* text, NSDictionary* attrs) {
    if (s.length) [s appendAttributedString:[[NSAttributedString alloc] initWithString:@" · " attributes:plain]];
    [s appendAttributedString:[[NSAttributedString alloc] initWithString:text attributes:attrs]];
  };
  if (connected) {
    if (v["fps"].isNumber()) add([NSString stringWithFormat:@"%d FPS", int(v["fps"].num())], plain);
    if (v["droppedVideo"].num() || v["droppedAudio"].num()) add([NSString stringWithFormat:@"Kihagyva: %.0f kép, %.0f hangcsomag", v["droppedVideo"].num(), v["droppedAudio"].num()], plain);
    if (v["kbps"].isNumber()) add([NSString stringWithFormat:@"%.1f Mbit/s", v["kbps"].num() / 1000], plain);
    if (v["rtt"].isNumber()) add([NSString stringWithFormat:@"RTT %d ms", int(std::lround(v["rtt"].num()))], plain);
    if (v["lat"].isNumber()) {
      double lat = v["lat"].num();
      add([NSString stringWithFormat:@"~%d ms", int(std::lround(lat))],
          @{NSFontAttributeName : [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightSemibold], NSForegroundColorAttributeName : latencyColor(lat)});
    }
  }
  _stats.attributedStringValue = s;
}
@end

/* ------------------------------------------------ the room's chat */

/** A colour of its own for each writer – the website's and the Windows app's: hsl(hash, 80%, 74%). */
static NSColor* nameColor(const std::string& from) {
  uint32_t h = 0;
  for (unsigned char ch : from) h = h * 31 + ch;
  h *= 2654435761u; // (the golden angle apart: viewers v7 and v8 far apart)
  double hue = std::floor(double(h) / 4294967296.0 * 360.0) / 60.0, l = 0.74, c = (1 - std::fabs(2 * l - 1)) * 0.8;
  double x = c * (1 - std::fabs(std::fmod(hue, 2.0) - 1)), m = l - c / 2;
  const double v[6][3] = {{c, x, 0}, {x, c, 0}, {0, c, x}, {0, x, c}, {x, 0, c}, {c, 0, x}};
  const double* p = v[std::min(5, int(hue))];
  return [NSColor colorWithSRGBRed:p[0] + m green:p[1] + m blue:p[2] + m alpha:1];
}

static NSColor* chatAccent() { return [NSColor colorWithSRGBRed:0xF7 / 255.0 green:0x4F / 255.0 blue:0x9F / 255.0 alpha:1]; }

/** A box of the chat. Put the cursor in one, and what is typed is for it – not for the computer driven from this window. */
@interface SSChatBox : NSTextField
@property(nonatomic, copy) void (^onFocus)(void);
@end
@implementation SSChatBox
- (BOOL)becomeFirstResponder {
  const BOOL got = [super becomeFirstResponder];
  if (got && self.onFocus) self.onFocus();
  return got;
}
@end

/** The chat (sharing and watching): the messages – the newest at the bottom, selectable –, the box to
 *  write in with a send button, the name under it, a note (too fast, not sent…). */
@interface SSChatView : NSView <NSTextFieldDelegate>
@property(nonatomic, copy) void (^onSend)(NSString* text);
@property(nonatomic, copy) void (^onName)(NSString* name);
@property(nonatomic, copy) void (^onFocus)(void); // (one of its boxes is being written in)
- (instancetype)initWithEmpty:(NSString*)empty;
- (void)history:(const Json&)list;
- (void)add:(const Json&)m;
- (void)note:(NSString*)text lasting:(BOOL)lasting;
- (void)serverName:(NSString*)name;
- (void)restore:(NSString*)text;
- (void)clear;
- (void)focusInput;
- (NSString*)shown;
- (void)typeAndSend:(NSString*)text;
@end

@implementation SSChatView {
  NSScrollView* _scroll;
  NSTextView* _list;
  SSChatBox *_input, *_name;
  NSTextField *_note, *_empty;
  std::deque<NSUInteger> _lengths; // each message's characters in the list (the oldest go after 200)
  NSTimer* _noteTimer;
  NSDateFormatter* _clock;
}

- (instancetype)initWithEmpty:(NSString*)empty {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  self.translatesAutoresizingMaskIntoConstraints = NO;
  _clock = [NSDateFormatter new];
  _clock.dateFormat = @"HH:mm";
  _scroll = [NSScrollView new];
  _scroll.translatesAutoresizingMaskIntoConstraints = NO;
  _scroll.drawsBackground = NO;
  _scroll.hasVerticalScroller = YES;
  _scroll.autohidesScrollers = YES;
  _list = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 300, 100)];
  _list.editable = NO;
  _list.selectable = YES;
  _list.drawsBackground = NO;
  _list.textContainerInset = NSMakeSize(8, 8);
  _list.verticallyResizable = YES;
  _list.horizontallyResizable = NO;
  _list.autoresizingMask = NSViewWidthSizable;
  _list.textContainer.widthTracksTextView = YES;
  _scroll.documentView = _list;
  _empty = label(empty, 12.5, NSFontWeightRegular, NSColor.secondaryLabelColor, 250);
  _empty.alignment = NSTextAlignmentCenter;
  _input = [SSChatBox new];
  _input.placeholderString = @"Üzenet…";
  _input.bezelStyle = NSTextFieldRoundedBezel;
  _input.delegate = self;
  _input.target = self;
  _input.action = @selector(send);
  NSButton* send = iconButton(@"paperplane.fill", self, @selector(send));
  send.toolTip = @"Küldés (Enter)";
  NSStackView* inputRow = hstack(@[ _input, send ], 8);
  _name = [SSChatBox new];
  _name.placeholderString = @"a neved a chatben";
  _name.bezelStyle = NSTextFieldRoundedBezel;
  _name.controlSize = NSControlSizeSmall;
  _name.font = [NSFont systemFontOfSize:12];
  _name.delegate = self;
  _name.stringValue = [NSUserDefaults.standardUserDefaults stringForKey:@"chatName"] ?: @"";
  __weak SSChatView* weak = self;
  _input.onFocus = _name.onFocus = ^{
    SSChatView* chat = weak;
    if (chat.onFocus) chat.onFocus();
  };
  NSStackView* nameRow = hstack(@[ label(@"Neved", 12, NSFontWeightRegular, NSColor.secondaryLabelColor), _name ], 8);
  _note = label(@"", 11.5, NSFontWeightRegular, NSColor.systemOrangeColor, 260);
  _note.hidden = YES;
  NSStackView* bottom = vstack(@[ inputRow, nameRow, _note ], 8);
  bottom.alignment = NSLayoutAttributeLeading;
  stretch(inputRow, bottom);
  stretch(nameRow, bottom);
  for (NSView* v in @[ _scroll, _empty, bottom ]) [self addSubview:v];
  [NSLayoutConstraint activateConstraints:@[
    [_scroll.topAnchor constraintEqualToAnchor:self.topAnchor], [_scroll.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
    [_scroll.trailingAnchor constraintEqualToAnchor:self.trailingAnchor], [_scroll.bottomAnchor constraintEqualToAnchor:bottom.topAnchor constant:-10],
    [bottom.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:12], [bottom.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-12],
    [bottom.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-12], [_empty.centerXAnchor constraintEqualToAnchor:_scroll.centerXAnchor],
    [_empty.centerYAnchor constraintEqualToAnchor:_scroll.centerYAnchor]
  ]];
  return self;
}

- (void)send {
  NSString* text = [_input.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
  if (!text.length) return;
  _input.stringValue = @"";
  if (self.onSend) self.onSend(text);
}

- (void)typeAndSend:(NSString*)text { // (CI)
  _input.stringValue = text;
  [self send];
}

/** Esc leaves the boxes (back to the picture's keys); the name is kept when it is left. */
- (BOOL)control:(NSControl*)c textView:(NSTextView*)tv doCommandBySelector:(SEL)command {
  if (command == @selector(cancelOperation:)) {
    [self.window makeFirstResponder:self.window.contentView];
    return YES;
  }
  return NO;
}

- (void)controlTextDidEndEditing:(NSNotification*)n {
  if (n.object != _name) return;
  NSString* name = [_name.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
  if (name.length > 24) name = [name substringToIndex:24];
  _name.stringValue = name;
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if ([name isEqualToString:[ud stringForKey:@"chatName"] ?: @""]) return;
  [ud setObject:name forKey:@"chatName"];
  if (self.onName) self.onName(name);
}

- (NSAttributedString*)line:(const Json&)m first:(BOOL)first {
  std::string from = m["from"].str();
  bool host = m["host"].b(false), mine = m["mine"].b(false);
  NSMutableParagraphStyle* para = [NSMutableParagraphStyle new];
  para.paragraphSpacingBefore = first ? 0 : 9;
  NSMutableAttributedString* s = [NSMutableAttributedString new];
  auto add = [&](NSString* text, NSDictionary* attrs) {
    NSMutableDictionary* a = [attrs mutableCopy];
    a[NSParagraphStyleAttributeName] = para;
    [s appendAttributedString:[[NSAttributedString alloc] initWithString:text attributes:a]];
  };
  if (!first) add(@"\n", @{NSFontAttributeName : [NSFont systemFontOfSize:4]});
  add(S(m["name"].str()), @{NSFontAttributeName : [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold], NSForegroundColorAttributeName : host ? chatAccent() : nameColor(from)});
  NSString* tag = host ? (mine ? @"  megosztó (te)" : @"  megosztó") : mine ? @"  (te)" : @"";
  NSDictionary* small = @{NSFontAttributeName : [NSFont systemFontOfSize:10.5], NSForegroundColorAttributeName : NSColor.tertiaryLabelColor};
  add(tag, small);
  if (m["at"].isNumber()) add([@"  " stringByAppendingString:[_clock stringFromDate:[NSDate dateWithTimeIntervalSince1970:m["at"].num() / 1000]]], small);
  // (the system's own label colour: one changed with alpha is fixed to the light look – dark on dark)
  add([@"\n" stringByAppendingString:S(m["text"].str())], @{NSFontAttributeName : [NSFont systemFontOfSize:13], NSForegroundColorAttributeName : NSColor.labelColor});
  return s;
}

- (void)history:(const Json&)list {
  [self clear];
  for (const Json& m : list.items()) [self add:m];
}

- (void)add:(const Json&)m {
  BOOL atEnd = NSMaxY(_scroll.documentVisibleRect) >= NSMaxY(_list.bounds) - 40;
  NSAttributedString* s = [self line:m first:_lengths.empty()];
  [_list.textStorage appendAttributedString:s];
  _lengths.push_back(s.length);
  if (_lengths.size() > 200) { // the oldest go (the next one's newline with it)
    NSUInteger cut = _lengths.front() + (_lengths.size() > 1 ? 1 : 0);
    _lengths.pop_front();
    if (!_lengths.empty()) _lengths.front() -= 1;
    [_list.textStorage deleteCharactersInRange:NSMakeRange(0, std::min<NSUInteger>(cut, _list.textStorage.length))];
  }
  _empty.hidden = YES;
  if (atEnd || m["mine"].b(false)) [_list scrollToEndOfDocument:nil];
}

- (void)note:(NSString*)text lasting:(BOOL)lasting {
  [_noteTimer invalidate];
  _noteTimer = nil;
  _note.stringValue = text ?: @"";
  _note.hidden = text.length == 0;
  if (!lasting && text.length) {
    __weak SSChatView* weak = self;
    _noteTimer = [NSTimer scheduledTimerWithTimeInterval:6 repeats:NO block:^(NSTimer*) { [weak note:nil lasting:NO]; }];
  }
}

- (void)serverName:(NSString*)name {
  _name.placeholderString = name.length ? name : @"a neved a chatben";
}

- (void)restore:(NSString*)text {
  if (text.length && !_input.stringValue.length) _input.stringValue = text;
}

- (void)clear {
  [_list.textStorage setAttributedString:[NSAttributedString new]];
  _lengths.clear();
  _empty.hidden = NO;
  [self note:nil lasting:NO];
  _name.stringValue = [NSUserDefaults.standardUserDefaults stringForKey:@"chatName"] ?: @""; // (maybe changed in another window)
}

- (void)focusInput {
  [self.window makeFirstResponder:_input];
}

- (NSString*)shown { // (CI: what the list shows)
  return _list.textStorage.string;
}
@end

/* ------------------------------------------------ the control panel (Kezelőpult), left of the picture */

static const CGFloat kPanelWidth = 292, kChatWidth = 300;

static NSColor* toneColor(panel::Tone t) {
  switch (t) {
    case panel::Tone::On: return NSColor.systemGreenColor;
    case panel::Tone::Remote: return NSColor.systemOrangeColor;
    case panel::Tone::Warn: return NSColor.systemYellowColor;
    case panel::Tone::Off: break;
  }
  return NSColor.secondaryLabelColor;
}

static void setText(NSTextField* l, const std::string& text) {
  NSString* s = S(text);
  if (![l.stringValue isEqualToString:s]) l.stringValue = s;
  l.hidden = !s.length;
}

/** One line of the panel: what it is, how it is (in its state's colour), and a few words under it. */
@interface SSPanelRow : NSView
- (instancetype)initWithId:(const std::string&)which;
- (void)show:(const panel::Row&)r;
@end

@implementation SSPanelRow {
  NSImageView* _icon;
  NSTextField *_title, *_state, *_detail;
  NSLayoutConstraint *_low, *_tall; // (its height: without and with the words under it)
}
- (instancetype)initWithId:(const std::string&)which {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  static const std::map<std::string, NSString*> symbols = {
      {"remote", @"desktopcomputer"}, {"mouse", @"computermouse.fill"}, {"keyboard", @"keyboard.fill"}, {"pad", @"gamecontroller.fill"},
      {"control", @"checkmark.shield.fill"}, {"files", @"folder.fill"}, {"clip", @"doc.on.clipboard.fill"}, {"picture", @"photo.fill"}, {"sound", @"speaker.wave.2.fill"}, {"access", @"person.crop.circle.fill"}};
  auto it = symbols.find(which);
  self.translatesAutoresizingMaskIntoConstraints = NO;
  _icon = [NSImageView imageViewWithImage:symbol(it == symbols.end() ? @"circle.fill" : it->second, 13)];
  sizeTo(_icon, 22, 16);
  _title = label(@"", 12.5, NSFontWeightSemibold, NSColor.labelColor);
  _state = label(@"", 12, NSFontWeightSemibold, NSColor.labelColor);
  _state.alignment = NSTextAlignmentRight;
  [_title setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
  [_state setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  _detail = label(@"", 11, NSFontWeightRegular, NSColor.secondaryLabelColor, kPanelWidth - 24 - 42 - 12);
  for (NSView* v in @[ _icon, _title, _state, _detail ]) [self addSubview:v];
  _low = [self.bottomAnchor constraintEqualToAnchor:_title.bottomAnchor constant:8];
  _tall = [self.bottomAnchor constraintEqualToAnchor:_detail.bottomAnchor constant:8];
  [NSLayoutConstraint activateConstraints:@[
    [_icon.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:12], [_icon.centerYAnchor constraintEqualToAnchor:_title.centerYAnchor],
    [_title.leadingAnchor constraintEqualToAnchor:_icon.trailingAnchor constant:8], [_title.topAnchor constraintEqualToAnchor:self.topAnchor constant:8],
    [_state.leadingAnchor constraintGreaterThanOrEqualToAnchor:_title.trailingAnchor constant:8], [_state.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-12],
    [_state.firstBaselineAnchor constraintEqualToAnchor:_title.firstBaselineAnchor],
    [_detail.leadingAnchor constraintEqualToAnchor:_title.leadingAnchor], [_detail.trailingAnchor constraintLessThanOrEqualToAnchor:self.trailingAnchor constant:-12],
    [_detail.topAnchor constraintEqualToAnchor:_title.bottomAnchor constant:2], _low
  ]];
  return self;
}
- (void)show:(const panel::Row&)r {
  setText(_title, r.title);
  setText(_state, r.state);
  setText(_detail, r.detail);
  (_detail.hidden ? _tall : _low).active = NO; // (never both at once)
  (_detail.hidden ? _low : _tall).active = YES;
  NSColor* c = toneColor(r.tone);
  _state.textColor = c;
  _icon.contentTintColor = c;
  self.accessibilityElement = YES;
  self.accessibilityRole = NSAccessibilityStaticTextRole;
  self.accessibilityLabel = S(r.title + ": " + r.state + (r.detail.empty() ? "" : ", " + r.detail));
}
@end

/** A switch of this Mac's own, and a few words under its name. */
@interface SSPanelSwitch : NSView
@property(nonatomic, readonly) NSSwitch* toggle;
- (void)show:(const panel::Option&)o;
@end

@implementation SSPanelSwitch {
  NSTextField *_title, *_detail;
}
- (instancetype)init {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  self.translatesAutoresizingMaskIntoConstraints = NO;
  const CGFloat wide = kPanelWidth - 24 - 24 - 50;
  _title = label(@"", 12.5, NSFontWeightSemibold, NSColor.labelColor, wide);
  _detail = label(@"", 11, NSFontWeightRegular, NSColor.secondaryLabelColor, wide);
  _toggle = makeSwitch(YES);
  [_toggle setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
  for (NSView* v in @[ _title, _detail, _toggle ]) [self addSubview:v];
  [NSLayoutConstraint activateConstraints:@[
    [_title.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:12], [_title.topAnchor constraintEqualToAnchor:self.topAnchor constant:8],
    [_title.trailingAnchor constraintLessThanOrEqualToAnchor:_toggle.leadingAnchor constant:-8],
    [_detail.leadingAnchor constraintEqualToAnchor:_title.leadingAnchor], [_detail.topAnchor constraintEqualToAnchor:_title.bottomAnchor constant:2],
    [_detail.trailingAnchor constraintLessThanOrEqualToAnchor:_toggle.leadingAnchor constant:-8], [_detail.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-8],
    [_toggle.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-12], [_toggle.centerYAnchor constraintEqualToAnchor:self.centerYAnchor]
  ]];
  return self;
}
- (void)show:(const panel::Option&)o {
  setText(_title, o.label);
  setText(_detail, o.detail);
  _toggle.state = o.on ? NSControlStateValueOn : NSControlStateValueOff;
  _toggle.accessibilityLabel = S(o.label);
  _toggle.toolTip = S(o.detail);
}
@end

/** Its scroll bar lies over the content, always: macOS' "always show" one (with a mouse) would take its width from the text. */
@interface SSThinScroll : NSScrollView
@end
@implementation SSThinScroll
- (void)setScrollerStyle:(NSScrollerStyle)style {
  [super setScrollerStyle:NSScrollerStyleOverlay];
}
@end

/** Which computer is driven, what is on, the switch back, the log – and the ways out. Its words and its log come
 *  from common/control_panel.h, the same as on Windows. */
@interface SSControlPanel : NSView
@property(nonatomic, copy) void (^onAction)(NSString* what); // back, start, ask, cancel, pair, give-up, files, power, take, paste-plain, clip, shortcuts – close, leave, quit
- (void)show:(const panel::View&)v log:(const panel::Panel&)p;
@end

@implementation SSControlPanel {
  NSView* _card;
  NSImageView* _cardIcon;
  NSTextField *_title, *_sub, *_last, *_log;
  SSGroup *_group, *_options;
  std::vector<std::string> _ids, _optionIds;
  std::map<std::string, SSPanelRow*> _rows;
  std::map<std::string, SSPanelSwitch*> _switches;
  NSButton *_main, *_second, *_files, *_power, *_take, *_plain;
  std::string _mainId, _secondId;
  int _revision;
}

- (instancetype)init {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  self.translatesAutoresizingMaskIntoConstraints = NO;
  self.wantsLayer = YES;
  self.layer.backgroundColor = [NSColor colorWithWhite:0.115 alpha:1].CGColor;
  _revision = -1;
  const CGFloat wide = kPanelWidth - 24;
  NSView* edge = [NSView new];
  edge.translatesAutoresizingMaskIntoConstraints = NO;
  edge.wantsLayer = YES;
  edge.layer.backgroundColor = [NSColor colorWithWhite:1 alpha:0.09].CGColor;
  NSButton* close = iconButton(@"xmark", self, @selector(close));
  close.toolTip = @"Kezelőpult bezárása (K)";
  NSStackView* head = hstack(@[ label(@"Kezelőpult", 13, NSFontWeightSemibold, NSColor.labelColor), spacer(), close ], 8);
  head.edgeInsets = NSEdgeInsetsMake(0, 16, 0, 10);

  // which computer is driven
  _cardIcon = [NSImageView new];
  sizeTo(_cardIcon, 26, 26);
  _title = label(@"", 15, NSFontWeightBold, NSColor.labelColor, wide - 24 - 34);
  _sub = label(@"", 12, NSFontWeightRegular, NSColor.labelColor, wide - 24);
  _last = label(@"", 11.5, NSFontWeightRegular, NSColor.secondaryLabelColor, wide - 24);
  NSStackView* top = hstack(@[ _cardIcon, _title, spacer() ], 8);
  NSStackView* card = vstack(@[ top, _sub, _last ], 6);
  card.alignment = NSLayoutAttributeLeading;
  card.edgeInsets = NSEdgeInsetsMake(12, 12, 12, 12);
  _card = [NSView new];
  _card.translatesAutoresizingMaskIntoConstraints = NO;
  _card.wantsLayer = YES;
  _card.layer.cornerRadius = 12;
  _card.layer.borderWidth = 1;
  [_card addSubview:card];
  pin(card, _card);

  _main = button(@"", nil, self, @selector(main));
  _main.controlSize = NSControlSizeLarge;
  _second = button(@"", nil, self, @selector(second));
  _files = button(@"", @"folder", self, @selector(files));
  _power = button(@"", @"cpu", self, @selector(power));
  _take = button(@"", @"square.and.arrow.down", self, @selector(take));
  _plain = button(@"", @"doc.plaintext", self, @selector(plain));
  for (NSButton* b in @[ _files, _power, _take, _plain ]) b.imageHugsTitle = YES;
  _group = [SSGroup new];
  _options = [SSGroup new];
  NSTextField* logHead = label(@"Napló", 12, NSFontWeightSemibold, NSColor.secondaryLabelColor);
  _log = label(@"", 11.5, NSFontWeightRegular, NSColor.labelColor, wide - 8);
  NSStackView* all = vstack(@[ _card, _main, _second, _take, _plain, _files, _power, _group, _options, logHead, _log ], 10);
  all.alignment = NSLayoutAttributeLeading;
  all.detachesHiddenViews = YES;
  [all setCustomSpacing:4 afterView:logHead];
  for (NSView* v in @[ _card, _main, _second, _take, _plain, _files, _power, _group, _options ]) stretch(v, all);
  NSView* page = [SSFlipped new];
  page.translatesAutoresizingMaskIntoConstraints = NO;
  [page addSubview:all];
  NSScrollView* scroll = [SSThinScroll new];
  scroll.translatesAutoresizingMaskIntoConstraints = NO;
  scroll.drawsBackground = NO;
  scroll.hasVerticalScroller = YES;
  scroll.autohidesScrollers = YES;
  scroll.scrollerStyle = NSScrollerStyleOverlay;
  scroll.documentView = page;

  // the ways out: the room, the app
  NSButton* leave = button(@"Kilépés a szobából", nil, self, @selector(leave));
  NSButton* quit = button(@"Kilépés az appból", nil, self, @selector(quit));
  quit.hasDestructiveAction = YES;
  NSStackView* ways = vstack(@[ leave, quit ], 8);
  stretch(leave, ways);
  stretch(quit, ways);

  for (NSView* v in @[ edge, head, scroll, ways ]) [self addSubview:v];
  [NSLayoutConstraint activateConstraints:@[
    [edge.trailingAnchor constraintEqualToAnchor:self.trailingAnchor], [edge.topAnchor constraintEqualToAnchor:self.topAnchor],
    [edge.bottomAnchor constraintEqualToAnchor:self.bottomAnchor], [edge.widthAnchor constraintEqualToConstant:1],
    [head.topAnchor constraintEqualToAnchor:self.topAnchor constant:30], [head.heightAnchor constraintEqualToConstant:34],
    [head.leadingAnchor constraintEqualToAnchor:self.leadingAnchor], [head.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
    [scroll.topAnchor constraintEqualToAnchor:head.bottomAnchor constant:4], [scroll.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
    [scroll.trailingAnchor constraintEqualToAnchor:self.trailingAnchor], [scroll.bottomAnchor constraintEqualToAnchor:ways.topAnchor constant:-10],
    [page.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor], [page.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
    [page.widthAnchor constraintEqualToConstant:kPanelWidth],
    [all.topAnchor constraintEqualToAnchor:page.topAnchor], [all.leadingAnchor constraintEqualToAnchor:page.leadingAnchor constant:12],
    [all.widthAnchor constraintEqualToConstant:wide], [all.bottomAnchor constraintEqualToAnchor:page.bottomAnchor constant:-8],
    [ways.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:12], [ways.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-12],
    [ways.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-14]
  ]];
  return self;
}

- (void)tell:(const std::string&)what {
  if (self.onAction && !what.empty()) self.onAction(S(what));
}
- (void)close { [self tell:"close"]; }
- (void)leave { [self tell:"leave"]; }
- (void)quit { [self tell:"quit"]; }
- (void)main { [self tell:_mainId]; }
- (void)second { [self tell:_secondId]; }
- (void)files { [self tell:"files"]; }
- (void)power { [self tell:"power"]; }
- (void)take { [self tell:"take"]; }
- (void)plain { [self tell:"paste-plain"]; }
- (void)switched:(NSSwitch*)sender { [self tell:U(sender.identifier)]; }

- (void)show:(const panel::View&)v log:(const panel::Panel&)p {
  const bool remote = v.tone == panel::Tone::Remote;
  NSColor* c = toneColor(v.tone);
  _card.layer.backgroundColor = [c colorWithAlphaComponent:remote ? 0.24 : 0.14].CGColor;
  _card.layer.borderColor = [c colorWithAlphaComponent:remote ? 0.9 : 0.35].CGColor;
  NSString* sym = remote ? @"desktopcomputer" : @"laptopcomputer";
  if (![_cardIcon.identifier isEqualToString:sym]) {
    _cardIcon.identifier = sym;
    _cardIcon.image = symbol(sym, 19, NSFontWeightSemibold);
  }
  _cardIcon.contentTintColor = c;
  setText(_title, v.title);
  setText(_sub, v.sub);
  setText(_last, v.last);

  std::vector<std::string> ids;
  for (const panel::Row& r : v.rows) ids.push_back(r.id);
  if (ids != _ids) { // (another kind of room: other lines)
    _ids = ids;
    NSMutableArray<NSView*>* rows = [NSMutableArray array];
    for (const std::string& id : ids) {
      if (!_rows.count(id)) _rows[id] = [[SSPanelRow alloc] initWithId:id];
      [rows addObject:_rows[id]];
    }
    [_group setRows:rows];
  }
  for (const panel::Row& r : v.rows) [_rows[r.id] show:r];

  _mainId = v.main.id;
  _main.hidden = v.main.id.empty();
  _main.title = S(v.main.label);
  _main.bezelColor = v.main.id == "back" ? NSColor.systemOrangeColor : v.main.id == "cancel" ? nil : NSColor.controlAccentColor;
  _secondId = v.second.id;
  _second.hidden = v.second.id.empty();
  _second.title = S(v.second.label);
  _files.hidden = v.files.id.empty();
  _files.title = S(v.files.label);
  _power.hidden = v.power.id.empty();
  _power.title = S(v.power.label);
  _take.hidden = _plain.hidden = YES;
  for (const panel::Action& a : v.clip) {
    NSButton* b = a.id == "take" ? _take : _plain;
    b.title = S(a.label);
    b.hidden = NO;
  }
  ids.clear();
  for (const panel::Option& o : v.options) ids.push_back(o.id);
  if (ids != _optionIds) {
    _optionIds = ids;
    NSMutableArray<NSView*>* rows = [NSMutableArray array];
    for (const std::string& id : ids) {
      SSPanelSwitch* __strong& s = _switches[id];
      if (!s) {
        s = [SSPanelSwitch new];
        s.toggle.identifier = S(id);
        s.toggle.target = self;
        s.toggle.action = @selector(switched:);
      }
      [rows addObject:s];
    }
    [_options setRows:rows];
  }
  _options.hidden = ids.empty();
  for (const panel::Option& o : v.options) [_switches[o.id] show:o];

  if (_revision == p.revision()) return;
  _revision = p.revision();
  NSMutableParagraphStyle* para = [NSMutableParagraphStyle new];
  para.tabStops = @[ [[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentLeft location:58 options:@{}] ];
  para.headIndent = 58;
  para.paragraphSpacing = 5;
  NSMutableAttributedString* s = [NSMutableAttributedString new];
  auto add = [&](const std::string& text, NSFont* font, NSColor* color) {
    [s appendAttributedString:[[NSAttributedString alloc] initWithString:S(text)
                                                              attributes:@{NSFontAttributeName : font, NSForegroundColorAttributeName : color, NSParagraphStyleAttributeName : para}]];
  };
  for (const panel::Entry& e : p.log()) {
    if (s.length) add("\n", [NSFont systemFontOfSize:11.5], NSColor.labelColor);
    add(panel::clockText(e.at) + "\t", [NSFont monospacedDigitSystemFontOfSize:11 weight:NSFontWeightMedium], NSColor.secondaryLabelColor);
    add(e.text, [NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold], e.tone == panel::Tone::Off ? NSColor.labelColor : toneColor(e.tone));
    if (!e.detail.empty()) add(" · " + e.detail, [NSFont systemFontOfSize:11.5], NSColor.secondaryLabelColor);
  }
  _log.attributedStringValue = s;
}
@end

/* ------------------------------------------------ the app */

@class SSWin;

/** The app: the menus, the About panel, updates – and its windows: any number, each sharing or
 *  watching on its own (more rooms watched at once). */
@interface SSApp : NSObject <NSApplicationDelegate>
@property(nonatomic, readonly) NSArray<SSWin*>* windows;
- (void)newWindowFrom:(SSWin*)from watch:(BOOL)watch;
- (void)windowClosed:(SSWin*)w;
- (void)installUpdate;
- (void)openWindows;
- (SSWin*)front; // (where questions go)
- (void)openDesktop:(const std::string&)computer;
@end

/** One window: home, sharing, watching. */
@interface SSWin : NSObject <NSWindowDelegate, NSTextFieldDelegate>
@property(nonatomic, readonly) NSWindow* window;
- (instancetype)initFrom:(SSWin*)from watch:(BOOL)watch;
- (NSEvent*)key:(NSEvent*)e;
- (NSEvent*)input:(NSEvent*)e; // (keys and the mouse, before the window: remote control's capture)
- (void)endSession;
- (void)agentRenewed:(NSString*)why;
- (bool)busy;
- (void)filesEvent:(const Json&)e; // (what the app's exchange tells)
- (int)filesRunning;
/** The computer that this window has a control connection with: its key ("": none). */
- (const std::string&)computer;
- (void)openDesktop:(const std::string&)computer;
- (void)leaving:(NSString*)title ok:(NSString*)ok action:(void (^)(void))action otherwise:(void (^)(void))otherwise;
- (void)ask:(NSString*)title text:(NSString*)text ok:(NSString*)ok cancel:(NSString*)cancel danger:(BOOL)danger action:(void (^)(void))action;
- (void)ask:(NSString*)title text:(NSString*)text ok:(NSString*)ok cancel:(NSString*)cancel danger:(BOOL)danger action:(void (^)(void))action otherwise:(void (^)(void))otherwise;
- (void)askFor:(NSString*)title
          text:(NSString*)text
   placeholder:(NSString*)placeholder
        secret:(BOOL)secret
            ok:(NSString*)ok
        action:(void (^)(NSString* typed))action
     otherwise:(void (^)(void))otherwise;
- (void)showUpdate:(NSString*)version;
- (void)updateBusy:(BOOL)busy failed:(BOOL)failed;
// the room kept (the app goes back into it when it starts again)
- (void)restore:(const SavedRoom&)room;
- (bool)holds:(const std::string&)code;
- (bool)sharing;
- (void)goAway:(bool)all;
- (void)leave;
- (std::string)describe; // (CI: what the window shows)
// CI (--ui-chat): watch on this server, say something in the chat, what the chat shows
- (void)testWatch:(const std::string&)code server:(const std::string&)server;
- (void)testSay:(NSString*)text;
- (NSString*)chatShown;
- (NSView*)chatPanel;
- (bool)chatReady;
@end

// Temporary invitations: how long, how many guests, how many at a time (the server checks them; guests only watch).
// Temporary read-only invitations: who (how many guests, how many at a time, a numeric access code) and how
// long. A lifetime of 0: until the sharer ends the session; -1: the sharer types it. (C strings: no object
// pointers in a struct under ARC.)
struct InviteKind { const char* name; int uses, viewers; bool numeric; };
static const InviteKind kInviteKinds[] = {
  {"Új meghívó: 1 vendég, egyszer használható", 1, 1, false},
  {"Új meghívó számkóddal: 1 vendég, egyszer használható", 1, 1, true},
  {"Új meghívó: bárki a linkkel (egyszerre 5)", 0, 5, false},
};
struct InviteLifetime { const char* name; int ttl; };
static const InviteLifetime kInviteLifetimes[] = {
  {"5 percig", 300}, {"15 percig", 900}, {"30 percig", 1800}, {"1 óráig", 3600}, {"24 óráig", 86400},
  {"Egyéni…", -1}, {"Amíg be nem fejezem a megosztást", 0},
};
static const NSInteger kInviteTag0 = 4000, kInviteShortTag = 4080, kInviteOnlyTag = 4090, kRevokeTag0 = 4100;
static NSString* const kInviteShort = @"inviteShort"; // (kept) a new one gets a code of its own, to be typed instead of the link

/* ------------------------------------------------ the account: the app's own sign-in */

// Without one the windows show only the gate (make an account, sign in, or watch as a guest with a temporary
// invitation). One for the app (every window shows it): its token in the keychain, resumed on every connection;
// this Mac is then in the account's computers (Gépek), the rooms it shares are the account's.
static NSString* const kAccountChanged = @"SSAccountChanged";
static NSString* const kShowApp = SS_PICK(@"hu.mozizas.screenshare.show", @"hu.mozizas.screenshare.teszt.show"); // (from the agent; object: the app's pid) the app was opened: its window to the front
static std::unique_ptr<Engine> gAccountEngine;
static Json gAccount;                 // signed in: {user, computers, rooms, computer, devices, device, totp, passkeys}; null: signed out
static bool gAccountBusy = false, gAccountCodeNeeded = false;
static bool gAccountResuming = false; // the sign-in kept from last time: the server has not answered yet
static bool gAccountFresh = false;    // (while kAccountChanged is told) signed in just now, with the form
static NSString *gAccountError = @"", *gAccountWait = @""; // (… and why the resuming still waits)
// A new account, as asked for (in memory only, until it is answered). A server from before open registration
// wants its sharing password with it: the one this app kept from then is tried first, else it is asked for.
static Json gRegistration;
static bool gServerPasswordTried = false, gServerPasswordWanted = false;
/** What a window asked of the account while signed in (askSignedIn), in order: told there what came of it – `why`: the
 *  account-error's code, "" when it is done. */
using AccountAnswer = void (^)(const Json& e, const std::string& why);
struct AccountAsk { std::string what; AccountAnswer answer; };
static std::deque<AccountAsk> gAccountAsks;

// The keychain keeps nothing (it is locked, or macOS refuses): the sign-in ends with the app, and this Mac would be a new
// device at every start. Said in the profile.
static bool gSignInNotKept = false, gDeviceNotKept = false;

/** This Mac's own key (made once, kept in the keychain): its id among the account's computers, and what proves it to the account's
 *  devices in its remote-desktop room. */
static const X25519& macDeviceKey() {
  static X25519 k;
  static bool kept = false;
  if (kept) return k;
  bool unread = false;
  Bytes secret = base64Decode(U(loadPassword(@"device-key", &unread)));
  if (secret.size() == 32) {
    k = X25519::fromSecret(secret.data());
    kept = true;
  } else {
    // (one that is there and cannot be read now is never written over: it is this Mac, to the account and to what is
    //  paired with it. Looked for again the next time)
    k = X25519::generate();
    kept = !unread && savePassword(S(base64Encode(k.secret.data(), 32)), nil, @"device-key");
  }
  gDeviceNotKept = !kept;
  return k;
}

static std::string macComputerId() { return base64Encode(macDeviceKey().pub.data(), 32); }

static std::string macComputerName() {
  NSString* name = NSHost.currentHost.localizedName;
  return name.length ? U(name) : "Mac";
}

/** This Mac as a device: its key and name. */
static DeviceIdentity macDevice() { return DeviceIdentity{macDeviceKey(), macComputerName()}; }

/** What this Mac tells the account of itself: its place among the computers – and which device it is. (A key that is not
 *  kept would be another computer, and another device, at every start: then neither. A sharing leaves the device to the
 *  app's own sign-in: it starts sooner.) */
static void introduce(EngineConfig& cfg, bool device) {
  const DeviceIdentity me = macDevice();
  if (gDeviceNotKept) return;
  if (device) cfg.device = me;
  cfg.computerId = base64Encode(me.key.pub.data(), 32);
  cfg.computerName = me.name;
  cfg.computerOs = "mac";
}

/* ---- who gets in to the always-available Mac, and what they may do there: set in the profile, read by the agent (which
   sees it change). Kept in the app's settings ---- */

static NSString* const kOwnDevices = @"ownDevices";     // the account's approved devices come in without pairing (nothing kept: they do not)
static NSString* const kAgentView = @"agentView";       // … may see its screen and hear its sound (nothing kept: on)
static NSString* const kAgentControl = @"agentControl"; // … and may control it; off: they only watch (nothing kept: on)
static NSString* const kAgentClip = @"agentClipboard";  // … have one clipboard with it while they control it (nothing kept: on)
static NSString* const kAgentFiles = @"agentFiles";     // … copy files, in the folders below (nothing kept: off)
static NSString* const kAgentPlaces = @"agentPlaces";   // those folders and their direction (places::text; nothing kept: the usual three)
static NSString* const kAgentPaired = @"agentPaired";   // the devices paired with this Mac: {key: name}
static NSString* const kUnattended = @"agentUnattended"; // they control it without a question here each time (nothing kept: on, as on Windows)

static bool settingOn(NSString* key, bool otherwise) {
  NSNumber* v = [NSUserDefaults.standardUserDefaults objectForKey:key];
  return [v isKindOfClass:NSNumber.class] ? v.boolValue : otherwise;
}
static bool ownDevicesComeIn() { return settingOn(kOwnDevices, false); }
static bool agentViewOn() { return settingOn(kAgentView, true); }
static bool agentControlOn() { return settingOn(kAgentControl, true); }
static bool agentClipOn() { return settingOn(kAgentClip, true); }
static bool agentFilesOn() { return settingOn(kAgentFiles, false); }

/** The folders of this Mac that those devices may use – only once the owner has switched that on, too. */
static std::vector<places::Place> agentPlaces() {
  if (NSString* kept = [NSUserDefaults.standardUserDefaults stringForKey:kAgentPlaces]) return places::from(U(kept));
  return macUsualFolders();
}

/* ---- files and one clipboard between this Mac and the account's other computers: one exchange for the app, windows and
   sessions come and go ---- */

static NSString* const kClipUse = @"clipShared";      // this Mac's clipboard is that of the computer it controls, too (nothing kept: on)
static NSString* const kShortcuts = @"ownShortcuts";  // ⌘ goes to a Windows computer as Ctrl (nothing kept: on)
static NSString* const kClipSet = @"SSClipSet";       // one of these two has changed

static NSString* const kFilesHere = @"filesHere";   // the folder of this Mac that a „Fájlok” window showed last
static NSString* const kFilesTold = @"SSFilesTold"; // gFilesTold is something new
static Json gFilesTold;
static std::shared_ptr<Exchange> gExchange;

/** asks: this Mac's user may copy from here, too (the agent only does what its owner's devices ask for). */
static std::shared_ptr<Exchange> makeExchange(bool asks, clip::Setup clipboard, void (^tell)(const Json& e)) {
  files::Setup s;
  s.notes = U(macFilesNotes());
  s.os = "mac";
  s.name = macComputerName();
  s.asks = asks;
  void (^told)(const Json&) = [tell copy];
  return std::make_shared<Exchange>(s, [told](const Json& e) {
    const std::string text = e.dump(); // (told on a thread of its own)
    dispatch_async(dispatch_get_main_queue(), ^{ told(Json::parse(text)); });
  }, std::move(clipboard));
}

/** The app's own, from its first control session on until it ends. */
static const std::shared_ptr<Exchange>& appExchange() {
  if (!gExchange) {
    gExchange = makeExchange(true, macClipboard(NSPasteboard.generalPasteboard), ^(const Json& e) {
      gFilesTold = e;
      [NSNotificationCenter.defaultCenter postNotificationName:kFilesTold object:nil];
    });
    gExchange->ask(Json::object().set("do", "clip").set("use", settingOn(kClipUse, true)));
  }
  return gExchange;
}

/** The permanent room this Mac made is gone (its account gave it up): the next sharing gets a new one. */
static void forgetPermanentRoom(const std::string& code) {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if ([[ud dictionaryForKey:@"permanentRoomCode"][@"code"] isEqual:S(code)]) [ud removeObjectForKey:@"permanentRoomCode"];
}

/* ---- always available: the login item (SMAppService, macOS 13+) and the permissions it needs ---- */

// Contents/Library/LaunchAgents in the app: launchd starts the app with --agent at login (only once the owner
// turned it on in the profile, and only for this user) and again if it crashes; quitting it ends it until the
// next login. The owner can see and switch it off in Rendszerbeállítások › Általános › Bejelentkezési elemek.
// What launchd starts is a small program that is the same in every version and becomes the app's: starter/starter.c.
static NSString* const kAgentPlist = SS_PICK(@"hu.mozizas.screenshare.always.plist", @"hu.mozizas.screenshare.teszt.always.plist");
// Up to 2.2.147 it was the app's own program, under this name: macOS keeps the code hash of the first version it saw
// under a name, and lets no other one start. So this one is only taken off, and the one above takes its place.
static NSString* const kEarlierAgentPlist = SS_PICK(@"hu.mozizas.screenshare.agent.plist", @"hu.mozizas.screenshare.teszt.agent.plist"); // (a test build never had one)

enum class LoginItem { Off, On, NeedsApproval, Unavailable, NotInstalled };

static LoginItem loginItemState() {
  // (from a disk image not even asked: macOS ties the login item to the copy of the app that asks about it, and takes it
  //  off once that copy is gone)
  if (notInstalled()) return LoginItem::NotInstalled;
  if (@available(macOS 13.0, *)) {
    for (NSString* plist in @[ kAgentPlist, kEarlierAgentPlist ]) {
      switch ([SMAppService agentServiceWithPlistName:plist].status) {
        case SMAppServiceStatusEnabled: return LoginItem::On;
        case SMAppServiceStatusRequiresApproval: return LoginItem::NeedsApproval;
        default: break; // (not registered yet; "not found" too, until it is: registering says why)
      }
    }
    return LoginItem::Off;
  }
  return LoginItem::Unavailable;
}

static NSString* const kAgentRuns = @"agentRuns";   // the code hash of the version that runs as the agent: it says so as it starts
static NSString* const kAgentAgain = @"agentAgain"; // the earlier item is off, this one not on yet: "runs", or "quit" as the owner left it
static NSString* const kAgentStay = @"agentStay";   // … when that was: the start it causes is to end at once (agentStaysQuit)
// (the main thread's; failed: not tried again until the next start; restarted: once is enough)
static bool gAgentRenewing = false, gAgentRenewFailed = false, gAgentRestarted = false;

/** This version, as macOS knows it: its code hash, in hex (nil: not signed). */
static NSString* appCodeHash() {
  static NSString* hash = [] {
    NSData* d = appSignature()[(__bridge id)kSecCodeInfoUnique];
    NSMutableString* hex = [NSMutableString string];
    for (NSUInteger i = 0; i < d.length; i++) [hex appendFormat:@"%02x", static_cast<const uint8_t*>(d.bytes)[i]];
    return hex.length ? hex : nil;
  }();
  return hash;
}

/** The agent, as launchd has it. Quit: its owner ended it from its menu ("a következő bejelentkezésig"), without an
 *  error. Refused: macOS did not let it start. Down: it ended by itself just now (launchd starts it again). */
enum class Agent { None, Runs, Quit, Refused, Down };

static Agent agentNow(NSString* plist, pid_t* pid = nullptr) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations" // (nothing newer tells how a job of launchd's ended)
  NSDictionary* job = CFBridgingRelease(SMJobCopyDictionary(kSMDomainUserLaunchd, (__bridge CFStringRef)plist.stringByDeletingPathExtension));
#pragma clang diagnostic pop
  if (!job) return Agent::None;
  if (job[@"PID"]) {
    if (pid) *pid = [job[@"PID"] intValue];
    return Agent::Runs;
  }
  const int ended = [job[@"LastExitStatus"] intValue]; // (as wait() tells it)
  return ended == 0 ? Agent::Quit : WIFEXITED(ended) && WEXITSTATUS(ended) == EX_CONFIG ? Agent::Refused : Agent::Down;
}

/** on: registered (launchd starts it now and at every login); off: unregistered (launchd stops it). */
static bool setLoginItem(bool on, NSString** why) {
  if (@available(macOS 13.0, *)) {
    NSError* err = nil;
    bool ok = true;
    if (on) {
      ok = [[SMAppService agentServiceWithPlistName:kAgentPlist] registerAndReturnError:&err];
    } else {
      for (NSString* plist in @[ kEarlierAgentPlist, kAgentPlist ]) { // (this one last: the agent itself may be asking)
        SMAppService* s = [SMAppService agentServiceWithPlistName:plist];
        if (s.status == SMAppServiceStatusEnabled || s.status == SMAppServiceStatusRequiresApproval) ok = [s unregisterAndReturnError:&err] && ok;
      }
    }
    if (!ok && why) *why = err.localizedDescription ?: @"";
    if (ok) [NSUserDefaults.standardUserDefaults removeObjectForKey:kAgentAgain];
    return ok;
  }
  if (why) *why = @"Ehhez macOS 13 vagy újabb kell.";
  return false;
}

/** The agent, as it starts: only because its login item was registered anew, though the owner had quit it until the
 *  next login? Then it ends at once, and launchd leaves it so until then. */
static bool agentStaysQuit() {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  const double at = [ud doubleForKey:kAgentStay], ago = NSDate.timeIntervalSinceReferenceDate - at;
  if (!at) return false;
  [ud removeObjectForKey:kAgentStay];
  [ud synchronize];
  return ago >= 0 && ago < 60;
}

/** Registers the login item, which starts the agent – to end at once, if its owner had `quit` it. */
static bool startAgent(bool quit, NSString** why) {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if (quit) [ud setDouble:NSDate.timeIntervalSinceReferenceDate forKey:kAgentStay];
  [ud synchronize];
  if (setLoginItem(true, why)) return true;
  [ud removeObjectForKey:kAgentStay];
  return false;
}

/** Does the agent start (another process than `before`)? Looked at for a quarter of a minute, as launchd tries again
 *  after ten seconds. Should macOS refuse it all the same (it ever saw another program under the item's name): once it
 *  has, off and on again makes it take this one. Tried `times` times. */
API_AVAILABLE(macos(13.0)) static void seeAgentStart(bool quit, pid_t before, int times, double until, void (^over)(NSString* why)) {
  pid_t pid = 0;
  const Agent now = agentNow(kAgentPlist, &pid);
  if ((now == Agent::Runs && pid != before) || (now == Agent::Quit && quit)) return over(nil);
  if (nowMs() < until) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 4), dispatch_get_main_queue(), ^{ seeAgentStart(quit, before, times, until, over); });
    return;
  }
  if (now != Agent::Refused) return over(nil); // (the profile says how it is)
  if (times <= 0) return over(@"a macOS leállította. Kapcsold ki, és egy perc múlva be.");
  [[SMAppService agentServiceWithPlistName:kAgentPlist] unregisterWithCompletionHandler:^(NSError*) {
    dispatch_async(dispatch_get_main_queue(), ^{
      NSString* why = nil;
      if (!startAgent(quit, &why)) return over(why);
      seeAgentStart(quit, 0, times - 1, nowMs() + 15000, over);
    });
  }];
}

/** After an update, as the app starts, and when it comes to the front: the agent is this version's from now on.
 *  - Turned on by a version up to 2.2.147: that login item off, this one on; the agent starts, unless its owner had quit it.
 *  - The agent still runs the earlier version: it is ended, and launchd starts it again.
 *  - macOS does not let it start: seeAgentStart.
 *  Nothing the owner has turned off or not approved, and nothing from a disk image. True: it began; `done` then gets
 *  what went wrong (nil: nothing), on the main thread. */
static bool renewLoginItem(void (^done)(NSString* why)) {
  if (@available(macOS 13.0, *)) {
    if (gAgentRenewing || gAgentRenewFailed || notInstalled()) return false;
    NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
    void (^over)(NSString*) = ^(NSString* why) {
      gAgentRenewing = false;
      gAgentRenewFailed = why != nil;
      NSLog(@"agent: this version's from now on: %@", why ?: @"ok");
      if (done) done(why);
    };
    SMAppService *item = [SMAppService agentServiceWithPlistName:kAgentPlist], *earlier = [SMAppService agentServiceWithPlistName:kEarlierAgentPlist];
    const bool earlierOn = earlier.status == SMAppServiceStatusEnabled;
    NSString* again = earlierOn ? (agentNow(kEarlierAgentPlist) == Agent::Quit ? @"quit" : @"runs") : [ud stringForKey:kAgentAgain];
    if (earlierOn || (again && loginItemState() == LoginItem::Off)) { // (off, but `again`: the app quit halfway the last time)
      gAgentRenewing = true;
      [ud setObject:again forKey:kAgentAgain];
      [ud synchronize];
      const bool quit = [again isEqualToString:@"quit"];
      void (^on)(void) = ^{
        NSString* why = nil;
        if (item.status != SMAppServiceStatusEnabled && !startAgent(quit, &why)) return over(why);
        seeAgentStart(quit, 0, 3, nowMs() + 15000, over);
      };
      // (this one on once macOS says that the earlier one is off: both would share the same room)
      if (earlierOn) [earlier unregisterWithCompletionHandler:^(NSError*) { dispatch_async(dispatch_get_main_queue(), on); }];
      else on();
      return true;
    }
    if (item.status != SMAppServiceStatusEnabled) return false;
    pid_t pid = 0;
    const Agent now = agentNow(kAgentPlist, &pid);
    if (now == Agent::Runs && !gAgentRestarted && appCodeHash() && ![appCodeHash() isEqualToString:[ud stringForKey:kAgentRuns]]) {
      gAgentRestarted = true; // (once: launchd may have another copy of the app to start)
      kill(pid, SIGTERM);     // (it did not quit by itself: launchd starts it again at once)
    } else if (now != Agent::Refused) {
      return false;
    }
    gAgentRenewing = true;
    seeAgentStart(false, pid, 3, nowMs() + 15000, over);
    return true;
  }
  return false;
}

static NSString* loginItemText(LoginItem s) {
  switch (s) {
    case LoginItem::On:
      switch (agentNow(kAgentPlist)) {
        case Agent::Quit: return @"bekapcsolva, de most nem fut, mert kiléptél belőle: a következő bejelentkezéskor indul";
        case Agent::Refused: return @"bekapcsolva, de a macOS nem engedi elindulni";
        default: return @"bekapcsolva: bejelentkezéskor indul, a menüsorban látod";
      }
    case LoginItem::NeedsApproval: return @"jóváhagyásra vár: Rendszerbeállítások › Általános › Bejelentkezési elemek";
    case LoginItem::Unavailable: return @"ezen a Macen nem érhető el (macOS 13 kell)";
    case LoginItem::NotInstalled: return @"előbb húzd a Zeylut az Alkalmazások mappába, és onnan nyisd meg";
    default: return @"kikapcsolva";
  }
}

/** Screen Recording: without it the room opens, but there is no picture. */
static bool screenRecordingAllowed() { return CGPreflightScreenCaptureAccess(); }
/** Accessibility: what controlling this Mac will need (remote control on the Mac is not ready yet). */
static bool accessibilityAllowed() { return AXIsProcessTrusted(); }

static void openPrivacyPane(NSString* which) { // "ScreenCapture" | "Accessibility" | "Pasteboard"
  [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:[@"x-apple.systempreferences:com.apple.preference.security?Privacy_" stringByAppendingString:which]]];
}

/** Why the account refused what was asked of it. */
static NSString* accountWhy(const std::string& c) { return S(home::accountWhy(c)); }

/** One request of a window, signed in: `answer` hears what came of it, on the main thread, once the lists say so too. */
static void askSignedIn(const Json& m, AccountAnswer answer) {
  if (!gAccountEngine || !gAccount.isObject()) return answer(Json(), "account");
  gAccountAsks.push_back({m["t"].str(), answer});
  gAccountEngine->account(m);
}

static void accountEvent(const Json& e) {
  const std::string type = e["type"].str(), to = e["to"].str("");
  // (what a window asked for: its answer, told there when all of this is done)
  AccountAnswer answer = nil;
  const auto asked = std::find_if(gAccountAsks.begin(), gAccountAsks.end(), [&](const AccountAsk& a) { return a.what == to; });
  if (asked != gAccountAsks.end()) {
    answer = asked->answer;
    gAccountAsks.erase(asked);
  }
  if (type == "status") { // (the server cannot be reached: said while the sign-in waits for it)
    if (!gAccountResuming) return;
    gAccountWait = S(e["text"].str(""));
  } else if (type == "account") {
    gAccountFresh = gAccountBusy && e["user"].isString();
    gAccountBusy = gAccountResuming = gAccountCodeNeeded = false;
    gAccountError = gAccountWait = @"";
    gRegistration = Json();
    if (e["user"].isString()) {
      if (e["token"].isString()) gSignInNotKept = !savePassword(S(e["token"].str()), nil, @"account-token");
      Json kept = Json::object(); // (the token only in the keychain)
      for (const char* k : {"user", "computers", "rooms", "computer", "devices", "device", "totp", "passkeys"}) kept.set(k, e[k]);
      gAccount = kept;
      dropSharePassword();
    } else {
      gAccount = Json();
      gAccountAsks.clear(); // (nobody is signed in to hear of them)
      answer = nil;
      savePassword(@"", nil, @"account-token");
      gAccountError = S(home::signedOutWhy(e["reason"].str(""), "Ezt a Macet"));
    }
  } else if (type == "computers") {
    if (gAccount.isObject()) gAccount.set("computers", e["list"]).set("rooms", e["rooms"]);
  } else if (type == "devices") {
    if (gAccount.isObject()) gAccount.set("devices", e["list"]).set("device", e["device"]);
  } else if (type == "room-deleted") {
    forgetPermanentRoom(e["code"].str(""));
  } else if (type == "account-error" && gAccount.isObject()) {
    // (said where it was asked; one nobody waits for any more is not told)
  } else if (type == "account-error") {
    const std::string c = e["code"].str("");
    const bool wrong = e["wrong"].b(false), registering = gRegistration.isObject();
    if (c == "offline" && gAccountResuming) {
      gAccountWait = @"Nem érem el a szervert. Újrapróbálom…"; // (the engine connects and resumes again by itself)
    } else if (c == "auth" && registering) {
      NSString* kept = gServerPasswordTried ? @"" : loadPassword();
      gServerPasswordTried = true;
      if (kept.length) {
        Json again = gRegistration;
        gAccountEngine->account(again.set("hostPassword", U(kept)));
        return;
      }
      gAccountBusy = false;
      gAccountError = gRegistration["hostPassword"].isString() ? @"Hibás megosztási jelszó." : @"";
      gServerPasswordWanted = true;
    } else {
      gAccountBusy = gAccountResuming = false;
      gRegistration = Json();
      if (c == "account-code" && !wrong) {
        gAccountCodeNeeded = true;
        gAccountError = @"";
      } else {
        gAccountError = S(home::gateWhy(c, registering));
      }
    }
  }
  [NSNotificationCenter.defaultCenter postNotificationName:kAccountChanged object:nil];
  gAccountFresh = false;
  if (answer) answer(e, type == "account-error" ? e["code"].str("error") : "");
}

static int gAccountRun = 0; // (an engine let go is not heard any more)

static void startAccount(const std::string& server) {
  if (gAccountEngine) return;
  EngineConfig cfg;
  cfg.server = server;
  cfg.webSocket = openMacWebSocket;
  introduce(cfg, true);
  EngineCallbacks cb;
  const int run = ++gAccountRun;
  cb.event = [run](const Json& e) {
    std::string text = e.dump();
    dispatch_async(dispatch_get_main_queue(), ^{
      if (run == gAccountRun) accountEvent(Json::parse(text));
    });
  };
  gAccountEngine.reset(new Engine(cfg, cb));
}

/** Another account instead of the sign-in kept (its server may not even answer): that one is forgotten here. */
static void dropKeptAccount() {
  ++gAccountRun;
  gAccountEngine.reset();
  gAccountResuming = false;
  gAccountWait = gAccountError = @"";
  savePassword(@"", nil, @"account-token");
  [NSNotificationCenter.defaultCenter postNotificationName:kAccountChanged object:nil];
}

/** At the start: the sign-in kept. */
static void resumeAccount(const std::string& server) {
  static bool done = false;
  if (done) return;
  done = true;
  std::string token = U(loadPassword(@"account-token"));
  if (token.empty()) return;
  gAccountResuming = true;
  startAccount(server);
  gAccountEngine->account(Json::object().set("t", "account-resume").set("token", token));
}

/** Signing in, a new account: the server's answer comes as an event. */
static void askAccount(const std::string& server, const Json& m) {
  startAccount(server);
  gAccountBusy = true;
  gAccountError = @"";
  gAccountEngine->account(m);
  [NSNotificationCenter.defaultCenter postNotificationName:kAccountChanged object:nil];
}

/** The room in what was typed or pasted (common/room_code.h). */
static std::string parseCode(NSString* text) { return roomcode::read(U(text)); }
static std::string codeOnly(const std::string& room) { return roomcode::only(room); }
static bool asGuest(const std::string& room) { return roomcode::guest(room); }

/** What is open at home: one of the three tabs, or the profile. */
enum : NSInteger { kComputersPane, kRoomsPane, kSharePane, kProfilePane };
/** Megosztás: the choices, a game's two – and what was chosen. */
enum class Share : NSInteger { Choices, Games, Screen, LocalGame, RemoteDesktop, RemoteGame };

/** Gépek, as this Mac sees them: the computers it is paired with let it in whatever the account says of its devices. */
static std::vector<home::Computer> accountComputers() {
  NSDictionary* paired = [NSUserDefaults.standardUserDefaults dictionaryForKey:@"computers"];
  return home::computers(gAccount, [paired](const std::string& id) { return [paired[S(id)] isKindOfClass:NSString.class]; });
}

/** This computer opens over the whole screen (chosen at the computer, kept on this Mac). */
static bool opensFull(const std::string& id) { return [[NSUserDefaults.standardUserDefaults arrayForKey:@"fullScreenComputers"] containsObject:S(id)]; }
static void setOpensFull(const std::string& id, bool on) {
  NSMutableArray* all = [([NSUserDefaults.standardUserDefaults arrayForKey:@"fullScreenComputers"] ?: @[]) mutableCopy];
  [all removeObject:S(id)];
  if (on) [all addObject:S(id)];
  [NSUserDefaults.standardUserDefaults setObject:all forKey:@"fullScreenComputers"];
}

/** Everything that watches: a window with its picture, and the quiet connections of „Indítás és BIOS”. */
static EngineConfig watching(const std::string& server) {
  EngineConfig cfg;
  cfg.server = server;
  cfg.webSocket = openMacWebSocket;
  cfg.accountToken = U(loadPassword(@"account-token")); // (an account's control room lets in its own devices)
  cfg.hevcDecode = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC);
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  // the room decides whether it is a control room; there only our paired computers (and pairing with the link)
  cfg.followRoomKind = true;
  cfg.device = macDevice();
  cfg.ownDevices = true; // (… or the account's own, where both are approved ones and that computer wants them)
  cfg.pairedDevice = [](const std::string& pub) -> std::optional<std::string> {
    NSString* name = [NSUserDefaults.standardUserDefaults dictionaryForKey:@"computers"][S(pub)];
    if (![name isKindOfClass:NSString.class]) return std::nullopt;
    return U(name);
  };
  cfg.exchange = appExchange(); // (files, one clipboard, its own start: in a control session)
  cfg.ownShortcuts = settingOn(kShortcuts, true);
  return cfg;
}

/* ------------------------------------------------ „Indítás és BIOS” of the account's computers */

/** Their windows (start_window.h), and the connections those need (core/start_links.h): one for the app, from the first time
 *  on that one of them is looked at. */
@interface SSStarts : NSObject
- (void)open:(const std::string&)computer;
/** The account's list, or what the app's windows are connected with, has changed. */
- (void)settle;
- (SSStartWindow*)windowOf:(const std::string&)computer; // (tests)
@end

static SSStarts* gStarts;
static SSStarts* starts() {
  if (!gStarts) gStarts = [SSStarts new];
  return gStarts;
}

@implementation SSStarts {
  std::unique_ptr<power::Links> _links;
  std::map<std::string, SSStartWindow*> _open;
  std::map<std::string, Json> _told; // what the exchange told of each last
}

- (instancetype)init {
  if (!(self = [super init])) return nil;
  power::Links::Setup s;
  s.open = [](const std::string& room, power::Links::Says says) {
    return power::quietly(watching(serverToUse()), room, [says](const std::string why) { dispatch_async(dispatch_get_main_queue(), ^{ says(why); }); });
  };
  s.ask = [](const Json& request) { appExchange()->ask(request); };
  __weak SSStarts* weak = self;
  s.changed = [weak](const std::string& computer) { [weak show:computer]; };
  _links = std::make_unique<power::Links>(std::move(s));
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(settle) name:kAccountChanged object:nil];
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(told) name:kFilesTold object:nil];
  appExchange()->ask(Json::object().set("do", "power")); // (what is known of them from before)
  [self settle];
  return self;
}

- (void)dealloc {
  [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)settle {
  std::set<std::string> taken;
  id app = NSApp.delegate;
  if ([app isKindOfClass:SSApp.class])
    for (SSWin* w in ((SSApp*)app).windows)
      if (![w computer].empty()) taken.insert([w computer]);
  _links->account(gAccount, std::move(taken));
  for (const auto& w : std::map<std::string, SSStartWindow*>(_open)) { // (a copy: one that goes takes itself out)
    if ([self known:w.first]) [self show:w.first];
    else [w.second close];
  }
}

/** It is one of the account's others. */
- (const home::Computer*)known:(const std::string&)computer {
  static std::vector<home::Computer> all;
  all = accountComputers();
  for (const home::Computer& c : all)
    if (c.id == computer && !c.own) return &c;
  return nullptr;
}

- (void)open:(const std::string&)which {
  const std::string computer = which; // (a copy: the blocks below outlive the call, and of a reference they keep only the address)
  if (![self known:computer]) return;
  SSStartWindow* __strong& w = _open[computer];
  if (!w) {
    w = [[SSStartWindow alloc] initWithHost:computer];
    __weak SSStarts* weak = self;
    w.onAction = ^(const std::string& what, bool near) { [weak asked:what near:near of:computer]; };
    w.onClosed = ^{ [weak closed:computer]; };
    _links->look(computer, true);
  }
  SSStartWindow* window = w;
  [self show:computer];
  [window open];
}

- (void)closed:(const std::string&)computer {
  SSStartWindow* window = _open[computer];
  _open.erase(computer);
  _links->look(computer, false);
  dispatch_async(dispatch_get_main_queue(), ^{ (void)window; }); // (once its close has finished)
}

- (SSStartWindow*)windowOf:(const std::string&)computer {
  const auto w = _open.find(computer);
  return w == _open.end() ? nil : w->second;
}

- (void)show:(const std::string&)computer {
  const auto w = _open.find(computer);
  const home::Computer* c = [self known:computer];
  if (w == _open.end() || !c) return;
  const auto told = _told.find(computer);
  Json of = told == _told.end() ? Json::object() : told->second;
  const std::string says = _links->says(computer);
  if (!says.empty()) of.set("says", says);
  [w->second show:of name:c->name online:_links->online(computer)];
}

- (void)told {
  if (gFilesTold["type"].str("") != "power" || gFilesTold["what"].str("") != "of") return;
  const Json e = gFilesTold;
  const std::string computer = e["host"].str("");
  _told[computer] = e;
  _links->told(e);
  [self show:computer];
}

- (void)asked:(const std::string&)what near:(bool)near of:(const std::string&)computer {
  Json r = Json::object().set("do", "power").set("host", computer);
  if (what == "wake") return _links->wake(computer);
  if (what == "open") return [(SSApp*)NSApp.delegate openDesktop:computer];
  if (what == "check" || what == "done") r.set(what, true);
  else if (what == "restart") r.set("restart", "windows");
  else if (what == "firmware") r.set("restart", "firmware").set("near", near);
  else return;
  appExchange()->ask(r);
}
@end

@implementation SSWin {
  NSWindow* _window;
  NSView *_stage, *_current;
  NSView *_home, *_host, *_viewer;
  NSStackView *_homeContent, *_hostContent;
  NSPoint _anchor; // where the compact window's top centre goes back to after watching
  bool _anchored, _homeAfterFullScreen;
  // home: the gate (no account yet), then the three tabs – Gépek, Szobák, Megosztás – and the profile beside them
  NSImageView* _homeIcon;
  NSTextField *_homeTitle, *_homeSub;
  NSStackView* _nav;
  NSSegmentedControl* _tabs;
  NSButton* _profileButton;
  NSInteger _pane; // what is open (kComputersPane …)
  NSStackView *_computersPane, *_roomsPane, *_sharePane, *_profilePane;
  bool _signedIn; // (what the home screen shows now)
  bool _localGame; // this sharing: a game played here
  bool _keptRoom;  // … in the permanent room: its code stays when the sharing ends
  // the gate: a new account or signing in (name, password, the code if asked), or a guest's invitation
  NSStackView *_gatePane, *_gateForm, *_gateWait;
  NSSegmentedControl* _gateTabs;
  int _gateShape; // which fields are up: 0 new account, 1 sign-in, 2 with a code
  NSProgressIndicator* _gateSpinner;
  NSTextField *_gateWaitText, *_accUser, *_accCode, *_accHint, *_accError;
  NSSecureTextField *_accPass, *_accAgain;
  SSGroup* _accForm;
  NSView *_accUserRow, *_accPassRow, *_accAgainRow, *_accCodeRow;
  NSButton* _accButton;
  NSStackView* _guestPane;
  NSTextField *_guestLink, *_guestError;
  NSButton* _guestButton;
  // signed in: the account's computers (Gépek), the rooms they share (Szobák); the profile: who is signed in, this
  // Mac always available
  SSGroup *_accWho, *_computers, *_rooms;
  NSTextField* _computersHint;
  SSGroup* _notice;   // above Gépek: a device waits for a yes – or this one does
  SSGroup* _devices;  // the devices the account is signed in on, and what an approved one may do
  NSTextField *_devicesTitle, *_devicesNote;
  bool _fullAtPicture; // this computer opens over the whole screen: once, when its picture is here
  SSGroup* _agentGroup; // always available: the login item, who comes in and what they may do, the permissions it needs
  NSSwitch *_ownSwitch, *_viewSwitch, *_controlSwitch, *_clipSwitch, *_filesSwitch;
  NSView *_ownRow, *_viewRow, *_controlRow, *_clipRow, *_filesRow;
  NSTextField* _alwaysNote;
  SSGroup* _places;     // the folders those devices may use
  NSTextField *_placesTitle, *_placesNote;
  std::map<std::string, std::string> _placeWhy; // … the ones that cannot be opened now, and why (disk::word)
  SSGroup* _paired;     // the devices paired with this Mac
  NSTextField* _pairedTitle;
  NSTextField* _accNote;
  NSTextField* _code;
  NSSwitch* _audio;
  NSSwitch* _lossless;  // the picture: lossless (SLP1) instead of H.265
  NSSwitch* _permanent; // a permanent room: always the same code
  // sharing, step by step: what for (a game: who plays), then the picture and the start
  Share _share;
  NSStackView *_shareChoices, *_shareGames, *_shareSetup, *_shareOther;
  NSTextField *_shareTitle, *_shareWho, *_otherTitle, *_otherText;
  NSButton *_otherButton, *_shareBack;
  std::string _watchRoom; // the room being watched, as given (code.key~invitation)
  NSPopUpButton *_displayPopup, *_qualityPopup;
  NSTextField *_qualityHint, *_shareError, *_joinError;
  NSButton *_shareButton, *_joinButton, *_updateButton;
  std::vector<MacDisplay> _displays;
  MacDisplay _shared; // the one that is shared now
  // sharing
  NSView *_livePill, *_liveDot, *_statusDot;
  NSTextField *_liveText, *_roomCode, *_link, *_status, *_info, *_viewerCount;
  NSProgressIndicator* _statusSpinner;
  NSButton *_pauseButton, *_dismissButton, *_copyButton, *_inviteButton, *_deleteRoomButton;
  Json _invites; // the room's temporary invitations (the server's list)
  bool _inviteOnly;
  SSGroup* _viewersGroup;
  NSView* _noViewers;
  std::map<std::string, SSViewerRow*> _rows;
  std::vector<std::string> _order;
  // watching
  SSVideoView* _video;
  NSView *_bar, *_overlay, *_viewDot;
  NSStackView* _barRow;     // what is in the bar …
  CGFloat _barRoom, _barWas; // … the room for it and how wide it was when it was last looked at (refillBar)
  NSTextField *_viewTitle, *_viewInfo, *_overlayText;
  NSProgressIndicator* _overlaySpinner;
  NSSlider* _volume;
  NSButton* _muteButton;
  NSButton* _spatialButton; // spatial sound for headphones (with AirPods: it follows the head)
  bool _spatial;
  double _lastMove;
  // the room's chat: the sharer's box, the viewer's panel at the right of the picture (in full screen
  // too); closed, a count on its button and the newest message over the picture for a few seconds
  SSChatView *_hostChat, *_viewChat;
  NSView *_chatPanel, *_chatBadge, *_pop;
  NSTextField *_chatBadgeText, *_popText;
  NSLayoutConstraint* _chatShift;
  bool _chatOpen;
  // the control panel at the left: which computer is driven, what is on, what was switched off and why
  panel::Panel _panel;
  SSControlPanel* _panelView;
  NSLayoutConstraint* _panelShift;
  NSButton* _panelButton;
  bool _panelOpen;
  NSView* _frame; // the orange frame around the picture while the other computer is driven
  NSView* _note;  // after each switch, for a few seconds: which computer is driven now
  NSImageView* _noteIcon;
  NSTextField *_noteTitle, *_noteSub;
  NSButton* _noteButton;    // (what can be done about it, if anything:
  std::string _noteDoes;    // … panelAction)
  NSTimer* _noteTimer;
  int _noteAt; // (the switch it was about)
  int _unread;
  NSString* _chatPending;
  NSTimer* _popTimer;
  bool _chatReady; // in the room (the server told our name)
  std::string _server; // (CI: a local one)
  // the room this window is in, kept in the app's settings while it is (see -[SSApp restoreRooms:])
  std::string _savedCode, _savedToken;
  bool _savedHost;
  double _savedAt;
  bool _restoring; // this session goes back into a kept room (gone: home, with a note)
  bool _keepRoom;  // the window closes but its room stays (the server keeps it 10 minutes)

  std::unique_ptr<Engine> _engine;
  std::unique_ptr<MacHost> _hostPipe;
  std::unique_ptr<MacPlayer> _player;
  std::unique_ptr<MacAudioOut> _audioOut;
  int _session;
  bool _live, _picture, _stats, _muted, _barHidden;
  std::string _roomLink, _statusKind, _hostedCode;
  Json _viewStats;
  double _soundSince;       // connected to the sharer since then (sound::nowMs; 0: not),
  sound::Source _soundFrom; // … and what it says of its sound
  std::string _pictureText; // the picture in numbers, for the panel
  double _pictureDelay, _pictureWay; // ms from the other screen to this one (below 0: not known), and of it the network
  NSTimer *_tickTimer, *_barTimer;
  // remote control from this Mac (a control room): pairing, then control; this Mac's keyboard and mouse there
  // while the picture was clicked (capture_mac: read raw where macOS allows it)
  std::string _viewKind, _viewControl;
  bool _inRoom;          // (the server let us in)
  bool _guest;           // … with a temporary invitation, which lasts until
  double _guestUntil;    // (0: the sharing ends)
  bool _unpaired;        // that computer lets in only paired devices, and this Mac is not one yet
  bool _pairWhenIn;      // (its link was given for that)
  bool _accessAsked;     // (the room's password, or the invitation's code, was asked for once)
  NSString* _controlNote;
  NSButton *_controlButton, *_mouseButton, *_screenButton;
  uint64_t _mouseToken, _captureGeneration;
  NSString* _mouseName;
  bool _mouseUnavailable;
  std::unique_ptr<MacInputCapture> _capture;
  std::unique_ptr<MacPadReader> _pads; // this Mac's game controllers while capturing
  std::unique_ptr<MacKeyboardWatch> _keyboards; // … and whether a keyboard goes away, when we may not read them
  int _viewPads;                       // the computer watched: its virtual game controllers (0: ours are not sent)
  int _viewScreens, _viewScreen;       // … its screens, and the one we see (controlling it, we may change that)
  bool _capturing, _rawKeys, _rawMouse;
  uint32_t _heldButtons;  // the mouse buttons that are down over there
  view::FullScreen _screen;
  view::WayBack _wayBack;
  bool _arrowHidden;      // this Mac's arrow (refreshArrow),
  bool _pointerHeld;      // … and apart from it: the pointer stands still, only its motion goes there
  bool _cameBack;         // the way back was pressed: the arrow shows, though the window is not back yet
  bool _driveAfter;       // the window goes over the whole screen while the other computer is driven: it still is, there
  bool _atTop;            // the pointer is at the top edge, where macOS lets its menu down
  double _coverAt;        // when it was last asked whose window is under the pointer
  bool _placeTold;        // where the pointer is on the picture was told the other computer since control began:
  int _placeA, _placeB;   // … there
  NSButton *_fullButton, *_fullWords;
  double _fracX, _fracY, _scrollY, _scrollX;
  uint32_t _heldFlags;
  // files between this Mac and the computer that is watched (a control session)
  std::string _filesHost; // its key ("": nothing of the kind)
  Json _filesThere;       // what it allows (exchange.h: there; null: not told yet)
  std::string _filesNow;  // … what is on its way with it, in a few words
  int _filesRunning;
  std::set<std::string> _filesAsked; // the transfers whose question came up here already
  SSFilesWindow* _files;
  NSButton* _filesButton;
  // … and one clipboard with it, while it is driven from here
  clipwords::State _clip;
  std::string _viewOs; // what it runs: "windows", "mac"; "": not known (yet)
  // … and its own start: a restart that was asked for from this Mac, as far as it is (common/power_words.h)
  Json _way;
  std::string _viewText; // what the engine says while there is no picture
  bool _refused;         // … for good: this connection does not come back by itself
}

- (instancetype)initFrom:(SSWin*)from watch:(BOOL)watch {
  if (!(self = [super init])) return nil;
  _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, kHomeWidth + 2 * kSide, 560)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskFullSizeContentView
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
  _window.releasedWhenClosed = NO; // (this object keeps it)
  _window.title = kAppName;
  _window.titlebarAppearsTransparent = YES;
  _window.titleVisibility = NSWindowTitleHidden;
  _window.movableByWindowBackground = YES;
  _window.delegate = self;
  _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenNone;
  _window.tabbingMode = NSWindowTabbingModeDisallowed; // (windows side by side, not tabs)
  // the window's own background: what is behind it, blurred – as the system's panels
  NSVisualEffectView* root = [NSVisualEffectView new];
  root.material = NSVisualEffectMaterialUnderWindowBackground;
  root.blendingMode = NSVisualEffectBlendingModeBehindWindow;
  root.state = NSVisualEffectStateFollowsWindowActiveState;
  _window.contentView = root;
  _stage = [SSFlipped new];
  _stage.wantsLayer = YES;
  [root addSubview:_stage];
  pin(_stage, root);
  _live = true;
  _server = serverToUse();
  _viewKind = "screen";
  _viewControl = "off";
  [self makeHome];
  [self makeHost];
  [self makeViewer];
  if (watch) { // (another window: to watch one more room)
    _pane = kRoomsPane;
    [self applyTab];
  }
  [self show:_home];
  [self fitWindow:NO];
  if (from) { // a little lower and to the right of the window it came from
    NSRect f = from.window.frame;
    [_window setFrameTopLeftPoint:NSMakePoint(NSMinX(f) + 26, NSMaxY(f) - 26)];
    [_window setFrame:[self clamp:_window.frame] display:NO];
  } else {
    [_window center];
  }
  [_window makeKeyAndOrderFront:nil];
  if (watch && _signedIn) [_window makeFirstResponder:_code];
  else if (!_signedIn) [self focusGate];
  __weak SSWin* weak = self;
  _tickTimer = [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES block:^(NSTimer*) { [weak tick]; }];
  _barTimer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer*) { [weak barTick]; }];
  return self;
}

- (void)dealloc {
  [NSNotificationCenter.defaultCenter removeObserver:self];
  _window.delegate = nil;
}

- (bool)busy {
  return _engine != nullptr;
}

- (NSEvent*)key:(NSEvent*)e {
  if (e.modifierFlags & NSEventModifierFlagCommand) return e;
  if (e.window != _window || _window.attachedSheet || _current != _viewer) return e;
  const bool typing = [_window.firstResponder isKindOfClass:NSText.class]; // (in the chat)
  if (e.keyCode == 0x35 && _screen.on()) { // Esc is no way out of the whole screen: left Control + left Option is
    if (typing) [_window makeFirstResponder:_video];
    return nil;
  }
  if (typing) return e;
  NSString* k = e.charactersIgnoringModifiers.lowercaseString;
  if (e.isARepeat && k.length && [@"ckfsmh" containsString:k]) return nil; // (held down: once)
  if ([k isEqualToString:@"c"]) [self setChatOpen:!_chatOpen focus:YES];
  else if ([k isEqualToString:@"k"]) [self setPanelOpen:!_panelOpen];
  else if ([k isEqualToString:@"f"]) [self enterFullScreen];
  else if ([k isEqualToString:@"s"]) {
    _stats = !_stats;
    [self tick];
  } else if ([k isEqualToString:@"m"]) [self setMuted:!_muted];
  else if ([k isEqualToString:@"h"]) [self toggleSpatial];
  else return e;
  [self moved];
  return nil;
}

/* ---- the window: compact for home and sharing (as tall as its content), large for watching */

- (NSStackView*)compactContent {
  return _current == _home ? _homeContent : _current == _host ? _hostContent : nil;
}

- (NSRect)clamp:(NSRect)f {
  NSRect vis = (_window.screen ?: NSScreen.mainScreen).visibleFrame;
  f.size.width = std::min(f.size.width, vis.size.width);
  f.size.height = std::min(f.size.height, vis.size.height);
  f.origin.x = std::max(NSMinX(vis), std::min(f.origin.x, NSMaxX(vis) - f.size.width));
  f.origin.y = std::max(NSMinY(vis), std::min(f.origin.y, NSMaxY(vis) - f.size.height));
  return f;
}

- (void)setWindowFrame:(NSRect)f animate:(BOOL)animate {
  f = NSIntegralRect([self clamp:f]);
  if (NSEqualRects(f, _window.frame)) return;
  if (!animate || !_window.visible) {
    [_window setFrame:f display:YES];
    return;
  }
  NSWindow* w = _window;
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext* ctx) {
    ctx.duration = 0.32;
    ctx.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.2:0.9:0.25:1];
    [w.animator setFrame:f display:YES];
  }];
}

/** The compact window as tall as what it shows, its top edge (and centre) where it was. */
- (void)fitWindow:(BOOL)animate {
  NSStackView* content = [self compactContent];
  if (!content || _screen.phase() != view::FullScreen::Phase::Window) return;
  NSSize fit = content.fittingSize;
  NSSize sz = NSMakeSize(fit.width + 2 * kSide, fit.height + kTop + kBottom);
  NSRect old = _window.frame;
  NSPoint top = _anchored ? _anchor : NSMakePoint(NSMidX(old), NSMaxY(old));
  _anchored = false;
  [self setWindowFrame:NSMakeRect(top.x - sz.width / 2, top.y - sz.height, sz.width, sz.height) animate:animate];
}

- (NSRect)viewerFrame {
  NSRect vis = (_window.screen ?: NSScreen.mainScreen).visibleFrame;
  NSString* saved = [NSUserDefaults.standardUserDefaults stringForKey:@"viewerFrame"];
  if (saved) {
    NSRect r = NSRectFromString(saved);
    if (r.size.width >= 640 && r.size.height >= 400 && NSIntersectsRect(r, vis)) return [self besideOthers:r];
  }
  CGFloat w = std::min<CGFloat>(1280, vis.size.width * 0.86), h = w * 9 / 16;
  if (h > vis.size.height * 0.86) {
    h = vis.size.height * 0.86;
    w = h * 16 / 9;
  }
  NSRect old = _window.frame;
  return [self besideOthers:NSMakeRect(NSMidX(old) - w / 2, NSMidY(old) - h / 2, w, h)];
}

/** Not right on top of another window watching there: a little lower and to the right. */
- (NSRect)besideOthers:(NSRect)r {
  for (int i = 0; i < 12; i++) {
    bool taken = false;
    for (SSWin* w in ((SSApp*)NSApp.delegate).windows)
      if (w != self && std::fabs(NSMinX(w.window.frame) - NSMinX(r)) < 4 && std::fabs(NSMaxY(w.window.frame) - NSMaxY(r)) < 4) taken = true;
    if (!taken) break;
    r.origin.x += 26;
    r.origin.y -= 26;
  }
  return r;
}

- (NSView*)titlebar {
  return [_window standardWindowButton:NSWindowCloseButton].superview;
}

/** Another screen: a cross-fade, and the window changes size with it. */
- (void)show:(NSView*)v {
  if (!v || v == _current) return;
  bool fromViewer = _current == _viewer, toViewer = v == _viewer;
  fade(_stage, 0.24);
  [_current removeFromSuperview];
  [_stage addSubview:v];
  pin(v, _stage);
  _current = v;
  if (toViewer) {
    _anchor = NSMakePoint(NSMidX(_window.frame), NSMaxY(_window.frame));
    _anchored = true;
    _window.styleMask = _window.styleMask | NSWindowStyleMaskResizable;
    _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    _window.minSize = NSMakeSize(640, 400);
    [self setWindowFrame:[self viewerFrame] animate:YES];
    [_window makeFirstResponder:_video];
    _bar.alphaValue = 1;
    _barHidden = _bar.hidden = NO;
    _lastMove = nowMs();
  } else {
    if (fromViewer) {
      [NSUserDefaults.standardUserDefaults setObject:NSStringFromRect(_window.frame) forKey:@"viewerFrame"];
      _window.styleMask = _window.styleMask & ~NSWindowStyleMaskResizable;
      _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenNone;
      _window.minSize = NSMakeSize(200, 200);
      [self titlebar].alphaValue = 1;
    }
    [self fitWindow:YES];
    [_window makeFirstResponder:nil];
  }
}

/* ---- questions: a sheet on the window */

- (void)ask:(NSString*)title text:(NSString*)text ok:(NSString*)ok cancel:(NSString*)cancel danger:(BOOL)danger action:(void (^)(void))action {
  [self ask:title text:text ok:ok cancel:cancel danger:danger action:action otherwise:nil];
}

- (void)ask:(NSString*)title text:(NSString*)text ok:(NSString*)ok cancel:(NSString*)cancel danger:(BOOL)danger action:(void (^)(void))action otherwise:(void (^)(void))otherwise {
  NSAlert* a = [NSAlert new];
  a.messageText = title;
  a.informativeText = text ?: @"";
  a.alertStyle = danger ? NSAlertStyleWarning : NSAlertStyleInformational;
  NSButton* yes = [a addButtonWithTitle:ok];
  if (danger) yes.hasDestructiveAction = YES;
  if (cancel) [a addButtonWithTitle:cancel].keyEquivalent = @"\033";
  [self moved];
  [a beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              if (r == NSAlertFirstButtonReturn) {
                if (action) action();
              } else if (otherwise) {
                otherwise();
              }
            }];
}

/** A question with a field to type in (a password: `secret`). */
- (void)askFor:(NSString*)title
          text:(NSString*)text
   placeholder:(NSString*)placeholder
        secret:(BOOL)secret
            ok:(NSString*)ok
        action:(void (^)(NSString* typed))action
     otherwise:(void (^)(void))otherwise {
  [self askAll:title text:text above:nil fields:@[ askField(placeholder, secret) ] ok:ok danger:NO action:^(NSArray<NSString*>* typed) { action(typed[0]); } otherwise:otherwise];
}

/** The same with more fields, and what is to be seen above them. `action` hears what was typed (a password as it is, the
 *  rest without the spaces around it) when there is something in each; else it was not asked for: `otherwise`. */
- (void)askAll:(NSString*)title
          text:(NSString*)text
         above:(NSView*)above
        fields:(NSArray<NSTextField*>*)fields
            ok:(NSString*)ok
        danger:(BOOL)danger
        action:(void (^)(NSArray<NSString*>* typed))action
     otherwise:(void (^)(void))otherwise {
  NSAlert* a = [NSAlert new];
  a.messageText = title;
  a.informativeText = text;
  a.alertStyle = danger ? NSAlertStyleWarning : NSAlertStyleInformational;
  NSButton* yes = [a addButtonWithTitle:ok];
  if (danger) yes.hasDestructiveAction = YES;
  [a addButtonWithTitle:@"Mégse"].keyEquivalent = @"\033";
  const CGFloat width = 280, top = above ? NSHeight(above.frame) + 12 : 0;
  NSView* box = [[SSFlipped alloc] initWithFrame:NSMakeRect(0, 0, width, top + CGFloat(fields.count) * 32 - 8)];
  if (above) {
    [above setFrameOrigin:NSMakePoint((width - NSWidth(above.frame)) / 2, 0)];
    [box addSubview:above];
  }
  for (NSUInteger i = 0; i < fields.count; i++) {
    fields[i].frame = NSMakeRect(0, top + CGFloat(i) * 32, width, 24);
    [box addSubview:fields[i]];
    if (i) fields[i - 1].nextKeyView = fields[i];
  }
  a.accessoryView = box;
  a.window.initialFirstResponder = fields.firstObject;
  [self moved];
  [a beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              NSMutableArray<NSString*>* typed = [NSMutableArray array];
              for (NSTextField* f in fields) {
                const bool secret = [f isKindOfClass:NSSecureTextField.class];
                NSString* t = secret ? f.stringValue : [f.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
                if (t.length) [typed addObject:t];
              }
              if (r == NSAlertFirstButtonReturn && typed.count == fields.count) action(typed);
              else if (otherwise) otherwise();
            }];
}

/** Something went wrong: what, and why. */
- (void)say:(NSString*)title why:(NSString*)text {
  [self ask:title text:text ok:@"Rendben" cancel:nil danger:NO action:nil];
}

/** Asks the account for something that takes its password: once more while it is wrong, and what else went wrong is said. */
- (void)askPassword:(NSString*)title text:(NSString*)text ok:(NSString*)ok danger:(BOOL)danger failed:(NSString*)failed for:(Json)m {
  __weak SSWin* weak = self;
  [self askAll:title text:text above:nil fields:@[ askField(@"a fiókod jelszava", true) ] ok:ok danger:danger
        action:^(NSArray<NSString*>* typed) {
          Json whole = m;
          whole.set("password", U(typed[0]));
          askSignedIn(whole, ^(const Json&, const std::string& why) {
            if (why == "account-auth") [weak askPassword:title text:@"Hibás jelszó. Próbáld újra." ok:ok danger:danger failed:failed for:m];
            else if (!why.empty()) [weak say:failed why:accountWhy(why)];
          });
        }
     otherwise:nil];
}

/* ---- home */

- (void)makeHome {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  _homeIcon = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
  _homeIcon.imageScaling = NSImageScaleProportionallyUpOrDown;
  sizeTo(_homeIcon, 84, 84);
  _homeTitle = label(kAppName, 22, NSFontWeightBold, NSColor.labelColor);
  _homeSub = label(@"", 13, NSFontWeightRegular, NSColor.secondaryLabelColor);
  _tabs = [NSSegmentedControl segmentedControlWithLabels:@[ @"Gépek", @"Szobák", @"Megosztás" ] trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(tabChanged)];
  _tabs.translatesAutoresizingMaskIntoConstraints = NO;
  _tabs.controlSize = NSControlSizeLarge;
  for (NSInteger i = 0; i < 3; i++) [_tabs setWidth:110 forSegment:i];
  _profileButton = [NSButton buttonWithImage:symbol(@"person.crop.circle", 17) target:self action:@selector(profile)];
  [_profileButton setButtonType:NSButtonTypePushOnPushOff]; // (lit while the profile is open)
  _profileButton.toolTip = @"Profil és beállítások";
  _profileButton.accessibilityLabel = _profileButton.toolTip;
  _profileButton.controlSize = NSControlSizeLarge;
  _profileButton.translatesAutoresizingMaskIntoConstraints = NO;
  _nav = hstack(@[ _tabs, _profileButton ], 10);
  dropOldPassword();
  dropRoomPasswords();

  // sharing
  _displayPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  _displayPopup.autoenablesItems = NO;
  [self displaysChanged];
  _qualityPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  for (const Quality& q : kQualities) [_qualityPopup addItemWithTitle:@(q.name)];
  [_qualityPopup selectItemAtIndex:savedQuality()];
  _qualityPopup.target = self;
  _qualityPopup.action = @selector(qualityChanged);
  _lossless = makeSwitch(savedLossless());
  _lossless.target = self;
  _lossless.action = @selector(qualityChanged);
  _audio = makeSwitch(!([ud objectForKey:@"audio"] && ![ud boolForKey:@"audio"]));
  _permanent = makeSwitch([ud boolForKey:@"permanentRoom"]);
  SSGroup* picture = [SSGroup new];
  [picture setRows:@[ formRow(@"Képernyő", nil, _displayPopup), formRow(@"Veszteségmentes kép", @"ki: H.265 (HEVC) · be: minden képpont pontos", _lossless), formRow(@"Minőség", nil, _qualityPopup), formRow(@"A gép hangja", @"macOS 13-tól", _audio) ]];
  _qualityHint = label(@"", 11, NSFontWeightRegular, NSColor.secondaryLabelColor, kHomeWidth - 24);
  SSGroup* room = [SSGroup new];
  [room setRows:@[ formRow(@"Állandó szoba", @"mindig ugyanaz a kód, a szerver újraindulása után is", _permanent) ]];
  NSTextField* who = label(@"A linkkel az nézheti, akinek van fiókja. Akinek nincs, annak megosztás közben az Ideiglenes nézés gombbal készíthetsz lejáró linket.", 11, NSFontWeightRegular,
                           NSColor.secondaryLabelColor, kHomeWidth - 24);
  _shareButton = button(@"Indítás", nil, self, @selector(share));
  _shareButton.controlSize = NSControlSizeLarge;
  [_shareButton.widthAnchor constraintGreaterThanOrEqualToConstant:230].active = YES;
  _shareError = label(@"", 12, NSFontWeightRegular, NSColor.systemRedColor, kHomeWidth);
  _shareError.alignment = NSTextAlignmentCenter;
  _shareError.hidden = YES;
  _shareTitle = label(@"", 15, NSFontWeightBold, NSColor.labelColor, kHomeWidth - 24);
  _shareWho = label(@"", 12, NSFontWeightRegular, NSColor.secondaryLabelColor, kHomeWidth - 24);
  _shareSetup = vstack(@[ _shareTitle, _shareWho, picture, _qualityHint, room, who, _shareButton, _shareError ], 14);
  [_shareSetup setCustomSpacing:2 afterView:_shareTitle];
  [_shareSetup setCustomSpacing:6 afterView:picture];
  [_shareSetup setCustomSpacing:6 afterView:room];
  [_shareSetup setCustomSpacing:22 afterView:who];
  stretch(picture, _shareSetup);
  stretch(room, _shareSetup);
  for (NSView* v in @[ _shareTitle, _shareWho, _qualityHint, who ]) stretch(v, _shareSetup, 12);
  // … what for: first only this
  auto choice = [self](NSString* title, NSString* text, NSString* sym, Share what) {
    return [[SSChoice alloc] initWithTitle:title text:text symbol:sym target:self action:@selector(shareChosen:) tag:NSInteger(what)];
  };
  _shareChoices = vstack(@[
    choice(@"Képernyőmegosztás", @"Te használod a gépet, a többiek nézik.", @"display", Share::Screen),
    choice(@"Távoli asztal", @"Az engedélyezett eszközről használhatod ezt a gépet.", @"cursorarrow.rays", Share::RemoteDesktop),
    choice(@"Játék", @"Válaszd ki, ki játszik.", @"gamecontroller", Share::Games),
  ], 10);
  _shareGames = vstack(@[
    choice(@"Távoli játék", @"A távoli játékos irányít, kis késésű hanggal.", @"antenna.radiowaves.left.and.right", Share::RemoteGame),
    choice(@"Helyi játék – csak nézés", @"Te játszol ezen a gépen. A nézők látják és hallják, de az egeret és a kontrollert nem vehetik át.", @"eye", Share::LocalGame),
  ], 10);
  for (NSStackView* s in @[ _shareChoices, _shareGames ])
    for (NSView* v in s.arrangedSubviews) stretch(v, s);
  // … what is not shared from here like that: how it goes
  _otherTitle = label(@"", 15, NSFontWeightBold, NSColor.labelColor, kHomeWidth - 24);
  _otherText = label(@"", 13, NSFontWeightRegular, NSColor.secondaryLabelColor, kHomeWidth - 24);
  _otherButton = button(@"Állandó elérés beállítása", nil, self, @selector(profile));
  _otherButton.controlSize = NSControlSizeLarge;
  _shareOther = vstack(@[ _otherTitle, _otherText, _otherButton ], 8);
  [_shareOther setCustomSpacing:18 afterView:_otherText];
  stretch(_otherTitle, _shareOther, 12);
  stretch(_otherText, _shareOther, 12);
  _shareBack = button(@"Vissza", @"chevron.left", self, @selector(shareBack));
  _sharePane = vstack(@[ _shareChoices, _shareGames, _shareSetup, _shareOther, _shareBack ], 16);
  for (NSView* v in @[ _shareChoices, _shareGames, _shareSetup, _shareOther ]) stretch(v, _sharePane);

  // the rooms: one field for a code or a link (it keeps what was typed in it – after a restart too), and what the
  // account's computers share
  NSTextField* codeTitle = label(@"Szobakód vagy meghívólink", 13, NSFontWeightSemibold, NSColor.labelColor);
  _code = [NSTextField new];
  _code.placeholderString = @"pl. k7x2pq vagy a teljes link";
  _code.bezelStyle = NSTextFieldRoundedBezel;
  _code.controlSize = NSControlSizeLarge;
  _code.delegate = self;
  _code.stringValue = [ud stringForKey:@"watchCode"] ?: @"";
  _code.translatesAutoresizingMaskIntoConstraints = NO;
  _code.accessibilityLabel = codeTitle.stringValue;
  [_code setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  [_code setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal]; // (a long link scrolls in it)
  _joinButton = button(@"Belépés", nil, self, @selector(join));
  _joinButton.controlSize = NSControlSizeLarge;
  NSStackView* enter = hstack(@[ _code, _joinButton ], 10);
  NSStackView* field = vstack(@[ codeTitle, enter ], 8);
  field.alignment = NSLayoutAttributeLeading;
  field.edgeInsets = NSEdgeInsetsMake(12, 12, 12, 12);
  stretch(enter, field, 12);
  SSGroup* entrance = [SSGroup new];
  [entrance setRows:@[ field ]];
  NSTextField* hint = label(@"A kódot vagy a linket a megosztótól kapod. Az ideiglenes meghívó kódja (például k7x2p-q9m4t) is ide írható.", 11, NSFontWeightRegular,
                            NSColor.secondaryLabelColor, kHomeWidth - 24);
  _joinError = label(@"", 12, NSFontWeightRegular, NSColor.systemRedColor, kHomeWidth);
  _joinError.alignment = NSTextAlignmentCenter;
  _joinError.hidden = YES;
  NSTextField* mine = label(@"Szobáim", 13, NSFontWeightSemibold, NSColor.labelColor);
  _rooms = [SSGroup new];
  _roomsPane = vstack(@[ entrance, _joinError, hint, mine, _rooms ], 8);
  [_roomsPane setCustomSpacing:20 afterView:hint];
  stretch(entrance, _roomsPane);
  stretch(_rooms, _roomsPane);
  for (NSView* v in @[ hint, mine ]) stretch(v, _roomsPane, 12);

  [self makeGate];
  [self makeAccountPanes];

  _updateButton = button(@"", @"arrow.down.circle", self, @selector(installUpdateClicked));
  _updateButton.controlSize = NSControlSizeSmall;
  _updateButton.hidden = YES;
  _homeContent = vstack(@[ _homeIcon, _homeTitle, _homeSub, _gatePane, _nav, _computersPane, _roomsPane, _sharePane, _profilePane, _updateButton ], 4);
  [_homeContent setCustomSpacing:12 afterView:_homeIcon];
  [_homeContent setCustomSpacing:24 afterView:_homeSub];
  [_homeContent setCustomSpacing:22 afterView:_nav];
  for (NSView* v in @[ _gatePane, _computersPane, _roomsPane, _sharePane, _profilePane ]) {
    [_homeContent setCustomSpacing:20 afterView:v];
    stretch(v, _homeContent);
  }
  _home = [self screenWith:_homeContent width:kHomeWidth];
  _pane = std::clamp<NSInteger>([ud integerForKey:@"homeTab"], kComputersPane, kSharePane); // (nothing kept: Gépek)
  [self qualityChanged];
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(accountChanged) name:kAccountChanged object:nil];
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(filesTold) name:kFilesTold object:nil];
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(clipSet) name:kClipSet object:nil];
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(displaysChanged) name:NSApplicationDidChangeScreenParametersNotification object:nil];
  resumeAccount([self server]);
  [self accountChanged];
}

/** The displays as they are now, in the list; the chosen one stays chosen. One that is shared goes on in its new size. */
- (void)displaysChanged {
  const NSInteger at = _displayPopup.indexOfSelectedItem;
  const uint32_t chosen = at >= 0 && at < NSInteger(_displays.size()) ? _displays[size_t(at)].id : 0;
  _displays = listDisplays();
  [_displayPopup removeAllItems];
  NSInteger again = 0;
  for (const MacDisplay& d : _displays) {
    if (d.id == chosen) again = _displayPopup.numberOfItems;
    [_displayPopup.menu addItemWithTitle:S(d.name) action:nil keyEquivalent:@""]; // same names allowed
  }
  if (_displays.empty()) [_displayPopup addItemWithTitle:@"Nem találok képernyőt"];
  _displayPopup.enabled = !_displays.empty();
  [_displayPopup selectItemAtIndex:again];
  if (!_hostPipe) return;
  for (const MacDisplay& d : _displays)
    if (d.id == _shared.id && (d.width != _shared.width || d.height != _shared.height)) {
      _shared = d;
      _hostPipe->show(d.id);
    }
}

- (std::string)server {
  return _server.empty() ? serverToUse() : _server;
}

/** A compact screen: the content at a fixed width, centred, below the title bar. The window is as tall as it (fitWindow);
 *  where the display is too low for that, it scrolls – under the window's buttons, not behind them. */
- (NSView*)screenWith:(NSStackView*)content width:(CGFloat)width {
  const CGFloat bar = 30;
  NSView* screen = [SSFlipped new];
  NSView* inside = [SSFlipped new];
  inside.translatesAutoresizingMaskIntoConstraints = NO;
  [inside addSubview:content];
  NSScrollView* scroll = [NSScrollView new];
  scroll.translatesAutoresizingMaskIntoConstraints = NO;
  scroll.drawsBackground = NO;
  scroll.borderType = NSNoBorder;
  scroll.hasVerticalScroller = YES;
  scroll.autohidesScrollers = YES;
  scroll.scrollerStyle = NSScrollerStyleOverlay;
  scroll.automaticallyAdjustsContentInsets = NO;
  scroll.documentView = inside;
  [screen addSubview:scroll];
  NSClipView* clip = scroll.contentView;
  [NSLayoutConstraint activateConstraints:@[
    [scroll.topAnchor constraintEqualToAnchor:screen.topAnchor constant:bar], [scroll.bottomAnchor constraintEqualToAnchor:screen.bottomAnchor],
    [scroll.leadingAnchor constraintEqualToAnchor:screen.leadingAnchor], [scroll.trailingAnchor constraintEqualToAnchor:screen.trailingAnchor],
    [inside.topAnchor constraintEqualToAnchor:clip.topAnchor], [inside.leadingAnchor constraintEqualToAnchor:clip.leadingAnchor],
    [inside.widthAnchor constraintEqualToAnchor:clip.widthAnchor], [content.widthAnchor constraintEqualToConstant:width],
    [content.centerXAnchor constraintEqualToAnchor:inside.centerXAnchor], [content.topAnchor constraintEqualToAnchor:inside.topAnchor constant:kTop - bar],
    [content.bottomAnchor constraintEqualToAnchor:inside.bottomAnchor constant:-kBottom]
  ]];
  return screen;
}

/** What the home screen shows: the gate until there is an account, then the chosen tab. */
- (void)applyTab {
  const NSInteger pane = _signedIn ? _pane : -1;
  _homeIcon.hidden = _signedIn;
  _homeSub.hidden = _signedIn;
  [_homeContent setCustomSpacing:_signedIn ? 16 : 4 afterView:_homeTitle];
  _homeSub.stringValue = gAccountResuming ? @"Képernyőmegosztás hanggal, a lehető legkisebb késéssel."
                                          : @"Hozz létre fiókot, vagy lépj be. Utána eléred a gépeidet.";
  _gatePane.hidden = _signedIn;
  for (NSView* v in @[ _nav, _tabs, _profileButton ]) v.hidden = !_signedIn;
  _tabs.selectedSegment = _pane == kProfilePane ? -1 : _pane;
  _profileButton.state = _pane == kProfilePane ? NSControlStateValueOn : NSControlStateValueOff;
  _computersPane.hidden = pane != kComputersPane;
  _roomsPane.hidden = pane != kRoomsPane;
  _sharePane.hidden = pane != kSharePane;
  _profilePane.hidden = pane != kProfilePane;
  [self applyShare];
  _joinButton.keyEquivalent = pane == kRoomsPane ? @"\r" : @""; // Return: the button of the pane shown
  _accButton.keyEquivalent = !_signedIn && !gAccountResuming ? @"\r" : @"";
}

/** Megosztás, as far as it got: the choices – then the picture and the start, or how it goes from here. */
- (void)applyShare {
  const bool setup = _share == Share::Screen || _share == Share::LocalGame, other = _share == Share::RemoteDesktop || _share == Share::RemoteGame;
  _shareChoices.hidden = _share != Share::Choices;
  _shareGames.hidden = _share != Share::Games;
  _shareSetup.hidden = !setup;
  _shareOther.hidden = !other;
  _shareBack.hidden = _share == Share::Choices;
  _shareTitle.stringValue = _share == Share::LocalGame ? @"Helyi játék – csak nézés" : @"Képernyőmegosztás";
  _shareWho.stringValue = _share == Share::LocalGame ? @"Te játszol ezen a gépen. A nézők látják és hallják, de az egeret és a kontrollert nem vehetik át."
                                                     : @"Te használod a gépet, a többiek nézik.";
  if (other) {
    const bool desktop = _share == Share::RemoteDesktop, on = desktop && loginItemState() == LoginItem::On;
    _otherTitle.stringValue = desktop ? @"Távoli asztal" : @"Távoli játék";
    _otherText.stringValue = on ? @"Be van kapcsolva az állandó elérés: a saját eszközeid a Gépek fülön ablak nélkül is elérik ezt a Macet. Hogy melyek juthatnak be, és irányíthatnak-e, azt a profilodban állíthatod."
        : desktop               ? @"Ezen a Macen ehhez az állandó elérést kell bekapcsolni, egyszer. Utána a saját eszközeid a Gépek fülön egy kattintással, ablak nélkül is elérik."
                                : @"Macről nem megy: távoli játékot Windowsos gép tud megosztani. Telepítsd a Zeylut arra a gépre, amelyiken a játék fut, és ott indítsd el a Távoli játékot.";
    _otherButton.hidden = !desktop;
  }
  _shareButton.keyEquivalent = _signedIn && _pane == kSharePane && setup ? @"\r" : @"";
}

- (void)shareTo:(Share)step from:(CGFloat)dx {
  fade(_sharePane, 0.2);
  _share = step;
  [self setError:_shareError text:@""];
  [self applyShare];
  springIn(_sharePane, dx, 0, 0.45, 0.86);
  [self fitWindow:YES];
  [_window makeFirstResponder:nil];
}

- (void)shareChosen:(SSChoice*)sender {
  [self shareTo:Share(sender.tag) from:28];
}

- (void)shareBack {
  [self shareTo:_share == Share::LocalGame || _share == Share::RemoteGame ? Share::Games : Share::Choices from:-28];
}

/* ---- the gate: an account first */

- (void)makeGate {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  _gateTabs = [NSSegmentedControl segmentedControlWithLabels:@[ @"Fiók létrehozása", @"Van már fiókom" ] trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(gateTabChanged)];
  _gateTabs.translatesAutoresizingMaskIntoConstraints = NO;
  _gateTabs.controlSize = NSControlSizeLarge;
  for (NSInteger i = 0; i < 2; i++) [_gateTabs setWidth:160 forSegment:i];
  _gateTabs.selectedSegment = [ud stringForKey:@"accountUser"].length ? 1 : 0;
  auto field = [](NSTextField* f, NSString* placeholder) {
    f.placeholderString = placeholder;
    f.bezelStyle = NSTextFieldRoundedBezel;
    sizeTo(f, 220, 0);
  };
  _accUser = [NSTextField new];
  field(_accUser, @"pl. anna");
  _accUser.stringValue = [ud stringForKey:@"accountUser"] ?: @"";
  _accPass = [NSSecureTextField new];
  field(_accPass, @"legalább 10 karakter");
  _accAgain = [NSSecureTextField new];
  field(_accAgain, @"még egyszer");
  _accCode = [NSTextField new];
  field(_accCode, @"6 számjegy");
  _accUserRow = formRow(@"Felhasználónév", nil, _accUser);
  _accPassRow = formRow(@"Jelszó", nil, _accPass);
  _accAgainRow = formRow(@"Jelszó újra", nil, _accAgain);
  _accCodeRow = formRow(@"Hitelesítő kód", nil, _accCode);
  _accForm = [SSGroup new];
  _accHint = label(@"", 11, NSFontWeightRegular, NSColor.secondaryLabelColor, kHomeWidth - 24);
  _accButton = button(@"Belépés", nil, self, @selector(accountSubmit));
  _accButton.controlSize = NSControlSizeLarge;
  [_accButton.widthAnchor constraintGreaterThanOrEqualToConstant:230].active = YES;
  _accError = label(@"", 12, NSFontWeightRegular, NSColor.systemRedColor, kHomeWidth);
  _accError.alignment = NSTextAlignmentCenter;
  _gateForm = vstack(@[ _gateTabs, _accForm, _accHint, _accButton, _accError ], 14);
  [_gateForm setCustomSpacing:18 afterView:_gateTabs];
  [_gateForm setCustomSpacing:6 afterView:_accForm];
  [_gateForm setCustomSpacing:20 afterView:_accHint];
  stretch(_accForm, _gateForm);
  stretch(_accHint, _gateForm, 12);
  _gateShape = -1;

  // the sign-in kept from last time: while the server answers
  _gateSpinner = [NSProgressIndicator new];
  _gateSpinner.style = NSProgressIndicatorStyleSpinning;
  _gateSpinner.controlSize = NSControlSizeSmall;
  sizeTo(_gateSpinner, 16, 16);
  _gateWaitText = label(@"", 13, NSFontWeightRegular, NSColor.labelColor);
  NSButton* other = button(@"Belépés másik fiókkal", nil, self, @selector(stopResuming));
  _gateWait = vstack(@[ hstack(@[ _gateSpinner, _gateWaitText ], 9), other ], 14);

  // a guest, without an account: only with a temporary invitation
  _guestLink = [NSTextField new];
  _guestLink.placeholderString = @"ideiglenes meghívó linkje vagy kódja";
  _guestLink.bezelStyle = NSTextFieldRoundedBezel;
  _guestLink.delegate = self;
  _guestLink.target = self;
  _guestLink.action = @selector(guestReturn);
  _guestButton = button(@"Megnézem", nil, self, @selector(watchAsGuest));
  NSStackView* guestRow = hstack(@[ _guestLink, _guestButton ], 10);
  guestRow.edgeInsets = NSEdgeInsetsMake(0, 12, 0, 12);
  [guestRow.heightAnchor constraintGreaterThanOrEqualToConstant:44].active = YES;
  SSGroup* guest = [SSGroup new];
  [guest setRows:@[ guestRow ]];
  NSTextField* guestHead = label(@"Ideiglenes nézés", 13, NSFontWeightSemibold, NSColor.labelColor);
  NSTextField* guestHint = label(@"Fiók nélkül csak az nézhet, akinek a megosztó ideiglenes linket vagy kódot küldött. Irányítani ezzel nem lehet.", 11, NSFontWeightRegular,
                                 NSColor.secondaryLabelColor, kHomeWidth - 24);
  _guestError = label(@"", 12, NSFontWeightRegular, NSColor.systemRedColor, kHomeWidth);
  _guestError.alignment = NSTextAlignmentCenter;
  _guestError.hidden = YES;
  _guestPane = vstack(@[ guestHead, guest, guestHint, _guestError ], 8);
  stretch(guestHead, _guestPane, 12);
  stretch(guest, _guestPane);
  stretch(guestHint, _guestPane, 12);

  _gatePane = vstack(@[ _gateForm, _gateWait, _guestPane ], 28);
  stretch(_gateForm, _gatePane);
  stretch(_guestPane, _gatePane);
}

/** The gate as it stands: which fields, what the button says, what went wrong. */
- (void)showGate {
  _gateForm.hidden = gAccountResuming;
  _gateWait.hidden = !gAccountResuming;
  if (gAccountResuming) [_gateSpinner startAnimation:nil];
  else [_gateSpinner stopAnimation:nil];
  _gateWaitText.stringValue = gAccountWait.length ? gAccountWait : @"Belépés a fiókodba…";
  if (gAccountCodeNeeded) _gateTabs.selectedSegment = 1;
  const bool create = _gateTabs.selectedSegment == 0;
  const int shape = create ? 0 : gAccountCodeNeeded ? 2 : 1;
  if (shape != _gateShape) { // (only then: a field being typed in stays)
    _gateShape = shape;
    [_accForm setRows:create ? @[ _accUserRow, _accPassRow, _accAgainRow ] : shape == 2 ? @[ _accUserRow, _accPassRow, _accCodeRow ] : @[ _accUserRow, _accPassRow ]];
    _accPass.placeholderString = create ? @"legalább 10 karakter" : @"jelszó";
    if (shape == 2 && _current == _home) [_window makeFirstResponder:_accCode];
  }
  _accHint.stringValue = create ? @"A név 3–32 jel lehet: kis angol betű, szám, pont, kötőjel, aláhúzás."
                         : shape == 2 ? @"Írd be a kódot a hitelesítő alkalmazásból."
                                      : @"Lépj be ugyanezzel a fiókkal a másik gépeiden is: így innen irányíthatod őket.";
  _accButton.enabled = !gAccountBusy;
  _accButton.title = create ? (gAccountBusy ? @"Létrehozás…" : @"Fiók létrehozása") : (gAccountBusy ? @"Belépés…" : @"Belépés");
  _gateTabs.enabled = !gAccountBusy;
  _accError.stringValue = gAccountError;
  _accError.hidden = !gAccountError.length;
}

- (void)focusGate {
  if (gAccountResuming) return;
  [_window makeFirstResponder:!_accUser.stringValue.length ? _accUser : _accPass];
}

- (void)gateTabChanged {
  gAccountCodeNeeded = false;
  gAccountError = @"";
  fade(_home, 0.2);
  [self accountChanged];
  [self focusGate];
}

- (void)stopResuming {
  _gateTabs.selectedSegment = 1;
  dropKeptAccount();
  [self focusGate];
}

- (void)gateError:(NSString*)text at:(NSTextField*)field {
  gAccountError = text;
  [self accountChanged];
  [_window makeFirstResponder:field];
  shake(_accForm);
}

- (void)accountSubmit {
  if (gAccountBusy) return;
  const bool create = _gateTabs.selectedSegment == 0;
  NSString* user = [_accUser.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].lowercaseString;
  if (!user.length) return [self gateError:@"Add meg a felhasználónevet." at:_accUser];
  if (create && [user rangeOfString:@"^[a-z0-9._-]{3,32}$" options:NSRegularExpressionSearch].location == NSNotFound)
    return [self gateError:@"Ez a név így nem jó: 3–32 jel legyen, ékezet és szóköz nélkül." at:_accUser];
  if (!_accPass.stringValue.length) return [self gateError:@"Add meg a jelszót." at:_accPass];
  if (create && (_accPass.stringValue.length < 10 || _accPass.stringValue.length > 128)) return [self gateError:@"A jelszó legalább 10 karakter legyen." at:_accPass];
  if (create && ![_accPass.stringValue isEqualToString:_accAgain.stringValue]) return [self gateError:@"A két jelszó nem egyezik." at:_accAgain];
  if (!create && gAccountCodeNeeded && _accCode.stringValue.length != 6) return [self gateError:@"A kód 6 számjegy a hitelesítő alkalmazásból." at:_accCode];
  _accUser.stringValue = user;
  [NSUserDefaults.standardUserDefaults setObject:user forKey:@"accountUser"];
  Json m = Json::object();
  m.set("t", create ? "account-register" : "account-login").set("user", U(user)).set("password", U(_accPass.stringValue)).set("label", "Mac – " + macComputerName());
  if (!create && gAccountCodeNeeded) m.set("code", U(_accCode.stringValue));
  gRegistration = create ? m : Json();
  gServerPasswordTried = gServerPasswordWanted = false;
  askAccount([self server], m);
}

/** A server from before open registration: a new account there still takes its sharing password. */
- (void)askServerPassword {
  [self askFor:@"Ehhez a szerverhez még jelszó kell"
              text:@"A szerver régebbi: új fiókot csak a megosztási jelszavával enged létrehozni. Ezt most egyszer kell megadnod, utána a fiókoddal lépsz be."
       placeholder:@"megosztási jelszó"
            secret:YES
                ok:@"Fiók létrehozása"
            action:^(NSString* typed) {
              if (!gRegistration.isObject()) return;
              gRegistration.set("hostPassword", U(typed));
              askAccount([self server], gRegistration);
            }
         otherwise:^{
           gRegistration = Json();
         }];
}

/** Return in the guest's field. (Leaving the field also sends its action: that is not Return.) */
- (void)guestReturn {
  if (NSApp.currentEvent.type == NSEventTypeKeyDown && (NSApp.currentEvent.keyCode == 36 || NSApp.currentEvent.keyCode == 76)) [self watchAsGuest];
}

- (void)watchAsGuest {
  const std::string room = parseCode(_guestLink.stringValue);
  if (!asGuest(room)) {
    [self setError:_guestError text:room.size() < 4 ? @"Illeszd be a linket, vagy írd be a kódot, amit a megosztótól kaptál."
                                                    : @"Ez nem ideiglenes meghívó. Szobakóddal vagy sima linkkel csak fiókkal lehet nézni."];
    [_window makeFirstResponder:_guestLink];
    shake(_guestPane);
    return;
  }
  [self watch:room];
}

/* ---- the account: its computers (Gépek), and the profile */

- (void)makeAccountPanes {
  auto title = [](NSString* text) { return label(text, 13, NSFontWeightSemibold, NSColor.labelColor); };
  auto note = [](NSString* text) { return label(text, 11, NSFontWeightRegular, NSColor.secondaryLabelColor, kHomeWidth - 24); };
  _notice = [SSGroup new];
  _computers = [SSGroup new];
  _computersHint = note(@"Másik géped itt jelenik meg, ha azon is belépsz ugyanebbe a fiókba.");
  _computersPane = vstack(@[ _notice, _computers, _computersHint ], 8);
  [_computersPane setCustomSpacing:14 afterView:_notice];
  stretch(_notice, _computersPane);
  stretch(_computers, _computersPane);
  stretch(_computersHint, _computersPane, 12);

  _accWho = [SSGroup new];
  _devicesTitle = title(@"Eszközök");
  _devices = [SSGroup new];
  _devicesNote = note(@"");
  // always available: turned on here once, for this Mac – and what that lets in
  NSTextField* always = title(@"Ennek a Macnek az állandó elérése");
  _agentGroup = [SSGroup new];
  _ownSwitch = makeSwitch(NO);
  _viewSwitch = makeSwitch(YES);
  _controlSwitch = makeSwitch(YES);
  _clipSwitch = makeSwitch(YES);
  _filesSwitch = makeSwitch(NO);
  for (NSSwitch* s in @[ _ownSwitch, _viewSwitch, _controlSwitch, _clipSwitch, _filesSwitch ]) s.target = self;
  _ownSwitch.action = @selector(ownSwitched);
  _viewSwitch.action = @selector(viewSwitched);
  _controlSwitch.action = @selector(controlSwitched);
  _clipSwitch.action = @selector(clipSwitched);
  _filesSwitch.action = @selector(filesSwitched);
  _ownRow = formRow(@"Saját eszközeim párosítás nélkül", @"amelyeket a fiókodban jóváhagytál", _ownSwitch);
  _viewRow = formRow(S(places::kView), S(places::kViewHint), _viewSwitch);
  _controlRow = formRow(S(places::kControl), S(places::kControlHint), _controlSwitch);
  _clipRow = formRow(S(places::kClip), S(places::kClipHint), _clipSwitch);
  _filesRow = formRow(S(places::kFiles), S(places::kFilesHint), _filesSwitch);
  _ownSwitch.accessibilityLabel = @"Saját eszközeim párosítás nélkül";
  _viewSwitch.accessibilityLabel = S(places::kView);
  _controlSwitch.accessibilityLabel = S(places::kControl);
  _clipSwitch.accessibilityLabel = S(places::kClip);
  _filesSwitch.accessibilityLabel = S(places::kFiles);
  _alwaysNote = note(@"");
  _placesTitle = title(S(places::kFolders));
  _places = [SSGroup new];
  _placesNote = note(S(places::kFoldersNote));
  _pairedTitle = title(@"Ezzel a Mackel párosítva");
  _paired = [SSGroup new];
  _accNote = label(@"", 12, NSFontWeightRegular, NSColor.systemRedColor, kHomeWidth);
  _accNote.alignment = NSTextAlignmentCenter;
  _accNote.hidden = YES;
  _profilePane = vstack(@[ _accWho, _devicesTitle, _devices, _devicesNote, always, _agentGroup, _alwaysNote, _placesTitle, _places, _placesNote, _accNote, _pairedTitle, _paired ], 8);
  for (NSView* v in @[ _accWho, _devicesNote, _alwaysNote, _placesNote, _accNote ]) [_profilePane setCustomSpacing:20 afterView:v];
  for (NSView* v in @[ _accWho, _devices, _agentGroup, _places, _paired ]) stretch(v, _profilePane);
  for (NSView* v in @[ _devicesTitle, _devicesNote, always, _alwaysNote, _placesTitle, _placesNote, _pairedTitle ]) stretch(v, _profilePane, 12);
  // (the permissions and the login item change in System Settings: shown again when we come back)
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(refreshAgent) name:NSApplicationDidBecomeActiveNotification object:nil];
}

/** Signed in, or out, or the account's computers changed. */
- (void)accountChanged {
  const bool in = gAccount.isObject(), opened = in && !_signedIn, closed = !in && _signedIn;
  _signedIn = in;
  if (opened) {
    if (gAccountFresh) _pane = kComputersPane; // (just signed in: the account's computers)
    for (NSTextField* f in @[ _accPass, _accAgain, _accCode ]) f.stringValue = @"";
    [self setError:_guestError text:@""];
    if (_current == _home) {
      fade(_home, 0.24);
      [_window makeFirstResponder:nil];
    }
  }
  if (closed) {
    _gateTabs.selectedSegment = 1;
    if (_engine && !_guest) [self stopToHome]; // (what the account opened ends with it; a guest's invitation does not)
  }
  if (in) [self accountRows];
  [self showGate];
  [self applyTab];
  [self fitWindow:YES];
  [self updatePanel];
  if (gServerPasswordWanted && ([(SSApp*)NSApp.delegate front] ?: self) == self) {
    gServerPasswordWanted = false;
    [self askServerPassword];
  }
}

/** A line in a list: whether it is there, its name and what it does, its buttons – and under them, what helps. */
- (NSView*)listRow:(NSColor*)dot name:(const std::string&)name state:(const std::string&)state help:(const std::string&)help buttons:(NSArray<NSView*>*)buttons {
  NSTextField* title = label(S(name), 13, NSFontWeightSemibold, NSColor.labelColor);
  NSTextField* what = label(S(state), 11, NSFontWeightRegular, NSColor.secondaryLabelColor);
  for (NSTextField* l in @[ title, what ]) [l setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  title.toolTip = S(name); // (a long one is cut)
  NSStackView* text = vstack(@[ title, what ], 1);
  text.alignment = NSLayoutAttributeLeading;
  NSStackView* line = hstack([@[ makeDot(dot), text, spacer() ] arrayByAddingObjectsFromArray:buttons], 8);
  [line.heightAnchor constraintGreaterThanOrEqualToConstant:30].active = YES;
  NSStackView* row = vstack(@[ line ], 4);
  row.alignment = NSLayoutAttributeLeading;
  row.edgeInsets = NSEdgeInsetsMake(8, 12, 8, 12);
  stretch(line, row, 12);
  if (!help.empty()) {
    NSTextField* why = label(S(help), 11, NSFontWeightRegular, NSColor.secondaryLabelColor, kHomeWidth - 24 - 16);
    NSStackView* under = hstack(@[ why ], 0);
    under.edgeInsets = NSEdgeInsetsMake(0, 16, 0, 0); // (under the name, not under the dot)
    [row addArrangedSubview:under];
  }
  return row;
}

/** One of the account's computers: Nézés and Irányítás apart, what else there is behind the dots. This one: how the others
 *  reach it is set in the profile. */
- (NSView*)computerRow:(const home::Computer&)c {
  NSMutableArray<NSView*>* buttons = [NSMutableArray array];
  if (c.own) {
    [buttons addObject:button(@"Beállítás…", nil, self, @selector(profile))];
  } else {
    NSButton* watch = button(@"Nézés", nil, self, @selector(watchComputer:));
    NSButton* control = button(@"Irányítás", nil, self, @selector(controlComputer:));
    NSButton* more = [NSButton buttonWithImage:symbol(@"ellipsis", 13, NSFontWeightSemibold) target:self action:@selector(computerMenu:)];
    watch.enabled = !c.watch.empty();
    control.enabled = !c.control.empty();
    if (control.enabled) control.bezelColor = NSColor.controlAccentColor;
    more.toolTip = @"További műveletek";
    for (NSButton* b in @[ watch, control, more ]) {
      b.identifier = S(c.id);
      b.accessibilityLabel = [NSString stringWithFormat:@"%@: %@", b == more ? more.toolTip : b.title, S(c.name)];
      if (!b.enabled) b.toolTip = S(c.help);
      [buttons addObject:b];
    }
  }
  NSColor* dot = !c.online ? NSColor.tertiaryLabelColor : !c.own && c.watch.empty() ? NSColor.systemGrayColor : NSColor.systemGreenColor;
  return [self listRow:dot name:c.name state:c.state help:c.help buttons:buttons];
}

/** A button of a device's row (or of the notice about it). */
- (NSButton*)deviceButton:(NSString*)title of:(const home::Device&)d action:(SEL)action {
  NSButton* b = button(title, nil, self, action);
  b.identifier = S(d.id);
  b.accessibilityLabel = [NSString stringWithFormat:@"%@: %@", title, S(d.name)];
  return b;
}

/** Engedélyezés (where this Mac may say yes) and Eltávolítás. */
- (NSArray<NSView*>*)deviceButtons:(const home::Device&)d {
  NSButton* out = [self deviceButton:@"Eltávolítás…" of:d action:@selector(removeDevice:)];
  if (d.approved || !home::canApprove(gAccount)) return @[ out ];
  NSButton* yes = [self deviceButton:@"Engedélyezés" of:d action:@selector(approveDevice:)];
  yes.bezelColor = NSColor.controlAccentColor;
  return @[ yes, out ];
}

/** Above Gépek: a device waits for a yes – or this Mac does. What settles it is right there, where one thing does. */
- (void)noticeRow {
  const std::string text = home::deviceNotice(gAccount);
  _notice.hidden = text.empty();
  if (text.empty()) return [_notice setRows:@[]];
  std::vector<home::Device> waiting;
  if (home::canApprove(gAccount))
    for (const home::Device& d : home::devices(gAccount))
      if (!d.approved) waiting.push_back(d);
  NSArray<NSView*>* buttons = @[];
  if (waiting.size() == 1) buttons = [self deviceButtons:waiting[0]];
  else if (!waiting.empty()) buttons = @[ button(@"Eszközök", nil, self, @selector(profile)) ];
  else if (!home::someApproved(gAccount)) buttons = @[ button(@"Hitelesítő kód bekapcsolása…", nil, self, @selector(totpOn)) ];
  NSImageView* icon = [NSImageView imageViewWithImage:symbol(waiting.empty() ? @"info.circle" : @"exclamationmark.triangle.fill", 15)];
  icon.contentTintColor = waiting.empty() ? NSColor.secondaryLabelColor : NSColor.systemOrangeColor;
  sizeTo(icon, 20, 18);
  NSMutableArray<NSView*>* lines = [NSMutableArray arrayWithObject:label(S(text), 12, NSFontWeightRegular, NSColor.labelColor, kHomeWidth - 24 - 28)];
  if (buttons.count) [lines addObject:hstack(buttons, 8)];
  NSStackView* words = vstack(lines, 9);
  words.alignment = NSLayoutAttributeLeading;
  NSStackView* row = hstack(@[ icon, words ], 8);
  row.alignment = NSLayoutAttributeTop;
  setMargins(row, NSEdgeInsetsMake(11, 12, 11, 12));
  [_notice setRows:@[ row ]];
}

/** The devices the account is signed in on. (A server from before them: nothing of this.) */
- (void)deviceRows {
  NSMutableArray<NSView*>* rows = [NSMutableArray array];
  for (const home::Device& d : home::devices(gAccount))
    [rows addObject:[self listRow:d.approved ? NSColor.systemGreenColor : NSColor.systemOrangeColor name:d.name state:d.state
                             help:U([NSString stringWithFormat:@"Belépett: %@ · utoljára itt: %@", dayText(d.added), dayText(d.seen)]) buttons:[self deviceButtons:d]]];
  [_devices setRows:rows];
  // (every approved device lost, only a stronger sign-in makes a new one an approved one: said while it can be set up)
  const bool spare = gAccount["totp"].b(false) || (gAccount["passkeys"].isArray() && !gAccount["passkeys"].items().empty());
  _devicesNote.stringValue = [@"A jóváhagyott eszközeid párosítás nélkül érhetik el azokat a gépeidet, amelyeken ezt bekapcsoltad. Az új eszközt a szerver mutatja be a gépednek. Ha ebben nem akarsz megbízni, hagyd kikapcsolva a gépen, és párosíts linkkel."
      stringByAppendingString:spare ? @"" : @"\n\nHa minden jóváhagyott eszközöd elveszne, passkey-jel vagy hitelesítő kóddal belépve az új eszközöd rögtön jóváhagyott lesz. Egyik sincs még beállítva: a Biztonság alatt megteheted."];
  for (NSView* v in @[ _devicesTitle, _devices, _devicesNote ]) v.hidden = !rows.count;
}

- (void)accountRows {
  [self noticeRow];
  [self deviceRows];
  NSMutableArray<NSView*>* rows = [NSMutableArray array];
  bool others = false;
  for (const home::Computer& c : accountComputers()) {
    [rows addObject:[self computerRow:c]];
    others |= !c.own;
  }
  if (!rows.count) [rows addObject:formRow(@"Még nincs géped a fiókban.", nil, [NSView new])];
  [_computers setRows:rows];
  _computersHint.hidden = others;

  NSMutableArray<NSView*>* rooms = [NSMutableArray array];
  for (const home::OpenRoom& r : home::openRooms(gAccount)) {
    NSMutableArray<NSView*>* buttons = [NSMutableArray array];
    if (r.own) {
      [buttons addObject:label(@"ez a gép", 11, NSFontWeightRegular, NSColor.secondaryLabelColor)];
    } else {
      NSButton* b = button(@"Belépés", nil, self, @selector(enterRoom:));
      b.identifier = S(r.code);
      b.accessibilityLabel = [NSString stringWithFormat:@"Belépés: %@", S(r.title)];
      [buttons addObject:b];
    }
    if (r.permanent) { // (its code lives until it is given up)
      NSButton* more = [NSButton buttonWithImage:symbol(@"ellipsis", 13, NSFontWeightSemibold) target:self action:@selector(roomMenu:)];
      more.identifier = S(r.code);
      more.toolTip = @"További műveletek";
      more.accessibilityLabel = [NSString stringWithFormat:@"További műveletek: %@", S(r.code)];
      [buttons addObject:more];
    }
    [rooms addObject:[self listRow:r.sharing ? NSColor.systemGreenColor : NSColor.tertiaryLabelColor name:r.title state:r.state help:"" buttons:buttons]];
  }
  if (!rooms.count) [rooms addObject:formRow(@"Most egyik géped sem oszt meg képernyőt.", nil, [NSView new])];
  [_rooms setRows:rooms];

  const bool code = gAccount["totp"].b(false);
  const size_t passkeys = gAccount["passkeys"].isArray() ? gAccount["passkeys"].items().size() : 0;
  NSString* kept = gDeviceNotKept   ? @"A kulcskarika nem őrizte meg ennek a Macnek a kulcsát, ezért a fiókod most nem látja eszköznek, és innen a gépeid nem irányíthatók. Oldd fel a kulcskarikát, és indítsd újra a Zeylut."
                   : gSignInNotKept ? @"A kulcskarika nem őrizte meg a belépést: a Zeylu következő indításakor újra be kell lépned."
                                    : @"";
  NSButton* logout = button(@"Kijelentkezés", nil, self, @selector(accountLogout));
  NSButton* security = button(@"Beállítás…", nil, self, @selector(securityClicked:));
  security.accessibilityLabel = @"Biztonság: beállítás";
  [_accWho setRows:@[
    [self listRow:kept.length ? NSColor.systemOrangeColor : NSColor.systemGreenColor name:gAccount["user"].str() state:"belépve" help:U(kept) buttons:@[ logout ]],
    formRow(@"Biztonság", [NSString stringWithFormat:@"hitelesítő kód: %@ · passkey: %@", code ? @"be" : @"ki", passkeys ? @(passkeys).stringValue : @"nincs"], security),
  ]];
  [self agentRows];
}

/** Passkeys are made and used in the browser: on the page, in its profile. */
- (void)openSite {
  NSURL* u = [NSURL URLWithString:S([self server])];
  if (u) [NSWorkspace.sharedWorkspace openURL:u];
}

/** The device a row's button belongs to, as the list has it now (gone meanwhile: nothing). */
static std::optional<home::Device> deviceOf(NSView* sender) {
  for (const home::Device& d : home::devices(gAccount))
    if ([S(d.id) isEqualToString:sender.identifier]) return d;
  return std::nullopt;
}

- (void)approveDevice:(NSButton*)sender {
  const auto d = deviceOf(sender);
  if (!d) return;
  [self askPassword:S("Engedélyezed: " + d->name + "?")
               text:@"Ezután irányíthatja a gépeidet, és más eszközt is engedélyezhet. Csak akkor engedélyezd, ha te léptél be rajta."
                 ok:@"Engedélyezés"
             danger:NO
             failed:@"Nem sikerült engedélyezni"
                for:Json::object().set("t", "device-approve").set("id", d->id)];
}

- (void)removeDevice:(NSButton*)sender {
  const auto d = deviceOf(sender);
  if (!d) return;
  [self askPassword:S("Eltávolítod a fiókodból: " + d->name + "?")
               text:d->here ? @"Ezen a Macen véget ér a belépés, és ami most fut, az is."
                            : @"Azonnal kijelentkezik, és ami rajta fut, az is véget ér. Csak új belépéssel és új jóváhagyással térhet vissza."
                 ok:@"Eltávolítás"
             danger:YES
             failed:@"Nem sikerült eltávolítani"
                for:Json::object().set("t", "device-remove").set("id", d->id)];
}

/* ---- Biztonság: the authenticator app, the password, signing out everywhere */

- (NSMenu*)securityMenu {
  NSMenu* menu = [NSMenu new];
  auto add = [&](NSString* title, SEL action) { [menu addItemWithTitle:title action:action keyEquivalent:@""].target = self; };
  if (gAccount["totp"].b(false)) add(@"Hitelesítő kód kikapcsolása…", @selector(totpOff));
  else add(@"Hitelesítő kód bekapcsolása…", @selector(totpOn));
  add(@"Passkey a weblapon…", @selector(openSite));
  [menu addItem:NSMenuItem.separatorItem];
  add(@"Jelszó módosítása…", @selector(changePassword));
  add(@"Kijelentkezés minden eszközön…", @selector(logoutEverywhere));
  return menu;
}

- (void)securityClicked:(NSButton*)sender {
  [[self securityMenu] popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(sender.bounds) + 4) inView:sender];
}

/** The authenticator app gets its key, and the first code from it shows that it has it. */
- (void)totpOn {
  __weak SSWin* weak = self;
  askSignedIn(Json::object().set("t", "account-totp"), ^(const Json& e, const std::string& why) {
    if (!why.empty()) [weak say:@"Nem sikerült bekapcsolni a hitelesítő kódot" why:accountWhy(why)];
    else [weak totpAsk:e["secret"].str("") uri:e["uri"].str("") wrong:@""];
  });
}

/** … the key to scan or to type, and the code. Where the account has no approved device yet, this Mac becomes the first:
 *  that takes the password too. (Asked again with the same key while something was wrong.) */
- (void)totpAsk:(std::string)secret uri:(std::string)uri wrong:(NSString*)wrong {
  if (!gAccount.isObject()) return;
  const bool first = gAccount["devices"].isArray() && !home::someApproved(gAccount);
  std::string spaced;
  for (size_t i = 0; i < secret.size(); i++) {
    if (i && i % 4 == 0) spaced += ' ';
    spaced += secret[i];
  }
  NSView* key = [[SSFlipped alloc] initWithFrame:NSMakeRect(0, 0, 280, 196)];
  NSImageView* qr = [NSImageView imageViewWithImage:qrImage(uri, 160) ?: [NSImage new]];
  qr.frame = NSMakeRect(60, 0, 160, 160);
  qr.accessibilityLabel = @"QR-kód a hitelesítő alkalmazásnak";
  NSTextField* typed = [NSTextField labelWithString:S(spaced)];
  typed.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold];
  typed.alignment = NSTextAlignmentCenter;
  typed.selectable = YES;
  typed.accessibilityLabel = @"A hitelesítő alkalmazás kulcsa";
  typed.frame = NSMakeRect(0, 170, 280, 18);
  [key addSubview:qr];
  [key addSubview:typed];
  NSString* text = @"Olvasd be a képet a hitelesítő alkalmazásoddal, vagy írd be a kulcsot, majd add meg az első kódot. A kulcsot csak most látod.";
  if (first) text = [text stringByAppendingString:@" Add meg a jelszavadat is: ezzel ez a Mac lesz az első jóváhagyott eszközöd."];
  if (wrong.length) text = [NSString stringWithFormat:@"%@\n\n%@", wrong, text];
  NSMutableArray<NSTextField*>* fields = [NSMutableArray arrayWithObject:askField(@"hitelesítő kód: 6 számjegy", false)];
  if (first) [fields addObject:askField(@"a fiókod jelszava", true)];
  __weak SSWin* weak = self;
  [self askAll:@"Hitelesítő kód bekapcsolása" text:text above:key fields:fields ok:@"Bekapcsolás" danger:NO
        action:^(NSArray<NSString*>* answers) {
          Json m = Json::object().set("t", "account-totp-on").set("code", U(answers[0]));
          if (answers.count > 1) m.set("password", U(answers[1]));
          askSignedIn(m, ^(const Json&, const std::string& why) {
            if (why == "account-code" || why == "account-auth") [weak totpAsk:secret uri:uri wrong:accountWhy(why)];
            else if (!why.empty()) [weak say:@"Nem sikerült bekapcsolni a hitelesítő kódot" why:accountWhy(why)];
          });
        }
     otherwise:nil];
}

- (void)totpOff {
  [self totpOff:@""];
}

- (void)totpOff:(NSString*)wrong {
  __weak SSWin* weak = self;
  NSString* text = @"Utána belépéskor elég a jelszavad. Egy új eszközödet pedig csak egy már jóváhagyott eszközödön vagy passkey-jel engedheted be.";
  [self askAll:@"Kikapcsolod a hitelesítő kódot?" text:wrong.length ? [NSString stringWithFormat:@"%@\n\n%@", wrong, text] : text above:nil
        fields:@[ askField(@"a fiókod jelszava", true), askField(@"hitelesítő kód: 6 számjegy", false) ] ok:@"Kikapcsolás" danger:YES
        action:^(NSArray<NSString*>* answers) {
          askSignedIn(Json::object().set("t", "account-totp-off").set("password", U(answers[0])).set("code", U(answers[1])), ^(const Json&, const std::string& why) {
            if (why == "account-code" || why == "account-auth") [weak totpOff:accountWhy(why)];
            else if (!why.empty()) [weak say:@"Nem sikerült kikapcsolni a hitelesítő kódot" why:accountWhy(why)];
          });
        }
     otherwise:nil];
}

- (void)changePassword {
  [self changePassword:@""];
}

- (void)changePassword:(NSString*)wrong {
  __weak SSWin* weak = self;
  NSString* text = @"Minden más eszközödön véget ér a belépés: ott az új jelszóval kell újra belépned. Ezen a Macen belépve maradsz.";
  [self askAll:@"Jelszó módosítása" text:wrong.length ? [NSString stringWithFormat:@"%@\n\n%@", wrong, text] : text above:nil
        fields:@[ askField(@"a mostani jelszavad", true), askField(@"az új jelszó: legalább 10 karakter", true), askField(@"az új jelszó még egyszer", true) ] ok:@"Módosítás" danger:NO
        action:^(NSArray<NSString*>* answers) {
          if (answers[1].length < 10 || answers[1].length > 128) return [weak changePassword:@"Az új jelszó legalább 10 karakter legyen."];
          if (![answers[1] isEqualToString:answers[2]]) return [weak changePassword:@"A két új jelszó nem egyezik."];
          Json m = Json::object().set("t", "account-password").set("password", U(answers[0])).set("newPassword", U(answers[1])).set("label", "Mac – " + macComputerName());
          askSignedIn(m, ^(const Json&, const std::string& why) {
            if (why == "account-auth") [weak changePassword:accountWhy(why)];
            else if (!why.empty()) [weak say:@"Nem sikerült módosítani a jelszót" why:accountWhy(why)];
            else [weak say:@"Új jelszavad van" why:@"A többi eszközödön ezzel kell újra belépned."];
          });
        }
     otherwise:nil];
}

- (void)logoutEverywhere {
  [self askPassword:@"Kijelentkezel mindenhol?"
               text:@"Minden eszközön kijelentkezel, ezen is. Ami most fut, az véget ér. Utána a jelszavaddal lépsz be újra."
                 ok:@"Kijelentkezés mindenhol"
             danger:YES
             failed:@"Nem sikerült mindenhol kijelentkezni"
                for:Json::object().set("t", "account-revoke-sessions")];
}

/* ---- a permanent room: given up, its code and its invitations end */

- (NSMenu*)menuOfRoom:(NSString*)code {
  NSMenu* menu = [NSMenu new];
  NSMenuItem* out = [menu addItemWithTitle:@"Állandó szoba törlése…" action:@selector(deleteRoom:) keyEquivalent:@""];
  out.target = self;
  out.representedObject = code;
  return menu;
}

- (void)roomMenu:(NSButton*)sender {
  [[self menuOfRoom:sender.identifier] popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(sender.bounds) + 4) inView:sender];
}

- (void)deleteRoom:(NSMenuItem*)item {
  [self askDeleteRoom:U(item.representedObject)];
}

- (void)askDeleteRoom:(std::string)code {
  if (code.empty()) return;
  __weak SSWin* weak = self;
  [self ask:@"Törlöd az állandó szobát?"
       text:S("A(z) " + code + " kód és a szoba minden meghívója megszűnik. Ha éppen megosztasz benne, az is véget ér. Ezt nem lehet visszavonni.")
         ok:@"Szoba törlése" cancel:@"Mégse" danger:YES
     action:^{
       askSignedIn(Json::object().set("t", "room-delete").set("code", code), ^(const Json&, const std::string& why) {
         if (!why.empty()) [weak say:@"Nem sikerült törölni a szobát" why:why == "notfound" ? @"Ez a szoba már nincs meg." : accountWhy(why)];
       });
     }];
}

- (void)accountNote:(NSString*)text {
  _accNote.stringValue = text;
  _accNote.hidden = !text.length;
  [self fitWindow:YES];
}

/** Állandó elérés: the login item (on, off, waiting for approval) and the permissions it needs. */
- (void)agentRows {
  const LoginItem state = loginItemState();
  NSView* toggle = [NSView new];
  sizeTo(toggle, 1, 1);
  if (state != LoginItem::Unavailable && state != LoginItem::NotInstalled && !gAgentRenewing)
    toggle = button(state == LoginItem::On ? @"Kikapcsolás" : state == LoginItem::NeedsApproval ? @"Beállítások…" : @"Bekapcsolás", nil, self, @selector(agentToggle));
  const bool screen = screenRecordingAllowed(), ax = accessibilityAllowed();
  NSView* screenControl = [NSView new];
  sizeTo(screenControl, 1, 1);
  if (!screen) screenControl = button(@"Engedélyezés…", nil, self, @selector(agentScreenPermission));
  NSView* axControl = [NSView new];
  sizeTo(axControl, 1, 1);
  if (!ax) axControl = button(@"Beállítások…", nil, self, @selector(agentAccessibility));
  const bool on = state == LoginItem::On, own = ownDevicesComeIn(), view = agentViewOn();
  _ownSwitch.state = own ? NSControlStateValueOn : NSControlStateValueOff;
  _viewSwitch.state = view ? NSControlStateValueOn : NSControlStateValueOff;
  _controlSwitch.state = view && agentControlOn() ? NSControlStateValueOn : NSControlStateValueOff;
  _controlSwitch.enabled = view; // (nobody drives what they cannot see)
  const bool control = view && agentControlOn(), clipboard = control && agentClipOn();
  _clipSwitch.state = clipboard ? NSControlStateValueOn : NSControlStateValueOff;
  _clipSwitch.enabled = control; // (it is shared with whoever drives it)
  _filesSwitch.state = agentFilesOn() ? NSControlStateValueOn : NSControlStateValueOff;
  NSMutableArray<NSView*>* rows = [NSMutableArray arrayWithObject:formRow(@"Bejelentkezéskor indul", gAgentRenewing ? @"újraindul ezzel a verzióval…" : loginItemText(state), toggle)];
  if (on) [rows addObjectsFromArray:@[ _ownRow, _viewRow, _controlRow, _clipRow, _filesRow ]];
  [rows addObjectsFromArray:@[
    formRow(@"Képernyőfelvétel", screen ? @"engedélyezve" : @"nincs engedély: enélkül nincs kép", screenControl),
    formRow(@"Kisegítő hozzáférés", ax ? @"engedélyezve" : @"nincs engedély: enélkül nem irányítható", axControl),
  ]];
  if (const ClipAccess read = macClipAccess(NSPasteboard.generalPasteboard); on && clipboard && read != ClipAccess::Yes)
    [rows addObject:formRow(@"Beillesztés más appokból", @"nincs engedély: amit itt másolsz, nem megy át", button(read == ClipAccess::New ? @"Engedélyezés…" : @"Beállítások…", nil, self, @selector(agentClipAccess)))];
  [_agentGroup setRows:rows];
  // (off: what it will be like, turned on – the first time the account's own devices come in with it: agentToggle)
  const bool comeIn = on || ![self firstTimeOn] ? own : true;
  _alwaysNote.stringValue = [NSString stringWithFormat:@"%@ %@ Zárolt képernyőn senki nem irányíthatja.",
      on ? @"Ez a Mac az ablak bezárása után is elérhető marad. A menüsorban látod, ki kapcsolódik, és ott azonnal le is állíthatod."
         : @"Bekapcsolva ez a Mac ablak nélkül is elérhető. A menüsorban látod, ki kapcsolódik, és ott azonnal le is állíthatod.",
      comeIn ? @"A fiókodban jóváhagyott eszközeid párosítás nélkül érik el, más csak akkor, ha ezzel a Mackel párosítottad."
             : @"Csak azok az eszközök érik el, amelyeket ezzel a Mackel párosítottál."];
  [self placeRows];
  [self pairedRows];
  [self applyShare]; // (Távoli asztal says whether it is on)
}

/** The folders the devices that come in may use: each with its direction, and why it cannot be opened now, if so. */
- (void)placeRows {
  const bool on = loginItemState() == LoginItem::On && agentFilesOn();
  _placesTitle.hidden = _places.hidden = _placesNote.hidden = !on;
  if (!on) return;
  NSMutableArray<NSView*>* rows = [NSMutableArray array];
  const std::vector<places::Place> all = agentPlaces();
  const std::vector<std::string> names = places::titles(all);
  for (size_t i = 0; i < all.size(); i++) {
    NSString* path = S(all[i].path);
    NSPopUpButton* way = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (const char* w : places::kWays) [way addItemWithTitle:S(w)];
    [way selectItemAtIndex:places::way(all[i])];
    way.controlSize = NSControlSizeSmall;
    way.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    way.target = self;
    way.action = @selector(placeWay:);
    way.translatesAutoresizingMaskIntoConstraints = NO;
    way.accessibilityLabel = S("Irány: " + names[i]);
    NSButton* off = iconButton(@"minus.circle", self, @selector(placeOff:));
    off.toolTip = off.accessibilityLabel = S("Mappa elvétele: " + names[i]);
    way.identifier = off.identifier = path;
    const auto why = _placeWhy.find(all[i].path);
    const std::string help = why == _placeWhy.end() ? ""
                             : why->second == "denied" ? "A macOS nem engedi megnyitni. Rendszerbeállítások, Adatvédelem és biztonság, Fájlok és mappák: ott engedélyezd a Zeylunak."
                             : why->second == "missing" ? "Ez a mappa most nincs meg."
                                                        : "Most nem nyitható meg.";
    [rows addObject:[self listRow:help.empty() ? NSColor.systemGreenColor : NSColor.systemOrangeColor name:names[i] state:U(path.stringByAbbreviatingWithTildeInPath) help:help buttons:@[ way, off ]]];
  }
  if (all.empty()) {
    NSStackView* none = hstack(@[ label(S(places::kNoFolders), 12, NSFontWeightRegular, NSColor.systemOrangeColor, kHomeWidth - 24) ], 0);
    setMargins(none, NSEdgeInsetsMake(9, 12, 9, 12));
    [rows addObject:none];
  }
  NSStackView* more = hstack(@[ spacer(), button(S(places::kAdd), @"plus", self, @selector(placeAdd)) ], 0);
  setMargins(more, NSEdgeInsetsMake(8, 12, 8, 12));
  [rows addObject:more];
  [_places setRows:rows];
}

- (void)keepPlaces:(const std::vector<places::Place>&)all {
  [NSUserDefaults.standardUserDefaults setObject:S(places::text(all)) forKey:kAgentPlaces]; // (the agent sees it: what is on its way elsewhere stops now)
  [self refreshAgent];
}

- (void)placeWay:(NSPopUpButton*)sender {
  std::vector<places::Place> all = agentPlaces();
  for (places::Place& p : all)
    if (places::same(p.path, U(sender.identifier))) places::setWay(p, int(sender.indexOfSelectedItem));
  [self keepPlaces:all];
}

- (void)placeOff:(NSButton*)sender {
  std::vector<places::Place> all = agentPlaces();
  const std::string path = U(sender.identifier);
  all.erase(std::remove_if(all.begin(), all.end(), [&](const places::Place& p) { return places::same(p.path, path); }), all.end());
  _placeWhy.erase(path);
  [self keepPlaces:all];
}

- (void)placeAdd {
  NSOpenPanel* p = [NSOpenPanel openPanel];
  p.canChooseDirectories = YES;
  p.canChooseFiles = NO;
  p.allowsMultipleSelection = YES;
  p.canCreateDirectories = YES;
  p.prompt = @"Hozzáadás";
  p.message = @"Melyik mappát érhetik el az eszközeid? Minden, ami benne van, elérhető lesz nekik.";
  __weak SSWin* weak = self;
  [p beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              NSMutableArray<NSString*>* paths = [NSMutableArray array];
              for (NSURL* u in p.URLs)
                if (u.path.length) [paths addObject:u.path];
              if (r == NSModalResponseOK) dispatch_async(dispatch_get_main_queue(), ^{ [weak addPlaces:paths]; }); // (once that sheet is gone)
            }];
}

/** One after the other: what an owner should think of before giving one is asked first. */
- (void)addPlaces:(NSArray<NSString*>*)paths {
  if (!paths.count) return;
  NSString* path = paths[0];
  NSArray<NSString*>* rest = [paths subarrayWithRange:NSMakeRange(1, paths.count - 1)];
  __weak SSWin* weak = self;
  void (^add)(void) = ^{
    SSWin* win = weak;
    if (!win) return;
    std::vector<places::Place> all = agentPlaces();
    const std::string why = places::add(all, places::Place{U(path.precomposedStringWithCanonicalMapping), U([NSFileManager.defaultManager displayNameAtPath:path])});
    if (why.empty()) {
      [win keepPlaces:all];
      [win lookIntoPlaces];
      [win addPlaces:rest];
    } else {
      [win ask:@"Ezt a mappát nem adtuk hozzá" text:S(why) ok:@"Rendben" cancel:nil danger:NO action:^{ [weak addPlaces:rest]; }];
    }
  };
  const std::string risk = places::risk(U(path), U(NSHomeDirectory()));
  if (risk.empty()) return add();
  [self ask:[NSString stringWithFormat:@"Biztosan ezt a mappát adod meg? %@", [NSFileManager.defaultManager displayNameAtPath:path]] text:S(risk) ok:@"Hozzáadás" cancel:@"Mégse" danger:YES
         action:add
      otherwise:^{ [weak addPlaces:rest]; }];
}

/** Whether each can be opened (macOS may ask its user now), and then shown. */
- (void)lookIntoPlaces {
  __weak SSWin* weak = self;
  const std::vector<places::Place> all = agentPlaces();
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ // (it waits there for the answer)
    std::map<std::string, std::string> found;
    for (const places::Place& p : all)
      if (const std::string why = macTryFolder(p.path); !why.empty()) found[p.path] = why;
    dispatch_async(dispatch_get_main_queue(), ^{
      SSWin* win = weak;
      if (!win || win->_placeWhy == found) return;
      win->_placeWhy = found;
      [win placeRows];
      [win fitWindow:NO];
    });
  });
}

- (void)viewSwitched {
  [NSUserDefaults.standardUserDefaults setBool:_viewSwitch.state == NSControlStateValueOn forKey:kAgentView]; // (the agent sees it: the picture ends now)
  [self refreshAgent];
}

- (void)clipSwitched {
  [NSUserDefaults.standardUserDefaults setBool:_clipSwitch.state == NSControlStateValueOn forKey:kAgentClip]; // (the agent sees it: from now on, or no longer)
  [self refreshAgent];
}

/** macOS lets what other apps copied be read only as its user says – and asks only once an app has tried. */
- (void)agentClipAccess {
  if (macClipAccess(NSPasteboard.generalPasteboard) == ClipAccess::New) macClipLook(NSPasteboard.generalPasteboard);
  if (macClipAccess(NSPasteboard.generalPasteboard) != ClipAccess::Yes) openPrivacyPane(@"Pasteboard");
  [self refreshAgent];
}

- (void)filesSwitched {
  const bool on = _filesSwitch.state == NSControlStateValueOn;
  [NSUserDefaults.standardUserDefaults setBool:on forKey:kAgentFiles]; // (… what is on its way stops now)
  [self refreshAgent];
  if (on) [self lookIntoPlaces];
}

/** Always-on access was never on here: turning it on then lets the account's own devices in at once. (Where it was on
 *  before they existed, that is the owner's own choice: the switch says what changes.) */
- (bool)firstTimeOn {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  return ![ud objectForKey:kOwnDevices] && ![ud objectForKey:kAgentRuns] && ![ud dictionaryForKey:kAgentPaired].count;
}

/** The account's own devices without pairing: turned on after what changes with it is said, off at once. */
- (void)ownSwitched {
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  if (_ownSwitch.state != NSControlStateValueOn) {
    [ud setBool:NO forKey:kOwnDevices]; // (the agent sees it: who is here only through the account goes now)
    [self refreshAgent];
    return;
  }
  __weak SSWin* weak = self;
  [self ask:@"Beengeded a saját eszközeidet párosítás nélkül?"
           text:@"Ami változik: eddig minden eszközt egyszer párosítottál ezzel a Mackel, és mindkét képernyőn ugyanazt a kódot láttad. Ezután a fiókodban jóváhagyott eszközök e nélkül is elérik. Hogy melyek ezek, azt a szerver mondja meg ennek a Macnek.\n\nAmi nem változik: a kapcsolat két vége közt minden titkosított, és egy új eszköz csak akkor juthat be, ha egy már jóváhagyott eszközödön engedélyezed. Bármelyiket bármikor eltávolíthatod: Profil, Eszközök."
             ok:@"Bekapcsolás" cancel:@"Mégse" danger:NO
         action:^{
           [ud setBool:YES forKey:kOwnDevices];
           [weak refreshAgent];
         }
      otherwise:^{ [weak refreshAgent]; }];
}

- (void)controlSwitched {
  [NSUserDefaults.standardUserDefaults setBool:_controlSwitch.state == NSControlStateValueOn forKey:kAgentControl];
  [self refreshAgent];
}

/** The devices paired with this Mac: each can be taken back alone. */
- (void)pairedRows {
  NSDictionary* paired = [NSUserDefaults.standardUserDefaults dictionaryForKey:kAgentPaired];
  NSMutableArray<NSView*>* rows = [NSMutableArray array];
  for (NSString* pub in [paired keysSortedByValueUsingSelector:@selector(localizedStandardCompare:)]) {
    if (![paired[pub] isKindOfClass:NSString.class]) continue;
    NSButton* out = button(@"Megszüntetés…", nil, self, @selector(unpairDevice:));
    out.identifier = pub;
    out.accessibilityLabel = [@"Párosítás megszüntetése: " stringByAppendingString:paired[pub]];
    [rows addObject:formRow(paired[pub], nil, out)];
  }
  [_paired setRows:rows];
  _paired.hidden = _pairedTitle.hidden = !rows.count;
}

- (void)unpairDevice:(NSButton*)sender {
  NSString* pub = sender.identifier;
  NSString* name = [NSUserDefaults.standardUserDefaults dictionaryForKey:kAgentPaired][pub];
  if (![name isKindOfClass:NSString.class]) return;
  __weak SSWin* weak = self;
  [self ask:[NSString stringWithFormat:@"Megszünteted a párosítást: %@?", name]
           text:ownDevicesComeIn() ? @"Ha éppen kapcsolódik, azonnal kilép. Ha a fiókodban jóváhagyott eszköz, párosítás nélkül továbbra is bejuthat: azt az Eszközök alatt távolíthatod el."
                                   : @"Ha éppen kapcsolódik, azonnal kilép. Csak új párosítással térhet vissza."
             ok:@"Megszüntetés" cancel:@"Mégse" danger:YES
         action:^{
           NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
           NSMutableDictionary* left = [[ud dictionaryForKey:kAgentPaired] mutableCopy];
           [left removeObjectForKey:pub];
           [ud setObject:left forKey:kAgentPaired]; // (the agent sees it, and lets that one go)
           [weak refreshAgent];
         }];
}

- (void)refreshAgent {
  if (!gAccount.isObject()) return;
  if (!_placeWhy.empty()) [self lookIntoPlaces]; // (allowed in System Settings meanwhile, perhaps)
  [self agentRows];
  [self fitWindow:NO];
}

/** The agent is this version's from now on (why: it did not start). */
- (void)agentRenewed:(NSString*)why {
  if (why) [self accountNote:[@"Az állandó elérés nem indult el: " stringByAppendingString:why]];
  [self refreshAgent];
}

- (void)agentToggle {
  if (gAgentRenewing) return;
  const LoginItem state = loginItemState();
  if (state == LoginItem::NeedsApproval) {
    if (@available(macOS 13.0, *)) [SMAppService openSystemSettingsLoginItems];
    return;
  }
  NSString* why = @"";
  const bool on = state != LoginItem::On;
  if (on && [self firstTimeOn]) [NSUserDefaults.standardUserDefaults setBool:YES forKey:kOwnDevices]; // (as the note under it says)
  if (on && !screenRecordingAllowed()) CGRequestScreenCaptureAccess(); // (asked once; without it: no picture)
  if (!setLoginItem(on, &why)) {
    [self accountNote:[(on ? @"Nem sikerült bekapcsolni: " : @"Nem sikerült kikapcsolni: ") stringByAppendingString:why]];
  } else {
    [self accountNote:@""];
    if (@available(macOS 13.0, *))
      if (on && loginItemState() == LoginItem::NeedsApproval) [SMAppService openSystemSettingsLoginItems];
    // turned on – and does it start? (macOS may refuse it: said, or put right, in a while)
    __weak SSWin* weak = self;
    if (on)
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        gAgentRenewFailed = false;
        renewLoginItem(^(NSString* why) { [weak agentRenewed:why]; });
        [weak refreshAgent];
      });
  }
  [self accountChanged];
}

- (void)agentScreenPermission {
  CGRequestScreenCaptureAccess();
  openPrivacyPane(@"ScreenCapture");
}

- (void)agentAccessibility {
  NSDictionary* o = @{(__bridge NSString*)kAXTrustedCheckOptionPrompt : @YES};
  AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)o);
  openPrivacyPane(@"Accessibility");
}

- (void)accountLogout {
  [self ask:@"Kijelentkezel a fiókból?" text:@"Amíg újra be nem lépsz, innen nem oszthatsz meg, nem nézhetsz és nem irányíthatsz semmit. Ami most fut, az véget ér." ok:@"Kijelentkezés" cancel:@"Mégse"
      danger:NO
      action:^{
        __weak SSWin* weak = self;
        askSignedIn(Json::object().set("t", "account-logout"), ^(const Json&, const std::string& why) {
          if (!why.empty()) [weak say:@"Nem sikerült kijelentkezni" why:accountWhy(why)];
        });
      }];
}

/** The computer a row's button belongs to, as the list has it now (gone meanwhile: nothing). */
static std::optional<home::Computer> computerOf(NSView* sender) {
  for (const home::Computer& c : accountComputers())
    if ([S(c.id) isEqualToString:sender.identifier]) return c;
  return std::nullopt;
}

/** Nézés: nothing of ours goes there. Irányítás: control is asked for at once (the yes is that computer's). */
- (void)open:(const std::string&)room of:(const home::Computer&)c control:(bool)control {
  if (room.empty()) return;
  [self watch:room];
  if (!_engine) return;
  _fullAtPicture = opensFull(c.id);
  if (control) _engine->requestControl(true);
}

- (void)watchComputer:(NSButton*)sender {
  if (const auto c = computerOf(sender)) [self open:c->watch of:*c control:false];
}

- (void)controlComputer:(NSButton*)sender {
  if (const auto c = computerOf(sender)) [self open:c->control of:*c control:true];
}

- (void)openDesktop:(const std::string&)computer {
  for (const home::Computer& c : accountComputers())
    if (c.id == computer) return [self open:c.control of:c control:true];
}

- (void)enterRoom:(NSButton*)sender {
  [self watch:U(sender.identifier)];
}

/** What else there is to a computer. */
- (NSMenu*)menuOf:(const home::Computer&)c {
  NSMenu* menu = [NSMenu new];
  if (c.os == "windows") { // (also when it is not there: it can be woken, and what it said last is kept)
    [menu addItemWithTitle:S(powerwords::kName + std::string("…")) action:@selector(openStart:) keyEquivalent:@""];
    [menu addItem:NSMenuItem.separatorItem];
  }
  [menu addItemWithTitle:@"Megnyitás teljes képernyőn" action:@selector(toggleOpensFull:) keyEquivalent:@""].state = opensFull(c.id) ? NSControlStateValueOn : NSControlStateValueOff;
  [menu addItem:NSMenuItem.separatorItem];
  [menu addItemWithTitle:@"Eltávolítás a fiókból…" action:@selector(removeComputer:) keyEquivalent:@""];
  for (NSMenuItem* i in menu.itemArray) {
    i.target = self;
    i.representedObject = S(c.id);
  }
  return menu;
}

- (void)openStart:(NSMenuItem*)item {
  [starts() open:U(item.representedObject)];
}

- (void)computerMenu:(NSButton*)sender {
  if (const auto c = computerOf(sender)) [[self menuOf:*c] popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(sender.bounds) + 4) inView:sender];
}

- (void)toggleOpensFull:(NSMenuItem*)item {
  setOpensFull(U(item.representedObject), item.state != NSControlStateValueOn);
}

- (void)removeComputer:(NSMenuItem*)item {
  const std::string id = U(item.representedObject);
  std::string name;
  for (const home::Computer& c : accountComputers())
    if (c.id == id) name = c.name;
  if (name.empty()) return;
  [self ask:S("Eltávolítod a fiókból: " + name + "?") text:@"A gép újra megjelenik, ha azon ismét belépnek ebbe a fiókba." ok:@"Eltávolítás" cancel:@"Mégse" danger:YES
      action:^{
        __weak SSWin* weak = self;
        askSignedIn(Json::object().set("t", "computer-remove").set("id", id), ^(const Json&, const std::string& why) {
          if (!why.empty()) [weak say:@"Nem sikerült eltávolítani" why:accountWhy(why)];
        });
      }];
}

- (void)tabChanged {
  [self openPane:_tabs.selectedSegment];
}

- (void)profile {
  [self openPane:_pane == kProfilePane ? kComputersPane : kProfilePane];
}

- (void)openPane:(NSInteger)pane {
  const CGFloat from = pane < _pane ? -28 : 28;
  _pane = std::clamp<NSInteger>(pane, kComputersPane, kProfilePane);
  _share = Share::Choices; // (sharing starts from what it is for)
  if (_pane == kProfilePane && _signedIn) [self agentRows]; // (the login item, the permissions, the paired devices: as they are now)
  fade(_home, 0.2);
  [self applyTab];
  springIn(@[ _computersPane, _roomsPane, _sharePane, _profilePane ][NSUInteger(_pane)], from, 0, 0.45, 0.86); // (in from its side)
  if (_pane != kProfilePane) [NSUserDefaults.standardUserDefaults setInteger:_pane forKey:@"homeTab"];
  [self fitWindow:YES];
  [_window makeFirstResponder:_pane == kRoomsPane ? _code : nil];
}

/** What the sharer chose: the lossless picture, or the chosen H.265 quality. */
- (const Quality*)chosenQuality {
  if (_lossless.state == NSControlStateValueOn) return &kLosslessQuality;
  return &kQualities[std::max<NSInteger>(_qualityPopup.indexOfSelectedItem, 0)];
}

- (void)qualityChanged {
  const bool lossless = _lossless.state == NSControlStateValueOn;
  _qualityPopup.enabled = !lossless; // (the lossless picture is always the original size)
  _qualityHint.stringValue = @([self chosenQuality]->hint);
  [NSUserDefaults.standardUserDefaults setBool:lossless forKey:@"lossless"];
}

- (void)setError:(NSTextField*)l text:(NSString*)text {
  l.stringValue = text ?: @"";
  bool show = text.length > 0;
  l.hidden = !show;
  if (show) {
    l.alphaValue = 0;
    animateAlpha(l, 1);
    dispatch_async(dispatch_get_main_queue(), ^{ springIn(l, 0, 8, 0.38, 0.75); }); // (once it is laid out)
  }
  [self fitWindow:YES];
}

- (void)controlTextDidChange:(NSNotification*)n {
  if (n.object == _guestLink && !_guestError.hidden) [self setError:_guestError text:@""];
  if (n.object != _code) return;
  if (!_joinError.hidden) [self setError:_joinError text:@""];
  [NSUserDefaults.standardUserDefaults setObject:_code.stringValue forKey:@"watchCode"];
}

/** Home, with what went wrong under the field it is about. */
- (void)homeWith:(NSString*)text {
  [self stopToHome];
  if (_signedIn) {
    _pane = kRoomsPane;
    [self applyTab];
  }
  [self setError:_signedIn ? _joinError : _guestError text:text];
}

/* ---- sharing */

- (void)makeHost {
  _liveDot = makeDot(NSColor.systemRedColor, 7);
  _liveText = label(@"ÉLŐ", 11, NSFontWeightBold, NSColor.systemRedColor);
  NSStackView* pill = hstack(@[ _liveDot, _liveText ], 6);
  setMargins(pill, NSEdgeInsetsMake(3, 9, 3, 10));
  pill.wantsLayer = YES;
  pill.layer.cornerRadius = 10;
  _livePill = pill;
  NSTextField* caption = label(@"SZOBAKÓD", 11, NSFontWeightSemibold, NSColor.secondaryLabelColor);
  _roomCode = label(@"······", 40, NSFontWeightBold, NSColor.labelColor);
  _roomCode.font = [NSFont monospacedSystemFontOfSize:40 weight:NSFontWeightBold];
  _roomCode.selectable = YES;
  _link = label(@"", 12, NSFontWeightRegular, NSColor.secondaryLabelColor);
  _link.lineBreakMode = NSLineBreakByTruncatingMiddle;
  _link.selectable = YES;
  [_link.widthAnchor constraintLessThanOrEqualToConstant:kHostWidth].active = YES;
  _copyButton = button(@"Link másolása", @"doc.on.doc", self, @selector(copyLink));
  _copyButton.controlSize = NSControlSizeLarge;
  [_copyButton.widthAnchor constraintGreaterThanOrEqualToConstant:200].active = YES;
  // temporary read-only invitations: a new one (its link to the clipboard), invite-only, revoking one
  _inviteButton = button(@"Ideiglenes nézés…", @"person.badge.plus", self, @selector(inviteMenu:));
  _inviteButton.controlSize = NSControlSizeLarge;
  _inviteButton.enabled = NO;
  _invites = Json::array();
  NSStackView* linkButtons = hstack(@[ _copyButton, _inviteButton ], 8);
  // how it goes
  _statusSpinner = [NSProgressIndicator new];
  _statusSpinner.style = NSProgressIndicatorStyleSpinning;
  _statusSpinner.controlSize = NSControlSizeSmall;
  _statusSpinner.displayedWhenStopped = NO;
  sizeTo(_statusSpinner, 16, 16);
  _statusDot = makeDot(NSColor.systemGreenColor);
  _status = label(@"", 13, NSFontWeightRegular, NSColor.labelColor, kHostWidth - 60);
  NSStackView* statusRow = hstack(@[ _statusSpinner, _statusDot, _status, spacer() ], 9);
  setMargins(statusRow, NSEdgeInsetsMake(10, 12, 10, 12));
  _info = label(@"", 11.5, NSFontWeightRegular, NSColor.secondaryLabelColor, kHostWidth - 24);
  NSStackView* infoRow = hstack(@[ _info, spacer() ], 0);
  setMargins(infoRow, NSEdgeInsetsMake(9, 12, 9, 12));
  SSGroup* status = [SSGroup new];
  [status setRows:@[ statusRow, infoRow ]];
  // the viewers
  _viewerCount = label(@"", 12, NSFontWeightRegular, NSColor.secondaryLabelColor);
  _dismissButton = button(@"Minden néző kiléptetése", nil, self, @selector(askDismiss));
  _dismissButton.controlSize = NSControlSizeSmall;
  _dismissButton.toolTip = @"Mindenki kilép, és magától nem tér vissza";
  _dismissButton.hidden = YES;
  NSStackView* viewersHead = hstack(@[ label(@"Nézők", 13, NSFontWeightSemibold, NSColor.labelColor), _viewerCount, spacer(), _dismissButton ], 8);
  viewersHead.edgeInsets = NSEdgeInsetsMake(0, 4, 0, 4);
  NSView* none = [NSView new];
  none.translatesAutoresizingMaskIntoConstraints = NO;
  NSTextField* noneText = label(@"Még nincs néző – küldd el a linket vagy a kódot.", 12.5, NSFontWeightRegular, NSColor.secondaryLabelColor);
  [none addSubview:noneText];
  [NSLayoutConstraint activateConstraints:@[
    [none.heightAnchor constraintEqualToConstant:56], [noneText.centerXAnchor constraintEqualToAnchor:none.centerXAnchor],
    [noneText.centerYAnchor constraintEqualToAnchor:none.centerYAnchor]
  ]];
  _noViewers = none;
  _viewersGroup = [SSGroup new];
  [_viewersGroup setRows:@[ _noViewers ]];
  _pauseButton = button(@"Szünet", @"pause.fill", self, @selector(togglePause));
  NSButton* stop = button(@"Megosztás vége", nil, self, @selector(askStop));
  stop.hasDestructiveAction = YES;
  NSStackView* buttons = hstack(@[ _pauseButton, stop ], 10);
  _deleteRoomButton = button(@"Állandó szoba törlése…", nil, self, @selector(deleteSharedRoom));
  _deleteRoomButton.controlSize = NSControlSizeSmall;
  _deleteRoomButton.toolTip = @"A kódja és a meghívói is megszűnnek, és a megosztás véget ér";
  _deleteRoomButton.hidden = YES;
  // the chat with the viewers
  NSStackView* chatHead = hstack(@[ label(@"Chat", 13, NSFontWeightSemibold, NSColor.labelColor), spacer() ], 8);
  chatHead.edgeInsets = NSEdgeInsetsMake(0, 4, 0, 4);
  _hostChat = [self chatViewWithEmpty:@"Itt beszélgethetsz a nézőkkel – ők is írhatnak."];
  [_hostChat.heightAnchor constraintEqualToConstant:290].active = YES;
  SSGroup* chatGroup = [SSGroup new];
  [chatGroup setRows:@[ _hostChat ]];
  _hostContent = vstack(@[ _livePill, caption, _roomCode, _link, linkButtons, status, chatHead, chatGroup, viewersHead, _viewersGroup, buttons, _deleteRoomButton ], 4);
  [_hostContent setCustomSpacing:12 afterView:buttons];
  [_hostContent setCustomSpacing:7 afterView:chatHead];
  [_hostContent setCustomSpacing:22 afterView:chatGroup];
  stretch(chatHead, _hostContent);
  stretch(chatGroup, _hostContent);
  [_hostContent setCustomSpacing:14 afterView:_livePill];
  [_hostContent setCustomSpacing:0 afterView:caption];
  [_hostContent setCustomSpacing:14 afterView:_link];
  [_hostContent setCustomSpacing:24 afterView:linkButtons];
  [_hostContent setCustomSpacing:22 afterView:status];
  [_hostContent setCustomSpacing:7 afterView:viewersHead];
  [_hostContent setCustomSpacing:22 afterView:_viewersGroup];
  stretch(status, _hostContent);
  stretch(viewersHead, _hostContent);
  stretch(_viewersGroup, _hostContent);
  _host = [self screenWith:_hostContent width:kHostWidth];
}

/* ---- watching */

- (void)makeViewer {
  __weak SSWin* weak = self;
  _viewer = [SSFlipped new];
  _viewer.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]; // over the picture: always dark
  _video = [[SSVideoView alloc] initWithFrame:NSZeroRect];
  _video.onDoubleClick = ^{ [weak pictureDoubleClicked]; };
  _video.onMouseMove = ^{ [weak pointerMoved]; };
  _video.onPointer = ^{ [weak refreshArrow]; };
  [_viewer addSubview:_video];
  _video.translatesAutoresizingMaskIntoConstraints = NO;
  // the chat panel at the right (pushed out of the window when closed); the picture beside it
  _viewChat = [self chatViewWithEmpty:@"Még senki nem írt. Köszönj a többieknek!"];
  NSView* panel = [NSView new];
  panel.translatesAutoresizingMaskIntoConstraints = NO;
  panel.wantsLayer = YES;
  panel.layer.backgroundColor = [NSColor colorWithWhite:0.115 alpha:1].CGColor;
  NSView* edge = [NSView new];
  edge.translatesAutoresizingMaskIntoConstraints = NO;
  edge.wantsLayer = YES;
  edge.layer.backgroundColor = [NSColor colorWithWhite:1 alpha:0.09].CGColor;
  NSButton* close = iconButton(@"xmark", self, @selector(closeChat));
  close.toolTip = @"Chat bezárása (C)";
  NSStackView* head = hstack(@[ label(@"Chat", 13, NSFontWeightSemibold, NSColor.labelColor), spacer(), close ], 8);
  head.edgeInsets = NSEdgeInsetsMake(0, 16, 0, 10);
  for (NSView* v in @[ edge, head, _viewChat ]) [panel addSubview:v];
  [_viewer addSubview:panel];
  _chatPanel = panel;
  _chatOpen = ![NSUserDefaults.standardUserDefaults objectForKey:@"chatOpen"] || [NSUserDefaults.standardUserDefaults boolForKey:@"chatOpen"];
  _chatShift = [panel.trailingAnchor constraintEqualToAnchor:_viewer.trailingAnchor constant:_chatOpen ? 0 : kChatWidth];
  panel.hidden = !_chatOpen;
  // the control panel at the left, the same way
  _panelView = [SSControlPanel new];
  _panelView.onAction = ^(NSString* what) { [weak panelAction:U(what)]; };
  _panelView.hidden = YES;
  [_viewer addSubview:_panelView];
  _panelShift = [_panelView.leadingAnchor constraintEqualToAnchor:_viewer.leadingAnchor constant:-kPanelWidth];
  [NSLayoutConstraint activateConstraints:@[
    [_panelView.topAnchor constraintEqualToAnchor:_viewer.topAnchor], [_panelView.bottomAnchor constraintEqualToAnchor:_viewer.bottomAnchor],
    [_panelView.widthAnchor constraintEqualToConstant:kPanelWidth], _panelShift,
    [_video.leadingAnchor constraintEqualToAnchor:_panelView.trailingAnchor], [_video.topAnchor constraintEqualToAnchor:_viewer.topAnchor],
    [_video.bottomAnchor constraintEqualToAnchor:_viewer.bottomAnchor], [_video.trailingAnchor constraintEqualToAnchor:panel.leadingAnchor],
    [panel.topAnchor constraintEqualToAnchor:_viewer.topAnchor], [panel.bottomAnchor constraintEqualToAnchor:_viewer.bottomAnchor],
    [panel.widthAnchor constraintEqualToConstant:kChatWidth], _chatShift,
    [edge.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor], [edge.topAnchor constraintEqualToAnchor:panel.topAnchor],
    [edge.bottomAnchor constraintEqualToAnchor:panel.bottomAnchor], [edge.widthAnchor constraintEqualToConstant:1],
    [head.topAnchor constraintEqualToAnchor:panel.topAnchor constant:30], [head.heightAnchor constraintEqualToConstant:34],
    [head.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor], [head.trailingAnchor constraintEqualToAnchor:panel.trailingAnchor],
    [_viewChat.topAnchor constraintEqualToAnchor:head.bottomAnchor constant:4], [_viewChat.bottomAnchor constraintEqualToAnchor:panel.bottomAnchor],
    [_viewChat.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor], [_viewChat.trailingAnchor constraintEqualToAnchor:panel.trailingAnchor]
  ]];
  // the other computer is driven: a frame around its picture
  _frame = [SSPassThrough new];
  _frame.wantsLayer = YES;
  _frame.layer.borderWidth = 3;
  _frame.layer.borderColor = NSColor.systemOrangeColor.CGColor;
  _frame.hidden = YES;
  [_viewer addSubview:_frame];
  pin(_frame, _video);
  // while there is no picture: a spinner and what is happening
  _overlaySpinner = [NSProgressIndicator new];
  _overlaySpinner.style = NSProgressIndicatorStyleSpinning;
  _overlaySpinner.displayedWhenStopped = NO;
  sizeTo(_overlaySpinner, 32, 32);
  _overlayText = label(@"", 14, NSFontWeightMedium, [NSColor colorWithWhite:1 alpha:0.85], 480);
  _overlayText.alignment = NSTextAlignmentCenter;
  NSStackView* status = vstack(@[ _overlaySpinner, _overlayText ], 14);
  _overlay = [SSPassThrough new]; // (it stays there, faded out, while the picture plays)
  _overlay.translatesAutoresizingMaskIntoConstraints = NO;
  [_overlay addSubview:status];
  pin(status, _overlay);
  [_viewer addSubview:_overlay];
  [NSLayoutConstraint activateConstraints:@[
    [_overlay.centerXAnchor constraintEqualToAnchor:_video.centerXAnchor], [_overlay.centerYAnchor constraintEqualToAnchor:_viewer.centerYAnchor]
  ]];
  // the controls: a floating glass capsule at the bottom, it fades away while the mouse rests
  _viewDot = makeDot(NSColor.systemOrangeColor);
  _viewTitle = label(@"", 13, NSFontWeightSemibold, NSColor.labelColor);
  _viewInfo = label(@"", 12, NSFontWeightRegular, NSColor.secondaryLabelColor);
  _viewInfo.font = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightRegular];
  [_viewInfo setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  _muteButton = iconButton(@"speaker.wave.2.fill", self, @selector(toggleMute));
  _volume = [NSSlider sliderWithValue:100 minValue:0 maxValue:100 target:self action:@selector(volumeChanged)];
  _volume.controlSize = NSControlSizeSmall;
  _volume.translatesAutoresizingMaskIntoConstraints = NO;
  NSLayoutConstraint* usual = [_volume.widthAnchor constraintEqualToConstant:96];
  usual.priority = 480; // (shorter before anything steps aside: the row's own is 490)
  [NSLayoutConstraint activateConstraints:@[ usual, [_volume.widthAnchor constraintGreaterThanOrEqualToConstant:56] ]];
  NSButton* full = _fullButton = iconButton(@"arrow.up.left.and.arrow.down.right", self, @selector(fullScreen));
  _fullWords = [NSButton buttonWithTitle:@"" target:self action:@selector(fullScreen)]; // (the same button in words, where there is room)
  _fullWords.bordered = NO;
  _fullWords.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
  _fullWords.translatesAutoresizingMaskIntoConstraints = NO;
  [_fullWords setAccessibilityElement:NO];
  [self nameFullButton:false];
  _muteButton.toolTip = @"Némítás (M)";
  _spatial = [NSUserDefaults.standardUserDefaults boolForKey:@"spatial"];
  _spatialButton = iconButton(@"headphones", self, @selector(toggleSpatial));
  [_spatialButton setButtonType:NSButtonTypeToggle];
  [_spatialButton setAccessibilityLabel:@"Térhang fejhallgatóhoz"];
  NSButton* more = iconButton(@"plus.rectangle.on.rectangle", self, @selector(newWindow));
  more.toolTip = @"Új ablak – még egy szoba nézése (⌘N)";
  NSButton* leave = button(@"Kapcsolat bontása", nil, self, @selector(leavePressed));
  leave.hasDestructiveAction = YES;
  leave.toolTip = @"Csak a te nézésed ér véget: a megosztás és a többi néző marad";
  _filesButton = iconButton(@"folder", self, @selector(showFiles:));
  _filesButton.hidden = YES;
  _panelButton = iconButton(@"switch.2", self, @selector(togglePanel:));
  _panelButton.toolTip = @"Kezelőpult: melyik gépet irányítod, mi van bekapcsolva (K)";
  [_panelButton setAccessibilityLabel:@"Kezelőpult"];
  // the chat's button, with the count of what came while the panel was closed
  NSButton* chat = iconButton(@"bubble.left.and.bubble.right", self, @selector(toggleChat));
  chat.toolTip = @"Chat (C)";
  NSView* chatBox = [NSView new];
  chatBox.translatesAutoresizingMaskIntoConstraints = NO;
  [chatBox addSubview:chat];
  pin(chat, chatBox);
  _chatBadgeText = label(@"", 10, NSFontWeightBold, NSColor.whiteColor);
  _chatBadgeText.alignment = NSTextAlignmentCenter;
  _chatBadge = [NSView new];
  _chatBadge.translatesAutoresizingMaskIntoConstraints = NO;
  _chatBadge.wantsLayer = YES;
  _chatBadge.layer.backgroundColor = chatAccent().CGColor;
  _chatBadge.layer.cornerRadius = 8;
  _chatBadge.hidden = YES;
  [_chatBadge addSubview:_chatBadgeText];
  [chatBox addSubview:_chatBadge];
  [NSLayoutConstraint activateConstraints:@[
    [_chatBadge.heightAnchor constraintEqualToConstant:16], [_chatBadge.widthAnchor constraintGreaterThanOrEqualToConstant:16],
    [_chatBadge.widthAnchor constraintGreaterThanOrEqualToAnchor:_chatBadgeText.widthAnchor constant:8],
    [_chatBadge.centerXAnchor constraintEqualToAnchor:chat.trailingAnchor constant:-2], [_chatBadge.centerYAnchor constraintEqualToAnchor:chat.topAnchor constant:3],
    [_chatBadgeText.centerXAnchor constraintEqualToAnchor:_chatBadge.centerXAnchor], [_chatBadgeText.centerYAnchor constraintEqualToAnchor:_chatBadge.centerYAnchor]
  ]];
  _controlButton = button(@"Irányítás", nil, self, @selector(controlPressed));
  _controlButton.hidden = YES;
  _mouseButton = button(@"Egér", nil, self, @selector(mouseMenu:));
  _mouseButton.hidden = YES;
  [_mouseButton setAccessibilityLabel:@"Egér kiválasztása ezen a Macen"];
  _screenButton = button(@"1/2", @"display", self, @selector(nextScreen));
  _screenButton.hidden = YES;
  [_screenButton setAccessibilityLabel:@"A gép másik képernyője"];
  NSStackView* row = hstack(@[ _viewDot, _viewTitle, _viewInfo, _controlButton, _screenButton, _mouseButton, _filesButton, _panelButton, chatBox, more, _spatialButton, _muteButton, _volume, _fullWords, full, leave ], 10);
  // a narrow picture (a panel beside it): the less needed ones step aside first. What can be done there – driving on, the
  // whole screen, leaving – stays by name as long as anything else can go: on a small screen (1024) with the panel open, too.
  [row setVisibilityPriority:600 forView:_viewInfo];
  [row setVisibilityPriority:620 forView:more];           // (in the menu too, ⌘N)
  [row setVisibilityPriority:640 forView:_spatialButton]; // (H)
  [row setVisibilityPriority:650 forView:_viewTitle];     // (the window's name says it as well)
  [row setVisibilityPriority:700 forView:_volume];
  [row setVisibilityPriority:750 forView:_fullWords];
  // At minimum width with a panel open, keep the mouse and leave buttons reachable (the control panel has the control one).
  [row setVisibilityPriority:905 forView:_filesButton]; // (in the control panel and in the menu, too)
  [row setVisibilityPriority:910 forView:_viewDot];
  [row setVisibilityPriority:920 forView:full];
  [row setVisibilityPriority:930 forView:_muteButton];
  [row setVisibilityPriority:940 forView:chatBox];
  [row setVisibilityPriority:950 forView:_panelButton];
  [row setVisibilityPriority:960 forView:_controlButton];
  [row setVisibilityPriority:955 forView:_screenButton];
  // (below the window's own size, 500: without it none steps aside, the window grows instead)
  [row setClippingResistancePriority:490 forOrientation:NSLayoutConstraintOrientationHorizontal];
  [row setCustomSpacing:14 afterView:_viewInfo];
  [row setCustomSpacing:4 afterView:_muteButton];
  [row setCustomSpacing:0 afterView:_fullWords];
  [row setCustomSpacing:14 afterView:full];
  row.edgeInsets = NSEdgeInsetsMake(0, 20, 0, 9);
  _barRow = row;
  _bar = glassCapsule(row, 25);
  [self applySpatial];
  [_viewer addSubview:_bar];
  [NSLayoutConstraint activateConstraints:@[
    [_bar.heightAnchor constraintEqualToConstant:50], [_bar.centerXAnchor constraintEqualToAnchor:_video.centerXAnchor],
    [_bar.bottomAnchor constraintEqualToAnchor:_viewer.bottomAnchor constant:-22],
    [_bar.widthAnchor constraintLessThanOrEqualToAnchor:_video.widthAnchor constant:-40]
  ]];
  // with the panel closed, the newest message over the picture for a few seconds (a click opens the chat)
  _popText = label(@"", 13, NSFontWeightRegular, NSColor.labelColor, 400);
  // (a wrapping label gives way by default – nothing else here gives this one its width)
  [_popText setContentCompressionResistancePriority:NSLayoutPriorityDefaultHigh forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSStackView* popRow = hstack(@[ _popText ], 0);
  setMargins(popRow, NSEdgeInsetsMake(9, 14, 9, 14));
  NSView* pop = glassCapsule(popRow, 14);
  _pop = [NSView new]; // (around the glass: hidden, nothing of it is drawn)
  _pop.translatesAutoresizingMaskIntoConstraints = NO;
  [_pop addSubview:pop];
  pin(pop, _pop);
  _pop.alphaValue = 0;
  _pop.hidden = YES;
  [_pop addGestureRecognizer:[[NSClickGestureRecognizer alloc] initWithTarget:self action:@selector(openChat)]];
  [_viewer addSubview:_pop];
  [NSLayoutConstraint activateConstraints:@[
    [_pop.leadingAnchor constraintEqualToAnchor:_video.leadingAnchor constant:22], [_pop.bottomAnchor constraintEqualToAnchor:_bar.topAnchor constant:-12],
    [_pop.widthAnchor constraintLessThanOrEqualToConstant:440], [_pop.heightAnchor constraintEqualToAnchor:_popText.heightAnchor constant:18]
  ]];
  // after a switch, at the top of the picture for a few seconds: which computer is driven now, and why
  _noteIcon = [NSImageView new];
  sizeTo(_noteIcon, 26, 24);
  _noteTitle = label(@"", 14, NSFontWeightBold, NSColor.labelColor);
  _noteSub = label(@"", 12, NSFontWeightRegular, NSColor.secondaryLabelColor, 440);
  for (NSTextField* l in @[ _noteTitle, _noteSub ]) // (a narrow picture: the words wrap, the window does not grow)
    [l setContentCompressionResistancePriority:400 forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSStackView* noteText = vstack(@[ _noteTitle, _noteSub ], 2);
  noteText.alignment = NSLayoutAttributeLeading;
  _noteButton = button(@"", nil, self, @selector(notePressed));
  _noteButton.hidden = YES;
  NSStackView* noteRow = hstack(@[ _noteIcon, noteText, _noteButton ], 12);
  noteRow.detachesHiddenViews = YES;
  noteRow.edgeInsets = NSEdgeInsetsMake(0, 16, 0, 20);
  [noteRow.heightAnchor constraintEqualToAnchor:noteText.heightAnchor constant:20].active = YES;
  NSView* note = glassCapsule(noteRow, 18);
  SSPassThrough* read = [SSPassThrough new]; // (to read only: the clicks are the picture's – but for its button)
  read.pressed = _noteButton;
  _note = read;
  _note.translatesAutoresizingMaskIntoConstraints = NO;
  [_note addSubview:note];
  pin(note, _note);
  _note.alphaValue = 0;
  _note.hidden = YES;
  [_viewer addSubview:_note];
  [NSLayoutConstraint activateConstraints:@[
    [_note.centerXAnchor constraintEqualToAnchor:_video.centerXAnchor], [_note.topAnchor constraintEqualToAnchor:_viewer.topAnchor constant:44],
    [_note.widthAnchor constraintLessThanOrEqualToAnchor:_video.widthAnchor constant:-24]
  ]];
}

/* ---- the control panel (Kezelőpult): its words are common/control_panel.h's */

/** What the account's list knows of the other computer: its "name", its "os" (empty: nothing). */
- (std::string)remoteKnown:(const char*)what {
  const Json* c = home::computerWatched(gAccount, codeOnly(_watchRoom), _filesHost);
  return c ? (*c)[what].str("") : "";
}

- (panel::Input)panelInput {
  const bool gaming = _viewKind == "gaming";
  panel::Input in;
  in.kind = _inRoom ? _viewKind : "";
  in.keys = "bal Control + bal Option";
  in.remote = [self remoteKnown:"name"];
  in.picture = _picture;
  in.pictureText = _picture ? _pictureText : U(_overlayText.stringValue);
  in.delayMs = _pictureDelay;
  in.wayMs = _pictureWay;
  in.window = !_screen.on();
  sound::Here heard;
  heard.since = _soundSince;
  heard.muted = in.muted = _muted || _volume.doubleValue <= 0;
  heard.source = _soundFrom;
  if (_audioOut) {
    heard.flow = _audioOut->flow();
    heard.output = _audioOut->output();
  }
  in.sound = sound::tell(heard, sound::nowMs());
  in.unpaired = _unpaired;
  in.known = !_filesHost.empty();
  in.waiting = _unpaired && home::waitsForYes(gAccount, codeOnly(_watchRoom));
  in.control = _viewControl;
  in.note = U(_controlNote);
  in.capturing = _capturing;
  in.mouseText = !gaming                  ? "A mutató helye a képen"
                 : !_rawMouse             ? "A macOS gyorsításával, mert a nyers egér nem olvasható"
                 : _mouseToken            ? "Nyers jel: " + U(_mouseName)
                                          : "Nyers jel, gyorsítás nélkül";
  in.keyboardText = _rawKeys ? "Nyers jel" : "Az ablakon át (nyers jelhez: Bemenetfigyelés engedély)";
  in.mouseMissing = gaming && _mouseUnavailable;
  in.pad = _pads ? _pads->connected() > 0 : MacPadReader::any();
  in.remotePads = _viewPads;
  in.start = !_filesHost.empty() && [self otherOs] == "windows";
  if (!_filesHost.empty()) {
    const bool on = _filesThere["files"].b(false);
    in.files = !_filesThere.isObject() ? "offline" : on && !_filesThere["places"].size() ? "none" : on ? "on" : _filesThere["why"].str("offline");
    in.filesText = in.files == "on" ? _filesNow : filewords::noFiles(in.files);
  }
  in.os = "mac";
  in.remoteOs = _viewOs;
  in.shortcuts = settingOn(kShortcuts, true);
  if (!_filesHost.empty() && _viewKind == "remote") {
    in.clip = _clip.state();
    in.clipText = _clip.text();
    in.clipTake = _clip.takeText();
    in.clipUse = settingOn(kClipUse, true);
  }
  in.guest = _guest;
  in.guestUntil = _guestUntil;
  in.user = gAccount.isObject() ? gAccount["user"].str("") : "";
  return in;
}

/** What changed goes into the panel (and its log), the bar's button, the frame, the note over the picture. */
- (void)updatePanel {
  if (_current != _viewer) return;
  const int64_t now = int64_t(NSDate.date.timeIntervalSince1970 * 1000);
  const panel::Input in = [self panelInput];
  if (_inRoom) _panel.update(in, now);
  const panel::View v = _inRoom ? _panel.view() : _panel.describe(in, now);
  if (_panelOpen) [_panelView show:v log:_panel];
  // the bar's button does what the panel's first one does
  const panel::Action& a = v.main.id.empty() ? v.second : v.main;
  _controlButton.hidden = !_inRoom || a.id.empty();
  _controlButton.title = S(a.label);
  _controlButton.bezelColor = a.id == "back" ? NSColor.systemOrangeColor : a.id == "start" || a.id == "ask" ? NSColor.controlAccentColor : nil;
  _controlButton.toolTip = a.id == "pair" ? @"Ezt a Macet párosítja a géppel (a gép tulajdonosa engedélyezi; a szoba linkjével)"
                                          : @"Vissza a saját gépedre bármikor: bal Control + bal Option";
  _screenButton.hidden = !_inRoom || _viewControl != "granted" || _viewScreens < 2;
  _screenButton.title = [NSString stringWithFormat:@"%d/%d", _viewScreen + 1, _viewScreens];
  _screenButton.toolTip = [NSString stringWithFormat:@"A gép %d. képernyőjét látod. Kattints a következőhöz.", _viewScreen + 1];
  _filesButton.hidden = v.files.id.empty();
  _filesButton.contentTintColor = in.files == "on" && _filesRunning ? NSColor.controlAccentColor : nil;
  _filesButton.toolTip = S("Fájlok a két gép között" + (in.filesText.empty() ? "" : ": " + in.filesText) + " (⌘J)");
  _filesButton.accessibilityLabel = _filesButton.toolTip;
  // (in full screen a game's picture may go straight to the display: nothing is laid over it there)
  _frame.hidden = !_capturing || (_viewKind == "gaming" && _screen.on());
  if (_panel.switches() != _noteAt) {
    _noteAt = _panel.switches();
    if (_noteAt) [self showNote:v];
  }
}

/** The computer watched has more screens: the next one. */
- (void)nextScreen {
  if (_engine && _viewScreens > 1) _engine->chooseScreen((_viewScreen + 1) % _viewScreens);
}

- (void)showNote:(const panel::View&)v {
  const bool remote = v.tone == panel::Tone::Remote;
  [self note:S(v.title) sub:S(_panel.switchText()) icon:remote ? @"desktopcomputer" : @"laptopcomputer" color:toneColor(v.tone)];
}

- (void)note:(NSString*)title sub:(NSString*)sub icon:(NSString*)icon color:(NSColor*)color {
  [self note:title sub:sub icon:icon color:color seconds:6 does:"" label:@""];
}

/** does: what its button is for (panelAction; "": it has none). */
- (void)note:(NSString*)title sub:(NSString*)sub icon:(NSString*)icon color:(NSColor*)color seconds:(double)seconds does:(const std::string&)does label:(NSString*)words {
  _noteDoes = does;
  _noteButton.title = words;
  _noteButton.hidden = does.empty();
  _noteIcon.image = symbol(icon, 19, NSFontWeightSemibold);
  _noteIcon.contentTintColor = color;
  _noteTitle.stringValue = title;
  _noteTitle.textColor = color;
  _noteSub.stringValue = sub;
  _noteSub.preferredMaxLayoutWidth = std::clamp<CGFloat>(_video.bounds.size.width - 110 - (does.empty() ? 0 : 130), 120, 440);
  _note.hidden = NO;
  animateAlpha(_note, 1, 0.15);
  [_noteTimer invalidate];
  __weak SSWin* weak = self;
  _noteTimer = [NSTimer scheduledTimerWithTimeInterval:seconds repeats:NO block:^(NSTimer*) { [weak hideNote]; }];
  NSAccessibilityPostNotificationWithUserInfo(_window, NSAccessibilityAnnouncementRequestedNotification,
                                              @{NSAccessibilityAnnouncementKey : [NSString stringWithFormat:@"%@. %@", _noteTitle.stringValue, _noteSub.stringValue],
                                                NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)});
}

- (void)notePressed {
  const std::string what = _noteDoes;
  [self hideNote];
  if (!what.empty()) [self panelAction:what];
}

- (void)hideNote {
  [_noteTimer invalidate];
  _noteTimer = nil;
  if (_note.hidden) return;
  __weak SSWin* weak = self;
  animateAlpha(_note, 0, 0.4, ^{
    SSWin* win = weak;
    if (win && !win->_noteTimer) win->_note.hidden = YES;
  });
}

/** The panel's buttons – and the bar's. */
- (void)panelAction:(const std::string&)what {
  if (what == "close") return [self setPanelOpen:false];
  if (what == "leave") return [self leavePressed];
  if (what == "quit") return [NSApp terminate:nil];
  if (what == "files") return [self showFiles:nil];
  if (what == "power") return _filesHost.empty() ? void() : [starts() open:_filesHost];
  if (what == "take") return [self takeCopied];
  if (what == "access") return openPrivacyPane(@"Pasteboard");
  if (what == "clip" || what == "shortcuts") {
    NSString* key = what == "clip" ? kClipUse : kShortcuts;
    [NSUserDefaults.standardUserDefaults setBool:!settingOn(key, true) forKey:key];
    if (gExchange) gExchange->ask(Json::object().set("do", "clip").set("use", settingOn(kClipUse, true)));
    return [NSNotificationCenter.defaultCenter postNotificationName:kClipSet object:nil];
  }
  if (what == "back") return [self stopCapture:panel::Stop::Button];
  if (!_engine) return;
  if (what == "start") {
    [self startCapture];
  } else if (what == "ask") {
    _engine->requestControl(true);
  } else if (what == "cancel" || what == "give-up") {
    [self stopCapture:panel::Stop::Button];
    _panel.givingUp();
    _engine->requestControl(false);
  } else if (what == "pair") {
    [self pair];
  } else if (what == "paste-plain") {
    _engine->paste(true);
  }
}

/** Pairing proves both sides with the room's link: come in with the code alone (from Gépek), it is asked for. */
- (void)pair {
  if (_watchRoom.find('.') != std::string::npos) {
    _engine->requestPairing();
    return;
  }
  __weak SSWin* weak = self;
  [self askFor:@"Párosítás a másik géppel"
              text:S(panel::pairingHelp([self remoteKnown:"os"]))
       placeholder:@"a szoba teljes linkje"
            secret:NO
                ok:@"Párosítás"
            action:^(NSString* typed) {
              SSWin* win = weak;
              if (!win) return;
              const std::string room = parseCode(typed);
              if (room.find('.') == std::string::npos) {
                [win ask:@"Ehhez a teljes link kell" text:@"A szobakód önmagában nem elég. Másold ki a másik gépen a teljes linket, és azt illeszd be." ok:@"Rendben" cancel:nil danger:NO action:nil];
                return;
              }
              [win watch:room];
              win->_pairWhenIn = true;
            }
         otherwise:nil];
}

- (void)setPanelOpen:(bool)open {
  [NSUserDefaults.standardUserDefaults setBool:open forKey:panel::controlKind(_viewKind) ? @"panelOpenControl" : @"panelOpenWatch"];
  [self slidePanel:open];
  if (open) [self keepPictureWide:true];
}

- (void)slidePanel:(bool)open {
  if (_panelOpen == open) return;
  _panelOpen = open;
  if (open) {
    [self updatePanel];
    _panelView.hidden = NO;
  }
  SSControlPanel* panel = _panelView;
  [NSAnimationContext
      runAnimationGroup:^(NSAnimationContext* ctx) {
        ctx.duration = 0.22;
        ctx.allowsImplicitAnimation = YES;
        self->_panelShift.animator.constant = open ? 0 : -kPanelWidth;
        [self->_viewer layoutSubtreeIfNeeded];
      }
      completionHandler:^{
        if (!self->_panelOpen) panel.hidden = YES;
      }];
}

/** Both side panels only where the picture keeps a usable width: the one just opened stays. */
- (void)keepPictureWide:(bool)panelStays {
  if (!_panelOpen || !_chatOpen || _viewer.bounds.size.width - kPanelWidth - kChatWidth >= 420) return;
  if (panelStays) [self slideChat:false];
  else [self slidePanel:false];
}

- (void)togglePanel:(id)sender {
  if (_current == _viewer) [self setPanelOpen:!_panelOpen];
}

/* ---- files between this Mac and the computer that is watched */

/** The „Fájlok” window of this connection: one, wherever it is opened from. */
- (void)showFiles:(id)sender {
  if (_filesHost.empty() || !gExchange) return;
  if (!_files) {
    NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
    NSString* here = [ud stringForKey:kFilesHere];
    BOOL folder = NO;
    if (!here.length || ![NSFileManager.defaultManager fileExistsAtPath:here isDirectory:&folder] || !folder)
      here = S(macUsualFolders().front().path);
    const std::string name = _filesThere["name"].str("");
    _files = [[SSFilesWindow alloc] initWithHost:_filesHost name:name.empty() ? [self remoteKnown:"name"] : name own:macComputerName() home:here ask:[](const Json& r) { if (gExchange) gExchange->ask(r); }];
    _files.pasteboard = NSPasteboard.generalPasteboard;
    _files.onFolder = ^(NSString* path) { [ud setObject:path forKey:kFilesHere]; };
    __weak SSWin* weak = self;
    _files.onClosed = ^{
      if (SSWin* win = weak) win->_files = nil;
    };
  }
  [_files show];
}

/** What the app's exchange tells: every window hears it, and takes what is about its own connection. */
- (void)filesTold {
  const Json e = gFilesTold;
  [self filesEvent:e];
}

/** What the computer on the other side is called ("": not known). */
- (std::string)otherName {
  const std::string name = _filesThere["name"].str("");
  return name.empty() ? [self remoteKnown:"name"] : name;
}

/** … and what it runs. */
- (std::string)otherOs {
  const std::string os = _filesThere["os"].str("");
  return !os.empty() ? os : !_viewOs.empty() ? _viewOs : [self remoteKnown:"os"];
}

- (const std::string&)computer {
  return _filesHost;
}

- (void)filesEvent:(const Json&)e {
  if (_filesHost.empty()) return;
  const std::string& what = e["what"].str();
  const bool ours = e["host"].str("") == _filesHost;
  if (e["type"].str("") == "power") {
    if (ours && what == "of") [self startTold:e];
    return;
  }
  if (e["type"].str("") == "clip") {
    if (ours) [self clipTold:e];
    return;
  }
  if (what == "there" && ours) {
    _filesThere = e;
    _clip.name([self otherName]);
    [self updatePanel];
  } else if (what == "refused" && (e["ask"].str("") == "clip" || e["ask"].str("") == "take") && !_files) {
    if (_current == _viewer) [self clipNote:_clip.refused(e["no"].str(""), e["ask"].str("") == "clip")];
    [self updatePanel];
  } else if (what == "transfers") {
    int running = 0;
    const std::string now = filepanel::Panel::summaryOf(e, _filesHost, &running);
    if (running != _filesRunning || now != _filesNow) {
      _filesRunning = running;
      _filesNow = now;
      [self updatePanel];
    }
  } else if (what == "ask" && ours && _filesAsked.insert(e["id"].str("")).second && !_files) {
    // its window was closed meanwhile: the question comes up in it – but not while this Mac's mouse and keyboard are there
    if (_capturing) [self note:@"Egy fájlátvitel a válaszodra vár" sub:@"A Fájlok ablakban válaszolhatsz: ⌘J." icon:@"folder.badge.questionmark" color:NSColor.systemOrangeColor];
    else return [self showFiles:nil]; // (it asks for everything that was told by itself)
  }
  [_files event:e];
}

- (int)filesRunning {
  return _filesRunning;
}

/* ---- the computer is started again from here: this window stays, and is where its desktop comes back */

- (void)startTold:(const Json&)e {
  const std::string was = _way["state"].str("");
  _way = e["way"];
  if (was == _way["state"].str("")) return;
  [self showWaiting];
  [self updatePanel];
  const powerwords::Note n = powerwords::noteOf(was, _way);
  if (_current != _viewer || n.title.empty()) return;
  const bool good = n.tone == "good", bad = n.tone == "bad";
  [self note:S(n.title) sub:S(n.text) icon:good ? @"checkmark.circle.fill" : bad ? @"exclamationmark.triangle.fill" : @"arrow.clockwise"
       color:good ? NSColor.systemGreenColor : bad ? NSColor.systemYellowColor : NSColor.systemOrangeColor seconds:n.seconds does:n.steps ? "power" : "" label:n.steps ? @"Lépések" : @""];
}

/** What the picture's place says while there is none: how far the restart is, else the engine's words. */
- (void)showWaiting {
  if (_picture) return;
  const std::string way = _refused ? "" : powerwords::overPicture(_way);
  if (!way.empty() && _noteDoes == "power") [self hideNote]; // (the same is said below it now)
  if (!way.empty() || !_viewText.empty()) _overlayText.stringValue = S(way.empty() ? _viewText : way);
}

/* ---- one clipboard for the two: its words are common/clip_words.h's */

/** What was copied or pasted, or why it was not: the panel keeps it, and it is said over the picture for a moment. */
- (void)clipTold:(const Json&)e {
  const std::string now = panel::clockText(int64_t(NSDate.date.timeIntervalSince1970 * 1000));
  [self clipNote:_clip.on(e, now.substr(0, 5))];
  [self updatePanel];
}

- (void)clipNote:(const clipwords::Note&)n {
  if (n.title.empty()) return;
  _panel.tell(n.title, n.sub, n.wrong ? panel::Tone::Warn : panel::Tone::Off, int64_t(NSDate.date.timeIntervalSince1970 * 1000));
  [self note:S(n.title) sub:S(n.sub) icon:n.wrong ? @"exclamationmark.triangle.fill" : @"doc.on.clipboard.fill" color:n.wrong ? NSColor.systemYellowColor : NSColor.labelColor
     seconds:n.wrong || !n.action.empty() ? 8 : 3 does:n.action label:S(clipwords::label(n.action))];
}

/** This Mac's own switches: in force at once, in every window. */
- (void)clipSet {
  _clip.use(settingOn(kClipUse, true));
  if (_engine && _current == _viewer) _engine->setOwnShortcuts(settingOn(kShortcuts, true));
  [self updatePanel];
}

/** The files that were copied on the other computer: into a folder that is chosen now. */
- (void)takeCopied {
  const Json files = _clip.take();
  if (!files.isObject() || !gExchange) return;
  NSOpenPanel* p = [NSOpenPanel openPanel];
  p.canChooseDirectories = YES;
  p.canChooseFiles = NO;
  p.canCreateDirectories = YES;
  p.prompt = @"Mentés ide";
  p.message = S(clipwords::what(files) + ". Melyik mappába mentsük?");
  NSString* here = [NSUserDefaults.standardUserDefaults stringForKey:kFilesHere];
  p.directoryURL = [NSURL fileURLWithPath:here.length ? here : S(macUsualFolders().front().path)];
  __weak SSWin* weak = self;
  const std::string host = _filesHost;
  [p beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              NSString* path = p.URL.path;
              if (r == NSModalResponseOK && path.length) dispatch_async(dispatch_get_main_queue(), ^{ [weak save:files from:host to:path]; }); // (once that sheet is gone)
            }];
}

- (void)save:(Json)files from:(std::string)host to:(NSString*)path {
  if (!gExchange || _filesHost != host) return;
  for (const Json& g : files["files"].items())
    if (g.size() == 3)
      gExchange->ask(Json::object().set("do", "get").set("ask", "take").set("host", host).set("place", g.items()[0]).set("way", g.items()[1]).set("names", g.items()[2]).set("to", U(path)));
  [self clipNote:_clip.saving(files, U([NSFileManager.defaultManager displayNameAtPath:path]))];
  [self updatePanel];
}

/** Files are still on their way: nothing is lost by leaving, but they stop. Asked first. */
- (void)leaving:(NSString*)title ok:(NSString*)ok action:(void (^)(void))action otherwise:(void (^)(void))otherwise {
  if (!_filesRunning) return action();
  [self ask:title text:S(filewords::leaving(_filesRunning)) ok:ok cancel:@"Mégse" danger:NO action:action otherwise:otherwise];
}

- (void)leavePressed {
  __weak SSWin* weak = self;
  const int session = _session;
  [self leaving:@"Bontod a kapcsolatot?" ok:@"Bontás" action:^{
    SSWin* win = weak;
    if (win && win->_session == session) [win stopToHome];
  } otherwise:nil];
}

- (BOOL)validateMenuItem:(NSMenuItem*)item {
  if (item.action == @selector(showFiles:)) return _current == _viewer && !_filesHost.empty();
  if (item.action != @selector(togglePanel:)) return YES;
  item.state = _panelOpen ? NSControlStateValueOn : NSControlStateValueOff;
  return _current == _viewer;
}

/* ---- the room's chat */

- (SSChatView*)chatViewWithEmpty:(NSString*)empty {
  SSChatView* chat = [[SSChatView alloc] initWithEmpty:empty];
  __weak SSWin* weak = self;
  chat.onSend = ^(NSString* text) { [weak sendChat:text]; };
  chat.onName = ^(NSString* name) { [weak nameChanged:name]; };
  chat.onFocus = ^{ [weak stopCapture:panel::Stop::Button]; };
  return chat;
}

/** The chat of what this window shows now. */
- (SSChatView*)chat {
  return _current == _viewer ? _viewChat : _hostChat;
}

- (void)sendChat:(NSString*)text {
  if (!_engine) {
    [[self chat] restore:text];
    [[self chat] note:@"Nem vagy szobában – az üzenet nem ment el." lasting:NO];
    return;
  }
  _chatPending = text; // (back in the box if it could not go)
  _engine->sendChat(U(text));
}

- (void)nameChanged:(NSString*)name {
  if (_engine && name.length) _engine->setName(U(name));
}

- (void)setChatOpen:(bool)open focus:(bool)focus {
  [NSUserDefaults.standardUserDefaults setBool:open forKey:@"chatOpen"];
  [self slideChat:open];
  if (open) [self keepPictureWide:false];
  if (open && focus) [_viewChat focusInput];
  else if (!open) [_window makeFirstResponder:_window.contentView];
}

- (void)slideChat:(bool)open {
  _chatOpen = open;
  if (open) {
    _unread = 0;
    [self updateUnread];
    [self hidePop];
    _chatPanel.hidden = NO;
  }
  NSView* panel = _chatPanel;
  [NSAnimationContext
      runAnimationGroup:^(NSAnimationContext* ctx) {
        ctx.duration = 0.22;
        ctx.allowsImplicitAnimation = YES;
        self->_chatShift.animator.constant = open ? 0 : kChatWidth;
        [self->_viewer layoutSubtreeIfNeeded];
      }
      completionHandler:^{
        if (!self->_chatOpen) panel.hidden = YES;
      }];
}

- (void)toggleChat {
  [self setChatOpen:!_chatOpen focus:YES];
}

- (void)openChat {
  [self setChatOpen:true focus:YES];
}

- (void)closeChat {
  [self setChatOpen:false focus:NO];
}

- (void)updateUnread {
  _chatBadge.hidden = _unread == 0 || _chatOpen;
  _chatBadgeText.stringValue = _unread > 99 ? @"99+" : [NSString stringWithFormat:@"%d", _unread];
}

- (void)pop:(const Json&)m {
  NSMutableAttributedString* s = [NSMutableAttributedString new];
  NSColor* color = m["host"].b(false) ? chatAccent() : nameColor(m["from"].str());
  [s appendAttributedString:[[NSAttributedString alloc] initWithString:[S(m["name"].str()) stringByAppendingString:@": "]
                                                            attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold], NSForegroundColorAttributeName : color}]];
  [s appendAttributedString:[[NSAttributedString alloc] initWithString:S(m["text"].str())
                                                            attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:13], NSForegroundColorAttributeName : NSColor.labelColor}]];
  _popText.attributedStringValue = s;
  _pop.hidden = NO;
  animateAlpha(_pop, 1, 0.15);
  [_popTimer invalidate];
  __weak SSWin* weak = self;
  _popTimer = [NSTimer scheduledTimerWithTimeInterval:6 repeats:NO block:^(NSTimer*) { [weak hidePop]; }];
}

- (void)hidePop {
  [_popTimer invalidate];
  _popTimer = nil;
  if (_pop.hidden) return;
  __weak SSWin* weak = self;
  animateAlpha(_pop, 0, 0.5, ^{
    SSWin* win = weak;
    if (win && !win->_popTimer) win->_pop.hidden = YES; // (a newer message may be showing by now)
  });
}

- (void)testWatch:(const std::string&)code server:(const std::string&)server {
  _server = server;
  [self watch:code];
}

- (void)testSay:(NSString*)text {
  [[self chat] typeAndSend:text];
}

- (NSString*)chatShown {
  return [[self chat] shown];
}

- (NSView*)chatPanel {
  return _chatPanel;
}

- (bool)chatReady {
  return _chatReady;
}

/** A new room: its chat starts empty (what was said there comes from the server); our name goes with it. */
- (void)startChat {
  [_hostChat clear];
  [_viewChat clear];
  _unread = 0;
  _chatPending = nil;
  _chatReady = false;
  [self updateUnread];
  [self hidePop];
  if (_engine) _engine->setName(U([NSUserDefaults.standardUserDefaults stringForKey:@"chatName"] ?: @""));
}

/** The controls show (again), for a while. */
- (void)moved {
  _lastMove = nowMs();
  if (_barHidden) {
    _barHidden = false;
    _bar.hidden = NO;
    animateAlpha(_bar, 1, 0.18);
    if (!_screen.on()) animateAlpha([self titlebar], 1, 0.18);
  }
}

/** The mouse moved over the picture. Over the whole screen that brings nothing of ours up, except at the bottom, where
 *  the controls are – and not even there while the other computer is driven: its taskbar is there. */
- (void)pointerMoved {
  if (_screen.on()) {
    if (_capturing) return;
    const NSPoint at = [_viewer convertPoint:_window.mouseLocationOutsideOfEventStream fromView:nil]; // (y down)
    const NSRect near = NSInsetRect(_bar.frame, -60, -24);
    if (at.y < NSMinY(near) || at.x < NSMinX(near) || at.x > NSMaxX(near)) return;
  }
  [self moved];
}

/** The controls out of the way at once. Hidden, not only faded: nothing of them takes a click or shows the arrow. */
- (void)tuckBar {
  _barHidden = true;
  _bar.alphaValue = 0;
  _bar.hidden = YES;
}

/** This Mac's own arrow: hidden over the other computer's picture, there everywhere else. This is the only place that
 *  hides it (view_mode.h says when), so each hiding is undone exactly once. */
- (void)refreshArrow {
  view::Pointer p;
  p.front = _current == _viewer && _window.isKeyWindow && !_window.attachedSheet;
  p.picture = _picture;
  p.driving = _capturing;
  p.held = _pointerHeld;
  p.full = _screen.on();
  p.cameBack = _cameBack;
  if (p.front && p.picture && !p.held) {
    const NSPoint at = _window.mouseLocationOutsideOfEventStream;
    const NSSize size = _window.frame.size;
    const double down = size.height - at.y; // (from the top edge)
    _atTop = p.full && at.x >= 0 && at.x < size.width && down >= -1 && (down < 1.5 || (_atTop && down < 64)); // (its menu, and our title under it)
    p.over = !_atTop && NSPointInRect(at, [_viewer convertRect:_viewer.bounds toView:nil]) &&
             [self onVideo:at];
    p.onPicture = p.over && NSPointInRect([_video convertPoint:at fromView:nil], [self pictureRect]);
  }
  bool hide = view::arrowHidden(p);
  if (hide && !p.held && (!_arrowHidden || nowMs() - _coverAt > 50)) { // (another app's window over ours: a notification, a call)
    _coverAt = nowMs();
    hide = [NSWindow windowNumberAtPoint:NSEvent.mouseLocation belowWindowWithWindowNumber:0] == _window.windowNumber;
  }
  [self hideArrow:hide];
}

- (void)hideArrow:(bool)hide {
  if (hide == _arrowHidden) return;
  _arrowHidden = hide;
  if (hide) [NSCursor hide];
  else [NSCursor unhide];
}

/** What stepped aside in a narrow window comes back when there is room for it again. The bar is only as wide as what is in it,
 *  and a stack view looks at its own width alone: by itself it would never take anything back. So all of it is put back after a
 *  change, and what still does not fit steps aside again before anything is drawn. */
- (void)refillBar {
  const CGFloat room = _video.bounds.size.width, wide = _bar.bounds.size.width;
  if (!_barRow.detachedViews.count || (room == _barRoom && wide == _barWas)) return;
  for (NSView* v in _barRow.detachedViews.copy) {
    const float needed = [_barRow visibilityPriorityForView:v];
    [_barRow setVisibilityPriority:NSStackViewVisibilityPriorityMustHold forView:v];
    [_barRow setVisibilityPriority:needed forView:v];
  }
  [_viewer layoutSubtreeIfNeeded];
  _barRoom = room;
  _barWas = _bar.bounds.size.width;
}

- (void)barTick {
  [self refreshArrow]; // (what changed without a word: a menu closed, a panel slid in)
  [self refillBar];
  // the bar (and the window's buttons) fade away while the picture plays and the mouse rests
  if (_current != _viewer || !_picture || _barHidden || _window.attachedSheet) return;
  NSPoint m = [_bar convertPoint:_window.mouseLocationOutsideOfEventStream fromView:nil];
  if (NSPointInRect(m, _bar.bounds) || nowMs() - _lastMove < 2600) return;
  _barHidden = true;
  __weak SSWin* weak = self;
  animateAlpha(_bar, 0, 0.5, ^{
    SSWin* win = weak;
    if (win && win->_barHidden && win->_screen.on()) win->_bar.hidden = YES;
  });
  if (!_screen.on()) animateAlpha([self titlebar], 0, 0.5);
}

/* ---- sessions */

- (EngineCallbacks)callbacks:(int)session {
  EngineCallbacks cb;
  __weak SSWin* weak = self;
  cb.event = [weak, session](const Json& e) {
    std::string text = e.dump();
    dispatch_async(dispatch_get_main_queue(), ^{
      [weak event:text session:session];
    });
  };
  return cb;
}

- (void)event:(const std::string&)text session:(int)session {
  if (session == _session) [self onEvent:Json::parse(text)];
}

- (void)endSession {
  _session++;
  [self stopCapture:panel::Stop::Left];
  _inRoom = _guest = _unpaired = _pairWhenIn = _accessAsked = false;
  _guestUntil = 0;
  _panel.clear();
  _pictureText.clear();
  _pictureDelay = -1;
  _soundSince = 0;
  _soundFrom = {};
  _noteAt = 0;
  [self hideNote];
  _viewKind = "screen";
  _viewControl = "off";
  _viewPads = _viewScreen = 0;
  _viewScreens = 1;
  _controlNote = nil;
  _mouseToken = 0;
  _mouseName = nil;
  _mouseUnavailable = false;
  [self updateControl];
  [self hidePop];
  if (_player) _player->detach(); // its decoder thread calls the engine no more
  if (_hostPipe) _hostPipe->stop();
  _engine.reset();
  _hostPipe.reset();
  _player.reset();
  _audioOut.reset();
  _picture = false;
  [_files close]; // (what is on its way waits for the next connection)
  _files = nil;
  _filesHost.clear();
  _filesThere = Json();
  _filesNow.clear();
  _filesRunning = 0;
  _filesAsked.clear();
  _clip = clipwords::State();
  _viewOs.clear();
  _way = Json();
  _viewText.clear();
  _refused = false;
  [gStarts settle];
  [self refreshArrow];
}

- (void)share {
  [self share:"" token:""];
}

/** Sharing, as the account that is signed in; `resumeCode` / `resumeToken`: going back into that room (kept by
 *  the server for its sharer: the same code and link). */
- (void)share:(std::string)resumeCode token:(std::string)resumeToken { // (copies, as in watch:)
  if (!_signedIn) return; // (the gate)
  bool resume = !resumeCode.empty();
  if (_displays.empty()) {
    if (resume) [self forgetSaved];
    [self setError:_shareError text:@"Nem találok képernyőt."];
    return;
  }
  NSInteger quality = std::max<NSInteger>(_qualityPopup.indexOfSelectedItem, 0);
  NSInteger monitor = std::max<NSInteger>(_displayPopup.indexOfSelectedItem, 0);
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  [ud setInteger:quality forKey:@"quality4"];
  [ud setBool:_lossless.state == NSControlStateValueOn forKey:@"lossless"];
  [ud setBool:_audio.state == NSControlStateValueOn forKey:@"audio"];
  bool permanent = _permanent.state == NSControlStateValueOn;
  [ud setBool:permanent forKey:@"permanentRoom"];
  // the permanent room this Mac made: taken back (unticked: once more, and it becomes a normal room)
  std::string resumeAt = resumeCode, resumeWith = resumeToken;
  NSDictionary* kept = [ud dictionaryForKey:@"permanentRoomCode"];
  if (resumeAt.empty() && [kept[@"code"] isKindOfClass:NSString.class] && [kept[@"token"] isKindOfClass:NSString.class]) {
    resumeAt = U(kept[@"code"]);
    resumeWith = U(kept[@"token"]);
  }
  if (!permanent) [ud removeObjectForKey:@"permanentRoomCode"];
  _shareError.hidden = YES;
  [self endSession];
  int session = ++_session;
  EngineConfig cfg;
  cfg.server = [self server];
  cfg.webSocket = openMacWebSocket;
  // a game played here, to be watched: the viewers are told so. (Its sound is FLAC, as in every sharing from a Mac.)
  if (!resume) [ud setBool:_share == Share::LocalGame forKey:@"localGame"];
  _localGame = [ud boolForKey:@"localGame"];
  if (_localGame) {
    cfg.sessionType = SessionType::LocalGaming;
    cfg.audioCodec = "flac";
  }
  // the room is the account's – this Mac's, listed under Szobák with it
  cfg.accountToken = U(loadPassword(@"account-token"));
  introduce(cfg, false);
  const Quality& q = *[self chosenQuality];
  cfg.hevcDecode = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC);
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  cfg.encoderName = q.lossless ? "SLP1 · BGRA8 sRGB SDR" : "VideoToolbox HEVC Main / NV12";
  cfg.hardware = false;
  cfg.losslessVideo = q.lossless;
  EngineCallbacks cb = [self callbacks:session];
  auto host = std::make_shared<MacHost*>(nullptr);
  cb.streaming = [host](bool on) { if (*host) (*host)->setStreaming(on); };
  cb.keyframe = [host] { if (*host) (*host)->keyframe(); };
  cb.bitrate = [host](double bps) { if (*host) (*host)->setBitrate(bps); };
  _engine.reset(new Engine(cfg, cb));
  _hostPipe.reset(new MacHost(*_engine));
  *host = _hostPipe.get();
  MacHost::Options o;
  _shared = _displays[std::min(size_t(monitor), _displays.size() - 1)];
  o.display = _shared.id;
  o.maxWidth = q.w;
  o.maxHeight = q.h;
  o.fps = q.fps;
  o.audio = _audio.state == NSControlStateValueOn;
  o.lossless = q.lossless;
  o.hdr = !q.lossless && [NSProcessInfo.processInfo.environment[@"SCREEEN_HDR_PQ"] isEqualToString:@"1"];
  _hostPipe->start(o);
  _live = true;
  _roomLink.clear();
  _statusKind.clear();
  _roomCode.stringValue = @"······";
  _link.stringValue = @"A link a kapcsolódás után jelenik meg…";
  _copyButton.enabled = NO;
  _inviteButton.enabled = NO;
  _invites = Json::array();
  _inviteOnly = false;
  _info.stringValue = @"A kép indul…";
  [self setStatus:@"Kapcsolódás a szerverhez…" kind:""];
  [self updateBadge];
  [self updateViewers:Json::array()];
  _pauseButton.enabled = YES;
  _pauseButton.title = @"Szünet";
  _pauseButton.image = symbol(@"pause.fill", 13);
  _window.title = @"Megosztás";
  [self show:_host];
  [self startChat];
  _engine->setRoomOptions(permanent, ""); // (no entry password – and the one from before goes: accounts and invitations now)
  _engine->host("", resumeAt, resumeWith);
}

- (void)join {
  [self watch:parseCode(_code.stringValue)];
}

- (void)watch:(std::string)code { // (a copy: ending the session before may change where it came from)
  if (code.size() < 4) {
    [self setError:_joinError text:code.empty() ? @"Írd be a szobakódot, vagy illeszd be a linket." : @"Ez a kód túl rövid. Másold be újra a teljes kódot vagy linket."];
    [_window makeFirstResponder:_code];
    shake(_roomsPane);
    return;
  }
  _joinError.hidden = YES;
  [self endSession];
  int session = ++_session;
  EngineConfig cfg = watching([self server]);
  _player.reset(new MacPlayer(_video.layer));
  _audioOut.reset(new MacAudioOut());
  _audioOut->setVolume(_muted ? 0.0f : float(_volume.doubleValue / 100));
  _audioOut->setSpatial(_spatial);
  EngineCallbacks cb = [self callbacks:session];
  MacPlayer* player = _player.get();
  MacAudioOut* audio = _audioOut.get();
  cb.media = [player, audio](const MediaMeta& m, const uint8_t* d, size_t n) {
    if (m.stream == 0) player->push(d, n, m.key, m.capture);
    else audio->push(m.sub, d, n, m.ts);
  };
  _engine.reset(new Engine(cfg, cb));
  Engine* engine = _engine.get();
  player->clockOffset = [engine] { return engine->clockOffset(); };
  player->needKeyframe = [engine] { engine->requestKeyframe(); };
  _picture = false;
  _fullAtPicture = false;
  _guest = asGuest(code);
  _overlayText.stringValue = @"Csatlakozás a szobához…";
  _overlay.alphaValue = 1;
  [_overlaySpinner startAnimation:nil];
  const bool typed = roomkey::invitePass(code); // (that code is the guest's own, not the room's: not shown about)
  _viewTitle.stringValue = typed ? @"Ideiglenes nézés" : S("Szoba: " + codeOnly(code));
  _window.title = typed ? @"Ideiglenes nézés" : S("Szoba " + codeOnly(code)); // (the Window menu, Mission Control: which room this window shows)
  _viewInfo.stringValue = @"";
  setDotColor(_viewDot, NSColor.systemOrangeColor);
  _watchRoom = code;
  [self show:_viewer];
  [self startChat];
  [self updatePanel];
  engine->join(code);
}

- (void)stopToHome {
  [self forgetSaved];
  [self endSession];
  _window.title = kAppName;
  [_overlaySpinner stopAnimation:nil];
  if (_screen.phase() != view::FullScreen::Phase::Window) {
    _homeAfterFullScreen = true; // the window first leaves full screen, then shrinks
    if (_screen.leave(nowMs())) [_window toggleFullScreen:nil];
    return;
  }
  [self show:_home];
}

/* ---- the room kept: the app goes back into it */

/** This window's room into the settings – and again now and then (how fresh it is says whether the
 *  server still keeps it). */
- (void)rememberRoom:(const std::string&)code host:(bool)host token:(const std::string&)token {
  if (!_savedCode.empty() && _savedCode != code) forgetRoom(_savedCode);
  _savedCode = code;
  _savedHost = host;
  _savedToken = token;
  _savedAt = nowMs();
  saveRoom(code, host, token);
}

/** Done with the room (ended, left): the app does not go back into it. */
- (void)forgetSaved {
  forgetRoom(_savedCode);
  _savedCode.clear();
  _savedToken.clear();
  _restoring = false;
}

/** Back into a kept room: sharing it again (with its token – the same code and link), or watching it. */
- (void)restore:(const SavedRoom&)r {
  _restoring = true;
  _savedCode = r.code; // (gone, it is forgotten)
  _savedHost = r.host;
  _savedToken = r.token;
  _savedAt = nowMs();
  saveRoom(r.code, r.host, r.token); // (this window has it now)
  if (r.host) [self share:r.code token:r.token];
  else [self watch:r.code];
}

- (bool)holds:(const std::string&)code {
  return _savedCode == code;
}

- (bool)sharing {
  return _current == _host && _engine;
}

/** The app quits: the sharing's room is kept (the server waits 10 minutes; the app goes back into it
 *  when it starts again), a watched one too when `all` (the Mac restarting, an update) – else it is left. */
- (void)goAway:(bool)all {
  if (_engine && !_savedCode.empty() && (all || _current == _host)) _engine->keepRoom();
  else [self forgetSaved];
  [self endSession];
}

/** (CI) Out of the room for good. */
- (void)leave {
  [self forgetSaved];
  [self endSession];
}

- (std::string)describe {
  NSTextField* note = !_signedIn ? (!_guestError.hidden ? _guestError : !_accError.hidden ? _accError : nil)
                      : !_joinError.hidden ? _joinError : !_shareError.hidden ? _shareError : nil;
  Json d = Json::object();
  d.set("screen", _current == _host ? "host" : _current == _viewer ? "viewer" : "home").set("room", _savedCode).set("link", _roomLink);
  d.set("picture", _picture).set("title", U(_window.title)).set("note", note ? U(note.stringValue) : "").set("tab", int(_pane)).set("gate", !_signedIn);
  return d.dump();
}

- (void)askStop {
  __weak SSWin* weak = self;
  NSString* text = _keptRoom ? @"Minden néző kilép, és a következő megosztásodat csak akkor látja, ha újra belép. Az állandó szoba kódja megmarad."
                             : @"Minden néző kilép, és a szoba bezárul.";
  [self ask:@"Befejezed a megosztást?" text:text ok:@"Befejezés" cancel:@"Mégse" danger:YES action:^{
    [weak stopToHome];
  }];
}

/** The permanent room itself is given up, and the sharing in it ends. (Megosztás vége leaves the room its code.) */
- (void)deleteSharedRoom {
  if (_keptRoom) [self askDeleteRoom:_hostedCode];
}

/** Everyone watching is sent out; the sharing goes on, in an empty room. (A pause leaves them in: they see it go on.) */
- (void)askDismiss {
  __weak SSWin* weak = self;
  [self ask:@"Kilépteted az összes nézőt?"
       text:@"Mindenki azonnal kilép, és a megosztásod folytatását sem látja magától: ahhoz újra be kell lépnie. (Szünetnél a nézők bent maradnak.)"
         ok:@"Mindenki kiléptetése" cancel:@"Mégse" danger:YES action:^{ [weak dismissEveryone]; }];
}

- (void)dismissEveryone {
  if (!_engine) return;
  _dismissButton.enabled = NO; // (until the server answered)
  _engine->dismissViewers();
}

- (void)togglePause {
  if (!_hostPipe || _hostPipe->info().ended) return;
  _live = !_live;
  if (_engine) _engine->setLive(_live);
  _pauseButton.title = _live ? @"Szünet" : @"Folytatás";
  _pauseButton.image = symbol(_live ? @"pause.fill" : @"play.fill", 13);
  [self updateBadge];
}

- (void)updateBadge {
  NSColor* c = _live ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
  _liveText.stringValue = [NSString stringWithFormat:@"%@ · %@", _live ? @"ÉLŐ" : @"SZÜNETEL", _localGame ? @"Helyi játék, csak nézés" : @"Képernyőmegosztás"];
  _liveText.textColor = c;
  setDotColor(_liveDot, c);
  _livePill.layer.backgroundColor = [c colorWithAlphaComponent:0.15].CGColor;
}

- (void)inviteMenu:(NSButton*)sender {
  [[self inviteChoices] popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, sender.bounds.size.height + 4) inView:sender];
}

- (NSMenu*)inviteChoices {
  NSMenu* menu = [NSMenu new];
  menu.autoenablesItems = NO;
  NSMenuItem* head = [menu addItemWithTitle:@"Csak nézésre: a vendég nem irányíthat, és bármikor visszavonhatod" action:nil keyEquivalent:@""];
  head.enabled = NO;
  for (size_t k = 0; k < std::size(kInviteKinds); k++) {
    NSMenuItem* kind = [menu addItemWithTitle:@(kInviteKinds[k].name) action:nil keyEquivalent:@""];
    NSMenu* sub = [NSMenu new];
    sub.autoenablesItems = NO;
    for (size_t i = 0; i < std::size(kInviteLifetimes); i++) {
      NSMenuItem* it = [sub addItemWithTitle:@(kInviteLifetimes[i].name) action:@selector(inviteChosen:) keyEquivalent:@""];
      it.target = self;
      it.tag = kInviteTag0 + NSInteger(k * 10 + i);
    }
    kind.submenu = sub;
  }
  NSMenuItem* typed = [menu addItemWithTitle:@"Beírható kóddal is (link nélkül, például telefonon bediktálva)" action:@selector(inviteChosen:) keyEquivalent:@""];
  typed.target = self;
  typed.tag = kInviteShortTag;
  typed.state = settingOn(kInviteShort, false) ? NSControlStateValueOn : NSControlStateValueOff;
  [menu addItem:NSMenuItem.separatorItem];
  NSMenuItem* only = [menu addItemWithTitle:@"Csak meghívóval lehet belépni" action:@selector(inviteChosen:) keyEquivalent:@""];
  only.target = self;
  only.tag = kInviteOnlyTag;
  only.state = _inviteOnly ? NSControlStateValueOn : NSControlStateValueOff;
  const std::vector<Json> list = _invites.items();
  if (!list.empty()) [menu addItem:NSMenuItem.separatorItem];
  NSDateFormatter* f = [NSDateFormatter new];
  f.dateFormat = @"MM.dd. HH:mm";
  for (size_t i = 0; i < list.size() && i < 20; i++) {
    const Json& inv = list[i];
    NSString* until = inv["session"].b(false) ? @"a megosztás végéig"
                                               : [NSString stringWithFormat:@"%@-ig", [f stringFromDate:[NSDate dateWithTimeIntervalSince1970:inv["expires"].num() / 1000]]];
    NSString* who = inv["label"].str("").empty() ? @"meghívó" : S(inv["label"].str(""));
    NSString* left = inv["uses"].isNumber() ? [NSString stringWithFormat:@"még %d belépés", int(inv["uses"].num())] : @"korlátlan";
    NSMenuItem* it = [menu addItemWithTitle:[NSString stringWithFormat:@"Visszavonás: %@ · %@ · %@ · %d néz%@%@", who, until, left, int(inv["watching"].num()),
                                                                     inv["short"].b(false) ? @" · beírható kóddal is" : @"", inv["numeric"].b(false) ? @" · számkóddal" : @""]
                                     action:@selector(inviteChosen:) keyEquivalent:@""];
    it.target = self;
    it.tag = kRevokeTag0 + NSInteger(i);
  }
  return menu;
}

/** A custom lifetime: the sharer types it, in minutes (5 … 7 days). */
- (void)askInviteMinutes:(int)uses viewers:(int)viewers numeric:(bool)numeric {
  NSAlert* a = [NSAlert new];
  a.messageText = @"Egyéni érvényesség";
  a.informativeText = @"Hány percig legyen érvényes a meghívó? 5 perctől 7 napig (10080 perc).";
  [a addButtonWithTitle:@"Meghívó készítése"];
  [a addButtonWithTitle:@"Mégse"].keyEquivalent = @"\033";
  NSTextField* field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 220, 24)];
  NSString* last = [NSUserDefaults.standardUserDefaults stringForKey:@"InviteMinutes"];
  field.stringValue = last.length ? last : @"120";
  a.accessoryView = field;
  a.window.initialFirstResponder = field;
  __weak SSWin* weakSelf = self;
  [a beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              SSWin* me = weakSelf;
              if (!me || r != NSAlertFirstButtonReturn) return;
              const NSInteger minutes = field.integerValue;
              if (minutes < 5 || minutes > 7 * 24 * 60) {
                [me ask:@"Nem készült meghívó" text:@"Az érvényesség 5 perc és 7 nap (10080 perc) között lehet." ok:@"Rendben" cancel:nil danger:NO action:nil];
                return;
              }
              [NSUserDefaults.standardUserDefaults setObject:[NSString stringWithFormat:@"%ld", long(minutes)] forKey:@"InviteMinutes"];
              if (me->_engine) me->_engine->createInvite(int(minutes) * 60, uses, viewers, "", "", numeric, settingOn(kInviteShort, false));
            }];
}

- (void)inviteChosen:(NSMenuItem*)item {
  if (!_engine) return;
  const NSInteger tag = item.tag;
  const std::vector<Json> list = _invites.items();
  if (tag >= kInviteTag0 && tag < kInviteTag0 + 10 * NSInteger(std::size(kInviteKinds)) &&
      size_t((tag - kInviteTag0) % 10) < std::size(kInviteLifetimes)) {
    const InviteKind k = kInviteKinds[(tag - kInviteTag0) / 10];
    const int ttl = kInviteLifetimes[(tag - kInviteTag0) % 10].ttl;
    if (ttl >= 0) _engine->createInvite(ttl, k.uses, k.viewers, "", "", k.numeric, settingOn(kInviteShort, false));
    else [self askInviteMinutes:k.uses viewers:k.viewers numeric:k.numeric];
  } else if (tag == kInviteShortTag) {
    [NSUserDefaults.standardUserDefaults setBool:!settingOn(kInviteShort, false) forKey:kInviteShort];
  } else if (tag == kInviteOnlyTag) {
    _engine->setInviteOnly(!_inviteOnly);
  } else if (tag >= kRevokeTag0 && size_t(tag - kRevokeTag0) < list.size()) {
    _engine->revokeInvite(list[size_t(tag - kRevokeTag0)]["id"].str());
  }
}

- (void)copyLink {
  if (_roomLink.empty()) return;
  [NSPasteboard.generalPasteboard clearContents];
  [NSPasteboard.generalPasteboard setString:S(_roomLink) forType:NSPasteboardTypeString];
  _copyButton.title = @"Kimásolva";
  _copyButton.image = symbol(@"checkmark", 13, NSFontWeightSemibold);
  __weak NSButton* b = _copyButton;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
    b.title = @"Link másolása";
    b.image = symbol(@"doc.on.doc", 13);
  });
}

/** What the bar's button does now, in its tip and in words. */
- (void)nameFullButton:(bool)back {
  _fullButton.toolTip = back ? @"Vissza ablakba (bal Control + bal Option)" : @"Teljes képernyő (F)";
  [_fullButton setAccessibilityLabel:back ? @"Vissza ablakba" : @"Teljes képernyő"];
  _fullWords.title = back ? @"Vissza ablakba" : @"Teljes képernyő";
  _fullWords.toolTip = _fullButton.toolTip;
}

/** The bar's button: over the whole screen, and back. */
- (void)fullScreen {
  if (_screen.on()) [self comeBack:panel::Stop::Button];
  else [self enterFullScreen];
}

- (void)enterFullScreen {
  if (_current == _viewer && _screen.enter()) [_window toggleFullScreen:nil];
}

/** The way back to this Mac. Its keyboard, mouse and arrow first, whatever the network or an animation does; then the
 *  window, if the picture is over the whole screen. The room, the picture and the sound go on. */
- (void)comeBack:(panel::Stop)why {
  _driveAfter = false;
  _cameBack = _screen.on();
  [self stopCapture:why];
  [self refreshArrow];
  if (_screen.leave(nowMs())) [_window toggleFullScreen:nil];
}

/** Over the whole screen – but not while the other computer is driven: the clicks are its. Never the way out. */
- (void)pictureDoubleClicked {
  if (!_capturing) [self enterFullScreen];
}

- (void)volumeChanged {
  [self setMuted:false];
}

- (void)toggleSpatial {
  _spatial = !_spatial;
  [NSUserDefaults.standardUserDefaults setBool:_spatial forKey:@"spatial"];
  [self applySpatial];
  springScale(_spatialButton, 0.72, 0.36, 0.5);
}

/** Spatial sound on or off: the player (the speakers around the head – with AirPods, where the head
 *  looks – in the output with the least delay), and the button's look. */
- (void)applySpatial {
  if (_audioOut) _audioOut->setSpatial(_spatial);
  _spatialButton.state = _spatial ? NSControlStateValueOn : NSControlStateValueOff;
  _spatialButton.toolTip = _spatial ? @"Térhang bekapcsolva · Kikapcsolás (H)" : @"Térhang kikapcsolva · Bekapcsolás (H)";
  _spatialButton.contentTintColor = _spatial ? NSColor.controlAccentColor : nil;
  _spatialButton.image = symbol(_spatial ? @"headphones.circle.fill" : @"headphones", 15);
}

- (void)toggleMute {
  [self setMuted:!_muted];
}

- (void)setMuted:(bool)m {
  if (m != _muted) springScale(_muteButton, 0.72, 0.36, 0.5);
  _muted = m;
  if (_audioOut) _audioOut->setVolume(m ? 0.0f : float(_volume.doubleValue / 100));
  _muteButton.image = symbol(m ? @"speaker.slash.fill" : @"speaker.wave.2.fill", 15);
  [self updatePanel];
}

/* ---- engine events (main thread) */

- (void)setStatus:(NSString*)text kind:(const std::string&)kind {
  _statusKind = kind;
  _status.stringValue = text ?: @"";
  bool connecting = kind.empty();
  if (connecting) [_statusSpinner startAnimation:nil];
  else [_statusSpinner stopAnimation:nil];
  _statusSpinner.hidden = !connecting;
  _statusDot.hidden = connecting;
  NSColor* c = kind == "ok" ? NSColor.systemGreenColor : kind == "warn" ? NSColor.systemOrangeColor : kind == "error" ? NSColor.systemRedColor : NSColor.labelColor;
  _status.textColor = kind == "error" ? NSColor.systemRedColor : NSColor.labelColor;
  if (!connecting) setDotColor(_statusDot, c);
  [self fitWindow:YES];
}

- (void)updateViewers:(const Json&)list {
  std::vector<Json> items = list.items();
  std::sort(items.begin(), items.end(), [](const Json& a, const Json& b) { return a["n"].num() < b["n"].num(); });
  std::vector<std::string> order;
  for (const Json& v : items) order.push_back(v["id"].str(""));
  for (auto it = _rows.begin(); it != _rows.end();)
    it = std::find(order.begin(), order.end(), it->first) == order.end() ? _rows.erase(it) : std::next(it);
  NSMutableArray<NSView*>* rows = [NSMutableArray array];
  for (const Json& v : items) {
    std::string id = v["id"].str("");
    SSViewerRow* row = _rows.count(id) ? _rows[id] : nil;
    if (!row) {
      row = [SSViewerRow new];
      row.alphaValue = 0;
      animateAlpha(row, 1, 0.3);
      SSViewerRow* fresh = row;
      dispatch_async(dispatch_get_main_queue(), ^{ springIn(fresh, 0, -10, 0.45, 0.75); }); // (once it is in the list)
      _rows[id] = row;
    }
    [row update:v];
    [rows addObject:row];
  }
  if (order != _order) { // someone came or went: the list anew, the window as tall as it
    _order = order;
    [_viewersGroup setRows:rows.count ? rows : @[ _noViewers ]];
    [self fitWindow:YES];
  }
  _viewerCount.stringValue = items.empty() ? @"" : [NSString stringWithFormat:@"%d", int(items.size())];
  _dismissButton.hidden = items.empty();
}

- (void)onEvent:(const Json&)e {
  const std::string& type = e["type"].str();
  if (type == "status") {
    [self setStatus:S(e["text"].str()) kind:e["kind"].str()];
  } else if (type == "hosted") {
    _roomCode.attributedStringValue = [[NSAttributedString alloc] initWithString:S(e["code"].str()) attributes:@{
      NSFontAttributeName : [NSFont monospacedSystemFontOfSize:40 weight:NSFontWeightBold],
      NSForegroundColorAttributeName : NSColor.labelColor,
      NSKernAttributeName : @5
    }];
    _roomLink = e["link"].str();
    _link.stringValue = S(_roomLink);
    _keptRoom = e["permanent"].b(false);
    _hostedCode = e["code"].str();
    if (_deleteRoomButton.hidden == _keptRoom) { // (only a permanent room's code outlives the sharing: that is what is given up)
      _deleteRoomButton.hidden = !_keptRoom;
      [self fitWindow:YES];
    }
    _window.title = [@"Megosztás · " stringByAppendingString:S(_hostedCode)];
    _copyButton.enabled = YES;
    _inviteButton.enabled = YES;
    [self rememberRoom:e["code"].str() host:true token:e["token"].str()];
    if (e["permanent"].b()) [NSUserDefaults.standardUserDefaults setObject:@{@"code" : S(e["code"].str()), @"token" : S(e["token"].str())} forKey:@"permanentRoomCode"];
    _restoring = false;
    if (e["changed"].b())
      [self ask:@"Új link készült" text:@"A korábbi szoba lejárt, ezért új kód és link készült – küldd el újra a nézőknek." ok:@"Rendben" cancel:nil danger:NO action:nil];
  } else if (type == "host-error") {
    std::string c = e["code"].str();
    const bool refused = c == "account" || c == "auth"; // (auth: a server from before open registration)
    NSString* text = refused             ? @"A szerver nem fogadta el a belépésedet. Jelentkezz ki a profilodnál, majd lépj be újra."
                     : c == "rate"       ? @"Túl sok próbálkozás, várj egy kicsit."
                     : c == "full"       ? @"A szerver megtelt, próbáld később."
                     : c == "storage"    ? @"A szerver nem tudta menteni a szoba beállításait. A korábbi beállítások maradtak érvényben. Ellenőrizd a szerver adattárát."
                                         : S("Nem érem el a szervert (" + c + ").");
    if (_restoring && refused) text = @"A korábbi szoba közben bezárult. Indítsd újra a megosztást.";
    if (c != "storage") [self forgetSaved];
    [self endSession];
    _window.title = kAppName;
    [self show:_home];
    [self setError:_shareError text:text];
  } else if (type == "invite") {
    // a new temporary invitation: its link (shown only now – the server keeps only its hash) to the clipboard
    [NSPasteboard.generalPasteboard clearContents];
    [NSPasteboard.generalPasteboard setString:S(e["link"].str()) forType:NSPasteboardTypeString];
    _inviteButton.title = @"Meghívó kimásolva";
    __weak NSButton* b = _inviteButton;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(2.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ b.title = @"Ideiglenes nézés…"; });
    // its own code (typed instead of the link) and its numeric access code (typed after either): shown once, here
    NSMutableArray<NSString*>* told = [NSMutableArray array];
    if (e["pass"].isString())
      [told addObject:[NSString stringWithFormat:@"Ha inkább bediktálnád, a vendég ezt a kódot is beírhatja a kezdőlapon:\n\n%@\n\nA link biztosabb: azzal a vendég gépe azt is ellenőrzi, hogy tényleg hozzád kapcsolódik.",
                                                 S(home::passText(e["pass"].str()))]];
    if (e["code"].isString())
      [told addObject:[NSString stringWithFormat:@"A vendég belépőkódja:\n\n%@\n\nKüldd el külön a meghívótól. Öt hibás kód után a meghívó megszűnik.", S(e["code"].str())]];
    if (told.count)
      [self ask:@"Kész a meghívó" text:[NSString stringWithFormat:@"A link a vágólapon van. %@\n\nMost látod utoljára.", [told componentsJoinedByString:@"\n\n"]]
             ok:@"Rendben" cancel:nil danger:NO action:nil];
  } else if (type == "invites") {
    _invites = e["list"];
    _inviteOnly = e["only"].b(false);
  } else if (type == "invite-error") {
    const std::string c = e["code"].str();
    [self ask:@"Nem készült meghívó"
         text:c == "invite-limit" ? @"Egy szobához legfeljebb 20 meghívó lehet. Vonj vissza egyet." : @"A meghívó beállításai érvénytelenek."
           ok:@"Rendben" cancel:nil danger:NO action:nil];
  } else if (type == "viewers") {
    [self updateViewers:e["list"]];
  } else if (type == "dismissed") {
    _dismissButton.enabled = YES;
    if (!e["ok"].b(false))
      [self ask:@"A nézőket nem sikerült kiléptetni" text:@"A szerver nem válaszolt, vagy még nem ismeri ezt a műveletet. Próbáld újra, vagy fejezd be a megosztást." ok:@"Rendben" cancel:nil danger:NO action:nil];
  } else if (type == "closed" && _current == _host) {
    const bool deleted = e["reason"].str("") == "deleted";
    if (deleted) forgetPermanentRoom(_hostedCode);
    [self stopToHome];
    [self setError:_shareError text:deleted ? @"A szobát törölték, ezért a megosztás véget ért." : @"A szobát egy másik ablak vette át."];
  } else if (type == "closed") {
    _refused = true;
    [self forgetSaved]; // (the sharer ended it)
  } else if (type == "joined") {
    _refused = false;
    if (roomkey::invitePass(e["code"].str())) [self forgetSaved]; // (a typed invitation: not written down anywhere)
    else [self rememberRoom:e["code"].str() host:false token:""];
    _restoring = false;
    const bool first = !_inRoom;
    const std::string kind = e["kind"].str("screen");
    if (_viewKind != kind) [self stopCapture:panel::Stop::None];
    _inRoom = true;
    _guest = e["guest"].b(false);
    _guestUntil = e["inviteExpires"].num(0);
    if (first || panel::controlKind(_viewKind) != panel::controlKind(kind)) { // (open where there is something to control)
      const bool control = panel::controlKind(kind);
      NSNumber* open = [NSUserDefaults.standardUserDefaults objectForKey:control ? @"panelOpenControl" : @"panelOpenWatch"];
      _viewKind = kind;
      [self slidePanel:open ? open.boolValue : control];
      [self keepPictureWide:control];
    }
    _viewKind = kind;
    [self updateControl];
    if (_pairWhenIn && _engine) _engine->requestPairing();
    _pairWhenIn = false;
  } else if (type == "paired" && _current == _viewer) {
    // a computer this Mac may control from now on (its key; the owner said yes, both showed the same code)
    NSMutableDictionary* d = [[NSUserDefaults.standardUserDefaults dictionaryForKey:@"computers"] mutableCopy] ?: [NSMutableDictionary dictionary];
    d[S(e["pub"].str())] = S(e["name"].str("Számítógép"));
    [NSUserDefaults.standardUserDefaults setObject:d forKey:@"computers"];
    _overlayText.stringValue = S("Párosítva ezzel: " + e["name"].str("Számítógép") + " (kód: " + e["code"].str() + "). Csatlakozás…");
  } else if (type == "pair-error" && _current == _viewer) {
    const std::string why = e["why"].str();
    _overlayText.stringValue = why == "insecure"    ? @"A párosításhoz a szoba teljes linkje kell. Nyomd meg újra a Párosítás gombot, és illeszd be."
                             : why == "closed"      ? @"A másik gépen most nincs nyitva a párosítás. Ott válaszd az Eszköz párosítása lehetőséget, majd itt kérd újra a párosítást."
                             : why == "unsupported" ? @"Ez a szoba nem távoli asztal – itt nincs párosítás."
                                                    : @"A gép tulajdonosa nem engedélyezte a párosítást.";
  } else if (type == "control" && _current == _viewer) {
    _viewControl = e["state"].str("off");
    if (_viewControl == "granted") {
      _viewPads = int(e["pads"].num(0));
      _viewScreens = int(e["screens"].num(1));
      _viewScreen = int(e["screen"].num(0));
      _viewOs = e["os"].str("");
    }
    const std::string why = e["why"].str("");
    _controlNote = why == "unsupported"          ? @"Ezt a gépet nem lehet távolról vezérelni, csak nézni (régebbi Zeylu fut rajta)"
                 : why == "disabled"             ? @"Ez a gép most csak nézhető: a tulajdonosa kikapcsolta rajta az irányítást"
                 : why == "view"                 ? @"A gép tulajdonosa most nem engedi a képernyő nézését, így irányítani sem lehet"
                 : why == "permission"           ? @"A Mac tulajdonosa még nem adott Kisegítő hozzáférést a Zeylunak, addig nem lehet vezérelni"
                 : why == "locked"               ? @"A gép képernyője zárolva: amíg fel nem oldják, senki nem vezérelheti"
                 : why == "timeout"              ? @"Az irányítási kérés lejárt. Próbáld újra."
                 : why == "busy"                 ? @"Erről az eszközről már van függőben lévő irányítási kérés."
                 : _viewControl == "denied"      ? @"A gép tulajdonosa most nem engedte a vezérlést"
                 : _viewControl == "granted"     ? nil
                                                 : _controlNote;
    if (_viewControl != "granted") [self stopCapture:panel::Stop::Taken]; // (the note before it: the log says why)
    [self updateControl];
    [self tick];
  } else if (type == "files-with" && _current == _viewer) {
    if (_filesHost == e["host"].str("")) return;
    _filesHost = e["host"].str("");
    _clip.begin("mac", [self otherName]);
    _clip.use(settingOn(kClipUse, true));
    if (gExchange) gExchange->ask(Json::object().set("do", "state")); // (what was going on with it before)
    [gStarts settle];
    [self updatePanel];
  } else if (type == "paste" && _current == _viewer) {
    [self clipTold:e];
  } else if (type == "screens" && _current == _viewer) {
    _viewScreens = int(e["screens"].num(1));
    _viewScreen = int(e["screen"].num(0));
    [self updatePanel];
  } else if (type == "join-error" && e["code"].str() == "access") {
    // an older app's room with an entry password, or an invitation with a number code: asked here
    const bool invited = e["invite"].b(false), wrong = _accessAsked;
    _accessAsked = true;
    const int session = _session;
    [self askFor:wrong ? (invited ? @"Hibás kód" : @"Hibás jelszó") : invited ? @"A meghívóhoz kód tartozik" : @"A szobához jelszó tartozik"
                text:invited ? @"Írd be a számkódot, amit a megosztótól kaptál." : @"Írd be a jelszót, amit a megosztótól kaptál."
         placeholder:invited ? @"számkód" : @"jelszó"
              secret:!invited
                  ok:@"Belépés"
              action:^(NSString* typed) {
                if (session == self->_session && self->_engine) self->_engine->setAccess(U(typed));
              }
           otherwise:^{
             if (session == self->_session) [self stopToHome];
           }];
  } else if (type == "join-error" && e["code"].str() == "invite") {
    // an invitation that is not good (any more), or a room that takes only those: not tried again
    [self homeWith:roomkey::invitePass(_watchRoom) ? @"Ez az ideiglenes kód nem jó, lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól."
                   : _guest                         ? @"Ez a meghívó lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól."
                                                    : @"Ebbe a szobába most csak ideiglenes meghívóval lehet belépni."];
  } else if (type == "join-error" && e["code"].str() == "account") {
    [self homeWith:@"A szerver nem fogadta el a belépésedet. Jelentkezz ki a profilodnál, majd lépj be újra."];
  } else if (type == "join-error" && _restoring && e["code"].str() == "notfound") {
    [self homeWith:S("A szoba (" + codeOnly(_savedCode) + "), amit néztél, közben bezárult.")];
  } else if (type == "join-error") {
    _refused = e["code"].str() == "device" || e["code"].str() == "owner";
  } else if (type == "view-state" && _current == _viewer) {
    bool picture = e["picture"].b();
    _viewText = e["text"].str("");
    _unpaired = e["unpaired"].b(false);
    if (picture != _picture) {
      if (!picture) [self stopCapture:panel::Stop::Picture];
      _picture = picture;
      [self updateControl];
      setDotColor(_viewDot, picture ? NSColor.systemGreenColor : NSColor.systemOrangeColor);
      if (picture) {
        animateAlpha(_overlay, 0, 0.25);
        springScale(_video, 1.025, 0.6, 0.9); // (the picture settles in)
        [_overlaySpinner stopAnimation:nil];
        _lastMove = nowMs();
        if (_fullAtPicture) [self enterFullScreen]; // (chosen at the computer; once: the way back stays a way back)
        _fullAtPicture = false;
      } else {
        [_overlaySpinner startAnimation:nil];
        animateAlpha(_overlay, 1, 0.25);
        [self moved];
      }
      [self refreshArrow];
    }
    [self showWaiting];
    [self updatePanel];
  } else if (type == "view-stats") {
    _viewStats = e;
  } else if (type == "view-link") {
    _soundSince = e["up"].b(false) ? sound::nowMs() : 0;
    [self updatePanel];
  } else if (type == "sound") {
    _soundFrom = sound::sourceFrom(e);
    [self updatePanel];
  } else if (type == "chat-history") {
    [[self chat] history:e["list"]];
    if (!e["supported"].b(true)) [[self chat] note:@"A szerver még nem tud chatet – frissíteni kell (sudo bash deploy/install.sh)." lasting:YES];
  } else if (type == "chat") {
    [[self chat] add:e];
    if (e["mine"].b(false)) {
      _chatPending = nil;
    } else {
      if (_current == _viewer && !_chatOpen) {
        _unread++;
        [self updateUnread];
        [self pop:e];
      }
      if (!NSApp.active) [NSApp requestUserAttention:NSInformationalRequest]; // (the Dock icon bounces once)
    }
  } else if (type == "chat-limit") {
    [[self chat] note:@"Lassabban – túl sok üzenet egyszerre. Pár másodperc múlva mehet." lasting:NO];
  } else if (type == "chat-offline") {
    [[self chat] restore:_chatPending];
    _chatPending = nil;
    [[self chat] note:@"Nincs kapcsolat a szobával – az üzenet nem ment el." lasting:NO];
  } else if (type == "name") {
    [[self chat] serverName:S(e["name"].str())];
    _chatReady = true;
  }
}

- (void)tick {
  if (!_savedCode.empty() && nowMs() - _savedAt > 20000) [self rememberRoom:_savedCode host:_savedHost token:_savedToken];
  if (_current == _host && _hostPipe) {
    MacHost::Info i = _hostPipe->info();
    if (i.ended && _pauseButton.enabled) {
      _live = false;
      _pauseButton.enabled = NO;
      _pauseButton.title = @"Leállítva";
      _pauseButton.image = nil;
      [self updateBadge];
    }
    std::string s;
    char b[200];
    if (!i.error.empty()) {
      s = i.error == "permission" ? "A macOS nem engedi a képernyőfelvételt: Rendszerbeállítások → Adatvédelem és biztonság → Képernyő- és rendszerhangfelvétel → Zeylu, majd indítsd újra."
          : i.error == "capture-stopped" ? "A képernyőrögzítés leállt. A folytatáshoz válaszd a Megosztás vége gombot, majd indíts új megosztást."
          : i.error == "lossless-frame-too-large" ? "A képernyő túl nagy a veszteségmentes képhez (legfeljebb kb. 16 millió pixel). Válassz egy H.265-ös minőséget (pl. 4K · 60 FPS)."
          : i.error == "hevc-hardware-encoder-unavailable" ? "Ezen a Macen nem indul a H.265 kódoló. Válaszd a veszteségmentes minőséget (Eredeti RGB)."
                                  : "A kép nem indult el: " + i.error;
    } else if (i.width) {
      snprintf(b, sizeof b, "Kép: %d×%d · %s%s", i.width, i.height, i.encoder.c_str(), i.hardware ? " (hardveres)" : "");
      s = b;
      if (i.fps > 0) {
        snprintf(b, sizeof b, " · %.0f FPS · %.1f ms/kép", i.fps, i.encodeMs);
        s += b;
      }
    } else {
      s = "A kép indul…";
    }
    if (i.dropped) s += " · kihagyott kép: " + std::to_string(i.dropped);
    if (i.audioMissing) s += " · kihagyott hangminta: " + std::to_string(i.audioMissing);
    s += " · " + sound::ownText(i.sound, i.audioLayout, "", "");
    NSString* text = S(s);
    if (![text isEqualToString:_info.stringValue]) {
      _info.stringValue = text;
      _info.textColor = i.error.empty() ? NSColor.secondaryLabelColor : NSColor.systemRedColor;
      [self fitWindow:YES];
    }
  } else if (_current == _viewer && _player) {
    MacPlayer::Stats st = _player->stats();
    if (_engine && st.latencyMs >= 0) _engine->reportLatency(st.latencyMs, st.fps);
    std::string s;
    _pictureText.clear();
    _pictureDelay = _picture ? st.latencyMs : -1;
    _pictureWay = _viewStats["rtt"].num(0) / 2;
    if (_picture && st.width) {
      char b[200];
      snprintf(b, sizeof b, "%d×%d · %.0f FPS", st.width, st.height, st.fps);
      s = b;
      if (st.latencyMs >= 0) s += " · késés " + std::to_string(int(std::lround(st.latencyMs))) + " ms";
      const Json& v = _viewStats;
      if (v["path"].isString()) s += " · " + U(pathName(v["path"].str()));
      _pictureText = s; // (the control panel's)
      if (_stats) {
        if (_audioOut) s += " · " + _audioOut->status();
        if (v["kbps"].isNumber()) {
          snprintf(b, sizeof b, " · %.1f Mbit/s", v["kbps"].num() / 1000);
          s += b;
        }
        if (v["rtt"].isNumber()) s += " · RTT " + std::to_string(int(std::lround(v["rtt"].num()))) + " ms";
        if (v["encoder"].isString()) s += " · küldő: " + v["encoder"].str();
        s += st.metal ? " · CPU → Metal" : " · CPU → Core Animation";
        if (st.latency95Ms >= 0) {
          snprintf(b, sizeof b, " · p95/p99 %.0f/%.0f ms", st.latency95Ms, st.latency99Ms);
          s += b;
        }
      }
    } else {
      s = "Várakozás a képre…";
    }
    if (const std::string& trouble = _panel.soundTrouble(); !trouble.empty()) s += " · " + trouble + (_panelOpen ? "" : " (K: miért)");
    if (st.dropped) s += " · kihagyott kép: " + std::to_string(st.dropped);
    if (st.rejected) s += " · elutasított kép: " + std::to_string(st.rejected);
    // which computer is driven, first; how the mouse and the keyboard are read is in the control panel
    if (_capturing) s = "A távoli gépet irányítod · vissza: bal Control + bal Option · " + s;
    else if (_viewKind == "gaming" && _mouseUnavailable && _picture) s = "A kiválasztott egér nem érhető el. Válassz az Egér menüben. · " + s;
    else if (_viewControl == "granted" && _picture) s = "Irányítás: kattints a képre · " + s;
    else if (_picture && _viewStats["localGaming"].b(false)) s = "Helyi játék · csak nézés · " + s;
    else if (_controlNote.length) s = U(_controlNote) + " · " + s;
    [self updatePanel];
    _viewInfo.stringValue = S(s);
  }
}

/* ---- remote control from this Mac: this Mac's keyboard and mouse on the computer watched */

// Only while that computer gave us control and the picture was clicked. Remote desktop: the pointer's place on
// the picture; gaming: the mouse's own raw motion, the pointer hidden and held. Left Control + left Option gives
// them back to this Mac, as does another window or app, leaving, or losing control. Nothing is grabbed for the
// whole system: macOS' own keys (⌘Tab, Mission Control, the lock screen) stay this Mac's.

- (void)updateControl {
  _mouseButton.hidden = _viewKind != "gaming" || !_picture;
  _mouseButton.title = _mouseUnavailable ? @"Egér ⚠" : @"Egér";
  _mouseButton.toolTip = _mouseUnavailable ? @"A kiválasztott egér nem érhető el. Válassz újra."
                         : _mouseToken ? [@"Csak ez az egér vezérel a Macről · " stringByAppendingString:_mouseName]
                                       : @"Egér kiválasztása ezen a Macen · Automatikus";
  [self updatePanel]; // (the bar's control button is the panel's first one)
}

- (void)mouseChosen:(NSMenuItem*)item {
  if (item.tag != _session || _viewKind != "gaming" || !_picture) return;
  [self stopCapture:panel::Stop::Button];
  _mouseToken = [item.representedObject unsignedLongLongValue];
  _mouseName = _mouseToken ? item.title : nil;
  _mouseUnavailable = false;
  [self updateControl];
  [self moved];
  [self tick];
}

- (void)mouseMenu:(NSButton*)sender {
  if (_viewKind != "gaming" || !_picture || _capturing) return;
  NSMenu* menu = [NSMenu new];
  menu.autoenablesItems = NO;
  [menu addItemWithTitle:@"Egér ezen a Macen" action:nil keyEquivalent:@""].enabled = NO;
  auto option = [&](NSString* title, uint64_t token) {
    NSMenuItem* item = [menu addItemWithTitle:title action:@selector(mouseChosen:) keyEquivalent:@""];
    item.target = self;
    item.tag = _session;
    item.representedObject = @(token);
    if (_mouseToken == token) item.state = NSControlStateValueOn;
  };
  option(@"Automatikus", 0);
  [menu addItem:NSMenuItem.separatorItem];
  const auto sources = MacInputCapture::mouseSources();
  bool present = !_mouseToken;
  int index = 0;
  for (const auto& source : sources) {
    NSString* name = S(source.name);
    if (name.length > 64) name = [[name substringWithRange:[name rangeOfComposedCharacterSequencesForRange:NSMakeRange(0, 64)]] stringByAppendingString:@"…"];
    option([NSString stringWithFormat:@"%d. %@", ++index, name], source.token);
    if (source.token == _mouseToken) present = true;
  }
  if (!present) {
    [menu addItemWithTitle:@"A korábban kiválasztott egér nem érhető el" action:nil keyEquivalent:@""].enabled = NO;
    _mouseUnavailable = true;
    [self updateControl];
    [self tick];
  } else if (sources.empty()) {
    [menu addItemWithTitle:@"Nincs választható HID-egér" action:nil keyEquivalent:@""].enabled = NO;
  }
  [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, sender.bounds.size.height + 4) inView:sender];
}

/** The bar's button: what the control panel's first one does. */
- (void)controlPressed {
  if (!_inRoom) return;
  const panel::View v = _panel.view(); // (a copy: what it does may change it)
  [self panelAction:(v.main.id.empty() ? v.second : v.main).id];
}

/** The other computer's picture, in its own pixels (0 × 0: none yet). */
- (NSSize)pictureSize {
  int w = 0, h = 0;
  if (_player) _player->pictureSize(w, h);
  return NSMakeSize(w, h);
}

/** The picture inside the video view (letterboxed as the player draws it), in the view's points. */
- (NSRect)pictureRect {
  NSRect r = _video.bounds;
  const NSSize its = [self pictureSize];
  if (its.width <= 0 || its.height <= 0 || r.size.width <= 0 || r.size.height <= 0) return r;
  const double k = std::min(r.size.width / its.width, r.size.height / its.height);
  const double w = its.width * k, h = its.height * k;
  return NSMakeRect(NSMinX(r) + (r.size.width - w) / 2, NSMinY(r) + (r.size.height - h) / 2, w, h);
}

/** The video's own view takes what happens there (a place in the window): no control, chat or notice of ours lies over it. */
- (bool)onVideo:(NSPoint)at {
  return [_viewer hitTest:[_viewer.superview convertPoint:at fromView:nil]] == _video;
}

- (bool)onPicture:(NSEvent*)e {
  // The floating controls and chat notification overlap the video. Their clicks stay on this Mac.
  if (!_picture || ![self onVideo:e.locationInWindow]) return false;
  // So do the window's own buttons, while they show (the picture goes under the title bar).
  if (!_barHidden && !_screen.on())
    for (NSWindowButton b : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
      NSView* own = [_window standardWindowButton:b];
      if (NSPointInRect([own convertPoint:e.locationInWindow fromView:nil], own.bounds)) return false;
    }
  NSPoint p = [_video convertPoint:e.locationInWindow fromView:nil];
  return NSPointInRect(p, [self pictureRect]);
}

- (void)sendRemote:(const input::Event&)e {
  if (_engine) _engine->sendInput(&e, 1);
}

/** Where our pointer is on the other computer's picture (beside it: its nearest edge), and that computer told so. It goes
 *  before what happens there: a press always (its own mouse may have moved the pointer since), a release or the wheel if it is
 *  news. Our arrow is hidden meanwhile, so theirs has to be exactly here. */
- (void)tellPlace:(NSPoint)inWindow always:(bool)always {
  const NSRect r = [self pictureRect];
  const NSPoint p = [_video convertPoint:inWindow fromView:nil];
  const double dots = _window.backingScaleFactor; // (in this display's own pixels: a point can be two)
  const double w = r.size.width * dots, h = r.size.height * dots;
  const NSSize its = [self pictureSize];
  const int theirW = int(its.width > 0 ? its.width : w), theirH = int(its.height > 0 ? its.height : h);
  input::Event ev;
  ev.type = input::kMoveAbs;
  ev.a = pointer::toWire(pointer::pixelAt((p.x - NSMinX(r)) * dots, w, theirW), theirW);
  ev.b = pointer::toWire(pointer::pixelAt((NSMaxY(r) - p.y) * dots, h, theirH), theirH); // (the view: y up)
  if (!always && _placeTold && ev.a == _placeA && ev.b == _placeB) return;
  _placeTold = true;
  _placeA = ev.a;
  _placeB = ev.b;
  [self sendRemote:ev];
}

/** Control began, or the picture moved under the pointer: where it is on it now, without waiting for the mouse. */
- (void)tellPlaceNow {
  if (!_capturing || _viewKind == "gaming") return;
  const NSPoint at = _window.mouseLocationOutsideOfEventStream;
  if ([self onVideo:at] && NSPointInRect([_video convertPoint:at fromView:nil], [self pictureRect])) [self tellPlace:at always:false];
}

- (void)startCapture {
  if (_capturing || !_picture || _viewControl != "granted" || !_engine || !_window.isKeyWindow) return;
  const bool gaming = _viewKind == "gaming";
  if (!gaming && _viewKind != "remote") return;
  [_window makeFirstResponder:_video]; // (out of the chat's boxes)
  Engine* engine = _engine.get(); // (stopCapture comes before the engine goes: endSession)
  __weak SSWin* weak = self;
  const uint64_t generation = ++_captureGeneration;
  _capture.reset(new MacInputCapture([engine](const input::Event& e) { engine->sendInput(&e, 1); },
                                     [weak, generation] {
    dispatch_async(dispatch_get_main_queue(), ^{
      SSWin* win = weak;
      if (!win || generation != win->_captureGeneration || !win->_capture) return;
      if (win->_capture->mouseLost()) [win stopCapture:panel::Stop::Mouse];
      else if (win->_capture->deviceLost()) [win stopCapture:panel::Stop::Device];
      else if (win->_wayBack.take()) [win comeBack:panel::Stop::Keys];
    });
  }));
  if (MacInputCapture::keyboardAccess() == "unknown") MacInputCapture::requestKeyboardAccess(); // (macOS asks once)
  MacInputCapture::Options o;
  o.keyboard = true;
  o.mouse = gaming;
  o.mouseToken = gaming ? _mouseToken : 0;
  const std::string got = _capture->start(o);
  _rawKeys = got.find("keyboard") != std::string::npos;
  _rawMouse = got.find("mouse") != std::string::npos;
  if (!_rawKeys && !_rawMouse) _capture.reset();
  if (o.mouseToken) {
    _mouseUnavailable = !_rawMouse;
    [self updateControl];
    if (_mouseUnavailable) {
      _capture.reset();
      [self moved];
      [self tick];
      return;
    }
  }
  if (_viewPads > 0) { // its game controllers too, where that computer has virtual ones
    _pads.reset(new MacPadReader([engine](const input::Event& e) { engine->sendInput(&e, 1); }));
    _pads->start();
  }
  if (!_rawKeys)
    _keyboards.reset(new MacKeyboardWatch([weak, generation] {
      SSWin* win = weak;
      if (win && generation == win->_captureGeneration) [win stopCapture:panel::Stop::Device];
    }));
  _capturing = true;
  _cameBack = _driveAfter = _placeTold = false;
  _heldFlags = _heldButtons = 0;
  _fracX = _fracY = _scrollX = _scrollY = 0;
  _window.acceptsMouseMovedEvents = YES;
  if (gaming) {
    CGAssociateMouseAndMouseCursorPosition(false); // (the pointer stays; the motion goes there)
    _pointerHeld = true;
  }
  if (_screen.on()) [self tuckBar];
  engine->setDriving(true);
  [self tellPlaceNow];
  [self refreshArrow];
  NSLog(@"CAPTURE raw=%s keyboard-access=%s", got.c_str(), MacInputCapture::keyboardAccess().c_str());
  [self tick];
}

/** The mouse and the keyboard are this Mac's again; `why` is said in the control panel. */
- (void)stopCapture:(panel::Stop)why {
  if (!_capturing) return;
  _panel.stopping(why);
  _capturing = false;
  if (_capture) {
    _capture->stop();
    if (_capture->mouseLost()) {
      _mouseUnavailable = true;
      [self updateControl];
      [self moved];
    }
  }
  _capture.reset();
  _keyboards.reset();
  if (why == panel::Stop::Device) [self moved]; // (the keys that lead back may be gone: the controls, for the mouse alone)
  if (_pads) _pads->stop(); // (before the release below: nothing from them after it)
  _pads.reset();
  _heldButtons = 0;
  if (_pointerHeld) {
    CGAssociateMouseAndMouseCursorPosition(true);
    _pointerHeld = false;
  }
  [self refreshArrow];
  input::Event none; // nothing held any more: the computer lets go of every key and button
  none.type = input::kState;
  [self sendRemote:none];
  if (_engine) _engine->setDriving(false); // (what is copied here from now on stays here)
  [self tick];
}

/** A modifier key from the window's own events (without Input Monitoring): which side, from the device flags. */
- (void)remoteFlags:(NSEvent*)e {
  static const struct { unsigned short code; uint32_t mask; uint8_t usage; } mods[] = {
    {0x3B, 0x0001, 0xE0}, {0x38, 0x0002, 0xE1}, {0x3A, 0x0020, 0xE2}, {0x37, 0x0008, 0xE3}, // left Ctrl Shift Option ⌘
    {0x3E, 0x2000, 0xE4}, {0x3C, 0x0004, 0xE5}, {0x3D, 0x0040, 0xE6}, {0x36, 0x0010, 0xE7}, // right
  };
  const uint32_t flags = uint32_t(e.modifierFlags);
  input::Event k;
  k.type = input::kKey;
  if (e.keyCode == 0x39) { // Caps Lock: macOS reports its state; there it is one press
    k.a = 0x39;
    k.b = 1;
    [self sendRemote:k];
    k.b = 0;
    return [self sendRemote:k];
  }
  for (const auto& m : mods) {
    if (m.code != e.keyCode) continue;
    const bool down = (flags & m.mask) != 0;
    if (bool(_heldFlags & m.mask) == down) return;
    _heldFlags = down ? (_heldFlags | m.mask) : (_heldFlags & ~m.mask);
    k.a = m.usage;
    k.b = down;
    return [self sendRemote:k];
  }
}

- (NSEvent*)input:(NSEvent*)e {
  if (e.window != _window || _current != _viewer) return e;
  const NSEventType t = e.type;
  if (t == NSEventTypeFlagsChanged && _wayBack.flags(uint32_t(e.modifierFlags)) && (_capturing || _screen.on())) {
    // Option went there first: let go of alone, it would open the menu of the program there. With Control after it, it does not.
    if (_capturing && !_rawKeys && e.keyCode == 0x3B && (_heldFlags & view::kLeftOption)) [self remoteFlags:e];
    [self comeBack:panel::Stop::Keys];
    return nil;
  }
  if (_capturing && _capture && _capture->mouseLost()) {
    [self stopCapture:panel::Stop::Mouse];
    return e;
  }
  if (!_capturing) {
    if (t == NSEventTypeLeftMouseDown && _screen.moving()) return nil; // (still the game's click: it takes nothing back)
    if (t == NSEventTypeLeftMouseDown && _viewControl == "granted" && !_window.attachedSheet && [self onPicture:e]) {
      [self startCapture];
      return _capturing ? nil : e; // (the click that starts it is this Mac's)
    }
    return t == NSEventTypeKeyDown ? [self key:e] : e;
  }
  input::Event ev;
  switch (t) {
    case NSEventTypeKeyDown:
    case NSEventTypeKeyUp:
      if (!_rawKeys && !e.isARepeat) { // (the remote computer makes its own repeats)
        CGEventRef pressed = e.CGEvent;
        const bool iso = pressed && isoKeyboard(uint32_t(CGEventGetIntegerValueField(pressed, kCGKeyboardEventKeyboardType)));
        const uint8_t usage = keys::usageFromMac(e.keyCode, iso);
        if (usage) {
          ev.type = input::kKey;
          ev.a = usage;
          ev.b = t == NSEventTypeKeyDown;
          [self sendRemote:ev];
        }
      }
      return nil; // (⌘Q and the like are the remote computer's now)
    case NSEventTypeFlagsChanged:
      if (!_rawKeys) [self remoteFlags:e];
      return nil;
    default: break;
  }
  const bool gaming = _viewKind == "gaming";
  const bool inside = gaming || [self onPicture:e];
  int button = 0;
  bool down = false;
  switch (t) {
    case NSEventTypeLeftMouseDown: button = input::kLeft; down = true; break;
    case NSEventTypeLeftMouseUp: button = input::kLeft; break;
    case NSEventTypeRightMouseDown: button = input::kRight; down = true; break;
    case NSEventTypeRightMouseUp: button = input::kRight; break;
    case NSEventTypeOtherMouseDown: case NSEventTypeOtherMouseUp:
      button = e.buttonNumber == 2 ? input::kMiddle : e.buttonNumber == 3 ? input::kBack : e.buttonNumber == 4 ? input::kForward : 0;
      down = t == NSEventTypeOtherMouseDown;
      break;
    default: break;
  }
  if (gaming && _rawMouse) {
    // the mouse's own reports go there (capture_mac); the window's copies of them are swallowed
    return (t == NSEventTypeMouseMoved || t == NSEventTypeScrollWheel || button || t == NSEventTypeLeftMouseDragged ||
            t == NSEventTypeRightMouseDragged || t == NSEventTypeOtherMouseDragged) ? nil : e;
  }
  if (t == NSEventTypeMouseMoved || t == NSEventTypeLeftMouseDragged || t == NSEventTypeRightMouseDragged || t == NSEventTypeOtherMouseDragged) {
    if (gaming) { // (no raw mouse: macOS' motion, with its acceleration – said in the bar)
      _fracX += e.deltaX;
      _fracY += e.deltaY;
      const int dx = int(std::trunc(_fracX)), dy = int(std::trunc(_fracY));
      _fracX -= dx;
      _fracY -= dy;
      if (dx || dy) {
        ev.type = input::kMoveRel;
        ev.a = std::clamp(dx, -32768, 32767);
        ev.b = std::clamp(dy, -32768, 32767);
        [self sendRemote:ev];
      }
      return nil;
    }
    [self refreshArrow];
    // (a drag goes on beside the picture, and over the whole screen the pointer slides along its edge)
    if (!inside && !_heldButtons && !(_screen.on() && [self onVideo:e.locationInWindow])) return e;
    [self tellPlace:e.locationInWindow always:true];
    return nil;
  }
  if (button) {
    // (a press beside the picture is this window's own, and so is its release; what went down there comes up there)
    const uint32_t bit = 1u << button;
    if (down ? !inside : !(_heldButtons & bit)) return e;
    _heldButtons = down ? _heldButtons | bit : _heldButtons & ~bit;
    if (!gaming) [self tellPlace:e.locationInWindow always:down];
    ev.type = input::kButton;
    ev.a = button;
    ev.b = down;
    [self sendRemote:ev];
    return inside ? nil : e;
  }
  if (t == NSEventTypeScrollWheel) {
    if (!inside) return e;
    if (!gaming) [self tellPlace:e.locationInWindow always:false];
    // the device's own direction (macOS' natural scrolling is the remote computer's to apply); a trackpad's
    // points: about 10 to a notch
    const double sign = e.isDirectionInvertedFromDevice ? -1 : 1;
    const double k = e.hasPreciseScrollingDeltas ? 12 : 120;
    _scrollY += e.scrollingDeltaY * sign * k;
    _scrollX += e.scrollingDeltaX * sign * k;
    const int wy = int(std::trunc(_scrollY)), wx = int(std::trunc(_scrollX));
    _scrollY -= wy;
    _scrollX -= wx;
    if (wy || wx) {
      ev.type = input::kWheel;
      ev.a = std::clamp(wy, -32768, 32767);
      ev.b = std::clamp(-wx, -32768, 32767); // (Windows' horizontal wheel: positive to the right)
      [self sendRemote:ev];
    }
    return nil;
  }
  return e;
}

/* ---- window */

- (BOOL)windowShouldClose:(NSWindow*)w {
  __weak NSWindow* win = w;
  if (_filesRunning) {
    [self leaving:@"Bezárod?" ok:@"Bezárás" action:^{ [win close]; } otherwise:nil];
    return NO;
  }
  if (_current != _host) return YES;
  __weak SSWin* weak = self;
  [self ask:@"Bezárod?" text:kKeptText ok:@"Bezárás" cancel:@"Mégse" danger:NO action:^{
    SSWin* s = weak;
    if (s) s->_keepRoom = true;
    [win close];
  }];
  return NO;
}

- (void)windowWillEnterFullScreen:(NSNotification*)n {
  _screen.willEnter();
  _cameBack = false;
  _driveAfter = _capturing;
  [self tuckBar];
  [self refreshArrow];
}

- (void)windowDidEnterFullScreen:(NSNotification*)n {
  const bool back = _screen.didEnter();
  [self nameFullButton:true];
  const bool drive = _driveAfter;
  if (back || _homeAfterFullScreen) return [self comeBack:panel::Stop::Keys];
  if (drive && !_capturing) [self startCapture];
  _driveAfter = false;
  [self tellPlaceNow]; // (another size: the pointer is over another part of it)
  [self updatePanel];
  [self note:@"Vissza ablakba – bal ⌃ + bal ⌥"
         sub:_capturing ? @"A bal Control és a bal Option együtt. A kép, a hang és a kapcsolat megmarad."
                        : @"A bal Control és a bal Option együtt. A vezérlőkhöz vidd az egeret a kép aljára."
        icon:@"arrow.down.right.and.arrow.up.left"
       color:NSColor.labelColor];
  [self refreshArrow];
}

- (void)windowDidFailToEnterFullScreen:(NSWindow*)w {
  _screen.couldNotEnter();
  [self backInWindow];
}

- (void)windowWillExitFullScreen:(NSNotification*)n {
  // (macOS' own ways out too: the green button, the menu. Our mouse and keyboard stay this Mac's until they are taken again)
  _screen.willLeave();
  [self stopCapture:panel::Stop::Window];
  [self refreshArrow];
}

/** It stays over the whole screen: with this Mac's mouse and keyboard, and its arrow, if they were asked back. */
- (void)windowDidFailToExitFullScreen:(NSWindow*)w {
  _screen.couldNotLeave();
  [self moved];
  [self refreshArrow];
}

- (void)backInWindow {
  _cameBack = _driveAfter = false;
  [self nameFullButton:false];
  [self moved];
  [self updatePanel];
  [self refreshArrow];
}

- (void)windowDidBecomeKey:(NSNotification*)n {
  [self refreshArrow];
}

- (void)windowDidExitFullScreen:(NSNotification*)n {
  _screen.didLeave();
  [self backInWindow];
  if (_homeAfterFullScreen) {
    _homeAfterFullScreen = false;
    if (!_engine) [self show:_home];
  }
}

- (void)windowDidResignKey:(NSNotification*)n {
  [self stopCapture:panel::Stop::Window]; // (another window or app: the keyboard and mouse are this Mac's again)
  [self refreshArrow];
}

- (void)windowWillClose:(NSNotification*)n {
  if (_keepRoom && _engine) _engine->keepRoom(); // (the sharing's room waits for the app: see windowShouldClose)
  else [self forgetSaved];                      // (a viewer's window closed: leaving the room)
  [self endSession];
  [_tickTimer invalidate];
  [_barTimer invalidate];
  [self hideArrow:false];
  [(SSApp*)NSApp.delegate windowClosed:self];
}

/* ---- more windows */

- (void)newWindow {
  [(SSApp*)NSApp.delegate newWindowFrom:self watch:YES];
}

/* ---- updates (the app finds and installs them; each window shows the button) */

- (void)showUpdate:(NSString*)version {
  _updateButton.title = [NSString stringWithFormat:@"Frissítés: %@", version];
  _updateButton.enabled = YES;
  if (_updateButton.hidden) {
    _updateButton.alphaValue = 0;
    _updateButton.hidden = NO;
    animateAlpha(_updateButton, 1, 0.3);
    [self fitWindow:YES];
  }
}

- (void)updateBusy:(BOOL)busy failed:(BOOL)failed {
  if (busy) _updateButton.title = @"Letöltés…";
  else if (failed) _updateButton.title = @"Frissítés sikertelen – újra";
  _updateButton.enabled = !busy;
}

- (void)installUpdateClicked {
  [(SSApp*)NSApp.delegate installUpdate];
}

@end

/* ------------------------------------------------ the app: menus, About, updates, the windows */

static char menuBarObservation;

/** After an update from a version of another name, macOS goes on showing that name (the file's is the same): it reads
 *  the app again when it is told to. */
static void showOwnName() {
  NSBundle* app = NSBundle.mainBundle;
  NSString* name = [app objectForInfoDictionaryKey:@"CFBundleDisplayName"];
  if (!name || ![app.bundlePath hasSuffix:@".app"] || [[NSFileManager.defaultManager displayNameAtPath:app.bundlePath] isEqualToString:name]) return;
  LSRegisterURL((__bridge CFURLRef)app.bundleURL, true);
}

@implementation SSApp {
  NSMutableArray<SSWin*>* _windows;
  NSStatusItem* _menuBarItem;
  NSArray<NSRunningApplication*>* _menuBarPeers;
  NSString* _updateVersion;
  feed::Update _update; // the newer version found
  bool _checking;
  bool _keepRooms; // the app goes away for a while (an update, the Mac restarting): every room stays
  bool _restored;  // (the account's rooms: once it is signed in)
  bool _signed;    // signed as it stays: before that it quits in a moment, for a signed copy of itself (signLocallyFirst)
}

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  showOwnName();
  if ([self signLocallyFirst]) return;
  _signed = true;
  [self renewAgent];
  // dark grey glass everywhere (as the website and the Windows app): the dark appearance, always
  NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  [self openWindows];
  [NSDistributedNotificationCenter.defaultCenter addObserver:self selector:@selector(showMainWindow:) name:kShowApp object:@(getpid()).stringValue suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
  [NSWorkspace.sharedWorkspace addObserver:self forKeyPath:@"runningApplications" options:NSKeyValueObservingOptionInitial context:&menuBarObservation];
  [NSApp activateIgnoringOtherApps:YES];
  if (!kTestBuild) {
    [NSFileManager.defaultManager removeItemAtPath:updateState(@"update-waits") error:nil]; // (this version has come up)
    if (NSString* why = updateOutcome()) [self updateFailed:updateFailureText(why) again:@selector(checkUpdatesNow)];
  }
  [self checkUpdatesLater];
  __weak SSApp* weak = self;
  // keys and the mouse go to their window first: its shortcuts, and remote control's capture while it is on
  const NSEventMask mask = NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged | NSEventMaskMouseMoved | NSEventMaskScrollWheel |
                           NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp | NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDown |
                           NSEventMaskRightMouseUp | NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDown | NSEventMaskOtherMouseUp |
                           NSEventMaskOtherMouseDragged;
  [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                        handler:^NSEvent*(NSEvent* e) {
                                          SSApp* s = weak;
                                          if (s)
                                            for (SSWin* w in [s->_windows copy])
                                              if (w.window == e.window) return [w input:e];
                                          return e;
                                        }];
}

- (NSArray<SSWin*>*)windows {
  return _windows;
}

/** Always available, after an update: the agent is this version's from now on. (When the app comes to the front too:
 *  the owner may just have approved an earlier version's login item in System Settings.) */
- (void)renewAgent {
  if (!_signed) return;
  __weak SSApp* weak = self;
  renewLoginItem(^(NSString* why) {
    for (SSWin* w in [weak.windows copy]) [w agentRenewed:why];
  });
}

- (void)applicationDidBecomeActive:(NSNotification*)n {
  [self renewAgent];
}

// The optional login agent owns the menu whenever it runs, so its remote-access controls stay
// reachable. Its activation policy can change after launch. Watch for both changes without polling.
- (void)observeValueForKeyPath:(NSString*)keyPath ofObject:(id)object change:(NSDictionary*)change context:(void*)context {
  if (context != &menuBarObservation) {
    [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
    return;
  }
  if (object == NSWorkspace.sharedWorkspace) {
    for (NSRunningApplication* peer in _menuBarPeers)
      [peer removeObserver:self forKeyPath:@"activationPolicy" context:&menuBarObservation];
    NSMutableArray* peers = [NSMutableArray array];
    for (NSRunningApplication* app in NSWorkspace.sharedWorkspace.runningApplications) {
      if (app.processIdentifier == getpid() || ![app.bundleIdentifier isEqualToString:NSBundle.mainBundle.bundleIdentifier]) continue;
      [app addObserver:self forKeyPath:@"activationPolicy" options:0 context:&menuBarObservation];
      [peers addObject:app];
    }
    _menuBarPeers = peers;
  }
  [self refreshMenuBarItem];
}

- (void)refreshMenuBarItem {
  for (NSRunningApplication* peer in _menuBarPeers) {
    if (peer.terminated) continue;
    // If more than one regular copy is open, only one of them supplies the menu.
    if (peer.activationPolicy == NSApplicationActivationPolicyAccessory ||
        (peer.activationPolicy == NSApplicationActivationPolicyRegular && peer.processIdentifier < getpid())) {
      if (_menuBarItem) [NSStatusBar.systemStatusBar removeStatusItem:_menuBarItem];
      _menuBarItem = nil;
      return;
    }
  }
  if (_menuBarItem) return;
  _menuBarItem = menuBarItem(kAppName);
  NSMenu* menu = [NSMenu new];
  [menu addItemWithTitle:@"Zeylu megnyitása" action:@selector(showMainWindow:) keyEquivalent:@""].target = self;
  [menu addItemWithTitle:@"Új ablak" action:@selector(newMenuBarWindow:) keyEquivalent:@"n"].target = self;
  [menu addItem:NSMenuItem.separatorItem];
  [menu addItemWithTitle:@"Kilépés" action:@selector(terminate:) keyEquivalent:@"q"].target = NSApp;
  _menuBarItem.menu = menu;
}

- (void)showMainWindow:(id)sender {
  [NSApp activateIgnoringOtherApps:YES];
  NSWindow* window = [self front].window;
  if (!window) return [self newWindowFrom:nil watch:NO];
  if (window.miniaturized) [window deminiaturize:sender];
  [window makeKeyAndOrderFront:sender];
}

- (void)newMenuBarWindow:(id)sender {
  [NSApp activateIgnoringOtherApps:YES];
  [self newWindow:sender];
}

/** The first window – and back into the rooms the app was in when it went away. */
- (void)openWindows {
  _windows = [NSMutableArray array];
  [self makeMenu];
  [self newWindowFrom:nil watch:NO];
  [self restoreRooms:_windows.firstObject];
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(accountChanged) name:kAccountChanged object:nil];
}

/** Signed in (the sign-in kept, or the form): back into the rooms the app was in. */
- (void)accountChanged {
  if (_restored || !gAccount.isObject()) return;
  _restored = true;
  dispatch_async(dispatch_get_main_queue(), ^{ // (once every window knows)
    if (gAccount.isObject()) [self restoreRooms:[self front]];
  });
}

/** The rooms this app was in when it went away – a crash, an update, the Mac restarting, the sharer's
 *  window closed (each kept 10 minutes by the server): back into them, the sharing in `first` (a window
 *  on its home screen), each room watched in a window of its own. Not the ones a window is in; and without
 *  an account only those watched as a guest (the others wait for the sign-in: accountChanged). */
- (void)restoreRooms:(SSWin*)first {
  double now = NSDate.date.timeIntervalSince1970;
  std::vector<SavedRoom> todo;
  for (const SavedRoom& r : savedRooms()) {
    if (now - r.at > kRoomKeepS || r.code.size() < 4) {
      forgetRoom(r.code);
      continue;
    }
    if (!gAccount.isObject() && (r.host || r.code.find('~') == std::string::npos)) continue;
    bool held = otherCopy(r.pid);
    for (SSWin* w in _windows) held = held || [w holds:r.code];
    if (!held) todo.push_back(r);
  }
  std::stable_sort(todo.begin(), todo.end(), [](const SavedRoom& a, const SavedRoom& b) { return a.host > b.host; });
  bool shared = false;
  for (SSWin* w in _windows) shared = shared || [w sharing];
  for (const SavedRoom& r : todo) {
    if (r.host && shared) { // (one sharing at a time)
      forgetRoom(r.code);
      continue;
    }
    shared = shared || r.host;
    SSWin* w = first && ![first busy] ? first : nil;
    first = nil;
    if (!w) {
      [self newWindowFrom:[self front] watch:YES];
      w = _windows.lastObject;
    }
    [w restore:r];
  }
}

/** Another window – to watch one more room: any number at once, each on its own. */
- (void)newWindowFrom:(SSWin*)from watch:(BOOL)watch {
  SSWin* w = [[SSWin alloc] initFrom:from watch:watch];
  [_windows addObject:w];
  if (_updateVersion) [w showUpdate:_updateVersion];
}

/** Fájl → Új ablak (⌘N), the Dock's menu. */
- (void)newWindow:(id)sender {
  [self newWindowFrom:[self front] watch:YES];
}

/** The desktop of one of the account's computers: in the window that has it, in one that is free, or in a new one. */
- (void)openDesktop:(const std::string&)computer {
  SSWin* free = nil;
  for (SSWin* w in _windows) {
    if ([w computer] == computer) return [w.window makeKeyAndOrderFront:nil];
    if (!free && ![w busy]) free = w;
  }
  if (!free) {
    [self newWindowFrom:[self front] watch:YES];
    free = _windows.lastObject;
  }
  [free.window makeKeyAndOrderFront:nil];
  [free openDesktop:computer];
}

- (void)windowClosed:(SSWin*)w {
  // (once its close has finished: the window's object goes with it)
  dispatch_async(dispatch_get_main_queue(), ^{
    [self->_windows removeObject:w];
  });
}

- (SSWin*)front {
  for (SSWin* w in _windows)
    if (w.window.isKeyWindow) return w;
  for (SSWin* w in _windows)
    if (w.window.isMainWindow) return w;
  return _windows.lastObject;
}

- (NSMenu*)applicationDockMenu:(NSApplication*)sender {
  NSMenu* m = [NSMenu new];
  [m addItemWithTitle:@"Új ablak" action:@selector(newWindow:) keyEquivalent:@""].target = self;
  return m;
}

- (BOOL)applicationShouldHandleReopen:(NSApplication*)a hasVisibleWindows:(BOOL)visible {
  if (!_windows.count) [self newWindowFrom:nil watch:NO];
  [self restoreRooms:nil]; // (started again while it runs: the sharing whose window was closed)
  return YES;
}

/** Not yet signed with this Mac's own identity (a new install, or an update the old way), or its agent's starter
 *  is not as it was built: before anything is asked, the app signs itself and starts again – a second. Tried once
 *  per build. */
- (BOOL)signLocallyFirst {
  if (kTestBuild) return NO; // (it stays as it was built, and the released app's signing is left alone)
  NSString* app = NSBundle.mainBundle.bundlePath;
  NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
  NSString* build = [NSString stringWithFormat:@"%s-%s", SS_VERSION, SS_BUILD];
  if (notInstalled() || [[ud stringForKey:@"signTried"] isEqualToString:build]) return NO;
  if (![NSFileManager.defaultManager isWritableFileAtPath:app.stringByDeletingLastPathComponent] || (signedLocally() && starterAsBuilt())) return NO;
  [ud setObject:build forKey:@"signTried"];
  [ud synchronize];
  if (!swapAfterQuit(nil)) return NO;
  [NSApp terminate:nil];
  return YES;
}

/** (a test build) Another server: another account too, so the app starts anew with it. */
- (void)askServer {
  if (!_windows.count) [self newWindowFrom:nil watch:NO];
  SSWin* front = [self front];
  [front.window makeKeyAndOrderFront:nil];
  [front askFor:@"Melyik kiszolgálóhoz csatlakozzon?"
              text:[NSString stringWithFormat:@"Most: %@\n\nA saját tesztkiszolgálód címe kell, például 192.168.1.20:8080. Ott másik fiókod van, ezért a tesztváltozat újraindul, és be kell lépned.",
                                              S(serverToUse())]
       placeholder:@"127.0.0.1:8080"
            secret:NO
                ok:@"Átállítás"
            action:^(NSString* typed) {
              const std::string to = serverAddress(U(typed));
              if (to.empty()) {
                [front ask:@"Ez nem egy kiszolgáló címe" text:@"Így add meg: gépnév vagy IP-cím, utána kettőspont és a port. Például 192.168.1.20:8080." ok:@"OK" cancel:nil danger:NO action:nil];
                return;
              }
              if (to == serverToUse()) return;
              unsetenv("SS_SERVER");
              [NSUserDefaults.standardUserDefaults setObject:S(to) forKey:@"server"];
              [NSUserDefaults.standardUserDefaults synchronize];
              for (NSString* kept in @[ @"account-token", @"agent-room" ]) savePassword(@"", nil, kept);
              NSWorkspaceOpenConfiguration* c = [NSWorkspaceOpenConfiguration configuration];
              c.createsNewApplicationInstance = YES;
              [NSWorkspace.sharedWorkspace openApplicationAtURL:NSBundle.mainBundle.bundleURL configuration:c completionHandler:^(NSRunningApplication*, NSError* e) {
                if (e) NSLog(@"the test build did not start again: %@", e.localizedDescription);
                dispatch_async(dispatch_get_main_queue(), ^{ [NSApp terminate:nil]; });
              }];
            }
         otherwise:nil];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)a {
  return YES;
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)a {
  return YES;
}

/** ⌘Q while sharing: the room stays (as when its window closes) – said first. The Mac shutting down,
 *  restarting, logging out: every room stays, the app goes back into them when it starts again. */
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)a {
  if (_keepRooms || systemQuit()) {
    _keepRooms = true;
    return NSTerminateNow;
  }
  SSWin *sharing = nil, *copying = nil;
  for (SSWin* w in _windows) {
    if ([w sharing]) sharing = w;
    if ([w filesRunning]) copying = w;
  }
  if (!sharing && copying) {
    [copying.window makeKeyAndOrderFront:nil];
    [copying leaving:@"Kilépsz?" ok:@"Kilépés" action:^{ [NSApp replyToApplicationShouldTerminate:YES]; } otherwise:^{ [NSApp replyToApplicationShouldTerminate:NO]; }];
    return NSTerminateLater;
  }
  if (!sharing) return NSTerminateNow;
  [sharing.window makeKeyAndOrderFront:nil];
  [sharing ask:@"Kilépsz?" text:kKeptText ok:@"Kilépés" cancel:@"Mégse" danger:NO
      action:^{ [NSApp replyToApplicationShouldTerminate:YES]; }
      otherwise:^{ [NSApp replyToApplicationShouldTerminate:NO]; }];
  return NSTerminateLater;
}

- (void)applicationWillTerminate:(NSNotification*)n {
  if (_menuBarPeers) [NSWorkspace.sharedWorkspace removeObserver:self forKeyPath:@"runningApplications" context:&menuBarObservation];
  for (NSRunningApplication* peer in _menuBarPeers)
    [peer removeObserver:self forKeyPath:@"activationPolicy" context:&menuBarObservation];
  if (_menuBarItem) [NSStatusBar.systemStatusBar removeStatusItem:_menuBarItem];
  for (SSWin* w in [_windows copy]) [w goAway:_keepRooms];
  gStarts = nil;
  gExchange.reset(); // (what is on its way is written down; it goes on in the next connection)
}

- (void)makeMenu {
  NSMenu* bar = [NSMenu new];
  NSMenuItem* appItem = [NSMenuItem new];
  [bar addItem:appItem];
  NSMenu* app = [NSMenu new];
  [app addItemWithTitle:SS_PICK(@"A Zeylu névjegye", @"A Zeylu Teszt névjegye") action:@selector(showAbout) keyEquivalent:@""];
  if (kTestBuild) [app addItemWithTitle:@"Tesztkiszolgáló…" action:@selector(askServer) keyEquivalent:@""];
  else [app addItemWithTitle:@"Frissítések keresése…" action:@selector(checkUpdatesNow) keyEquivalent:@""];
  [app addItem:[NSMenuItem separatorItem]];
  [app addItemWithTitle:@"A Zeylu elrejtése" action:@selector(hide:) keyEquivalent:@"h"];
  [app addItemWithTitle:@"A többi elrejtése" action:@selector(hideOtherApplications:) keyEquivalent:@"h"].keyEquivalentModifierMask =
      NSEventModifierFlagCommand | NSEventModifierFlagOption;
  [app addItemWithTitle:@"Az összes megjelenítése" action:@selector(unhideAllApplications:) keyEquivalent:@""];
  [app addItem:[NSMenuItem separatorItem]];
  [app addItemWithTitle:@"Kilépés a Zeyluból" action:@selector(terminate:) keyEquivalent:@"q"];
  appItem.submenu = app;
  NSMenuItem* fileItem = [NSMenuItem new];
  [bar addItem:fileItem];
  NSMenu* file = [[NSMenu alloc] initWithTitle:@"Fájl"];
  [file addItemWithTitle:@"Új ablak" action:@selector(newWindow:) keyEquivalent:@"n"].target = self;
  [file addItemWithTitle:@"Ablak bezárása" action:@selector(performClose:) keyEquivalent:@"w"];
  fileItem.submenu = file;
  NSMenuItem* editItem = [NSMenuItem new];
  [bar addItem:editItem];
  NSMenu* edit = [[NSMenu alloc] initWithTitle:@"Szerkesztés"];
  [edit addItemWithTitle:@"Visszavonás" action:@selector(undo:) keyEquivalent:@"z"];
  [edit addItemWithTitle:@"Ismét" action:@selector(redo:) keyEquivalent:@"Z"];
  [edit addItem:[NSMenuItem separatorItem]];
  [edit addItemWithTitle:@"Kivágás" action:@selector(cut:) keyEquivalent:@"x"];
  [edit addItemWithTitle:@"Másolás" action:@selector(copy:) keyEquivalent:@"c"];
  [edit addItemWithTitle:@"Beillesztés" action:@selector(paste:) keyEquivalent:@"v"];
  [edit addItemWithTitle:@"Az összes kijelölése" action:@selector(selectAll:) keyEquivalent:@"a"];
  editItem.submenu = edit;
  NSMenuItem* viewItem = [NSMenuItem new];
  [bar addItem:viewItem];
  NSMenu* view = [[NSMenu alloc] initWithTitle:@"Nézet"];
  [view addItemWithTitle:@"Kezelőpult" action:@selector(togglePanel:) keyEquivalent:@"k"]; // (the window in front's)
  [view addItemWithTitle:@"Fájlok a két gép között" action:@selector(showFiles:) keyEquivalent:@"j"];
  [view addItemWithTitle:@"Teljes képernyő" action:@selector(toggleFullScreen:) keyEquivalent:@"f"].keyEquivalentModifierMask =
      NSEventModifierFlagCommand | NSEventModifierFlagControl;
  viewItem.submenu = view;
  NSMenuItem* windowItem = [NSMenuItem new];
  [bar addItem:windowItem];
  NSMenu* window = [[NSMenu alloc] initWithTitle:@"Ablak"];
  [window addItemWithTitle:@"Kis méret" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
  [window addItemWithTitle:@"Nagyítás" action:@selector(performZoom:) keyEquivalent:@""];
  windowItem.submenu = window;
  NSApp.mainMenu = bar;
  NSApp.windowsMenu = window;
}

/* ---- the standard About panel: icon, name, version (build), copyright – as every Mac app's */

- (void)showAbout {
  NSMutableParagraphStyle* centred = [NSMutableParagraphStyle new];
  centred.alignment = NSTextAlignmentCenter;
  NSDictionary* small = @{
    NSFontAttributeName : [NSFont systemFontOfSize:11],
    NSForegroundColorAttributeName : NSColor.secondaryLabelColor,
    NSParagraphStyleAttributeName : centred
  };
  NSMutableAttributedString* credits = [NSMutableAttributedString new];
  NSMutableDictionary* link = [small mutableCopy];
  link[NSLinkAttributeName] = [NSURL URLWithString:kTestBuild ? S(serverToUse()) : kSite];
  [credits appendAttributedString:[[NSAttributedString alloc] initWithString:kTestBuild ? S(serverToUse()) : @"mozizas.hu" attributes:link]];
  if (kTestBuild)
    [credits appendAttributedString:[[NSAttributedString alloc] initWithString:[NSString stringWithFormat:@"\nTesztváltozat – nem frissíti magát\nForrás: %@", *kSource ? S(kSource) : @"nincs megadva"] attributes:small]];
  [NSApp orderFrontStandardAboutPanelWithOptions:@{
    NSAboutPanelOptionApplicationName : kAppName,
    NSAboutPanelOptionApplicationVersion : @SS_VERSION,
    NSAboutPanelOptionVersion : @SS_BUILD,
    NSAboutPanelOptionCredits : credits
  }];
  [NSApp activateIgnoringOtherApps:YES];
}

/* ---- updates: native-latest.json → the zip → the app replaced, started again */

static bool answered(NSURLResponse* r) {
  return [r isKindOfClass:NSHTTPURLResponse.class] && ((NSHTTPURLResponse*)r).statusCode == 200;
}

- (void)checkUpdatesLater {
  if (kTestBuild) return; // (the updates are the released app's)
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
    [self checkUpdates:NO];
  });
  __weak SSApp* weak = self;
  [NSTimer scheduledTimerWithTimeInterval:3 * 3600 repeats:YES block:^(NSTimer*) { [weak checkUpdates:NO]; }];
}

- (void)checkUpdatesNow {
  [self checkUpdates:YES];
}

- (void)checkUpdates:(BOOL)asked {
  if (_checking || kTestBuild) return;
  _checking = true;
  NSURL* url = [NSURL URLWithString:[kFeed stringByAppendingString:@"/native-latest.json"]];
  NSURLRequest* req = [NSURLRequest requestWithURL:url cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:20];
  [[NSURLSession.sharedSession dataTaskWithRequest:req
                                 completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                                   const bool came = data && !error && answered(response);
                                   const feed::Update found = came ? feed::read(std::string(static_cast<const char*>(data.bytes), data.length), "mac", SS_VERSION) : feed::Update{};
                                   dispatch_async(dispatch_get_main_queue(), ^{
                                     [self updateChecked:found asked:asked];
                                   });
                                 }] resume];
}

- (void)updateChecked:(const feed::Update&)found asked:(BOOL)asked {
  _checking = false;
  NSString* version = found.state == feed::State::Available ? S(found.version) : nil;
  if (version) {
    _updateVersion = version;
    _update = found;
    for (SSWin* w in _windows) [w showUpdate:version];
  }
  if (!asked) return;
  __weak SSApp* weak = self;
  SSWin* front = [self front];
  if (version)
    [front ask:[NSString stringWithFormat:@"Elérhető a Zeylu %@", version]
         text:[NSString stringWithFormat:@"A telepített verzió: %@. A frissítés letöltődik, majd a Zeylu újraindul.", @SS_VERSION]
           ok:@"Frissítés"
       cancel:@"Később"
       danger:NO
       action:^{
         [weak installUpdate];
       }];
  else if (found.state == feed::State::Unknown)
    [front ask:@"Nem sikerült ellenőrizni" text:@"Nem érem el a frissítéseket, ezért nem tudom, van-e újabb verzió. Nézd meg az internetkapcsolatot, és próbáld újra." ok:@"Újra" cancel:@"Később" danger:NO action:^{
      [weak checkUpdates:YES];
    }];
  else
    [front ask:@"Ez a legújabb verzió" text:[NSString stringWithFormat:@"A Zeylu %@ a legfrissebb.", @SS_VERSION] ok:@"OK" cancel:nil danger:NO action:nil];
}

/** The update did not go in: said, with another try. */
- (void)updateFailed:(NSString*)why again:(SEL)again {
  for (SSWin* w in _windows) [w updateBusy:NO failed:YES];
  __weak SSApp* weak = self;
  [[self front] ask:@"A frissítés nem sikerült" text:why ok:@"Újra" cancel:@"Később" danger:NO action:^{
    if (SSApp* app = weak) [NSApp sendAction:again to:app from:nil];
  }];
}

- (void)installUpdate {
  if (_update.file.empty()) return;
  // the app starts again: what the other windows show ends too – asked first
  int busy = 0;
  for (SSWin* w in _windows) busy += [w busy] ? 1 : 0;
  if (busy > ([[self front] busy] ? 1 : 0)) {
    __weak SSApp* weak = self;
    [[self front] ask:@"Frissítés"
                 text:@"A frissítéshez a Zeylu újraindul: a többi ablakban futó nézés vagy megosztás is véget ér."
                   ok:@"Frissítés"
               cancel:@"Mégse"
               danger:NO
               action:^{
                 [weak downloadUpdate];
               }];
    return;
  }
  [self downloadUpdate];
}

- (void)downloadUpdate {
  if (_update.file.empty()) return;
  const std::string sum = _update.sha256;
  for (SSWin* w in _windows) [w updateBusy:YES failed:NO];
  NSURL* url = [NSURL URLWithString:[NSString stringWithFormat:@"%@/%@", kFeed, S(_update.file)]];
  [[NSURLSession.sharedSession downloadTaskWithURL:url
                                  completionHandler:^(NSURL* location, NSURLResponse* response, NSError* error) {
                                    NSString* dir = [NSTemporaryDirectory() stringByAppendingPathComponent:@"ScreenShareUpdate"];
                                    [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
                                    [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
                                    NSString* zip = [dir stringByAppendingPathComponent:@"update.zip"];
                                    bool ok = location && !error && answered(response) && [NSFileManager.defaultManager moveItemAtPath:location.path toPath:zip error:nil];
                                    if (ok) {
                                      NSData* came = [NSData dataWithContentsOfFile:zip options:NSDataReadingMappedIfSafe error:nil];
                                      ok = came && feed::arrived(static_cast<const uint8_t*>(came.bytes), came.length, sum);
                                    }
                                    if (ok) {
                                      NSTask* unzip = [NSTask launchedTaskWithLaunchPath:@"/usr/bin/ditto" arguments:@[ @"-x", @"-k", zip, dir ]];
                                      [unzip waitUntilExit];
                                      ok = unzip.terminationStatus == 0;
                                    }
                                    NSString* fresh = [dir stringByAppendingPathComponent:@"Screen Share.app"];
                                    ok = ok && [NSFileManager.defaultManager fileExistsAtPath:fresh];
                                    dispatch_async(dispatch_get_main_queue(), ^{
                                      if (!ok) return [self updateFailed:@"Az új verzió nem töltődött le hibátlanul. A mostani verzió változatlanul működik." again:@selector(downloadUpdate)];
                                      // after we quit: the new app (signed with this Mac's identity) in place of this one, then start it
                                      self->_keepRooms = true; // (the new version goes back into the rooms)
                                      if (swapAfterQuit(fresh)) return [NSApp terminate:nil];
                                      self->_keepRooms = false;
                                      [self updateFailed:@"Az új verziót nem tudtam előkészíteni. A mostani verzió változatlanul működik." again:@selector(downloadUpdate)];
                                    });
                                  }] resume];
}

@end


/* ------------------------------------------------ smoke tests (CI): the real pipeline, no UI */

static int smoke(NSArray<NSString*>* args) {
  std::string mode = U(args[1]), server = U(args[2]), secret = U(args[3]);
  int seconds = args[4].intValue;
  FILE* log = fopen(args[5].fileSystemRepresentation, "w");
  auto line = [log](const std::string& s) {
    fprintf(log, "%s\n", s.c_str());
    fflush(log);
  };
  EngineConfig cfg;
  cfg.server = server;
  cfg.webSocket = openMacWebSocket;
  cfg.hevcDecode = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC);
  cfg.opusDecode = true; // (libopus is built in: gaming sessions' sound)
  cfg.forceTcp = getenv("SS_FORCE_TCP") != nullptr; // (CI: the WebSocket path, as to a browser)
  EngineCallbacks cb;
  cb.event = [&](const Json& e) {
    if (e["type"].str() == "hosted") line("CODE " + e["code"].str());
    if (e["type"].str() != "viewers") line("EVENT " + e.dump());
  };
  Json result = Json::object();
  auto runFor = [&](double s) {
    NSDate* until = [NSDate dateWithTimeIntervalSinceNow:s];
    while ([until timeIntervalSinceNow] > 0) [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
  };
  if (mode == "--smoke-host") {
    const bool lossless = getenv("SS_LOSSLESS") != nullptr; // (CI: the lossless picture)
    cfg.losslessVideo = lossless; cfg.hardware = false; cfg.encoderName = lossless ? "SLP1 · BGRA8 sRGB SDR" : "VideoToolbox HEVC Main / NV12";
    MacHost* hostPtr = nullptr;
    cb.streaming = [&](bool on) { if (hostPtr) hostPtr->setStreaming(on); };
    cb.keyframe = [&] { if (hostPtr) hostPtr->keyframe(); };
    cb.bitrate = [&](double bps) { if (hostPtr) hostPtr->setBitrate(bps); };
    Engine engine(cfg, cb);
    MacHost host(engine);
    hostPtr = &host;
    MacHost::Options o;
    o.fps = 30;
    o.lossless = lossless;
    host.start(o);
    engine.host(secret);
    runFor(seconds);
    MacHost::Info i = host.info();
    result.set("encoder", i.encoder).set("width", i.width).set("height", i.height).set("fps", i.fps).set("error", i.error).set("audio", i.audioLayout);
    result.set("audioBuffers", i.audioBuffers).set("audioPackets", i.audioPackets).set("audioNote", i.audioNote);
    result.set("sound", sound::nameOf(i.sound.state)).set("audioError", i.sound.why ? sound::sourceText(i.sound.why, true) : "");
    host.stop();
    hostPtr = nullptr;
  } else {
    // SS_VIEWERS=n: n viewers at once in this one process, as n windows of the app watch
    int n = 1;
    if (const char* e = getenv("SS_VIEWERS")) n = std::max(1, std::min(16, atoi(e)));
    struct Viewer {
      std::unique_ptr<MacPlayer> player;
      std::unique_ptr<MacAudioOut> audio;
      std::unique_ptr<Engine> engine;
      std::atomic<int> frames{0}, sounds{0};
      double best = 0;
      MacPlayer::Stats st;
      std::mutex mu; // what the engine told, on its own thread
      sound::Here heard;
      SoundWatch watch;
    };
    std::vector<std::unique_ptr<Viewer>> viewers;
    for (int k = 0; k < n; k++) {
      auto v = std::make_unique<Viewer>();
      v->player.reset(new MacPlayer([CALayer layer]));
      v->audio.reset(new MacAudioOut());
      Viewer* vp = v.get();
      EngineCallbacks each = cb;
      each.media = [vp](const MediaMeta& m, const uint8_t* d, size_t len) {
        if (m.stream == 0) {
          vp->frames++;
          vp->player->push(d, len, m.key, m.capture);
        } else {
          vp->sounds++;
          vp->audio->push(m.sub, d, len, m.ts);
        }
      };
      each.event = [vp, said = cb.event](const Json& e) {
        {
          std::lock_guard<std::mutex> l(vp->mu);
          if (e["type"].str() == "view-link") vp->heard.since = e["up"].b(false) ? sound::nowMs() : 0;
          if (e["type"].str() == "sound") vp->heard.source = sound::sourceFrom(e);
        }
        if (said) said(e);
      };
      v->engine.reset(new Engine(cfg, each));
      Engine* engine = v->engine.get();
      v->player->clockOffset = [engine] { return engine->clockOffset(); };
      v->player->needKeyframe = [engine] { engine->requestKeyframe(); };
      engine->join(secret);
      viewers.push_back(std::move(v));
    }
    for (int t = 0; t < seconds * 10; t++) {
      runFor(0.1);
      for (auto& v : viewers) {
        v->st = v->player->stats();
        v->best = std::max(v->best, v->st.fps);
        std::lock_guard<std::mutex> l(v->mu);
        v->heard.flow = v->audio->flow();
        v->heard.output = v->audio->output();
        v->watch.look(v->heard, sound::nowMs());
      }
    }
    std::vector<ShownPace::Summary> paces;
    for (auto& v : viewers) paces.push_back(v->player->pace());
    for (auto& v : viewers) v->player->detach();
    const Viewer& f = *viewers[0];
    result.set("received", f.frames.load()).set("audioPackets", f.sounds.load()).set("shownFps", f.best).set("width", f.st.width).set("height", f.st.height).set("latencyMs", f.st.latencyMs);
    result.set("metal", f.st.metal).set("latency95Ms", f.st.latency95Ms).set("latency99Ms", f.st.latency99Ms)
          .set("dropped", double(f.st.dropped)).set("rejected", double(f.st.rejected));
    // all of the run, not its best second; and whether the sound was heard, not only received
    result.set("displayed", double(f.st.displayed)).set("pace", toJson(paces[0])).set("sound", f.watch.result());
    if (n > 1) {
      Json each = Json::array();
      int fewest = INT_MAX;
      double slowest = 1e9;
      for (size_t k = 0; k < viewers.size(); k++) {
        const auto& v = viewers[k];
        each.push(Json::object().set("received", v->frames.load()).set("shownFps", v->best).set("latencyMs", v->st.latencyMs)
                      .set("pace", toJson(paces[k])).set("sound", v->watch.result()["state"]));
        fewest = std::min(fewest, v->frames.load());
        slowest = std::min(slowest, v->best);
      }
      result.set("viewers", each).set("fewestReceived", fewest).set("slowestFps", slowest);
    }
    for (auto& v : viewers) v->engine.reset(); // (before their players)
  }
  line("RESULT " + result.dump());
  fclose(log);
  return 0;
}

/** --ui-chat <server> <code> <png> <log> (CI): a window of the app watches a room and says something in
 *  its chat – it has to come back as ours, and the sharer's answer has to show there; the chat panel is
 *  saved. Each step goes to the log as it happens (a crash shows where). */
static FILE* gChatLog = nullptr;

static void chatLog(NSString* text) {
  if (!gChatLog) return;
  fprintf(gChatLog, "%s\n", text.UTF8String);
  fflush(gChatLog);
}

static int uiChat(NSArray<NSString*>* args) {
  // (args: the app, --ui-chat, then the server, the room, the picture's and the log's paths)
  NSString *server = args[2], *code = args[3], *png = args[4];
  gChatLog = fopen(args[5].fileSystemRepresentation, "w");
  NSSetUncaughtExceptionHandler([](NSException* e) { chatLog([NSString stringWithFormat:@"EXCEPTION %@: %@\n%@", e.name, e.reason, e.callStackSymbols]); });
  NSApplication* app = NSApplication.sharedApplication;
  app.activationPolicy = NSApplicationActivationPolicyRegular;
  [app finishLaunching];
  auto runFor = [](double s) {
    NSDate* until = [NSDate dateWithTimeIntervalSinceNow:s];
    while ([until timeIntervalSinceNow] > 0) [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  };
  chatLog(@"window");
  SSWin* w = [[SSWin alloc] initFrom:nil watch:YES];
  chatLog([NSString stringWithFormat:@"watching %@ on %@", code, server]);
  [w testWatch:U(code) server:U(server)];
  double started = nowMs();
  for (int i = 0; i < 300 && ![w chatReady]; i++) runFor(0.05);
  chatLog([NSString stringWithFormat:@"in the room: %s after %.1f s; the chat shows: %@", [w chatReady] ? "yes" : "no", (nowMs() - started) / 1000, [w chatShown]]);
  runFor(1);
  NSString* said = @"Szia a Mac appból! 👋";
  [w testSay:said];
  chatLog(@"said");
  bool came = false, answered = false;
  for (int i = 0; i < 100 && !(came && answered); i++) {
    runFor(0.1);
    NSString* shown = [w chatShown];
    came = [shown containsString:said];
    answered = [shown containsString:@"Szia, "]; // (the sharer answers everyone: "Szia, <name>!")
  }
  chatLog([NSString stringWithFormat:@"RESULT {\"came\":%s,\"answered\":%s}\n%@", came ? "true" : "false", answered ? "true" : "false", [w chatShown]]);
  runFor(0.5);
  @try {
    NSView* v = [w chatPanel];
    NSBitmapImageRep* rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:png atomically:YES];
    chatLog(@"saved");
  } @catch (NSException* e) {
    chatLog([NSString stringWithFormat:@"not saved: %@", e.reason]);
  }
  [w leave];
  chatLog(@"end");
  fclose(gChatLog);
  gChatLog = nullptr;
  return came && answered ? 0 : 1;
}

/** --ui-restore <seconds> <log> (CI): the app's windows as when it starts – back into the rooms its
 *  settings keep (the test put them there) – then what each window shows, and what the settings keep. */
static int uiRestore(NSArray<NSString*>* args) {
  double seconds = args[2].doubleValue;
  FILE* log = fopen(args[3].fileSystemRepresentation, "w");
  if (!log) return 1;
  NSApplication* app = NSApplication.sharedApplication;
  app.activationPolicy = NSApplicationActivationPolicyRegular;
  [app finishLaunching];
  SSApp* delegate = [SSApp new];
  app.delegate = delegate; // (after finishLaunching: no signing, no update check)
  [delegate openWindows];
  NSDate* until = [NSDate dateWithTimeIntervalSinceNow:seconds];
  while ([until timeIntervalSinceNow] > 0) [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  for (SSWin* w in delegate.windows) fprintf(log, "WINDOW %s\n", [w describe].c_str());
  NSDictionary* rooms = [NSUserDefaults.standardUserDefaults dictionaryForKey:@"rooms"] ?: @{};
  NSData* json = [NSJSONSerialization dataWithJSONObject:rooms options:0 error:nil];
  fprintf(log, "ROOMS %s\nPID %d\n", json ? [[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding].UTF8String : "{}", getpid());
  for (SSWin* w in delegate.windows) [w leave];
  fclose(log);
  return 0;
}

/** (CI) This process's TCP connections to `port` – a socket is one of its files – and whether Nagle's
 *  algorithm is off on them: [{nodelay}], empty when none is found (the system holds the socket). */
static Json tcpTo(int port) {
  Json out = Json::array();
  for (int fd = 0; fd < 4096; fd++) {
    int type = 0;
    socklen_t len = sizeof type;
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) != 0 || type != SOCK_STREAM) continue;
    sockaddr_storage sa{};
    socklen_t sl = sizeof sa;
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&sa), &sl) != 0) continue;
    int p = sa.ss_family == AF_INET ? ntohs(reinterpret_cast<sockaddr_in*>(&sa)->sin_port) : sa.ss_family == AF_INET6 ? ntohs(reinterpret_cast<sockaddr_in6*>(&sa)->sin6_port) : -1;
    if (p != port) continue;
    int v = 0;
    socklen_t vl = sizeof v;
    getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &v, &vl);
    out.push(Json::object().set("nodelay", v != 0));
  }
  return out;
}

/* ------------------------------------------------ always available (--agent): the menu-bar agent */

// launchd starts it at login (the login item, turned on in the profile) – or CI with --smoke-agent. It keeps this
// Mac among the account's computers as a permanent remote-desktop room that only the account's own devices may enter
// (no sharing password: the account's sign-in is the credential; the server lets in no one else). The engine
// reconnects by itself and takes the same room back. As in every remote-desktop room, only devices paired with this
// Mac get anything (the owner pairs one from the menu: the room's link and a yes here, with the code both show).
// It is always shown in the menu bar, with how it stands.

static std::mutex gAgentPairedMu;
static const NSInteger kFilesTag = 700; // (the menu's lines about files that are on their way)

@interface SSAgent : NSObject <NSApplicationDelegate, NSMenuDelegate>
- (instancetype)initSmoke:(NSArray<NSString*>*)args;
@property(nonatomic) int exitCode;
@end

@implementation SSAgent {
  bool _smoke;
  std::string _server, _token, _smokeRoom, _code, _link;
  std::string _refused; // the sign-in the server did not take: not tried again (a new one is, as soon as the app has it)
  std::shared_ptr<std::map<std::string, std::string>> _smokePaired; // (CI: the paired devices, in memory only)
  FILE* _log;
  NSStatusItem* _item;
  NSMenuItem *_stateItem, *_screenItem, *_axItem, *_loginItem, *_unattendedItem, *_takeBackItem, *_dismissItem, *_waitingItem;
  std::unique_ptr<Engine> _engine;
  std::shared_ptr<MacInjector> _injector; // (the engine's thread applies the controlling device's input with it)
  std::string _controller;                // who controls this Mac now (the viewer's id), "" if nobody
  Json _viewers;                          // (their names, and their devices')
  Json _account;                          // the account's devices, as this sharing hears of them
  NSString* _controllerName;
  std::unique_ptr<MacHost> _host;
  std::vector<MacDisplay> _screens;       // this Mac's displays: who controls it may choose from them …
  size_t _screen;                         // … and the one that is shared
  int _session;
  bool _locked, _signedOut, _connected;
  bool _opening; // (the app itself, started by this agent, is about to run)
  NSString* _state;
  NSTimer* _tokenTimer;
  NSAlert* _pairAlert; // the pairing question while it can be answered …
  std::string _pairId; // … and the request it is about
  NSAlert* _controlAlert; // the question about control, the same way
  std::string _controlId, _controlPrompt;
  std::shared_ptr<Exchange> _exchange; // files, for the devices that come in: in the folders the owner chose, while that is on – and the clipboard
  Json _moving;                        // what they do with them now (exchange.h: host)
  NSString* _clipWith;                 // whose clipboard is this Mac's now; nil: nobody's
  NSMenuItem *_clipItem, *_clipOff;
  std::string _smokeFiles;             // (CI: the folder that may be used)
}

- (instancetype)initSmoke:(NSArray<NSString*>*)args {
  if (!(self = [super init])) return nil;
  _server = serverToUse();
  if (args) { // --smoke-agent <server> <token file> <seconds> <log>
    _smoke = true;
    _server = U(args[2]);
    NSString* t = [NSString stringWithContentsOfFile:args[3] encoding:NSUTF8StringEncoding error:nil] ?: @"";
    _token = U([t stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
    _log = fopen(args[5].fileSystemRepresentation, "w");
    _smokePaired = std::make_shared<std::map<std::string, std::string>>();
    if (args.count > 6) _smokeFiles = U(args[6]); // … [a folder for files]
  }
  _state = @"Indul…";
  return self;
}

- (void)log:(const std::string&)s {
  if (!_log) return;
  fprintf(_log, "%s\n", s.c_str());
  fflush(_log);
}

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  _item = menuBarItem(SS_PICK(@"Zeylu – állandó elérés", @"Zeylu Teszt – állandó elérés"));
  NSMenu* menu = [NSMenu new];
  menu.delegate = self;
  menu.autoenablesItems = NO;
  _stateItem = [menu addItemWithTitle:@"" action:nil keyEquivalent:@""];
  _stateItem.enabled = NO;
  _takeBackItem = [menu addItemWithTitle:@"Irányítás visszavétele" action:@selector(takeBack) keyEquivalent:@""];
  _takeBackItem.target = self;
  _takeBackItem.hidden = YES;
  _dismissItem = [menu addItemWithTitle:@"Kapcsolat bontása" action:@selector(dismiss) keyEquivalent:@""];
  _dismissItem.target = self;
  _dismissItem.hidden = YES;
  _clipItem = [menu addItemWithTitle:@"" action:nil keyEquivalent:@""];
  _clipItem.enabled = NO;
  _clipOff = [menu addItemWithTitle:S(clipwords::kStopSharing) action:@selector(stopClipboard) keyEquivalent:@""];
  _clipOff.target = self;
  _clipOff.indentationLevel = 1;
  _clipItem.hidden = _clipOff.hidden = YES;
  _waitingItem = [menu addItemWithTitle:@"" action:@selector(openApp) keyEquivalent:@""];
  _waitingItem.target = self;
  _waitingItem.hidden = YES;
  [menu addItem:NSMenuItem.separatorItem];
  _screenItem = [menu addItemWithTitle:@"" action:@selector(openScreenPermission) keyEquivalent:@""];
  _screenItem.target = self;
  _axItem = [menu addItemWithTitle:@"" action:@selector(openAccessibility) keyEquivalent:@""];
  _axItem.target = self;
  [menu addItem:NSMenuItem.separatorItem];
  NSMenuItem* pair = [menu addItemWithTitle:@"Eszköz párosítása…" action:@selector(pairDevice) keyEquivalent:@""];
  pair.target = self;
  NSMenuItem* forget = [menu addItemWithTitle:@"Párosított eszközök törlése…" action:@selector(forgetDevices) keyEquivalent:@""];
  forget.target = self;
  _unattendedItem = [menu addItemWithTitle:@"Az eszközeim kérdés nélkül irányíthatják" action:@selector(toggleUnattended) keyEquivalent:@""];
  _unattendedItem.target = self;
  [menu addItem:NSMenuItem.separatorItem];
  NSMenuItem* open = [menu addItemWithTitle:@"Zeylu megnyitása" action:@selector(openApp) keyEquivalent:@""];
  open.target = self;
  _loginItem = [menu addItemWithTitle:@"Állandó elérés kikapcsolása" action:@selector(turnOff) keyEquivalent:@""];
  _loginItem.target = self;
  NSMenuItem* quit = [menu addItemWithTitle:@"Kilépés (a következő bejelentkezésig)" action:@selector(quit) keyEquivalent:@""];
  quit.target = self;
  _item.menu = menu;
  [self log:std::string("STATUSITEM ") + (_item.button ? "ok" : "failed")];
  [self log:"DEVICE " + macComputerId()];
  [self log:std::string("PERMISSIONS screen=") + (screenRecordingAllowed() ? "yes" : "no") + " accessibility=" + (accessibilityAllowed() ? "yes" : "no") + " post=" + (MacInjector::blocked().empty() ? "yes" : "no")];
  [self menuNeedsUpdate:menu];

  // the screen locked, or another user at the screen: nobody controls this Mac meanwhile
  NSDistributedNotificationCenter* dc = NSDistributedNotificationCenter.defaultCenter;
  [dc addObserver:self selector:@selector(screenLocked) name:@"com.apple.screenIsLocked" object:nil];
  [dc addObserver:self selector:@selector(screenUnlocked) name:@"com.apple.screenIsUnlocked" object:nil];
  NSNotificationCenter* wc = NSWorkspace.sharedWorkspace.notificationCenter;
  [wc addObserver:self selector:@selector(screenLocked) name:NSWorkspaceSessionDidResignActiveNotification object:nil];
  [wc addObserver:self selector:@selector(screenUnlocked) name:NSWorkspaceSessionDidBecomeActiveNotification object:nil];
  [wc addObserver:self selector:@selector(goingToSleep) name:NSWorkspaceWillSleepNotification object:nil];
  [wc addObserver:self selector:@selector(wokeUp) name:NSWorkspaceDidWakeNotification object:nil];
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(screensChanged) name:NSApplicationDidChangeScreenParametersNotification object:nil];
  // the sign-in in the keychain: signed in again (or out) in the app – taken up within half a minute
  _tokenTimer = [NSTimer scheduledTimerWithTimeInterval:30 target:self selector:@selector(checkToken) userInfo:nil repeats:YES];
  // who comes in and what they may do: set in the app's profile, or in the menu here – and in force at once
  if (!_smoke)
    for (NSString* key in @[ kOwnDevices, kAgentView, kAgentControl, kAgentClip, kAgentFiles, kAgentPlaces, kUnattended, kAgentPaired ]) [NSUserDefaults.standardUserDefaults addObserver:self forKeyPath:key options:0 context:nil];
  if (!_smoke || !_smokeFiles.empty()) {
    __weak SSAgent* weak = self;
    _exchange = makeExchange(false, macClipboard(_smoke ? nil : NSPasteboard.generalPasteboard), ^(const Json& e) { [weak filesEvent:e]; });
    [self tellPlaces];
  }
  [self start];
}

/** Which folders, and which direction; whether the clipboard is shared – in force at once, for what is on its way, too. */
- (void)tellPlaces {
  if (!_exchange) return;
  Json policy = _smoke ? places::policy(true, {places::Place{_smokeFiles, "Próba"}}) : places::policy(agentFilesOn(), agentPlaces());
  _exchange->policy(policy.set("clipboard", _smoke || agentClipOn()));
}

- (void)filesEvent:(const Json&)e {
  if (e["type"].str("") == "clip") {
    if (e["what"].str("") != "with") return;
    _clipWith = e["on"].b(false) ? S(e["name"].str("")) : nil;
    return [self log:_clipWith ? "CLIPBOARD with " + U(_clipWith) : std::string("CLIPBOARD own")];
  }
  if (e["what"].str("") != "host") return;
  const bool was = _moving["list"].size() > 0;
  _moving = e;
  if (was != (_moving["list"].size() > 0)) [self log:std::string("FILES ") + (was ? "end" : "begin")];
  if (_connected) [self setState:[self online]];
}

- (void)stopClipboard {
  [NSUserDefaults.standardUserDefaults setBool:NO forKey:kAgentClip]; // (in force at once; the profile's switch shows it)
  [self settingsChanged];
}

- (void)stopFiles:(NSMenuItem*)item {
  if (_exchange) _exchange->stop(U(item.representedObject));
}

- (void)observeValueForKeyPath:(NSString*)key ofObject:(id)object change:(NSDictionary*)change context:(void*)context {
  __weak SSAgent* weak = self;
  dispatch_async(dispatch_get_main_queue(), ^{ [weak settingsChanged]; }); // (the app's changes come on a thread of their own)
}

/** What the owner allows now. Whoever is here with what was taken back goes at once. */
- (void)settingsChanged {
  if (!_engine) return;
  [self tellPlaces];
  _engine->setUnattended([self unattended]);
  _engine->setViewingAllowed(agentViewOn());
  _engine->setControlAllowed(agentControlOn());
  if (_connected) [self setState:[self online]];
  _engine->setOwnDevices(ownDevicesComeIn());
  _engine->pairedChanged();
}

/** What this Mac still waits for at its owner: the others see it in their lists. */
- (void)tellNeeds {
  if (_engine) _engine->setNeeds(!screenRecordingAllowed() ? "capture" : !MacInjector::blocked().empty() ? "input" : "");
}

- (void)setState:(NSString*)s {
  if (![s isEqualToString:_state]) [self log:"STATE " + U(s)];
  _state = s;
  _item.button.appearsDisabled = !_connected;
  _stateItem.title = s;
}

- (NSString*)online { // (files go on whatever else there is: said beside it)
  return _moving["list"].size() ? [[self onlineAs] stringByAppendingString:@" · fájlmásolás folyik"] : [self onlineAs];
}

- (NSString*)onlineAs {
  if (_host && _host->info().ended) return @"A képernyőrögzítés leállt";
  if (_locked) return @"Elérhető, a képernyő zárolva";
  if (!_controller.empty()) return [NSString stringWithFormat:@"%@ irányítja ezt a Macet", _controllerName ?: @"Egy eszköz"];
  return S(home::lookedAt(_viewers, _smoke || agentViewOn()));
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
  if (_connected && _host && _host->info().ended) [self setState:[self online]];
  _stateItem.title = _state;
  _unattendedItem.state = [self unattended] ? NSControlStateValueOn : NSControlStateValueOff;
  _takeBackItem.hidden = _controller.empty();
  _dismissItem.hidden = _viewers.size() == 0;
  _clipItem.hidden = _clipOff.hidden = !_clipWith;
  _clipItem.title = S(clipwords::sharedWith(U(_clipWith)));
  // what is copied now, each with a way to stop it
  for (NSMenuItem* old in [menu.itemArray copy])
    if (old.action == @selector(stopFiles:) || old.tag == kFilesTag) [menu removeItem:old];
  NSInteger at = [menu indexOfItem:_dismissItem] + 1;
  size_t shown = 0;
  for (Json h : _moving["list"].items()) {
    if (shown++ >= 5) break;
    h.set("path", U(S(h["path"].str("")).stringByAbbreviatingWithTildeInPath));
    NSMenuItem* what = [[NSMenuItem alloc] initWithTitle:S(filewords::hostRoute(h) + "  (" + filewords::hostLine(h) + ")") action:nil keyEquivalent:@""];
    what.enabled = NO;
    what.tag = kFilesTag;
    [menu insertItem:what atIndex:at++];
    NSMenuItem* stop = [[NSMenuItem alloc] initWithTitle:@"Átvitel leállítása" action:@selector(stopFiles:) keyEquivalent:@""];
    stop.target = self;
    stop.representedObject = S(h["id"].str(""));
    stop.indentationLevel = 1;
    [menu insertItem:stop atIndex:at++];
  }
  int waiting = 0;
  if (home::canApprove(_account))
    for (const home::Device& d : home::devices(_account)) waiting += !d.approved;
  _waitingItem.hidden = waiting == 0;
  _waitingItem.title = waiting == 1 ? @"Új eszköz vár a jóváhagyásodra…" : [NSString stringWithFormat:@"%d új eszköz vár a jóváhagyásodra…", waiting];
  [self tellNeeds];
  const bool screen = screenRecordingAllowed(), ax = accessibilityAllowed();
  _screenItem.title = screen ? @"Képernyőfelvétel: engedélyezve" : @"Képernyőfelvétel: nincs engedély – kép nélkül megy (Beállítások…)";
  _screenItem.enabled = !screen;
  _axItem.title = ax ? @"Kisegítő hozzáférés: engedélyezve" : @"Kisegítő hozzáférés: nincs – enélkül nem lehet távolról vezérelni (Beállítások…)";
  _axItem.enabled = !ax;
  _loginItem.hidden = _smoke;
}

- (void)stop {
  _session++;
  if (_host) _host->stop();
  _engine.reset(); // (it lets go of anything the controlling device held first)
  [self pairClosed:false];
  [self controlClosed];
  _host.reset();
  _injector.reset();
  _controller.clear();
  _connected = false;
  _viewers = _account = Json();
}

- (NSString*)keptRoom { return _smoke ? S(_smokeRoom) : loadPassword(@"agent-room"); }

- (void)start {
  [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(start) object:nil];
  [self stop];
  bool unread = false;
  if (!_smoke) _token = U(loadPassword(@"account-token", &unread));
  if (kTestBuild && !_smoke) _server = serverToUse(); // (it may have been changed in the app, with the account)
  if (_token == _refused) _token.clear(); // (it was not taken: only a new one is tried)
  _signedOut = _token.empty();
  // (what the keychain does not give now is looked for again: checkToken)
  if (unread) return [self setState:@"Szünetel: a kulcskarika most nem olvasható – ha zárolva van, oldd fel"];
  if (_token.empty()) return [self setState:@"Szünetel: lépj be a fiókodba a Zeylu appban"];
  const DeviceIdentity me = macDevice();
  if (gDeviceNotKept && !_smoke) return [self setState:@"Szünetel: a kulcskarika nem őrzi meg ennek a Macnek a kulcsát, ezért nem tudja igazolni magát"];
  _screens = listDisplays();
  _screen = 0; // (the main one)
  int session = ++_session;
  EngineConfig cfg;
  cfg.server = _server;
  cfg.webSocket = openMacWebSocket;
  cfg.accountToken = _token;
  cfg.computerId = base64Encode(me.key.pub.data(), 32);
  cfg.computerName = me.name;
  cfg.computerOs = "mac";
  cfg.alwaysOn = true;
  cfg.hevcDecode = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC);
  cfg.opusDecode = true;
  cfg.losslessVideo = false;
  cfg.hardware = false;
  cfg.encoderName = "VideoToolbox HEVC Main / NV12";
  cfg.sessionType = SessionType::RemoteDesktop;
  cfg.device = me;
  // who comes in: the devices the owner paired – and the account's approved ones, if the owner chose so; whether they
  // control this Mac or only watch it; whether they do that without a question each time (the default, as on Windows)
  cfg.ownDevices = !_smoke && ownDevicesComeIn();
  cfg.viewingAllowed = _smoke || agentViewOn();
  cfg.controlAllowed = _smoke || agentControlOn();
  cfg.exchange = _exchange;
  cfg.unattendedControl = _smoke || [self unattended];
  cfg.textInput = true;
  // the devices the owner paired from the menu (the engine's thread asks)
  auto smokePaired = _smokePaired;
  cfg.pairedDevice = [smokePaired](const std::string& pub) -> std::optional<std::string> {
    if (smokePaired) {
      std::lock_guard<std::mutex> l(gAgentPairedMu);
      auto it = smokePaired->find(pub);
      if (it == smokePaired->end()) return std::nullopt;
      return it->second;
    }
    @autoreleasepool {
      NSString* name = [NSUserDefaults.standardUserDefaults dictionaryForKey:kAgentPaired][S(pub)];
      if (![name isKindOfClass:NSString.class]) return std::nullopt;
      return U(name);
    }
  };
  EngineCallbacks cb;
  __weak SSAgent* weak = self;
  cb.event = [weak, session](const Json& e) {
    std::string text = e.dump();
    dispatch_async(dispatch_get_main_queue(), ^{
      [weak event:text session:session];
    });
  };
  auto host = std::make_shared<MacHost*>(nullptr);
  cb.streaming = [host](bool on) { if (*host) (*host)->setStreaming(on); };
  cb.keyframe = [host] { if (*host) (*host)->keyframe(); };
  cb.bitrate = [host](double bps) { if (*host) (*host)->setBitrate(bps); };
  // remote control: Quartz events, only with the Accessibility permission (without it: refused as "permission")
  _injector = std::make_shared<MacInjector>();
  auto injector = _injector;
  cb.input = [injector](const input::Event& e) { injector->apply(e); };
  cb.inputBlocked = [] { return MacInjector::blocked(); };
  cb.keyRepeat = [] { return MacInjector::keyRepeat(); };
  cb.doubleClick = [] { return int(NSEvent.doubleClickInterval * 1000); };
  // this Mac is shared as a whole here: who controls it looks at another of its screens when it wants to
  cb.screen = [weak, session](int n) {
    dispatch_async(dispatch_get_main_queue(), ^{
      SSAgent* me = weak;
      if (me && me->_session == session) [me showScreen:size_t(n)];
    });
  };
  _engine.reset(new Engine(cfg, cb));
  _host.reset(new MacHost(*_engine));
  *host = _host.get();
  MacHost::Options o;
  if (!_screens.empty()) o.display = _screens[0].id;
  _injector->setDisplay(o.display);
  o.fps = 60;
  o.audio = true;
  _host->start(o);
  _engine->setScreens(int(_screens.size()), 0);
  [self tellNeeds];
  NSArray<NSString*>* room = [[self keptRoom] componentsSeparatedByString:@";"];
  _engine->setName(macComputerName());
  _engine->setRoomOptions(true, "");
  _engine->host("", room.count == 2 ? U(room[0]) : "", room.count == 2 ? U(room[1]) : "");
  if (_locked) _engine->setControlLocked(true);
  if (_smoke) _engine->allowPairing(60); // (CI: a device pairs with the link; the yes is given below)
  [self setState:@"Kapcsolódás a szerverhez…"];
}

/** This display from now on: its picture, and the places of the pointer. */
- (void)showScreen:(size_t)n {
  if (!_engine || !_host || n >= _screens.size()) return;
  _screen = n;
  [self log:"SCREEN " + std::to_string(n + 1) + "/" + std::to_string(_screens.size())];
  _host->show(_screens[n].id);
  if (_injector) _injector->setDisplay(_screens[n].id);
  _engine->setScreens(int(_screens.size()), int(n));
}

/** A display came, went, or has another size. The shared one goes on; one that is gone gives its place to the main one. */
- (void)screensChanged {
  const std::vector<MacDisplay> now = listDisplays();
  if (!_engine || !_host || now.empty()) return; // (none: all of them sleep, they come back)
  const MacDisplay before = _screen < _screens.size() ? _screens[_screen] : MacDisplay{};
  size_t at = 0;
  for (size_t i = 0; i < now.size(); ++i)
    if (now[i].id == before.id) at = i;
  const bool same = now[at].id == before.id && now[at].width == before.width && now[at].height == before.height;
  _screens = now;
  _screen = at;
  if (!same) return [self showScreen:at];
  _engine->setScreens(int(_screens.size()), int(at));
}

- (void)event:(const std::string&)text session:(int)session {
  if (session != _session) return;
  Json e = Json::parse(text);
  const std::string type = e["type"].str();
  if (type == "hosted") {
    _code = e["code"].str();
    _link = e["link"].str();
    if (_smoke) [self log:"PAIRLINK " + _link.substr(_link.find('#') + 1)]; // (CI only: the link holds the room's key)
    std::string room = _code + ";" + e["token"].str();
    if (_smoke) _smokeRoom = room;
    else if (![[self keptRoom] isEqualToString:S(room)]) savePassword(S(room), nil, @"agent-room");
    _connected = true;
    [self log:"ROOM " + _code];
    [self setState:[self online]];
  } else if (type == "host-error") {
    const std::string c = e["code"].str();
    [self log:"HOST-ERROR " + c];
    if (c == "auth" || c == "account") return [self signedOut:""];
    // (a room that cannot be taken back: a new one next time)
    if (!_smoke) savePassword(@"", nil, @"agent-room");
    _smokeRoom.clear();
    [self stop];
    [self setState:@"Nem érem el a szervert – újrapróbálom"];
    [self performSelector:@selector(start) withObject:nil afterDelay:15];
  } else if (type == "account") {
    if (e["user"].isString()) {
      [self log:"ACCOUNT " + e["user"].str()];
      _account = Json::object().set("devices", e["devices"]).set("device", e["device"]);
    } else {
      [self log:"ACCOUNT - " + e["reason"].str("")];
      [self signedOut:e["reason"].str("")];
    }
  } else if (type == "devices") {
    _account = Json::object().set("devices", e["list"]).set("device", e["device"]);
  } else if (type == "closed") {
    // its room was given up in the account (a new one: the devices find it in their lists) – or another copy of this
    // agent has taken it over, which launchd does not let happen for long
    const bool taken = e["reason"].str("") == "replaced";
    [self log:"CLOSED " + e["reason"].str("")];
    if (!taken && !_smoke) savePassword(@"", nil, @"agent-room");
    if (!taken) _smokeRoom.clear();
    [self stop];
    [self setState:taken ? @"Szünetel: a Zeylu egy másik példánya teszi elérhetővé ezt a Macet" : @"Újrakapcsolódom a szerverhez…"];
    [self performSelector:@selector(start) withObject:nil afterDelay:taken ? 60 : 5];
  } else if (type == "status") {
    const bool gone = e["offline"].b(false);
    if (!gone && e["kind"].str("") != "ok") return; // (it is only starting to connect; or it is there, and something else is said)
    _connected = !gone;
    [self setState:gone ? @"Nincs kapcsolat a szerverrel – újrakapcsolódom" : [self online]];
  } else if (type == "viewers") {
    _viewers = Json::array(); // (those who are really in: one who is not let in only shows up here for a moment)
    for (const Json& v : e["list"].items())
      if (v["state"].str("") == "connected") _viewers.push(v);
    if (_connected) [self setState:[self online]];
  } else if (type == "dismissed") {
    [self log:std::string("DISMISSED ") + (e["ok"].b(false) ? "ok" : "failed")];
    if (!e["ok"].b(false)) [self start]; // (a server from before it: everyone's connection ends all the same)
  } else if (type == "control") {
    [self log:std::string("CONTROL ") + (e["on"].b() ? "on" : "off " + e["why"].str(""))];
    if (e["on"].b()) {
      _controller = e["id"].str();
      _controllerName = S(home::deviceName(e));
    } else if (e["id"].str() == _controller) {
      _controller.clear();
      [self log:"INPUT " + std::to_string(_injector ? _injector->posted() : 0)];
    }
    if (_connected) [self setState:[self online]];
  } else if (type == "control-request") {
    // the owner wants to be asked: whoever is at this Mac says yes or no
    [self controlRequest:e];
  } else if (type == "control-closed") {
    [self log:"CONTROL-CLOSED " + e["id"].str("")];
    if (e["prompt"].str() == _controlPrompt) [self controlClosed];
  } else if (type == "pair-request") {
    [self log:"PAIR-REQUEST " + e["name"].str("")];
    [self pairRequest:e];
  } else if (type == "pair-closed") {
    const std::string why = e["why"].str("");
    [self log:"PAIR-CLOSED " + why];
    if (e["id"].str() == _pairId) [self pairClosed:why == "expired"];
  } else if (type == "paired") {
    const std::string pub = e["pub"].str(), name = e["name"].str("Eszköz");
    [self log:"PAIRED " + pub];
    if (_smokePaired) {
      std::lock_guard<std::mutex> l(gAgentPairedMu);
      (*_smokePaired)[pub] = name;
    } else {
      NSMutableDictionary* d = [[NSUserDefaults.standardUserDefaults dictionaryForKey:kAgentPaired] mutableCopy] ?: [NSMutableDictionary dictionary];
      d[S(pub)] = S(name);
      [NSUserDefaults.standardUserDefaults setObject:d forKey:kAgentPaired];
    }
  } else if (type == "control-locked") {
    [self log:std::string("LOCKED ") + (e["locked"].b() ? "on" : "off")];
  }
}

/** The devices that come in control this Mac without asking each time (the owner's choice; on by default, as on Windows). */
- (bool)unattended { return settingOn(kUnattended, true); }

- (void)toggleUnattended {
  [NSUserDefaults.standardUserDefaults setBool:![self unattended] forKey:kUnattended]; // (settingsChanged)
  [self log:std::string("UNATTENDED ") + ([self unattended] ? "on" : "off")];
}

/** A paired device asks to control this Mac, and the owner wants to be asked. */
- (void)controlRequest:(const Json&)e {
  const std::string id = e["id"].str(), prompt = e["prompt"].str();
  if (_controlAlert) { // (one question at a time: this one asks again if it still wants it)
    if (_engine) _engine->allowControl(id, false, prompt);
    return;
  }
  NSAlert* a = [NSAlert new];
  a.messageText = [NSString stringWithFormat:@"%@ szeretné irányítani ezt a Macet", S(home::deviceName(e))];
  a.informativeText = @"Ha engeded, az egerét és a billentyűzetét ez a Mac úgy kapja, mintha itt nyomnák. A menüsorból bármikor visszaveheted az irányítást.";
  [a addButtonWithTitle:@"Engedem"];
  [a addButtonWithTitle:@"Nem"];
  _controlAlert = a;
  _controlId = id;
  _controlPrompt = prompt;
  [self performSelector:@selector(askControl:) withObject:a afterDelay:0 inModes:@[NSRunLoopCommonModes]]; // (as the pairing question: what happens meanwhile is heard)
}

- (void)askControl:(NSAlert*)a {
  if (a != _controlAlert) return; // (over before it came up)
  if (NSApp.modalWindow) return [self performSelector:_cmd withObject:a afterDelay:0.1 inModes:@[NSRunLoopCommonModes]]; // (after the one that is up)
  __weak SSAgent* weak = self;
  NSTimer* over = [NSTimer timerWithTimeInterval:kControlAnswerMs / 1000 repeats:NO block:^(NSTimer*) { [weak controlClosed]; }];
  [NSRunLoop.mainRunLoop addTimer:over forMode:NSRunLoopCommonModes];
  [NSApp activateIgnoringOtherApps:YES];
  const bool yes = [a runModal] == NSAlertFirstButtonReturn;
  [over invalidate];
  if (a != _controlAlert) return; // (it closed by itself)
  _controlAlert = nil;
  [self log:std::string("CONTROL-ANSWER ") + (yes ? "yes" : "no")];
  if (_engine) _engine->allowControl(_controlId, yes, _controlPrompt);
}

/** The question about control cannot be answered any more (its time is over, the device is gone): it closes. */
- (void)controlClosed {
  NSAlert* a = _controlAlert;
  _controlAlert = nil;
  if (!a || NSApp.modalWindow != a.window) return;
  [NSApp stopModalWithCode:NSModalResponseAbort];
  // (that is looked at after an event only: this one)
  [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:YES];
}

/** The owner takes control back from the device that has it. */
- (void)takeBack {
  if (_engine && !_controller.empty()) _engine->allowControl(_controller, false);
}

/** Everyone who is connected goes now, and none of them comes back by itself. This Mac stays available. */
- (void)dismiss {
  if (_engine) _engine->dismissViewers();
}

/** The owner pairs a device: the room's link on the clipboard, requests taken for two minutes, each one asked here. */
- (void)pairDevice {
  if (!_engine || _link.empty()) {
    [self alert:@"Most nem lehet párosítani" text:@"Ez a Mac még nem kapcsolódott a szerverhez. Próbáld újra egy kicsit később."];
    return;
  }
  _engine->allowPairing(120);
  [NSPasteboard.generalPasteboard clearContents];
  [NSPasteboard.generalPasteboard setString:S(_link) forType:NSPasteboardTypeString];
  [self alert:@"Párosítás: 2 percig"
         text:@"A szoba linkje a vágólapon van. Nyisd meg azon az eszközön, amelyet párosítani szeretnél, és kérd a párosítást. Itt megkérdezem, engedélyezed-e; csak akkor engedd, ha a két eszközön ugyanaz a kód látszik."];
}

- (void)pairRequest:(const Json&)e {
  const std::string id = e["id"].str();
  if (_smoke) {
    if (_engine) _engine->approvePairing(id, true);
    return;
  }
  NSAlert* a = [NSAlert new];
  a.messageText = [NSString stringWithFormat:@"%@ párosítást kér ezzel a Mackel", S(e["name"].str("Egy eszköz"))];
  a.informativeText = [NSString stringWithFormat:@"Ellenőrző kód: %@\n\nCsak akkor engedd, ha a másik eszközön is ez a kód látszik. Párosítva az az eszköz bármikor megnézheti ezt a Macet.", S(e["code"].str())];
  [a addButtonWithTitle:@"Nem engedem"];
  [a addButtonWithTitle:@"Engedem"];
  _pairAlert = a;
  _pairId = id;
  // asked once this event is done: as long as the question were up inside it, the main queue would stand still,
  // and pair-closed could not come in
  [self performSelector:@selector(askPairing:) withObject:a afterDelay:0 inModes:@[NSRunLoopCommonModes]];
}

- (void)askPairing:(NSAlert*)a {
  [NSApp activateIgnoringOtherApps:YES];
  const bool yes = [a runModal] == NSAlertSecondButtonReturn;
  if (a != _pairAlert) return; // (it was only a note by then)
  _pairAlert = nil;
  [self log:std::string("PAIR-ANSWER ") + (yes ? "yes" : "no")];
  if (_engine) _engine->approvePairing(_pairId, yes);
}

/** The pairing question on the screen cannot be answered any more: it turns into a note. */
- (void)pairClosed:(bool)expired {
  NSAlert* a = _pairAlert;
  _pairAlert = nil;
  a.messageText = @"Nem jött létre a párosítás";
  a.informativeText = expired ? @"Letelt a két perc. Nyisd meg újra a párosítást, és kérd újra a másik eszközön."
                              : @"Ez a kérés már nem érvényes. Kérd újra a párosítást a másik eszközön.";
  a.buttons[0].title = @"Rendben";
  a.buttons[1].hidden = YES;
  [a layout];
}

- (void)forgetDevices {
  [NSApp activateIgnoringOtherApps:YES];
  NSAlert* a = [NSAlert new];
  a.messageText = @"Törlöd a párosított eszközöket?";
  a.informativeText = ownDevicesComeIn() ? @"Aki így kapcsolódik most, azonnal kilép. A fiókodban jóváhagyott eszközeid párosítás nélkül továbbra is elérik ezt a Macet: ezt a Zeylu profiljában kapcsolhatod ki."
                                         : @"Aki most kapcsolódik, azonnal kilép. Utána egyik eszköz sem éri el ezt a Macet, amíg újra nem párosítod.";
  [a addButtonWithTitle:@"Mégse"];
  [a addButtonWithTitle:@"Törlés"];
  if ([a runModal] != NSAlertSecondButtonReturn) return;
  [NSUserDefaults.standardUserDefaults removeObjectForKey:kAgentPaired]; // (settingsChanged: whoever came in with one is let go)
}

- (void)alert:(NSString*)title text:(NSString*)text {
  [NSApp activateIgnoringOtherApps:YES];
  NSAlert* a = [NSAlert new];
  a.messageText = title;
  a.informativeText = text;
  [a runModal];
}

/** The server did not take this sign-in, or ended it. What the app keeps is the app's (it may just have got a new one, with
 *  a new password): never taken away here – only not tried again while it is the same. */
- (void)signedOut:(const std::string&)why {
  [self stop];
  _refused = _token;
  _token.clear();
  _signedOut = true;
  [self setState:why == "device-removed" ? @"Szünetel: ezt a Macet eltávolították a fiókodból – lépj be újra a Zeylu appban"
                 : why == "signed-out"   ? @"Szünetel: kijelentkeztél a fiókodból – lépj be újra a Zeylu appban"
                                         : @"Szünetel: a belépésed lejárt – lépj be újra a Zeylu appban"];
}

- (void)checkToken {
  if (_smoke) return;
  bool unread = false;
  const std::string now = U(loadPassword(@"account-token", &unread));
  if (unread) return; // (the keychain cannot be read just now: that is no sign-out)
  if (now == _refused && !now.empty()) return;
  if (now != _token || (!_engine && !now.empty() && gDeviceNotKept)) [self start]; // (signed in again, or out, in the app)
  else [self tellNeeds];
}

- (void)screenLocked {
  _locked = true;
  if (_engine) _engine->setControlLocked(true);
  if (_connected) [self setState:[self online]];
}

- (void)screenUnlocked {
  _locked = false;
  if (_engine) _engine->setControlLocked(false);
  if (_connected) [self setState:[self online]];
}

- (void)goingToSleep { [self setState:@"Alvás: amíg a Mac alszik, nem érhető el"]; }
- (void)wokeUp { if (_engine) [self setState:_connected ? [self online] : @"Kapcsolódás a szerverhez…"]; }

- (void)openScreenPermission {
  CGRequestScreenCaptureAccess();
  openPrivacyPane(@"ScreenCapture");
}

- (void)openAccessibility {
  NSDictionary* o = @{(__bridge NSString*)kAXTrustedCheckOptionPrompt : @YES};
  AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)o);
  openPrivacyPane(@"Accessibility");
}

/** The app opened (Finder, the Dock, Spotlight) while this agent runs: macOS takes the agent for the app, starts nothing,
 *  and asks the agent for its windows. */
- (BOOL)applicationShouldHandleReopen:(NSApplication*)a hasVisibleWindows:(BOOL)visible {
  [self openApp];
  // (… and it has given the agent an icon in the Dock. AppKit still takes it for what it was, and would change nothing)
  NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
  NSApp.activationPolicy = NSApplicationActivationPolicyAccessory;
  return NO;
}

/** The app's windows are another process's (this one is the agent): of the app that runs, or of one started now. */
- (void)openApp {
  for (NSRunningApplication* app in [NSRunningApplication runningApplicationsWithBundleIdentifier:NSBundle.mainBundle.bundleIdentifier]) {
    if (app.processIdentifier == getpid() || app.activationPolicy != NSApplicationActivationPolicyRegular) continue;
    if (@available(macOS 14.0, *)) [NSApp yieldActivationToApplication:app]; // (only the one in front can pass that on)
    [app activateWithOptions:NSApplicationActivateAllWindows];
    [NSDistributedNotificationCenter.defaultCenter postNotificationName:kShowApp object:@(app.processIdentifier).stringValue userInfo:nil deliverImmediately:YES];
    return;
  }
  if (_opening) return; // (a double click: it is about to start)
  _opening = true;
  NSWorkspaceOpenConfiguration* c = [NSWorkspaceOpenConfiguration configuration];
  c.createsNewApplicationInstance = YES;
  [NSWorkspace.sharedWorkspace openApplicationAtURL:NSBundle.mainBundle.bundleURL configuration:c completionHandler:^(NSRunningApplication* app, NSError* e) {
    if (e) NSLog(@"agent: the app did not open: %@", e.localizedDescription);
    dispatch_async(dispatch_get_main_queue(), ^{ self->_opening = false; });
  }];
}

- (void)turnOff {
  NSString* why = @"";
  [self stop];
  if (!setLoginItem(false, &why)) NSLog(@"agent: %@", why);
  self.exitCode = 0;
  [NSApp terminate:nil];
}

- (void)quit {
  [self stop];
  self.exitCode = 0; // (launchd: a clean exit is not started again until the next login)
  [NSApp terminate:nil];
}

- (void)applicationWillTerminate:(NSNotification*)n {
  [self stop];
  [self log:"END"];
  if (_log) fclose(_log);
  _log = nullptr;
  exit(self.exitCode);
}

@end

static int runAgent(NSArray<NSString*>* args) {
  if (!args) {
    if (agentStaysQuit()) return 0;
    [NSUserDefaults.standardUserDefaults setObject:appCodeHash() forKey:kAgentRuns];
    [NSUserDefaults.standardUserDefaults synchronize];
  }
  NSApplication* app = NSApplication.sharedApplication;
  app.activationPolicy = NSApplicationActivationPolicyAccessory; // (the menu bar only: no Dock icon, no window)
  SSAgent* agent = [[SSAgent alloc] initSmoke:args];
  app.delegate = agent;
  if (args) {
    double seconds = args[4].doubleValue;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      [NSApp terminate:nil];
    });
  }
  [app run];
  return agent.exitCode;
}

/** CI: --login-item status|on|off|renew – the login item's state, as the profile shows it (renew: what the app does as it
 *  starts, after an update). */
static int loginItemCommand(NSString* what) {
  NSString* why = @"";
  if ([what isEqualToString:@"on"] || [what isEqualToString:@"off"]) {
    if (!setLoginItem([what isEqualToString:@"on"], &why)) printf("ERROR %s\n", why.UTF8String);
  } else if ([what isEqualToString:@"renew"]) {
    __block bool over = false;
    const bool began = renewLoginItem(^(NSString* e) {
      if (e) printf("ERROR %s\n", e.UTF8String);
      over = true;
    });
    for (const double t0 = nowMs(); began && !over && nowMs() - t0 < 80000;) [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
    printf("RENEW %s\n", !began ? "not needed" : over ? "done" : "no answer");
  }
  LoginItem s = loginItemState();
  printf("LOGIN-ITEM %s\n", s == LoginItem::On ? "on" : s == LoginItem::NeedsApproval ? "approval" : s == LoginItem::Unavailable || s == LoginItem::NotInstalled ? "unavailable" : "off");
  return 0;
}

#ifndef SS_MAIN // (the app's own tests have a main of theirs)
#define SS_MAIN main
#endif
int SS_MAIN(int argc, const char* argv[]) {
  @autoreleasepool {
    netInit();
    NSArray<NSString*>* args = NSProcessInfo.processInfo.arguments;
    if (args.count == 6 && [args[1] isEqualToString:@"--ui-chat"]) return uiChat(args);
    if (args.count == 4 && [args[1] isEqualToString:@"--ui-restore"]) return uiRestore(args);
    if (args.count == 2 && [args[1] isEqualToString:@"--agent"]) return runAgent(nil);
    if ((args.count == 6 || args.count == 7) && [args[1] isEqualToString:@"--smoke-agent"]) return runAgent(args);
    if (args.count == 3 && [args[1] isEqualToString:@"--login-item"]) return loginItemCommand(args[2]);
    if (args.count == 6 && ([args[1] isEqualToString:@"--smoke-host"] || [args[1] isEqualToString:@"--smoke-view"])) return smoke(args);
    if (args.count == 3 && [args[1] isEqualToString:@"--smoke-capture"]) { // CI: remote control's raw reading starts and stops
      FILE* log = fopen(args[2].fileSystemRepresentation, "w");
      if (!log) return 1;
      std::atomic<long long> n{0};
      MacInputCapture capture([&n](const input::Event&) { ++n; }, [] {});
      MacInputCapture::Options o;
      o.keyboard = true;
      o.mouse = true;
      const double t0 = nowMs();
      const std::string got = capture.start(o);
      const double started = nowMs() - t0;
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      const double t1 = nowMs();
      capture.stop();
      capture.stop(); // (twice: nothing)
      fprintf(log, "CAPTURE raw=%s keyboard-access=%s start-ms=%.1f stop-ms=%.1f events=%lld\n", got.empty() ? "none" : got.c_str(),
              MacInputCapture::keyboardAccess().c_str(), started, nowMs() - t1, n.load());
      fclose(log);
      return 0;
    }
    if (args.count == 4 && [args[1] isEqualToString:@"--ws-bench"]) { // CI: round trips through this WebSocket
      FILE* log = fopen(args[3].fileSystemRepresentation, "w");
      if (!log) return 1;
      std::string url = U(args[2]);
      int port = atoi(url.substr(url.rfind(':') + 1).c_str());
      fprintf(log, "BENCH %s\n", wsBench(openMacWebSocket, url, 240, [port] { return tcpTo(port); }).dump().c_str());
      fclose(log);
      return 0;
    }
    if (args.count >= 3 && [args[1] isEqualToString:@"--keychain"]) { // CI: the saved password, from any build
      if ([args[2] isEqualToString:@"save"] && args.count == 4) {
        NSString* why = @"";
        if (!savePassword(args[3], &why)) {
          fprintf(stderr, "not saved: %s\n", why.UTF8String);
          return 1;
        }
      } else {
        dropOldPassword(); // (as the app starts)
        printf("%s\n", loadPassword().UTF8String);
      }
      return 0;
    }
    NSApplication* app = NSApplication.sharedApplication;
    app.activationPolicy = NSApplicationActivationPolicyRegular;
    SSApp* delegate = [SSApp new];
    app.delegate = delegate;
    [app run];
  }
  return 0;
}
