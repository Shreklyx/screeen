# Screeen Lossless Engine — Codex handoff (V0.3)

**Last updated:** 2026-12-02. **Status:** development source, not a production-ready release.
**Upstream:** https://github.com/Shreklyx/screeen.git
**Base:** the user-supplied `screeen-lossless-engine.zip` (V0.2); this archive contains the additional V0.3 changes. Continue from THIS working tree, not a fresh upstream checkout. No upstream commit or push was performed.


## 0. NEW USER REQUIREMENTS — separate SSH deployment and shared C++ engine

The user added that the application runs on a separate server reachable via SSH, and the website must also use C++. Treat this section as an extension of the earlier lossless-only requirements. **Target design, not implemented or deployed in this update.** The server address, SSH account, OS, domain confirmation, deployment directory and access permissions have not been supplied. The existing configuration defaults to `mozizas.hu`; do not assume that DNS or the live server belongs to the user or is already accessible.

### Target architecture

- **Native macOS/Windows:** keep the existing C++ core, optimize for Apple Silicon M4 first, then Windows. Share codec/protocol tests with the website.
- **Browser:** use the same C++ lossless image/audio/crypto core compiled to WebAssembly, with SIMD when supported. Keep HTML/CSS and minimal JS for DOM, permission prompts, capture, WebSocket/WebTransport, Web Audio/AudioWorklet, and GPU presentation. Browser APIs constrain source fidelity, available transport and zero-copy. Do not promise arbitrary native UDP sockets in the browser, true zero-copy or bit-perfect hardware output.
- **Separate Linux server:** target a native C++ signaling/HTTP/WebSocket/UDP relay backend (C++20 or later where supported). This is a proposed interpretation of the user's C++ requirement, not an already completed migration. Keep Caddy TLS termination and coturn where needed. Relay ciphertext without transcoding, decrypting media or storing it by default. Preserve room/chat/authentication/persistence, reconnect, health endpoints, rate limits, protocol compatibility and security controls. Use the existing Node server as the behavioral reference until C++ parity is verified; do not remove it prematurely. No need for Metal/GPU on a relay-only Linux server.

### P0-WEB — move the web media hot path to shared C++

1. Existing `native/web/ss_web.cpp`, `native/web/build.sh`, `public/ss-web.js` and `public/ss-web.wasm` already expose C++ FLAC, spatial audio and cryptographic functions. Image SLP1 currently lives separately in `public/pixel-lossless.js`; it is not yet a C++ WASM image codec.
2. Add bounded C ABI encode/decode functions for SLP1 using `native/common/pixel_lossless.{h,cpp}`. The current WASI build uses clang with `-nostdlib++`; inspect the codec's standard-library dependencies. Either refactor to a shared portable allocation/buffer interface or deliberately adopt a pinned WASM C++ toolchain with the required runtime. Avoid two independent production codecs.
3. Rebuild the actual WASM artifact and JS wrapper, integrate into browser host/viewer and use reusable buffers, workers and optional SIMD. No hidden lossy fallback. Feature-detect shared memory/threads; test COOP/COEP/CSP and the existing app before enabling them. Verify strict lossless sample and pixel round trips in actual browsers and cross-language golden tests. Keep JS reference implementation for tests or explicitly verified lossless fallback only.
4. Extend `.github/workflows/web.yml` paths to include the pixel codec sources and add WASM codec reproducibility, bounds tests and browser integration tests. Benchmark end-to-end before claiming speed. Preserve the existing cryptography semantics and test vectors; do not invent new crypto.

### P0-SERVER — remote access and deployment safety

- Ask only for SSH hostname/IP, username, port if non-default, OS if known, and deployment directory/domain if known. Use the user's local SSH agent or existing authorized key; never put private keys, passwords, `.env` values or tokens into chat, Markdown, commits, shell history or deployment archives. Verify the server host key through a trusted channel. Do not disable SSH host-key checking.
- Run Codex in the local project with terminal/network permissions needed for SSH, or on an authorized server shell if supported. Chat has not connected to the server. No deployment, server discovery or remote changes have been performed. A GitHub connection is not an SSH connection.
- Read-only inventory first, after user authorization. Example (replace placeholders; no credentials embedded):

