#include "pads_win.h"

#include <windows.h>
#include <xinput.h>

#include <chrono>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace ss {

namespace {

using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

GetStateFn xinput() {
  static GetStateFn fn = [] () -> GetStateFn {
    for (const wchar_t* dll : {L"xinput1_4.dll", L"xinput9_1_0.dll"}) // (Windows' own: 8 and later, then Vista's)
      if (HMODULE m = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        if (auto f = reinterpret_cast<GetStateFn>(reinterpret_cast<void*>(GetProcAddress(m, "XInputGetState")))) return f;
    return nullptr;
  }();
  return fn;
}

input::Event padEvent(int user, const XINPUT_GAMEPAD& g) {
  input::Event e;
  e.type = input::kPad;
  e.a = user;
  e.pad.buttons = g.wButtons; // (the same bits: the protocol uses XInput's layout)
  e.pad.lt = g.bLeftTrigger;
  e.pad.rt = g.bRightTrigger;
  e.pad.lx = g.sThumbLX;
  e.pad.ly = g.sThumbLY;
  e.pad.rx = g.sThumbRX;
  e.pad.ry = g.sThumbRY;
  return e;
}

} // namespace

bool PadReader::any() {
  XINPUT_STATE st{};
  if (GetStateFn get = xinput())
    for (DWORD u = 0; u < XUSER_MAX_COUNT; ++u)
      if (get(u, &st) == ERROR_SUCCESS) return true;
  return false;
}

PadReader::PadReader(std::function<void(const input::Event&)> send) : send_(std::move(send)) {}
PadReader::~PadReader() { stop(); }

bool PadReader::start() {
  if (running_) return true;
  if (!xinput()) return false;
  running_ = true;
  sent_ = 0;
  thread_ = std::thread([this] { run(); });
  return true;
}

void PadReader::stop() {
  running_ = false;
  if (thread_.joinable()) thread_.join();
  connected_ = 0;
}

void PadReader::run() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); // (input first: ahead of the picture's threads)
  // a 1 ms tick without changing the whole system's timer (high-resolution waitable timer, Windows 10 1803+)
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
  GetStateFn get = xinput();
  DWORD packet[XUSER_MAX_COUNT] = {};
  bool was[XUSER_MAX_COUNT] = {};
  auto nextCheck = std::chrono::steady_clock::now();
  bool present[XUSER_MAX_COUNT] = {};
  while (running_) {
    // (an empty slot is slow to ask: those only twice a second)
    const bool checkAll = std::chrono::steady_clock::now() >= nextCheck;
    if (checkAll) nextCheck = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    unsigned mask = 0;
    for (DWORD u = 0; u < XUSER_MAX_COUNT; ++u) {
      if (!present[u] && !checkAll) continue;
      XINPUT_STATE st{};
      const bool on = get(u, &st) == ERROR_SUCCESS;
      present[u] = on;
      if (on) mask |= 1u << u;
      if (on && (!was[u] || st.dwPacketNumber != packet[u])) {
        packet[u] = st.dwPacketNumber;
        send_(padEvent(int(u), st.Gamepad));
        ++sent_;
      } else if (!on && was[u]) { // gone: neutral there
        send_(padEvent(int(u), XINPUT_GAMEPAD{}));
        ++sent_;
      }
      was[u] = on;
    }
    connected_ = mask;
    if (timer) {
      LARGE_INTEGER due;
      due.QuadPart = -10000; // 1 ms
      SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
      WaitForSingleObject(timer, 5);
    } else {
      Sleep(1);
    }
  }
  for (DWORD u = 0; u < XUSER_MAX_COUNT; ++u) { // (no more reading: nothing stays held there)
    if (!was[u]) continue;
    send_(padEvent(int(u), XINPUT_GAMEPAD{}));
    ++sent_;
  }
  if (timer) CloseHandle(timer);
}

} // namespace ss
