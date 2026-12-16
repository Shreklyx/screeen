# Hardware HID implementation status

The optional RP2040 prototype has its own USB mouse and keyboard interfaces. The serial bridge clears cached input on timeout, deactivation and write failure. The firmware keeps each release pending until the corresponding endpoint accepts it. It also clears pending presses on disconnect, suspend or inactivity.

## Verified in this environment
- Ten Python unit tests for bridge packet encoding and state handling.
- A host-side C test exercises the firmware with a simulated clock and USB endpoints. It covers busy endpoints, rejected writes, release ordering, serial disconnects and timeouts.
- Both C sources passed a syntax check with TinyUSB 0.18.0 and 0.19.0 headers and a simulated board clock.

Run the isolated tests from the project root without attaching a device.

```sh
python3 -B -m unittest discover -s hardware/tests -v
cc -std=c11 -Ihardware/tests/mock hardware/tests/test_usb.c -o /tmp/screeen-usb-test
/tmp/screeen-usb-test
```

## Not yet implemented or verified
- Wiring the Screeen authenticated remote-control event stream to this local bridge.
- Building and flashing RP2040 firmware on physical hardware.
- USB host passthrough for an existing plugged-in physical mouse/keyboard.
- Windows 10/11 and macOS end-to-end video, audio and input testing.
- Valorant or other anti-cheat compatibility.

This hardware presents as a separate USB HID device, not as the identity of an existing mouse. Do not treat this source archive as a finished gaming release.
