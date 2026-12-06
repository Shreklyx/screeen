# Screeen – HEVC / Metal release validation checkpoint

This is a development candidate, not an approved production release. The requested network ceiling remains 3,000,000 kbit/s; the HEVC target remains capped at 800,000 kbit/s and may be lower on actual devices. No codec or network throughput guarantee is implied.

## Implementation
- macOS: existing experimental `SCREEEN_HDR_PQ=1` Main10/PQ capture and Metal output path; requires macOS 15+ and actual compatible capture/output hardware. SDR remains default. No macOS build was possible here. PQ output and EDR/color correctness are not certified. Windows capture still rejects HDR, so do not claim Windows HDR.
- Browser: separate Main and Main10 WebCodecs configurations, SPS profile detection at keyframes and decoder recreation on profile change. Unsupported profile is refused. Canvas rendering is NOT certified HDR. Browser playback capability must be tested on physical devices.
- Native CLI: p95 audio arrival age and p95 absolute difference of audio/video arrival age, using transport clock estimates. This is NOT physical lip sync and excludes capture, decode, display and sound device buffering.
- C++ relay: HTTP method/HEAD handling tightened; signaling payload capped before parse; staging compose requires a separate room-signing secret and disables trust proxy by default. Local security smoke checks cover headers, traversal, methods, HEAD and two cross-origin WebSocket rejection paths. This is not a comprehensive or independent audit.
- New CI workflow builds Windows, Linux relay, native tests, Node tests and tests browser API/fixture decode; existing metal-check workflow builds macOS. Browser unsupported status is recorded, not silently counted as playback success. No workflow was run on GitHub in this environment.
- Existing Metal, hardware HEVC and FLAC architecture retained. New profiling harness records relay process RSS, CPU time, bytes and drops. No unsupported performance improvement is claimed; physical GPU measurement and high bitrate optimization remain open.

## Actual Linux results
- Native CMake build and CTest: 9/9 passed. The CLI with new instrumentation rebuilt successfully.
- C++ server built successfully (Boost 1.83, ICU); six HTTP/WS policy smoke checks passed on the updated server.
- Selected JS suite: 41 passed, 6 blocked by missing `ws`, 1 skipped (48 total). `npm ci --offline` failed because the locked `ws` package was not cached. New standalone SPS profile test passed. The complete JS suite is NOT green.
- Local relay with 4 viewers (pre-final HTTP hardening): all 351 HEVC frames per viewer, FLAC integrity and FFmpeg decode passed, 6.37 MB forwarded, 0 relay packet drops.
- Local relay with 6 viewers (pre-final HTTP hardening): 337–352 HEVC frames and 2356–2359 valid FLAC blocks per viewer, all 6 FFmpeg decodes passed, 9.50 MB forwarded, 1 relay packet dropped. Peak sampled RSS 5072 KiB; server process CPU time 0.36 s; maximum viewer p95 video arrival age 0.471 ms; maximum viewer p95 audio/video arrival-age difference 0.25 ms. These are localhost synthetic-fixture results, NOT end-to-end rendering or internet measurements. The frame counts differed and do not prove zero loss.
- Updated server with 2 viewers, synthetic Main10 PQ fixture: each 352 HEVC frames, 2360 verified FLAC blocks, both FFmpeg decodes passed. 2.39 MB forwarded, 0 relay packet drops. Main10 metadata was independently checked with ffprobe (yuv420p10le, BT.2020, SMPTE ST 2084 PQ). Synthetic signal is not a calibrated HDR picture.
- Browser launch available, but page navigation blocked by environment administrator policy. No real browser decoding or film playback was verified. The test scripts can run on a permitted device; CI browser matrix is provided.

Raw local fan-out results: `test/release/results/*.json`. All measurements are for small encoded fixtures, not a feature-length film or 4K120 stream.

## Reproduction on a supported build host
```sh
cmake -S native -B build-native -DCMAKE_BUILD_TYPE=Release
cmake --build build-native --parallel 4
ctest --test-dir build-native --output-on-failure
cmake -S server-cpp -B build-server -DCMAKE_BUILD_TYPE=Release
cmake --build build-server --parallel 2
python3 test/release/security_smoke.py build-server/screeen-server
python3 test/release/fanout.py build-server/screeen-server build-native/ss-cli --viewers 6 --output fanout.json
test/release/make_main10.sh /tmp/main10.h265
python3 test/release/fanout.py build-server/screeen-server build-native/ss-cli --viewers 2 --fixture /tmp/main10.h265
```
Browser: install Playwright and its browser for your OS, then `python3 test/release/browser_probe.py --engine webkit --fixture /tmp/main10.h265 --main10 --require-playback`. On a real Mac also run Safari itself; Playwright WebKit is not a substitute for Safari hardware validation. Capture/playback a legally owned film, and compare actual HDR output against reference. Use synchronized flash/click, high-frame-rate camera or measurement hardware to measure physical audio-video offset and capture-to-display latency.

## Staging, not production
No live server or GitHub repository was changed. Do not copy staging data over existing room data or run the installation script blindly. On a server you control, use a separate staging stack, separate room secret and password, localhost-only ports, and test through an authorized SSH tunnel. Set `SCREEEN_STAGE_PASSWORD` and `SCREEEN_STAGE_ROOM_SECRET` securely in the shell or a protected environment file; never commit them. From repository root: `docker compose -f server-cpp/stage.compose.yml up -d --build`, then `curl -f http://127.0.0.1:18087/readyz` and check logs/metrics locally. Stop staging with `docker compose -f server-cpp/stage.compose.yml down` (no `-v`). No Docker or SSH was available for a live deployment here. Production cutover requires verified backups, TLS/proxy configuration, protected metrics, rate limits, monitored staged load and rollback approval.

## Remaining release blockers
- Target-platform macOS and Windows build results; actual M4 GPU and Windows encoder/decoder performance.
- Windows HDR capture, correct Main10 rendering on every device, browser full HDR and real movie playback across Safari/Chrome/Edge/Firefox and native viewers.
- Physical AV sync, GPU and display profiling, 4K120 and high-bitrate WAN tests including jitter and packet loss, repeated sustained 3 Gbit/s network capacity tests.
- Entire Node suite with locked dependencies, platform CI artifacts, sanitizer/fuzz testing, external review of custom crypto, TLS and authentication, operational readiness and independent security audit.
- Authorized C++ production cutover with rollback and server access. Do not call this 10/10 or production-ready until gates pass.
