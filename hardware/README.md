# Screeen physical USB HID proof of concept (RP2040)

**Status: source prototype, not a finished remote gaming integration.**

An RP2040 with native USB, e.g. Raspberry Pi Pico, plugs into the **Windows 10/11 gaming host**. It enumerates as its OWN physical USB composite device (CDC serial + HID mouse + HID keyboard). It does not and cannot become the already plugged-in mouse or reuse its hardware identity. No claim of Valorant/anti-cheat compatibility.

## Build and flash

Install Pico SDK and TinyUSB dependencies; set `PICO_SDK_PATH` to the SDK root. `cmake -S src/hardware/rp2040 -B build/hid -DPICO_BOARD=pico && cmake --build build/hid`. Hold BOOTSEL while connecting the Pico and copy the generated `screeen_usb_hid.uf2` to the RP2040 boot volume.

## Local smoke test (not remote control yet)

Install `pyserial` (`python -m pip install pyserial`). Find the device's CDC COM port in Windows Device Manager. Run:

`python src/hardware/bridge/serial_bridge.py --port COM5`

Then enter one JSON object per line, e.g. `{"type":"mouse","dx":5,"dy":0,"wheel":0,"buttons":0}` or `{"type":"keyboard","keys":[4]}` (HID key 4 = A), then `{"type":"release"}`. Test in Notepad, not in games. The device releases held inputs after 250 ms of inactivity; continuous held keys require state refresh at <250 ms intervals.

## Remaining integration required

The existing Screeen host must pass ONLY authenticated, explicitly approved control-session input to a locally running bridge; raw TCP/UDP input must never be accepted by the bridge. Add connection authorization, serial port selection, continuous held-state refresh, session disconnect release, exclusive owner control, hotplug handling, and actual two-computer testing. Preserve normal SendInput fallback for computers without this device. Do not impersonate an existing HID identity or bypass anti-cheat.

This hardware is an additional device: the existing physical mouse and keyboard remain connected and usable. RP2040 needs direct USB connection to the gaming host; the serial bridge runs on that host.

## Bridge update (December 2026)

The local bridge now requires an explicit `{"type":"enable"}` command before accepting input and `{"type":"disable"}` releases all controls. It refreshes held keys at 20 Hz, releases them after 1 second without input, and releases on process exit. **This is a local bridge prototype, not an integrated Screeen remote-session implementation.** Only feed this bridge from an authenticated, authorized local host component; do not expose its stdin to untrusted users. The RP2040 firmware has an independent 250 ms release watchdog.

Test with `python -m unittest discover -s src/hardware/tests -v` from the project root. For a live smoke test, first send `{"type":"enable"}` then input events. No RP2040 firmware compilation or hardware test has been performed here.
