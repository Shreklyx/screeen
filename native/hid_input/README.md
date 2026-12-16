# Screeen custom HID input layer (source prototype)

This module converts authenticated Screeen input events into standard HID mouse and keyboard reports. It supports relative motion, five mouse buttons, keyboard HID usages/modifiers, 6-key rollover, state snapshots and emergency release.

Build/test on macOS, Linux or Windows with C++17:

```sh
c++ -std=c++17 -Wall -Wextra -pedantic native/hid_input/test.cpp -o hid-test && ./hid-test
```

**Not a functioning Windows HID driver.** A Raw Input-visible Windows device would require a separately developed and signed KMDF/VHF driver using the Windows Driver Kit, device security, IOCTL validation, report queues and robust disconnect handling. That driver must be built and tested on Windows. The existing remote host still uses SendInput; this module is not wired to live network sessions.

A VHF device would be **virtual**, not the same physical mouse already connected to the host. A custom API or kernel patch cannot make network input originate from that physical mouse. No guarantee of Valorant/Vanguard compatibility; do not bypass anti-cheat.
