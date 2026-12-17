> Korábbi fejlesztési jegyzet. Az aktuális kiadás eredményei az [ellenőrzési jegyzőkönyvben](VERIFIED_STATUS.md) találhatók.

# Screeen – macOS ↔ Windows 10/11 gaming deployment

## Supported source-code paths
- Windows 10/11: `native/windows/` uses `SendInput` for permitted remote control; Raw Input captures *local* physical mouse movement.
- macOS: `native/mac/` uses Quartz input events and requires Accessibility and Screen Recording permissions (and microphone permissions for capture).
- A Windows kernel driver is **not required** for the existing supported input path. Neither Raw Input nor SendInput can write events as if they originated from an already plugged-in mouse's USB hardware identity. No physical HID spoofing is implemented.

## Build and verification
1. Install Node.js 22+ and run `npm ci` in `src/` (network access needed).
2. Run `npm run check:platforms`, `npm run check:install`, and `npm test`.
3. Windows 10/11: install Visual Studio C++ Build Tools, CMake and Windows SDK; configure using the project's root CMakeLists.txt and compile on Windows. Windows 10 must meet the app's capture/codec feature requirements.
4. macOS: install Xcode command line tools and CMake; compile the macOS app on a compatible Apple Silicon Mac. Grant Screen Recording, Accessibility, and microphone permissions as needed.
5. Pair both computers using the app's existing server: compare the two codes and approve the pairing on the host. A paired device then controls the host without another question. Test Mac → Windows, Windows → Mac, Windows 10 ↔ Windows 11 separately.
6. In a non-competitive game, verify relative movement, hold/release of WASD, simultaneous clicks, cursor lock, fullscreen exit, microphone and audio selection, FPS and refresh-rate display, disconnection safety, and reconnection.

## Known limitations
- Native builds and end-to-end testing on macOS and Windows are required before claiming a working release.
- Some games accept only physical HID Raw Input or reject software-injected input. Do not circumvent anti-cheat protections.
- Monitor refresh rate (Hz) and video stream frame rate (FPS) are separate settings; showing the display Hz does not change it.
- Administrator/UAC/secure desktop may reject normal user-level injection.
