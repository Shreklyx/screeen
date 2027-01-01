// Screen Share native core – the session engine: the signaling connection to the server, the
// sharer's and the viewer's logic in direct mode (the C++ form of public/app.js's DIRECT MODE),
// on top of DirectEndpoint. The platform app gives it encoded frames (sharer) or takes the
// received ones (viewer), and shows what the events say.
//
// Thread model: the engine runs on its own Loop thread. Every public call may come from any thread
// (it is posted onto the loop); every callback comes from the loop thread – the app moves what it
// needs onto its UI / decoder threads.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include "../common/input.h"
#include "../common/pixel_tiles.h"
#include "../common/sound_state.h"
#include <string>

#include "channel.h"
#include "crypto.h"
#include "direct.h"
#include "json.h"
#include "net.h"
#include "websocket.h"

namespace ss {

class Exchange; // (exchange.h)

/** What a session is for – each with its own permissions (see Engine: remote control, pairing):
 *  ScreenShare, Cinema, LocalGaming: watching only. Anyone with the room's code or link may watch (the sharer's options
 *    decide); input from a viewer is never applied, whatever it sends – there is no way to ask for it.
 *  RemoteDesktop, EsportGaming: the owner's own paired devices only (a device key proven in every connection,
 *    mixed into the keys). A viewer without a paired device gets no picture, no sound and no input; a device
 *    the owner pairs (once, with their explicit yes at this computer) may control it. */
enum class SessionType { ScreenShare, Cinema, RemoteDesktop, EsportGaming, LocalGaming };
// Engine::audioWanted: the sound formats the connected viewers take
constexpr int kAudioFlac = 1, kAudioOpus = 2;
const char* sessionTypeName(SessionType t); // "screen", "cinema", "remote", "gaming" (the server's names)
constexpr double kControlAnswerMs = 60000; // a person's time to answer a control-request
inline constexpr bool controlSession(SessionType t) { return t == SessionType::RemoteDesktop || t == SessionType::EsportGaming; }
inline constexpr bool gamingSession(SessionType t) { return t == SessionType::EsportGaming || t == SessionType::LocalGaming; }

/** This app's long-term device identity (the app keeps its secret in the system's credential store). */
struct DeviceIdentity {
  X25519 key;
  std::string name; // the computer's name, shown to the other side when pairing
};

struct EngineConfig {
  SessionType sessionType = SessionType::ScreenShare;
  std::optional<DeviceIdentity> device; // required for RemoteDesktop / EsportGaming, both sides
  // the name of a paired device (its public key, base64) – nullopt: not paired. The sharer: the devices that may
  // connect; the viewer: the computers it may connect to (besides expectHost). Called on the engine's thread.
  std::function<std::optional<std::string>(const std::string& pub)> pairedDevice;
  // sharer, control sessions: a paired device controls at once (the owner allowed it when pairing); false: the
  // owner is asked each time (control-request)
  bool unattendedControl = true;
  // sharer, control sessions: the account's own approved devices come in without being paired – its owner chose so at
  // this computer (setOwnDevices). Which they are is the server's word (the devices of the account this app is signed
  // in to); that one holds its key is proven in every connection, as by a paired one. Only while this computer is an
  // approved device itself, and only as long as the server can take a yes back: ownGraceMs after its last word those
  // that came in so are sent out, until it is heard again. (Paired devices are this computer's own: they stay.)
  // The viewer: the account's approved computers are connected to without pairing, on the same word.
  bool ownDevices = false;
  double ownGraceMs = 10 * 60 * 1000;
  // signed in on a device: a server that says nothing for this long is asked whether it is there, and one that does not
  // answer for three times as long is connected to again
  double quietMs = 15 * 1000;
  // sharer, control sessions: the devices that come in may control this computer; false: only watch it
  bool controlAllowed = true;
  // sharer, control sessions: they may see and hear it; false: neither picture nor sound goes out, and nobody controls
  // what is not seen (the files have a switch of their own: exchange)
  bool viewingAllowed = true;
  // sharer: the app can write text as text (EngineCallbacks::input's kText), not only press keys: a phone's keyboard then
  // types here what it says, on any layout
  bool textInput = false;
  // both, control sessions: the app's files (exchange.h) – one for all its engines. Between two devices that have proven
  // their keys the engine opens a channel for them beside the picture; a guest, a watching room: never. The sharer's
  // devices may do what its policy says – with unattendedControl false only after the owner's yes to control in this
  // connection. Empty: the app has none. With a clipboard in it (clip::Setup), a remote desktop's two computers have one:
  // the sharer's while a device controls it and its policy says so, the viewer's while the app says that what is pressed
  // goes there (setDriving).
  std::shared_ptr<Exchange> exchange;
  // viewer: the other system's shortcuts are translated (common/key_gate.h: from a Mac, Cmd+C is Ctrl+C on Windows). Not in
  // a gaming session: there a key is its place on the keyboard.
  bool ownShortcuts = true;
  // sharer: this is the computer's always-available sharing (its owner's other devices see it: "computers")
  bool alwaysOn = false;
  // viewer, control sessions: the computer we connect to – its device public key (base64), from pairing.
  // Empty: we can only pair (requestPairing), never control.
  std::string expectHost;
  // viewer: the room's own kind decides (the server says it when we join): a control room makes this a control
  // session (our device key goes with the join), a watching room a watching one. false: sessionType alone.
  bool followRoomKind = false;
  // Viewer, into one of our own computers' rooms: neither its picture nor its sound – only what goes beside them (exchange):
  // the computer's own start can be looked at and asked for without watching it. The sharer sends nothing else then, and its
  // owner sees which device it is.
  bool quiet = false;
  std::string server = kDefaultServer; // http(s)://host[:port]
  // The account this app is signed in to: the token a sign-in gave (kept by the app, encrypted – DPAPI / the
  // Keychain). Every connection to the server resumes it first, before the room: a computer's room is then its
  // account's, and a control room of an account lets in only that account's devices. Empty: no account.
  std::string accountToken;
  // This computer in the account's "Saját gépek": its id (the device key's public half, base64 – computerId, or
  // `device`'s), name and system ("windows", "mac"). computerOs empty: the app does not list itself (a viewer).
  std::string computerId, computerName, computerOs;
  WebSocketFactory webSocket;                // wss:// (and ws://) connections
  std::string encoderName = "H.265";   // shown to the viewers ("NVENC", "VideoToolbox", "SLP1", …)
  bool hardware = false;
  // Sharer: the picture's format. false: H.265 (the default – the GPU's encoder, small enough for any line);
  // true: lossless (SLP1, or SLP2 with tileFormat – every pixel exact, for a fast network). The sharer
  // chooses; setLossless switches it while sharing. A viewer that cannot play it is told so – never
  // given the other format instead.
  bool losslessVideo = false;
  // Viewer: this app decodes H.265 (it tells the sharer; without it the sharer's H.265 is refused with the
  // reason, and only the lossless format can be watched).
  bool hevcDecode = false;
  // Viewer: this app plays Opus sound (it links libopus – common/opus_audio.h): it lists "hevc-opus-v1".
  bool opusDecode = false;
  // Sharer: the sound's format for H.265 sessions. "auto": Opus (lossy, 2.5 ms frames, ~0.6 Mbit/s with its
  // copies) in gaming sessions, lossless FLAC in all others; "opus": always Opus; "flac": never. A viewer
  // that does not play Opus gets FLAC, and the viewers' list says so ("audio", "audioWhy"). The lossless
  // picture always has lossless sound.
  std::string audioCodec = "auto";
  bool hevcOnly = false; // production HEVC-only clients; legacy fixtures retain their SLP profiles
  // The lossless format: opt in only with a matching tiled capture or receive surface.
  std::optional<tiles::Format> tileFormat;
  // tests / troubleshooting (noAcks: a viewer that does not confirm its frames, as an older one)
  bool forceRelay = false, forceTurn = false, forceTcp = false, directOnly = false, noAcks = false;
  bool preferChaCha = false; // (tests: ChaCha20-Poly1305 first – as a browser)
  bool noPassages = false; // tests: a sharer that does not answer when it is asked for files and the like, as one from before them
  std::string onlyAead;      // measuring: this cipher alone ("aegis-128l", "aes-128-gcm", "chacha20-poly1305")
  // tests only: this viewer sends INPUT packets without having control (a hostile viewer: the sharer must refuse them)
  bool testInputWithoutControl = false;
};

struct EngineCallbacks {
  /**
   * What the UI shows, as JSON: {"type": …}
   *   status       {text, kind: ok|warn|error|"", offline} the connection to the server (offline: there is none now)
   *   hosted       {code, link, token, changed}            the room is ready (token: to take it back later)
   *   host-error   {code: account|auth|rate|full|offline|…} sharing could not start (account: sign in first)
   *   viewers      {list: [{id, n, state, path, fps, kbps, rtt, lat, why}], count}
   *   dismissed    {ok}                                    dismissViewers: everyone was sent out (false: not reached,
   *                                                         or the server is too old for it)
   *   joined       {code, kind, guest, inviteExpires}      in the room; a guest came with an invitation (0: until
   *                                                         the sharing ends)
   *   view-state   {text, picture, unpaired}               the viewer's overlay text (unpaired: that computer lets
   *                                                         in only paired devices – requestPairing)
   *   join-error   {code: notfound|full|rate|…}            joining failed (it is tried again; not with account,
   *                                                         owner or invite: those are final)
   *   view-stats   {fps, kbps, rtt, lat, path, loss, encoder}
   *   view-link    {up}                                    connected to the sharer, or not any more: from here on its
   *                                                         picture and its sound can be expected
   *   sound        {state: off|starting|failed|listening|silent|on, step, code, elsewhere}  what the sharer says of its
   *                                                         sound (setSound there; common/sound_state.h) – state "": it
   *                                                         does not say, or there is no connection
   *   closed       {reason}                                the room is over
   *   the room's chat (both sides; viewers' list entries have their names too):
   *   name         {name}                                  the name the room knows us by
   *   chat-history {list: [chat…], supported}              what was said so far (in the room again: all of it);
   *                                                         supported: false – the server has no chat yet
   *   chat         {id, from, name, text, at, host, mine}  a message (ours too: then it was delivered)
   *   chat-limit {}  chat-offline {}                       too fast / not in a room right now: not sent
   *   pairing (control sessions; the room's link proves both sides, the owner says yes at the sharer):
   *   pair-request {id, viewerId, name, pub, code}          sharer: compare the code, answer using the request id
   *   pair-closed {id, why: expired|locked|gone|closed}     sharer: the displayed request cannot be answered any more
   *                                                         (its time is over, the screen got locked, the device or
   *                                                         the server is gone, pairing ended): take it off the screen
   *   paired {pub, name, code}                              both: done – keep the other side's key
   *   pair-error {why: closed|denied|unsupported|insecure}  viewer: not paired
   *   the account (accountToken, account()):
   *   account      {user, totp, computers, rooms, computer, devices, device, passkeys, token?, reason?}  signed in
   *                                                         (token: a new sign-in – keep it, encrypted) – or out
   *                                                         (user null; reason "expired": the kept token is no good,
   *                                                         "signed-out", "device-removed")
   *   computers    {list: [{id, name, os, added, online, room, kind, rooms, approved, always, own, locked, busy,
   *                 needs}], rooms: [{code, kind, permanent, sharing, live, computer}]}  the account's computers and
   *                                                         the rooms it opened, as they change
   *   devices      {list: [{id, name, os, added, seen, approved}], device}  the devices the account is signed in on
   *                                                         (device: this one's id)
   *   room-deleted {code}                                   account("room-delete"): the room is given up
   *   account-totp {secret, uri}                            a new authenticator secret, to confirm with a code
   *   account-error {code, wrong}                           account-auth (wrong password), account-code (a code is
   *                                                         needed; wrong: it was not right), rate, account-bad,
   *                                                         account-exists, account-full, register-closed, storage,
   *                                                         device (only an approved device may do it), notfound,
   *                                                         offline, timeout
   *                                                         (all of these: `to` – the request of account() it answers)
   *   remote control (control sessions, paired devices only; one viewer at a time):
   *   control-request {id, n, name, device, prompt}        sharer: a viewer asks to control this computer (its owner has
   *                                                        kControlAnswerMs to say; device: its device's own name)
   *   control-closed {id, prompt}                          sharer: … and that question is over without an answer: withdrawn,
   *                                                        asked anew, or its viewer is gone
   *   control {id, on, why, n, name, device}               sharer: who controls it now (on) or no longer
   *   control {state: asked|granted|denied|off, why, pads, text, screens, screen, os}
   *                                                        viewer: whether our input reaches the sharer (why
   *                                                        "unsupported": that computer cannot be controlled;
   *                                                        "disabled": its owner lets it only be watched;
   *                                                        "permission": its owner has not allowed it there yet;
   *                                                        "view": its owner does not let it be seen);
   *                                                        granted: whether it takes text as text (kText), how many
   *                                                        screens it has, which one we see, and its system
   *   paste {state: slow|made|no, why}                     viewer: a paste into the other computer: its content is still on its
   *                                                        way (it takes long); it was made now; or it is not made –
   *                                                        why: closed (it is not allowed any more), closed-here (this
   *                                                        system does not let us read our clipboard), big, other (only
   *                                                        this computer's apps understand it), notext (paste with
   *                                                        plain), board, rules, keys (something else was pressed
   *                                                        meanwhile), late, off (there is no clipboard for the two)
   *   typed {pieces}                                       viewer: so many pieces of our text (kText) are there now
   *   screens {screens, screen}                            viewer in control: that changed (chooseScreen)
   *   control-locked {locked}                              sharer: setControlLocked took effect (why "locked" above)
   *   files-with {host}                                    viewer, with an exchange: the computer's key it knows this one by
   */
  std::function<void(const Json& event)> event;
  // sharer
  std::function<void(bool on)> streaming;   // start / stop the encoders (a viewer is connected or not)
  std::function<void()> keyframe;           // the encoder's next frame must be a keyframe
  std::function<void(double bps)> bitrate;  // new encoder bitrate
  // viewer
  // video: meta.hevc – one H.265 access unit (Annex B, meta.key: with its VPS/SPS/PPS); else the lossless
  // format (SLP1 / SLP2). Audio: lossless FLAC.
  std::function<void(const MediaMeta& meta, const uint8_t* data, size_t n)> media;
  // sharer, remote control: one event to apply on this computer – only ever the allowed viewer's, in order, once
  // each; when control ends (taken back, the viewer left or fell silent) everything still held is released here
  // too. Called on the engine's thread.
  std::function<void(const input::Event& e)> input;
  // sharer, remote control: why input cannot be applied right now (e.g. "permission": the Mac's Accessibility
  // permission is not given), or "" – asked each time control is asked for; the viewer is told that why
  std::function<std::string()> inputBlocked;
  // sharer: how many virtual game controllers this computer can present now (kPad events, 0…4); unset or 0: none –
  // the viewer then does not send its controllers (control's "pads")
  std::function<int()> inputPads;
  // sharer: how this computer's own keyboard repeats a key held down: { until the first repeat, between two } in ms.
  // The engine then gives the repeated presses to `input` (event.repeat). Unset, or 0: a held key stays one press.
  std::function<std::pair<double, double>()> keyRepeat;
  // sharer: within how many ms two clicks are a double click on this computer. The controlling viewer is told: a phone's
  // "touch, then take hold of it" must come later than that. Unset, or 0: not told.
  std::function<int()> doubleClick;
  // sharer: the controlling viewer asks for another of this computer's screens (0…): the app shares that one from now
  // on, and says so with setScreens. Unset: only the one it shares.
  std::function<void(int)> screen;
};

class Engine {
 public:
  Engine(EngineConfig config, EngineCallbacks callbacks);
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  /** Sharer: opens a room with the sharing password – or takes back the one given (its code and
   *  token: after the app started again; the server keeps a room 10 minutes for its sharer). */
  void host(const std::string& password, const std::string& resumeCode = "", const std::string& resumeToken = "");
  /** Both: when this engine ends, the room is not closed (the sharer's app is going away – it will be
   *  back) and the viewer does not say goodbye (it will be back too). */
  void keepRoom();
  /** Sharer: the picture is paused (true) or goes on (false); viewers see "szünetel". */
  void setLive(bool live);
  /** Sharer: everyone watching is sent out, the share goes on. They do not see it again by themselves – they may open the
   *  room again (after setLive(false) they stay in, and see it go on). The "dismissed" event says whether it is done. */
  void dismissViewers();
  /** Sharer: ends the share. A permanent room stays, empty (its sharer is away) unless forget: then it is gone. */
  void stopHosting(bool forget = false);
  /** Sharer: the room's options – permanent (the server keeps it, also after it starts again, and it does
   *  not close while the sharer is away) and an entry password viewers have to give ("" = none). Before
   *  host(), or while sharing (the server gets them again). */
  void setRoomOptions(bool permanent, const std::string& access);
  /** Sharer: the encoder's target, to start with and as an upper limit (kbit/s; 0 = automatic). */
  void setTargetKbps(double kbps);
  /** Sharer: the picture's format – lossless (true) or H.265 (false). The viewers are connected again in
   *  it (the one that cannot play it is shown why); the frames of the other format are not sent. */
  void setLossless(bool lossless);
  /** Sharer, H.265: one access unit (Annex B; key: an IRAP picture with its VPS/SPS/PPS; again: the same picture
   *  as before, to get it sharp) – any thread. */
  void sendVideo(const uint8_t* data, size_t n, bool key, double captureMs, double tsUs, bool again = false);
  /** Sharer, lossless: independent SLP1 frame or one tile of the negotiated SLP2 format. */
  void sendLosslessVideo(std::vector<uint8_t> data, double captureMs, double tsUs);
  /** Sharer: one sound packet (FLAC) of channel pair `pair` (of `channels`) – any thread. Only the viewers
   *  whose session has FLAC sound get it. */
  void sendAudio(int pair, int channels, const uint8_t* data, size_t n, double tsUs);
  /** Sharer: one Opus packet (common/opus_audio.h's OpusSender) – any thread; only Opus sessions get it. */
  void sendOpus(const uint8_t* data, size_t n, double tsUs);
  /** Sharer: which sound the connected viewers take (any thread): kAudioFlac | kAudioOpus – encode only those. */
  int audioWanted() const;
  /** Sharer: what the encoder measured, for the viewers' statistics – and the picture's size and frame
   *  rate, which set its bitrate (0: 60 FPS). */
  void setEncoderStats(double encodeMs, int width, int height, int fps = 0);
  /** Sharer: which encoder works ("NVENC", "Intel Quick Sync", …) and whether it is the GPU. */
  void setEncoder(const std::string& name, bool hardware);

