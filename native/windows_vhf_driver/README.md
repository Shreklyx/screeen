# Screeen experimental Windows VHF source

This optional KMDF source declares a virtual keyboard and mouse. The device-local request handler checks report length, identifiers and reserved fields before calling `VhfReadReportSubmit`. Device initialization now requests automatic naming before assigning the access descriptor, as required by [Microsoft WDF](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdfdevice/nf-wdfdevice-wdfdeviceinitassignsddlstring).

The two desktop clients run independently of this prototype. The host uses Windows input services for paired remote events and the system HID stack for locally attached devices. There is no WDK build, signed driver package, INF, authenticated service bridge or device test. See [STATUS.md](STATUS.md).
