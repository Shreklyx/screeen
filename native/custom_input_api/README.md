# Screeen Custom Input API (prototype)

Standalone C++17 session API for permission-gated remote input events. It reuses `native/common/input.h` event types. It provides controller authorization, input validation, and releases held buttons/keys on revocation or timeout.

## Build and test

`c++ -std=c++17 -Wall -Wextra -pedantic native/custom_input_api/test.cpp -o /tmp/screeen-api-test && /tmp/screeen-api-test`

## Integration still required

Wire `Session::submit` to the authenticated/decrypted existing INPUT receiver, and its callback to the existing platform-specific Windows/macOS injector. Call `grant` only after host consent, `tick` periodically, and `revoke` on disconnection. Never expose the API as an unauthenticated network endpoint. This module is **not yet connected to the live app**.

This API does not write into an existing physical mouse's USB data stream and cannot turn remote packets into physical Raw Input without a HID device. Windows games may reject software-generated input. No anti-cheat compatibility claim is made.