```bash
ssh -p 22 USER@SERVER
# On the remote server, read-only inventory:
uname -m
cat /etc/os-release
id
df -h
free -h
ss -lntup
docker compose version
docker ps --format 'table {{.Names}}\t{{.Ports}}\t{{.Status}}'
```

- Inspect the real deployment directory and version, existing reverse proxy, firewall, DNS, compose configuration and persistent volumes. Do not print secret contents. Native clients currently hardcode `https://mozizas.hu` in `native/mac/main_mac.mm` and `native/windows/main.cpp`; introduce validated HTTPS endpoint configuration if a different domain is required. Keep defaults and compatibility until domain is confirmed.
- **Warning:** existing `deploy/install.sh` can stop other Docker services on ports 80/443, change firewall/kernel settings and pull upstream code. Do NOT run blindly, including with `ASSUME_YES=1`. Do not replace the live server, stop other services, change DNS/firewall or use sudo without explicit authorization. Do not use `docker compose down -v`. Protect room data and signing keys.
- Build/test from this V0.3 archive, not a fresh upstream checkout. Stage versioned releases separately, preserve the current `.env` and persistent data outside release archives; prepare a backup and rollback before any cutover. Use a staging endpoint or isolated local bind with nonconflicting ports. Test TLS, `/healthz`, auth, room persistence, native/browser compatibility, encrypted UDP/WSS, restart and rollback. Promote only after successful checks and user approval.
- Existing compose stack uses Caddy 80/443 TCP (and 443 UDP), app internal 8080, direct UDP 3479, coturn 3478 and configurable UDP relay range (default 49152–50151). These are repository defaults, not observations of the live server. Expose only necessary services; preserve SSH access and avoid exposing internal HTTP or secrets.

### P1-SERVER — native C++ backend migration

- Inventory routes, WebSocket messages, UDP packet format, authentication/session lifecycle, rate limits, trust-proxy behavior, persistent room state and tests in `server/server.js`, `server/direct-relay.js`, `server/own-crypto.js` and `test/`. Establish a differential Node-vs-C++ integration test baseline first.
- Implement the Linux native backend in an isolated `server-cpp/` target with CMake, using a maintained audited HTTP/WebSocket/TLS/networking stack as needed. Use bounded buffers, asynchronous I/O, per-peer backpressure, fair scheduling with audio/control priority and strict protocol limits. Reuse shared validated core where appropriate. Maintain the existing E2EE model; relay encrypted media without re-encoding. Avoid homegrown replacement crypto.
- Add native server container build, non-root runtime, health/readiness endpoints, graceful shutdown, persistent-data compatibility, metrics without personal media/keys, and staging compose configuration. Differential tests and real native/browser sessions must pass before replacing Node in production. Test malicious/truncated/oversized frames, slow consumers, reconnects, and multiple rooms. Measure real relay throughput and latency, not hypothetical speedups.

### Completion criteria and Codex instructions

Start with the existing P0 portable/native verification, P0-WEB and read-only P0-SERVER inventory once access is authorized. Then P1 transport/latency and C++ server parity. Do not deploy just because a build succeeds. Continue remaining HDR/high-bit-depth/audio tasks. Update `CODEX_HANDOFF.md` with actual commands, results, blockers, modified paths and remote release identifier (never secrets). Preserve strict lossless-only policy and report unsupported modes or dropped samples/frames. Zero physical latency is impossible. No code change, server connection, or test run was made in this documentation-only update.

## 1. User's requirements (highest priority)

- Preserve the original Screeen application, UI, rooms, chat, server, encrypted transport and existing platform features where possible.
- Deliver the best possible picture and sound using **strictly lossless** media transport. Never silently substitute H.264, HEVC, AV1, Opus or another lossy mode. A codec's name is not proof of losslessness. If lossless bandwidth cannot be sustained, prefer explicitly reported frame skipping/limited FPS or a clearly reported inability to stream. Never silently lower the raster size, bit depth or chroma fidelity.
- Minimize capture-to-display and audio-to-speaker latency; literal zero latency is physically impossible. Measure distributions and report the real results rather than promising a specific number. Focus first on the user's Apple Silicon M4 Mac, then Windows and browsers.
- Future target: native RGB 4:4:4, HDR and high bit depth (only where capture/display API preserves them), 4K/5K/8K and high FPS where hardware/network actually permits, original audio sample rate and precision, GPU-assisted paths, platform compatibility. These are targets, not implemented claims.

