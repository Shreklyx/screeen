# Screeen Lossless Engine V0.3 — current state

## 2026-12-05 HEVC-only development checkpoint

The current user decision supersedes the older dual-mode roadmap: production desktop/browser clients use HEVC Main video only, lossless FLAC audio, and a configurable network budget up to 3,000,000 kbit/s (3 Gbit/s). SLP code remains for legacy fixtures and is not an active production video fallback. The actual HEVC Main codec target is limited to 800,000 kbit/s at most, and further limited by device capabilities and congestion; this is not a measured 3 Gbit/s throughput or aggregate network rate guarantee. No deployment or platform build is claimed. See `HEVC_UPGRADE.md` for exact work and limitations.


What the apps, the website and the server do now. The user-facing description is `README.md` (Hungarian); the
history, commands and every recorded result are in `CODEX_HANDOFF.md`.

## Picture: SLP1 only
- Every sender emits independent SLP1 frames (`native/common/pixel_lossless.{h,cpp}`): 8-bit BGRA, sRGB, SDR,
  13-byte header. Mode 2 writes tokens of 1–64 pixels (literal, repeated pixel, copy from the row above); mode 0 is
  raw, used when mode 2 would not be smaller. At most 64 MiB a frame: 4K fits, 8K does not. No H.264, no inter-frame
  coding, no lossy fallback. Exactness starts at the encoder's input: what the OS capture (and an explicitly chosen
  smaller size) delivered, not the panel or original HDR content.
- Encoding runs on the CPU everywhere, with the same C++:
  - macOS: ScreenCaptureKit, 32BGRA, sRGB, scaled by ScreenCaptureKit to the chosen size → SLP1.
  - Windows: DXGI Desktop Duplication (cursor drawn, GPU downscale to the chosen size, never up) → CPU readback →
    SLP1. An HDR output (colour space other than sRGB/BT.709 G2.2) is refused (`hdr-display`, shown to the user as
    "turn HDR off" with the Settings path); its duplicated image would be a tone-mapped 8-bit copy. An SDR output with
    a deeper link (e.g. 10 bits per colour) is shared: the 8-bit desktop image is what is captured, and the sharer's
    info line says so (`Info::note`).
  - Browser: `getDisplayMedia` → a worker (`public/pixel-worker.js`) running the C++ compiled to WebAssembly
    (`native/web/pixel_web.cpp` → `public/ss-web.wasm`). The page takes only packed 8-bit RGB with full-range sRGB
    metadata at its visible size; it never converts, scales or rotates, and stops the picture with a message instead
    (also when the source is larger than the selected resolution). The browser may have converted the capture
    before (canvas, sRGB). `public/pixel-lossless.js` is only a test reference.
- The apps resend the last frame after 1 s of a static screen.
- Receivers accept only SLP1. The old NVENC / Media Foundation code is still compiled on Windows but carries no
  pictures.
- The alpha byte travels exactly, but receivers do not show it: the Windows player (window swap chain, alpha ignored)
  and the Mac Metal player (opaque layer) draw opaque, and the browser's picture worker sets alpha to 255 before
  drawing (`ss_pixel_opaque`, WASM SIMD; the codec's own decode stays exact). The Windows sharer's pointer pass keeps
  the picture's alpha (it used to write the pointer's, 0 around the arrow, which browsers blended as a black, then
  frozen, square). CI's `ss-cli view` counts frames with any alpha other than 255 (`notOpaque`) and requires none
  from either app.

## Negotiation
- Media profile `slp1-flac-f32-v1`, checked by the sharer (each viewer's join capabilities, a per-viewer media
  session), the viewer (the offer) and the Node server (profile, codec, session tag, UDP session identity).
- An incompatible peer — an app 2.0.75 or older (H.264), or a page loaded before the update — is refused with the
  reason ("a két végpont nem támogat közös veszteségmentes médiaformátumot"). Chat still works.
- Encryption is unchanged, own code: AEGIS-128L between two apps; ChaCha20-Poly1305 or AES-128-GCM with browsers.

## Send budget and transport
- Budget (`native/core/engine.cpp`, `target()`): 80 Mbit/s when any connected viewer's path is not `lan`
  (internet, relay, TURN, WebSocket), else 400 Mbit/s. Browser sharers use the *Max. bitráta* setting, 80 Mbit/s by
  default, also on a LAN. The budget never lowers quality: each sender spaces frames by `max(1/fps, size/budget)`,
  so the frame rate falls instead.
- Raw frames: 1080p 8.3 MB, 1440p 14.7 MB, 4K 33.2 MB (4K60 uncompressed ≈ 15.9 Gbit/s). The synthetic 4K desktop
  fixture is ~150 KB a frame. Incompressible content (film, games) gives ≈1.2 FPS at 1080p and ≈0.3 FPS at 4K at
  80 Mbit/s, ≈6 and ≈1.5 FPS at 400 Mbit/s — computed from the code, not measured on real links.
- UDP (`native/core/direct.{h,cpp}`): per-viewer pacing (3× the budget, at least 40 Mbit/s, faster on a LAN); per
  viewer one active frame and only the newest waiting one (older ones dropped and counted); sound and control go
  first; NACK repair from the last 128 frames / 64 MiB per viewer; FEC parity on non-LAN UDP; reassembly capped at
  96 MiB per peer; the newest complete frame is shown.
