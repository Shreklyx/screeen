// While somebody watches this Mac, or this Mac watches another computer, macOS must not doze the app off (App Nap).
//
// It does that about half a minute after the app's window was hidden, minimized or covered – which is just how a Mac
// is when it is controlled from elsewhere. From then on everything timed in here wakes up to 100 ms late (measured on
// macOS 27, an M-series Mac: 0.6 ms → 96 ms in the middle): the parts of a picture that wait for their turn to be sent,
// the search for a better way, what is asked for again.
//
// Only that long: with nobody there the app may doze as any other. When the Mac goes to sleep does not change.
#pragma once

#import <Foundation/Foundation.h>

#include <atomic>
#include <mutex>

namespace ss {

class AtWork {
 public:
  AtWork() = default;
  ~AtWork() { set(false); }
  AtWork(const AtWork&) = delete;
  AtWork& operator=(const AtWork&) = delete;

  /** Any thread. */
  void set(bool on) {
    std::lock_guard<std::mutex> l(mu_);
    if (on == (activity_ != nil)) return;
    NSProcessInfo* me = NSProcessInfo.processInfo;
    if (on) {
      activity_ = [me beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                                        reason:@"Sharing or watching a screen"];
      ++now;
    } else {
      [me endActivity:activity_];
      activity_ = nil;
      --now;
    }
  }

  /** How many of them are at work (tests). */
  static inline std::atomic<int> now{0};

 private:
  std::mutex mu_;
  id<NSObject> activity_ = nil;
};

}  // namespace ss
