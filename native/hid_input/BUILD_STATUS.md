# Screeen native HID progress — 2026-12-16

Implemented: HID mouse/keyboard report state, HID report descriptor (separate report IDs), serialized 16-bit relative mouse deltas, and local unit tests. These are transport-independent source components.

NOT implemented: Windows KMDF/VHF kernel driver, signed installation package, authenticated user-to-kernel service bridge, live Mac-to-Windows integration, Windows Raw Input end-to-end verification, and Valorant compatibility.

Building a real Windows VHF driver requires Windows 10/11, Visual Studio, Windows Driver Kit, signing and hardware/OS tests. The attached code cannot be installed as a driver. A VHF driver would enumerate a **virtual** HID device; it cannot masquerade as an existing physical mouse.

Run local tests on macOS/Linux: `c++ -std=c++17 -Wall -Wextra -pedantic native/hid_input/test.cpp -o /tmp/screeen-hid-test && /tmp/screeen-hid-test` and similarly `descriptor_test.cpp` from the `src` directory.
