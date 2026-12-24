// How late a hidden app's threads wake (as the app's network loop does: select with a timeout), with and without telling
// macOS that it is busy: an ordinary app with a window that is hidden after two seconds.
#import <AppKit/AppKit.h>
#include <pthread.h>
#include <sys/select.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
static double now() { return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) / 1e6; }
int main(int argc, char** argv) {
  @autoreleasepool {
    std::string out, mode; double seconds = 60;
    for (int i = 1; i + 1 < argc; ++i) { std::string a = argv[i]; if (a == "--out") out = argv[i + 1]; if (a == "--mode") mode = argv[i + 1]; if (a == "--seconds") seconds = atof(argv[i + 1]); }
    NSApplication* app = NSApplication.sharedApplication;
    app.activationPolicy = NSApplicationActivationPolicyRegular;
    NSWindow* w = [[NSWindow alloc] initWithContentRect:NSMakeRect(100, 100, 300, 200) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskMiniaturizable backing:NSBackingStoreBuffered defer:NO];
    w.title = @"trial";
    [w makeKeyAndOrderFront:nil];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [app hide:nil]; });
    id<NSObject> busy = nil;
    if (mode == "busy") busy = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical reason:@"test"];
    std::thread([out, seconds] {
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
      FILE* f = fopen(out.c_str(), "w");
      const double start = now();
      while (now() - start < seconds * 1000) {
        std::vector<double> late, work;
        const double part = now();
        while (now() - part < 5000) {
          double t = now();
          timeval tv{0, 5000};
          select(0, nullptr, nullptr, nullptr, &tv);
          late.push_back(now() - t - 5);
          t = now();
          volatile double x = 1; for (int i = 0; i < 60000; ++i) x = x * 1.0000001 + 0.1;
          work.push_back(now() - t);
        }
        std::sort(late.begin(), late.end()); std::sort(work.begin(), work.end());
        auto at = [](std::vector<double>& v, double q) { return v[std::min(v.size() - 1, size_t(q * double(v.size())))]; };
        fprintf(f, "%3.0f s: wakes late by %.2f / %.2f / %.2f ms (middle, 95%%, worst); a piece of work %.2f / %.2f ms\n", (now() - start) / 1000, at(late, .5), at(late, .95), late.back(), at(work, .5), at(work, .95));
        fflush(f);
      }
      fclose(f);
      dispatch_async(dispatch_get_main_queue(), ^{ [NSApp terminate:nil]; });
    }).detach();
    [app run];
    (void)busy;
  }
}
