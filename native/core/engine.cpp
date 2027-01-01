#include "engine.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <chrono>
#include <iterator>
#include <regex>
#include <thread>
#include <utility>

#include "clock.h"
#include "../common/key_gate.h"
#include "exchange.h"
#include "sound_json.h"

namespace ss {

namespace {

// The media profiles: the picture's format and the sound's (server/server.js: the same). A viewer lists the
// ones it plays; the sharer chooses one for each session – the one its picture is in, never another.
constexpr char kLosslessProfile[] = "slp1-flac-f32-v1"; // lossless (SLP1; SLP2: tiles::profile)
constexpr char kHevcProfile[] = "hevc-flac-f32-v1";     // H.265 (the default)
constexpr char kHevcOpusProfile[] = "hevc-opus-v1";      // H.265 with Opus sound (gaming: see opusWanted)
#if defined(_WIN32)
constexpr char kDeviceOs[] = "windows"; // (what this device is, in the account's list of devices)
#elif defined(__APPLE__)
constexpr char kDeviceOs[] = "mac";
#else
constexpr char kDeviceOs[] = "linux";
#endif
bool hevcFamily(const std::string& p) { return p == kHevcProfile || p == kHevcOpusProfile; }

/** One H.265 access unit as the encoders give it and the decoders take it: Annex B – a start code, then a
 *  NAL unit header (forbidden bit 0, a temporal id). Not a proof that it decodes: what is not this format at
 *  all (an SLP1 frame, a length-prefixed one) is refused – the decoder says the rest. */
bool annexBHevc(const uint8_t* d, size_t n) {
  if (!d || n > (32u << 20)) return false;
  size_t start = n >= 4 && !d[0] && !d[1] && !d[2] && d[3] == 1 ? 4 : n >= 3 && !d[0] && !d[1] && d[2] == 1 ? 3 : 0;
  return start && n >= start + 3 && !(d[start] & 0x80) && (d[start + 1] & 7);
}

bool strictAudio(int sub) {
  const int channels = sub >> 4;
  return (sub & 8) && channels >= 1 && channels <= 8 && (sub & 3) < (channels + 1) / 2;
}
constexpr int kOpusSub = (2 << 4) | 4; // (common/opus_audio.h: stereo, no lossless bit)
/** A sound packet's sub as the session's profile allows it: Opus in an Opus session, FLAC otherwise. */
bool audioFits(const std::string& profile, int sub) { return profile == kHevcOpusProfile ? sub == kOpusSub : strictAudio(sub); }

// why a viewer is not served, or why a connection is made again – the page's WHY_TEXT
const std::map<std::string, std::string> kWhy = {
    {"viewer-browser", "a néző böngészője nem tud közvetlen módban fogadni (régebbi böngésző vagy iPhone)"},
    {"server", "a szerver frissítése szükséges"},
    {"encoder", "nincs használható veszteségmentes RGB képrögzítés"},
    {"profile", "a két végpont nem támogat közös médiaformátumot"},
    {"hevc", "a néző nem tud H.265-öt lejátszani (Firefox, régebbi böngésző vagy hiányzó H.265-dekóder)"},
    {"udp", "a két gép nem érte el egymást"},
    {"udp-blocked", "sem UDP-n, sem a szerveren át nem jött létre kapcsolat – tűzfal?"},
    {"timeout", "a közvetlen kapcsolat nem jött létre időben"},
    {"unavailable", "a közvetlen átvitel nem indult el"},
    {"failed", "a közvetlen kapcsolat megszakadt"},
    {"insecure", "a kapcsolat nem igazolta a szoba kulcsát – valaki közbeállhatott"},
    {"device", "ez a gép csak a párosított eszközeidet engedi be (távoli asztal / játék)"},
};

}  // namespace

/* The room's own key – end to end for real. 16 random bytes the sharer makes, in the link after the code
 * ("#abc123.<26 letters>"): the part of a link after # never goes to a server, and the apps never send it.
 * Each side proves to the other that it holds it (an HMAC over its own public key and the session) and it
 * is mixed into the keys: the server that carries the key agreement cannot put its own public key in
 * between – it does not have the room's key. A viewer that has it accepts only a sharer that proves it. */
namespace roomkey {

namespace {
const char* const kB32 = "abcdefghijklmnopqrstuvwxyz234567";
}  // namespace

std::string base32(const Bytes& b) {
  std::string out;
  uint32_t acc = 0;
  int bits = 0;
  for (uint8_t x : b) {
    acc = acc << 8 | x;
    bits += 8;
    while (bits >= 5) {
      bits -= 5;
      out += kB32[acc >> bits & 31];
    }
    acc &= (1u << bits) - 1;
  }
  if (bits) out += kB32[acc << (5 - bits) & 31];
  return out;
}

Bytes unbase32(const std::string& s) {
  Bytes out;
  uint32_t acc = 0;
  int bits = 0;
  for (char c : s) {
    const char* p = c ? std::strchr(kB32, c) : nullptr;
    if (!p) return Bytes();
    acc = acc << 5 | uint32_t(p - kB32);
    bits += 5;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(uint8_t(acc >> bits));
      acc &= (1u << bits) - 1;
    }
  }
  return out;
}

/** The room's key from "code.key" or "code.key~invitation" (none: empty). */
Bytes fromRoom(const std::string& room) {
  size_t dot = room.find('.');
  if (dot == std::string::npos) return Bytes();
  size_t tilde = room.find('~', dot);
  Bytes key = unbase32(room.substr(dot + 1, tilde == std::string::npos ? std::string::npos : tilde - dot - 1));
  return key.size() == 16 ? key : Bytes();
}

std::string proof(const Bytes& key, const char* role, const std::string& session, const std::string& pub) {
  std::string msg = std::string("ss-e2e-v2|") + role + "|" + session + "|" + pub;
  uint8_t mac[32];
  hmacSha256(key.data(), key.size(), reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), mac);
  return base64Encode(mac, 16);
}

/** A temporary invitation's token from "code.key~token" (none or malformed: empty). The server keeps only its hash. */
std::string invitation(const std::string& room) {
  size_t tilde = room.find('~');
  if (tilde == std::string::npos) return {};
  std::string t = room.substr(tilde + 1);
  if (t.size() != 22) return {};
  for (char c : t)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') return {};
  return t;
}

bool invitePass(const std::string& code) {
  return code.size() == 10 && code.find_first_not_of("abcdefghjkmnpqrstuvwxyz23456789") == std::string::npos;
}

}  // namespace roomkey

std::optional<SessionType> sessionTypeFrom(const std::string& k) {
  if (k == "screen") return SessionType::ScreenShare;
  if (k == "cinema") return SessionType::Cinema;
  if (k == "remote") return SessionType::RemoteDesktop;
  if (k == "gaming") return SessionType::EsportGaming;
  return std::nullopt;
}

const char* sessionTypeName(SessionType t) {
  switch (t) {
    // The local player's controls stay on the host. Existing servers and
    // viewers already enforce view-only access for a screen room.
    case SessionType::LocalGaming: return "screen";
    case SessionType::Cinema: return "cinema";
    case SessionType::RemoteDesktop: return "remote";
    case SessionType::EsportGaming: return "gaming";
    default: return "screen";
  }
}

/* Device keys (remote desktop / gaming). Each app has a long-term X25519 key; pairing (once, with the owner's
 * yes at the sharer, over the room's link – its key proves both sides) gives each side the other's public key.
 * In every later connection the viewer proves its key (an HMAC with the two device keys' shared secret over the
 * session and its fresh public key) and both mix that secret into the connection's keys (as the room's key):
 * only the paired computer and the paired device can read or send anything in it – the server cannot stand in
 * between, and a guest's code or link alone opens nothing. */
namespace device {
std::string pubOf(const X25519& k) { return base64Encode(k.pub.data(), 32); }
// Both sides authenticate exactly the same bytes. Keep the existing 64-byte limit
// without splitting a UTF-8 character in the middle.
std::string pairingName(const std::string& name) {
  if (name.size() <= 64) return name;
  size_t end = 64;
  while (end && (uint8_t(name[end]) & 0xc0) == 0x80) --end;
  return name.substr(0, end);
}
bool shared(const X25519& mine, const std::string& otherPub, uint8_t out[32]) {
  Bytes p = base64Decode(otherPub);
  return p.size() == 32 && mine.shared(p.data(), out);
}
// (role: "viewer" to the computer it controls; "account" to the server at a sign-in: its fresh key, then our own)
std::string proof(const uint8_t secret[32], const char* role, const std::string& session, const std::string& ephemeral) {
  std::string msg = std::string("ss-device-v1|") + role + "|" + session + "|" + ephemeral;
  uint8_t mac[32];
  hmacSha256(secret, 32, reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), mac);
  return base64Encode(mac, 16);
}
/** The connection's extra key: both device keys, the room's key (when known), the session and both fresh keys. */
Bytes psk(const uint8_t secret[32], const Bytes& roomKey, const std::string& session, const std::string& hostEph, const std::string& viewerEph) {
  std::string info = "ss-device-psk-v1|" + session + "|" + hostEph + "|" + viewerEph;
  return hkdfSha256(roomKey.data(), roomKey.size(), secret, 32, reinterpret_cast<const uint8_t*>(info.data()), info.size(), 16);
}
/** What both owners compare when pairing (6 digits, from both keys and the session). */
std::string code(const std::string& hostPub, const std::string& viewerPub, const std::string& session) {
  std::string msg = "ss-pair-code-v1|" + hostPub + "|" + viewerPub + "|" + session;
  uint8_t h[32];
  sha256(reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), h);
  uint32_t v = (uint32_t(h[0]) << 24 | uint32_t(h[1]) << 16 | uint32_t(h[2]) << 8 | h[3]) % 1000000;
  char buf[8];
  std::snprintf(buf, sizeof buf, "%06u", v);
  return buf;
}
bool equal(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  uint8_t d = 0;
  for (size_t i = 0; i < a.size(); ++i) d |= uint8_t(a[i] ^ b[i]);
  return d == 0;
}
}  // namespace device

namespace {

bool e2eProofOk(const Bytes& key, const char* role, const std::string& session, const std::string& pub, const Json& proof) {
  if (key.size() != 16 || !proof.isString()) return false;
  std::string want = roomkey::proof(key, role, session, pub);
  const std::string& got = proof.str();
  if (got.size() != want.size()) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < want.size(); i++) diff |= uint8_t(want[i] ^ got[i]);
  return diff == 0;
}

std::string whyText(const std::string& why) {
  auto it = kWhy.find(why);
  return it == kWhy.end() ? why : it->second;
}

/** What the viewer itself is shown (the sharer's list says it as above). */
std::string viewerWhyText(const std::string& why) {
  if (why == "hevc")
    return "A megosztó H.265-ben küldi a képet, de ez a gép nem tudja lejátszani (nincs H.265-dekóder – Windowson a "
           "Microsoft Store „HEVC-videobővítmények” csomagja adja). Telepítsd, majd csatlakozz újra.";
  if (why == "profile") return "A megosztó képformátumát ez az alkalmazás nem tudja lejátszani – frissítsd az alkalmazást.";
  if (why == "device")
    return "Ez a gép nem engedi be ezt az eszközt. Hagyd jóvá az eszközt a fiókodban (Eszközök), vagy párosítsd a géppel. "
           "Ha korábban működött, a gépnél nézd meg, be van-e kapcsolva a saját eszközök elérése.";
  return whyText(why);
}

/** Whether a viewer (what the server passed on of its caps) plays this profile: one it listed, or its only one. */
bool viewerPlays(const Json& caps, const std::string& profile) {
  if (profile.empty() || !caps["direct"].b(false)) return false;
  if (caps["profile"].isString() && caps["profile"].str() == profile) return true;
  for (const Json& p : caps["profiles"].items())
    if (p.isString() && p.str() == profile) return true;
  return false;
}

std::string randomHex(size_t n) {
  Bytes b(n);
  randomBytes(b.data(), n);
  return toHex(b.data(), n);
}

/** The TURN server (from the ICE servers the server gives) for direct mode's last-resort relay. */
std::optional<TurnInfo> turnInfo(const Json& iceServers) {
  static const std::regex re("^turn:([^:?]+)(?::(\\d+))?(?:\\?transport=(\\w+))?$", std::regex::icase);
  for (const Json& s : iceServers.items()) {
    if (!s["username"].isString() || !s["credential"].isString()) continue;
    std::vector<std::string> urls;
    if (s["urls"].isString()) urls.push_back(s["urls"].str());
    for (const Json& u : s["urls"].items()) if (u.isString()) urls.push_back(u.str());
    for (const std::string& url : urls) {
      std::smatch m;
      if (!std::regex_match(url, m, re)) continue;
      std::string transport = m[3].str();
      std::transform(transport.begin(), transport.end(), transport.begin(), ::tolower);
      if (!transport.empty() && transport != "udp") continue;
      TurnInfo t;
      t.host = m[1].str();
      t.port = m[2].matched ? uint16_t(std::stoi(m[2].str())) : 3478;
      t.username = s["username"].str();
      t.credential = s["credential"].str();
      return t;
    }
  }
  return std::nullopt;
}

constexpr double kScreenChangeMs = 4000; // another of the sharer's screens was chosen: no longer are presses held back

}  // namespace

struct Engine::Impl {
  EngineConfig cfg;
  // the lossless format: SLP1, or the tiled SLP2 this app's capture / surface is made for
  const std::string losslessProfile = cfg.tileFormat ? tiles::profile(*cfg.tileFormat) : kLosslessProfile;
  const char* losslessCodec() const { return cfg.tileFormat ? "SLP2" : "SLP1"; }
  /** A profile's codec name ("": not one of this app's). */
  std::string codecOf(const std::string& profile) const {
    if (hevcFamily(profile)) return "HEVC";
    if (!losslessProfile.empty() && profile == losslessProfile) return losslessCodec();
    return "";
  }
  /** Viewer: whether this app plays the profile. */
  bool playable(const std::string& profile) const {
    if (profile == kHevcOpusProfile) return cfg.hevcDecode && cfg.opusDecode;
    return profile == kHevcProfile ? cfg.hevcDecode : !cfg.hevcOnly && !profile.empty() && profile == losslessProfile;
  }
  /** The offer / answer names exactly the session's profile and its codec. */
  bool strictMedia(const Json& data, const std::string& profile) const {
    const std::string codec = codecOf(profile);
    return !codec.empty() && data["codec"].str() == codec && data["profile"].str() == profile;
  }
  bool validVideo(const std::string& profile, const uint8_t* data, size_t len) const {
    if (hevcFamily(profile)) return annexBHevc(data, len);
    if (profile.empty() || profile != losslessProfile) return false;
    if (cfg.tileFormat) return tiles::matches(*cfg.tileFormat, data, len);
    return data && len >= 13 && len <= (64u << 20) + 13 && std::memcmp(data, "SLP1", 4) == 0;
  }
  EngineCallbacks cb;
  Loop loop;
  std::string wsUrl, tcpUrl, serverHost, site;

  /* ---- the signaling connection (reconnects by itself) */
  std::unique_ptr<WebSocket> ws;
  bool wsOpen = false, wsWanted = false;
  int wsGen = 0, wsAttempt = 0, wsTimer = 0;
  double heard = 0;               // when the server last said anything on this connection
  int quietTimer = 0;             // … and what it is asked when it says nothing for long (see listen)
  std::string mode; // "", "host", "viewer"

  /* ---- the account: resumed on every connection, before the room (its answer first: the room is then the
   *      account's). One request at a time, never while a room is being opened or joined – so an "error" belongs
   *      to the one request waiting for it. */
  std::string accountToken;       // the config's, then what a sign-in gave
  bool accountStay = false;       // account() was used: the connection stays while signed in (the app's sign-in)
  bool accountOn = false;         // signed in on this connection
  bool computerSent = false;      // this connection told the server it is our computer
  bool accountAwait = false, awaitUser = false; // an account request's answer is due (the app's own: awaitUser)
  std::string awaitKind;          // which request it was
  std::string asked;              // the app's own one (a sign-in: also while its device is told)
  int accountTimer = 0;
  bool roomAwait = false;         // host / join sent, its answer not here yet
  bool roomHeld = false;          // host / join waits for the account's answer
  std::deque<Json> accountQueue;  // the app's requests, in order
  // the device this sign-in is on (cfg.device), told to the server with a proof of its key: once a connection
  std::string helloKey;           // the server's fresh key for it (none: a server from before the devices)
  bool deviceSent = false;
  Json accountHeld;               // the sign-in's answer, given to the app with the device's (one event, not two)
  // sharer: the account's approved devices but this one (key → name), as the server last said – see cfg.ownDevices
  std::map<std::string, std::string> ownList;
  bool ownApproved = false;       // this computer is one of the approved
  int ownTimer = 0;               // the server is away: how long its last word still counts
  std::string needs, computerTold; // (computer-state: what this computer waits for; what was said last)
  bool keep = false; // the room is kept when this engine ends (keepRoom)
  std::string myName, myId; // the chat: the name given (""= the server's), who we are in the room ("host" or a viewer's id)