  /** Sharer, control sessions: open a pairing window for this many seconds (0 closes it).
   *  Expiry and reopening both invalidate all pending requests. Pairing needs the room's link
   *  (its key proves both sides) and the owner's yes for each device. */
  void allowPairing(double seconds);
  /** Sharer: answer the displayed pair-request using its one-time id. Stale answers are ignored (see pair-closed).
   *  The app keeps the device's key on the paired event (pairedDevice). */
  void approvePairing(const std::string& requestId, bool approve);
  /** Viewer (joined with the link): asks this computer's owner to pair our device. */
  void requestPairing();
  /** Sharer: answer the matching control-request with its prompt token. To take back
   *  already granted control, pass false without a prompt. */
  void allowControl(const std::string& viewerId, bool allow, const std::string& prompt = "");
  /** The computer's screen is locked (or its user is away from it): nobody controls it meanwhile – who did
   *  loses control ("locked") and a request is refused ("locked") until it is unlocked. The picture goes on
   *  (what the system shows of a locked screen). Input never reaches a locked or protected desktop from here. */
  void setControlLocked(bool locked);
  /** Sharer: whether the account's approved devices come in without being paired (EngineConfig::ownDevices). Off:
   *  those that came in so are sent out at once. */
  void setOwnDevices(bool on);
  /** Sharer: a pairing was taken back (pairedDevice says so from now on): who came in with it is sent out at once. */
  void pairedChanged();
  /** Sharer: whether the devices that come in may control this computer (EngineConfig::controlAllowed). Off: who did
   *  loses control at once ("disabled"), and goes on watching. */
  void setControlAllowed(bool on);
  /** Sharer: whether they may see and hear this computer (EngineConfig::viewingAllowed). Off: its picture and its sound stop
   *  at once, and who controlled it does no longer ("view"). */
  void setViewingAllowed(bool on);
  /** Sharer: whether they control it at once, or the owner is asked each time (EngineConfig::unattendedControl): from the
   *  next time one asks. */
  void setUnattended(bool on);
  /** Sharer: what this computer still waits for at its owner – "capture" (the picture is not allowed), "input" (nobody
   *  can control it) or "" –: its owner's other devices see it in "computers". */
  void setNeeds(const std::string& needs);
  /** Sharer: what this computer's sound does right now (common/sound_state.h). The viewers are told, so that where nothing
   *  is heard it can be said why. No names of outputs go there. */
  void setSound(const sound::Source& source);
  /** Sharer: how many screens this computer has, and which of them is shared (from 0): the viewer that controls it may
   *  ask for another one (EngineCallbacks::screen). */
  void setScreens(int count, int current);
  /** Viewer in control: another of the sharer's screens (from 0; the "control" event says how many there are, "screens"
   *  when that or the one that is seen changes). */
  void chooseScreen(int index);
  /** Viewer: asks the sharer for control (true) – or gives it back (false: what we hold is released there). */
  void requestControl(bool want);
  /** Viewer: input events for the sharer's computer – any thread; nothing is sent without control. */
  void sendInput(const input::Event* events, size_t n);
  /** Viewer: the app's window has the keyboard and the mouse for the other computer now, or no longer. Only then is this
   *  computer's clipboard looked at for it. */
  void setDriving(bool on);
  /** Viewer in control: pastes there what is on this computer's clipboard, or on that one's when that is newer (a button of
   *  the app's; plain: only the text of it). */
  void paste(bool plain);
  /** Viewer: see EngineConfig::ownShortcuts. */
  void setOwnShortcuts(bool on);

