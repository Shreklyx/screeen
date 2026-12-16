# Windows HID driver implementation plan (not yet implemented)

1. Create a KMDF software-enumerated device with VHF source support using the Microsoft WDK.
2. Define HID report descriptor for a relative mouse and keyboard; validate descriptor with HID tools.
3. Accept reports only from an authenticated, locally authorized Screeen host service; restrict device access using ACLs.
4. Validate report sizes, rates, input bounds, controller ownership, and replay sequence numbers in user mode before driver submission.
5. Send HID reports via VhfReadReportSubmit, with bounded queues and automatic all-keys-up on session loss.
6. Sign the driver using appropriate Microsoft driver signing procedures; test with Driver Verifier and HLK on Windows 10 and 11.
7. Integrate with the encrypted Screeen input receiver and explicit host consent UI.
8. Test Raw Input detection in a diagnostic application before testing games.

Do not patch Windows kernel or impersonate an existing physical USB device. Games may reject virtual devices.