  /* ---- sharer */
  struct Viewer {
    std::string id;
    int n = 0;
    Json caps;
    std::string session;
    double createdAt = 0;
    bool direct = false;
    std::string state; // starting / connecting / connected / failed / lost / closed
    std::string path;
    std::string aead; // the connection's cipher (kAes128Gcm / kChaCha20Poly1305)
    double rtt = NAN, minRtt = INFINITY;
    double capKbps = 0; // the most its line carries for the picture (kbit/s; 0: no limit – see DirectEndpoint::adapt)
    Json report;
    int directTimer = 0, retryTimer = 0, retries = 0;
    std::string why;      // why it is being connected again / not served
    bool unsupported = false;
    Json remote;          // what the viewer measured
    std::string name;     // its chat name
    bool verified = false; // it proved it holds the room's key (came with the link)
    std::string profile;   // the session's picture format (the one the sharer's picture was in when it started)
    std::string offerPub;  // our fresh public key in this session's offer
    bool deviceAuth = false;  // control sessions: a paired device, proven in this connection (its key in the keys)
    bool ownDevice = false;   // … let in as one of the account's approved devices, not as a paired one
    std::string devicePub, deviceName;
    double controlRequest = 0; // latest request number on this direct connection (0 for older viewers)
    std::string controlPrompt; // local dialog token, invalidated on cancellation or disconnect
    double controlUntil = 0;
    bool saidYes = false;      // … and the owner said yes to its control in this connection
    bool guest = false;    // came in with a temporary invitation: it only ever watches
    std::string invite;    // (which one)
    bool quiet = false;    // one of our own devices that takes neither picture nor sound (EngineConfig::quiet)
  };
  std::string inviteToken, guestToken, inviteAccess; // (viewer) the invitation in the link; ours from the server
  bool passCode = false;   // (viewer) the code is an invitation's own, not a room's
  std::string guestOf;     // (viewer) the invitation guestToken belongs to
  double inviteExpires = 0;
  double pairingUntil = 0; // (sharer) devices may ask to be paired until then
  int pairingTimer = 0;
  struct PairRequest {
    std::string viewerId, session, pub, name, nonce, prompt;
  };
  std::deque<PairRequest> pairRequests; // one owner dialog at a time, one request per viewer
  std::string pairShown; // the request the owner is being asked about (its prompt)
  std::string password, code, token;
  Json iceServers;
  bool serverDirect = false, live = true, hostPending = false;
  bool serverHevc = false; // the server negotiates H.265 (an older one: only the lossless format)
  bool lossless = cfg.losslessVideo; // the sharer's picture format (setLossless)
  std::string hostProfile() const { return lossless ? losslessProfile : std::string(kHevcProfile); }
  /** Opus for this sharer's sessions: "opus" always, "flac" never, "auto" in gaming sessions. */
  bool opusWanted() const {
    return !lossless && (cfg.audioCodec == "opus" || (cfg.audioCodec == "auto" && gamingSession(cfg.sessionType)));
  }
  /** The profile one viewer gets: the picture's; with Opus sound when wanted and the viewer plays it (else
   *  FLAC – and the viewers' list says why: audioWhy). */
  std::string profileFor(const Viewer& v) const {
    if (opusWanted() && viewerPlays(v.caps, kHevcOpusProfile)) return kHevcOpusProfile;
    return hostProfile();
  }
  std::atomic<int> audioMask{0}; // what the connected viewers take: kAudioFlac | kAudioOpus (Engine::audioWanted)
  int hostTimer = 0, dismissTimer = 0;
  std::map<std::string, Viewer> viewers;
  int seq = 0;
  std::unique_ptr<DirectEndpoint> ep;
  double kbps = 0, targetKbps = 0, sentKbps = 0;
  std::atomic<bool> losslessPending{false};
  std::atomic<unsigned> hevcPending{0};
  std::atomic<bool> hevcNeedsKey{false};
  std::atomic<uint64_t> captureSkips{0}, audioQueueSkips{0};
  std::atomic<unsigned> audioPending{0};
  bool roomOptions = false, permanent = false; // (set: sent with "host")
  std::string access;                          // the room's entry password (sharer: to set; viewer: to give)
  Bytes roomKey; // the room's own key (see roomkey): the sharer's – or the viewer's, from the link
  bool streaming = false;
  double lastKey = -1e9;
  double lastKeyAsk = -1e9; // (viewer) the last keyframe request sent
  int keyTimer = 0;
  double encodeMs = NAN;
  int encW = 0, encH = 0, encFps = 0;
  int statsTimer = 0, hostTick = 0;

  /* ---- remote control (sharer) */
  std::string controller; // the viewer allowed to control this computer ("" = none)
  input::Receiver inputRx;
  int inputTimer = 0;
  uint64_t inputRefused = 0; // INPUT packets from a viewer without control (dropped)
  std::vector<double> inputLat; // the last ones' time on the way (estimated: the viewer's clock offset)
  // this computer's own part, measured (one clock): from the packet's arrival (read from the socket, before it is
  // decrypted) until the event was pressed here (cb.input returned) – the last ones, in microseconds
  std::vector<double> inputProcUs;
  double inputArrival = NAN; // (the packet being applied now: when it arrived)
  input::Repeater repeater; // a key held down there repeats here, as this computer's keyboard would (cb.keyRepeat)
  int repeatTimer = 0;
  int screens = 1, screenNow = 0;            // this computer's screens, and which one is shared (setScreens)
  int screenAsked = -1;                      // the one the app was asked to change to, not done yet
  double screenAskedAt = 0;
  sound::Source ownSound;  // sharer: what this computer's sound does (setSound; Unknown: the app did not say)
  sound::Source hostSound; // viewer: what the sharer said of its own
  bool linked = false;     // … and whether we are connected to it (view-link)

  /* ---- remote control (viewer) */
  bool wantControl = false;
  int hostPads = 0;            // the sharer's virtual game controllers (control's "pads")
  bool hostText = false;               // it writes text as text (control's "text")
  int hostScreens = 1, hostScreen = 0; // its screens, and the one we see (control's "screens", "screen")
  int screenWanted = -1, screenTimer = 0; // the one we asked for
  // … and until its first picture is here nothing is pressed: it would land on what we do not see yet
  bool screenAwaited = false;
  double noPressUntil = 0;
  uint64_t padsDropped = 0;    // controller events not sent (the sharer has none)
  std::string controlState = "off";
  input::Sender inputTx;
  input::Held held;
  int heldTimer = 0;
  // what is pressed here goes there through this (key_gate.h)
  input::KeyGate gate{{[this](const input::Event* e, size_t n) { sendInputNow(e, n); }, [this](uint32_t p, bool plain) { askPaste(p, plain); },
                       [this](uint32_t p, const char* why) { pasteOver(p, why); }, [this](uint32_t) { tellPaste("slow"); }}};
  int gateTimer = 0;
  bool drives = false;     // the app: the keyboard and the mouse are for the other computer now
  std::string hostOs;      // the other computer's system (control's "os")
  int askTimer = 0; // the viewer asks again until the sharer answers (a control packet can be lost or come early)
  int answerTimer = 0; // the sharer has acknowledged the request and is asking the owner
  unsigned requestNumber = 0;

  /* ---- viewer */
  std::string viewCode, viewSession;
  bool everJoined = false; // (a "notfound" after it: the server started again)
  // how many times the sharer had sent everyone out when we came in (the server's count): said when we come back after
  // a broken line – if it is more now, we are out too
  std::optional<double> roomEpoch;
  bool viewClosed = false, joinPending = false;
  int joinTimer = 0, retryJoin = 0;
  struct View {
    uint32_t udp = 0;
    int ready = 0; // 0 waiting, 1 ok, -1 failed
    Offer mine;
    std::string state = "starting";
    std::string path;
    std::string aead; // the connection's cipher (kAes128Gcm / kChaCha20Poly1305)
    double rtt = NAN;
    Json report;
    uint64_t frames = 0;
    bool picture = false;
    bool allowed = true;     // (its owner lets it be seen: "view")
    bool negotiated = false;
    bool localGaming = false; // presentation hint only, never grants or removes privileges
    std::string profile; // the session's picture format (from the sharer's offer)
    bool deviceAuth = false; // control sessions: our paired computer, both device keys in the keys
    std::string hostDev;     // … its own (proven)
    std::string ownHost; // … or (not paired) an approved one of the account: its key
  };
  std::unique_ptr<View> view;
  bool pairWanted = false;   // (viewer) requestPairing: ask when the computer's offer comes
  bool deviceRefused = false; // (viewer) the computer we know does not let this device in (any more)
  SessionType viewKind = SessionType::ScreenShare; // (viewer) this session's kind: the config's, or the room's
  std::string pairedHost;    // (viewer) the computer we were just paired with (until the app restarts us)
  std::string pairNonce;
  Json pendingOffer;
  int pendingOfferTimer = 0;
  Json hostStats;
  bool viewLive = false;
  std::atomic<double> offset{NAN};
  double lat = NAN, shownFps = NAN;
  uint64_t lastFrames = 0;
  double fpsAt = 0;
  int viewTimer = 0, viewTick = 0;

  Impl(EngineConfig c, EngineCallbacks k) : cfg(std::move(c)), cb(std::move(k)) {
    std::string s = cfg.server;
    while (!s.empty() && s.back() == '/') s.pop_back();
    bool tls = s.compare(0, 8, "https://") == 0;
    std::string hostport = s.substr(s.find("://") == std::string::npos ? 0 : s.find("://") + 3);
    hostport = hostport.substr(0, hostport.find('/'));
    serverHost = hostport.substr(0, hostport.find(':'));
    wsUrl = std::string(tls ? "wss://" : "ws://") + hostport + "/ws";
    tcpUrl = std::string(tls ? "wss://" : "ws://") + hostport + "/direct";
    site = std::string(tls ? "https://" : "http://") + hostport + "/";
    if (!cfg.webSocket) cfg.webSocket = openPlainWebSocket;
    accountToken = cfg.accountToken;
    loop.start();
  }

