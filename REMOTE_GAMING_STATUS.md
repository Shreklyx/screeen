> Korábbi fejlesztési jegyzet. Az aktuális kiadás eredményei az [ellenőrzési jegyzőkönyvben](VERIFIED_STATUS.md) találhatók.

# Screeen remote gaming — implementation status

Supported source paths: Windows Raw Input capture (`native/windows/main.cpp`), Windows SendInput injection (`native/windows/inject.cpp`), macOS Quartz event injection (`native/mac/inject_mac.mm`), encrypted remote-control packets (`native/common/input.h`).

This patch adds protocol-level rejection of oversized, null, and invalid-timestamp input packets. `bash scripts/test-input-local.sh` passes on Linux (8000 movements under a bounded simulated 30% packet loss; this is not a real-world latency or reliability benchmark).

**Not implemented:** impersonating the USB identity of an already attached physical mouse or keyboard; this is not possible with ordinary Windows Raw Input/SendInput APIs. No kernel driver was added. This package has not been built and tested on Windows 10, Windows 11, or macOS hardware in this environment. Game/anti-cheat compatibility, microphone, fullscreen, and actual two-computer streaming are unverified.

## Next steps on actual machines

1. Build the Windows native host and macOS/Windows viewer using the repository build instructions.
2. Start a host session and approve the pairing of the controlling device; once paired, it is not asked about again. Confirm viewer-only links cannot send input.
3. Test mouse movement, buttons, scrolling, WASD, focus loss, disconnect and forced release of held keys.
4. Test audio input/output selection, fullscreen exit, FPS and display refresh separately.
5. Measure end-to-end video and input latency on the target network; do not assume zero latency or 1000 Hz delivery.
