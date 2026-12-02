# Screeen Lossless Engine V0.2 — integrated development build

## Active paths
- Updated macOS, Windows and browser hosts emit independent SLP1 BGRA8 SDR frames. Mode 2 encodes literals, identical runs and identical previous-row pixels; mode 0 is raw fallback. No lossy fallback on the updated sharing paths. Updated receivers accept SLP1 and retain legacy H.264 decode compatibility.
- Native capture resolution by default; explicitly selecting a lower resolution changes the source raster. Browser capture can convert through an sRGB canvas. Pixel exactness refers to the codec input, not the physical monitor or original HDR content.
- 64 MiB uncompressed frame limit; 4K fits, 8K does not. 4K60 BGRA8 requires ~15.93 Gbit/s before compression and protocol overhead. Frame rate is reduced under the configured send budget rather than lowering codec quality. No guarantee of 60/120/240 FPS.
- 48 kHz audio, 60-sample packets (1.25 ms of samples): FLAC for exact 24-bit-grid samples, raw IEEE float32 otherwise; previous-packet redundancy when it fits. Native and browser capture or playback can still resample, mix or apply volume. No guarantee of device-to-device bit-perfect audio.
- Existing encrypted session transport retained. Independent video frames can skip missing older frames; send queues bounded and frame size limit increased. UDP and WebSocket paths retained. Server and all clients must be upgraded together for SLP1 and extended audio packet flags. No new cryptographic design or security audit.

## Build and verification
Native Linux core tests (no capture UI):

```sh
cmake -S native -B build-test -DCMAKE_BUILD_TYPE=Debug
cmake --build build-test -j
for t in pixel_lossless_test lossless_test audio_ring_test spatial_test crypto_test crypto_portable_test sscore_test; do ./build-test/$t || exit 1; done
node --test test/pixel-lossless.test.js
```

Mac: use macOS with Xcode command line tools and CMake; `cmake -S native -B build-arm64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64` then `cmake --build build-arm64 -j`. Grant Screen Recording permission. Windows: use Visual Studio C++/Windows SDK and CMake. Server: `npm ci` then `npm start`; configure existing environment variables as in original README. Rebuild the browser WebAssembly audio artifact using the existing native/web instructions if necessary (the original FLAC WASM ABI is retained; new raw packet handling is in JS).

## Limitations
Portable native core and codec tests can run on Linux. No macOS/Windows SDK or real capture/display/network benchmark was available in this environment. Native platform code is unverified on target hardware; actual browser streaming and server integration require testing. No signed binaries, GitHub push, GPU codec, complete zero-copy path, HDR/high-bit-depth video, 8K, or guaranteed zero latency. Zero end-to-end delay is physically impossible. SLP1 favors correctness and simplicity, not a proven fastest codec. Treat this as a development build, not a production release.

## V0.3 continuation
See `CODEX_HANDOFF.md` for the updated source status, native encoder optimization, C++/JS wire tests, actual benchmark measurements, verification limitations, and prioritized implementation plan. This does not supersede the V0.2 platform/HDR/latency limitations.