  ~Impl() {
    std::atomic<bool> done{false};
    loop.post([this, &done] {
      shutdown();
      done = true;
    });
    while (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loop.stop();
  }

  void emit(Json ev) {
    if (cb.event) cb.event(ev);
  }

  void status(const std::string& text, const std::string& kind = "", bool offline = false) {
    Json e = Json::object();
    e.set("type", "status").set("text", text).set("kind", kind);
    if (offline) e.set("offline", true);
    emit(e);
  }

  void viewState(const std::string& text, bool picture = false, bool unpaired = false) {
    Json e = Json::object();
    e.set("type", "view-state").set("text", text).set("picture", picture);
    if (unpaired) e.set("unpaired", true); // (the app offers pairing first)
    emit(e);
  }

  void shutdown() {
    if (mode == "host" && wsOpen && !keep) send(Json::object().set("t", "close"));
    if (mode == "viewer" && wsOpen && !keep) send(Json::object().set("t", "leave"));
    clearHost();
    closeView();
    if (ep) ep->close();
    ep.reset();
    closeSignal();
    mode.clear();
  }

  /* ------------------------------------------------ signaling */

  void openSignal() {
    wsWanted = true;
    if (ws) return;
    int gen = ++wsGen;
    WebSocketEvents ev;
    ev.open = [this, gen] { loop.post([this, gen] { if (gen == wsGen) onSignalOpen(); }); };
    ev.text = [this, gen](std::string text) {
      loop.post([this, gen, text] {
        if (gen != wsGen) return;
        heard = nowMs();
        Json msg = Json::parse(text);
        if (msg.isObject() && msg["t"].isString()) onSignalMessage(msg);
      });
    };
    ev.closed = [this, gen] { loop.post([this, gen] { if (gen == wsGen) onSignalClosed(); }); };
    ws = cfg.webSocket(wsUrl, ev);
  }

  void closeSignal() {
    accountConnLost();
    accountQueue.clear();
    wsWanted = false;
    loop.cancel(wsTimer);
    loop.cancel(quietTimer);
    quietTimer = 0;
    wsGen++;
    if (ws) ws->close();
    ws.reset();
    wsOpen = false;
  }

  void send(const Json& msg) {
    if (ws && wsOpen) ws->sendText(msg.dump());
  }

  /** A connection can be dead without a word (another network, the computer slept): then nobody could take a device's
   *  yes back here, and this computer would not be reachable while it thinks that it is. A server that is quiet is
   *  asked – the question it always answers –, and one that does not answer is connected to again. (A server from
   *  before the devices never answers it: it is not asked, see helloKey.) */
  void listen() {
    if (quietTimer) return;
    quietTimer = loop.setTimer(cfg.quietMs, [this] {
      if (!wsOpen || helloKey.empty()) return;
      const double quiet = nowMs() - heard;
      if (quiet < cfg.quietMs) return;
      if (quiet < 3 * cfg.quietMs) return send(Json::object().set("t", "device-hello"));
      wsGen++;
      if (ws) ws->close();
      onSignalClosed();
    }, true);
  }

  void onSignalOpen() {
    wsOpen = true;
    wsAttempt = 0;
    heard = nowMs();
    if (!accountToken.empty()) {
      askHello();
      sendAccount(Json::object().set("t", "account-resume").set("token", accountToken), false);
    }
    if (mode == "host") sendHost();      // (held until the account answered)
    else if (mode == "viewer") sendJoin();
    pump();
  }

  void onSignalClosed() {
    ws.reset();
    wsOpen = false;
    loop.cancel(quietTimer);
    quietTimer = 0;
    pairRequests.clear();
    withdrawPairRequest("gone");
    pairNonce.clear();
    pairHostDev.clear();
    accountConnLost();
    if (!wsWanted) return;
    // (nobody can tell us now that a device is no longer the account's: the server's last word counts for a while)
    if (mode == "host" && !ownList.empty() && !ownTimer)
      ownTimer = loop.setTimer(std::max(0.0, cfg.ownGraceMs - (nowMs() - heard)), [this] { forgetDevices(); });
    if (!accountQueue.empty()) { // (asked for, and the server cannot be reached: the app is told, it asks again if it still wants it)
      for (const Json& m : std::exchange(accountQueue, {})) accountError("offline", false, m["t"].str());
      if (mode.empty() && !signedInHere()) return closeSignal();
    }
    if (mode == "host") {
      if (!code.empty()) status("Megszakadt a kapcsolat a szerverrel, újracsatlakozás… (a nézők látnak tovább)", "warn", true);
      else if (hostPending) hostFailed("offline");
    } else if (mode == "viewer" && !(view && view->state == "connected")) {
      viewState("Megszakadt a kapcsolat a szerverrel, újracsatlakozás…");
    } else if (mode.empty() && accountStay) {
      status("Nem érem el a szervert. Újrapróbálom…", "warn", true); // (the app's sign-in waits for it)
    }
    double delay = std::min(10000.0, 500.0 * std::pow(2, wsAttempt++));
    wsTimer = loop.setTimer(delay, [this] { if (wsWanted && !ws) openSignal(); });
  }

  void onSignalMessage(const Json& msg) {
    const std::string t = msg["t"].str();
    if (t == "computers") {
      std::string to;
      if (accountAwait && awaitKind == "computer-remove") { // (its answer is the list)
        if (awaitUser) to = asked;
        accountAwait = awaitUser = false;
        loop.cancel(accountTimer);
        accountTimer = 0;
      }
      accountEvent("computers", msg, to);
      return pump();
    }
    if (t == "device-hello") {
      helloKey = msg["key"].str("");
      return listen();
    }
    if (t == "devices") {
      learnDevices(msg["list"]);
      return accountEvent("devices", msg);
    }
    if (t == "account" || t == "account-totp" || t == "room-deleted" || (t == "error" && accountAwait)) return onAccountMessage(t, msg);
    if (t == "chat" || t == "chat-limit") return onChat(t, msg);
    if (mode == "host") onHostMessage(t, msg);
    else if (mode == "viewer") onViewerMessage(t, msg);
    if (roomAwait && (t == "hosted" || t == "joined" || t == "error" || t == "replaced")) {
      roomAwait = false;
      pump();
    }
  }

  /* ------------------------------------------------ the account */

  bool signedInHere() const { return accountStay && (accountOn || !accountToken.empty() || !accountQueue.empty()); }
  // a room is over: the connection goes too – unless it is the app's sign-in
  void closeUnlessSignedIn() {
    if (!signedInHere()) closeSignal();
  }

  /** (to: the app's request it answers – see Engine::account) */
  void accountEvent(const char* type, const Json& msg, const std::string& to = "") {
    Json e = Json::object();
    for (const auto& [k, v] : msg.fields()) if (k != "t") e.set(k, v);
    e.set("type", type);
    if (!to.empty()) e.set("to", to);
    emit(e);
  }

  /** With the sign-in: the server's fresh key, for the proof of our device's. (A server from before the devices does
   *  not answer; the sign-in's own answer, which comes after it, says so.) */
  void askHello() {
    if (cfg.device && helloKey.empty()) send(Json::object().set("t", "device-hello"));
  }

  /** Signed in: which device this is. Its answer is the account's again, and goes to the app in the sign-in's place. */
  bool tellDevice(const Json& account) {
    uint8_t secret[32];
    if (!cfg.device || helloKey.empty() || deviceSent || !device::shared(cfg.device->key, helloKey, secret)) return false;
    deviceSent = true;
    accountHeld = account;
    const std::string me = device::pubOf(cfg.device->key);
    sendAccount(Json::object().set("t", "account-device").set("id", me).set("name", cfg.device->name).set("os", kDeviceOs)
                    .set("proof", device::proof(secret, "account", helloKey, me)), awaitUser);
    return true;
  }
  void giveHeldAccount() {
    if (!accountHeld.isObject()) return;
    Json held = std::move(accountHeld);
    accountHeld = Json();
    accountEvent("account", held, awaitUser ? asked : "");
  }

  /** The account's devices, as the server says them now. */
  void learnDevices(const Json& list) {
    if (!list.isArray()) return; // (a server from before them)
    const std::string me = cfg.device ? device::pubOf(cfg.device->key) : std::string();
    ownList.clear();
    ownApproved = false;
    for (const Json& d : list.items()) {
      if (!d["approved"].b(false) || !d["id"].isString()) continue;
      if (d["id"].str() == me) ownApproved = true;
      else ownList[d["id"].str()] = d["name"].str("");
    }
    loop.cancel(ownTimer);
    ownTimer = 0;
    checkOwnDevices();
  }
  void forgetDevices() {
    loop.cancel(ownTimer);
    ownTimer = 0;
    ownList.clear();
    ownApproved = false;
    checkOwnDevices();
  }
  /** The name of one of the account's approved devices, when those come in here without pairing. */
  std::optional<std::string> ownDevice(const std::string& pub) const {
    auto it = ownList.find(pub);
    if (!cfg.ownDevices || !ownApproved || it == ownList.end()) return std::nullopt;
    return it->second;
  }
  /** The name of a device that comes in here: a paired one – or (own) one of the account's. */
  std::optional<std::string> letsIn(const std::string& pub, bool& own) const {
    std::optional<std::string> name;
    if (cfg.device && !pub.empty() && cfg.pairedDevice) name = cfg.pairedDevice(pub);
    own = !name;
    return name ? name : ownDevice(pub);
  }
  /** Who is not let in any more goes, at once: what came in as one of the account's devices and is none now – and, when
   *  the app says that a pairing was taken back (paired), what came in with that. */
  void checkOwnDevices(bool paired = false) {
    std::vector<std::string> out;
    for (auto& [id, v] : viewers) {
      if (!v.direct || !v.deviceAuth) continue;
      if (paired ? !letsIn(v.devicePub, v.ownDevice) : v.ownDevice && !ownDevice(v.devicePub)) out.push_back(id);
    }
    for (const auto& id : out) {
      if (controller == id) endControl("device", true);
      refuseDevice(viewers.at(id));
    }
    // (the viewer: the computer it watches as the account's own is not that any more)
    if (mode == "viewer" && view && !view->ownHost.empty() && !ownDevice(view->ownHost)) {
      closeView();
      sendToHost(Json::object().set("type", "direct-fail").set("why", "device"));
      viewState(notPairedText());
    }
  }
  /** Why a computer that is not paired with this device is not connected to. */
  std::string notPairedText() const {
    if (cfg.ownDevices && accountOn && !ownApproved)
      return "Ez az eszköz még jóváhagyásra vár a fiókodban. Engedélyezd egy már jóváhagyott eszközödön (Eszközök), vagy párosítsd ezzel a géppel.";
    return "Ehhez a géphez előbb párosítani kell az eszközödet (a gép tulajdonosa engedélyezi).";
  }
  void refuseDevice(Viewer& v) {
    send(Json::object().set("t", "signal").set("to", v.id).set("data", Json::object().set("type", "unsupported").set("why", "device")));
    v.deviceAuth = v.ownDevice = false; // (in the list it is nobody's device now)
    directFailed(v, "device");
  }

  /** What the account's other devices see of this computer, besides that it is there: told when it changes. */
  void tellComputer() {
    if (!wsOpen || !computerSent) return;
    auto it = viewers.find(controller);
    Json m = Json::object().set("t", "computer-state").set("always", cfg.alwaysOn).set("own", cfg.ownDevices).set("locked", controlLocked)
                 .set("busy", it == viewers.end() ? std::string() : it->second.deviceName).set("needs", needs);
    const std::string text = m.dump();
    if (text == computerTold) return;
    computerTold = text;
    send(m);
  }

  void accountError(const std::string& code, bool wrong = false, const std::string& to = "") {
    Json e = Json::object().set("type", "account-error").set("code", code).set("wrong", wrong);
    if (!to.empty()) e.set("to", to);
    emit(e);
  }

  void sendAccount(const Json& m, bool fromUser) {
    accountAwait = true;
    awaitUser = fromUser;
    awaitKind = m["t"].str();
    send(m);
    loop.cancel(accountTimer);
    // (a server without accounts drops what it does not know: no answer – the room is not held for ever)
    accountTimer = loop.setTimer(10000, [this] {
      accountTimer = 0;
      if (!accountAwait) return;
      if (accountHeld.isObject()) giveHeldAccount();
      else if (awaitUser) accountError("timeout", false, asked);
      accountAwait = awaitUser = false;
      pump();
    });
  }

  // what waits goes now: the room first, then the app's requests, one at a time
  void pump() {
    if (!wsOpen || accountAwait) return;
    if (roomHeld) {
      roomHeld = false;
      if (mode == "host") sendHost();
      else if (mode == "viewer") sendJoin();
    }
    if (roomAwait || accountQueue.empty()) return;
    Json m = accountQueue.front();
    accountQueue.pop_front();
    const std::string t = m["t"].str();
    if (t == "account-login" || t == "account-register" || t == "account-resume") {
      deviceSent = computerSent = false; // (a new sign-in: the device and the computer are told again)
      computerTold.clear();
      askHello();
    }
    asked = t;
    sendAccount(m, true);
  }

  void accountConnLost() {
    if (accountHeld.isObject()) giveHeldAccount(); // (signed in it is; the device is told on the next connection)
    else if (accountAwait && awaitUser) accountError("offline", false, asked); // (not sent again: the app asks again if it still wants it)
    accountAwait = awaitUser = false;
    loop.cancel(accountTimer);
    accountTimer = 0;
    accountOn = computerSent = roomAwait = roomHeld = deviceSent = false;
    helloKey.clear();
    computerTold.clear();
  }

  void accountRequest(const Json& req) {
    static const char* const kinds[] = {"account-login", "account-register", "account-logout", "account-revoke-sessions",
                                        "account-password", "account-delete", "account-totp", "account-totp-on",
                                        "account-totp-off", "computer-remove", "device-approve", "device-remove", "room-delete"};
    const std::string t = req.isObject() ? req["t"].str() : std::string();
    if (t == "account-resume") { // (the app's start: its kept sign-in – every connection resumes it)
      if (!req["token"].isString() || req["token"].str().empty()) return;
      accountStay = true;
      const bool again = accountToken != req["token"].str() || !accountOn;
      accountToken = req["token"].str();
      if (!wsOpen) return openSignal();
      if (again && accountQueue.size() < 8) accountQueue.push_back(req);
      return pump();
    }
    if (std::none_of(std::begin(kinds), std::end(kinds), [&](const char* k) { return t == k; })) return accountError("account-bad", false, t);
    if (accountQueue.size() >= 8) return accountError("rate", false, t);
    accountStay = true;
    accountQueue.push_back(req);
    if (!wsOpen) openSignal();
    else pump();
  }

  void onAccountMessage(const std::string& t, const Json& msg) {
    const bool fromUser = awaitUser;
    const std::string to = accountAwait && fromUser ? asked : "";
    if (t != "account" || accountAwait) { // (an account message nobody asked for: signed out on another device)
      accountAwait = awaitUser = false;
      loop.cancel(accountTimer);
      accountTimer = 0;
    }
    if (t == "room-deleted") {
      accountEvent("room-deleted", msg, to);
    } else if (t == "error" && awaitKind == "account-device") {
      awaitUser = fromUser;
      giveHeldAccount(); // (signed in all the same: not as this device)
      awaitUser = false;
    } else if (t == "error") {
      const std::string c = msg["code"].str("error");
      if ((!fromUser || awaitKind == "account-resume") && c == "account-auth" && !accountOn) {
        // the kept sign-in is no good (it ran out, or it was signed out elsewhere): the app forgets it
        accountToken.clear();
        forgetDevices();
        emit(Json::object().set("type", "account").set("user", Json()).set("reason", "expired"));
      } else {
        accountError(c, msg["wrong"].b(false), to);
      }
    } else if (t == "account-totp") {
      accountEvent("account-totp", msg, to);
    } else if (msg["user"].isString()) {
      accountOn = true;
      if (msg["token"].isString()) accountToken = msg["token"].str();
      learnDevices(msg["devices"]);
      if (fromUser || awaitKind == "account-resume") {
        awaitUser = fromUser;
        if (tellDevice(msg)) return;
        awaitUser = false;
      }
      if (accountHeld.isObject()) { // (the sign-in's token, with the account as this device sees it)
        Json whole = msg;
        if (accountHeld["token"].isString()) whole.set("token", accountHeld["token"]);
        accountHeld = Json();
        accountEvent("account", whole, to);
      } else {
        accountEvent("account", msg, to);
      }
      // this computer in the account's list (its own key; once a connection)
      const std::string id = !cfg.computerId.empty() ? cfg.computerId : cfg.device ? device::pubOf(cfg.device->key) : std::string();
      if (!id.empty() && !cfg.computerOs.empty() && !computerSent) {
        computerSent = true;
        Json m = Json::object();
        m.set("t", "computer").set("id", id).set("name", cfg.computerName).set("os", cfg.computerOs);
        sendAccount(m, false);
        tellComputer();
        return;
      }
    } else {
      accountOn = computerSent = deviceSent = false;
      computerTold.clear();
      accountHeld = Json();
      accountToken.clear();
      forgetDevices();
      Json e = Json::object();
      e.set("type", "account").set("user", Json()).set("reason", msg["reason"].str(""));
      if (!to.empty()) e.set("to", to);
      emit(e);
      if (mode.empty() && accountQueue.empty() && !accountAwait) {
        closeSignal();
        return;
      }
    }
    pump();
  }

  /* ------------------------------------------------ the room's chat */

  static Json chatEntry(const Json& m, const std::string& me) {
    Json o = Json::object();
    std::string from = m["from"].str();
    o.set("id", m["id"]).set("from", from).set("name", m["name"].str()).set("text", m["text"].str()).set("at", m["at"]);
    o.set("host", from == "host").set("mine", !me.empty() && from == me);
    return o;
  }

  void onChat(const std::string& t, const Json& msg) {
    if (mode.empty()) return;
    Json e = t == "chat" ? chatEntry(msg, myId) : Json::object();
    e.set("type", t);
    emit(e);
  }

  /** In the room (again): who we are in it, and what was said there so far. */
  void chatJoined(const std::string& id, const Json& msg) {
    myId = id;
    Json name = Json::object();
    name.set("type", "name").set("name", msg["name"].str());
    emit(name);
    Json list = Json::array();
    for (const Json& m : msg["chat"].items()) list.push(chatEntry(m, myId));
    Json e = Json::object();
    // (a server from before the chat sends none: what is written would go nowhere – the UI says so)
    e.set("type", "chat-history").set("list", list).set("supported", msg["chat"].isArray());
    emit(e);
  }

  void sendChat(const std::string& text) {
    if (!mode.empty() && wsOpen && !(mode == "host" && code.empty()) && !(mode == "viewer" && joinPending)) {
      send(Json::object().set("t", "chat").set("text", text));
      return;
    }
    Json e = Json::object();
    e.set("type", "chat-offline");
    emit(e);
  }

  void setName(const std::string& name) {
    myName = name;
    if (!name.empty() && wsOpen && !mode.empty()) send(Json::object().set("t", "name").set("name", name));
  }

  /* ------------------------------------------------ remote control */

  input::Receiver::Sink inputSink() {
    return [this](const input::Receiver::Applied& a) {
      if (cb.input) cb.input(a.event);
      if (repeater.on(a.event, nowMs())) armRepeat();
      if (std::isfinite(inputArrival)) {
        inputProcUs.push_back(std::max(0.0, (nowMs() - inputArrival) * 1000.0));
        if (inputProcUs.size() > 4000) inputProcUs.erase(inputProcUs.begin(), inputProcUs.begin() + 2000);
      }
      if (a.seq && std::isfinite(a.sentMs)) {
        const double ms = nowMs() - a.sentMs;
        if (ms > -50 && ms < 10000) {
          inputLat.push_back(std::max(0.0, ms));
          if (inputLat.size() > 2000) inputLat.erase(inputLat.begin(), inputLat.begin() + 1000);
        }
      }
    };
  }

  /** The next press of the key that is held down there. */
  void armRepeat() {
    loop.cancel(repeatTimer);
    repeatTimer = 0;
    const double wait = repeater.wait(nowMs());
    if (wait < 0) return;
    repeatTimer = loop.setTimer(wait, [this] {
      repeatTimer = 0;
      input::Event e;
      if (repeater.take(nowMs(), inputRx.lastHeard(), e) && cb.input) cb.input(e);
      armRepeat();
    });
  }

  /** Control is given, or given anew: nothing is held from before, and the viewer's numbering starts over. */
  void startInput() {
    inputRx.releaseAll(inputSink());
    inputRx.reset();
    const std::pair<double, double> own = cb.keyRepeat ? cb.keyRepeat() : std::pair<double, double>{0, 0};
    repeater.set(own.first, own.second);
    armRepeat();
  }

  // pairing (sharer)
  void refusePairing(const Viewer& v, const char* why) {
    Json d = Json::object();
    d.set("type", "pair-no").set("session", v.session).set("why", why);
    send(Json::object().set("t", "signal").set("to", v.id).set("data", d));
  }

  // the owner is being asked about a request that nobody can answer any more: the app takes the question away
  void withdrawPairRequest(const char* why) {
    if (pairShown.empty()) return;
    emit(Json::object().set("type", "pair-closed").set("id", pairShown).set("why", why));
    pairShown.clear();
  }

  void closePairing(const char* why = "closed") {
    loop.cancel(pairingTimer);
    pairingTimer = 0;
    pairingUntil = 0;
    for (const auto& req : pairRequests) {
      auto it = viewers.find(req.viewerId);
      if (it != viewers.end() && it->second.session == req.session) refusePairing(it->second, "closed");
    }
    pairRequests.clear();
    withdrawPairRequest(why);
  }

  void allowPairing(double seconds) {
    closePairing(); // opening another window never revives a previous dialog
    if (!(seconds > 0)) return;
    const double ms = std::min(seconds, 3600.0) * 1000;
    pairingUntil = nowMs() + ms;
    pairingTimer = loop.setTimer(ms, [this] { closePairing("expired"); });
  }

  void showPairRequest() {
    if (pairRequests.empty()) return;
    if (nowMs() >= pairingUntil) return closePairing("expired");
    const auto& req = pairRequests.front();
    pairShown = req.prompt;
    Json e = Json::object();
    e.set("type", "pair-request").set("id", req.prompt).set("viewerId", req.viewerId)
        .set("name", req.name).set("pub", req.pub)
        .set("code", device::code(device::pubOf(cfg.device->key), req.pub, req.session));
    emit(e);
  }

  auto pendingPair(const std::string& id) {
    return std::find_if(pairRequests.begin(), pairRequests.end(), [&](const PairRequest& req) { return req.viewerId == id; });
  }

  void cancelPairRequest(const Viewer& v) {
    auto it = pendingPair(v.id);
    if (it == pairRequests.end()) return;
    bool first = it == pairRequests.begin();
    pairRequests.erase(it);
    if (!first) return;
    withdrawPairRequest("gone");
    showPairRequest();
  }

  void onPairRequest(Viewer& v, const Json& data) {
    if (!controlSession(cfg.sessionType) || !cfg.device || v.guest || v.session.empty() || (v.direct && v.state == "connected"))
      return refusePairing(v, "unsupported");
    if (pendingPair(v.id) != pairRequests.end()) return;
    if (nowMs() >= pairingUntil || controlLocked) return refusePairing(v, "closed");
    const std::string vpub = data["pub"].str(""), name = device::pairingName(data["name"].str("")), nonce = data["nonce"].str("");
    // the room's key (the link) proves the device is the one the link was given to – and that no one between us
    // (the server) put their own key in its place
    const std::string msg = "ss-pair-v1|viewer|" + v.session + "|" + vpub + "|" + nonce + "|" + name;
    uint8_t mac[32];
    if (roomKey.size() != 16 || base64Decode(vpub).size() != 32 || nonce.size() < 16) return refusePairing(v, "insecure");
    hmacSha256(roomKey.data(), 16, reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), mac);
    if (!device::equal(base64Encode(mac, 16), data["mac"].str(""))) return refusePairing(v, "insecure");
    // The viewer closed its media peer to ask for pairing. Don't let its 12 s connection
    // timeout change the session while the owner is comparing the two codes.
    directFailed(v, "device");
    pairRequests.push_back({v.id, v.session, vpub, name, nonce, randomHex(16)});
    if (pairRequests.size() == 1) showPairRequest();
  }

