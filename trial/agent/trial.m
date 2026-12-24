// What macOS does with a login item (an SMAppService agent) when its app is replaced by another build. A stand-in for
// the real app, as small as it can be: it registers, unregisters, and is the agent itself (an app with no window).
//   trial status|on|off|again|offon <file> [plist]   does it and writes what came of it
//   trial-NAME --agent                         the agent: says which build it is, and stays
#import <AppKit/AppKit.h>
#import <ServiceManagement/ServiceManagement.h>

static NSString* build(void) {
  NSString* s = [NSString stringWithContentsOfFile:[NSBundle.mainBundle pathForResource:@"build" ofType:@"txt"] encoding:NSUTF8StringEncoding error:nil];
  return [s stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"?";
}

static void say(NSString* file, NSString* line) {
  NSString* s = [line stringByAppendingString:@"\n"];
  NSFileHandle* h = [NSFileHandle fileHandleForWritingAtPath:file];
  if (!h) {
    [s writeToFile:file atomically:NO encoding:NSUTF8StringEncoding error:nil];
    return;
  }
  [h seekToEndOfFile];
  [h writeData:[s dataUsingEncoding:NSUTF8StringEncoding]];
  [h closeFile];
}

static NSString* status(SMAppService* s) {
  switch (s.status) {
    case SMAppServiceStatusNotRegistered: return @"not registered";
    case SMAppServiceStatusEnabled: return @"enabled";
    case SMAppServiceStatusRequiresApproval: return @"requires approval";
    case SMAppServiceStatusNotFound: return @"not found";
  }
  return @"?";
}

int main(int argc, const char** argv) {
  @autoreleasepool {
    NSString* name = NSBundle.mainBundle.bundleIdentifier;
    if (argc > 1 && !strcmp(argv[1], "--agent")) {
      say([NSString stringWithFormat:@"/tmp/%@.agent", name], [NSString stringWithFormat:@"agent of build %@ started, pid %d", build(), getpid()]);
      NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyAccessory;
      [NSApp run];
      return 0;
    }
    if (argc < 3) return 2;
    NSString* what = @(argv[1]);
    NSString* file = @(argv[2]);
    SMAppService* s = [SMAppService agentServiceWithPlistName:argc > 3 ? @(argv[3]) : [name stringByAppendingString:@".plist"]];
    NSError* e = nil;
    NSString* before = status(s);
    __block NSString* note = @"";
    if ([what isEqualToString:@"on"]) note = [s registerAndReturnError:&e] ? @"registered" : [@"register: " stringByAppendingString:e.localizedDescription];
    if ([what isEqualToString:@"off"]) note = [s unregisterAndReturnError:&e] ? @"unregistered" : [@"unregister: " stringByAppendingString:e.localizedDescription];
    if ([what isEqualToString:@"offon"]) {
      note = [s unregisterAndReturnError:&e] ? @"unregistered, " : [NSString stringWithFormat:@"unregister: %@, ", e.localizedDescription];
      note = [note stringByAppendingString:[s registerAndReturnError:&e] ? @"registered at once" : [@"register: " stringByAppendingString:e.localizedDescription]];
    }
    if ([what isEqualToString:@"again"]) {
      dispatch_semaphore_t done = dispatch_semaphore_create(0);
      const CFAbsoluteTime t = CFAbsoluteTimeGetCurrent();
      [s unregisterWithCompletionHandler:^(NSError* why) {
        const double ms = (CFAbsoluteTimeGetCurrent() - t) * 1000;
        NSError* e2 = nil;
        const BOOL ok = [s registerAndReturnError:&e2];
        note = [NSString stringWithFormat:@"unregistered in %.0f ms%@, %@", ms, why ? [@" with " stringByAppendingString:why.localizedDescription] : @"",
                                          ok ? @"registered" : [@"register: " stringByAppendingString:e2.localizedDescription]];
        dispatch_semaphore_signal(done);
      }];
      if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC))) note = @"no answer to unregister in 20 s";
    }
    say(file, [NSString stringWithFormat:@"build %@, %@: %@ -> %@ (%@)", build(), what, before, status(s), note]);
    return 0;
  }
}
