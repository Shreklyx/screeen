> Korábbi fejlesztési jegyzet. Az aktuális kiadás eredményei az [ellenőrzési jegyzőkönyvben](VERIFIED_STATUS.md) találhatók.

# Gaming controls patch

Added microphone device refresh button, explicit fullscreen exit button, fullscreen state synchronization, and an approximate browser display refresh-rate indicator. Existing microphone source selection, audio sharing, volume, FPS selector, and remote input remain unchanged.

Limitations: refresh rate is estimated from requestAnimationFrame, not monitor EDID. This patch does not change host display refresh rate or add a physical USB HID input backend. Windows game compatibility and native builds have not been verified.