  void approvePairing(const std::string& id, bool approve) {
    if (pairRequests.empty() || id != pairRequests.front().prompt) return;
    if (nowMs() >= pairingUntil || controlLocked) return closePairing(controlLocked ? "locked" : "expired");
    pairShown.clear(); // (answered)
    PairRequest req = std::move(pairRequests.front());
    pairRequests.pop_front();
    auto it = viewers.find(req.viewerId);
    if (mode != "host" || !wsOpen || !controlSession(cfg.sessionType) || !cfg.device || roomKey.size() != 16 ||
        it == viewers.end() || it->second.guest || it->second.session != req.session) return showPairRequest();
    Viewer& v = it->second;
    if (approve) {
      const std::string hpub = device::pubOf(cfg.device->key);
      const std::string hostName = device::pairingName(cfg.device->name);
      const std::string msg = "ss-pair-v1|host|" + req.session + "|" + hpub + "|" + req.pub + "|" + req.nonce + "|" + hostName;
      uint8_t mac[32];
      hmacSha256(roomKey.data(), 16, reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), mac);
      Json d = Json::object();
      d.set("type", "pair-ok").set("session", req.session).set("pub", hpub).set("name", hostName).set("mac", base64Encode(mac, 16));
      send(Json::object().set("t", "signal").set("to", req.viewerId).set("data", d));
      Json e = Json::object();
      e.set("type", "paired").set("pub", req.pub).set("name", req.name).set("code", device::code(hpub, req.pub, req.session));
      emit(e); // (the app keeps it: pairedDevice says yes from now on)
      // Connect it again, this time using the paired key.
      loop.cancel(v.retryTimer);
      v.unsupported = false;
      v.why.clear();
      std::string vid = v.id;
      v.retryTimer = loop.setTimer(300, [this, vid] {
        auto vi = viewers.find(vid);
        if (vi != viewers.end() && !vi->second.direct) startDirectViewer(vi->second);
      });
    } else {
      refusePairing(v, "denied");
    }
    showPairRequest();
  }

  // pairing (viewer)
  void clearPairRequest() {
    pairWanted = false;
    pairNonce.clear();
    pairHostDev.clear();
  }

  void requestPairing() {
    if (!cfg.device || !controlSession(viewKind)) return emit(Json::object().set("type", "pair-error").set("why", "unsupported"));
    if (roomKey.size() != 16) return emit(Json::object().set("type", "pair-error").set("why", "insecure")); // (only with the link)
    if (pairWanted && !pairNonce.empty()) return;
    pairWanted = true;
    if (wsOpen && mode == "viewer") send(Json::object().set("t", "signal").set("to", "host").set("data", Json::object().set("type", "recall")));
  }

  void sendPairRequest(const std::string& hostDev) {
    uint8_t n[16];
    randomBytes(n, 16);
    pairNonce = base64Encode(n, 16);
    pairHostDev = hostDev;
    const std::string vpub = device::pubOf(cfg.device->key), name = device::pairingName(cfg.device->name);
    const std::string msg = "ss-pair-v1|viewer|" + viewSession + "|" + vpub + "|" + pairNonce + "|" + name;
    uint8_t mac[32];
    hmacSha256(roomKey.data(), 16, reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), mac);
    sendToHost(Json::object().set("type", "pair-request").set("pub", vpub).set("name", name).set("nonce", pairNonce).set("mac", base64Encode(mac, 16)));
    viewState("Párosítás: a gép tulajdonosa engedélyezi a gépnél. Egyeztessétek a kódot: " + device::code(hostDev, vpub, viewSession));
  }
  std::string pairHostDev;

  void onPairAnswer(const Json& data) {
    if (!pairWanted || pairNonce.empty() || !cfg.device || roomKey.size() != 16 || data["session"].str() != viewSession) return;
    const std::string nonce = pairNonce, host = pairHostDev;
    clearPairRequest();
    if (data["type"].str() != "pair-ok") {
      const auto why = data["why"].str("denied");
      emit(Json::object().set("type", "pair-error").set("why", why));
      viewState(why == "closed" ? "A másik gépen most nincs nyitva a párosítás. Ott válaszd az Eszköz párosítása lehetőséget, majd itt kérd újra a párosítást."
                                : "A párosítást a gép nem engedélyezte.");
      return;
    }
    const std::string hpub = data["pub"].str(""), name = device::pairingName(data["name"].str(""));
    const std::string vpub = device::pubOf(cfg.device->key);
    const std::string msg = "ss-pair-v1|host|" + viewSession + "|" + hpub + "|" + vpub + "|" + nonce + "|" + name;
    uint8_t mac[32];
    hmacSha256(roomKey.data(), 16, reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), mac);
    if (!device::equal(hpub, host) || !device::equal(base64Encode(mac, 16), data["mac"].str(""))) {
      emit(Json::object().set("type", "pair-error").set("why", "insecure"));
      return;
    }
    pairedHost = hpub;
    deviceRefused = false;
    emit(Json::object().set("type", "paired").set("pub", hpub).set("name", name).set("code", device::code(hpub, vpub, viewSession)));
  }

  // sharer
  void onInput(const std::string& id, const uint8_t* b, size_t n, double t) {
    // watching never gives control: only in a control session, only the paired device that has it
    if (id.empty() || id != controller || !controlSession(cfg.sessionType)) { ++inputRefused; return; }
    inputArrival = t;
    inputRx.onPacket(b, n, t, inputSink());
    inputArrival = NAN; // (releases from the timer: not a packet's)
    // the text's pieces that are here: the viewer sends the others again
    if (const double typed = inputRx.typed(); typed >= 0 && ep) ep->sendControl(id, Json::object().set("typed", typed));
  }

  /** Said when control is given: how many virtual game controllers this computer presents (0: none are sent). */
  int virtualPads() { return cb.inputPads ? std::clamp(cb.inputPads(), 0, input::kMaxPads) : 0; }

  /** Why this computer cannot apply input now (the app says: a permission not given), or "". Only short words. */
  std::string inputBlockedWhy() const {
    if (!cb.inputBlocked) return "";
    std::string why = cb.inputBlocked();
    if (why.size() > 32) why = "unsupported";
    return why;
  }

  void controlReply(const Viewer& v, bool granted, const std::string& why = "") {
    Json reply = Json::object().set("granted", granted).set("request", v.controlRequest);
    if (granted) {
      reply.set("pads", virtualPads()).set("os", cfg.computerOs.empty() ? std::string(kDeviceOs) : cfg.computerOs);
      if (cfg.textInput) reply.set("text", true);
      if (const int ms = cb.doubleClick ? cb.doubleClick() : 0; ms > 0) reply.set("doubleClick", std::clamp(ms, 100, 5000));
      if (cb.screen && screens > 1) reply.set("screens", screens).set("screen", screenNow);
    }
    if (!why.empty()) reply.set("why", why);
    if (ep) ep->sendControl(v.id, reply);
  }

  /** What this computer's sound does, to one that watches: when it comes, when that changes, and now and then (a control
   *  message that gets lost is not sent again). A viewer from before this takes no notice of it. */
  void tellSound(const Viewer& v) {
    if (ep && v.direct && v.state == "connected" && ownSound.state != sound::Source::State::Unknown)
      ep->sendControl(v.id, Json::object().set("sound", sound::toJson(ownSound)));
  }
  void setSound(const sound::Source& s) {
    if (s == ownSound) return;
    ownSound = s;
    for (const auto& kv : viewers) tellSound(kv.second);
  }
  /** Viewer: what the sharer says of its sound (nothing: a new connection, which has not said it yet). */
  void onHostSound(const sound::Source& s) {
    if (s == hostSound) return;
    hostSound = s;
    emit(sound::toJson(s).set("type", "sound"));
  }

  /** Which of this computer's screens is shared, to the viewer that controls it. */
  void tellScreens() {
    if (ep && cb.screen && !controller.empty()) ep->sendControl(controller, Json::object().set("screens", screens).set("screen", screenNow));
  }
  void setScreens(int count, int current) {
    screens = std::clamp(count, 1, 16);
    screenNow = std::clamp(current, 0, screens - 1);
    screenAsked = -1;
    tellScreens();
  }
  /** The controlling viewer asks for another screen (again and again, until it hears that it is there). */
  void onScreenAsked(const std::string& id, double wanted) {
    if (id != controller || !cb.screen || !(wanted >= 0) || wanted >= screens) return;
    const int n = int(wanted);
    if (n == screenNow) return tellScreens();
    if (n == screenAsked && nowMs() - screenAskedAt < 3000) return; // (being done)
    screenAsked = n;
    screenAskedAt = nowMs();
    cb.screen(n);
  }

  /** What the sharer is told about a viewer's control says who that is: the name it goes by, and its device's own name. */
  Json who(const Viewer& v, const char* type) const {
    return Json::object().set("type", type).set("id", v.id).set("n", v.n).set("name", v.name).set("device", v.deviceName);
  }

  /** The question about this one at the sharer is over without an answer from there (withdrawn, asked anew, gone). */
  void endPrompt(Viewer& v) {
    if (v.controlPrompt.empty()) return;
    emit(Json::object().set("type", "control-closed").set("id", v.id).set("prompt", v.controlPrompt));
    v.controlPrompt.clear();
  }

  void onHostControl(const std::string& id, const Json& c) {
    auto it = viewers.find(id);
    if (it == viewers.end() || !it->second.direct) return;
    if (c["screen"].isNumber()) return onScreenAsked(id, c["screen"].num());
    if (c["files"].isNumber()) return onPassageAsked(it->second);
    if (!c["want"].isBool()) return;
    Viewer& v = it->second;
    const double request = c["request"].num();
    if (request < v.controlRequest) return; // delayed datagram from an older request
    const bool retry = request > 0 && request == v.controlRequest;
    if (request > v.controlRequest) {
      endPrompt(v);
      v.controlRequest = request;
    }
    if (!c["want"].b()) {
      endPrompt(v);
      if (controller == id) endControl("released", true);
      return;
    }
    if (!controlSession(cfg.sessionType) || !v.deviceAuth || v.guest) return controlReply(v, false, "session");
    if (!cb.input) return controlReply(v, false, "unsupported");
    if (!cfg.viewingAllowed) return controlReply(v, false, "view");
    if (!cfg.controlAllowed) return controlReply(v, false, "disabled");
    if (const std::string why = inputBlockedWhy(); !why.empty()) return controlReply(v, false, why);
    if (controlLocked) return controlReply(v, false, "locked");
    if (controller == id) {
      if (request > 0 && !retry) startInput(); // (it had given control back – that was lost on the way – and asks anew)
      return controlReply(v, true);
    }
    if (retry && v.controlPrompt.empty()) return controlReply(v, false, "denied"); // already answered or withdrawn
    if (cfg.unattendedControl) return allowControl(id, true);

    const double now = nowMs();
    if (!v.controlPrompt.empty() && now >= v.controlUntil) {
      endPrompt(v);
      if (retry) return controlReply(v, false, "timeout");
    }
    if (v.controlPrompt.empty()) {
      for (const auto& kv : viewers) {
        const Viewer& other = kv.second;
        if (other.devicePub == v.devicePub && !other.controlPrompt.empty() && now < other.controlUntil)
          return controlReply(v, false, "busy");
      }
      v.controlPrompt = randomHex(16);
      v.controlUntil = now + kControlAnswerMs;
      emit(who(v, "control-request").set("prompt", v.controlPrompt));
    }
    // A lost acknowledgement can be resent without opening another dialog.
    ep->sendControl(id, Json::object().set("pending", true).set("request", request));
  }

  void allowControl(const std::string& id, bool allow, const std::string& prompt = "") {
    auto it = viewers.find(id);
    if (it == viewers.end() || !it->second.direct || !ep) return;
    Viewer& v = it->second;
    if (!prompt.empty()) {
      if (v.controlPrompt != prompt) return; // stale dialog, possibly from an earlier connection
      v.controlPrompt.clear();
      if (nowMs() >= v.controlUntil) return controlReply(v, false, "timeout");
      if (allow) v.saidYes = true, tellPassage(v);
    } else if (!cfg.unattendedControl && allow) return;
    if (!allow) {
      v.saidYes = false;
      tellPassage(v);
      if (controller == id) endControl("taken", true);
      else { v.controlPrompt.clear(); controlReply(v, false, "denied"); }
      return;
    }
    if (!controlSession(cfg.sessionType) || !v.deviceAuth || v.guest) return; // (watching sessions, guests: never)
    if (!cb.input) return controlReply(v, false, "unsupported");
    if (!cfg.viewingAllowed) return controlReply(v, false, "view");
    if (!cfg.controlAllowed) return controlReply(v, false, "disabled");
    if (const std::string why = inputBlockedWhy(); !why.empty()) return controlReply(v, false, why);
    if (controlLocked) return controlReply(v, false, "locked");
    if (!controller.empty() && controller != id) endControl("other", true);
    controller = id;
    startInput();
    inputLat.clear();
    inputProcUs.clear();
    inputRefused = 0;
    controlReply(v, true);
    tellControls(id);
    loop.cancel(inputTimer);
    inputTimer = loop.setTimer(50, [this] { inputRx.tick(nowMs(), inputSink()); }, true);
    emit(who(v, "control").set("on", true));
    tellComputer();
    emitViewers();
  }

  bool controlLocked = false; // the screen is locked: nobody controls (setControlLocked)

  void setControlLocked(bool locked) {
    if (locked == controlLocked) return;
    controlLocked = locked;
    if (locked) {
      if (mode == "host") closePairing("locked");
      denyControl("locked");
    }
    tellComputer();
    emit(Json::object().set("type", "control-locked").set("locked", locked));
  }

  /** Nobody controls this computer from now on, for this reason: who does, and who is waiting for the owner's yes. */
  void denyControl(const char* why) {
    for (auto& kv : viewers) {
      Viewer& v = kv.second;
      if (v.controlPrompt.empty()) continue;
      endPrompt(v);
      controlReply(v, false, why);
    }
    endControl(why, true);
  }

  void setControlAllowed(bool on) {
    if (on == cfg.controlAllowed) return;
    cfg.controlAllowed = on;
    if (!on) denyControl("disabled");
    for (const auto& kv : viewers) tellPassage(kv.second);
  }

  /** Whether the picture and the sound go out now. */
  bool shown() const { return live && cfg.viewingAllowed; }
  void tellLive() { send(Json::object().set("t", "state").set("live", shown())); }
  /** … and that it is its owner's doing, to one that is connected (again and again: a control message may get lost; an app
   *  from before this says that the sharing is paused). */
  void tellShown(const Viewer& v) {
    if (ep && v.direct && v.state == "connected") ep->sendControl(v.id, Json::object().set("view", cfg.viewingAllowed));
  }
  void setViewingAllowed(bool on) {
    if (on == cfg.viewingAllowed) return;
    cfg.viewingAllowed = on;
    if (!on) denyControl("view");
    for (const auto& kv : viewers) tellShown(kv.second), tellPassage(kv.second);
    tellLive();
    updateStreaming();
  }

  void setOwnDevices(bool on) {
    if (on == cfg.ownDevices) return;
    cfg.ownDevices = on;
    checkOwnDevices();
    tellComputer();
  }

  void setNeeds(const std::string& what) {
    needs = what;
    tellComputer();
  }

  /** This computer's own part of the way of the input (arrival at the socket → applied), in microseconds. */
  Json inputProcSummary() const {
    std::vector<double> l = inputProcUs;
    std::sort(l.begin(), l.end());
    auto at = [&](double q) { return std::round(l[std::min(l.size() - 1, size_t(q * double(l.size())))] * 10) / 10; };
    return Json::object().set("p50", at(0.5)).set("p99", at(0.99)).set("max", std::round(l.back() * 10) / 10).set("n", double(l.size()));
  }

  void endControl(const std::string& why, bool tell) {
    if (controller.empty()) return;
    const std::string id = controller;
    inputRx.releaseAll(inputSink()); // nothing stays pressed on this computer
    repeater.stop();
    armRepeat();
    controller.clear();
    tellControls(id);
    loop.cancel(inputTimer);
    inputTimer = 0;
    if (tell && viewers.count(id)) controlReply(viewers.at(id), false, why);
    Json e = Json::object();
    e.set("type", "control").set("id", id).set("on", false).set("why", why);
    if (!inputProcUs.empty()) e.set("inputProcUs", inputProcSummary()); // (what that control measured here)
    emit(e);
    tellComputer();
  }

  // viewer
  void setControlState(const std::string& state, const std::string& why = "") {
    if (state == controlState && why.empty()) return;
    controlState = state;
    Json e = Json::object();
    e.set("type", "control").set("state", state);
    if (!why.empty()) e.set("why", why);
    if (state == "granted") e.set("pads", hostPads).set("text", hostText).set("screens", hostScreens).set("screen", hostScreen).set("os", hostOs); // (pads 0: game controllers do not go there – the app says so)
    emit(e);
    setGate();
    tellDriving();
  }

  /* ---- what is pressed here, and one clipboard for the two (key_gate.h, clip.h) */
  bool oneClipboard() const { return viewKind == SessionType::RemoteDesktop && passages.count("host") != 0; }
  void setGate() {
    if (controlState != "granted") gate.reset();
    gate.set(kDeviceOs, hostOs, cfg.ownShortcuts && viewKind == SessionType::RemoteDesktop, controlState == "granted" && oneClipboard());
    armGate();
  }
  void armGate() {
    loop.cancel(gateTimer);
    const double ms = gate.wait(nowMs());
    gateTimer = ms < 0 ? 0 : loop.setTimer(ms, [this] {
      gate.tick(nowMs());
      armGate();
    });
  }
  void pressed(const input::Event* e, size_t n) {
    if (controlState != "granted") return sendInputNow(e, n);
    gate.on(e, n, nowMs());
    armGate();
  }
  void tellPaste(const char* state, const std::string& why = "") {
    Json e = Json::object().set("type", "paste").set("state", state);
    if (!why.empty()) e.set("why", why);
    emit(e);
  }
  void askPaste(uint32_t p, bool plain) {
    auto h = passages.find("host");
    if (h != passages.end()) return cfg.exchange->paste(h->second.channel, p, plain);
    loop.post([this, p] { pasteMay(p, true, ""); }); // (gone just now)
  }
  void pasteMay(uint32_t p, bool go, const std::string& why) {
    if (!gate.waitsFor(p)) return;
    const bool made = gate.pasted(p, go, nowMs());
    armGate();
    if (made) tellPaste("made");
    else if (!go && why != "again" && why != "files") tellPaste("no", why); // (files: they are copied, the exchange tells of it)
  }
  void pasteOver(uint32_t p, const char* why) {
    auto h = passages.find("host");
    if (h != passages.end()) cfg.exchange->pasteOver(h->second.channel, p);
    if (*why) tellPaste("no", why);
  }
  void paste(bool plain) {
    if (controlState != "granted") return;
    if (!gate.paste(plain, nowMs())) tellPaste("no", "off");
    armGate();
  }
  void tellDriving() {
    auto h = passages.find("host");
    if (h == passages.end()) return;
    const bool now = drives && controlState == "granted" && oneClipboard();
    if (now == h->second.driven) return;
    h->second.driven = now;
    cfg.exchange->driving(h->second.channel, now);
  }
  // sharer: this one has the keyboard and the mouse now, or no longer
  void tellControls(const std::string& id) {
    auto p = passages.find(id);
    if (p != passages.end()) cfg.exchange->controls(p->second.channel, controller == id && cfg.sessionType == SessionType::RemoteDesktop);
  }

  void stopAsking() {
    loop.cancel(askTimer);
    loop.cancel(answerTimer);
    askTimer = answerTimer = 0;
  }
  void sendControlRequest(bool want) {
    if (ep && view) ep->sendControl("host", Json::object().set("want", want).set("request", requestNumber));
  }
  void controlTimedOut() {
    stopAsking();
    wantControl = false;
    sendControlRequest(false);
    setControlState("off", "timeout");
  }
  void askControl() {
    if (!ep || !view || view->state != "connected" || !wantControl || askTimer || answerTimer) return;
    ++requestNumber;
    sendControlRequest(true);
    askTimer = loop.setTimer(400, [this, retries = 0, pendingTicks = 0]() mutable {
      if (controlState != "asked" || !wantControl || !ep || !view || view->state != "connected") return stopAsking();
      // The final decision can also be lost. Once acknowledged, check the
      // same request less often, without extending the owner's deadline.
      if (answerTimer) {
        if (++pendingTicks % 6 != 0 || retries >= 25) return;
      } else if (retries >= 25) return controlTimedOut();
      ++retries;
      sendControlRequest(true);
    }, true);
  }

  void requestControl(bool want) {
    wantControl = want;
    if (!want) {
      gate.reset();
      if (controlState == "granted" && held.any()) { // let go of what we hold, there first
        held.clear();
        sendHeld();
      }
      stopAsking();
      sendControlRequest(false);
      loop.cancel(heldTimer);
      heldTimer = 0;
      setControlState("off");
      return;
    }
    if (!controlSession(viewKind)) {
      if (cfg.followRoomKind && !everJoined) return setControlState("asked"); // (the room's kind decides, when we are in)
      wantControl = false;
      return setControlState("denied", "session");
    }
    setControlState("asked");
    askControl();
  }

  /** Another of the sharer's screens, please: asked until it is there. */
  void chooseScreen(int n) {
    loop.cancel(screenTimer);
    screenTimer = 0;
    if (controlState != "granted" || n < 0 || n >= hostScreens || n == hostScreen) return;
    screenWanted = n;
    screenAwaited = false;
    noPressUntil = nowMs() + kScreenChangeMs;
    auto ask = [this] { if (ep && view) ep->sendControl("host", Json::object().set("screen", screenWanted)); };
    ask();
    screenTimer = loop.setTimer(400, [this, ask, tries = 0]() mutable {
      if (hostScreen == screenWanted || controlState != "granted" || ++tries > 20) {
        loop.cancel(screenTimer);
        screenTimer = 0;
        return;
      }
      ask();
    }, true);
  }

  /** Its owner lets us see it, or no longer: what was seen last goes too. */
  void onShown(bool yes) {
    if (!view || yes == view->allowed) return;
    view->allowed = yes;
    if (!yes) view->picture = false;
    viewState(yes && viewLive ? loadingText() : pausedText());
  }
  std::string loadingText() const { return cfg.quiet ? "Kapcsolódás a géphez…" : "Kép betöltése…"; }
  std::string pausedText() const {
    return view && !view->allowed ? "A gép tulajdonosa most nem engedi a képernyő nézését. Ha engedi, itt lesz a kép." : "A megosztás szünetel. Amint folytatódik, itt lesz a kép.";
  }

  void onViewControl(const Json& c) {
    if (c["sound"].isObject()) return onHostSound(sound::sourceFrom(c["sound"]));
    if (c["files"].isObject()) return onPassage(c["files"]["v"].num(0) >= 1, true);
    if (c["view"].isBool()) return onShown(c["view"].b());
    if (c["typed"].isNumber()) return emit(Json::object().set("type", "typed").set("pieces", c["typed"].num()));
    if (c["screens"].isNumber()) {
      const int before = hostScreen;
      hostScreens = std::clamp(int(c["screens"].num(1)), 1, 16);
      hostScreen = std::clamp(int(c["screen"].num(0)), 0, hostScreens - 1);
      if (!c.has("granted")) {
        if (hostScreen != before) {
          screenAwaited = true;
          noPressUntil = nowMs() + kScreenChangeMs;
        }
        if (controlState == "granted") emit(Json::object().set("type", "screens").set("screens", hostScreens).set("screen", hostScreen));
        return;
      }
    } else if (c["granted"].b(false)) hostScreens = 1, hostScreen = 0;
    if (c.has("request") && c["request"].num() != requestNumber) return;
    if (c["pending"].b() && askTimer) {
      if (!answerTimer) answerTimer = loop.setTimer(kControlAnswerMs, [this] { controlTimedOut(); });
      return;
    }
    if (!c.has("granted")) return;
    stopAsking();
    if (c["granted"].b(false)) {
      if (!wantControl) return sendControlRequest(false);
      if (controlState == "granted") return;
      inputTx.reset();
      held.clear();
      loop.cancel(heldTimer);
      // what we hold, every kStateEveryMs: the sharer lets go of what we no longer hold (and knows we are here)
      hostPads = std::clamp(int(c["pads"].num(0)), 0, input::kMaxPads); // (its virtual game controllers: none – none sent)
      hostText = c["text"].b(false);
      hostOs = c["os"].str("");
      padsDropped = 0;
      heldTimer = loop.setTimer(input::kStateEveryMs, [this] { sendHeld(); }, true);
      setControlState("granted");
    } else {
      loop.cancel(heldTimer);
      heldTimer = 0;
      held.clear();
      wantControl = false;
      setControlState(c["why"].str("") == "denied" ? "denied" : "off", c["why"].str(""));
    }
  }

  /** What we hold now (keys, buttons) and each controller's state: the sharer puts right what was lost. */
  void sendHeld() {
    std::vector<input::Event> all{held.state()};
    for (const input::Event& p : held.pads()) all.push_back(p);
    sendInputNow(all.data(), all.size());
  }

  void sendInputNow(const input::Event* e, size_t n) {
    if (!ep || !view || (!cfg.testInputWithoutControl && (controlState != "granted" || !view->deviceAuth))) return;
    // a controller only to a sharer that has as many virtual ones (an older one would take the whole packet as bad)
    std::vector<input::Event> kept;
    kept.reserve(n);
    for (size_t i = 0; i < n; ++i) {
      if (e[i].type == input::kPad && e[i].a >= hostPads) { ++padsDropped; continue; }
      if (e[i].type == input::kText && !hostText) continue;
      if (((e[i].type == input::kButton && e[i].b) || e[i].type == input::kWheel) && nowMs() < noPressUntil) continue;
      held.note(e[i]);
      kept.push_back(e[i]);
    }
    if (kept.empty()) return;
    const double off = offset.load();
    // (the sharer's clock when known: its one-way estimate of the input's time on the way)
    auto packet = inputTx.packet(kept.data(), kept.size(), std::isnan(off) ? NAN : nowMs() + off);
    ep->sendInput("host", packet.data(), packet.size());
  }

  /* ------------------------------------------------ files, beside the session (exchange.h) */

  struct Passage {
    int channel = 0;
    uint64_t written = 0; // (into both of its streams, the records' lengths and all)
    bool driven = false;  // (viewer: the exchange was told that what is pressed goes there)
  };
  std::map<std::string, Passage> passages; // by the other end's id here
  int passageTimer = 0;

  Passage* passage(const std::string& id, int channel) {
    auto p = passages.find(id);
    return p == passages.end() || p->second.channel != channel || !ep ? nullptr : &p->second;
  }

  void openPassage(const std::string& id, bool keeper, const std::string& peer, const std::string& name, bool allowed, bool control) {
    if (passages.count(id) || !ep || !ep->openBulk(id)) return;
    files::Wire::Out port; // (called on the exchange's thread)
    port.write = [this, id](int channel, Bulk::Stream stream, Bytes record) {
      loop.post([this, id, channel, stream, record = std::move(record)]() mutable {
        const size_t n = record.size() + 4;
        Passage* p = passage(id, channel);
        if (p && ep->writeBulk(id, stream, std::move(record))) p->written += n;
      });
    };
    port.askRoom = [this, id](int channel, size_t below) {
      loop.post([this, id, channel, below] { if (passage(id, channel)) ep->askBulkRoom(id, below); });
    };
    port.release = [this, id](int channel, size_t n) {
      loop.post([this, id, channel, n] { if (passage(id, channel)) ep->releaseBulk(id, n); });
    };
    port.pasted = [this, id](int channel, uint32_t p, bool go, const std::string& why) {
      loop.post([this, id, channel, p, go, why] { if (passage(id, channel)) pasteMay(p, go, why); });
    };
    passages[id].channel = cfg.exchange->open(std::move(port), keeper, peer, name, allowed, control);
    if (keeper) return tellControls(id);
    setGate();
    tellDriving();
    if (view && view->picture) tellPicture();
  }
  void tellPicture() { // (viewer: a computer that was started again is back when it can be seen)
    auto p = passages.find("host");
    if (p != passages.end()) cfg.exchange->picture(p->second.channel);
  }

  void closePassage(const std::string& id) {
    auto p = passages.find(id);
    if (p == passages.end()) return;
    const int channel = p->second.channel;
    passages.erase(p);
    cfg.exchange->close(channel);
    if (ep) ep->closeBulk(id);
    if (mode != "host") setGate();
  }

  void passageEvents(DirectEndpoint::Events& ev) {
    if (!cfg.exchange) return;
    ev.bulk = [this](const std::string& id, Bulk::Stream stream, Bytes record) {
      auto p = passages.find(id);
      if (p != passages.end()) cfg.exchange->record(p->second.channel, stream, std::move(record));
    };
    ev.bulkRoom = [this](const std::string& id) {
      auto p = passages.find(id);
      if (p != passages.end()) cfg.exchange->room(p->second.channel, p->second.written - ep->bulkWaiting(id));
    };
    ev.bulkBroken = [this](const std::string& id) { closePassage(id); };
  }

  // sharer: the device's app asks whether this one can; the channel is open here before it hears so
  void onPassageAsked(Viewer& v) {
    if (cfg.noPassages) return;
    if (cfg.exchange && controlSession(cfg.sessionType) && v.deviceAuth && !v.guest) openPassage(v.id, true, v.devicePub, v.deviceName, passageAllowed(v), controlGiven());
    ep->sendControl(v.id, Json::object().set("files", Json::object().set("v", passages.count(v.id) ? 1 : 0)));
  }
  bool passageAllowed(const Viewer& v) const { return cfg.unattendedControl || v.saidYes; }
  bool controlGiven() const { return cfg.controlAllowed && cfg.viewingAllowed; } // (its owner's switches: the devices may control it)
  void tellPassage(const Viewer& v) {
    auto p = passages.find(v.id);
    if (p != passages.end()) cfg.exchange->allowed(p->second.channel, passageAllowed(v), controlGiven());
  }

  // viewer: asks until it hears (a CTRL packet may be lost); an app from before this never answers
  void askPassage() {
    loop.cancel(passageTimer);
    passageTimer = 0;
    if (!cfg.exchange || !view || !view->deviceAuth) return;
    emit(Json::object().set("type", "files-with").set("host", view->hostDev));
    auto ask = [this] { if (ep && view) ep->sendControl("host", Json::object().set("files", 1)); };
    ask();
    passageTimer = loop.setTimer(500, [this, ask, tries = 0]() mutable {
      if (++tries <= 20) return ask();
      onPassage(false, false);
    }, true);
  }
  void onPassage(bool yes, bool answered) {
    if (!passageTimer || !view) return;
    loop.cancel(passageTimer);
    passageTimer = 0;
    if (yes) openPassage("host", false, view->hostDev, "", true, true);
    else cfg.exchange->noPassage(view->hostDev, !answered);
  }

  /* ------------------------------------------------ sharer */

  void ensureEndpoint(DirectEndpoint::Role role) {
    if (ep && ep->role() == role) return;
    if (ep) ep->close();
    DirectEndpoint::Events ev;
    if (role == DirectEndpoint::Role::Host) {
      ev.state = [this](const std::string& id, const Json& info) { onHostDirectState(id, info); };
      ev.report = [this](const std::string& id, const Json& r) { onHostReport(id, r); };
      ev.keyframe = [this](const std::string&) { encoderKeyframe(); };
      ev.input = [this](const std::string& id, const uint8_t* b, size_t n, double t) { onInput(id, b, n, t); };
      ev.control = [this](const std::string& id, const Json& c) { onHostControl(id, c); };
    } else {
      ev.control = [this](const std::string&, const Json& c) { onViewControl(c); };
      ev.state = [this](const std::string&, const Json& info) { onViewDirectState(info); };
      ev.clock = [this](const std::string&, double rtt, double off) {
        offset = off;
        if (view) view->rtt = rtt;
      };
      ev.stats = [this](const std::string&, const Json& r) { if (view) view->report = r; };
      ev.media = [this](const MediaMeta& m, const uint8_t* d, size_t n) { onViewMedia(m, d, n); };
    }
    passageEvents(ev);
    ev.log = [](const std::string&) {};
    ep.reset(new DirectEndpoint(loop, role, serverHost, tcpUrl, cfg.webSocket, ev));
    ep->forceRelay = cfg.forceRelay;
    ep->forceTurn = cfg.forceTurn;
    ep->forceTcp = cfg.forceTcp;
    ep->preferChaCha = cfg.preferChaCha;
    ep->directOnly = cfg.directOnly;
    ep->onlyAead = cfg.onlyAead;
    ep->noAcks = cfg.noAcks;
    if (!ep->open()) status("A közvetlen átvitel nem indult el (UDP).", "error");
  }

  void startHost(const std::string& pw, const std::string& resumeCode, const std::string& resumeToken) {
    if (mode == "viewer") stopView();
    if (mode == "host") closePairing();
    mode = "host";
    password = pw;
    roomKey.clear();
    if (!resumeCode.empty() && !resumeToken.empty()) { // (the server gives it back with the token, no password needed)
      code = resumeCode;
      // the token as the app keeps it: the server's, then the room's own key ("<token>.<key>")
      size_t dot = resumeToken.find('.');
      token = resumeToken.substr(0, dot);
      roomKey = roomkey::fromRoom(resumeToken);
    }
    if (roomKey.size() != 16) { // a new room (or one kept by an older version: its old links work on, unchecked)
      roomKey.resize(16);
      randomBytes(roomKey.data(), 16);
    }
    hostPending = true;
    ensureEndpoint(DirectEndpoint::Role::Host);
    loop.cancel(hostTimer);
    hostTimer = loop.setTimer(12000, [this] { if (hostPending) hostFailed("timeout"); });
    status("Kapcsolódás a szerverhez…");
    if (wsOpen) sendHost();
    else openSignal();
    if (!statsTimer) statsTimer = loop.setTimer(1000, [this] { hostStatsTick(); }, true);
  }

  void sendHost() {
    if (accountAwait) { // (the account answers first: the room is then the account's)
      roomHeld = true;
      return;
    }
    roomAwait = true;
    Json m = Json::object();
    m.set("t", "host").set("kind", sessionTypeName(cfg.sessionType));
    if (!password.empty()) m.set("password", password); // (the sharing password from before the accounts; else the sign-in counts)
    if (!myName.empty()) m.set("name", myName);
    if (!code.empty() && !token.empty()) m.set("resume", Json::object().set("code", code).set("token", token));
    if (roomOptions) m.set("permanent", permanent).set("access", access);
    send(m);
  }

  void hostFailed(const std::string& why) {
    hostPending = false;
    loop.cancel(hostTimer);
    Json e = Json::object();
    e.set("type", "host-error").set("code", why);
    emit(e);
    if (code.empty()) {
      mode.clear();
      closeUnlessSignedIn();
    }
  }

  void onHostMessage(const std::string& t, const Json& msg) {
    if (t == "hosted") applyHosted(msg);
    else if (t == "error" && hostPending) hostFailed(msg["code"].str("error"));
    else if (t == "error" && msg["code"].str() == "storage")
      status("A szerver nem tudta menteni a szoba beállításait. A korábbi beállítások maradtak érvényben. Ellenőrizd a szerver adattárát.", "warn");
    else if (t == "viewer") {
      ensureViewer(msg["id"].str(), msg["caps"], msg["name"].str());
      markGuest(msg);
    }
    else if (t == "invite") emitInvite(msg);
    else if (t == "invites") emitInvites(msg["list"], msg["only"].b(false));
    else if (t == "error" && (msg["code"].str() == "invite-bad" || msg["code"].str() == "invite-limit" || msg["code"].str() == "kind"))
      emit(Json::object().set("type", "invite-error").set("code", msg["code"].str()));
    else if (t == "viewer-name") renameViewer(msg["id"].str(), msg["name"].str());
    else if (t == "viewer-left") dropViewer(msg["id"].str());
    else if (t == "signal") onViewerSignal(msg["from"].str(), msg["data"]);
    else if (t == "direct") onDirectSession(msg);
    else if (t == "count") emitViewers(int(msg["n"].num()));
    else if (t == "dismiss-ok") dismissed(true);
    else if (t == "replaced" || t == "closed") { // (closed: its account gave the room up, with its code and invitations)
      const std::string why = t == "closed" ? msg["reason"].str("closed") : t;
      clearHost();
      status(why == "replaced" ? "A szobát egy másik ablak vette át." : "Ezt a szobát törölték, a megosztás véget ért.", "warn");
      Json e = Json::object();
      e.set("type", "closed").set("reason", why);
      emit(e);
      mode.clear();
      closeUnlessSignedIn();
    }
  }

  void applyHosted(const Json& res) {
    bool changed = !code.empty() && res["code"].str() != code;
    hostPending = false;
    loop.cancel(hostTimer);
    code = res["code"].str();
    token = res["token"].str();
    iceServers = res["iceServers"];
    serverDirect = res["direct"].b(false);
    serverHevc = false;
    for (const Json& c : res["codecs"].items()) serverHevc |= c.isString() && c.str() == "HEVC";
    Json e = Json::object();
    std::string key = roomkey::base32(roomKey);
    e.set("type", "hosted").set("code", code).set("link", site + "#" + code + "." + key).set("changed", changed).set("token", token + "." + key);
    e.set("permanent", res["permanent"].b(false)).set("access", res["access"].b(false));
    emit(e);
    status("Kapcsolódva. A nézők a linkkel vagy a kóddal csatlakozhatnak.", "ok");
    tellLive();
    std::map<std::string, bool> present;
    for (const Json& v : res["viewers"].items()) present[v["id"].str()] = true;
    std::vector<std::string> gone;
    for (auto& kv : viewers) if (!present.count(kv.first)) gone.push_back(kv.first);
    for (auto& id : gone) dropViewer(id);
    for (const Json& v : res["viewers"].items()) {
      ensureViewer(v["id"].str(), v["caps"], v["name"].str());
      markGuest(v);
    }
    chatJoined("host", res);
    emitInvites(res["invites"], res["inviteOnly"].b(false));
  }

  /* ------------------------------------------------ temporary invitations (sharer) */

  // A guest only watches: it gets no remote control and no pairing here (the server lets guests into watching
  // rooms only; this is the sharer's own check besides).
  void markGuest(const Json& v) {
    auto it = viewers.find(v["id"].str());
    if (it == viewers.end() || !v["guest"].b(false)) return;
    it->second.guest = true;
    cancelPairRequest(it->second);
    endPrompt(it->second);
    it->second.invite = v["invite"].str();
    if (controller == it->second.id) endControl("taken", true);
    emitViewers();
  }

  static Json inviteJson(const Json& i) {
    Json o = Json::object();
    o.set("id", i["id"].str()).set("expires", i["expires"].num()).set("uses", i["uses"]).set("viewers", i["viewers"].num())
        .set("access", i["access"].b(false)).set("label", i["label"].str()).set("watching", i["watching"].num())
        .set("admitted", i["admitted"].num()).set("session", i["session"].b(false)).set("numeric", i["numeric"].b(false))
        .set("short", i["short"].b(false));
    return o;
  }

  void emitInvite(const Json& msg) {
    Json e = inviteJson(msg);
    // the link: the room's code and key, and the invitation's token (shown once – the server keeps only its hash)
    e.set("type", "invite").set("link", site + "#" + code + "." + roomkey::base32(roomKey) + "~" + msg["token"].str());
    // its numeric access code, drawn by the server (shown once too): the guest types it
    if (msg["code"].isString()) e.set("code", msg["code"].str());
    if (msg["pass"].isString()) e.set("pass", msg["pass"].str()); // (its own code, and once too)
    emit(e);
  }

  void emitInvites(const Json& list, bool only) {
    Json out = Json::array();
    for (const Json& i : list.items()) out.push(inviteJson(i));
    emit(Json::object().set("type", "invites").set("list", out).set("only", only));
  }

  void createInvite(int ttlSec, int uses, int viewersMax, const std::string& pw, const std::string& label, bool numeric, bool shortCode) {
    if (mode != "host" || code.empty()) return emit(Json::object().set("type", "invite-error").set("code", "not-hosting"));
    if (controlSession(cfg.sessionType)) return emit(Json::object().set("type", "invite-error").set("code", "kind"));
    Json m = Json::object();
    m.set("t", "invite").set("ttl", ttlSec).set("uses", uses).set("viewers", viewersMax);
    if (numeric) m.set("numeric", true);
    else if (!pw.empty()) m.set("access", pw);
    if (!label.empty()) m.set("label", label);
    if (shortCode) m.set("short", true);
    send(m);
  }

  /** Everyone watching is sent out (a pause leaves them in): they see no more of this room by themselves. */
  void dismissViewers() {
    if (mode != "host" || code.empty() || !wsOpen) return dismissed(false);
    if (dismissTimer) return;
    dismissTimer = loop.setTimer(6000, [this] { dismissed(false); }); // (an older server does not know it: it says nothing)
    send(Json::object().set("t", "dismiss").set("ack", true));
  }
  void dismissed(bool ok) {
    loop.cancel(dismissTimer);
    dismissTimer = 0;
    emit(Json::object().set("type", "dismissed").set("ok", ok));
  }

  void renameViewer(const std::string& id, const std::string& name) {
    auto it = viewers.find(id);
    if (it == viewers.end() || name.empty()) return;
    it->second.name = name;
    emitViewers();
  }

  void ensureViewer(const std::string& id, const Json& caps, const std::string& name = "") {
    if (id.empty()) return;
    auto it = viewers.find(id);
    if (it != viewers.end() && !name.empty()) it->second.name = name;
    if (pendingPair(id) != pairRequests.end()) return;
    if (it != viewers.end() && it->second.direct && it->second.state != "failed" && it->second.state != "lost" && it->second.state != "closed") return;
    if (it == viewers.end()) {
      Viewer v;
      v.id = id;
      v.n = ++seq;
      v.caps = caps;
      v.name = name;
      it = viewers.emplace(id, v).first;
    }
    Viewer& v = it->second;
    // the session in the picture's format – or, when the viewer (or the server) cannot take it, the reason:
    // never the other format instead
    const std::string want = hostProfile();
    const bool serverKnows = serverDirect && (lossless || serverHevc);
    if (!serverKnows || !v.caps["direct"].b(false) || !viewerPlays(v.caps, want)) {
      // (no direct mode there: only WebRTC – this app has none)
      v.unsupported = true;
      v.why = !serverKnows ? "server" : !v.caps["direct"].b(false) ? "viewer-browser" : lossless ? "profile" : "hevc";
      Json data = Json::object();
      data.set("type", "unsupported").set("why", v.why);
      send(Json::object().set("t", "signal").set("to", id).set("data", data));
    } else {
      startDirectViewer(v);
    }
    emitViewers();
  }

  void dropViewer(const std::string& id) {
    auto it = viewers.find(id);
    if (it == viewers.end()) return;
    loop.cancel(it->second.retryTimer);
    stopDirectViewer(it->second);
    viewers.erase(id);
    updateStreaming();
    emitViewers();
  }

  void startDirectViewer(Viewer& v) {
    loop.cancel(v.retryTimer);
    stopDirectViewer(v);
    v.session = randomHex(8);
    v.createdAt = nowMs();
    v.direct = true;
    v.state = "starting";
    v.path.clear();
    v.rtt = NAN;
    v.minRtt = INFINITY;
    v.capKbps = 0;
    v.report = Json();
    v.profile = profileFor(v);
    send(Json::object().set("t", "direct").set("profile", v.profile).set("session", v.session).set("to", v.id));
    std::string id = v.id;
    // no direct picture in time: try again
    v.directTimer = loop.setTimer(12000, [this, id] {
      auto it = viewers.find(id);
      if (it != viewers.end() && it->second.direct && it->second.state != "connected") directFailed(it->second, "timeout");
    });
  }

  void stopDirectViewer(Viewer& v) {
    loop.cancel(v.directTimer);
    cancelPairRequest(v);
    endPrompt(v);
    v.controlRequest = 0;
    if (controller == v.id) endControl("gone", false);
    if (!v.direct) return;
    v.direct = false;
    v.saidYes = false;
    closePassage(v.id);
    if (ep) ep->removePeer(v.id);
    updateStreaming();
  }

  void directFailed(Viewer& v, const std::string& why) {
    stopDirectViewer(v);
    v.why = why;
    if (why == "profile" || why == "hevc" || why == "device") {
      loop.cancel(v.retryTimer);
      v.unsupported = true;
      emitViewers();
      return;
    }
    v.retries++;
    loop.cancel(v.retryTimer);
    std::string id = v.id;
    v.retryTimer = loop.setTimer(std::min(15000.0, 1500.0 * v.retries), [this, id] {
      auto it = viewers.find(id);
      if (it != viewers.end() && !it->second.direct) startDirectViewer(it->second);
    });
    emitViewers();
  }

  void onDirectSession(const Json& msg) {
    std::string id = msg["viewer"].str();
    auto it = viewers.find(id);
    if (it == viewers.end() || !it->second.direct || it->second.state != "starting" || !ep) return;
    std::string session = it->second.session;
    PeerInfo info;
    info.session = uint32_t(msg["session"].num());
    info.secret = msg["secret"].str();
    info.port = uint16_t(msg["port"].num());
    info.turn = turnInfo(iceServers);
    uint32_t udp = info.session;
    ep->addPeer(id, info, [this, id, session, udp](bool ok, Offer offer) {
      auto vi = viewers.find(id);
      if (vi == viewers.end() || vi->second.session != session || !vi->second.direct) return;
      if (!ok) return directFailed(vi->second, "unavailable");
      vi->second.state = "connecting";
      ep->setAudio(id, vi->second.profile == kHevcOpusProfile); // (this viewer's sound: Opus or FLAC, never the other)
      Json data = offer.toJson();
      const std::string& profile = vi->second.profile;
      data.set("type", "direct-offer").set("session", session).set("udp", double(udp)).set("codec", codecOf(profile)).set("profile", profile);
      data.set("proof", roomkey::proof(roomKey, "host", session, offer.pub)); // (it holds the room's key)
      vi->second.offerPub = offer.pub;
      data.set("kind", sessionTypeName(cfg.sessionType));
      if (cfg.sessionType == SessionType::LocalGaming) data.set("localGaming", true);
      if (cfg.device) data.set("device", device::pubOf(cfg.device->key)); // (which computer this is)
      send(Json::object().set("t", "signal").set("to", id).set("data", data));
      emitViewers();
    });
  }

  void onViewerSignal(const std::string& from, const Json& data) {
    auto it = viewers.find(from);
    if (it == viewers.end() || !data.isObject()) return;
    Viewer& v = it->second;
    const std::string& type = data["type"].str();
    if (type == "recall") {
      if (pendingPair(v.id) != pairRequests.end()) return;
      if (v.why == "device" && controlSession(cfg.sessionType)) { v.unsupported = false; v.why.clear(); loop.cancel(v.retryTimer); return startDirectViewer(v); }
      if (!v.unsupported && nowMs() - v.createdAt > 3000) startDirectViewer(v);
      return;
    }
    if (data["session"].str() != v.session) return;
    if (type == "direct-answer" && v.direct && v.state == "connecting") {
      if (!strictMedia(data, v.profile)) return directFailed(v, "profile");
      // a viewer with the link proves it holds the room's key – then the key is in the keys too; a wrong
      // proof is someone in between. (Without one: a viewer that typed only the code – unchecked.)
      Bytes psk;
      if (data["proof"].isString()) {
        if (!e2eProofOk(roomKey, "viewer", v.session, data["pub"].str(), data["proof"])) return directFailed(v, "insecure");
        psk = roomKey;
      }
      v.verified = !psk.empty();
      v.deviceAuth = false;
      if (controlSession(cfg.sessionType)) {
        // remote desktop / gaming: only a paired device – or, where the owner chose so, an approved one of the
        // account –, which proves its key now; and both put the two device keys' secret in this connection's keys.
        // Anyone else (a guest's code or link) gets nothing at all.
        const std::string dpub = data["device"].str("");
        const std::optional<std::string> name = letsIn(dpub, v.ownDevice);
        uint8_t secret[32];
        if (!name || !device::shared(cfg.device->key, dpub, secret) ||
            !device::equal(device::proof(secret, "viewer", v.session, data["pub"].str()), data["deviceProof"].str("")))
          return refuseDevice(v);
        psk = device::psk(secret, psk, v.session, v.offerPub, data["pub"].str());
        v.deviceAuth = true;
        v.devicePub = dpub;
        v.deviceName = *name;
      }
      v.quiet = v.deviceAuth && data["quiet"].b(false);
      ep->connectPeer(v.id, Offer::fromJson(data), psk);
      ep->setQuiet(v.id, v.quiet);
    } else if (type == "pair-request") {
      onPairRequest(v, data);
    } else if (type == "direct-fail") {
      std::string why = data["why"].str("failed");
      directFailed(v, kWhy.count(why) ? why : "failed");
    } else if (type == "stats") {
      v.remote = data;
    }
  }

  void onHostDirectState(const std::string& id, const Json& info) {
    auto it = viewers.find(id);
    if (it == viewers.end() || !it->second.direct) return;
    Viewer& v = it->second;
    const std::string& state = info["state"].str();
    // connected already: only the way it goes is another one (see DirectEndpoint::moved)
    const bool moved = v.state == "connected" && state == "connected";
    v.state = state;
    v.path = info["path"].str("");
    v.aead = info["aead"].str(v.aead);
    v.rtt = info["rtt"].num(NAN);
    if (state == "connected") {
      loop.cancel(v.directTimer);
      kbps = wanted(); // (a line from the internet: the internet's bitrate)
      applyBitrate(!moved);
      updateStreaming();
      // (a new way while the old one still worked: nothing is lost, the picture just goes on)
      if (!v.quiet && (!moved || info["gap"].b(false))) encoderKeyframe();
      if (!moved) tellSound(v);
      if (!moved && !cfg.viewingAllowed) tellShown(v);
    } else if (state == "failed") {
      const Json& d = info["diag"];
      bool nothing = d.isObject() && !d["server"].b() && !d["turn"].b() && !d["tcp"].b();
      // the viewer's object may go away in directFailed's callbacks: copy first
      directFailed(v, nothing ? "udp-blocked" : "udp");
      return;
    } else if (state == "lost" || state == "closed") {
      directFailed(v, "failed"); // the viewer's network changed or its app restarted: connect again
      return;
    }
    emitViewers();
  }

  void onHostReport(const std::string& id, const Json& r) {
    auto it = viewers.find(id);
    if (it == viewers.end() || !it->second.direct) return;
    Viewer& v = it->second;
    v.report = r;
    v.capKbps = r["capKbps"].num(0);
    if (r["rtt"].isNumber()) v.minRtt = std::min(v.minRtt, r["rtt"].num());
    if (r["fps"].num() > 0) {
      v.retries = 0;
      v.why.clear();
    }
    adaptBitrate();
  }

  /** The encoder's bitrate (kbit/s). H.265: what the picture needs for sharp text and clean motion –
   *  0.10 bit a pixel a frame (1080p60 ≈ 12.4 Mbit/s, 4K60 ≈ 50), at least 5 Mbit/s, at most 80 over the
   *  internet (120 above 90 FPS) and 200 on the local network. Lossless: the frames are as big as they are –
   *  this paces them (80 Mbit/s with a viewer on the internet, else 400). */
  double target() const {
    if (targetKbps > 0) return lossless ? targetKbps : std::min(targetKbps, 800000.0);
    bool internet = false, lan = false;
    for (auto& kv : viewers) {
      if (!kv.second.direct || kv.second.state != "connected") continue;
      (kv.second.path != "lan" ? internet : lan) = true;
    }
    if (lossless) return internet ? 80000 : 400000;
    int fps = encFps > 0 ? encFps : 60;
    double need = encW > 0 && encH > 0 ? double(encW) * encH * fps * 0.10 / 1000 : 20000;
    const double internetCap = fps > 90 ? 120000 : 80000;
    return std::clamp(need, 5000.0, lan && !internet ? 200000.0 : internetCap);
  }

  /** The bitrate: the target – but H.265 no more than the slowest viewer's line carries (its reports say what
   *  that is), so every viewer gets every frame at once: no queue on the way, no frame dropped for want of
   *  room. (The lossless format cannot be made smaller: a slow line misses frames.) */
  double wanted() const {
    double k = target();
    if (!lossless) {
      for (auto& kv : viewers) {
        const Viewer& v = kv.second;
        if (v.direct && v.state == "connected" && v.capKbps > 0 && !v.quiet) k = std::min(k, v.capKbps);
      }
    }
    return k;
  }
  void adaptBitrate() {
    if (kbps <= 0) return;
    kbps = wanted();
    applyBitrate(false);
  }

  void applyBitrate(bool force) {
    if (!ep || kbps <= 0) return;
    ep->setBitrate(kbps * 1000);
    if (force || std::fabs(kbps - sentKbps) > sentKbps * 0.05) {
      sentKbps = kbps;
      if (cb.bitrate) cb.bitrate(kbps * 1000);
    }
  }

  void encoderKeyframe() {
    // at most 4 keyframes a second (each is big); a request in between is served after
    if (keyTimer) return;
    double wait = std::max(0.0, lastKey + 250 - nowMs());
    keyTimer = loop.setTimer(wait, [this] {
      keyTimer = 0;
      lastKey = nowMs();
      if (cb.keyframe) cb.keyframe();
    });
  }

  /** Sharer: the picture's format switched – every viewer again, in the new one (or told why not). */
  void switchFormat(bool on) {
    if (cfg.hevcOnly && on) return;
    if (lossless == on) return;
    lossless = on;
    if (mode != "host") return;
    pairRequests.clear(); // all sessions below are being replaced
    withdrawPairRequest("gone");
    std::vector<std::string> ids;
    for (auto& kv : viewers) {
      Viewer& v = kv.second;
      loop.cancel(v.retryTimer);
      stopDirectViewer(v);
      v.unsupported = false;
      v.why.clear();
      v.retries = 0;
      ids.push_back(kv.first);
    }
    for (auto& id : ids) {
      auto it = viewers.find(id);
      if (it != viewers.end()) ensureViewer(id, it->second.caps);
    }
    if (kbps > 0) {
      kbps = wanted();
      applyBitrate(true);
    }
    emitViewers();
  }

  void updateStreaming() {
    bool any = false;
    int mask = 0;
    for (auto& kv : viewers)
      if (kv.second.direct && kv.second.state == "connected" && !kv.second.quiet) {
        any = true;
        mask |= kv.second.profile == kHevcOpusProfile ? kAudioOpus : kAudioFlac;
      }
    audioMask = mode == "host" && shown() ? mask : 0;
    bool on = mode == "host" && shown() && any;
    if (on == streaming) return;
    streaming = on;
    if (cb.streaming) cb.streaming(on);
    if (on) encoderKeyframe();
  }

  void hostStatsTick() {
    if (mode != "host") return;
    if (++hostTick % 2 == 0) {
      for (auto& kv : viewers) {
        Viewer& v = kv.second;
        if (!v.direct || v.state != "connected" || v.quiet) continue;
        Json data = Json::object();
        data.set("type", "stats").set("session", v.session).set("hw", cfg.hardware).set("encoder", Json(cfg.encoderName)).set("codec", codecOf(v.profile));
        data.set("encodeMs", std::isnan(encodeMs) ? Json() : Json(encodeMs));
        send(Json::object().set("t", "signal").set("to", v.id).set("data", data));
        tellSound(v);
        if (!cfg.viewingAllowed) tellShown(v);
      }
    }
    emitViewers();
  }

  void emitViewers(int count = -1) {
    Json list = Json::array();
    for (auto& kv : viewers) {
      Viewer& v = kv.second;
      Json o = Json::object();
      o.set("id", v.id).set("n", v.n).set("name", v.name);
      if (v.guest) o.set("guest", true).set("invite", v.invite);
      if (v.deviceAuth) o.set("device", v.deviceName).set("own", v.ownDevice);
      if (v.quiet) o.set("quiet", true); // (it does not see the screen)
      std::string state = v.unsupported ? "unsupported" : !v.direct ? "retrying" : v.state;
      o.set("state", state).set("path", v.path);
      if (v.direct && !v.profile.empty()) {
        // the sound it gets – shown, never switched silently: Opus (lossy, low delay) or lossless FLAC, and
        // why not Opus when the sharer wanted it
        o.set("audio", v.profile == kHevcOpusProfile ? "opus" : "flac");
        if (opusWanted() && v.profile != kHevcOpusProfile) o.set("audioWhy", "A néző alkalmazása nem ismeri az Opus hangot (frissítés kell) – veszteségmentes FLAC-ot kap.");
      }
      if (!v.aead.empty()) o.set("aead", v.aead);
      if (v.state == "connected") o.set("verified", v.verified); // (came with the link: the room's key checked)
      const Json& r = v.report;
      if (r.isObject() && v.state == "connected") {
        o.set("fps", r["fps"]).set("kbps", r["kbps"]).set("loss", r["loss"]);
        // its line (DirectEndpoint::adapt): the most the picture may take for it, how fast its packets go, the
        // time its frames waited in a queue
        if (v.capKbps > 0) o.set("capKbps", std::round(v.capKbps));
        if (r["paceMbps"].isNumber()) o.set("paceMbps", r["paceMbps"]);
        if (r["qd"].isNumber()) o.set("queueMs", r["qd"]);
      }
      o.set("droppedVideo", r["droppedVideo"].num() + double(captureSkips.load())).set("droppedAudio", r["droppedAudio"].num() + double(audioQueueSkips.load()));
      if (!std::isnan(v.rtt)) o.set("rtt", r["rtt"].isNumber() ? r["rtt"] : Json(v.rtt));
      if (v.remote["lat"].isNumber()) o.set("lat", v.remote["lat"]);
      if (!v.why.empty()) o.set("why", v.why).set("whyText", whyText(v.why));
      if (controller == v.id) {
        o.set("control", true);
        if (!inputLat.empty()) {
          std::vector<double> l = inputLat;
          std::sort(l.begin(), l.end());
          auto at = [&](double q) { return std::round(l[std::min(l.size() - 1, size_t(q * double(l.size())))] * 10) / 10; };
          o.set("inputMs", Json::object().set("p50", at(0.5)).set("p95", at(0.95)).set("p99", at(0.99)).set("n", double(l.size())).set("estimated", true));
        }
        if (!inputProcUs.empty()) o.set("inputProcUs", inputProcSummary());
        const auto& st = inputRx.stats();
        o.set("inputStats", Json::object().set("events", double(st.events)).set("recovered", double(st.recovered)).set("lost", double(st.lostBlocks)).set("duplicates", double(st.duplicates)).set("refused", double(inputRefused)));
      }
      list.push(o);
    }
    Json e = Json::object();
    e.set("type", "viewers").set("list", list).set("width", encW).set("height", encH).set("lossless", lossless);
    if (count >= 0) e.set("count", count);
    emit(e);
  }

  void clearHost() {
    closePairing();
    if (!controller.empty()) endControl("stopped", true);
    captureSkips = 0;
    audioQueueSkips = 0;
    std::vector<std::string> ids;
    for (auto& kv : viewers) ids.push_back(kv.first);
    for (auto& id : ids) dropViewer(id);
    loop.cancel(statsTimer);
    statsTimer = 0;
    loop.cancel(dismissTimer);
    dismissTimer = 0;
    loop.cancel(hostTimer);
    loop.cancel(keyTimer);
    keyTimer = 0;
    code.clear();
    token.clear();
    hostPending = false;
    kbps = 0;
    sentKbps = 0;
    if (streaming) {
      streaming = false;
      if (cb.streaming) cb.streaming(false);
    }
  }

  /* ------------------------------------------------ viewer */

  void startView(const std::string& c) {
    if (mode == "host") {
      send(Json::object().set("t", "close"));
      clearHost();
    }
    clearPairRequest();
    pairedHost.clear();
    deviceRefused = false;
    mode = "viewer";
    everJoined = false;
    roomEpoch.reset();
    // "code.key" from the link: the code goes to the server, the key never
    viewCode = c.substr(0, std::min(c.find('.'), c.find('~')));
    roomKey = roomkey::fromRoom(c);
    // a temporary invitation (watching only): its token goes to the server, which checks it
    std::string inv = roomkey::invitation(c);
    // … or the invitation's own code, typed in the room's place
    passCode = inv.empty() && roomKey.empty() && roomkey::invitePass(viewCode);
    if (passCode) inv = viewCode;
    if (inv != guestOf) guestToken.clear();
    guestOf = inv;
    inviteToken = passCode ? std::string() : inv;
    inviteExpires = 0;
    viewKind = cfg.sessionType;
    viewClosed = false;
    ensureEndpoint(DirectEndpoint::Role::Viewer);
    viewState("Csatlakozás a szobához…");
    if (wsOpen) sendJoin();
    else openSignal();
    if (!viewTimer) viewTimer = loop.setTimer(1000, [this] { viewStatsTick(); }, true);
  }

  void sendJoin() {
    loop.cancel(retryJoin);
    if (accountAwait) {
      roomHeld = true;
      return;
    }
    roomAwait = true;
    joinPending = true;
    // what this app plays: H.265 when it decodes it, and the lossless format (an older sharer reads only
    // "profile": the lossless one)
    Json profiles = Json::array();
    if (cfg.hevcDecode && cfg.opusDecode) profiles.push(Json(kHevcOpusProfile));
    if (cfg.hevcDecode) profiles.push(Json(kHevcProfile));
    if (!cfg.hevcOnly) profiles.push(Json(losslessProfile));
    Json caps = Json::object();
    caps.set("direct", true).set("profiles", profiles);
    if (cfg.hevcOnly) { if (cfg.hevcDecode) caps.set("profile", kHevcProfile); }
    else caps.set("profile", losslessProfile);
    Json m = Json::object();
    m.set("t", "join").set("code", viewCode).set("caps", caps);
    // (remote desktop / gaming: which device this is – the server lets no one else in; the sharer checks its proof)
    if (!inviteToken.empty() || passCode) {
      // a guest: the invitation instead of the room's password (and no device key: guests only watch)
      if (!passCode) m.set("invite", inviteToken);
      if (!guestToken.empty()) m.set("guest", guestToken);
      if (!access.empty()) m.set("inviteAccess", access);
    } else {
      if (cfg.device && (controlSession(viewKind) || cfg.followRoomKind)) m.set("device", device::pubOf(cfg.device->key));
      if (!access.empty()) m.set("access", access);
    }
    if (!myName.empty()) m.set("name", myName);
    if (roomEpoch) m.set("epoch", *roomEpoch);
    send(m);
  }

  void onViewerMessage(const std::string& t, const Json& msg) {
    if (t == "joined") {
      joinPending = false;
      everJoined = true;
      if (msg["epoch"].isNumber()) roomEpoch = msg["epoch"].num();
      iceServers = msg["iceServers"];
      viewLive = msg["live"].b(false);
      Json e = Json::object();
      // (the room as the app keeps it: with its key)
      if (cfg.followRoomKind) {
        if (auto k = sessionTypeFrom(msg["kind"].str("screen"))) viewKind = *k;
        if (wantControl && !controlSession(viewKind)) { wantControl = false; setControlState("denied", "session"); }
      }
      e.set("type", "joined").set("code", msg["code"].str(viewCode) + (roomKey.size() == 16 ? "." + roomkey::base32(roomKey) : ""));
      e.set("kind", sessionTypeName(viewKind));
      if (!inviteToken.empty() || passCode) {
        // (the server's token for this guest: coming back after a lost connection uses no more of the invitation)
        if (msg["guest"].isString()) guestToken = msg["guest"].str();
        inviteExpires = msg["inviteExpires"].num(); // (0: until the sharer ends the session)
        e.set("guest", true).set("inviteExpires", inviteExpires);
        e.set("code", passCode ? viewCode : e["code"].str() + "~" + inviteToken); // (what brings this guest back)
      }
      emit(e);
      chatJoined(msg["id"].str(), msg);
      if (!msg["hostPresent"].b(false)) viewState("A megosztó épp nincs bent. Várakozás…");
      else if (!viewLive) viewState(pausedText());
      else if (!(view && view->picture)) viewState(cfg.quiet ? loadingText() : "Csatlakozva. " + loadingText());
    } else if (t == "error" && joinPending) {
      joinPending = false;
      std::string c = msg["code"].str();
      if (c == "dismissed") return viewOver(c); // (sent out while our line was broken)
      Json je = Json::object();
      // (an invitation's own password is asked as the room's is: the apps ask for "access")
      je.set("type", "join-error").set("code", c == "invite-access" ? "access" : c); // (an app going back into a room it had: notfound – gone)
      if (c == "invite-access" || c == "invite") je.set("invite", true);
      emit(je);
      if (c == "access" || c == "invite-access") { // (the app asks for it: setAccess joins again)
        viewState(access.empty() ? (c == "invite-access" ? "Ehhez a meghívóhoz jelszó tartozik." : "Ebbe a szobába jelszóval lehet belépni.") : "Hibás jelszó.");
        return;
      }
      if (c == "invite") { // final: no retrying with an invitation that is not good (any more)
        viewState(passCode              ? "Ez az ideiglenes kód nem jó, lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól."
                  : inviteToken.empty() ? "Ebbe a szobába csak meghívóval lehet belépni."
                                        : "Ez a meghívó lejárt, elfogyott vagy visszavonták. Kérj újat a megosztótól.");
        return;
      }
      if (c == "device") { // final: a control room, and our sign-in is not on this device (or it has no key)
        viewState("Ez a gép csak a fiókod saját eszközeit engedi be. Jelentkezz be újra ezen az eszközön.");
        return;
      }
      if (c == "owner") { // final: a computer's control room lets in only its account's own devices
        viewState(accountOn ? "Ez a gép egy másik fiókhoz tartozik: csak annak a fióknak az eszközei csatlakozhatnak."
                            : "Ez a gép egy fiókhoz tartozik: csak a fiók saját eszközei csatlakozhatnak. Lépj be a fiókba.");
        return;
      }
      if (c == "account") { // final: this server lets only accounts watch – or a guest with an invitation
        viewState("A nézéshez lépj be a fiókodba, vagy kérj ideiglenes meghívót a megosztótól.");
        return;
      }
      // a room that was there and is not now: its server started again – the sharer brings it back
      std::string text = c == "notfound" && everJoined ? "A szoba épp újraindul (a szerver újraindult) – várakozás a megosztóra…"
                         : c == "notfound"              ? "Nincs ilyen szoba (lejárt vagy elírtad a kódot)."
                         : c == "full"                  ? "A szoba megtelt."
                         : c == "rate"                  ? "Túl sok próbálkozás, várj egy kicsit."
                                                        : "Nem sikerült csatlakozni.";
      viewState(text + (c == "notfound" && everJoined ? "" : " Újrapróbálom…"));
      retryJoin = loop.setTimer(c == "rate" ? 30000 : c == "notfound" && everJoined ? 3000 : 5000, [this] { if (mode == "viewer" && wsOpen) sendJoin(); });
    } else if (t == "signal" && msg["from"].str() == "host") {
      onHostSignal(msg["data"]);
    } else if (t == "direct") {
      onViewDirectSession(msg);
    } else if (t == "state" || t == "host-back") {
      viewLive = msg["live"].b(false);
      if (!viewLive) viewState(pausedText());
      else if (view && view->picture) viewState("", true);
      else viewState(loadingText());
    } else if (t == "host-away") {
      pairNonce.clear();
      pairHostDev.clear();
      if (!(view && view->state == "connected" && view->picture)) viewState("A megosztó kapcsolata megszakadt. Várakozás…");
    } else if (t == "closed") {
      viewOver(msg["reason"].str("closed"));
    }
  }

  /** It is over for this viewer: nothing here comes back by itself. */
  void viewOver(const std::string& why) {
    clearPairRequest();
    viewClosed = true;
    closeView();
    Json e = Json::object();
    e.set("type", "closed").set("reason", why);
    emit(e);
    viewState(why == "timeout"       ? "A megosztó nem tért vissza, a szoba bezárult."
              : why == "dismissed"   ? "A megosztó minden nézőt kiléptetett. Ha újra nézni szeretnéd, nyisd meg ismét a szobát."
              : why == "deleted"     ? "Ezt a szobát törölték: a kódja és a meghívói sem élnek már."
              : why == "revoked"     ? "A megosztó visszavonta a meghívódat."
              : why == "expired"     ? "A meghívód lejárt."
              : why == "ended"       ? "A megosztó befejezte a megosztást, ezzel a meghívód is megszűnt."
              : why == "attempts"    ? "Túl sok hibás belépőkód miatt a meghívó megszűnt."
              : why == "invite-only" ? "A szobába ezentúl csak meghívóval lehet belépni."
              : why == "kind"        ? "A szoba távoli vezérlésre váltott: ide csak párosított eszközök léphetnek be."
              : why == "owner"       ? "Kijelentkeztél a fiókból, ezért a gép vezérlése is véget ért."
              : why == "account"     ? "Kijelentkeztél a fiókból, ezért a nézés is véget ért."
                                     : "A megosztó befejezte a megosztást. Köszi, hogy néztél!");
    mode.clear();
    closeUnlessSignedIn();
  }

  void sendToHost(Json data) {
    data.set("session", viewSession);
    send(Json::object().set("t", "signal").set("to", "host").set("data", data));
  }

  void onViewDirectSession(const Json& msg) {
    closeView();
    view.reset(new View);
    View* d = view.get();
    d->udp = uint32_t(msg["session"].num());
    PeerInfo info;
    info.session = d->udp;
    info.secret = msg["secret"].str();
    info.port = uint16_t(msg["port"].num());
    info.turn = turnInfo(iceServers); // the last resort
    ensureEndpoint(DirectEndpoint::Role::Viewer);
    ep->addPeer("host", info, [this, d](bool ok, Offer mine) {
      if (view.get() != d) return;
      d->ready = ok ? 1 : -1;
      d->mine = mine;
      if (pendingOffer.isObject() && uint32_t(pendingOffer["udp"].num()) == d->udp) {
        Json offer = pendingOffer;
        pendingOffer = Json();
        loop.cancel(pendingOfferTimer);
        onDirectOffer(offer);
      }
    });
  }

  void onHostSignal(const Json& data) {
    if (!data.isObject()) return;
    const std::string& type = data["type"].str();
    if (type == "direct-offer") {
      onDirectOffer(data);
    } else if (type == "pair-ok" || type == "pair-no") {
      onPairAnswer(data);
    } else if (type == "unsupported") {
      const std::string why = data["why"].str("profile");
      deviceRefused = why == "device";
      closeView();
      viewState(viewerWhyText(why), false, deviceRefused);
    } else if (type == "offer") {
      // the sharer chose WebRTC (it shares from a browser that cannot do direct mode)
      closeView();
      viewState("A megosztó böngészője nem tud közvetlen módban küldeni (WebRTC kellene). Kérd meg, hogy Chrome-ból, Edge-ből vagy az alkalmazásból ossza meg.");
    } else if (type == "stats") {
      if (data["session"].str() == viewSession) hostStats = data;
    }
  }

  void onDirectOffer(const Json& data) {
    const std::string profile = data["profile"].str();
    if (!playable(profile) || !strictMedia(data, profile)) {
      viewSession = data["session"].str();
      closeView();
      const char* why = hevcFamily(profile) && !cfg.hevcDecode ? "hevc" : "profile";
      sendToHost(Json::object().set("type", "direct-fail").set("why", why));
      viewState(viewerWhyText(why));
      return;
    }
    uint32_t udp = uint32_t(data["udp"].num());
    if (!view || view->udp != udp || view->ready == 0) {
      // the server's session message normally comes first; wait a moment if not
      pendingOffer = data;
      loop.cancel(pendingOfferTimer);
      pendingOfferTimer = loop.setTimer(2000, [this] {
        if (!pendingOffer.isObject()) return;
        viewSession = pendingOffer["session"].str();
        pendingOffer = Json();
        closeView();
        Json fail = Json::object();
        fail.set("type", "direct-fail").set("why", "unavailable");
        sendToHost(fail);
      });
      return;
    }
    viewSession = data["session"].str();
    if (view->ready < 0) {
      closeView();
      Json fail = Json::object();
      fail.set("type", "direct-fail").set("why", "unavailable");
      sendToHost(fail);
      return;
    }
    // the link's key: the sharer has to prove it holds it, else it is not the sharer (someone in between –
    // the server or whoever took its place); then it is in the keys, and this side proves it too
    Bytes psk;
    if (roomKey.size() == 16) {
      if (!e2eProofOk(roomKey, "host", viewSession, data["pub"].str(), data["proof"])) {
        closeView();
        Json fail = Json::object();
        fail.set("type", "direct-fail").set("why", "insecure");
        sendToHost(fail);
        viewState("A kapcsolat nem igazolta a szoba kulcsát – valaki közbeállhatott, ezért nem nézem. (Régi a megosztó appja? Frissítse.)");
        return;
      }
      psk = roomKey;
    }
    const bool proveRoom = !psk.empty();
    view->deviceAuth = false;
    std::string deviceProof;
    if (controlSession(viewKind)) {
      // remote desktop / gaming: only our paired computer (its device key) – then our device key goes in too
      const std::string hostDev = data["device"].str("");
      std::string want = pairedHost.empty() ? cfg.expectHost : pairedHost;
      view->ownHost.clear();
      if (!hostDev.empty() && cfg.pairedDevice && cfg.pairedDevice(hostDev)) want = hostDev; // (one of our computers)
      else if (want.empty() && ownDevice(hostDev)) want = view->ownHost = hostDev;           // (… as the account says)
      uint8_t secret[32];
      if (!cfg.device || want.empty() || !device::equal(hostDev, want) || !device::shared(cfg.device->key, hostDev, secret) || (pairWanted && deviceRefused)) {
        closeView();
        if (pairWanted && cfg.device && roomKey.size() == 16 && !hostDev.empty()) { sendPairRequest(hostDev); return; }
        sendToHost(Json::object().set("type", "direct-fail").set("why", "device"));
        viewState(want.empty() ? notPairedText() : "Ez nem a párosított géped – nem csatlakozom.", false, want.empty());
        if (!want.empty() && !hostDev.empty() && !device::equal(hostDev, want)) emit(Json::object().set("type", "pair-error").set("why", "insecure"));
        return;
      }
      clearPairRequest();
      deviceProof = device::proof(secret, "viewer", viewSession, view->mine.pub);
      psk = device::psk(secret, psk, viewSession, data["pub"].str(), view->mine.pub);
      view->deviceAuth = true;
      view->hostDev = want;
    }
    view->negotiated = true;
    view->localGaming = !controlSession(viewKind) && data["localGaming"].b(false);
    view->profile = profile;
    view->state = "connecting";
    ep->connectPeer("host", Offer::fromJson(data), psk);
    Json answer = view->mine.toJson();
    answer.set("type", "direct-answer").set("codec", codecOf(profile)).set("profile", profile);
    if (proveRoom) answer.set("proof", roomkey::proof(roomKey, "viewer", viewSession, view->mine.pub));
    if (view->deviceAuth) answer.set("device", device::pubOf(cfg.device->key)).set("deviceProof", deviceProof);
    if (view->deviceAuth && cfg.quiet) answer.set("quiet", true);
    sendToHost(answer);
    if (!view->picture) viewState("Közvetlen kapcsolat…");
  }

  void onViewDirectState(const Json& info) {
    if (!view) return;
    const std::string& state = info["state"].str();
    const bool wasConnected = view->state == "connected";
    view->state = state;
    if (state == "connected" && !linked) {
      linked = true;
      emit(Json::object().set("type", "view-link").set("up", true));
    }
    if (state == "connected" && !wasConnected && wantControl) askControl();
    if (state == "connected" && !wasConnected) askPassage();
    if (state == "connected" && !wasConnected && cfg.quiet) viewState("", true); // (no picture is waited for)
    view->path = info["path"].str("");
    view->aead = info["aead"].str(view->aead);
    if (info["rtt"].isNumber()) view->rtt = info["rtt"].num();
    if (state == "failed") {
      const Json& d = info["diag"];
      bool nothing = d.isObject() && !d["server"].b() && !d["turn"].b() && !d["tcp"].b();
      std::string why = nothing ? "udp-blocked" : "udp";
      closeView();
      Json fail = Json::object();
      fail.set("type", "direct-fail").set("why", why);
      sendToHost(fail);
      viewState("A kapcsolat nem jött létre: " + whyText(why) + ". Újrapróbálom…");
    } else if (state == "lost" || state == "closed") {
      closeView();
      if (!viewClosed) {
        viewState("A közvetlen kapcsolat megszakadt. Újracsatlakozás…");
        Json recall = Json::object();
        recall.set("type", "recall");
        sendToHost(recall);
      }
    }
  }

  void onViewMedia(const MediaMeta& m, const uint8_t* d, size_t n) {
    if (!view || !view->negotiated) return;
    bool valid = m.stream == 0 ? validVideo(view->profile, d, n)
                               : m.stream == 1 && audioFits(view->profile, m.sub);
    if (!valid) {
      // Removing a peer inside its receive callback would invalidate the active dispatch.
      view->negotiated = false;
      auto session = viewSession;
      loop.post([this, session] {
        if (!view || view->negotiated || viewSession != session) return;
        closeView();
        sendToHost(Json::object().set("type", "direct-fail").set("why", "profile"));
        viewState(viewerWhyText("profile"));
      });
      return;
    }
    if (m.stream == 0) {
      view->frames++;
      if (screenAwaited && (m.key || !hevcFamily(view->profile))) { // (another screen's picture begins with a whole one)
        screenAwaited = false;
        noPressUntil = nowMs() + 60; // (by the time it is drawn)
      }
      if (!view->picture) {
        view->picture = true;
        viewState("", true);
        tellPicture();
      }
    }
    if (!cb.media) return;
    MediaMeta meta = m;
    meta.hevc = m.stream == 0 && hevcFamily(view->profile);
    cb.media(meta, d, n);
  }

  void closeView() {
    loop.cancel(pendingOfferTimer);
    loop.cancel(heldTimer);
    heldTimer = 0;
    stopAsking();
    gate.reset();
    held.clear();
    inputTx.reset();
    if (controlState == "granted") setControlState(wantControl ? "asked" : "off");
    onHostSound({});
    if (linked) {
      linked = false;
      emit(Json::object().set("type", "view-link").set("up", false));
    }
    if (!view) return;
    loop.cancel(passageTimer);
    passageTimer = 0;
    closePassage("host");
    view.reset();
    if (ep && ep->role() == DirectEndpoint::Role::Viewer) ep->removePeer("host");
  }

  void stopView() {
    clearPairRequest();
    if (wsOpen) send(Json::object().set("t", "leave"));
    viewClosed = true;
    closeView();
    loop.cancel(viewTimer);
    viewTimer = 0;
    loop.cancel(retryJoin);
    mode.clear();
    closeUnlessSignedIn();
  }

  void viewStatsTick() {
    if (mode != "viewer" || !view) return;
    double now = nowMs();
    double fps = fpsAt ? double(view->frames - lastFrames) * 1000 / std::max(1.0, now - fpsAt) : NAN;
    lastFrames = view->frames;
    fpsAt = now;
    const Json& r = view->report;
    if (++viewTick % 2 == 0 && !std::isnan(lat)) {
      Json s = Json::object();
      s.set("type", "stats").set("lat", std::round(lat)).set("fps", std::round(std::isnan(shownFps) ? fps : shownFps)).set("loss", r["loss"].num(0)).set("measured", true);
      sendToHost(s);
    }
    Json e = Json::object();
    e.set("type", "view-stats").set("fps", std::isnan(fps) ? Json() : Json(fps)).set("kbps", r["kbps"]).set("loss", r["loss"]).set("skips", r["skips"]);
    e.set("rtt", std::isnan(view->rtt) ? Json() : Json(view->rtt)).set("path", view->path).set("lat", std::isnan(lat) ? Json() : Json(lat));
    if (!view->aead.empty()) e.set("aead", view->aead);
    e.set("encoder", hostStats["encoder"]).set("hw", hostStats["hw"]).set("encodeMs", hostStats["encodeMs"]);
    e.set("codec", codecOf(view->profile)); // HEVC / SLP1 / SLP2
    if (view->localGaming) e.set("localGaming", true);
    emit(e);
  }
};