## 2. Current source architecture and status

| Path | Current state |
|---|---|
| `native/common/pixel_lossless.{h,cpp}` | SLP1 independent BGRA8 SDR frames; 13-byte header (`SLP1`, LE width/height, mode), mode 0 RAW, mode 1 legacy RLE, mode 2 row-local literal/repeat/previous-row-copy tokens. Limit 64 MiB uncompressed. V0.3 fast path for identical rows; unchanged wire format. |
| `public/pixel-lossless.js` | Matching JavaScript implementation; V0.3 aligned 32-bit pixel equality with byte fallback, stricter malformed-size rejection. |
| `native/mac/host_mac.mm`, `player_mac.mm` | ScreenCaptureKit BGRA capture, CPU SLP1 encoder, decoder copies into CVPixelBuffer/IOSurface before display. Source integrated in V0.2, not built or run on macOS here. |
| `native/windows/host.cpp`, `capture.cpp`, `player.cpp` | D3D capture and readback, SLP1 CPU codec, upload to RGB texture. Source integrated, not built or run on Windows here. |
| `public/app.js`, `public/direct-web.js` | Browser RGB capture/SLP1 decoding and transport. Canvas fallback can change source color representation. No live browser verification. |
| `native/common/flac_sender.h`, `audio_ring.cpp`, `lossless.cpp`, `public/direct-audio.js` | V0.2 FLAC for exact 24-bit-grid samples; raw IEEE float32 LE otherwise; previous-packet redundancy. Nominal 48 kHz, 60-sample (1.25 ms) packets. Capture, mixing, playback, resampling, spatial effects and loss concealment may change samples. |
| `native/core/engine.cpp`, `direct.cpp`, `direct.h` | Existing native session, encrypted UDP, FEC/NACK, WebSocket fallback, independent frame signaling, queue limits. Large frames need careful scheduling. Not a new transport or security audit. |
| `server/server.js`, `server/direct-relay.js` | Existing signaling and relay; V0.2 larger direct WebSocket message size. All participants should use upgraded versions. |
| `native/CMakeLists.txt`, `.github/workflows/native.yml` | V0.3 CTest registration for seven portable tests; codec test added to Linux/Windows/macOS existing CI core-test sections. CI has not run. |
| `native/tests/pixel_lossless_test.cpp`, `test/pixel-lossless.test.js` | V0.3 shared byte-exact golden fixture, aligned/unaligned input, malformed and truncated token tests. |
| `native/tests/pixel_lossless_bench.cpp` | New synthetic benchmark verifies exact decoded pixels and reports median encode/decode time and wire bytes. |

Legacy H.264 receiver paths remain in source; do not describe the entire product as strictly lossless until strict negotiation and receiver policy are enforced. The new SLP1 host paths are intended to be lossless relative to their BGRA8 input, not necessarily the original physical display/HDR raster. Audio recovery tests are limited scenarios, not proof of guaranteed loss-free networks.

## 3. V0.3 work completed in this turn

1. Native encoder compares identical scanlines with `memcmp` and emits the same row-copy tokens without per-pixel comparisons. No wire protocol revision.
2. JS encoder compares aligned BGRA samples via `Uint32Array`; retains byte fallback for unaligned buffers. JS decoder now rejects mode 1 sizes not divisible by 5 and mode 2 sizes equal to or above raw size, matching native checks.
3. Native and JS tests verify a common 65×2 golden wire frame including a 64-pixel token boundary, truncation and invalid references/tokens. Native tests cover widths 63/64/65 and padded rows.
4. Added portable CTest entries, codec CI test invocations, and reproducible C++ benchmark.

### Measured results on Linux x86_64 (AMD EPYC 9V74, not Apple M4)

`c++ -O3`, 3840×2160 BGRA8, one warmup, seven measured iterations, median milliseconds. Synthetic sources, not actual screen capture or network tests.

