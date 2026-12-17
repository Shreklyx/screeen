#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../windows/local_mouse.h"
#include "../windows/own_presses.h"
#include <cassert>

// A precision touchpad's clicks name no device. Neither do the ones injected for the remote device, and those must
// never take the control away from it.
static void touchpad() {
  using namespace ss;
  using Mode = LocalMouse::Mode;
  using Action = LocalMouse::Action;
  LocalHidList devices{true, {{true,L"Mouse"}, {true,L"Touchpad"}, {false,L"Keyboard"}}};
  devices.devices[0].handle = 101;
  devices.devices[1].handle = kTouchpadHandle;
  devices.devices[1].touchpad = true;
  LocalMouse state{Mode::Reclaim};
  OwnPresses own;
  // raw input without a device, as the app takes it
  auto nameless = [&](unsigned down, bool marked) {
    return state.accept(devices,kTouchpadHandle,marked,false,0,0,false,own.others(down,marked),0,false);
  };
  assert(nameless(1,false) == Action::Revoke);
  assert(nameless(0,false) == Action::Ignore);

  // the mark comes back with ours
  own.listen();
  own.sent(1);
  assert(nameless(1,true) == Action::Ignore);
  assert(nameless(1,false) == Action::Revoke);
  own.sent(1);  // one on its way does not hide a click made here
  assert(nameless(1,false) == Action::Revoke);

  // … and if it did not, the count tells them apart
  OwnPresses bare;
  auto unmarked = [&](unsigned down) {
    return state.accept(devices,kTouchpadHandle,false,false,0,0,false,bare.others(down,false),0,false);
  };
  bare.sent(1);
  bare.sent(2);
  bare.listen();  // (sent before anybody listened: those do not come back)
  assert(unmarked(1) == Action::Revoke);
  bare.sent(1);
  bare.sent(1);
  bare.sent(5);
  assert(unmarked(1) == Action::Ignore && unmarked(1) == Action::Ignore && unmarked(16) == Action::Ignore);
  assert(unmarked(1) == Action::Revoke && unmarked(16) == Action::Revoke && unmarked(2) == Action::Revoke);
  bare.sent(3);
  assert(unmarked(4|1) == Action::Revoke);  // ours and somebody's in one report
  bare.sent(2);
  bare.refused(2);  // Windows did not take it: it does not come back
  assert(unmarked(2) == Action::Revoke);
  bare.sent(0);
  bare.sent(6);
  assert(unmarked(31) == Action::Revoke);

  // the half-minute test shows the touchpad as well
  state = LocalMouse{Mode::Probe};
  assert(state.accept(devices,kTouchpadHandle,false,true,3,-4,false,1,0,false) == Action::Display);
  assert(state.source == kTouchpadHandle && state.clicks == 1 && state.x == 3);

  // no touchpad here: what names no device is some other program's, not a click of somebody's
  devices.devices.erase(devices.devices.begin() + 1);
  state = LocalMouse{Mode::Reclaim};
  OwnPresses none;
  assert(state.accept(devices,kTouchpadHandle,false,false,0,0,false,none.others(1,false),0,false) == Action::Ignore);
}

int main() {
  touchpad();
  using namespace ss;
  using Mode = LocalMouse::Mode;
  using Action = LocalMouse::Action;
  LocalHidList devices{true, {{true,L"Mouse"}, {true,L"Mouse"}, {false,L"Keyboard"}}};
  for (unsigned i = 0; i < 3; ++i) devices.devices[i].handle = 101 + i;
  auto& first = devices.devices[0];
  assert(mouseDetails(first) == L"Nincs további eszközadat");
  first.vendor = 0x4ab;
  first.product = 0xC301;
  first.buttons = 5;
  first.inputBytes = 8;
  first.capsKnown = true;
  assert(mouseDetails(first) == L"VID:PID 04AB:C301   ·   5 gomb   ·   IN/OUT/F 8/0/0 B");
  LocalMouse state;
  auto button = [&](unsigned id, unsigned down, bool own = false, bool front = true) {
    return state.accept(devices,id,own,front,0,0,false,down,0,false);
  };
  assert(button(101,1) == Action::Ignore);
  state.mode = Mode::Probe;
  assert(button(0,1) == Action::Ignore);
  assert(button(103,1) == Action::Ignore);
  assert(button(104,1) == Action::Ignore);
  assert(button(101,1,true) == Action::Ignore);
  assert(button(101,1,false,false) == Action::Ignore);
  assert(state.source == 0);
  assert(button(101,1|4) == Action::Display);
  assert(state.clicks == 2 && state.lastButton == 3 && state.source == 101);
  assert(state.accept(devices,101,false,true,8,-7,false,0,-120,true) == Action::Display);
  assert(state.reading().find(L"ΔY -7") != std::wstring::npos);
  assert(state.wheel == -120 && state.horizontal);
  assert(button(102,16) == Action::Display);
  assert(state.clicks == 1 && state.lastButton == 5 && state.x == 0 && state.wheel == 0);
  assert(state.accept(devices,102,false,true,0,0,true,0,0,false) == Action::Display);
  assert(state.absolute && state.reading().find(L"X 0") == 0);
  state = LocalMouse{Mode::Reclaim};
  assert(button(101,1,true) == Action::Ignore);
  assert(button(101,0) == Action::Ignore);
  assert(button(103,1) == Action::Ignore);
  assert(button(0,1) == Action::Ignore);
  assert(state.accept(devices,101,false,false,-5,2,false,0,120,false) == Action::Ignore);
  for (unsigned i = 0; i < 5; ++i)
    assert(button(101,1u<<i,false,false) == Action::Revoke);
  assert(button(102,2) == Action::Revoke);
  assert(!state.source && !state.clicks && !state.x && !state.wheel);
  devices.devices.erase(devices.devices.begin());
  assert(button(101,1) == Action::Ignore);
  devices.ok = false;
  assert(button(102,1) == Action::Ignore);
}
