// While somebody watches this PC, or this PC watches another computer, Windows must not slow the app's clock down.
//
// Windows 11 takes the 1 ms timers (timeBeginPeriod) back from an app five seconds after its window was minimized or
// covered – which is just how a PC is when it is controlled from elsewhere. From then on everything timed in here wakes
// up to 15.6 ms late (measured: 1 ms → 15.8 ms): the parts of a picture that wait for their turn to be sent, the
// capture, the search for a better way, what is asked for again. Its threads may also get a slower core.
//
// Only that long: with nobody there Windows decides, as for any other app. (Before Windows 11 the timers were never
// taken back, and Windows does not know that flag: then only the other one is asked for.)
#pragma once

#include <windows.h>

#include <mutex>

namespace ss {

class AtWork {
 public:
  AtWork() = default;
  ~AtWork() { set(false); }
  AtWork(const AtWork&) = delete;
  AtWork& operator=(const AtWork&) = delete;

  /** Any thread. (Several at once: until the last one is done.) */
  void set(bool on) {
    std::lock_guard<std::mutex> l(mutex());
    if (on == on_) return;
    on_ = on;
    const int before = count();
    count() += on ? 1 : -1;
    if (!before != !count()) apply(on);
  }

 private:
  static std::mutex& mutex() {
    static std::mutex m;
    return m;
  }
  static int& count() {
    static int n = 0;
    return n;
  }
  static void apply(bool on) {
    // (looked up, not linked: the build with other headers than Microsoft's does not have all of it)
    using Set = BOOL(WINAPI*)(HANDLE, int, void*, DWORD);
    static const auto set = reinterpret_cast<Set>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation")));
    if (!set) return;
    struct { // PROCESS_POWER_THROTTLING_STATE
      ULONG version = 1, control = 0, state = 0; // (a mechanism named in `control` and not in `state` is off)
    } s;
    const int powerThrottling = 4; // ProcessPowerThrottling
    const ULONG speed = 1, ignoreTimers = 4; // PROCESS_POWER_THROTTLING_EXECUTION_SPEED, …_IGNORE_TIMER_RESOLUTION
    if (on) s.control = speed | ignoreTimers;
    if (set(GetCurrentProcess(), powerThrottling, &s, sizeof s) || !on) return;
    s.control = speed;
    set(GetCurrentProcess(), powerThrottling, &s, sizeof s);
  }
  bool on_ = false;
};

}  // namespace ss
