// Exercise the actual capture timer and delegate with a synthetic frame.
// This test target compiles the implementation here to see its private state.
// It never requests screen recording or connects to a server.
#include "host_mac.mm"

namespace ss {
struct MacHostStopTest {
  static bool run(bool lossless, NSInteger reason) {
    Engine engine(EngineConfig{}, EngineCallbacks{});
    MacHost host(engine);
    auto s = host.impl_;
    s->running = true;
    s->opts.lossless = lossless;
    host.setStreaming(true);
    CVPixelBufferRef image = nullptr;
    if (CVPixelBufferCreate(kCFAllocatorDefault, 64, 32, s->pixelFormat(), nullptr, &image) != kCVReturnSuccess) return false;
    s->lastImage = image;
    s->pendingImage = true;
    s->pendingCapture = nowMs();
    NSError* error = [NSError errorWithDomain:@"test" code:reason userInfo:nil];
    // Deliver stop on the video queue itself. A synchronous drain here would deadlock.
    dispatch_sync(s->videoQueue, ^{
      s->startRepeatTimer();
      s->onStopped(error);
      s->onStopped(error); // duplicate stop notifications are harmless
    });
    dispatch_sync(s->videoQueue, ^{});
    host.setStreaming(true); // late viewer
    host.keyframe();
    const auto info = host.info();
    return info.ended && info.error == (reason == SCStreamErrorUserDeclined ? "permission" : "capture-stopped") &&
           !s->running && !s->streaming && !s->timer && !s->pendingImage && !s->lastImage &&
           !s->encoder && s->encoded == 0;
  }
};
}  // namespace ss

int main() {
  @autoreleasepool {
    for (bool lossless : {false, true})
      for (NSInteger reason : {SCStreamErrorUserStopped, SCStreamErrorUserDeclined})
        if (!ss::MacHostStopTest::run(lossless, reason)) return 1;
    return 0;
  }
}
