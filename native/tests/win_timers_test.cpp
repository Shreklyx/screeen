// Windows 11 takes the 1 ms timers back from an app a few seconds after its window was minimized: while somebody watches
// (windows/at_work.h) they have to stay. (On an earlier Windows they always do.)
#include "at_work.h"

#include <timeapi.h>

#include <algorithm>
#include <cstdio>
#include <vector>

static double now() {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return double(c.QuadPart) * 1000 / double(f.QuadPart);
}

static void pump() {
  MSG m;
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

static void wait(double ms) {
  for (const double t = now(); now() - t < ms;) {
    pump();
    Sleep(10);
  }
}

/** How long a wait of 1 ms takes: the middle one of those in two seconds. */
static double oneMs() {
  std::vector<double> took;
  for (const double t = now(); now() - t < 2000;) {
    pump();
    const double at = now();
    Sleep(1);
    took.push_back(now() - at);
  }
  std::nth_element(took.begin(), took.begin() + long(took.size() / 2), took.end());
  return took[took.size() / 2];
}

int main() {
  timeBeginPeriod(1);
  WNDCLASSW c{};
  c.lpfnWndProc = DefWindowProcW;
  c.lpszClassName = L"ss-timers";
  RegisterClassW(&c);
  HWND h = CreateWindowW(L"ss-timers", L"timers", WS_OVERLAPPEDWINDOW, 100, 100, 400, 300, nullptr, nullptr, nullptr, nullptr);
  ShowWindow(h, SW_SHOW);
  wait(300);
  const double shown = oneMs();
  ss::AtWork one, two;
  one.set(true);
  two.set(true);
  two.set(false); // (one of the two is done, the other one is not)
  ShowWindow(h, SW_MINIMIZE);
  wait(7000);
  const double kept = oneMs();
  one.set(false);
  wait(7000);
  const double left = oneMs();
  DestroyWindow(h);
  timeEndPeriod(1);
  const bool ok = kept < 5;
  std::printf("%s a wait of 1 ms, the window minimized: %.1f ms while somebody watches (its window shown: %.1f ms; nobody watching: %.1f ms)\n",
              ok ? "ok  " : "FAIL", kept, shown, left);
  return ok ? 0 : 1;
}
