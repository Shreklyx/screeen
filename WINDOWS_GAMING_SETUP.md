> Korábbi fejlesztési jegyzet. Az aktuális kiadás eredményei az [ellenőrzési jegyzőkönyvben](VERIFIED_STATUS.md) találhatók.

# Screeen gaming: Windows setup and validation

This package contains source code, not a verified Windows binary.

1. On the host and viewer, install Node.js >=22. In this directory run `npm ci --no-audit --no-fund` (requires internet access).
2. Run `npm run check:install` and `npm test`. Do not treat missing dependencies as successful tests.
3. Build the Windows native application using `native/windows/CMakeLists.txt` and the documented Windows build prerequisites. Check compiler diagnostics on the actual Windows machine.
4. Start the server according to README.md, then run the native host and viewer. Share the intended monitor, compare the two codes and approve the pairing on the host. A paired viewer then controls it without another question.
5. Test mouse movement, buttons, keyboard down/up, Ctrl+Alt release capture, disconnect while holding W, fullscreen exit, microphone and system-audio selection, FPS selection, and reconnect.
6. Measure end-to-end video and input latency on the actual hardware and network.

Input uses Windows SendInput at the receiving end, not physical USB HID and not a spoofed existing mouse identity. Raw Input capture on the viewer does not guarantee Raw Input-only games will accept injected input. Do not circumvent anti-cheat. Display Hz measurement is approximate and does not change the monitor's refresh rate.

If a test fails, preserve its full output and the operating system/compiler version. Do not distribute as a validated release until native builds and two-machine tests pass.