/* ------------------------------------------------ the public face: everything onto the loop */

Engine::Engine(EngineConfig config, EngineCallbacks callbacks) : impl_(new Impl(std::move(config), std::move(callbacks))) {}

// (Each call goes to the loop's thread with the Impl itself, not this Engine: while the Engine is being
// destroyed, impl_ may already be empty – libc++ empties a unique_ptr before deleting what it held – and
// what was posted just before, such as keepRoom(), still runs then.)
Engine::~Engine() = default;

void Engine::host(const std::string& password, const std::string& resumeCode, const std::string& resumeToken) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, password, resumeCode, resumeToken] { impl->startHost(password, resumeCode, resumeToken); });
}

void Engine::account(const Json& request) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, request] { impl->accountRequest(request); });
}

void Engine::keepRoom() {
  Impl* impl = impl_.get();
  impl->loop.post([impl] { impl->keep = true; });
}

void Engine::setLive(bool live) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, live] {
    impl->live = live;
    impl->tellLive();
    impl->updateStreaming();
  });
}

void Engine::stopHosting(bool forget) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, forget] {
    if (impl->mode != "host") return;
    impl->send(Json::object().set("t", "close").set("forget", forget));
    impl->clearHost();
    impl->mode.clear();
    impl->closeUnlessSignedIn();
  });
}