| Pattern | V0.2 encode | V0.3 encode | V0.2 decode | V0.3 decode | Encoded bytes (unchanged) |
|---|---:|---:|---:|---:|---:|
| Flat | 3.89 | 1.49 | 4.63 | 4.20 | 129853 |
| Synthetic desktop blocks | 3.64 | 1.62 | 2.54 | 2.66 | 148513 |
| Random noise | 18.51 | 21.18 | 2.09 | 2.34 | 33177613 |

This is one local benchmark, not a general speed guarantee. Identical-row workloads improved, noise was slower in this sample. Re-measure on M4 and use realistic game/video/desktop recordings before adopting additional optimizations. No end-to-end delay, GPU usage or production bandwidth has been measured.

### Actual verification in this turn

- Linux Debug build: successful. CTest: **7/7 passed**, including pixel, FLAC, audio ring, spatial, crypto hardware/portable and core.
- Node.js v22.16.0 focused SLP1 tests: **7/7 passed**.
- Full `npm test`: **32 passed, 7 failed, 1 skipped (40 total)**. All seven failures were blocked by missing package `ws` (including server suite and WebSocket/browser transport tests). Offline `npm ci` failed with ENOTCACHED for `ws@8.22.0`. Do not claim the full suite is green; restore dependency in a network-enabled environment and rerun. No package version was changed.
- No macOS SDK, Windows SDK or real capture device available. Native platform builds, real sharing, CI and GUI not verified. No signed binaries or deployment created.

## 4. Start Codex here — build and reproduce first

Run in the extracted archive root. Inspect `README.md`, `LOSSLESS_ENGINE.md`, this handoff, the relevant source files and existing workflows. Preserve user changes. Create a local Git branch or checkpoint if a Git repository is available. If absent, initialize only with user permission or preserve a clean baseline copy. Do not overwrite or push to upstream automatically.

```bash
# Portable build and tests
cmake -S native -B build-test -DCMAKE_BUILD_TYPE=Debug
cmake --build build-test -j
ctest --test-dir build-test --output-on-failure
node --test test/pixel-lossless.test.js
# With internet access, install the locked dependency and run the complete web/server suite
npm ci
npm test
# Benchmark separately in Release mode
cmake -S native -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target pixel_lossless_bench -j
./build-release/pixel_lossless_bench 3840 2160 7
```

On the user's M4 Mac, with Xcode command line tools and CMake installed:

```bash
cmake -S native -B build-arm64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build-arm64 -j
ctest --test-dir build-arm64 --output-on-failure
./build-arm64/pixel_lossless_bench 3840 2160 15
open "build-arm64/mac/Screen Share.app"
```

Start the server separately (`npm ci`, then configure `.env.example`/README settings and `npm start`); grant Screen Recording and appropriate audio permissions. Do not disable macOS security. Test on a trusted local network before WAN deployment.

## 5. Prioritized remaining implementation tasks

### P0 — Make the integrated application verifiably functional

- Build and run the M4 host and viewer; fix compiler and capture/playback bugs in `native/mac/`. Run Windows builds with MSVC and Windows SDK; real browser tests with supported APIs. Do not infer success from portable compilation.
- Repair legacy CI smoke tests and `native/tests/ss_cli.cpp`: current native workflows still contain `from-app.h264` and legacy encoded-media checks; inspect and update relevant assertions to test real SLP1 bytes, timestamps and decoded pixel hashes while retaining legacy compatibility tests separately. Verify native-native, native-browser, browser-native, browser-browser, UDP, WebSocket and relay.
- Add strict lossless capability/version negotiation and receiver enforcement: explicit opt-in for any legacy lossy playback, otherwise reject incompatible sessions. Check `engine.cpp`, `direct.cpp`, `public/app.js`, signaling and UI. Remove misleading labels. Never silently convert or degrade media. Rejection, skipped frames and unsupported formats must be visible to users.
- Restore full `npm ci`/`npm test` and run CI on real supported OSs; fix all actual failures. Add integration fixtures for high-entropy frames and backpressure. Keep the existing crypto protocol and test vectors intact.

### P1 — Improve latency and throughput without losing a pixel

