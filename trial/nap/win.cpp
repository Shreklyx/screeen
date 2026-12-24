// How late Windows wakes a program that asked for 1 ms timers: its window shown, minimized, minimized and the timers
// insisted on (SetProcessInformation, ProcessPowerThrottling).
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <windows.h>
#include <timeapi.h>
#include <algorithm>
#include <cstdio>
#include <vector>
#pragma comment(lib, "winmm")
#pragma comment(lib, "user32")
#pragma comment(lib, "ws2_32")
static double now() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return double(c.QuadPart) * 1000 / double(f.QuadPart); }
static void pump() { MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m); }
static void measure(const char* what, int seconds) {
  SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); bind(s, (sockaddr*)&a, sizeof a);
  for (int part = 0; part < seconds; part += 5) {
    std::vector<double> sl, se, w;
    for (double t0 = now(); now() - t0 < 5000;) {
      pump();
      double t = now(); Sleep(1); sl.push_back(now() - t);
      fd_set r; FD_ZERO(&r); FD_SET(s, &r); timeval tv{0, 1000};
      t = now(); select(0, &r, nullptr, nullptr, &tv); se.push_back(now() - t);
      t = now(); volatile double x = 1; for (int i = 0; i < 100000; ++i) x = x * 1.0000001 + 0.1; w.push_back(now() - t);
    }
    auto at = [](std::vector<double>& v, double q) { std::sort(v.begin(), v.end()); return v[std::min(v.size() - 1, size_t(q * double(v.size())))]; };
    printf("%-44s Sleep(1): %.2f / %.2f   select(1 ms): %.2f / %.2f   work: %.3f / %.3f ms (middle / 95%%)\n", what, at(sl, .5), at(sl, .95), at(se, .5), at(se, .95), at(w, .5), at(w, .95));
    fflush(stdout);
  }
  closesocket(s);
}
int main() {
  WSADATA d; WSAStartup(MAKEWORD(2, 2), &d);
  OSVERSIONINFOW v{sizeof v}; auto get = (LONG(WINAPI*)(OSVERSIONINFOW*))GetProcAddress(GetModuleHandleW(L"ntdll"), "RtlGetVersion"); if (get) get(&v);
  printf("Windows %lu.%lu.%lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
  measure("no 1 ms timers asked for", 5);
  timeBeginPeriod(1);
  measure("1 ms timers, no window", 5);
  WNDCLASSW c{}; c.lpfnWndProc = DefWindowProcW; c.lpszClassName = L"trial"; RegisterClassW(&c);
  HWND h = CreateWindowW(L"trial", L"trial", WS_OVERLAPPEDWINDOW, 100, 100, 400, 300, nullptr, nullptr, nullptr, nullptr);
  ShowWindow(h, SW_SHOW); SetForegroundWindow(h);
  measure("1 ms timers, window shown", 10);
  ShowWindow(h, SW_MINIMIZE);
  measure("1 ms timers, window minimized", 20);
  ShowWindow(h, SW_HIDE);
  measure("1 ms timers, window hidden", 10);
  PROCESS_POWER_THROTTLING_STATE st{}; st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  st.ControlMask = 0x1 | 0x4; st.StateMask = 0;
  BOOL ok = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof st);
  printf("insisting on them: %s (%lu)\n", ok ? "taken" : "refused", ok ? 0 : GetLastError());
  measure("1 ms timers insisted on, window hidden", 10);
  ShowWindow(h, SW_SHOWMINNOACTIVE);
  measure("1 ms timers insisted on, window minimized", 10);
}
