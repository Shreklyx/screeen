> Korábbi fejlesztési jegyzet. Az aktuális kiadás eredményei az [ellenőrzési jegyzőkönyvben](VERIFIED_STATUS.md) találhatók.

# Screeen software-only gaming mode

No RP2040, USB bridge, kernel driver or extra hardware is required for the existing native input path.

## Windows host
`native/windows/inject.cpp` uses supported Windows `SendInput` for relative mouse movement, mouse buttons, wheel and keyboard scan codes. Relative mouse movements now request `MOUSEEVENTF_MOVE_NOCOALESCE` to reduce Windows mouse-message coalescing. This does **not** make the events physical HID Raw Input or guarantee game compatibility.

## macOS client
Use the existing macOS player and its input capture, connect to the Windows host, grant the app the permissions requested by macOS, and explicitly authorize control on the Windows host.

## Testing checklist
1. Build native host on Windows 10 and 11 using the repository build instructions.
2. Build the macOS player on a Mac with Xcode.
3. Test ordinary desktop pointer, mouse buttons, scrolling, WASD, and key releases on disconnect.
4. Test fullscreen, monitor selection, audio input/output selection, video encoding and latency with two real computers.
5. Report games that do not accept injected input as unsupported; do not bypass anti-cheat protections.

## Verification limits
This package has not been built or tested on Windows/macOS hardware in this environment. No claim of working Valorant Raw Input, zero latency or physical-device identity is made.
