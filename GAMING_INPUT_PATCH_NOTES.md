> Korábbi fejlesztési jegyzet. Az aktuális kiadás eredményei az [ellenőrzési jegyzőkönyvben](VERIFIED_STATUS.md) találhatók.

# Gaming input patch – Windows 10/11 + macOS

This source package retains the existing Windows Raw Input capture, relative movement, cursor locking, keyboard HID usage mapping, encrypted input transport, Windows SendInput injection, and macOS Quartz input path.

## Additional fixes
- Windows: when gaming cursor clipping fails, cancel capture and unregister Raw Input devices rather than entering a half-captured state.
- Windows: leaving ordinary desktop control no longer changes the global ShowCursor visibility counter. Gaming capture still restores cursor clipping and visibility on exit.

## Verification
- Local native input protocol test: passed (8000 relative events in simulated packet loss).
- Windows/macOS native builds, screen capture, audio, live connection, FPS and anti-cheat compatibility: **not tested here**.
- Raw Input reads local physical devices; Windows SendInput is software injection and is **not** physical USB input. No game-specific anti-cheat compatibility is promised.

## Next validation on real computers
Build the Windows native app and Mac native app following the project's build instructions; verify host approval, desktop mouse/keyboard, gaming relative mouse, exit with left Ctrl+left Alt, disconnect release, fullscreen, microphone and audio, then frame pacing on a LAN.