  /** Both: the name shown with our chat messages ("" = the server's: Megosztó / Néző N). */
  void setName(const std::string& name);
  /** Both: a chat message to everyone in the room. */
  void sendChat(const std::string& text);

  /** Sharer, watching rooms (screen, cinema): a temporary read-only invitation – it lives ttlSec seconds
   *  (the apps offer 5, 15, 30 minutes, 1 and 24 hours; any value from 300 to 7 days goes), or with ttlSec 0
   *  until the sharer ends the session. It lets in `uses` guests (0: any number; 1: single use), `viewers` of
   *  them at a time, with its own password ("" = none) or, with numericCode, a 6-digit access code the server
   *  draws (five wrong codes and the invitation is gone). Guests only watch: never control, pairing, clipboard
   *  or files. The "invite" event brings its link and code (shown once: the server keeps only hashes);
   *  "invites" lists them all. shortCode: it has a code of its own too (the event's "pass", 10 letters): typed alone
   *  it opens the room – without the link's key, so the guest cannot check that it is the sharer it reached. */
  void createInvite(int ttlSec, int uses, int viewers, const std::string& password = "", const std::string& label = "",
                    bool numericCode = false, bool shortCode = false);
  /** Sharer: the invitation is no more; its guests are put out at once. */
  void revokeInvite(const std::string& id);
  /** Sharer: only invited guests come in (those in it without an invitation are put out). */
  void setInviteOnly(bool on);