- Profile M4 capture, encode, packetization/encryption, network queue, decode, GPU presentation and audio separately using monotonic timestamps. Record p50/p95/p99, dropped frames, sustained FPS, CPU/GPU/memory, and bytes/sec. Compare localhost and real LAN/WAN; no invented metrics.
- Optimize `pixel_lossless.cpp` using measured CPU profiling, NEON/Accelerate/portable SIMD and worker parallelism where advantageous. Investigate high-entropy raw fallback without doing a full unsuccessful compression pass (an early heuristic must preserve every byte; quantify bandwidth tradeoff). Benchmark noise and motion as well as static rows; keep wire interoperability and regression tests.
- macOS: investigate `CVPixelBufferPool`, IOSurface/Metal texture reuse, `CVMetalTextureCache`, direct decode into caller-provided bounded row-strided buffers, and native capture without unnecessary CPU readback. Windows: staging ring and texture reuse. JS: workers, transferable buffers and GPU rendering; do not claim zero-copy unless measured and demonstrated.
- Transport: current independent video UDP packetization constructs large frame bursts; audio and control must not starve. Review `DirectEndpoint::sendMedia`, `drain`, pacing, queue/reassembly limits, FEC, NACK and TCP head-of-line blocking. Implement bounded, fair per-peer scheduling with explicit dropped-frame counters, audio priority, cancellation of stale video, packet-loss tests, and exact-frame integrity. No packet repair can guarantee recovery under arbitrary loss.
- Add real transport benchmark and loss/reordering/slow-client matrix. Maintain authentication, encryption, bounded allocations and timeouts. Review the 64 MiB frame cap, 16-bit fragment count, server/WS limits, reassembly and FEC before raising any limits; don't merely increase constants.

### P2 — High bit depth/HDR/8K and audio fidelity

- Define a versioned negotiated frame format (e.g. SLP2) with explicit pixel layout, stride-independent dimensions, bit depth, color primaries, transfer function, range and HDR metadata. Keep SLP1 compatible. Develop exact round-trip tests with 10/12/16-bit and floating-point fixtures before platform integration. Avoid any unintended YUV subsampling, tonemapping, gamma conversion or alpha premultiplication. Do not claim HDR where the capture or display path cannot preserve it.
- 8K BGRA8 is ~132.7 MB per raw frame, beyond current limit. Design bounded tiled/chunked streaming and validation with frame/tile identities, version negotiation and independent recovery; test memory budgets and network overhead. 4K60 raw BGRA8 requires ~15.93 Gbit/s excluding overhead, so realistic WAN settings must report limitations.
- Audio: inspect capture and output format negotiation, 48 kHz resampling, channel maps, audio ring, playback device output, volume, spatial/crossfade/gap concealment. Implement opt-in processing vs strict unmodified-sample mode. Negotiate original source rates/sample representations and use exact PCM/FLAC as appropriate; test 44.1/48/96/192 kHz and supported channel layouts, sample hashes, ordering, drift, signed zero/edge cases and missing packet reporting. No guarantee of bit-perfect playback through OS mixers or hardware that cannot support the format.
- Test A/V synchronization and buffer limits under jitter, packet loss and clock drift. For strict fidelity, report unavailable audio samples rather than claiming synthesized silence/crossfade is bit-perfect.

### P3 — Release readiness

- Run cross-platform CI, address sanitizers/fuzzing of SLP1/SLP2 and untrusted network messages, regression tests, memory/CPU profiling, security review of the existing cryptography and protocol, permission checks, packaging/signing and user-visible capability/quality status.
- Record benchmark results per hardware/configuration and actual limitations; only mark a feature complete when its relevant tests pass. Do not replace real implementations with mocks, speculative performance promises or cosmetic UI labels.

## 6. Codex task instruction (copy/paste)