void Engine::dismissViewers() {
  Impl* impl = impl_.get();
  impl->loop.post([impl] { impl->dismissViewers(); });
}

void Engine::setRoomOptions(bool permanent, const std::string& access) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, permanent, access] {
    impl->roomOptions = true;
    impl->permanent = permanent;
    impl->access = access;
    // while sharing: the server gets them now (the room keeps its code)
    if (impl->mode == "host" && !impl->hostPending && impl->wsOpen && !impl->code.empty()) impl->sendHost();
  });
}

void Engine::createInvite(int ttlSec, int uses, int viewers, const std::string& password, const std::string& label,
                          bool numericCode, bool shortCode) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, ttlSec, uses, viewers, password, label, numericCode, shortCode] {
    impl->createInvite(ttlSec, uses, viewers, password, label, numericCode, shortCode);
  });
}

void Engine::revokeInvite(const std::string& id) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, id] { if (impl->mode == "host") impl->send(Json::object().set("t", "revoke").set("id", id)); });
}

void Engine::setInviteOnly(bool on) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, on] { if (impl->mode == "host") impl->send(Json::object().set("t", "invite-only").set("on", on)); });
}

void Engine::setAccess(const std::string& access) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, access] {
    impl->access = access;
    if (impl->mode == "viewer" && impl->wsOpen && !impl->joinPending) {
      impl->loop.cancel(impl->retryJoin);
      impl->sendJoin();
    }
  });
}

