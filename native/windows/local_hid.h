#pragma once

#include <string>
#include <vector>

namespace ss {

struct LocalHidDevice {
  bool mouse;
  std::wstring name;
};

struct LocalHidList {
  bool ok = false;
  std::vector<LocalHidDevice> devices;
};

// Local display only. Windows can list several collections for one piece of hardware.
// No registration for input events, device identifiers or access to input reports.
LocalHidList listLocalHid();

}  // namespace ss