> Continue development of this Screeen Lossless Engine V0.3 working tree. Read `CODEX_HANDOFF.md`, `LOSSLESS_ENGINE.md`, and `README.md` first. Read section 0 for the new SSH/server and C++/WASM requirements. Execute P0 then P1 in small tested increments, focusing on the Apple Silicon M4 target, without removing existing application features. The user requires strictly lossless video and audio, no silent lossy fallback, and the lowest measurable latency possible. Never promise zero latency or claim untested platform support. Restore and run tests, implement actual code, measure baseline versus changes, fix regressions, and update this handoff after each milestone with modified files, commands, measured results, blockers and next steps. Continue with high-bit-depth/HDR/8K and native audio fidelity only once the baseline is working. Do not push changes remotely or overwrite unrelated user work without permission.


## 2026-12-02 — Baseline reproduced (milestone 1)

The supplied ZIP remains the immutable checkpoint. Ran the baseline in a separate clean extraction on Linux x86_64, GCC 14.2, CMake 3.31.6, Node v24.22.3. No Git history was present. `cmake -S native -B /tmp/ss-base-debug -DCMAKE_BUILD_TYPE=Debug`, `cmake --build /tmp/ss-base-debug -j3`, and `ctest --test-dir /tmp/ss-base-debug --output-on-failure` passed 7/7. `npm ci --no-audit --no-fund` installed the locked dependency. `npm test` passed 57, failed 0, skipped 1 (coturn unavailable). No Apple or Windows SDK is installed. No user's SSH config directory or agent socket was present and OpenSSH system config had no named destination. Remote identity and staging are pending the user's connection.

## 2026-12-02 — SLP2 bounded tile codec (milestone 7, portable portion)

Added `native/common/pixel_tiles.{h,cpp}`, a C++ codec with independent 128×128 raw tiles, an explicit negotiated-format input, frame IDs, layout, alpha, range, transfer, primaries and optional static HDR metadata. The receiver writes one caller-owned surface, accepts reordered tiles, counts abandoned incomplete frames, rejects mismatches and never signals completion with missing tiles. The transport must authenticate each packet before passing it in. Existing SLP1 limits remain in force.

Compiled `native/tests/pixel_tiles_test.cpp` with GCC 14.2 -O2 and ran all six positive cases and rejection checks. 8K RGBA16F reassembled 2,040 tiles in reverse order, with all 265,420,800 pixel bytes identical and padding untouched. Also checked BGRA8, RGB10A2, RGBA12in16 and RGBA16 fixtures. No physical HDR capture/display, packet-loss recovery on a WAN, or sustained 8K framerate was measured. Do not select or advertise this format on an endpoint without compatible capture, transport and presentation.

### Strict media negotiation and browser-to-native verification — 2026-12-02

- Updated server/server.js, native/core/engine.{h,cpp}, public/app.js and native/windows/player.cpp. The browser/native baseline profile is `slp1-flac-f32-v1`. The host checks join capabilities, requests a per-viewer media session and verifies the answer. The viewer verifies the offer. Node validates the profile, codec, session tag and UDP session identity during signaling. Legacy room members can still use chat. Incompatible media generates an unsupported/failed message; old H.264 payloads cannot reach the browser or Windows player through this path. The encryption/key exchange is unchanged. The SLP1 web host accepts packed 8-bit RGB from the browser track, preserves the visible raster and rejects explicit incompatible color metadata, transforms, resizes and YUV instead of converting them. The browser/OS may have chosen the capture representation first.
- `node --test test/server.test.js` passed **19/19**, including old viewer refusal, incorrect codec, stale answer and missing profile in the answer, valid offer/answer, access control, chat and persistence.
- `python test/browser/to_native.py /tmp/ss-dev/ss-cli` passed on Chromium 156.0.8078.79 on this Linux host. The share button used a generated 257×129 BGRA track in place of the permission picker; the app's capture, C++ WASM worker, signaling, encrypted WebSocket, native C++ decoder and pixel SHA-256 ran normally. 73 received/decoded independent frames in a six-second viewer session, zero pixel errors, first decoded pixel SHA-256 `f7412dc3fa86cf348475392cbbd5c6c289c1c381dc97baa30c8bf5235c730e26` matched the source, ChaCha20-Poly1305. No audio in this video fixture. This experiment measured neither OS screen-capture fidelity nor panel latency. Real device capture, dynamic HDR and cross-platform display checks remain.

## Milestone 5 — encrypted transport scheduling, 2026-12-02