void Engine::setTargetKbps(double kbps) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, kbps] {
    impl->targetKbps = std::isfinite(kbps) ? std::clamp(kbps, 0.0, 3000000.0) : 0.0;
    if (impl->kbps) {
      impl->kbps = impl->wanted();
      impl->applyBitrate(true);
    }
  });
}

void Engine::setLossless(bool lossless) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, lossless] { impl->switchFormat(lossless); });
}

void Engine::sendVideo(const uint8_t* data, size_t n, bool key, double captureMs, double tsUs, bool again) {
  if (!annexBHevc(data, n)) return;
  Impl* impl = impl_.get();
  if (impl->hevcNeedsKey.load() && !key) { ++impl->captureSkips; return; }
  if (impl->hevcPending.fetch_add(1) >= 4) {
    // bounded capture-to-network queue: nothing more goes until a keyframe starts the stream again. It is asked for
    // here (it does not come by itself), also when this one was it: the loop asks once it is through with the four
    --impl->hevcPending; ++impl->captureSkips;
    if (!impl->hevcNeedsKey.exchange(true) || key) impl->loop.post([impl] { impl->encoderKeyframe(); });
    return;
  }
  if (key) impl->hevcNeedsKey = false;
  auto copy = std::make_shared<Bytes>(data, data + n);
  impl->loop.post([impl, copy, key, captureMs, tsUs, again] {
    if (impl->ep && impl->mode == "host" && !impl->lossless && impl->cfg.viewingAllowed) {
      MediaMeta m; m.stream = 0; m.key = key; m.ts = tsUs; m.capture = captureMs; m.again = again && !key;
      impl->ep->sendMedia(m, copy->data(), copy->size());
    }
    --impl->hevcPending;
  });
}

