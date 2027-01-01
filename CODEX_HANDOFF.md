# Latest validation checkpoint

See `RELEASE_VALIDATION.md` and `test/release/results/` for the actual new changes, local measurements and remaining blockers. This checkpoint supersedes any older claims of completion.

# Screeen Lossless Engine — Codex handoff (V0.3)

## 2027-01-01 (evening) — GitHub's runs 162 (apps) and 86 (website): seven faults found and repaired (Claude Code)

Both runs of `93a11a0` were red; nothing was published, the release stayed at 2.2.160. Everything had been compiled on all three
systems. Two of the seven were faults of the product, one a test that had never run on Windows, four tests that measured a slow
computer instead of the app.

| Where | What was wrong | Repair |
|---|---|---|
| Windows, `--ui-shot` „files: a name typed is looked for in the folder” | **the app**: `paint()` asked for the next frame by invalidating its own window, so a paint was always due and Windows handed out no timer of any of its windows while something moved there (waiting for the picture, connecting again): the „Fájlok” search, the seconds of a wait, a note's end stood still | `native/windows/main.cpp`: `App::keepFrames()` – frames are asked for by the timer only; a new check counts a timer's turns beside the circle |
| Website, `control_native.py` | **the page**: in full screen the opened bar squeezed the way back („vissza: bal Ctrl + bal Alt”) to nothing where letters are wider, since the „Indítás és BIOS” button; the words of „⤢ Kilépés” ran out of their button | `public/style.css`: the bar takes a second line, what is said of the picture gives way first, that button is as wide as its words |
| Windows, `clip_test` (ended at once, 127) | `setvbuf(…, _IOLBF, 0)` ends a program of Microsoft's C library: the test had never run there | unbuffered; waits for what has to happen instead of 30 ms, its folder removed without exceptions |
| Windows, `--ui-shot` „back: the log tells why” | looked at the log after another trial had written into it | looked at before |
| Linux, `power_session.py` (`wake`) | read the answer in the same moment as the packet's line | waits for it |
| Mac, `windows_sound_test viewer` | the made-up output took the sound little by little; Windows' engine takes a whole period at its turn. Woken 2–4 ms late the test itself put silence in | `native/windows/test/wasapi/play.cpp`: by whole periods |
| Mac, `mac_account_session.sh` / `files_session.py` | looked at a note in the moment the clipboard changed / six parts at once on three processors, a viewer that lived 13 s, a copy that was over before the kill | waits; half as many parts at once as there are processors, the viewer ends when it is asked to (`{"end": true}`), a slower made-up disk |

Proof here (Apple M4, macOS 27.3; **no Windows computer**): the page's fault came with Verdana as its font and is gone with it; the
old made-up sound output with signals heard 2–4 ms late fails in the same scenes and with the same numbers as GitHub's Mac (0.08–0.19
instead of 0.25), the repaired one passes; `clip_test` with a clock of 15.6 ms steps (as Windows') passed three times side by
side. What is **not** proven here: the Windows app's timers (read in the source, checked by GitHub's run) and `clip_test` on a real
Windows. Nothing was tried on the owner's PC.

The website's run ends no more with its first fault: the four checks after `control_native.py` (among them the new
`start_native.py`) had been skipped in run 86, and run in any case now (`.github/workflows/web.yml`).

## 2027-01-01 (noon) — the page's „Indítás és BIOS”; GitHub's run 161 and its repair (Claude Code)

**Run 161 (`e81623a`) published nothing**: the server's and the website's checks were green, the apps' build failed in all three jobs, so the released version stays 2.2.160. What was wrong, and is put right here:

- **Linux:** `disk_test` – a file that got its final name still counted as hidden there (`disk_posix.cpp`, `fill()`; only the Mac clears it by its own flag).
- **Windows:** Microsoft's compiler, without `/permissive-`, took a function in a lambda for the namespace of the same name (`clip.cpp`), and stumbled over a lambda with a capture of its own inside two others. Written plainly now; the compile mode stays.
- **Mac:** `mac_account_panel_test` waited 0.4 s for an animation that GitHub's slower Mac ends later. It waits for what it looks for.
- **Found by reading the rest with Windows' eyes**, before it is run there for the first time: a transfer that was over, or waited, kept its source folders open – on Windows nobody could have renamed or removed them (`Tree::letGo`; `files_test let-go`, 8 of its 16 checks fail without it); folders deeper than 260 letters; a file exchanged between being looked at and opened; a virus scanner that holds a new file for a moment. And in the tests themselves: accented names as narrow literals, folders emptied while still held, links a user may not make.
- **One run shows every fault now** (`.github/workflows/native.yml`): the compilers go on after an error, the steps go on after a failed one, and lists of checks run to their end through `native/tests/each.sh` (each at most five minutes). When something is published is unchanged: packages and `publish` need everything before them to be right.

**The page's view** (`public/power-view.js`; the channel, words and logic are `bulk.js`, `exchange.js`, `power-words.js`, `power.js`): Gépek → a PC's card → „Indítás és BIOS…”, and the button beside the picture (on a phone in the bar). The same rows, sentences and questions as in the apps, held to the same fixture. A restart is followed in the box and over the picture, and the room's picture comes back into the open page. For a PC that is not being watched the page opens a connection for nothing else (`quiet`). A device that waits for approval is let in as soon as it is approved – in the page and in both apps.