- WebSocket (browsers; apps without UDP): one frame per message, sent only when the socket has drained; while the
  oldest unacknowledged frame has waited over 1 s, new frames are dropped. The picture keeps moving, but on a line
  slower than the picture the latency settles around that threshold (CI, 8 Mbit/s: median 1.3 s).
- The sharer's viewer list shows dropped frames and audio blocks per viewer.

## Sound
- The source's own rate, never resampled: at 48 kHz FLAC when every sample sits on the 24-bit grid, otherwise raw
  float32 (other rates: raw float32 with an explicit rate). 60-sample packets (1.25 ms at 48 kHz), the previous
  packet repeated when it fits; 5.1/7.1 as channel pairs.
- Strict playback (Windows, Mac, browser): only when the output runs at the source rate with at least its channels
  (spatial rendering: 48 kHz, two or more outputs). No resampling, downmix, skipping or crossfade; missing samples and
  skipped blocks are counted and shown. After a stall the sound plays late until the lag exceeds about 1 s, then
  restarts.
- Capture: Windows takes the device mix format (1–8 channels, 8–192 kHz, float32 or integer up to 24 valid bits). The
  Mac takes system sound only when the output device runs at 8/16/24/48 kHz with 1–2 channels; otherwise it shares
  without sound and says why.

## Presentation
- Mac: decode straight into a Metal-compatible IOSurface pool (three buffers), drawn with Metal (Core Animation
  fallback); one pending compressed frame; capture-to-presentation p50/p95/p99 from Metal's `presentedTime` where
  available. 8-bit SDR only.
- Windows: CPU decode → `UpdateSubresource` into a BGRA texture → flip-model swap chain, maximum frame latency 1.
- Browser: worker decode → `VideoFrame` → desynchronized 2D canvas (WebGL on WebKit above 1920×1080); newest frame
  only. The canvas is never larger than the screen pixels it is shown on (re-checked each second and when the
  picture's size changes): at the picture's own size whenever the window has room, else downscaled for display
  (iPhone Safari gives up on a 4K canvas). The received frame itself is untouched.

## Server and deployment
- The Node server (`server/server.js`) stays in production.
- `server-cpp/` (Boost.Asio/Beast/JSON, ICU) builds and passes the same 22 server tests as Node in CI (job
  `cpp-server`). It is not deployed.
- The `/direct` WebSocket accepts at most 64 KiB per message until the connection has proved its session (HMAC);
  only then whole frames (64 MiB + 128). Before this, anyone could make the Node server buffer a 64 MiB message per
  connection without any secret.
- A WebSocket connection (`/ws` or `/direct`) may send 20 pings per 10 s; more and it is closed. Every ping is
  answered (the Mac app's WebSocket learns from that answer that it is open), and a client that pinged without ever
  reading the answers made the Node server hold them without limit: one connection, 4 s, RSS 62 → 993 MiB, with no
  password or session. server-cpp (Beast) answers one ping at a time and stops reading meanwhile, so the client
  backs up instead (RSS stays at 6 MiB); the shared test accepts either outcome.
- This release needs the website and server redeployed (`sudo bash deploy/install.sh` on the server); until then
  browsers keep the old page. Installed apps update themselves from `desktop-latest`.

## Build and verification
```sh
cmake -S native -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build --output-on-failure        # SLP1, SLP2, FLAC, audio ring, spatial, crypto, core
build/pixel_lossless_bench 3840 2160 15
npm ci && npm test
WASI_SDK_PATH=/opt/wasi-sdk native/web/build.sh   # wasi-sdk 25 (SHA-256 pinned in CI); byte-for-byte reproducible
python test/browser/pixel_session.py              # Playwright, Chromium: browser sharer → browser viewer
```
CI (`.github/workflows/native.yml`, `web.yml`) also builds and smoke-tests the Windows (MSVC x64) and macOS (arm64)
apps on hosted runners, runs `ss-cli` end to end through netem (delay, loss, a slow line, a 2 s outage), checks FLAC
against ffmpeg and compares the rebuilt `ss-web.wasm` with the committed one.

Measured in CI (shared runners, not an M4): two native apps on one machine over loopback, without capture or display,
move a frame in a median of 0.2 ms over UDP and 0.3 ms over WebSocket (small synthetic frames); 4K SLP1
encode/decode timings are in `CODEX_HANDOFF.md`. The old H.264
latency figures (21–23 ms app → app, 23–30 ms browser → browser) no longer apply.

## Not done
- SLP1 capture-to-display (and capture-to-sound) latency on real devices: not measured.
- SLP2 (`native/common/pixel_tiles.*`: tiled, HDR / high bit depth / 8K) exists only as a codec, its tests and
  `ss-cli --8k-pq`; the apps do not use it. No HDR, more than 8 bits or 8K in the apps.
- Throughput on real links: computed, not measured. Browser sharing verified only in Chromium with a synthetic track;
  Firefox, Safari, physical capture and WAN links are unverified.
- server-cpp is not deployed; no SSH staging. No signed binaries, no security audit. Zero latency is physically
  impossible.