void Engine::sendLosslessVideo(std::vector<uint8_t> data, double captureMs, double tsUs) {
  Impl* impl = impl_.get();
  if (!impl->validVideo(impl->losslessProfile, data.data(), data.size())) return;
  if (impl->losslessPending.exchange(true)) { ++impl->captureSkips; return; }
  auto copy = std::make_shared<Bytes>(std::move(data));
  impl->loop.post([impl, copy, captureMs, tsUs] {
    // (in H.265 now: a lossless frame from before the switch is not sent)
    if (impl->ep && impl->mode == "host" && impl->lossless && impl->cfg.viewingAllowed) {
      MediaMeta m; m.stream = 0; m.key = true; m.independent = true; m.ts = tsUs; m.capture = captureMs;
      impl->ep->sendIndependent(m, copy);
    }
    impl->losslessPending = false;
  });
}

void Engine::allowPairing(double seconds) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, seconds] { impl->allowPairing(seconds); });
}

void Engine::approvePairing(const std::string& requestId, bool approve) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, requestId, approve] { impl->approvePairing(requestId, approve); });
}

void Engine::requestPairing() {
  Impl* impl = impl_.get();
  impl->loop.post([impl] { impl->requestPairing(); });
}

void Engine::allowControl(const std::string& viewerId, bool allow, const std::string& prompt) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, viewerId, allow, prompt] { impl->allowControl(viewerId, allow, prompt); });
}

void Engine::setControlLocked(bool locked) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, locked] { impl->setControlLocked(locked); });
}

void Engine::setOwnDevices(bool on) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, on] { impl->setOwnDevices(on); });
}

void Engine::setControlAllowed(bool on) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, on] { impl->setControlAllowed(on); });
}

void Engine::setViewingAllowed(bool on) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, on] { impl->setViewingAllowed(on); });
}

void Engine::setUnattended(bool on) {
  auto impl = impl_.get();
  impl->loop.post([impl, on] {
    impl->cfg.unattendedControl = on;
    for (auto& kv : impl->viewers) impl->tellPassage(kv.second);
  });
}
void Engine::pairedChanged() {
  auto impl = impl_.get();
  impl->loop.post([impl] { impl->checkOwnDevices(true); });
}
void Engine::setNeeds(const std::string& needs) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, needs] { impl->setNeeds(needs); });
}

void Engine::setSound(const sound::Source& source) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, source] { impl->setSound(source); });
}

void Engine::setScreens(int count, int current) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, count, current] { impl->setScreens(count, current); });
}

void Engine::chooseScreen(int index) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, index] { impl->chooseScreen(index); });
}

void Engine::requestControl(bool want) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, want] { impl->requestControl(want); });
}

void Engine::sendInput(const input::Event* events, size_t n) {
  if (!events || !n) return;
  Impl* impl = impl_.get();
  std::vector<input::Event> copy(events, events + std::min(n, size_t(input::kMaxEvents)));
  impl->loop.post([impl, copy = std::move(copy)] { impl->pressed(copy.data(), copy.size()); });
}

void Engine::setDriving(bool on) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, on] {
    impl->drives = on;
    impl->tellDriving();
  });
}

void Engine::paste(bool plain) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, plain] { impl->paste(plain); });
}

void Engine::setOwnShortcuts(bool on) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, on] {
    impl->cfg.ownShortcuts = on;
    impl->setGate();
  });
}

int Engine::audioWanted() const { return impl_->audioMask.load(); }

void Engine::sendAudio(int pair, int channels, const uint8_t* data, size_t n, double tsUs) {
  if (!data || n < 2 || n > 1100 || pair < 0 || pair > 15 || channels < 1 || channels > 8 || !strictAudio((channels << 4) | pair)) return;
  sendAudioPacket(pair | channels << 4, data, n, tsUs);
}

void Engine::sendOpus(const uint8_t* data, size_t n, double tsUs) {
  if (!data || n < 6 || n > 1100) return;
  sendAudioPacket(kOpusSub, data, n, tsUs);
}

void Engine::sendAudioPacket(int sub, const uint8_t* data, size_t n, double tsUs) {
  Impl* impl = impl_.get();
  if (impl->audioPending.fetch_add(1) >= 128) {
    --impl->audioPending;
    ++impl->audioQueueSkips;
    return;
  }
  auto copy = std::make_shared<Bytes>(data, data + n);
  impl->loop.post([impl, copy, sub, tsUs] {
    --impl->audioPending;
    if (!impl->ep || impl->mode != "host" || !impl->cfg.viewingAllowed) return;
    MediaMeta m;
    m.stream = 1;
    m.sub = sub;
    m.ts = tsUs;
    m.capture = nowMs();
    impl->ep->sendMedia(m, copy->data(), copy->size());
  });
}

void Engine::setEncoderStats(double encodeMs, int width, int height, int fps) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, encodeMs, width, height, fps] {
    impl->encodeMs = encodeMs;
    bool changed = width != impl->encW || height != impl->encH || (fps > 0 && fps != impl->encFps);
    impl->encW = width;
    impl->encH = height;
    if (fps > 0) impl->encFps = fps;
    // the picture's size known (or changed): its bitrate at once
    if (changed && impl->kbps > 0) {
      impl->kbps = impl->wanted();
      impl->applyBitrate(false);
    }
  });
}

void Engine::setEncoder(const std::string& name, bool hardware) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, name, hardware] {
    impl->cfg.encoderName = name;
    impl->cfg.hardware = hardware;
  });
}

void Engine::setName(const std::string& name) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, name] { impl->setName(name); });
}

void Engine::sendChat(const std::string& text) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, text] { impl->sendChat(text); });
}

void Engine::join(const std::string& code) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, code] { impl->startView(code); });
}

void Engine::leave() {
  Impl* impl = impl_.get();
  impl->loop.post([impl] { if (impl->mode == "viewer") impl->stopView(); });
}

void Engine::requestKeyframe() {
  Impl* impl = impl_.get();
  impl->loop.post([impl] {
    // a decoder waiting for a keyframe asks with every frame it drops: one request per 200 ms reaches the sharer
    double now = nowMs();
    if (!impl->ep || !impl->view || now - impl->lastKeyAsk < 200) return;
    impl->lastKeyAsk = now;
    impl->ep->keyframe("host");
  });
}

void Engine::reportLatency(double ms, double fps) {
  Impl* impl = impl_.get();
  impl->loop.post([impl, ms, fps] {
    impl->lat = ms;
    impl->shownFps = fps;
  });
}

double Engine::clockOffset() const { return impl_->offset.load(); }

std::string Engine::siteUrl() const { return impl_->site; }

}  // namespace ss