  /** Viewer: joins a room by its code ("code.key" from a link: the key never goes to the server), or by a temporary
   *  invitation's own code. */
  void join(const std::string& code);
  /** Viewer: the room's entry password (before join, or after a "join-error" with code "access": then it
   *  joins again with it). */
  void setAccess(const std::string& access);
  void leave();
  /** Viewer: the decoder lost track – a keyframe, please. */
  void requestKeyframe();
  /** Viewer: the picture's latency as measured where it is shown (ms). */
  void reportLatency(double ms, double fps);
  /** Viewer: the sharer's clock minus ours (ms; NaN until known) – latency = nowMs() + offset − capture. */
  double clockOffset() const;

  std::string siteUrl() const;

  /** The account: one request to the server – {t: "account-login", user, password, code?, label},
   *  "account-register" {user, password, label, hostPassword? (only a server from before open registration asks
   *  for it: "auth")}, "account-logout", "account-revoke-sessions"
   *  {password}, "account-password" {password, newPassword, label}, "account-delete" {password}, "account-totp",
   *  "account-totp-on" {code, password?}, "account-totp-off" {password, code}, "computer-remove" {id},
   *  "device-approve" / "device-remove" {id, password}, "room-delete" {code}; and at the app's
   *  start "account-resume" {token}: its kept sign-in (resumed on every connection from then). One at a time, never
   *  while a room is being opened or joined; the answer comes as an event ("account", "account-error", …). With
   *  `device` in the config the sign-in is on that device: it proves its key to the server. An
   *  engine that was asked this keeps its connection to the server while signed in (the app's own sign-in). */
  void account(const Json& request);

 private:
  void sendAudioPacket(int sub, const uint8_t* data, size_t n, double tsUs);
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/** The room's own key (in the link after the code, never sent to the server – see engine.cpp). */
namespace roomkey {
std::string base32(const Bytes& b);
Bytes unbase32(const std::string& s);
/** The key from "code.key" (none: empty). */
Bytes fromRoom(const std::string& room);
std::string invitation(const std::string& room);
/** A temporary invitation's own code, typed in a room's place: ten letters (server/server.js: INVITE_CODE) – longer than a
 *  room's, and without a link. */
bool invitePass(const std::string& code);
/** What proves that one side ("host" or "viewer") holds the key: over its public key and the session. */
std::string proof(const Bytes& key, const char* role, const std::string& session, const std::string& pub);
}  // namespace roomkey

}  // namespace ss