The production lossless UDP sender now allocates fragment bodies as pacing credits become available. Every peer can finish one active frame and retain the newest waiting frame. Superseded waiting frames release their shared payload immediately. Audio/control bypass the video queue, repairs consume pacing credits, and each peer yields after 64 datagrams per drain. Each sender retains at most 128 completed independent frames totaling up to 64 MiB + 13 bytes per peer for NACK repair, in addition to the active and waiting frames. Sequence numbers are allocated when an independent frame starts on that peer. The FEC parity for a group can follow its fragments immediately. A bounded capture-to-network audio queue counts overflow. The desktop and web host viewer lists expose cumulative sender-side dropped frames and audio blocks.

Native UDP reception validates individual fragments, negotiated-independent flags for a frame, FEC range and size, caps declared reassembly payload capacity at 96 MiB per peer (plus metadata, parity, final assembly and decoder allocations), bounds outstanding NACKs and expires abandoned fragments. Browser WebSocket receivers require complete single-message media and release it after synchronous delivery. Native/browser WebSocket senders count independent frames skipped due to backpressure. TCP head-of-line blocking remains inherent in whole-frame WebSocket transport.

Changed `native/core/direct.{h,cpp}`, `native/core/engine.cpp`, `native/tests/core_test.cpp`, `public/direct-web.js`, `public/app.js`, `native/mac/main_mac.mm` and `native/windows/main.cpp`. Linux Release validation used `cmake -S native -B /tmp/screeen-transport -DCMAKE_BUILD_TYPE=Release`, `cmake --build /tmp/screeen-transport --target sscore_test -j4` and `/tmp/screeen-transport/sscore_test`. The core executable passed the existing crypto, packet and loopback cases and new independent tests for AEGIS/NACK and ChaCha/FEC. Under a synthetic ten-frame burst both delivered the 2 MiB active frame, discarded eight stale waiting frames, delivered frame 9, reported eight drops, delivered the audio packet before the 2 MiB frame completed, and compared every delivered video byte. The NACK case withheld an original fragment until retransmission after its successors; the FEC case discarded the original fragment and retransmissions. `node --test test/direct.test.js` passed 15, failed 0, skipped 1 (coturn unavailable), including relay backpressure and Node-hosted browser adapter tests.

Same-process encrypted UDP loopback measured 100 serialized 8192-byte independent frames per configuration with one viewer. From send entry to decrypted/reassembled callback, p50/p95/p99 in milliseconds were 0.020/0.027/0.290 (AEGIS, parity off) and 0.062/0.085/0.157 (ChaCha, parity on). Capture, encoding, display and audio output were outside this measurement. Multi-device, multi-viewer, WAN/TURN, long-run congestion/drift, platform UI and live service measurements remain open. The peer token bucket is not a WAN congestion estimator.

### Milestone 3 — browser SLP1 engine and encrypted host/viewer verification (2026-12-02)

- Both browser roles now run the shared native SLP1 implementation compiled by WASI SDK 25.0. The worker isolates picture processing from audio/UI, transfers buffers, retains reusable bounded linear-memory scratch, and keeps at most one waiting picture during decode. The viewer statistics count frames displaced before decode. Index.html loads only the production WASM path. The earlier JavaScript encoder/decoder remains a test oracle. No shared-memory, COOP/COEP, or lossy fallback is required.
- Modified `native/web/{build.sh,pixel_web.cpp,ss_web.cpp}`, `public/{ss-web.js,ss-web.wasm,pixel-worker.js,app.js,index.html}`, the static-file table in `server/server.js`, `.github/workflows/web.yml`, `test/ss-web.test.js`, `test/browser/pixel_session.py`, and the SDK command in README. The pixel decoder's direct-destination API is shared with the native viewer.
- Built twice via `WASI_SDK_PATH=/tmp/screeen-wasi25 native/web/build.sh [output]`. `cmp` passed. Artifact 89,584 bytes, SHA-256 `17c2cc64451b9a7b8b6a8b2ef81b20c64aa5207dcdc7b9ff487b28039218236c`, no host function imports. CI pins the SDK archive by SHA-256. `node --test test/ss-web.test.js test/pixel-lossless.test.js` passed 12/12 with no skips, including native golden bytes, raw/row/RLE modes, truncation, invalid dimensions, reserved tokens, FLAC and crypto regressions.
- `python test/browser/pixel_session.py` passed using Playwright 1.62.0 with Linux Chromium 156.0.8078.79, two isolated pages and the loopback Node server. The host received a generated 257×129 BGRA track and the viewer rendered it over the negotiated ChaCha20-Poly1305 WebSocket path. The 2D canvas RGBA readback matched the source mapped to RGBA, SHA-256 `d47c4d4af2f09aaf36f86812f73469e2feba4a6d212f6cb4354596d3d06c52e0`. The real application ran with the server's CSP. This fixture covers opaque sRGB video. Physical capture, panel color/latency, Firefox, WebKit and WAN links still require validation.

