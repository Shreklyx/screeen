#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../windows/local_mouse.h"
#include <cassert>

int main() {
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
