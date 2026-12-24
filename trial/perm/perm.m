// Does a login item's agent have its app's permissions when a small starter program becomes it (execv)?
//   perm ask <file> | on <file> | off <file>     the app: its permissions; its login item
//   perm-NAME --agent                            the agent: writes its permissions to /tmp/<bundle id>.agent, and stays
#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <ServiceManagement/ServiceManagement.h>

static void say(NSString* file, NSString* line) {
  NSMutableString* s = [NSMutableString stringWithString:[NSString stringWithContentsOfFile:file encoding:NSUTF8StringEncoding error:nil] ?: @""];
  [s appendFormat:@"%@\n", line];
  [s writeToFile:file atomically:YES encoding:NSUTF8StringEncoding error:nil];
}

static NSString* permissions(void) {
  __block NSString* seen = @"no answer";
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  if (CGPreflightScreenCaptureAccess()) {
    [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* c, NSError* e) {
      seen = e ? [NSString stringWithFormat:@"refused (%ld)", (long)e.code] : [NSString stringWithFormat:@"%lu displays", c.displays.count];
      dispatch_semaphore_signal(done);
    }];
    dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC));
  } else {
    seen = @"not asked";
  }
  return [NSString stringWithFormat:@"screen recording: %@ (ScreenCaptureKit: %@), accessibility: %@ | %@", CGPreflightScreenCaptureAccess() ? @"YES" : @"no", seen,
                                    AXIsProcessTrusted() ? @"YES" : @"no", NSBundle.mainBundle.executablePath.lastPathComponent];
}

int main(int argc, const char** argv) {
  @autoreleasepool {
    NSString* name = NSBundle.mainBundle.bundleIdentifier;
    if (argc > 1 && !strcmp(argv[1], "--agent")) {
      NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyAccessory;
      NSString* file = [NSString stringWithFormat:@"/tmp/%@.agent", name];
      // (Accessibility before anything else is asked, too: a "no" right after the start may be another one later)
      say(file, [NSString stringWithFormat:@"agent, pid %d: accessibility at once: %@, posting events: %@", getpid(), AXIsProcessTrusted() ? @"YES" : @"no", CGPreflightPostEventAccess() ? @"YES" : @"no"]);
      say(file, [@"agent: " stringByAppendingString:permissions()]);
      for (int s = 2; s <= 6; s += 4)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, s * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
          say(file, [NSString stringWithFormat:@"agent, after %d s: accessibility: %@, posting events: %@", s, AXIsProcessTrusted() ? @"YES" : @"no", CGPreflightPostEventAccess() ? @"YES" : @"no"]);
        });
      [NSApp run];
      return 0;
    }
    if (argc < 3) return 2;
    NSString* file = @(argv[2]);
    if (!strcmp(argv[1], "ask")) {
      say(file, [@"app:   " stringByAppendingString:permissions()]);
      return 0;
    }
    SMAppService* s = [SMAppService agentServiceWithPlistName:[name stringByAppendingString:@".plist"]];
    NSError* e = nil;
    const BOOL ok = !strcmp(argv[1], "on") ? [s registerAndReturnError:&e] : [s unregisterAndReturnError:&e];
    say(file, [NSString stringWithFormat:@"login item %s: %@", argv[1], ok ? @"ok" : e.localizedDescription]);
    return 0;
  }
}
