# Screeen – HEVC-only upgrade checkpoint (2026-12-05)

> Superseded on 2026-12-11: the lossless picture (SLP1) is again an active, sharer-selected mode next to the H.265 default. See `AGENTS.md` and `CODEX_HANDOFF.md`. The HEVC work below still applies to the H.265 mode.

## User goal
HEVC/H.265 only for active video; FLAC audio retained. 3,000 Mbit/s maximum selectable network budget. Optimize architecture, fidelity, compression, audio, browser transport and latency. Do not claim a 10/10 release until measured and verified.

## Implemented source changes
- `native/mac/host_mac.mm`: hardware-required VideoToolbox HEVC Main encoder, real-time settings, no frame reordering, periodic/requested keyframes, Annex B packaging with VPS/SPS/PPS, bitrate updates, NV12 capture (see METAL_UPGRADE.md) and existing FLAC sender retained.
- `native/mac/player_mac.mm`: VideoToolbox HEVC decode, bounded access-unit parser, parameter-set format description, NV12 output for the Metal renderer (BGRA fallback), ordered bounded queue with keyframe recovery. No macOS SDK or device was available to compile/test this path.
- `native/windows/{host.cpp,nvenc.cpp,mfenc.cpp,encoder.h,player.cpp,player.h,main.cpp}`: connect existing NVENC and Media Foundation encoder code to HEVC Main; decoder MFT enumeration and HEVC input, bounded decoder queue. No Windows SDK or GPU was available to compile/test this path. MF encoder Annex B and parameter-set behavior must be checked on each vendor; do not assume every hardware MFT works.
- `native/core/{engine.h,engine.cpp}`: HEVC-only production capability negotiation, reject lossless switching for these clients; retain legacy codec fixtures; bounded four-access-unit producer queue with keyframe recovery after overflow; 3,000,000 kbit/s maximum accepted target and 800,000 kbit/s maximum HEVC Main target.
- `native/common/hevc_annexb.h`: bounded NAL parser and framing helpers.
- `public/app.js`: HEVC WebCodecs encoder/decoder capability probes; Annex B access units; bounded encode/decode queues, periodic and requested keyframes, congestion response using receiver reports, hardware preference (not proof of hardware), actual configured target in UI. Unsupported HEVC is reported instead of falling back to another codec.
- `public/direct-web.js`: protocol-compatible 64 KiB fragmentation (MEDIA/PART) and bounded ordered reassembly; incomplete frame discarded, ACK and keyframe recovery; reduced queue age thresholds and hard byte cap; remove redundant previous FLAC frame from TCP packets, not current sample bytes. Existing crypto WASM retained.
- `public/index.html`: 500/1000/3000 Mbit/s network-budget choices. Existing server relay code is unchanged; it already supports HEVC negotiation and PART forwarding. This is a per-stream configuration budget, not an aggregate egress limiter or a proven link throughput.
- `native/tests/hevc_annexb_test.cpp`, `test/browser-hevc-transport.test.js`: new regression coverage for Annex B framing, multi-part frames, missing parts, invalid counts, interleaved audio and removal of redundant TCP audio copies.

## Measured checks in Linux container
- `cmake -S native -B /tmp/screeen-build -DCMAKE_BUILD_TYPE=Release`, `cmake --build /tmp/screeen-build -j 8`, `ctest --test-dir /tmp/screeen-build --output-on-failure`: 9/9 passed (portable C++ only).
- `node --check public/app.js` and `node --check public/direct-web.js`: passed.
- `node --test test/browser-hevc-transport.test.js test/direct-audio.test.js test/ss-web.test.js test/pixel-lossless.test.js test/room-key.test.js`: 31/31 passed. These include the five new tests of production browser packet logic with stubbed socket/crypto boundary, not a browser or GPU codec session.
- `npm ci --offline --ignore-scripts --no-audit --no-fund`: blocked; ws@8.22.0 is not cached. `npm test`: 41 pass, 8 fail (all eight report missing ws), 1 skip. Actual relay integration remains unverified.
- Neither the macOS/Windows executables nor the Linux C++ relay were built/tested in this checkpoint; no actual browser HEVC capture, end-to-end video/audio synchronization, bitrate, quality, latency, or 3 Gbit/s tests. No deployment performed.

## Next acceptance gates (Codex)
1. Build on Apple Silicon M4 with the native SDK and on Windows with MSVC. Fix any compile errors, unsupported encoder properties, resource lifetime or driver issues. Verify actual 1080p60, 1440p60, 4K60, then 4K120 where hardware allows. The encoder currently uses Main 8-bit SDR; Main10/HDR and 4:4:4 are NOT implemented. Confirm each IDR carries its actual parameter sets. Verify Windows Media Foundation outputs Annex B; normalize driver-specific output or report it unsupported.
2. Install locked Node dependencies (`npm ci`), rerun all tests. Update the old SLP-specific browser and platform CI fixtures to HEVC capture/decoder sessions instead of deleting the tests. Test WebCodecs codec strings and Annex B on real supported Safari/Chromium devices. Unsupported devices must receive a clear error.
3. Run native ↔ browser, browser ↔ browser and native ↔ native real HEVC sessions; evaluate keyframe recovery under packet loss, malformed frames, slow viewers, multiple viewers and encrypted sessions. Validate frame pacing and A/V drift. The browser test added here is a packet-layer unit test only.
4. Quantify picture PSNR/SSIM/VMAF (with a known source and encoder output), original FLAC sample hashes, end-to-end latency p50/p95/p99, dropped frames, RAM, CPU and GPU load. Measure actual link and aggregate egress throughput independently; enforce aggregate rate limits if the server needs them. 3 Gbit/s is a network ceiling setting, not a guarantee or a codec target.
5. Migrate to C++ server only after parity and staging tests, preserve chat/auth/room/crypto behavior. Never change live services without authorization; no secrets or fake measurements.
