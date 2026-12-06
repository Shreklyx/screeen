# Metal + HEVC checkpoint — 2026-12-05

## Implementation
- ScreenCaptureKit requests 8-bit video-range NV12 (420v) with Rec.709, even raster dimensions and a short capture queue. Captured IOSurface-backed CVPixelBuffers are submitted to hardware-required VideoToolbox HEVC Main without a CPU-side raw-frame conversion. This is a no-explicit-copy raw-pixel path, not proof that Apple frameworks never copy internally.
- VideoToolbox decoder requests hardware acceleration and returns two-plane NV12 IOSurface buffers when Metal initializes; the existing BGRA fallback is retained when it does not. CVMetalTextureCache creates Y (R8) and CbCr (RG8) textures directly from the decoded buffer. The fragment shader handles video range and SDR YCbCr matrices, bounded downsampling and letterboxing. Texture and pixel-buffer references remain live until GPU completion. This does not implement full HDR/BT.2020 gamut or transfer-function handling.
- FLAC, HEVC-only production video negotiation, browser multipart transport and the 3,000 Mbit/s maximum network target are inherited from the preceding HEVC checkpoint. Actual HEVC Main target remains capped at 800 Mbit/s or lower as hardware/network allows. Not a guarantee of 3 Gbit/s throughput or a global server egress limit.
- Explicit Objective-C++17 CMake configuration and separate GitHub Actions build/test workflow (no publication) added. No live service changed.

## Verification performed in Linux
- Portable CMake build and CTest: 9/9 passed.
- npm test: 41 passed, 8 blocked by missing ws dependency, 1 skipped. Offline npm ci failed because ws@8.22.0 was not cached.
- No macOS SDK or Apple GPU, Windows SDK or real WebCodecs hardware available here. The actual macOS compilation, Metal shader runtime compilation, color accuracy, GPU load, A/V sync, 4K120 and 3 Gbit/s throughput are not verified. Frame encode/decode completion waits remain; do not claim zero latency. Main10/HDR and 4:4:4 are not integrated. HEVC Main is lossy.

## Acceptance on M4
1. Run the Metal HEVC validation workflow, fix any macOS compiler or SDK errors, install its test app on M4. Grant screen recording permissions.
2. Test 1080p60, 1440p60, 4K60, then 4K120; native ↔ browser, native ↔ native, audio on/off. Verify video-range color ramps and known SDR test patterns, no washed-out black/white clipping, no texture errors, correct format negotiation.
3. Measure GPU/CPU/RAM, frame drops, encoder/decoder time, display latency p50/p95/p99, A/V drift and actual bandwidth. Repeat with multiple viewers and packet loss. Verify browser HEVC support on target devices. Complete the remaining HEVC_UPGRADE.md gates before merging or releasing.

Reference: Apple ScreenCaptureKit pixelFormat/colorMatrix documentation and WWDC22 Take ScreenCaptureKit to the next level (420v encoding path).
