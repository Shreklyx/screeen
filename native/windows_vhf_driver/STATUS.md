# VHF report submission update (source only)

Added a restricted KMDF IOCTL path for 7-byte mouse and 9-byte keyboard HID reports, using VhfReadReportSubmit. Device permissions are limited to SYSTEM and Administrators. This is a **virtual** HID device, not a physical mouse.

**Not yet complete:** Windows WDK build and driver signing, PnP root-enumerated device installation/INF, verified user-mode device discovery and authenticated host service, Mac network integration, and real hardware tests. No Valorant/Vanguard compatibility is claimed.

The IOCTL is intended to be called only by a trusted local service after authenticated session authorization; never expose it directly to the network. Test in an isolated Windows VM before installation.
