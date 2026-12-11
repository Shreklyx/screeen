# Screeen — persistent Codex instructions

## 2026-12-11 user decision: H.265 default + lossless picture, both active

The user asked (2026-12-11) for the lossless picture path to work again next to H.265. This supersedes the 2026-12-05 HEVC-only checkpoint below. The sharer chooses the picture format per session on every client (Mac, Windows, browser): H.265 (HEVC, the default) or the strictly lossless picture (SLP1, BGRA8 sRGB SDR). Sound is lossless FLAC in both. A viewer lists the profiles it plays; one that cannot play the sharer's choice is told why and gets no picture, never the other format. `EngineConfig.hevcOnly` is no longer set by the apps. See the 2026-12-11 sections of `CODEX_HANDOFF.md` for the work and the actual test counts.

## 2026-12-05 HEVC-only development checkpoint (superseded on 2026-12-11)

The 2026-12-05 user decision superseded the older dual-mode roadmap: production desktop/browser clients use HEVC Main video only, lossless FLAC audio, and a configurable network budget up to 3,000,000 kbit/s (3 Gbit/s). SLP code remains for legacy fixtures and is not an active production video fallback. The actual HEVC Main codec target is limited to 800,000 kbit/s at most, and further limited by device capabilities and congestion; this is not a measured 3 Gbit/s throughput or aggregate network rate guarantee. No deployment or platform build is claimed. See `HEVC_UPGRADE.md` for exact work and limitations.


## Mission
Continue the existing V0.3 Screeen working tree, not a fresh application or upstream checkout. Deliver maximum source-faithful image and audio quality and the lowest measured capture-to-display/audio-output latency. The user's decision (2026-12-04): the default picture is H.265 (HEVC, hardware encoded on Mac and Windows, continuous 60 FPS over ordinary internet lines); the strictly lossless picture (SLP1/SLP2) stays as a mode the sharer switches to (for fast networks). The sound stays lossless (FLAC) in both. Prioritize Apple Silicon M4, then Windows and browsers. The website must use the shared C++ engine compiled to WebAssembly; the separate SSH-accessible Linux server should migrate to a native C++ backend after compatibility is demonstrated. Preserve the existing UI, room/chat/authentication and encrypted transport behavior.

## Read before editing
- `CODEX_HANDOFF.md`: authoritative detailed baseline, P0–P3 roadmap and SSH/C++ requirements.
- `LOSSLESS_ENGINE.md`, `README.md`: implementation and operation notes; verify any stale claims against source.
- Test and benchmark results recorded in `CODEX_HANDOFF.md` (its dated milestone sections and "Measured in CI"): Linux and CI-runner evidence, not proof of M4, physical-device, browser or production success.
- `CODEX_START.md`: first execution task and ordered deliverables.

## Non-negotiable quality and safety rules
- No lossy fallback, silent resolution/bit-depth reduction, chroma subsampling or sample alteration in strict (lossless) mode. Never switch formats silently: the sharer chooses H.265 or lossless; a viewer that cannot play the chosen one is told why (no picture), never sent the other one instead. Negotiate capabilities (the viewer lists the profiles it plays) and reject unsupported formats. Explicitly report dropped frames, missing samples and any source/display limitations. Do not equate transport fidelity with physical display or OS mixer fidelity.
- C++ is the shared performance-critical codec/audio/protocol implementation. Browser JS remains only where needed for browser APIs, UI and a verified lossless reference/fallback. Build actual WASM, test interoperability, and keep a reproducible build.
- Keep existing encryption behavior and validated test vectors; do not design replacement cryptography. Treat untrusted frames as hostile; enforce bounded memory, queues, dimensions and packet sizes. Relay ciphertext without transcoding.
- Use real implementation, compile, test, profile and fix regressions. Never fabricate results or claim zero milliseconds, guaranteed recovery, HDR, 8K or zero-copy without evidence. Optimize using measured p50/p95/p99, throughput, frame drops and fidelity hashes.
- Preserve user changes and existing features. No unrelated rewrites, upstream push, destructive operations, or live deployment without permission. No secrets in files, output, commits or logs.
- SSH: use the user's authorized local SSH configuration/agent; verify host identity. Inventory read-only first once authorized. Do not run `deploy/install.sh` blindly (it can change other services/firewall). Stage releases separately, protect persistent data, prepare rollback, ask approval before live cutover or privileged changes. No `docker compose down -v`. Do not assume the default domain is authorized.

## Working method
1. Inspect actual source and working-tree status. Preserve a baseline checkpoint. Reproduce portable and target-platform tests; install locked dependencies when permitted.
2. Follow the priorities in `CODEX_START.md` and the detailed handoff. Make small coherent changes and keep the application buildable. Continue independent tasks if platform SDKs or server access block a particular step.
3. For each milestone, record modified paths, commands, actual pass/fail/skip counts, measured results, remaining risks and next tasks in `CODEX_HANDOFF.md`. Do not mark untested features complete. Keep user-facing feature claims aligned with evidence.
4. Stop only at an actual permission boundary, an unavailable required dependency/platform, or a completed milestone. Report blockers and proceed with other unblocked work when possible.
