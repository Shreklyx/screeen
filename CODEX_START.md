# Codex kickoff — Screeen Lossless Engine V0.3

## 2026-12-11 user decision: H.265 default + lossless picture, both active

The user asked (2026-12-11) for the lossless picture path to work again next to H.265. This supersedes the 2026-12-05 HEVC-only checkpoint below. The sharer chooses the picture format per session on every client (Mac, Windows, browser): H.265 (HEVC, the default) or the strictly lossless picture (SLP1, BGRA8 sRGB SDR). Sound is lossless FLAC in both. A viewer lists the profiles it plays; one that cannot play the sharer's choice is told why and gets no picture, never the other format. `EngineConfig.hevcOnly` is no longer set by the apps. See the 2026-12-11 sections of `CODEX_HANDOFF.md` for the work and the actual test counts.

## 2026-12-05 HEVC-only development checkpoint (superseded on 2026-12-11)

The 2026-12-05 user decision superseded the older dual-mode roadmap: production desktop/browser clients use HEVC Main video only, lossless FLAC audio, and a configurable network budget up to 3,000,000 kbit/s (3 Gbit/s). SLP code remains for legacy fixtures and is not an active production video fallback. The actual HEVC Main codec target is limited to 800,000 kbit/s at most, and further limited by device capabilities and congestion; this is not a measured 3 Gbit/s throughput or aggregate network rate guarantee. No deployment or platform build is claimed. See `HEVC_UPGRADE.md` for exact work and limitations.


This package is the continuation of the modified V0.3 source. The addition of `AGENTS.md` and this kickoff file is documentation only; no new implementation, test run or deployment is claimed.

## First task to execute
Read `AGENTS.md`, `CODEX_HANDOFF.md`, `LOSSLESS_ENGINE.md` and `README.md`. Inspect the current working tree and begin implementation, not just another design document. Work through the following milestones and update the handoff after each one. The detailed handoff controls technical specifics and records the previous results.

| Order | Task | Acceptance gate |
|---|---|---|
| 1 | Reproduce the baseline: portable CMake/CTest, `npm ci`, `npm test`, M4 ARM64 build where available | Record real results; fix missing dependencies and regressions; no false green status |
| 2 | Enforce strict lossless negotiation on sender, receiver and signaling; isolate legacy lossy paths | Incompatible sessions visibly rejected; exact-pixel and exact-sample integration tests pass |
| 3 | Move SLP1 web encode/decode into the shared C++ WASM core; rebuild `public/ss-web.wasm` and JS adapter | Actual browser sender/receiver and native/WASM golden tests; bounded malformed input handling; no hidden lossy fallback |
| 4 | M4 optimization: capture, encode, network, decode, Metal presentation and audio | Measured latency distributions and resource use; fidelity hashes unchanged; test static/noise/video workloads |
| 5 | Transport: pacing, bounded queues, stale video cancellation, audio/control priority, repair and backpressure | Loss/reorder/slow-client tests; visible drop counters; encrypted interoperability |
| 6 | Separate Linux C++ backend: inventory current Node routes, room/chat/auth, relay and persistence; implement staged parity | Differential tests, native/browser sessions, security checks, non-root container, health and rollback; retain Node until parity |
| 7 | HDR/high-bit-depth SLP2, tiled 8K, original sample format/rate/channel fidelity | Exact test fixtures, negotiated support and real platform validation; unsupported capabilities reported |
| 8 | Authorized SSH staging and release | Verify remote identity, backup and rollback, stage without disturbing current services; explicit approval for live cutover |

SSH inventory may be done in parallel with local work once access is authorized. The user has a separate server, but this package contains no verified SSH endpoint or credentials. Ask for the host alias or hostname/user/port and existing deployment path only if they cannot be established from the user's approved local configuration. Never request private keys or passwords in chat. Do not assume that `mozizas.hu` is the correct live endpoint.

## Existing evidence (previous V0.3 run)
- Linux CTest 7/7 passed, focused JavaScript codec tests 7/7 passed.
- Full JS suite 32 passed, 7 failed because `ws` was unavailable, 1 skipped. Rerun after `npm ci` in an authorized network-enabled environment.
- Existing integrated SLP1 is BGRA8 SDR, not HDR; web pixel codec is currently JavaScript. WASM already exists for audio/crypto, not SLP1. Server is still Node.js. Legacy H.264 receive code remains. Strict lossless negotiation is not complete.
- Actual macOS/Windows/browser end-to-end sessions, server deployment and real end-to-end latency have not been verified. See detailed handoff for benchmark numbers and limitations.

## Prompt to paste into Codex

Read AGENTS.md, CODEX_START.md, CODEX_HANDOFF.md, LOSSLESS_ENGINE.md and README.md. Continue from this exact V0.3 source tree. Execute the ordered milestones, starting with baseline verification and strict lossless enforcement, then the shared C++ WebAssembly image codec and M4 optimization. Implement real code, build, run tests, fix failures and measure latency. Keep the existing UI and all compatible application features. The separate Linux server must ultimately use a native C++ backend; preserve behavior and encrypted protocol compatibility, keep Node as reference until parity, and prepare safe SSH staging and rollback. Use the user's approved SSH agent/configuration only and do not alter live services without permission. Do not stop at a plan; proceed with all unblocked tasks. Update CODEX_HANDOFF.md after each milestone with the actual results, files changed, limitations and next action. Never claim lossless source-to-display fidelity or zero delay without evidence; literal zero latency is impossible.