**Tried here (Apple M4), on a clean copy of this state:** `npm test` 388: 387 passed, 1 skipped. C++ server 60/60. CTest 63/63 (`files_test` 362 checks, `disk_test` 203, `power_test` 1845, `clip_test` about 2000: some of them are asked until they come true). `files_session.py` 35, `clip_session.py` 62, `power_session.py` 79, `mac_start_session.sh` 25, `mac_account_session.sh` 87, `mac_agent_session.sh` 68, `windows_screens_session.sh` 56, own devices 36, control 31, audio 12, invite 14, account 17, pairing 4, sharing 5; in Chrome 159 phone 31, control_native 15, **start_native 15 (new: from the list, beside the picture, waking, on a phone's screen)**, home 13, sound_native 7, own_native 6, sharing 4, to_native 2, pixel, account, audio_fixture. Windows x64 cross build only, without a warning.

**Not tried:** anything of it on a real Windows, a real restart, a real phone, Safari, Firefox, Edge; the changed workflow on GitHub.

## 2027-01-01 — a computer's own start: „Indítás és BIOS” (Claude Code)

In the engine and in both apps; the page has the channel, the words and the asking logic (`public/bulk.js`, `power-words.js`, `power.js`), its view comes next. **Nothing of it has met a real PC yet**: every trial below is against a made-up computer (`ss-cli --machine`).

- **Where it is.** Gépek → the PC's „…” → „Indítás és BIOS…”, and the control panel of a PC that is watched; on the PC itself: profile → „Indítás és BIOS”. `ScreenShare.exe --machine FILE` writes the same look-up as JSON (`facts`, `rows`), read only: this is the check to run first on the owner's PC.
- **What a PC can do** (`native/windows/machine_win.cpp`, rules in `common/power_rules.h`): eight rows – wake, switch on, restart, into the firmware's menu, BIOS data, picture and keyboard before Windows, Windows' desktop back by itself – each yes / set / no / new with its reason. What only a trial can show stays `new` until there was one. Nothing is changed by looking. Offline: the last report with its time. A processor's or a maker's name proves nothing: AMT (SMBIOS type 130) and a board controller are hints, and the console row says so.
- **A restart** is asked for once (`x`, a number of its own) and never again after a lost connection; it is Windows' own `shutdown /g /t 0` as the signed-in user, without force, so that programs with unsaved work are asked first. It is followed by what the computer and the line tell – accepted, waits, gone, service back, desktop waited for, first fresh picture –, never by a timer; the window that watches stays open and its picture comes back into it, without a room or a pairing. ARSO may leave the desktop locked: that is said.
- **Into the firmware's menu** (`firmware_desk.cpp`, only in the service, for the one process it started): bit 0 of `OsIndications` with `SetFirmwareEnvironmentVariableExW`, only when `OsIndicationsSupported` has it, and taken back if the restart does not come about. The names, the GUID and the bit are from the UEFI specification as known to the author; its page refused to be fetched. Without a proven picture before Windows the button is „… – helyi kezeléssel” and needs the tick that somebody is at the PC.
- **Waking** goes through another of the account's computers on the same network (`core/wake.cpp`), or the one that asks if it is there itself. Sent is not awake: it is over when the computer is heard of again. An offline computer is never called switched off.
- **Who may.** As for files: a paired device in a control session, never a guest; and the owner's „Nézés” and „Irányítás” both on. `EngineConfig::quiet` is a connection for nothing else: no picture, no sound, shown as such to the owner.
- **When Windows ends** (`WM_ENDSESSION`) the app and the agent say goodbye at once; before, the other end waited six seconds.
- **Found on the way, fixed:** the sharing Mac kept a reference to its sound state in a block that outlived it (released 2.2.160 has it: `tellSound` takes it by value now); two app windows on Windows overwrote each other's last reports; a computer that starts again lost its name in the control panel.
- **On slow cores** (`taskpolicy -b`, as GitHub's Mac is) the new sessions pass too; `power_session.py` had a race of its own there (the made-up PC was killed before its answer was on its way), which is fixed.
- **Left out on purpose:** Dell's WMI (its read interface could not be confirmed), Kernel-Boot event 27 (no official source), any client for a maker's remote console – only once a PC is proven to have one.
- **Tried here (Apple M4), on a clean copy of what is uploaded:** `npm test` 378: 377 passed, 1 skipped. C++ server 60/60. CTest 63/63 (`power_test` 1845 checks, `start_links_test` 25, `power_words_test` 70 cases, `pc_text_test` 693, `mac_start_window_test` 224, `windows_start_test` 82). `power_session.py` 79 (looked at without a picture, a restart by killing the program and starting it again, the firmware start, waking, strangers; UDP, relay, TCP), `mac_start_session.sh` 25 (the app's own window through a restart), `files_session.py` 35, `clip_session.py` 62, `mac_account_session.sh` 87, `mac_agent_session.sh` 68, `windows_screens_session.sh` 56, own devices 36, control 31, audio 12, invite 14, account 17, pairing 4, sharing 5; in Chrome 159 phone 31, control_native 15, home 13, sound_native 7, own_native 6, sharing 4, to_native 2, pixel, account, audio_fixture. Windows x64 cross build only.
- **Not tried:** everything of it on a real Windows – the look-up, the service's pipe, a restart, the firmware start, waking, the goodbye at shutdown –, `--ui-shot` with the new windows (runs on GitHub with this push for the first time).
- **Next:** the page's view and its quiet connection (`public/exchange.js`), then a run on the owner's PC.

## 2026-12-31 (night) — one clipboard for the two computers; the Windows „Fájlok” window (Claude Code)

- **One clipboard** (`core/clip.cpp`, in the exchange): what was copied last on either computer is what a paste makes on both – text, formatted text, pictures. Copied files go as a transfer into the folder that is open there, never through the clipboard; up to 64 MB copied on the controlled computer come by themselves into a folder of ours once its user turns away from it, bigger ones by a press. Only in a remote-desktop session, only for the device that drives, and only while it drives; the owner has a switch. With the controlling side's switch off the other computer stops looking at its clipboard, too.
- **The keys** (`common/key_gate.h`): left Cmd and Ctrl are translated on the way (Cmd+C is Ctrl+C on Windows), the right one always goes as itself. A paste waits until its content is there; what is typed meanwhile goes after it, and nothing is pasted late.
- **Mac app:** the control panel's „Vágólap” row, notes over the picture, the switches, the always-available Mac's own (off until turned on), macOS's setting „Beillesztés más appokból” by a button. **The Windows app and the page do not have the clipboard yet.**
- **Windows „Fájlok”** (`files_window.cpp`, `files_screen.cpp`; Ctrl+J): the Mac's panel once more, on the same `files_panel.h`; the owner's folders and directions in the profile, the tray shows what is copied and stops it.
- **The release step** tries again when GitHub answers with an error of its own (run 160: HTTP 500, installers missing until a restart), and looks at the end whether all seven files are there.
- **Not tried:** a real Windows PC, a real system clipboard, macOS's question at a real Cmd+V, 20 and 100 GiB and a file bigger than the memory (12 GB are free here).

## 2026-12-31 — files between two computers: the engine's half (Claude Code)

The Mac app has it, both ways (below); Windows and the clipboard came after it (above), the page comes next. The engine's half is tried end to end between two programs (`ss-cli --files`).

- **Layers.** `native/core/bulk.{h,cpp}`: two streams beside picture and sound, `Talk` (messages, first) and `Data` (pieces); every record once, whole, in order; a window, acknowledgements, and a rate that follows the delay the receiver measures. Packet types 15 and 16 of `direct`. → `files.h`: `Wire` (one connection's records), `Keeper` (the computer whose files they are: rights, places), `Asker` (the one that copies: transfers, their notes on the disk, questions). → `exchange.h`: one for each app, on its own thread; the engine opens a channel in it for each control connection. → `disk_{posix,win}.cpp`: every step from an open folder, links never followed. The sizes and places are 64 bits, in JSON decimal strings.
- **Who may.** Only a paired device in a control session, never a guest; the owner's switch `files` and a list of places, each with its own direction; where the owner is asked each time, only after a yes. Taking it back stops a running transfer at once. It does not depend on who holds the mouse, and goes on while the screen is locked.
- **What survives.** Notes beside the parts say what is safely on the disk (flushed), so a transfer goes on after a lost connection, another route, or a killed app – and only there where the source is still the same file (size, time, id, and the hash of what is there). The final name appears after the full size and an equal SHA-256; a folder ends with a sum over all its files. A name that is taken is asked about; what is there is replaced only after the new one is complete.
- **Found by measuring, fixed.** (1) A file sent by the viewer over the LAN route held the picture back: 4 ms became 124–179 ms, because each acknowledgement sent up to 32 file packets while pictures waited in the receive buffer. File packets go now only when nothing waits to be read. (2) Over the WebSocket a lossless frame was dropped because file packets were queued; only the picture's own bytes count now.
- **Picture beside a transfer** (loopback, lossless, p50/p95 ms, 60 pictures/s): 50 Mbit/s 2.1/3.5 with the file at 77 MB/s; 200 Mbit/s 6.9/7.6 put (alone 4.4/8.4), 5.0/5.6 get; 400 Mbit/s 13.8/14.6 (alone 8.5/9.1); WebSocket 59 pictures/s, none dropped.
- **Several windows, one set of notes.** Whoever goes on with a transfer has its notes locked (`flock`; on Windows the share mode): another window, another copy of the app and the always-available agent leave it alone, and one of them takes it over only when that program is gone. The agent never takes the app's transfers (`Setup::asks = false`).
- **Tried here (Apple M4):** `files_test` 332 checks (0 and 1 byte, a piece's edge ±1, trees, clashes, cuts, restarts, a changed source, revocation, hostile messages, a full and a slow disk, both ways at once, 10 000 small files, two computers at once), `bulk_test` 871, `disk_test` 202. `files_session.py` 33 of 33 with each server: folder and 60 MB there and back over LAN, relay and TCP beside picture and mouse, both ends killed on the way, every file compared by SHA-256; runs in `native.yml` and `web.yml`. `files_test big`: 4 GiB, 4 GiB + 1, 5 GiB with a cut 100 MB before the end, at most 59 MB of memory for both ends together.
- **Not tried:** 20 GiB, a file bigger than the memory, 100 GiB (12 GB are free here); a real Windows computer (GitHub's will run `files_test` and the session with the next push); two real computers. Places above 1 TiB only as numbers in the limit tests.
- **Shared by both apps' panels:** `native/common/file_words.h` (every reason in a sentence), `files_panel.h` (the two folders, the cards, the questions; it tells what the exchange should do). `test/fixtures/file-words.json` holds them, and later the page's twin, to the same examples (`file_panel_test`, 239 checks).

### The Mac app's „Fájlok” (2026-12-31)

- **The window** (`native/mac/files_window.{h,mm}`): this Mac's folder and the other computer's side by side – name, path, free space, search, several rows at once, new folder, dragging, ⌘C/⌘V between the lists and from the Finder – and what is on its way below, with pause, go on, cancel, only the failed ones again, the folder it went to. A name that is taken is asked about in a sheet. What came is never opened. Reached from the viewer's bar, the control panel („Fájlok” row and button) and the menu (⌘J); one window for a connection. Leaving, closing or quitting while something is on its way asks first (`filewords::leaving`): nothing is lost by it.
- **One exchange for the app** (`appExchange`, notes in `~/Library/Application Support/Screen Share/files`), one more in the always-available agent, which only serves.
- **What the owner allows** (profile, „Ennek a Macnek az állandó elérése”): Nézés, Irányítás, Fájlátvitel apart from each other; files are **off** until turned on. `native/common/file_places.h` holds the list of folders for both apps – each with its direction, a warning before the whole disk or the home folder, no folder inside another. Each is opened once when it is given, so that macOS asks its owner then and not when nobody is there; one it refuses says where to allow it. The agent hears a change at once: what is on its way stops. Its menu lists what is being copied, by whom, with a way to stop it.
- **Nézés off** (`EngineConfig::viewingAllowed`, `Engine::setViewingAllowed`): no picture, sound or control for anybody, files still go; the viewer is told (`{"view": false}`; control refused with the new reason `view`).
- **The app's tests cannot touch this Mac's folders**: `stand_ins.h` replaces `macFilesNotes`, `macUsualFolders`, `macTryFolder`. (Before that, one run left an empty `files` folder beside the installed app's data; taken away.)
- **Tried here:** CTest 52 of 52, among them `mac_files_window_test` (59 checks; pictures looked at), `mac_account_panel_test` (136), `control_panel_test`, `file_places_test` (26); on a real server `mac_account_session.sh` 63 (a 3 MB file there to here, a letter back, compared byte for byte, through the window itself), `mac_agent_session.sh` 59 (off, on, a 24 MB film stopped from the menu and gone on with, a file outside the folder refused, off again while the question was up), `files_session.py` 34, `own_devices_session.sh` 36. The Windows programs build (mingw).
- **Not tried:** the window on a real screen with a mouse; macOS's own questions about the folders (the installed app has not got this version); two real computers.

## 2026-12-31 — a sharer that froze when its viewer left, and sound tests that a slow Mac spoiled (Claude Code)

- **The sharer's engine could stop for good** when a viewer left just while the connection over the server (`/direct`, TCP) was being made: our own WebSocket (`native/core/ws_plain.cpp`) looked whether it had been closed meanwhile and ended while it still held the lock that ending takes. The reader waited for itself, `close()` for the reader, the engine's loop for `close()`: every viewer's picture stopped, and the app could not be closed. The Windows app uses this connection (with the system's TLS), and `ws_winhttp.cpp` had the same line. The Mac app has one of its own (`NSURLSession`) without it. `sscore_test` closes a hundred connections while they are being made: with the old code it hangs.
- **Run 159 published nothing:** `windows_sound_test viewer` failed on GitHub's Mac. The pretended output's thread woke late and spoiled a measurement of 400 ms; the app was not at fault. Each format is a scene of its own now and is measured up to five times; so in `mac_audio_out_test`.
- **How to find such things here:** the later steps of the Mac job at background priority (`taskpolicy -b`, `CI=true`: slow cores, late timers). That is how the freeze showed: `card_session.sh` never ended. With both fixed all of them pass that way: the two sound simulations, the Mac app's own tests (full screen 118), the test card (lossless and H.265, three routes each), the account, the always-available Mac, the Windows app's screens, the input bench.
- **Tried here besides:** `npm test` 271: 270 passed, 1 skipped. C++ server 60/60. CTest 46/46. Sound to a browser 12, Chrome 7. Windows x64 cross build only.
- **Only on GitHub:** the app's signature, the keychain and the smoke steps of the built app. `mac_full_screen_test` passed there whole (118) in run 159; it still only warns. **Next:** let it fail the job.

## 2026-12-31 — full screen and one pointer (Claude Code)

- **Places are pixels.** `native/common/pointer.h` (and `wire()` in `public/remote-control.js`): the viewer finds the pixel of the shared picture under its pointer and sends that one as 0…65535, rounded up; the sharer takes the nearest (`fromWire`). A sharer from before cut down and comes to the same pixel. macOS tells the pointer in fractions (`pixelAt`, exact); Windows and many browsers tell whole pixels (`pixelUnder`: one of those drawn under ours, first and last reached). `forSendInput` gives Windows the middle of the pixel; the Mac sharer scales to `size - 0.5` point.
- **The place goes before every press** (and before a release or the wheel when it is news), at the start of control and after a change of full screen. A game (relative moves) sends none.
- **Windows' pointer in the shared picture** has two layers: `over` (laid by its alpha) and `turned` (turns round what is under it: text cursor, resize arrows). They used to be black, unseen on a dark page. Shapes are read with their sizes checked.
- **Windows viewer: one pointer.** `native/common/view_mode.h` (moved from `native/mac`) decides for both apps; `WM_SETCURSOR` of the video's window hides ours over the picture only. The `ShowCursor` counter is not touched outside a game.
- **A keyboard that goes away** (`MacKeyboardWatch`, IO registry only, no permission): control stops, the controls show, the mouse alone leads back. With Input Monitoring `MacInputCapture` sees it itself.
- **The bar's button by name** („Teljes képernyő” / „Vissza ablakba”). In a narrow bar the volume slider shrinks, then the info text, the new-window button, the spatial sound, the room's name and the slider go, in this order; only then the name of the button. The round button stays. With the panel open all three names fit into a window of 1024.
- **GitHub's Mac has a screen of 1024 × 768**, and `setWindowFrame:` cuts a window to the screen: run 158 failed in `mac_account_panel_test` because the name had gone there (the app's fault, not the test's: a small MacBook with the panel open is as narrow). To try a small screen here, let the test replace `-[NSScreen visibleFrame]`.
- **Found on the way and fixed:** what had stepped aside in a narrow window never came back into the bar (2.2.152 and 2.2.156 too). An `NSStackView` puts a detached view back only when it is itself wider than its contents, and the bar hugs them. `refillBar` puts all back after a change of width.
- **Tried here:** `npm test` 271: 270 passed, 1 skipped. C++ server 60/60. CTest 46/46 (new: `pointer_test`, 249 checks, ASan/UBSan too). `mac_full_screen_test` 118, `mac_picture_click_test` 966 clicks. All session scripts and all browser scripts with Chrome 159 (phone 31). Released 2.2.152 and this one together: 12 of 12 pairs. Windows x64 cross build only.
- **Runs only on Windows:** `native/windows/pointer_draw_test.cpp` (the GPU's blending on WARP against `pointer.h`) and "our arrow over the picture" in `--ui-watch` (seen while watching, gone while driving, back at once). Both need Windows. Run 158 has shown both passing on GitHub's Windows (16 checks; `1/0/1 (right)`): there they fail the job now. `mac_full_screen_test` passed 117 of 118 on GitHub's macOS 26 and still only warns; which one failed was cut off the log – the step prints it from now on. **Next:** look at that name in the next run.
- **Not tried:** Mac to Windows between two real computers, a real display with mouse and trackpad, a keyboard really pulled out.
- **Known:** on Windows a drag that leaves the picture stops at the last place told; the Mac and the page slide along its edge. A scaled pointer's soft edge is blended with straight alpha (a little dark), as before.

## 2026-12-31 — where the sound stops, said on both sides (Claude Code)

- **The sharer tells its viewers** what its sound does: control message `{"sound": {"state": "off|starting|failed|listening|silent|on", "step", "code", "elsewhere"}}`, at the connection, at every change and every 2 s (`Engine::setSound`, event `sound`). A viewer from before ignores it; of a sharer from before the viewer says that it cannot tell. The name of an output is never sent. New event `view-link {up}`: connected to the sharer or not.
- **One set of words** for both apps and the page: `native/common/sound_state.h` and `public/sound-state.js`, held together by `test/fixtures/sound-words.json`. `tell()` decides from what is known on the way – what the sharer says, packets that came, refused, decoded, asked for by the output, heard there. "Lejátszás aktív" needs an audible sample handed to a running output at a volume above zero; a count of packets is not enough. Where the cause is not known, the last step that surely worked is said.
- **The Mac's own output** (`native/mac/audio_out_mac.mm`): opened again after a failure, a change of the default output or 2 s without a request; `mac_audio_out_test` runs it on pretended outputs (`outputs`, `faults`).
- **The Mac sharer** says why no sound comes (permission, picture, format with its numbers). ScreenCaptureKit is not known to give blocks while nothing plays: without any the state is `listening`, not `silent`.
- **Pace of the whole run:** `native/common/shown_pace.h` (median, p95, p99, longest, stalls over 250 ms) for both players; `--smoke-view` writes `pace` and `sound`, on the Mac also `displayed` (pictures the display confirmed). The older fields stayed: `native.yml` reads them.
- **`native.yml`:** run 156 published nothing because the core job hit its 20 minutes while ffmpeg was downloading (236 s). Limit 40 minutes, ffmpeg comes during the build with a limit of its own. This takes effect with the next push.
- **Trap:** `test/browser/audio_fixture.py` was in no list and had broken unseen; it is in `web.yml` now and also checks the page's counters.
- **Tried here (Mac, Apple M4):** `npm test` 269: 268 passed, 1 skipped. C++ server 60/60. CTest 45/45 (new: `sound_state_test`, `shown_pace_test`, `mac_audio_outputs_test`, `mac_audio_faults_test`). All session scripts (`audio_session.sh` now 12). Chrome 159: account, own_native 6, home 13, to_native 2, pixel, control_native 15, sharing 4, sound_native 7, audio_fixture, phone 31 (once failed beside five browsers, alone 3 of 3). Released 2.2.152 and this one together: 12 of 12 pairs (UDP, relay, TCP; both servers). Windows x64 cross build only.
- **Not tried:** a real Windows computer, real outputs, headphones unplugged for real, a sound heard by a person; the left/right tone on the output chosen in Windows.

## 2026-12-30 (night) — a Windows computer's sound, unheard since December 2 (Claude Code)

- **Cause.** The Windows sharer stamped its sound packets in µs since 1970 (since cf8f638, 1.8e15 by now). `AudioRing` and `public/direct-audio.js` refused every time above 1e15 since 1fb05f0 (Opus since ec740bd). Packets came, were counted, had the right format and checksums – and were thrown away. A Mac's clock counts from its start, so its sound played. No test had a sharer with a Windows clock, or measured what is handed to the output.
- **Fixed on both sides, either is enough.** Viewers take times up to 1e16 (the year 2286); the Windows sharer now stamps on Windows' own performance clock, which older viewers take as well.
- **A second fault behind it.** An output that asks for nothing for more than a second (none there, stuck, a page whose sound waits for a click) made `restart`/`playedTo` count every sample up to the sharer's clock one by one, with the lock held: minutes to hours, in the apps on the thread that carries the picture too. Both loops are bounded now. With only the limit raised, a page opened from a link never started its sound at all.
- **A third one, small.** At 192 kHz a time since 1970 is only good to 0.05 samples in a double; rounding put packets one sample off. `onGrid`: a packet as good as in line is in line.
- **`native/windows/audio.cpp` rewritten:** follows the default output; event-driven, polled where no signal comes; reopened when it gives nothing for 2 s; a silent stream of our own only while somebody listens; looks whether another output plays while this one is silent. `AudioCapture::info()` says heard, silent, off or the step that did not work with the system's code (`native/common/sound_state.h`); `HostPipeline::Info::sound` carries it, the sharing window shows it.
- **How it is tried without Windows:** `native/windows/test/wasapi` plays the part of Windows' sound (outputs, formats, calls that fail, unplugging, getting stuck), `windows_sound_test` runs the app's own `audio.cpp` on it. It is real time: a scene that goes wrong is tried again twice at most, and says so. **A simulation**: that the real WASAPI does the same is not proven.
- **Heard, not only received:** `ss-cli host --tone --clock-1970` is a sharer with the old Windows clock; `ss-cli view --play RATE` plays through the apps' own buffer and measures both tones there (`audio_session.sh`, scene 5); `test/browser/sound_native.py` does it in Chromium, where the sound leaves the page. `--player FILE` runs it with another version of the player: with the one before this change it fails.
- **Trap:** every `evaluate` or `expect` of Playwright counts as a gesture of the page's user. A page whose sound has to wait for a click must not be looked at before.
- **Tried here:** `npm test` 235: 234 passed, 1 skipped; C++ server 60/60; CTest 41/41 (new: `windows_sound_sharer_test`, `windows_sound_viewer_test`, 136 checks); all session scripts (`audio_session.sh` now 9 checks) and all browser scripts with Chrome 159; the same again from a clean copy of the commit. Windows x64 cross build without a warning.
- **Not tried:** a real Windows computer, real speakers. The sharer's state reaches the viewers since 2026-12-31 (above).

## 2026-12-30 (evening) — text as text, the computer's other screen, a phone as its mouse and keyboard (Claude Code)

- **Text.** Input event 8 (`kText`, `native/common/input.h`): `08, n u32, len u8, UTF-8` (at most 240 bytes, whole characters; of the control characters only Backspace, Tab, Enter, which are pressed as keys). `n` counts the pieces of one control from 0; the sharer takes only the next one and answers `{typed: count}`; the viewer sends again what is not acknowledged (250 ms). So a long text arrives once and in order over a line that loses packets. With Ctrl, Alt, Win or Cmd held a text is a shortcut: the sharer presses the key that writes that character on **its** layout. An older sharer does not say `text: true` in its grant; the page says so instead of typing nothing.
- **Held keys** repeat on the sharer's side, at that computer's own pace (`input::Repeater`, `cb.keyRepeat`).
- **Another screen.** The grant and a later `{screens, screen}` say how many there are and which one is shared; the controlling viewer asks with `{screen: n}`. Presses and the wheel are held back until the new screen's first whole picture (4 s at most): no click lands on what is not seen yet.
- **Double click.** `cb.doubleClick` (Windows `GetDoubleClickTime`, Mac `NSEvent.doubleClickInterval`) goes with the grant as `doubleClick` in ms. A phone's "touch, then take hold" is pressed only after that, or it would open what it wants to drag.
- **Phone** (`public/touch-control.js`, new; both servers serve it): `Gestures` (fingers → meaning), `View` (the picture made bigger here), `change` (what an on-screen keyboard did to its field → Backspaces and text), `create` (the tools). All three are plain functions of their input, `test/touch-control.test.js` tries them without a browser.
- **Found on the way and fixed:** a double click made for the computer also switched the page's full screen; the page's requests for control had no number (a grant given again kept the old packet numbering); the page gave up after 10 s while the owner was still being asked (now 60 s); messages were invisible in full screen (they lie outside the element that fills it).
- **Browser tests on a Mac:** macOS 27 quits an app that shows no window after about 30 s, headless Chrome too, with an empty page as well (system log: `loginwindow … quitsupport … _LSForceQuitApplication`). A test's browser therefore has to finish sooner: `phone_session.py` and `sharing_session.py` run in parts side by side. Chrome also starts Google's updater after 19 s, which keeps the pipe to Playwright open and makes closing wait; start it through a script that sends its output to /dev/null.
- **Tried here (Mac, Apple M4):** `npm test` 229: 227 passed, 0 failed, 2 skipped. C++ server with the same tests 60/60. CTest 39/39. Sessions between two programs: 205 checks, 0 bad. Chrome 159: account, pixel, control_native 13, own_native 6, home 13, to_native, sharing 4, phone 31 (that one with the C++ server too). Windows x64 cross build without a new warning; **not run on Windows**.
- **Not tried:** a real phone (Android Chrome, iPhone Safari), its real keyboard, a Bluetooth keyboard or mouse; Safari and Firefox. The phone here is Chromium's: its size, touch input and input method are the browser's own, the on-screen keyboard's height is played.
- **A phone that shares its screen** needs native programs (Android MediaProjection, iOS ReplayKit). Neither Xcode nor the Android SDK is on this Mac: blocked, nothing written yet.

## 2026-12-30 (night) — a computer controlled from a desktop browser (Claude Code)

- **Found:** the page's own bar lies over the bottom of the picture. While it was hidden it still took the clicks, so the remote task bar could not be clicked from a browser. Now a control room has the bar under the picture; over the whole screen only a small tab stays at the top centre, which opens under the pointer; a hidden bar takes no click.
- **Left Ctrl + left Alt** (Mac: left Control + left Option), in either order, gives mouse and keyboard back to this computer in the browser too. The second key is not sent, the first is let go. AltGr (left Ctrl + right Alt) and the right-hand keys do not count.
- **Keys of the viewer** (F, S, M, H, C, K) switch once per press; a letter held down does nothing more, on the Windows app too. A key that was already down when control began is not typed at the other computer: its repeats came as new presses before (`control_native.py` counts them).
- **One pointer:** over the remote picture the browser's own pointer is hidden, beside it (black bars, chat, bar) it is seen.
- **Tried here:** `npm test` 233: 232 passed, 1 skipped; C++ server 60/60; CTest 39/39; all session scripts and browser scripts of the list below, `control_native.py` with its new checks. Windows x64 cross build only; **not run on Windows**.

## 2026-12-30 — an account's own devices, rooms and codes; three tabs (Claude Code)

- **Devices.** An account's device is its X25519 public key. With the sign-in goes `device-hello`; the server answers with a key of its own for this connection, and after the sign-in the client proves the device key (`account-device {id, name, os, proof}`). Approved at once: the device that made the account, a passkey sign-in, password + authenticator code. A password alone waits for `device-approve {id, password}` from an approved one. `device-remove` ends its sign-ins and connections at once. A server from before this does not answer, and nobody waits for it.
- **Without pairing.** `EngineConfig::ownDevices` (off by default; the Mac and the Windows app have a switch for it since a180327 and 1c2a6d6, `ss-cli host --own-devices` sets it too): the account's approved devices control this computer while it is approved itself, for at most `ownGraceMs` (10 minutes) after the server's last word. Pairing stays as it was, and stays the strict way: there the owner compares the code, here the server's list introduces the devices.
- **Rooms.** `account.rooms` lists the account's rooms (permanent ones wait there), `room-delete {code}` gives one up. An invitation made with `short: true` has a ten-letter code of its own (`join {code}`); a longer code is never cut to six characters, except an older app's 32-character code + key.
- **The home screen's words** are in two places that have to agree: `native/common/computers.h` and `words` in `public/account.js`. `test/fixtures/home-words.json` holds both to it (`computers_test`, `test/home-words.test.js`).
- **Since then:** the switches in the Mac app (a180327), the three tabs, the profile and the switches in the Windows app (1c2a6d6). `VERIFIED_STATUS.md` says what was tried and what was not.

## 2026-12-15 — session types, device pairing, remote control (Claude Code; branch `claude/esport-2026-12-15`, merged into 2.1.0 on 2026-12-17, see the end)

First stage of the esport engine + permanent remote access program. Order: session types and permissions first, so input is never reachable with a guest's code or link.

### Added
- Session types (`EngineConfig::sessionType`, server `kind`): `screen`, `cinema` (watching: anyone with the code/link watches, no input path at all) and `remote`, `gaming` (control). Node and C++ servers: a control room admits only joins that carry a device key (`error device` otherwise), closes device-less viewers when a room becomes a control room (`closed kind`), passes `pair-request` / `pair-ok` / `pair-no` only in control rooms, and in control rooms requires `direct-answer` to carry the joined device and a `deviceProof`. `kind` is persisted (older stores read as `screen`).
- Device identity (`native/core/engine.cpp` namespace `device`): long-term X25519 keys; per connection proof = HMAC-SHA256(static-static DH, "ss-device-v1|viewer|session|viewerEph") (16 bytes); the connection PSK is HKDF(room key if proven, DH, "ss-device-psk-v1|session|hostEph|viewerEph") mixed into the existing handshake's psk. Existing ciphers and test vectors unchanged. The viewer checks the host's static key (`expectHost` / paired host): a different computer gets nothing.
- Pairing: only with the link (room key; a code alone is refused on the device, `insecure`), only while the owner allows pairing, and only on the owner's yes; both sides show the same 6-digit code. Paired devices are the host's list (`pairedDevice` callback).
- Remote input (`native/common/input.h`): new packet types INPUT=13 (viewer→host) and CTRL=14 (JSON ≤512 B). Blocks carry seq + 2 redundant older blocks; duplicates/replays ignored; a key-state event every 100 ms reconciles held keys; everything held is let go on 600 ms silence, on revoke and on disconnect. The host applies input only from the one controller, only in a control session, only from a device proven on this connection. The viewer re-asks for control every 400 ms (25× at most) until answered.
- Input latency (`inputMs` p50/p95/p99 in viewer stats) is an estimate from the clock offset (`estimated: true`).

### Verified here (Linux x86_64)
- `npm test` 78/78 (new: session types / device-only control room). C++ server: `test/server.test.js` + `test/server-relay.test.js` 27/27.
- Native CTest 11/11; `input_test` (ASan/UBSan too): loss, duplicates, replay, a 3-packet gap fixed by state, quiet release, 20000-packet fuzz, truncated packets, 8000 Hz with 30% loss (8000/8000 deltas, 2220 recovered).
- `native/tests/control_session.sh` 18/18 with the Node server and 18/18 with the C++ server: screen room ignores spoofed input and refuses control; remote room refuses a guest, shows nothing to an unpaired device; pairing with link + yes (same code both sides), refused without yes or without the link; a paired device gets picture and control, exactly 700/700 mouse steps applied, 0 keys left held after a device leaves holding one; an impostor host key gets nothing.

### Windows app (second commit)
- Share screen: "Mód" (Képernyőmegosztás / Mozi / Távoli asztal / Játék, saved as `Kind`). Control kinds: the device key (`DeviceKey`, DPAPI), paired devices in `HKCU\Software\ScreenShare\Paired` (pub → name), "Eszköz párosítása" opens pairing for 2 minutes, the owner's yes/no dialog shows the 6-digit code, "Irányítás vissza" takes control back.
- `native/windows/inject.{h,cpp}`: SendInput (scancodes from `common/hid_keys.h`, relative / absolute on the shared monitor, buttons, wheels); marked with `dwExtraInfo`; refusals (UIPI: elevated windows, secure desktop) counted and shown, not worked around.
- Watching: the room's kind decides (`followRoomKind`); paired computers in `HKCU\Software\ScreenShare\Computers`. Bar: "Párosítás" (needs the link) / "Irányítás". Raw input while the picture was clicked: remote desktop absolute on the letterboxed picture, gaming raw relative with ClipCursor; Ctrl+Alt (left) returns; another window, leaving or losing control stops it and sends an empty key state. No system-wide hooks.
- `common/hid_keys.h` + `keys_test` (129 keys; 123 on the Mac): HID usage ↔ Windows set-1 scancode (+E0) ↔ Mac kVK.
- Checked here: mingw-w64 `-fsyntax-only` of `main.cpp` and `inject.cpp`. Not run on Windows yet (needs a Windows machine: a real pairing and control session).

### Temporary read-only invitations (2026-12-15, commits 17d36ce … on claude/esport-2026-12-15)
- Decision (user, 2026-12-15): gaming mode keeps Opus as the default; `audioCodec=flac` stays as a setting, off by default.
- Servers (Node `server/server.js` + `room-store.js`, C++ `server-cpp/rooms.cpp`): host messages `invite` {ttl 60 s … 7 days, uses 0 = no limit or 1…1000, viewers 1…20, access?, label?} → `invite` {id, token (once), expires, uses, viewers, access, label}; `revoke` {id}; `invite-only` {on}; `invites` list to the host (also in `hosted`). Watching rooms only: control rooms refuse (`kind`) and a room that becomes one drops its invitations. Join with `invite` (+ `inviteAccess`, + `guest` to come back): the invitation replaces the room password; wrong/expired/used → `invite` (counts as a failed password per IP), wrong invite password → `invite-access`, per-invite viewer limit → `full`. Only SHA-256("invite|token") and the guests' token hashes are stored (store file limit 8 MiB). Revocation and expiry close the invitation's guests at once (`closed` revoked/expired); invite-only closes those without one. C++ checks expiry every second (sweep loop now 1 s; the old 15 s work runs every 15th tick).
- Engine: `createInvite/revokeInvite/setInviteOnly`, events `invite` (link `…#code.key~token`), `invites`, `invite-error`; viewer parses `~token`, sends no device key as a guest, keeps the server's guest token; join-error `invite` is final (no retry); guests are refused pairing and control on the sharer's side too.
- Website: guests join with the link; the sharer's panel makes (duration/uses/at-a-time/password/label), lists and revokes invitations and has the invite-only switch. Windows/Mac: a menu with presets, invite-only and revoke; the new link goes to the clipboard; guests marked in the viewers list.
- Verified here: `npm test` 81/81 (one unexplained failure in 1 of 9 runs, not reproduced; the invitation tests passed every time); C++ server against the same suite 29/29; `native/tests/invite_session.sh` 11/11 on Node and on the C++ server; ctest 12/12; control_session 18/18, audio_session 6/6; mingw `-fsyntax-only` on windows/main.cpp OK. Not checked here: the Mac UI (needs a Mac build – CI), the website UI in a real browser.

### Invitation lifetimes and numeric access codes (2026-12-15, aligned with the remote-access spec)
- Lifetimes offered in every app: 5, 15, 30 minutes, 1 hour, 24 hours, a custom value (5 minutes to 7 days; the website and the Windows/Mac dialogs take minutes), and "until the sharer ends the session" (`ttl: 0`). Servers: `ttl` 300…604800 s or 0 (was 60 s minimum). A session invitation has `expires: null` (`session: true` in `invite`/`invites`; C++ keeps 0 internally), is never written to the store, and is dropped with its guests (`closed` reason `ended`) when the sharer's connection leaves the room; when the sharer closes the room its guests get `closed`/`closed` as before.
- Numeric access code: host message `invite` {…, `numeric: true`} (not together with `access`): the server draws 6 digits (Node `crypto.randomInt`; C++ rejection-sampled 32-bit random), stores only its scrypt hash (`numeric: true` in the record; the loader refuses a numeric record without a hash), and returns it once as `code` beside the token. The guest types it where an invitation password goes (`inviteAccess`). Five wrong codes or passwords for one invitation, from any address, drop it (`closed` reason `attempts` for its guests, `invite` error for the last try); wrong ones still count on the per-IP limit.
- Single-use invitations: `uses: 1` (the apps' default kinds "1 vendég, egyszer használható", with or without a numeric code); the same guest's own token lets them come back after a lost connection without using it again.
- C++ fix found while testing: `dropInvite` took the id by reference into the invitation it erased (use after free: a revoke/drop by a wrong-code lockout put out no guests). It now takes a copy.
- Apps: website select + custom minutes field + "6 jegyű belépőkóddal" checkbox, the code shown once under the link; Windows/Mac: three kinds (single use, single use with a code, anyone with the link up to 5 at a time) × the seven lifetimes in a submenu; custom asks for minutes (Windows: the dialog gained a text box; Mac: an NSAlert with a field); a new code is shown once in a dialog. Engine: `createInvite(ttl, uses, viewers, password, label, numericCode)`, `invite` event carries `code`, `invites` entries `session`/`numeric`; texts for `ended`/`attempts`. ss-cli `--invite TTL:USES:VIEWERS[:PW|#]` prints the code.
- Verified here: `npm test` 82/82 (new test covers every lifetime, session invitations across a lost sharer and a restart, numeric code, lockout); the C++ server with the same suite 30/30; `invite_session.sh` 14/14 on Node and on the C++ server (new: a session invitation ends with the sharer, a numeric code wrong/right); ctest 12/12; mingw `-fsyntax-only` windows/main.cpp OK. Not checked here: the Mac UI (CI builds it), the website and Windows dialogs by eye.

### Accounts, My Computers and passkeys (2026-12-15; the user approved passkeys and the P-256 verifier as the one new primitive)
- Accounts (Node `server/server.js` + `server/account-store.js`, C++ `server-cpp/accounts.cpp`; one `DATA_DIR/accounts.json` format, version 1): register only with the server's sharing password; scrypt password hashes; sign-in tokens (32 random bytes, only `sha256("account|"+token)` kept, 30 days, 20 per account); authenticator codes (RFC 6238, ±1 step, a code works once); sign out here / everywhere; password change ends every other sign-in; delete.
- My Computers: a signed-in connection says `computer {id: its X25519 key, name, os}`; the account's devices get `computers` (online, the room and kind it shares). A room shared by an account's computer gets `owner`; a control room with an owner admits only that account's signed-in devices (`error owner`), and a device that signs out leaves it (`closed owner`). The sharer still checks each device's pairing proof as before.
- Passkeys (WebAuthn, ES256 only; `server/webauthn.js`, the same in `accounts.cpp`): `passkey-options` (register: needs the password again; login: discoverable) → `passkey-register` / `passkey-login` → `passkey-remove` (password). Checked: client data type, one-use 2-minute challenge, origin = the WebSocket's Origin, rpIdHash = sha256(page host), UP+UV flags, COSE EC2/P-256/-7 with the point on the curve, DER signature (minimal, ≤ n), ECDSA P-256 over authData‖sha256(clientData), counter must grow unless both are 0. Attestation is not checked (none asked for; no maker trusted). Apps (no Origin) get `error passkey-origin`: the native apps sign in with password + code for now.
- ECDSA P-256 verification is our own (`native/core/crypto_core.cpp`, `p256Verify` / `p256Valid`: Montgomery arithmetic on 32-bit limbs – MSVC has no 128-bit integer – Jacobian points, Shamir's trick; only public data, so not constant-time). Exposed in `public/ss-web.wasm` (rebuilt with wasi-sdk 25) and `server/own-crypto.js`.

### Verified here (accounts, passkeys)
- `crypto_test` and `crypto_portable_test`: RFC 6979 A.2.5 P-256/SHA-256 signatures ("sample", "test"), the n−s form, two OpenSSL signatures; 50/50 spoiled variants refused (hash, r, s, swapped, zero, n, key off the curve, coordinate ≥ p).
- `test/ss-web.test.js`: 200 OpenSSL signatures on 20 fresh keys verified by the WebAssembly build, n−s agreed with OpenSSL, changed hash/s refused. ~0.6 ms per verification in Node.
- `test/webauthn.test.js`: DER and CBOR parsers (found and fixed: a 33-byte integer without a leading zero was taken).
- `npm test` 89/89. C++ server: `test/server.test.js` + `test/server-relay.test.js` 34/34 (accounts, TOTP, My Computers/owner, passkeys with a software authenticator: wrong origin, no UV, other rpId, reused challenge, spoiled signature, non-growing counter, unknown key, removed key, no Origin). CTest 12/12.
- Website account panel (ccfef23, `public/account.js`): sign in with password, authenticator code or passkey; My Computers; security settings. `test/browser/account_session.py` runs it in Chromium with the virtual authenticator (CI only). CI found a real bug there: after a sign-up the form still sent `account-register` on the next sign-in – fixed (b16ec28).

### Accounts in the apps (b16ec28, e9b5a4e)
- Engine (`EngineConfig::accountToken`, `computerId/Name/Os`, `Engine::account()`): every signaling connection resumes the kept sign-in first, then says `computer`, then hosts/joins; one account request at a time, never while a room request waits; 10 s timeout for servers without accounts; an `account-auth` answer to a resume forgets the token (`account {user:null, reason:"expired"}`). Events `account`, `computers`, `account-totp`, `account-error`. Join error `owner` is final.
- Servers (Node + C++): a computer may be on several connections at once (the app's sign-in and its sharing session); the list shows it online if any connection claims it.
- `ss-cli account` (sign-up, sign-in, remove computer, sign out here / everywhere; `--account-token-file`, `--computer NAME:OS` on host/view; the token never printed).
- Windows: Fiók tab (name, password, code when asked; Saját gépek with state and Megnézem/Csatlakozás; sign out). Token in DPAPI (`AccountToken`), computer id = the device key. ui-shots `2b-home-account-code`, `2c-home-account`.
- Mac: Fiók tab, the same; token and a new device key in the keychain (`account-token`, `device-key`). Apps sign in with password + code (no passkeys in the apps).

### Verified here (apps' accounts)
- `native/tests/account_session.sh` 14/14 with the Node server and 14/14 with the C++ server (kept sign-in not logged, duplicate name, wrong password, second device, resume before the room, My Computers shows it online with room and kind, other account and no account refused with `owner`, own device joins, bad token forgotten and the room still opens, computer removed, sign out empties the token, sign out everywhere makes the old token expire, no token in the server log). In native.yml and web.yml.
- `npm test` 89/89, CTest 12/12, C++ server tests 34/34.
- Windows `main.cpp`: mingw-w64 `-fsyntax-only -Wall` clean; MSVC build and screenshots in CI. Mac `main_mac.mm`: not compiled here (CI). Neither app's Fiók tab has been used on a real machine.

### Always available: Windows service + agent, Mac menu-bar agent (34bd98a, c42f024, 1ed6a31)
- Owner's opt-in only, per user: Windows Fiók tab "Állandó elérés" (UAC once to install the service; `AgentEnabled` in HKCU), Mac Fiók tab "Bejelentkezéskor indul" (SMAppService, macOS 13+). Nothing hidden: tray icon / menu-bar item always shown with the state; off from the same places.
- Windows: service `ScreeenHost` (LocalSystem, AUTO_START, failure actions restart 5/10/30 s, reset 1 day) runs from its own copy `%ProgramFiles%\Screeen\ScreeenHost.exe --service` (never the per-user install). It starts `--agent` in the active console session as the signed-in user (WTSQueryUserToken + CreateProcessAsUserW, winsta0\default) at once and on logon/console connect; exit 0 = not again until the next logon; a crash = again after 2…64 s. Global stop event (SYNCHRONIZE for interactive users), control 128 = "a user turned it on". Log `%ProgramData%\Screeen\service.log` (≤256 KB, no secrets).
- Windows agent: tray icon, permanent remote-desktop room of the account's computer, no sharing password (servers: `conn.account && conn.computer` may host without HOST_PASSWORD), room kept in HKCU `AgentRoom`, the same device key and paired list as the app, `AgentUnattended` (default 1; 0 = a MessageBox asks at the computer), screen lock (WTS session notifications + OpenInputDesktop) → `Engine::setControlLocked`. Login screen / secure desktop: not captured and not controlled (no bypass of the OS boundaries).
- Mac agent (`--agent`, accessory app): menu-bar item (state, Screen Recording / Accessibility state with buttons to System Settings, pairing for 2 min with the link on the clipboard and a yes with the code, forget paired devices, open the app, turn off, quit). Login item `Contents/Library/LaunchAgents/hu.mozizas.screenshare.agent.plist` (RunAtLoad, KeepAlive on failure, Aqua). Room kept in the keychain (`agent-room`), paired devices in user defaults (`agentPaired`). **No input on the Mac yet**: the engine refuses control with why `unsupported` when the sharer has no input callback; the Windows viewer shows the reason (locked / not ready / not allowed) in its bar.
- `ss-cli host --no-input`; `--smoke-agent <server> <token file> <seconds> <log>` in both apps; Mac `--login-item status|on|off`.

### Verified (always available)
- Here: `control_session.sh` 23/23 (new: control refused as unsupported with no input; lock checks), `account_session.sh` 17/17 (Node and C++; the account's computer hosts with no password, a bad token / a non-computer still needs it), CTest 12/12, npm test 89/89, C++ server tests 34/34; mingw-w64 `-fsyntax-only -Wall` clean for main.cpp and service.cpp. The Mac flow (account room + pairing + no input) by ss-cli: unpaired device 0 frames, paired 297 frames, control "unsupported".
- Windows CI (run 49581374620, real windows-latest): install → AUTO_START, LocalSystem, Program Files copy, RESTART×3; killed → RUNNING again with a new PID in ~6 s; the service started the agent in session 2, which ended by itself (0) because it is not turned on for that user; uninstall removes it. Agent smoke: tray ok, sign-in resumed, room, the server restarted → the same room code back.
- Mac CI (same run): the app with the agent builds and every earlier Mac check passes; agent smoke: menu-bar item, permissions screen=yes accessibility=yes on the runner, room, the same code after the server restarted, a viewer counted. `LOGIN-ITEM` reported "not found" before registering (now shown as off).
- Run 49594042545 (408aa74), all three jobs green. Windows: service and agent checks as above ("agent ok: 2 rooms"). Mac (real macos-26 runner): the agent paired the phone with the room link (PAIR-REQUEST, PAIRED = the agent's DEVICE), an unpaired device got 0 pictures, the paired phone got 7 H.265 pictures (4 keyframes) in 6 s of a still screen, control refused with why "unsupported", the same room after the server restarted ("agent ok: 2 rooms").
- Why the Mac pairing check failed before (23c5f65, 161fb30): the CI phone (ss-cli) did not list H.265 (`--hevc`), so the Mac's H.265 room gave it no session and it never sent the pair request; then its pictures were counted in `frames`, which is only the lossless picture (H.265 is `hevcFrames`). Both were test mistakes; the app did not change.
- Test build for the user: mingw-w64 cross build of 23c5f65 with SS_VERSION 2.0.99999 (so the release feed never offers the older build), not run on Windows. Both apps take `SS_SERVER` to use a test server instead of mozizas.hu.
- Not tested on a real Mac or PC by a person: the UAC prompt, the tray/menu-bar UI, SMAppService approval, sleep/wake, fast user switching.

### Remote control from the browser (2026-12-16, this commit)
- `public/remote-control.js` (new): the apps' paired-device protocol in the page – the device key (WebCrypto X25519,
  non-extractable, kept in IndexedDB; where the browser has no X25519 in WebCrypto: our own wasm X25519 with the
  scalar in localStorage – XSS on the origin could read that one), proofs, the connection's extra key, pairing
  (only with the room's key: the link) and the 6-digit code; `input.h`'s INPUT packets byte for byte (two older
  blocks again, a block never over 1100 bytes), kState every 100 ms, KeyboardEvent.code → HID usage, the Gamepad
  API's standard layout as kPad, pointerrawupdate (pointermove before the first), pointer lock with
  unadjustedMovement in gaming rooms (absolute moves in remote-desktop rooms), Keyboard Lock in full screen.
  Everything held is let go when control ends, the page loses focus or is hidden.
- `direct-web.js`: INPUT (13) and CTRL (14) – sendInput / sendControl, the sharer's answers as a 'control' event.
- `app.js`: a control room joins with the device key (server error `device`), an account's computer signs this
  connection in first (`owner`); the offer is accepted only from a paired computer (its key proved, mixed into
  the keys); otherwise "Párosítás kérése" (with the link) – the page sends direct-fail first, so the computer
  offers again once its owner says yes. The control button asks, the sharer decides (guests and watching rooms:
  never). `account.js`: an account's control computer gets an "Irányítás" button.
- Servers (Node and server-cpp) serve `/remote-control.js`.
- Verified here: `npm test` – 95 passed, 0 failed (6 new in test/remote-control.test.js: the protocol against
  OpenSSL's HMAC/HKDF/SHA-256/X25519, packets byte for byte, keys, controllers).
- `test/browser/control_native.py` (new, in web.yml): Chromium against the real ss-cli sharer – pairing (same code
  both sides), the device key kept, control granted, moves/clicks/wheel/keys/controller applied and released,
  back with no pairing, an unpaired browser refused. Runs in CI only (no Chromium here). CI web run 49809362645
  (bc98b95, Chromium headless on Linux, the sharer on the same runner): all 10 checks passed; the sharer applied
  24 absolute moves, 2 presses and 2 releases, one wheel notch (120), 4 key downs and 4 ups (none left held),
  3 controller states ending neutral; the page sent 64 input packets. In the same job `npm test`: 95 tests,
  94 passed, 0 failed, 1 skipped (TURN through coturn: coturn not installed). These are functional results;
  no latency was measured in this test. Fixed on the way: ss-cli host now stops cleanly on Ctrl+C/SIGTERM
  (it printed no INPUT line before).
- Not possible in a browser: keys the OS keeps (Ctrl+Alt+Del, Win+L) and, outside full screen, the browser's own
  shortcuts; raw mouse at more than the browser's event rate; non-standard controller layouts are not sent.

### Game controllers and the Windows virtual input driver (2026-12-16, 5c838fa … this commit)

- **Controllers on the wire (kPad):** a whole XInput-layout state per pad (14 bytes), sent only to a sharer whose
  grant says it presents virtual controllers (`pads`); neutral when control ends. control_session.sh steps 12–13:
  every state applied (301), and none sent where there are none. Linux 26/26; CI core, Windows, Mac green (9f39df0).
- **Viewers read their controllers:** Windows XInput polled every 1 ms (change by packet number); Mac
  GameController framework. Built in CI on both; not tried with a physical controller.
- **Screeen Virtual Input (native/windows/vinput):** our own KMDF driver on Microsoft's VHF – keyboard (N-key
  rollover), mouse (16-bit relative, 5 buttons, wheels), up to 4 controllers; vendor/product id 0, visible in
  Device Manager under its own name; devices plugged in only while used, released and unplugged when the handle
  closes; exclusive; keyboard/mouse only for an administrator's or the system's handle (no typing into UAC), and the
  app sends them only while the input desktop is the normal one. `vinput_test` checks the descriptors and reports
  (Linux: all passed).
  **Not built:** GitHub's Windows runner has no WDK (km headers, KMDF, vhfkm.lib absent – run 49802521369), and the
  owner declined downloading Microsoft's WDK package (its licence) for now. So: not compiled, not signed, never
  loaded. A real install needs the owner's EV certificate + Microsoft attestation, or test signing (Secure Boot off,
  which anti-cheat refuses). `vinput.yml` (by hand) + `build.ps1 -TestSign` do the build and a TEST signature once a
  WDK is there.
- **The app's side (vinput_client.cpp, Injector):** opens the driver if installed; controllers through it,
  keyboard/relative mouse too where allowed, SendInput otherwise and for absolute moves. Compiles (MinGW syntax
  check); without the driver it changes nothing.

### Mac remote control and the input path measured (2026-12-16; 657097b and the next commit)
- Mac: `native/mac/inject_mac.{h,mm}` presses a paired device's input with CGEventPost (HID event tap), marked with its own user-data value; relative/absolute moves clamped to the shared display, drags, double-click counts, wheel in 1/120 notches, keys from the HID usage table, modifiers as flags-changed. Without the Accessibility/post-event permission control is refused with why "permission" (engine `inputBlocked` callback; Windows viewer shows it in Hungarian). The agent menu: take control back, unattended control for one's own paired devices (default on), an "allow?" prompt otherwise.
- The first real-device test (the user, 2026-12-16): remote control worked between their own machines (which way not recorded).
- Mac CI, run 49723183018 (real macos-26): permissions screen/accessibility/post all yes; the paired phone got control and the agent pressed 205 of 205 events (INPUT 205), released at the end. The step itself failed only on a quote in the test's message (fixed).
- The engine now measures its own part of each input event (packet read off the socket, before decryption → pressed): `inputProcUs` {p50,p99,max,n} in the viewers list and on control-off. `native/tests/input_bench.sh` (also in CI on Linux, Windows, Mac): 2005 events, 2000 moves at 1000 Hz, while streaming. Here (Linux x86_64 container, loopback, ss-cli's sink is a counter so the OS press itself is not included): small picture p50 2.4 µs / p99 3.7 / max 21.7; 1280×720 bars at 60 fps p50 2.4 / p99 19.5 / max 62.3; whole way (viewer send → pressed) p50 0.1 ms / p99 ≤ 0.8 ms. 2005/2005 applied, 0 lost, every run. Kernel queueing before the read is not measured. With these numbers a separate input thread is not needed yet; to be re-checked on the CI Windows/Mac numbers and on real machines.
- CI run 49725021721 (4f2db25), all green. Mac agent again: control granted, 205 events pressed. `input_bench.sh` on the CI machines (proc = this computer's part, µs; e2e = viewer send → pressed, ms, one machine):
  - Windows (windows-latest): small p50 1.0 / p99 5.6 / max 16.6; bars p50 0.7 / p99 5.4 / max 37.6; 8K p50 0.7 / p99 4.9 / max 12; e2e p99 ≤ 0.5.
  - Mac (macos-26, Apple silicon VM): small p50 1.7 / p99 11.7 / max 156; bars p50 1.7 / p99 6.6 / max 184.6; 8K p50 1.5 / p99 7.1 / max 343.3; e2e p99 0.7–4.3 (the VM's scheduling).
  - Every run 2005/2005 applied, 0 lost, dx exact. The OS's own press (SendInput / CGEventPost) is not in these numbers (ss-cli counts).
- Remote control from a Mac (next commit): `native/mac/capture_mac.{h,mm}` reads the keyboard (HID usages, needs Input Monitoring) and, in gaming rooms, the mouse's raw relative reports with IOHIDManager on its own user-interactive thread; X/Y of one report sent as one move; left Control + left Option gives control back. Without Input Monitoring the keyboard comes from the window's key events (said in the bar); without a raw mouse, macOS' accelerated motion (said in the bar). The Mac viewer now follows the room's kind with its device key, pairs with the link (its computers in user defaults "computers"), and has the Párosítás / Irányítás button. CI only builds it and starts/stops the reader (`--smoke-capture`); real capture needs a person at a Mac.
- Plan agreed with the user (they asked for physical-feeling, own-code input, no third-party driver, no spoofing): Mac-side control capture (IOHIDManager), gamepad analog, an own Windows VHF virtual HID driver (test-signed only; production signing needs the user's EV certificate and Microsoft attestation), browser control.

### Opus for gaming sessions (third commit; the user approved building in libopus, BSD, 2026-12-15)
- `native/CMakeLists.txt`: libopus v1.5.2 (Xiph, commit ddbe4838…) via FetchContent; no DRED/OSCE, no programs/tests; static MSVC runtime. New static library `ssaudio` (audio_ring, lossless, spatial, opus_audio) linked by the apps, ss-cli and the tests.
- `native/common/opus_audio.{h,cpp}`: `OpusSender` (OPUS_APPLICATION_RESTRICTED_LOWDELAY, 48 kHz stereo, 2.5 or 5 ms frames, 64–510 kbit/s, default 256, constrained VBR; >2 channels folded to stereo, LFE out; other capture rates resampled with an 8-tap Lanczos) and `OpusReceiver`. Packet: flags, u16 seq, u16 length, the frame, the previous frame. One lost packet is decoded exactly from the next packet's copy; more in a row are concealed (opus PLC); late/duplicate packets dropped; a sender that restarts resets the decoder.
- `AudioRing`: Opus packets (sub `2<<4|4`, lossless bit clear) are decoded and played with the adaptive wait even in a strict ring; status says "Opus (veszteséges, alacsony késleltetés)" or "veszteségmentes (FLAC)", with recovered/concealed/late counts. Non-48 kHz output devices: silence + "nem támogatott" (no resampling on this path, as before).
- Profile `hevc-opus-v1` (H.265 picture, Opus sound): Node and C++ servers know it (codec HEVC). Engine: `EngineConfig::audioCodec` auto|opus|flac (auto = Opus only in gaming sessions), `opusDecode` (viewer lists the profile). Each viewer gets one profile; a viewer that does not list Opus gets FLAC and the viewers' list says so (`audio`, `audioWhy`) – never silent. `DirectEndpoint::setAudio` routes Opus packets only to Opus sessions and FLAC only to the others; `Engine::audioWanted()` tells the capture which to encode. The lossless picture always keeps FLAC.
- Windows `audio.cpp` / Mac `host_mac.mm`: FLAC and/or Opus from the same capture, each only while wanted and restarted when it was not (no stale previous frame). Viewers list Opus (`cfg.opusDecode = true`). The viewers' list shows "hang: Opus / FLAC".

### Measured here (Linux x86_64, one thread; `build/audio_bench 10`)
- Format delay (packet length + codec look-ahead, the look-ahead found with a click): PCM/FLAC 1.25 ms; Opus 2.5 ms frames 5.00 ms; 5 ms frames 7.50 ms. **FLAC has less format delay than Opus.**
- On the wire incl. copies and 60 B/packet headers: PCM f32 6541 kbit/s; FLAC 4298 kbit/s (24-bit exact sound) – float capture that is not exact 24-bit falls back to raw f32, 6540 kbit/s; Opus 2.5 ms 192/256/320 kbit/s: 598/726/854; 5 ms: 491/619/747.
- CPU per second of sound: FLAC enc 18.3 / dec 7.0 ms (raw 0.4/0.2); Opus 2.5 ms 256 kbit/s enc 16.8 / dec 4.8 ms. SNR on the bench signal (with noise) 22–23 dB; on the test tone 33–35 dB (SNR is not a perceptual measure).
- Not chosen automatically by measurement: "auto" picks Opus for gaming (bandwidth ~6–9× smaller, loss concealment), FLAC elsewhere. A live switch by measured link quality is not implemented.

### Verified here
- CTest 12/12 (new `opus_test`: 2441 checks – packets, decoding, exact recovery from copies, concealment, late/duplicate, restart, bad packets, 5.1 downmix, 44.1 kHz resampling, the ring). `npm test` 78/78 (the H.265/profile test now covers `hevc-opus-v1`). C++ server tests 27/27.
- `native/tests/audio_session.sh` 6/6 with the Node and with the C++ server: an Opus viewer and a FLAC viewer of the same sharer at once (Opus only / FLAC bit for bit), the sharer's list says which, every 7th Opus packet dropped → 285 recovered from copies, auto keeps FLAC in screen sharing, auto gives a paired gaming device Opus. `control_session.sh` still 18/18.
- Windows `audio.cpp`, `host.cpp`, `main.cpp`: mingw-w64 `-fsyntax-only` only. Mac: not compiled here (CI builds it). No real device played Opus yet.

### Not done yet / needs the platform
- Mac host injection (CGEvent, needs Accessibility permission) and Mac/browser capture; browser viewers stay on FLAC (no Opus in the web client yet); an Opus bitrate/frame setting in the apps' UI (fixed 256 kbit/s, 2.5 ms); temporary invitations, accounts, service/agent, capture/encoder work: later stages.

## 2026-12-11 — latency audit (Claude Code; branch `claude/latency-2026-12-11`, merged on the user's word 2026-12-11)

Read through every path for added waiting: capture (ScreenCaptureKit, Desktop Duplication), encode (VideoToolbox, NVENC, Media Foundation, WebCodecs), the engine's pacing and queues (UDP, relay, WebSocket parts and 50 ms queue limit), the server (TCP_NODELAY on the C++ server, `ws` defaults on Node), decode and display (Metal with display sync off and 2 drawables; DXGI flip-discard, tearing, frame latency 1; the browser's desynchronized canvas with only the newest frame kept) and sound (Mac 64-frame device buffer; WASAPI short periods). No deliberate buffer was found that could go without a quality or stability cost. Media Foundation's and NVENC's 4-frame VBV is a recorded quality choice and was left as is.

Measured on GitHub at 38fb4d1 ("Latency: every path", Linux, netem, lossless pattern 12 Mbit/s): our part over the network: direct UDP +2.2 ms, relay UDP +2.2 ms, WebSocket +3.8 ms (median); 1% loss: UDP +2.3 / +2.2 ms, WebSocket +127.7 ms with CUBIC and +7.8 ms with BBR (the server's install sets BBR).

Tried: the Mac H.265 session in VideoToolbox's low-latency rate control with MaxFrameDelayCount 0 (falls back to the usual session). On the GitHub Mac runner it opened ("· low latency") but did not lower latency: capture to arrival median 8.4 ms in both modes in the side-by-side step (only its first round produced frames), 7.7 vs 5.5 ms in two separate runs, with more bytes sent. Merged on the user's decision (2026-12-11) although it was not faster on the runner; still to be measured on a real M4. `SS_VT_NO_LOW_LATENCY=1` opens the usual session. The side-by-side step read the previous round's code in rounds 2–3 (0 frames); its logs are now cleared each round.

## 2026-12-11 — lossless picture path back next to H.265 (Claude Code, cloud Linux)

User decision (2026-12-11): the lossless picture works again next to H.265; H.265 stays the default; the sharer chooses; FLAC sound in both. Supersedes the 2026-12-05 HEVC-only checkpoint. Nothing pushed or deployed.

### Changed
- `native/windows/{main.cpp,host.h,host.cpp,player.cpp}`: quality list entry "Eredeti RGB · 60 FPS · veszteségmentes" (SLP1) next to the H.265 entries; H.265 "Eredeti" is the default (saved as `Quality3`; an old saved lossless value maps to the default once). New `Host::runLossless` (D3D11 staging copy → `pixel::encode` → paced `sendLosslessVideo`, frame-size check `lossless-frame-too-large`). The player accepts SLP1 frames (up to 64 MiB + 13). `cfg.hevcOnly` no longer set. Error texts for the H.265 encoder failures added.
- `native/mac/{main_mac.mm,host_mac.h,host_mac.mm,player_mac.mm}`: the same quality choice; lossless captures BGRA8 sRGB, `encodeLossless` (pixel codec, paced send); the player decodes SLP1 into a BGRA pixel buffer pool and shows it with an sRGB layer. **Bug fixed from the earlier 2026-12-11 commit:** in `player_mac.mm` the line that shows a decoded H.265 frame had been joined into a `//` comment, so the Mac viewer would never have shown an H.265 picture.
- `public/app.js`, `public/index.html`, `public/style.css`: picture format select (share form and the "Kódolás" box, default H.265). Lossless sharing encodes SLP1 in the WASM pixel worker and sends independent frames; switching the format while sharing restarts each viewer's stream in the new format. A viewer offers HEVC (if it can decode it) and SLP1; it plays the profile the sharer offers, otherwise it is told why (`hevc` / `profile`). Lossless bitrate: the user's setting, else 80 Mbit/s; pacing by frame size.
- `public/direct-web.js`: frame limit 64 MiB + 13 for any frame (was the H.265 limit); an empty socket always takes one frame.
- `test/browser-hevc-transport.test.js`: 2 new tests (a 40 MiB lossless frame is sent in parts and rebuilt exactly; a frame over the limit is not sent).

### Verified here (Linux x86_64; same toolchain as above)
- `npm test`: 77/77 passed. `node --test test/browser-hevc-transport.test.js`: 7/7.
- Native CTest 9/9. CI "Native apps / core" steps run locally: 9/9 passed (core tests, 4K lossless speed, FLAC vs ffmpeg, native sharer→viewer, H.265 incl. refusal and switch to lossless, end-to-end key, rooms after restart, kept room, chat).
- Stalled line (iptables, 2 s total loss): lossless TCP 750 frames, longest gap 3201 ms, last 11 ms; UDP 827 / 2027 / 11 ms — pass. H.265 TCP 785 frames, 0 damaged, 3186 / 6 ms; UDP 906, 0 damaged, 2029 / 11 ms — pass.
- C++ server: server tests against the native server 26/26; native sessions through the native server: pass.
- Windows app cross-compiled with MinGW-w64: `ScreenShare.exe` and tests build with no warnings. Not MSVC, not run.

### Not verified (needs the platform)
- macOS: not compiled here (no SDK); the Mac lossless sharer/player and the H.265 show fix are reviewed only.
- Windows: not run on hardware (D3D11 capture into the lossless path, NVENC/MF for H.265, the player).
- Browsers: no browser could be downloaded here, so the format select, browser lossless sharing/viewing and H.265 in browsers are untested. Test on Chrome/Edge/Safari.


## 2026-12-11 — H.265 path: review, fixes, Linux verification (Claude Code, cloud Linux)

Base: `claude/elegant-gauss-mi4rl5` at 3537b6e (newest; contains `metal-hevc-release`). Nothing pushed or deployed.

### Fixed
- `native/mac/player_mac.mm`: after a decode error the dead VTDecompressionSession was kept (the keyframe path returned early on an equal format), so after sleep/wake or a GPU change every frame failed until the viewer joined again. Now the session is closed and remade at the next keyframe. Parse, configure and decode failures now ask the sharer for a keyframe at once (before: only the forced keyframe every 2 s). Keyframe requests from dropped frames are limited to one per 250 ms and sent outside the inbox lock. `CVMetalTextureCacheFlush` after each commit.
- `native/mac/host_mac.mm`: a frame VideoToolbox dropped (`kVTEncodeInfo_FrameDropped`) no longer forces a keyframe (it made rate overshoot worse). `DataRateLimits` is best effort with 1.5× headroom; before, an encoder refusing it failed `openEncoder`/every encode (no picture).
- `native/core/engine.cpp`: a viewer sends at most one keyframe request per 200 ms (every platform's player asked with every dropped frame).
- `native/windows/mfenc.cpp`: the Media Foundation encoder's keyframe is decided from the NAL units too (not only `MFSampleExtension_CleanPoint`, which some vendors leave out); a keyframe without VPS/SPS/PPS gets them from `MF_MT_MPEG_SEQUENCE_HEADER`; output that is not Annex B H.265 fails the encoder visibly instead of sending it.
- `public/app.js`: a VideoDecoder error (a damaged frame, a GPU reset) no longer ends the viewer's picture for good with the "no H.265/FLAC" message; the decoder is made anew from the next keyframe, and the viewer is refused only if it never produced a frame (3 errors). A bitrate change reconfigures the same VideoEncoder (no new encoder, no forced keyframe, no frames lost while it is made); a rebuild only if it is refused. Viewer keyframe requests served at most every 250 ms. `hvc1` codec strings tried after `hev1`. The sharer is told before sharing when the browser cannot encode H.265.
- `.github/workflows/native.yml`: new step "A stalled line: the H.265 picture comes back" (as the lossless one, with the H.265 fixture).

### Verified here (Linux x86_64 container; Node 22, GCC 13, Boost 1.83, ICU 74)
- `npm test`: 75/75 passed (coturn installed: the TURN test ran). C++ server: `node --test test/server.test.js test/server-relay.test.js` 26/26, `security_smoke.py` 6/6.
- Native CTest 9/9. CI "Native apps / core" steps run locally: 9/9 passed (core tests, 4K lossless speed, FLAC vs ffmpeg, native sharer→viewer, H.265 incl. refusal and switch, end-to-end key, rooms after restart, kept room, chat).
- "Latency: every path" and "A stalled line" cannot run here (no `sch_netem` kernel module). Run instead with iptables (2 s total loss, no added delay): lossless pattern TCP 755 frames, longest gap 3191 ms, last gap 8 ms; UDP 828 / 2024 / 2 ms — pass. H.265: TCP 789 frames, 0 damaged, gap 3192 ms, last 3 ms; UDP 905, 0 damaged, 2025 / 0 ms — pass. H.265 without added delay: direct UDP 593 frames, median 0.4 ms, p95 1.4 ms; relay UDP 593, 0.9 / 1.4 ms; WebSocket 586, 0.9 / 1.2 ms; 0 damaged (localhost transport only).
- C++ relay fan-out: 6 viewers SDR fixture passed (1 relay packet dropped), 2 viewers Main10/PQ fixture passed.
- Windows app cross-compiled with MinGW-w64 (GCC 13, posix threads): `ScreenShare.exe` and all tests build with no warnings. Not MSVC, not run.

### Not verified (needs the platform)
- macOS: no SDK here; the Mac changes are reviewed, not compiled. Run the "Metal HEVC validation" workflow or build on the M4.
- Windows: no run on hardware (NVENC, Intel/AMD MF encoders, the HEVC Video Extensions decoder).
- Browsers: Playwright's browser download was blocked here; Linux Chromium has no software H.265 decoder anyway. Test on Safari / Chrome / Edge with hardware H.265.


## 2026-12-05 HEVC-only development checkpoint

The current user decision supersedes the older dual-mode roadmap: production desktop/browser clients use HEVC Main video only, lossless FLAC audio, and a configurable network budget up to 3,000,000 kbit/s (3 Gbit/s). SLP code remains for legacy fixtures and is not an active production video fallback. The actual HEVC Main codec target is limited to 800,000 kbit/s at most, and further limited by device capabilities and congestion; this is not a measured 3 Gbit/s throughput or aggregate network rate guarantee. No deployment or platform build is claimed. See `HEVC_UPGRADE.md` for exact work and limitations.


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

## 2026-12-03 — Integrated into Shreklyx/screeen; Linux, Windows and macOS built and tested in CI

The user chose lossless only ("no H.264"). This V0.3 tree replaced the H.264 version on branch
`claude/elegant-gauss-mi4rl5`. Every change and every number below comes from commits and CI logs on that branch.

### Commits

- `1fb05f0`: the V0.3 tree on top of `20763cb` (the AEGIS-128L release). It takes every changed and new file except
  `node_modules/`, `__pycache__/` and `verification-v03/`. No sender encodes H.264 any more.
- `7f5050f`: adds `#include <cstdint>` in `native/core/json.cpp`, `native/windows/capture.cpp` and
  `native/windows/update.cpp`, because GCC 15 on Ubuntu 26.04 (`ubuntu-latest`) no longer includes it transitively. The
  web test job moved to `ubuntu-24.04`, because the pinned Playwright has no Chromium for 26.04.
- `73cb144`: `ss-cli host --pattern --bars` draws six colour bars for the Windows window test, which looks for bars.
  The noise pattern had shown "bars 0/6".
- `f2e8f92`: CI runs `apt-get update` before installing ffmpeg, because stale package lists returned 404.
- `777c3dc`: `server-cpp` compiles again. `path` was declared inside the request loop but used after it by the
  upgrade's origin check.
  - `test/server-relay.test.js` now buffers WebSocket messages. A message that arrived before `next()` was called got
    lost, so the test failed intermittently against the native server.
  - New CI job `cpp-server` builds `server-cpp` and runs `test/server.test.js` and `test/server-relay.test.js` against
    it through `SCREEEN_SERVER_BINARY`: 20/20 pass.
- `d920335`: CI runs `pixel_tiles_test` and `pixel_lossless_bench 3840 2160 15` on Linux, Windows and macOS.
- `e6db0f5`: user-visible text matches the lossless version.
  - The website's download box no longer promises GPU H.264 encoding.
  - The release notes now describe SLP1, lossless sound, CPU encoding, Metal on the Mac and the three ciphers. They say
    that 2.0.75 and older cannot exchange pictures with this version.
  - The Windows UI screenshot fixture names the SLP1 encoder.

### Builds and CI

- The previous agent never compiled the Windows sources (MSVC x64, `/MT`) or the macOS sources (Xcode, arm64,
  deployment target 12.3). Both compiled on their first CI run. Their only failures were the test fixtures and the CI
  environment issues listed above.
- Every job of "Native apps" run 79 (`f2e8f92`) and run 80 (`d920335`) passed. The jobs are:
  - core: the Linux tests and the end-to-end runs with netem;
  - windows: build, smoke tests, UI screens and the picture shown while watching;
  - mac: build, signature, Keychain, smoke tests and UI;
  - publish.
- Those two runs published desktop releases 2.0.79 and 2.0.80 to `desktop-latest`, and installed apps update
  themselves.
  - 2.0.75 (`20763cb`) was the last H.264 release.
  - Runs 76–78 failed in CI and published nothing.
- Every "Server and website" run since `777c3dc` passed. Each runs the Node tests, the Playwright browser session and
  `cpp-server`.

### Measured in CI

These are GitHub-hosted, shared runners. The macOS runner is GitHub's Apple-silicon runner, not an M4. The codec runs
alone here, without capture, display or network.

SLP1 at 4K, 15 frames plus a warm-up, p50/p95/p99 in ms. "Surface" is the direct decode into a padded surface:

| 4K fixture | Bytes per frame | Linux x86_64 encode / surface | Windows x64 encode / surface | macOS arm64 encode / surface |
|---|---|---|---|---|
| Flat | 129,853 | 1.22/1.96/1.96 · 1.40/2.48/2.48 | 1.23/1.26/1.26 · 0.91/1.02/1.02 | 1.38/2.25/2.25 · 1.92/2.88/2.88 |
| Desktop | 148,513 | 1.27/1.33/1.33 · 1.41/1.43/1.43 | 1.27/1.63/1.63 · 1.02/1.05/1.05 | 1.41/3.82/3.82 · 1.78/2.80/2.80 |
| Synthetic motion | 19,078,708 | 5.40/13.64/13.64 · 1.86/2.71/2.71 | 8.01/13.95/13.95 · 1.42/1.56/1.56 | 6.35/8.72/8.72 · 2.05/3.59/3.59 |
| Noise | 33,177,613 | 10.44/12.73/12.73 · 2.16/3.03/3.03 | 22.12/22.92/22.92 · 1.45/1.60/1.60 | 12.43/28.17/28.17 · 2.62/4.79/4.79 |

Transport and network paths, from the core job on Linux with two `ss-cli` apps over loopback:

- `sscore_test`, in-process loopback with 8192-byte independent frames, p50/p95/p99:
  - 0.049/0.057/0.125 ms without FEC;
  - 0.095/0.103/0.148 ms with FEC.
- Frames shaped with netem, using the small synthetic pattern (not full-screen frames). Every SLP1 frame is
  independent: "keyframes" equals frames. Median frame latency in ms:

| Path | Netem delay | Median latency (ms) | Frames | Skipped |
|---|---|---|---|---|
| Direct UDP | none | 0.2 | 716 | 0 |
| WebSocket | none | 0.3 | 711 | 0 |
| Direct UDP | 20 ms one leg | 22.6 | 695 | 0 |
| UDP relay | 2 × 20 ms | 42.8 | 692 | 0 |
| WebSocket (TCP) | 2 × 20 ms | 44.5 | 654 | 24 |
| Direct UDP, 1% loss | 20 ms | 22.6 | 570 | 121 |
| UDP relay, 1% loss | 2 × 20 ms | 42.8 | 647 | 27 |
| WebSocket, 1% loss (CUBIC) | 2 × 20 ms | 594.9 | 207 | 418 |
| WebSocket, 1% loss (BBR) | 2 × 20 ms | 53.1 | 633 | 25 |
| WebSocket at 8 Mbit/s | 2 × 20 ms | 1307 | 201 | 300 |

### Not done, and why

- **Device latency.** No one has measured capture-to-display or capture-to-sound latency on an M4 or any physical
  display. This environment has no Mac and no display, and the CI runners have only virtual displays.
- **HDR and 8K.** SLP2 HDR and high bit depth exist only in the codec, its tests and `ss-cli --8k-pq`. The apps send
  8-bit sRGB BGRA, and 8K does not fit the 64 MiB SLP1 frame limit.
- **Real links.** Throughput on real links is computed, not measured. At the 80 Mbit/s internet budget, a 1080p frame
  that does not compress (film, games) leaves about every 0.8 s and a 4K one about every 3.3 s. A desktop or text
  compresses to about 150 KB per 4K frame.
- **Deployment.** SSH staging was not done: this environment has no access to the server. The user deploys with
  `sudo bash deploy/install.sh`; until then browsers keep the old (H.264) page, which cannot exchange pictures with
  2.0.79+.
- **server-cpp.** It is built and tested but not deployed. The Node server stays in production.

## 2026-12-03 (later) — Review of the integration, fixes, and what CI found

A review workflow read the integrated tree from three sides, and an adversarial verifier then checked the findings. The
three sides were:

- the SLP1, SLP2 and FLAC decoders on hostile input;
- the transport's bounds;
- the server and the media negotiation.

Each finding fixed below was first reproduced, here (Linux x86_64, Node 22) or in CI. The figures come from scratch
scripts run against the real server and from CI logs.

### Fixed

- **`6356602` — `/direct` took a frame-sized message from anyone.** Before, the server accepted a 64 MiB message before
  the session proof. Now a connection may send at most 64 KiB until its HMAC proof, then 64 MiB + 128.
  - ws 8.22 keeps this limit in the connection's receiver, `ws._receiver._maxPayload`. If that field is missing, the
    connection is closed with 1011. The test checks both limits.
  - Measured with strangers sending 32 MiB first messages:
    - 8 strangers: server RSS 62 → 253 MiB before, closed with 1008 only after the whole message. After: 62 → 100 MiB,
      closed with 1009 at the frame header.
    - 16 strangers: 301 MiB before, 122 MiB after.
  - Tested on Node and server-cpp.
- **`7cd7205` — ping flood on `/ws` and `/direct`.** The Node server answered every WebSocket ping and held the answers
  while the client read nothing. No password, room or session was needed.
  - Now a connection may send 20 pings per 10 s; past that it is closed. The Mac app's `NSURLSessionWebSocketTask`
    sends one ping when it opens, because it learns from the pong that the socket is open. `autoPong: false` would
    therefore break it.
  - Measured with one connection pinging for 4 s: RSS 62 → 993 MiB before, 62 → 64 MiB after, and the connection is
    closed at once. 16 such connections at once peak at 69 MiB.
  - server-cpp was not affected: it stayed at 6 MiB, because Beast answers one ping at a time and reads nothing
    meanwhile, so the client backs up instead.
  - The new shared test accepts either outcome, closed or no longer read. The old Node server fails it.
- **`c5a707b` — a black, then frozen, square around a Windows sharer's pointer in browsers.**
  - The pointer pass wrote the pointer's alpha, which is 0 around the arrow, and browser viewers blended it. The pass
    now keeps the picture's alpha.
  - The browser's picture worker now draws opaque (`ss_pixel_opaque`, WASM SIMD, after the exact decode). The codec's
    own decode is unchanged.
  - Unit test on 1×1 up to 257×129: alpha 255 everywhere, colours exact.
  - `ss-web.wasm` was rebuilt: 89,934 bytes, byte-identical on rebuild.
  - CI's `ss-cli view` counts `notOpaque` frames. In run 83 it was 0 in both Windows results, over UDP and over the
    WebSocket.
- **`92ee8fa` — the page's canvas was again as large as the picture,** with CSS shrinking it. iPhone Safari gives up on
  a 4K canvas. The canvas is again at most the screen's pixels where it is shown, and the frames are untouched.
- **`8391b5f` — two Windows fixes.**
  - Use after free: leaving a room freed the engine while the player's thread could still be decoding and then call
    it. `VideoPlayer::detach()` now stops the thread first, as the Mac player does.
  - Sharing used to refuse every output with more than 8 bits per colour. Now only an HDR output is refused, with a
    Hungarian explanation and the Settings path. A 10-bit SDR link shares the 8-bit desktop and says so in the info
    line.
- **`69956f7` — CI alpha checks.**
  - Windows: the pointer now moves during the smoke share, so it is drawn into the checked frames.
  - Mac: alpha is reported, not failed (see below).
  - `ss-cli view` reports the first non-opaque frame (`firstNotOpaque`). It was checked here with a pattern carrying 9
    known transparent pixels; the count, box and alpha range came out as made.
- **`f46433c` — the website's resolution list.** "Automatikus – a gép alapján" now says "natív méret": automatic always
  means the source's own size at 60 FPS.

### What CI found

- **Run 81 (`e6db0f5`):** green after one re-run of the Mac job, whose first attempt got no runner. It published 2.0.81.
- **Run 82 (`6356602`):** core failed "Latency: every path".
  - The "WebSocket, 8 Mbit/s" median was 1586 ms against the 1500 ms limit. The same row in runs 77, 79, 80 and 81:
    1306.7, 1310.9, 1307 and 1300.2 ms.
  - Run 82 had the same runner image as runs 79 and 80 (ubuntu26 20261122.9).
  - The commit changed only `/direct`'s message-size limit, and no mechanism linking the two was found.
  - It could not be reproduced here: this container's kernel has no netem.
  - Run 83, with the same server code, measured 1170.3 ms. Run 82's 1586 ms was therefore that run's own variance, not
    the change: six runs gave 1170–1586 ms. The limit stays at 1500 ms; if it trips again, it needs a look.
- **Run 83 (`8391b5f`):**
  - Windows and core: green. The core's network table matched run 80: 22.5 ms direct, 42.6 ms relay and 44.3 ms
    WebSocket through 20 ms legs, and 50 ms over the lossy WebSocket with BBR.
  - Mac: failed the new alpha check. Frames that came straight from ScreenCaptureKit had alpha other than 255: 24 of
    144 over UDP and 43 of 139 over the WebSocket. The Mac app hands ScreenCaptureKit's `32BGRA` buffer, with its
    stride, to `pixel::encode` and touches no pixel. These bytes therefore travel exactly as captured, and every
    viewer draws opaque:
    - the Windows window swap chain ignores alpha;
    - the Mac Metal layer is opaque;
    - the browser runs `ss_pixel_opaque`.

    The Mac CI now reports these frames instead of failing, together with where the pixels are, so their source can be
    seen. Where they come from is not known yet.
- **Run 84 (`7f6a617`):**
  - Core: green. The slow-line row was 1325 ms.
  - Windows: green, with `notOpaque` 0 over UDP and over the WebSocket, and the pointer moved by a script during the
    share. The artifact's first received frame (`from-app.slp1`, decoded with `public/pixel-lossless.js`) shows the
    runner's desktop with every alpha 255, but no pointer. The runner apparently shows none, probably because a VM
    without a mouse hides it. So this check covers the desktop copy, not the pointer pass; the pointer pass's fix
    rests on the code and the review.
- **"Server and website" run 44 (`6051e3d`):** green, including the new server-cpp sessions. Each path carried every
  frame exactly and every FLAC frame whole:

  | Path | Frames | FLAC frames | Median latency |
  |---|---|---|---|
  | UDP | 299 | 2000 | 0.1 ms |
  | Relay | 299 | 1999 | 0.1 ms |
  | WebSocket | 283 (7 skipped) | 1959 | 0.2 ms |
  | WebSocket, ChaCha20-Poly1305 | 290 (1 skipped) | 1958 | 0.2 ms |

### server-cpp carries real sessions

Here, two native `ss-cli` apps shared and watched through the built server-cpp, with its own relay. Each session sent
the noise pattern for 5 s, and every frame arrived pixel-exact (0 pixel errors, AEGIS-128L):

| Path | Frames | Median latency |
|---|---|---|
| Direct UDP | 298 | 0.2 ms |
| Relay, server's UDP port | 296 | 0.3 ms |
| WebSocket | 288 (1 skipped) | 0.5 ms |

CI's `cpp-server` job now also runs such sessions, besides the 22 tests (`.github/workflows/web.yml`, "Native sessions
through the native server"). There are four paths: direct UDP, the server's relay, its WebSocket, and its WebSocket with
ChaCha20-Poly1305 as a browser uses it. Each sends the pattern and a tone. It requires more than 100 exact frames, more
than 1000 whole FLAC frames and the expected cipher. All four passed here, run as CI runs them.

### Open

- **Strict audio, for the user to decide.**
  - Today a viewer whose output runs at another sample rate, or has fewer channels than the source, plays silence and
    says why. A Mac sharer whose output is at 44.1 kHz shares no sound at all.
  - The H.264-era code let the OS convert instead (48 kHz, `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM`, downmix).
  - The choice: either keep strict silence with the explicit message, or allow OS or browser conversion with an equally
    explicit "converted" note. Either way, AGENTS.md's rule holds: transport fidelity is not OS-mixer fidelity.
- **The slow-line WebSocket latency** varies from run to run (1170–1586 ms over six runs) around the drop rule: about
  1 s for the oldest unacknowledged frame. It has not been measured on a real slow link.
- **The Mac's non-opaque pixels:** see the next run's `firstNotOpaque`.

## Latest checkpoint: Metal NV12
See METAL_UPGRADE.md for exact changes, Linux test results and required Apple Silicon verification. Do not mark the hardware path verified without real tests.

## 2026-12-17, Claude: 2.1.0, fixes after the review of the HID update

- **Clicks on the Mac picture** (`mac/main_mac.mm`): the faded status and chat notification took them
  (`SSPassThrough`, `_pop.hidden`), and the window's own buttons lost theirs to the picture (`onPicture:`). The chat
  notification had collapsed to an empty dot. Test: `mac_picture_click_test`.
- **Version**: 2.1.0 for a local build, 2.1.<run> in CI. A local 2.0.0 was replaced by any published 2.0.x.
- **"Helyi egér elsőbbsége" with a precision touchpad**: its raw input has no device handle (`kTouchpadHandle`). Our own
  injected clicks have none either: the mark tells them apart, and a count until a mark was seen (`own_presses.h`).
  Whether Windows hands the mark back in raw input is not documented; the count covers the case that it does not.
- **`pair-closed {id, why}`** (core/engine.h): the engine takes back the pairing question it showed. Both apps put a note
  in its place. On Windows Enter does nothing in that question. On the Mac it is asked outside the main queue, or the
  event could not arrive. Tests: `pairing_session.sh`, `mac_pairing_alert_test`.
- **Documents**: no approval step exists for a paired device (`unattendedControl`); the guides said it did.
- **The user decided against the RP2040 board**: input on the PC stays with SendInput.

Verified here: see VERIFIED_STATUS.md. Windows was only cross-compiled, never run, and no touchpad was tried.

Noticed, not changed: with "Kérés nélküli vezérlés" off, the always-available Mac asks before each control
(`controlRequest:`). "Engedem" is the default button there, so a stray Enter says yes.

## 2026-12-17, Claude: `claude/esport-2026-12-15` merged into 2.1.0 (96ac3e9), on the user's word

The user asked for the release with everything in it. Nine files conflicted; both sides' work is kept. Every branch on
GitHub and the source of the published 2.0.126 (a299982) are now contained in this one.

What the two sides needed together, and Git did not show:

- **A held controller is let go when the capture ends** (`PadReader::run`, `MacPadReader::stop`). The empty state sent on
  focus loss speaks of keys and buttons only, and the periodic state kept the last stick position pressed. Test:
  `mac_capture_devices_test` (a made-up GCController; it fails without the fix). The Windows half is compiled only.
- **Our own virtual mouse is not this PC's mouse** (`ownVirtualDevice` in `windows/local_hid.cpp`, the ids now in
  `vinput_shared.h`): with the driver installed, "Helyi egér elsőbbsége" would have taken each remote click for a local one.
  Checked with a simulated Windows API outside the repository, not on Windows.
- **Windows reads the controllers only once the capture has begun**: `ClipCursor` may refuse, and that path returns early.
- **`controlReply` carries `pads`** next to `request`; esport's `grantMessage` is gone.
- **"kontroller nem megy át"** is said only where a controller is connected (`PadReader::any`, `MacPadReader::any`).
- **The website's texts** for `permission`, `timeout` and `busy`.
- **The release gate** (`native.yml`) now also runs `local_mouse_test`, `pairing_session.sh` and the four Mac app tests.

Verified here (Mac, Apple silicon): 22 of 22 native tests; control 26, pairing 4, audio 6, invite 14, account 17, all ok;
local gaming 256 HEVC frames and 1999 Opus packets; `npm test` 105 passed, 0 failed, 1 skipped (no coturn). The signed Mac
app watched a local sharer without a window (307 frames). Windows: cross-compiled with no warning in our own sources.

CI: branch 96ac3e9, Native apps 128 (core, windows, mac) and Server and website 71 green, and so were both validation runs
of PR 6. The user merged PR 6 (f6bc72b, the same tree); Native apps 129 on `main` published **2.1.129**. On windows-latest
the app shared its screen bit for bit and watched (675 frames), the service and the agent came back, 2005 of 2005 input
events were applied under each load. On macos-26 the app shared with sound, watched (362 frames), and the controlled Mac
pressed 205 of 205 events. Chromium against ss-cli: every check of `control_native.py` passed.

**Not verified:** a real controller, a real touchpad, two real computers, H.265 from the Windows app (that runner has no
encoder), the cross-compiled Windows exe in `Windows/` (never started), the live server. **Not done:** the live server was
not updated, so browser control is not on the website until `deploy/install.sh` is run there with the owner's approval.
The virtual input driver is still unbuilt, so controllers reach no PC yet.

## 2026-12-20, Claude: 2.2.0, accounts instead of the sharing password, and the control panel

What the user decided: no sharing password any more, one makes an account; without one only temporary viewing;
nothing of the app shows before that; then one's own computers can be controlled; and a tidy control panel, the same on
the Mac and on Windows, that shows what is on, when and why everything switched off, and from which one can quit.

**Server** (Node and `server-cpp` alike)
- `REQUIRE_ACCOUNT` (off in the code, on in `docker-compose.yml` and the installer) and `REGISTRATION` (`open` / `closed`).
  With it: `host` and `join` need a signed-in connection (error `account`), an invitation's token still lets a guest watch,
  `account-register` takes no sharing password (5 new accounts an hour from one address, 500 in all). A signed-out viewer is
  closed (`closed account`, in the account's own control room `closed owner`).
- Without it everything works as before. An older app's `password` still opens a room where `HOST_PASSWORD` is kept.
- An older server refuses an `accounts.json` with more than 50 accounts: see the README before going back.

**Apps**
- `native/common/control_panel.h` makes every word of the panel (and the pairing help) for both apps; they only draw it.
  Test: `control_panel_test`. Key: K, on the Mac ⌘K. Open by itself in control rooms, closed in watching rooms, each kept.
- The gate: a new account, signing in, a temporary link. Then three tabs: Megosztás, Nézés, Gépeim (the old Fiók tab).
  "Irányítás" joins and asks for control at once; not paired yet, it asks for the room's full link.
- An old server (no `REQUIRE_ACCOUNT`) answers `auth` to a new account: the app tries the password an earlier version kept,
  then asks for it once.
- Fixed on the way, Windows: typing in the chat while watching, Enter and Escape (`IsDialogMessageW` took them), a double
  click no longer toggles full screen while driving, the invitations menu opens. Mac: "Nincs ilyen szoba" after Irányítás
  (the keychain helper ran the run loop and let events in), the bar gives way instead of widening the window.
- Windows, the small windows over the picture (`showOver`: the note about a switch, the chat's newest message): drawn into
  a bitmap and given to Windows with their place and size in one call (`UpdateLayeredWindow`). Drawn with Direct2D onto a
  new layered window, the first picture was lost now and then (a black box, no error); and while the app's window moves
  something it is always due for painting, so neither a timer nor a click-through window's WM_PAINT gets a turn.
  `--ui-shot` looks for them on the screen's pixels, ten new windows in a row, also with the desktop active.

**Website**
- `account.js` is the gate and "Gépeim", `app.js` the rest: every sharing and watching connection signs in by itself
  (`ACCOUNT.signIn`), `ask()` is the page's own question box, `showPairing()` takes the pasted link. Nothing is shown until
  there is an account or a temporary link. Passkeys and the authenticator code moved under "Biztonság és passkey".
- On a server of the older kind a browser still needs the sharing password at every sharing: asked once a tab.
- On a phone held sideways nothing showed before the first picture (the player had no height): fixed.

**Version**: 2.2.0 for a local build, 2.2.<run> in CI: above the published 2.1.129, which lacks all this.

**A test's own fault**: `input_bench.sh` passed the sharer's key on the command line; Git Bash on Windows takes an argument
that begins with "/" for a path and changes it, and one key in 64 does. That fits run 130, where the viewer never got in (0
events in all three loads); its log did not show the key, so it is the likely reason, not a proven one. The viewer now
takes the key from the pairing's file, and the test prints what each side said when an event is lost.

**Verified** here (Mac, Apple silicon): 24 of 24 native tests; control 26, pairing 4, audio 6, invite 14, account 17, the Mac
window on a server that wants accounts 18, control from Chromium 12, all ok; local gaming 229 HEVC frames and 1997 Opus
packets; `npm test` 110 passed, 0 failed, 1 skipped (no coturn); `account_session.py`, `pixel_session.py`, `to_native.py`.
CI on the working branch: Native apps 138 (f44cd4b: core, windows, mac) and Server and website 74 (7a014f7, the same server and
website) green. On windows-latest all 25 UI checks passed (they look at the screen before any message is handled), the app
shared bit for bit and watched (674 frames), the service and the agent came back; 2005 of 2005 input events under each load. On
macos-26 the app shared with sound, also H.265, watched (253 frames), and the controlled Mac pressed 205 of 205 events.

**Not verified:** two real computers, a real mouse, touchpad or controller with this version; the new screens used by a person;
the website in Safari, Firefox or on a real phone; H.265 from the Windows app (that runner has no encoder); the cross-compiled
Windows exe in `Windows/` (never started); `deploy/install.sh` as a whole; the live server. Off-screen pictures of the Mac app on
macos-26 show white boxes where Liquid Glass is: that runner cannot draw it off screen, the same test is right on macOS 27.

**Released** on 2026-12-20 at the user's request: `main` moved forward to 5fa58ff, Native apps 139 and Server and website 75
green, `desktop-latest` is 2.2.139. Installed apps offer it, the user clicks to install.

**The live server**: its owner updated it on 2026-12-20, it serves 2.2.0's website. For the next time: `deploy/install.sh`
pulls the branch its folder is on. On the old release branch, `claude/elegant-gauss-mi4rl5`, it says "Already up to date"
and keeps the old version, so there first `git fetch origin && git checkout main`.

## 2026-12-20, Claude: less delay (after 2.2.139)

What the user asked for: less delay, "zero". Zero there is not: the picture is captured, encoded, sent, decoded, and a 60 Hz
display changes it every 16.7 ms only. What was needless is gone.

**What held the picture up** (measured on a Mac with an M4 unless it says else; sender, engine and viewer real, one computer)
- The pace was counted from the last picture's start ("not sooner than a frame after it"), so one late picture made all that
  followed wait. Played through in a simulation (60 Hz screen, 60 FPS, not a real PC): on Windows 8.5 ms on average before
  the encoder and 57 pictures a second, on the Mac 4.4 ms; with the new rule 0.05 ms and 60.
- The Mac used VideoToolbox's low-latency rate control. For HEVC it is the slower one: 8 ms a picture against 5.7 in 1080p,
  in 4K 20 against 11, which is more than a frame's time at 60 FPS (47–53 pictures a second came out).
- A keyframe every 2 s is ten times as big as the others: on a 15 Mbit/s line everything behind it waits about 200 ms.
- On a still screen the Mac sent the same picture again with the time it was captured first. The viewer took the rest for a
  queue on the line, the bitrate fell to the least there is (1 Mbit/s), and after the rest only keyframes went for a while.

**What changed**
- `native/common/frame_pacer.h`, for both apps, no system calls in it (`frame_pacer_test` plays screens of 30–240 Hz, slow
  encoders, games that stutter, a 1000 Hz mouse): a picture that comes at its time goes at once, only the average is kept.
- Mac (`host_mac.mm`): the capture has a queue of its own and leaves the newest picture where the video queue finds it. The
  usual real-time mode; `SS_VT_LOW_LATENCY=1` opens the other one, to compare. Keyframes only when a viewer asks.
- The encoder's clock goes on by a frame's time at most from picture to picture. With the real times it took its slower way
  after seconds at one picture a second, and in 4K needed 24 ms instead of 11 for three seconds when the screen moved again.
- Sharpening: in the usual mode a page that appears at once starts blurry and one picture a second hardly made it sharper. So
  a still picture goes again at the full pace for 90 pictures (15 with a processor's encoder), between the screen's own.
  They are a few hundred bytes each. They carry the present time, and the mark of a packet sent again (flag 2): the viewer does
  not measure the line by them. Without it the estimate fell to a fifth now and then.
- Windows (`host.cpp`, class `Turns`): the same pace; a move of the pointer alone never holds up the screen's next picture.
- No keyframe by the clock from the website either (`public/app.js`; it takes effect with the next update of the server).
- `engine.cpp` asks for a keyframe itself when four pictures wait and one is dropped (nothing else would, now).
- `direct.cpp`, `drain()`: a big picture goes on in the loop's next round, not after a timer. `net.cpp`: that thread has a
  higher priority than a game's.
- The control panel says "teljes képernyőn (F) gyorsabb lehet" when the picture is in a window and has been over 35 ms late
  here, the way there not counted, for five seconds.

**Measured** (capture to arrival at a viewer on the same Mac, released against new, in turns)
- 1080p, 60 FPS: 8–20 ms and 20–23 at the 95th percentile, now 6–8 and 7–10. After four seconds of a still screen the released
  one gave 2, 11, then 30 pictures a second, all keyframes; now 60 from the first second.
- 4K, 60 FPS: 48 pictures a second and 33 ms, now 60 and 12–14.
- A still page full of 12 px text, sharpness in dB: 1080p at 12 Mbit/s 41.2 after half a second (released: 38.4, and 42.4 after
  4 s); at 5 Mbit/s 37.1 after a second (27.7, 30.6). In 4K at 50 Mbit/s 39.3 (40.9, 45.4 after 4 s): less sharp there.
- From the viewer's finished picture to the screen: 5–6 ms in a window on one display, 40–42 on another one on the same Mac,
  8.5 over that whole screen. That is the window system's, not ours: hence the hint.
- GitHub's Mac with its real screen (macos-26, the app shares, `ss-cli` watches), H.265 at the 95th and 99th percentile:
  released 27 and 114 ms (run 139), now 17 and 21 (141), 23 and 42 (142); 175 pictures in 8 s, now 242 and 232; 6 keyframes,
  now 2. The pictures sent again are in these numbers (they carry the present time, so they make the median look better than
  it is).

**Verified**: 25 of 25 native tests here, `npm test` 110 passed, 0 failed, 1 skipped (no coturn); the new Mac app watched a test
picture without a window; the Windows app compiles here. On GitHub, on the branch `claude/less-delay-2026-12-20` (started by
hand, so nothing was published): Server and website 76 (3fdee6e), Native apps 141 (24131fa) and 142 (583ab9a, the last change
of the code) all green, each with the core, Windows and Mac.
Native apps 140 failed on the Mac only: the new check in `mac_capture_stop_test` was too strict for that slow machine.
The core's "WebSocket, 1% lost" varies by chance: 265, 262 and 131 ms in runs 140 to 142, 123 to 324 in the 32 runs before.

**Not verified**: H.265 from the Windows app on a real PC. GitHub's Windows has no H.265 encoder, so the new pace ran there with
the lossless format only, and the longer run without a keyframe (NVENC: without end, Media Foundation: 3000 pictures) not at
all. Two real computers; a person's eyes on a still page; displays over 60 Hz (played through in the test only).

Not worth trying again: the glass bar over the picture is not what slows it; a keyframe, `MaxAllowedFrameQP`, `Quality` and
`SpatialAdaptiveQPLevel` do not make a still page sharper; `MaximumRealTimeFrameRate` does not keep the encoder quick.

**Released** on 2026-12-20 at the user's request: `main` moved forward to 0148daa, Native apps 143 and Server and website 77
green, `desktop-latest` is 2.2.143.

## 2026-12-23, Claude: always available, after an update (after 2.2.143)

**Corrected on 2026-12-24**: the Mac part of this, released in 2.2.147, did not help on the user's Mac. What it was built on
(off, then on, renews the registration) had been misread from the trials. What holds is in "the agent, once more" below;
the Windows part stands.

The user sent macOS's crash report of the released 2.2.143: the always-available agent, started by launchd, was killed at
once ("CODESIGNING", "Launch Constraint Violation"). The app itself was not hurt. The fault is as old as the agent.

**Why** (Mac): `SMAppService` registers one program. With no Apple team in the signature macOS knows it by its code hash
(`launchctl print gui/501/hu.mozizas.screenshare.agent` shows it as `cdhash`), and every update is another hash. Apple's
header says it too: after the executable changed the service has to be registered again, off first.
**And on Windows**, found while looking at it: the service runs its own copy, `%ProgramFiles%\Screeen\ScreeenHost.exe`, made
when it was set up. Nothing ever replaced it, so a PC with "Állandó elérés" on stayed on the version it was turned on with,
silently: the less delay of 2.2.143 does not reach it either.

**What changed**
- Mac (`main_mac.mm`, `renewLoginItem`): the app remembers the code hash it registered (`agentCode` in its defaults). When it
  starts, and when it comes to the front, and the login item is on with another hash (or none remembered: every version
  until now): off, and on again when macOS says it is off. An app that quits in between goes on at its next start
  (`agentAgain`). An agent its owner had quit "a következő bejelentkezésig" stays quit (`agentStay`: the start that
  registering causes ends at once). Not from a disk image, and not what is off or waits for approval in System Settings.
- Windows (`svc::hostVersion`, `olderAgent`): Gépeim has a row "Frissítés az új verzióra" while the copy is an earlier version,
  the app asks once per version after the sign-in, and "Bekapcsolás" sets the service up anew when its copy is old. All
  three run `--install-service` as an administrator, which could always replace the copy.
- `mfenc.cpp`: two seconds between keyframes, then 3000 pictures. An encoder that refuses the second keeps the first.
- For tests: Mac `--login-item renew`, Windows `--agent-copy <log>`; `native/tests/mac_agent_update.sh` (GitHub's Mac only: it
  installs the app and turns its login item on).

Until a version has the fix: Mac, up to and with 2.2.147: turning it off and on again under Gépeim, but only after macOS has
refused it (some ten seconds after the updated app was started). Windows, before 2.2.147: off with "Eltávolítás", and on.

**Verified**: 25 of 25 native tests here. On GitHub Native apps 144 (f6e3231) all green, core, Windows and Mac: there an update is
put in place the way the app does it, and the new version's agent runs, also after a crash; one its owner had quit stays
quit until the next login. Trials with a small app of its own (branch `claude/agent-trial-2026-12-23`, macOS 27.0.1 and
26.7.3) seemed to say that off and then on renews the registration (wrong, see the correction above). On macOS 26.7.3 the
very first start after turning it on failed twice ("spawn failed", exit code 78); launchd's next try worked.
**Not verified**: that macOS's refusal is gone. GitHub's Macs run with the protection off (`launch_constraints_enforced: 0`), so
nothing is refused there; that takes a Mac like the user's, with this version released to it.

## 2026-12-23, Claude: the sound, and what is left of the delay (after 2.2.143)

The user: "nézd meg a hangot nem megy", and less delay everywhere.

**Why it was silent**: the viewers' buffer played only where the speakers run at the sound's own rate. The user's Mac plays at
96 kHz, the shared sound is 48 kHz: the app stayed silent and said nothing, the website showed an error. (With the released
version 48 000 Hz in Audio MIDI Setup should help; not tried.)

**What changed**
- `native/common/audio_ring.*`, `resample.h`, and the same rules in `public/direct-audio.js`: any rate (the apps convert, on the
  website the browser does), a downmix where there are fewer speakers. At its own rate every sample is still the one sent.
- How long the sound waits is measured: each packet's lateness against the speakers' clock, in windows of half a second over
  fifteen seconds. One lone hold-up does not count, a second one does. What is in the buffer beyond that is played past, with
  a crossfade. Before, every hold-up stayed in it for good, and so did what the two computers' clocks drift apart.
- The Mac asks ScreenCaptureKit for 48 kHz stereo whatever its own output is. Windows goes on trying when there is no sound
  device at the start, asks for the sound about every 3 ms and plays with one real device period queued.
- The statistics say how long the sound waits ("várakozás"), in the apps and on the website.

**Measured**: the real buffers, played through on simulated networks, released against new. On a cable 7.7 ms, now 6.0. After one
hold-up of 150 ms it stayed 153 ms late for good, now 6.0. With clocks 100 ppm apart 6 ms more every minute, now 8–9 throughout.
The apps' and the website's player, sample by sample on twelve bad networks: no difference. In Chrome 159 exact at 44.1, 48,
96 and 192 kHz, and played in real time on this Mac's 96 kHz speakers (muted) with nothing missing. The Mac app's own output on
the same speakers (`MacAudioOut` as it is; what goes to them kept, zeros played instead): a tone comes out at its level,
clean to 91 dB, in 18 s without a gap with 20 ms at once, as a Mac shares it. In a run before that there was one, most
likely the check's own: macOS woke its sending thread 2 to 10 ms late all the time.

**Tried and left out: the Mac's sound about 20 ms sooner.** ScreenCaptureKit hands the sound over in blocks of 20 ms (960
samples); a Core Audio process tap can give 128 samples at a time. How much sooner a sound really is there could not be
measured: on none of GitHub's Macs did both bring sound (Intel with macOS 26.7.3: only the tap; Intel with 15.8.3 and Apple
silicon with 26.7.3: neither). On the last one macOS had two questions on the screen, one of them most likely the tap's own,
though the app had the screen recording's permission. Nobody answers that at a Mac that is always available, and a tap
without its permission is silent and says nothing. The trial is on the branch `claude/agent-trial-2026-12-23`,
`trial/sound/`; to go on, it takes a real Mac and its owner's permission.

**The picture on the website** (1080p, 60 FPS, Chrome 159 on an M4, server and sender on the same Mac; 50th, 95th percentile): from
the capture to the page 10.1 and 13.0 ms, the decoder 1.4 and 2.4, waiting to be drawn 0.0 and 0.1, drawing 0.2 and 0.4;
together 12.0 and 15.7. The page holds nothing back, there is nothing to gain in it. Read through again without finding a
needless wait: the network's pace, the Windows viewer (one frame queued, tearing), NVENC and Media Foundation.

**Not verified**: sound between two real computers; the Windows changes on a real sound device; Safari and Firefox.

## 2026-12-23, Claude: Zeylu, the new name, logo and look

The user wanted Codex's Zeylu look of 2026-12-21 in the project. It was the released program with another name and logo, so its
changes were merged file by file onto the two parts above. The logo contains the name, so the name came with it.

- Taken over: the name in every window, menu, question, installer, shortcut and page, new authenticator and passkey labels;
  the icons; the logo in the website's header; the Mac's icon in the menu bar while the app is open. The logo's files are
  in `Zeylu/`. The apps' and the website's other colours are as they were.
- **Technical names stay**, or the installed apps could not update and would lose their settings and permissions: the bundle's id,
  the keychain's service, `Screen Share.app`, `ScreenShare.exe`, the setup's names, the feed, the Windows service, the window
  classes, the registry keys, the signing identity.
- **The Mac's file is still `Screen Share.app`**, and macOS would show that name in Finder, the Dock and System Settings. It shows
  another one only when `CFBundleDisplayName` is the file's own name and an `InfoPlist.strings` has the new one: hence
  `Info.plist.in` and `hu.lproj/`. Tried with test bundles in Hungarian, English and German. After an app is replaced
  macOS goes on showing the earlier name until the bundle is registered again (`LSRegisterURL`, `showOwnName`).
- macOS 27 draws the new icon at full size, without the grey frame it puts around odd shapes. `app.icns` is in the repository
  now (its small sizes are drawn for their size), the workflow makes none.
- `installer.nsi`: the shortcuts replace the earlier ones only where the earlier installer's entry is there; Explorer is told to
  read the icons again. A shortcut the user pinned to the taskbar keeps its old name and works.
- New checks: `test/branding.test.js` (also on the C++ server), the name macOS shows (`native.yml`, `mac_agent_update.sh`), and
  the installer over an earlier version and its removal (`native.yml`).
- The website gets the look when the live server is updated; only the user does that.

**Verified** (all three parts of 2026-12-23 together): here 25 of 25 native tests, `npm test` 110 passed, 0 failed, 1 skipped (no
coturn). The built app in `macOS/` starts and shows a test picture without a window, and macOS calls it Zeylu. On GitHub, on
the branch `claude/zeylu-2026-12-23` (c280d39, started by hand, so nothing was published): Server and website 78 green with
both servers; Native apps 145: the core and Windows green, with the installer over an earlier version and its removal. Its Mac
job stopped at `mac_account_panel_test`, at a fault as old as the keychain's helper (ed52171): the app writes to the standard
input of `/usr/bin/security`, and where that has ended by then, `writeData:` throws and the app quits. The test's stand-in
ends at once, and was quicker on that machine. Fixed in e4596f1 (`runSecurity`), with a check that crashed before.
Native apps 146 on e4596f1, again started by hand: core, Windows and the whole Mac job green (macOS 26.7.3), with the steps
that 145 had not reached. After an update the new version's agent runs, and macOS shows "Screen Share" before the new
version's first start and "Zeylu" after it. That machine does not enforce launch constraints (the new version's agent
started by itself, too), so no run shows yet that the refusal reported from the user's Mac is gone. In the pictures of that
machine the glass is white, as in those of the released 2.2.143 (run 143): they are drawn without a screen. Here, on macOS
27.2.1, the same test draws it right.
**Not verified**: the new look on a person's own Windows PC, and the built `Windows/ScreenShare.exe` itself: it was compiled here,
nobody started it (GitHub built the same sources with another compiler, that one runs).

**Released** on 2026-12-24 at the user's request: `main` moved forward to b32450d, Native apps 147 and Server and website 79
green, `desktop-latest` is 2.2.147, and with it the app is called Zeylu for everybody. Read back from there: the feed's number,
the installer's sha512, its name and version, and the Mac app's version, id and name. Installed apps offer it, the user clicks
to install.

**The live server** still showed the earlier website after the release; only its owner updates it, as noted after 2.2.139.

## 2026-12-24, Claude: the ways the packets take, timers in the background, and the agent, once more (after 2.2.147)

The user: "nézd meg késés utvonalakat" (which way picture, sound and mouse go, and where time is lost).

### The ways (`core/routes.h`, `direct.cpp`)

Until 2.2.147 the way was chosen once, by what an address is called ("lan" before "internet" before the server), and hardly
ever again. `route_test` on the released code: 6 failures. The viewer's address changes, or the direct way dies while the
server's is there: picture and mouse stop for good. A direct way that opens after the first ten seconds is never used. An
address nobody told, but the packets come from: no connection. Now every way is timed as long as the connection lives, and
the quickest is used:

- A search asks all of them every 100 ms, later every 2 s; the one in use every 100 ms. Better means quicker by 0.5 ms and
  15 %, three rounds in a row. Dead means three probes overdue while another one answers. The server's relay counts 6 ms
  more than it takes, TURN 8, and the WebSocket is used only while nothing goes over UDP.
- After a change "connected" is sent again; with `"gap": true` the way before had died, and a new picture is asked for.
- An earlier version at the other end works as before (it answers probes at once, as every version does). One that keeps
  sending to a dead address is given up, so that a new connection is made.

**Measured** (`route_test`: two real endpoints, a network that changes): the picture goes on 0.26 s after the viewer's address
changed, 0.28 s after the direct way died; the mouse's longest pause at a change to a better way is 15 ms; a late direct way
is used after 0.7 s. With counted time, on made-up networks: no change in ten minutes between two equal ways, none in half
an hour on a bad line; a cable is taken although the Wi-Fi answered first; a slow VPN loses. Old and new versions with each
other, 720p60 on one Mac, middle and 95 %: direct 1.2 and 1.8 ms, the server 1.5 and 2.3, the WebSocket 1.5 and 2.5.

### Timers (`mac/at_work.h`, `windows/at_work.h`)

A computer that is controlled from elsewhere has the app's window hidden, covered or minimized, and then the system slows the
app down. macOS (App Nap, after about 35 s): what was 0.6 ms late is 96 ms late. Windows 11 takes `timeBeginPeriod` back
after 5 s: 1 ms becomes 15.8 ms. Both are asked not to while somebody watches, and only then. Through the server, 40 Mbit/s,
60 pictures a second, from a hidden Mac app, middle, 95 %, 99 %: 5.2, 8.3 and 13.4 ms before, 3.2, 4.4 and 6.4 now. Over the
WebSocket it made no difference. Windows Server 2022 never slowed down, Windows Server 2025 does (`win_timers_test`).

### Where the time goes, on the user's Mac

M-series Mac, macOS 27.2.1, two displays at 60 Hz, a cable and Wi-Fi at the same time. Here and back, to the live server: cable
7.1 ms (worst 7.8), Wi-Fi 17 to 21 (worst 47). To the router: 0.7 and 6. From the capture to the arrival on the same Mac: 6 to
8 ms with 1080p60, 12 to 14 with 4K60. From the finished picture to the screen: 5 to 8 ms full screen or with nothing else
moving, 16 to 48 where something is drawn over the window or beside it, about 40 in a window on the second display. Sound:
6 ms, and the 20 ms blocks in which macOS hands it over. What the television itself adds the app cannot see.

**Looked at and left out**: qWAVE on Windows, `SO_NET_SERVICE_TYPE` on the Mac, IPv6, telling new addresses over the
connection itself, a direct way for browsers (they always go through the server).

### The agent, once more (Mac)

2.2.147 was installed on the user's Mac over 2.2.143 by the app's own button, and its agent did not start: killed by the kernel
every ten seconds, exit code 78. It ran after "Állandó elérés" had been turned off and on by hand, a while later. **Why**: macOS
keeps the code hash of the first program it saw under a login item's name (`lightweightRequirement` in the login items'
database), whatever is turned off and on, until it has refused a start. GitHub's Macs do not enforce it; there one can only
look at which hash is kept.

- `native/mac/starter/`: launchd starts `Contents/MacOS/Zeylu`, a small program that becomes the app's (`execv`). The rule holds
  for what launchd starts, not for what that goes on to. **The built file is in the repository and goes into every version
  as it is. Never build it anew**: other bytes are another hash, and then the login item needs another name as well. The
  workflow checks its sha256.
- It has to be in `Contents/MacOS`. Started from `Contents/Resources` (tried, macOS 26.7.3 and 27.0.1) the agent has the app's
  Screen Recording but not its Accessibility: macOS then does not count it as the app, and this Mac cannot be controlled.
- Signing anew changes it too (codesign writes sizes into its header, and they differ from one macOS to the next). So the app
  is signed **without `--deep`**, everywhere, and `sign_local.sh` first puts the untouched copy (`Contents/Resources/Zeylu`) in
  place. Up to 2.2.147 the installed version's script signs an update with `--deep`: the new version sees that as it first starts
  (`starterAsBuilt`), signs itself once more and starts again, before anything is registered.
- The login item has a new name, `hu.mozizas.screenshare.always`. The earlier one, `….agent`, stays in the bundle only so that it
  can be taken off: `renewLoginItem` does that at the first start and turns the new one on. An agent its owner had quit stays
  quit until the next login; what is off, or not approved, is left alone.
- Later updates: nothing is registered. The agent writes down which version it is (`agentRuns`); the app ends an earlier
  version's once (SIGTERM), and launchd starts it again.
- Refused all the same (`agentNow`, from launchd's job: the signature this Mac made for itself was made anew, for example): off
  and on again, up to three times, then the app says so. Gépeim also says when the agent does not run because its owner quit it.
- Only once the app is signed as it stays (`signLocallyFirst`), or macOS would keep the hash of a starter that is about to change.

**Opening the app while its agent runs** started nothing, in every version with the agent: macOS takes the agent for the app,
gives it a Dock icon and asks it for its windows. The agent now answers that (`applicationShouldHandleReopen`): the running app's
window to the front, or the app started; and it goes back to the menu bar. After an update `sign_local.sh` starts the app with
`open -n`. 2.2.147 still uses a plain `open`: **where its agent runs, the next update goes in, but the app does not come back by
itself** (seen on macOS 26.7.3 and 27.0.1; not on 27.2.1). Then: the menu-bar icon, "Zeylu megnyitása". From there on all is well.

**A copy of the app takes the login item along.** macOS ties the item to the copy that asks about it, even by reading its state,
and removes it when that copy is gone. Two consequences. The app no longer asks from a disk image (`LoginItem::NotInstalled`).
And whoever tests: never `--login-item …` from a second copy on a Mac whose owner uses "Állandó elérés". On 2026-12-24 a check
of mine did that on the user's Mac, in a folder that the next restart emptied; the item was gone after it.

**Tried on the user's Mac, which enforces the rule**, without a login item and without a permission (`Process.launchRequirement`): the
app of one build tied to its own hash starts; the next build's tied to the earlier hash is killed ("Launch Constraint
Violation"); through the starter, tied to the starter's hash, the next build's app starts. **On GitHub's Macs** (macOS 26.7.3 and
27.0.1, branch `claude/agent-trial-2026-12-24`): `mac_agent_update.sh` puts four updates in, two of them with 2.2.147's own
script; macOS keeps the starter's hash, and the running agent is always the installed version's. Screen Recording and
Accessibility, given to the app, hold for the agent behind the starter too.

**Results** (2026-12-24). On the user's Mac (M-series, macOS 27.2.1): 26 of 26 native tests, 110 server and website tests
(one skipped), and the packaged app, started by its path as a viewer, showed 280 pictures in 6 s. GitHub's full run on these
sources (51568121912): Linux, Windows and Mac (macOS 26.7.3) green, the update test among them; that test alone also on
macOS 27.0.1 (51566633159). On GitHub's Mac the agent gave control to the paired phone and pressed 205 events.

**Not verified**: the agent after a real update on a Mac that enforces the rule; any of the routes between two real computers;
the Windows switch on a person's own Windows 11 PC.

**Open**: nothing keeps a display or a computer awake while somebody watches. On Windows the tray menu of the always-available
agent has no "Eszköz párosítása…" (the Mac's menu has it), and it does not answer a pairing request: for the first pairing the
app has to be open there, with a "Távoli asztal" share. The user looked for the room's full link on the PC and did not find it.
