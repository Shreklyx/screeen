#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ss {

struct LocalHidDevice {
  bool mouse;
  std::wstring name;
  // Mouse metadata only. Vendor and product describe the model, not an individual unit.
  std::uint16_t vendor = 0, product = 0;
  // Maximum HID report sizes include the report ID byte. Unknown unless capsKnown.
  std::uint16_t inputBytes = 0, outputBytes = 0, featureBytes = 0;
  bool capsKnown = false;
  std::uint32_t buttons = 0;  // Windows mouse button count, zero when unavailable
  std::uintptr_t handle = 0;  // Raw Input handle for the current attachment only
};

struct LocalHidList {
  bool ok = false;
  std::vector<LocalHidDevice> devices;
};

// Local display only. Windows can list several collections for one piece of hardware.
// No event registration or report access. Paths and serial numbers are never returned.
LocalHidList listLocalHid();

}  // namespace ss