### Milestone 4 — pooled SLP1 decode and Metal presentation (source implemented, M4 validation pending)

- Changed `native/common/pixel_lossless.{h,cpp}`, `native/tests/pixel_lossless_{test,bench}.cpp`, `native/mac/{host_mac,player_mac}.{h,mm}` and `native/mac/main_mac.mm`. The shared decoder checks declared dimensions/lengths and writes RAW, RLE and row tokens into bounded caller storage with an arbitrary byte stride. Row padding is untouched. Its allocating API still preserves the previous frame on malformed input. A speculative encoder preflight was removed after regressions on random frames. The encoder wire format is unchanged.
- The Mac viewer decodes directly into a Metal-compatible IOSurface pool (three buffers per current raster) and holds a surface until GPU completion. One pending compressed picture can replace an older pending one. Stats count dropped and rejected pictures. Capture validates actual pixel format/dimensions, counts superseded pictures, and preserves the capture timestamp on static refresh. The existing display UI identifies the BGRA8 sRGB SDR capture format. The viewer reports clock-offset-adjusted capture to drawable presentation p50/p95/p99 over up to 240 unique captures, using Metal presentedTime when available. Hardware panel response and the audio path are outside this measurement.
- Linux x86_64 portable check: `c++ -std=c++17 -O1 -fsanitize=address,undefined -Inative/common native/common/pixel_lossless.cpp native/tests/pixel_lossless_test.cpp -o /tmp/slp-sanitized && /tmp/slp-sanitized` passed (1 executable, 0 failures). The new tests cover deliberately misaligned surfaces, cross-row legacy runs, all three formats, padding guards, truncated capacity and overflowing strides.
- `c++ -std=c++17 -O3 -Inative/common native/common/pixel_lossless.cpp native/tests/pixel_lossless_bench.cpp -o /tmp/slp-surface-bench && /tmp/slp-surface-bench 3840 2160 30` verified every decoded byte against each input for four workloads. Linux AMD EPYC 9V74, shared VM with concurrent development jobs, 30 measured frames plus one warm-up per pattern. Times below are milliseconds, p50/p95/p99 (with 30 frames the p99 is the maximum). The copy column uses the current allocating decoder followed by a row copy to the padded destination. Motion is a changing synthetic noise stripe over desktop blocks.

| 4K fixture | Encode | Direct surface decode | Allocating decode + copy |
|---|---|---|---|
| Flat | 3.91/16.85/36.32 | 5.52/39.93/49.82 | 22.74/60.66/400.89 |
| Desktop | 5.69/41.20/43.69 | 12.21/46.85/49.39 | 32.38/71.53/71.56 |
| Synthetic motion | 32.26/83.23/89.06 | 9.09/52.93/53.94 | 24.15/75.23/93.19 |
| Noise | 101.67/164.60/200.54 | 8.69/41.49/43.61 | 18.96/61.18/62.11 |

- This environment lacks Xcode, the macOS SDK, an M4 GPU and real capture/output devices. Objective-C++ compilation, ScreenCaptureKit permission/reconfiguration, GPU lifetime and actual display latency still require the arm64 build, smoke-host/viewer and device tests on the Mac. The Metal layer currently presents 8-bit SDR. It does not negotiate SLP2 HDR. No claim about M4 speedup, sustained 4K FPS, end-to-end delay or zero-copy is supported by this Linux benchmark.
