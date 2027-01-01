// Screen Share native core – direct mode's transport, the C++ form of test/direct-reference.cjs (the same
// packets, so the native apps, the Electron app and the browsers understand each other).
//
// One UDP socket. Every packet is encrypted (AES-128-GCM, keys from an X25519 exchange over the
// signaling server, so the server cannot read the picture). The sharer's encoded frames are cut
// into ~1.1 KB packets and sent the moment they are ready; the viewer hands every complete frame
// over at once – there is no jitter buffer. Lost packets are asked for again (NACK); a frame that
// cannot be completed in time is skipped and the viewer asks for a keyframe.
//
// Connection: both ends register at the server's UDP port (the answer is their public address),
// exchange addresses over signaling and probe each other (UDP hole punching). When no direct path
// answers, packets go through the server's UDP relay – or the TURN server – or, when no UDP gets
// through at all, in a WebSocket to the server (wss://…/direct), where a frame is one packet and the
// viewer confirms each one (a queue on the way shows at the sharer, which drops frames instead).
// Each side goes on measuring all of them for as long as it is connected, and sends on the one that
// takes the least time (routes.h).
//
// Everything runs on the Loop's thread.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "bulk.h"
#include "bytes.h"
#include "crypto.h"
#include "json.h"
#include "net.h"
#include "routes.h"
#include "websocket.h"

namespace ss {

constexpr size_t kMtu = 1200;
constexpr size_t kHeader = 14;
constexpr size_t kTag = 16;
constexpr size_t kMediaHeader = 32;
constexpr size_t kMaxData = kMtu - kHeader - kTag - kMediaHeader;

struct Candidate {
  std::string address;
  uint16_t port = 0;
  bool turn = false;
};

struct TurnInfo {
  std::string host;
  uint16_t port = 3478;
  std::string username;
  std::string credential;
};

struct PeerInfo {
  uint32_t session = 0;
  std::string secret; // base64
  uint16_t port = 0;  // the server's UDP port (0: none)
  std::optional<TurnInfo> turn;
};

/** What one side tells the other (offer / answer). */
struct Offer {
  std::string pub; // base64, 32 bytes
  std::vector<Candidate> cands;
  bool tcp = false; // only the WebSocket path reaches this side (a browser)
  // the AEADs this side has, the one it prefers first (an older one sends none: AES-128-GCM only) – see
  // direct_detail::useChaCha
  std::vector<std::string> aead;
  Json toJson() const;
  static Offer fromJson(const Json& j);
};

extern const char* const kAegis128L;        // "aegis-128l": between two apps with AES instructions (fastest)
extern const char* const kAes128Gcm;        // "aes-128-gcm": what every side has (an older app: only this)
extern const char* const kChaCha20Poly1305; // "chacha20-poly1305": a browser's (no AES instructions there)

struct MediaMeta {
  int stream = 0; // 0 video, 1 audio
  bool key = false;
  bool independent = false;
  bool again = false; // the same picture once more (to get it sharp): what it looks like on the way says little of the line
  int sub = 0; // audio: pair | channels << 4
  bool hevc = false; // video given to the app: H.265 (else the lossless format) – the session's, see Engine
  double ts = 0;
  double capture = 0;
  uint32_t id = 0;
};

class TurnClient;

class DirectEndpoint {
 public:
  enum class Role { Host, Viewer };
  struct Events {
    std::function<void(const std::string& id, const Json& info)> state; // {state, path, rtt[, diag]}
    std::function<void(const std::string& id)> keyframe;               // host: a viewer needs a keyframe
    std::function<void(const std::string& id, const Json& report)> report;
    std::function<void(const std::string& id, double rtt, double offset)> clock;
    std::function<void(const std::string& id, const Json& stats)> stats; // viewer: its own report
    std::function<void(const MediaMeta& meta, const uint8_t* data, size_t n)> media;
    std::function<void(const std::string& line)> log;
    // remote control: host – a viewer's INPUT packet (its body; the engine decides whether it is applied);
    // both – the other side's CTRL message
    std::function<void(const std::string& id, const uint8_t* body, size_t n, double t)> input;
    std::function<void(const std::string& id, const Json& message)> control;
    // what must arrive whole (see openBulk): one record of the other end's; there is room for more (see writeBulk); the
    // other end does not keep to the rules – the channel is closed
    std::function<void(const std::string& id, Bulk::Stream stream, Bytes record)> bulk;
    std::function<void(const std::string& id)> bulkRoom;
    std::function<void(const std::string& id)> bulkBroken;
  };

  DirectEndpoint(Loop& loop, Role role, std::string serverHost, std::string tcpUrl, WebSocketFactory ws, Events events);
  ~DirectEndpoint();
  DirectEndpoint(const DirectEndpoint&) = delete;
  DirectEndpoint& operator=(const DirectEndpoint&) = delete;

  bool open();
  void close();
  Role role() const { return role_; }
  uint16_t port() const { return socket_.port(); }

  /** Starts a connection; done(true, what the other side needs) – or done(false, {}). */
  void addPeer(const std::string& id, const PeerInfo& info, std::function<void(bool, Offer)> done);
  /** The other side's answer: derive the keys and find a path. */
  /** The other side's offer: the keys (with the room's own key mixed in when both sides proved they hold
   *  it – psk, 16 bytes, else empty), then probes until it answers. */
  void connectPeer(const std::string& id, const Offer& other, const Bytes& psk = Bytes());
  void removePeer(const std::string& id);
  /** Viewer: ask the sharer for a keyframe (the decoder could not go on). */
  void keyframe(const std::string& id);
  void setBitrate(double bps);
  /** Viewer: remote control's events to the sharer (one INPUT packet, sent at once). */
  bool sendInput(const std::string& id, const uint8_t* data, size_t n);
  /** Both: a remote control ask / answer (small JSON). */
  bool sendControl(const std::string& id, const Json& message);
  /** Both: a way for what must arrive whole (files, the clipboard: bulk.h), behind the picture, the sound and the mouse.
   *  Only after both ends have said that they have one (the engine's: a CTRL message) – until then nothing of the kind is
   *  taken. It lasts as long as this connection, whichever way that goes; a new connection begins with none. */
  bool openBulk(const std::string& id, Bulk::Limits limits = Bulk::Limits());
  void closeBulk(const std::string& id);
  bool writeBulk(const std::string& id, Bulk::Stream stream, Bytes record);
  /** What was written and is not on its way yet (bytes, of both streams); bulkRoom comes once when it is less than `below`. */
  size_t bulkWaiting(const std::string& id) const;
  void askBulkRoom(const std::string& id, size_t below);
  /** A Data record of n bytes is on the disk: the other end may send as much more. */
  void releaseBulk(const std::string& id, size_t n);
  std::optional<Bulk::Stats> bulkStats(const std::string& id) const;
  /** Host: a viewer's sound format: Opus (true) or FLAC – it gets only that kind of sound packet. */
  void setAudio(const std::string& id, bool opus);
  /** Host: this viewer takes neither picture nor sound (EngineConfig::quiet). */
  void setQuiet(const std::string& id, bool quiet);
  /** Host: one encoded frame (video) or sound packet (FLAC / Opus – see setAudio) to every connected viewer. */
  void sendMedia(const MediaMeta& meta, const uint8_t* data, size_t n);

  /** Takes ownership of a complete independent frame. Slow UDP peers retain the active
   * frame and the most recent waiting frame; fragments are built during paced sends. */
  void sendIndependent(const MediaMeta& meta, std::shared_ptr<const Bytes> frame);

  // tests / troubleshooting: only the server's relay, only TURN, only the WebSocket
  bool forceRelay = false;
  bool forceTurn = false;
  bool forceTcp = false;
  bool directOnly = false;   // never through anybody else: straight to the other end, or not at all
  bool preferChaCha = false; // (tests: ChaCha20-Poly1305 first, as a browser)
  std::string onlyAead;      // measuring: this cipher alone is offered (the other end must know it too)
  // tests: parity for every viewer, one per this many packets (0: as the viewers' losses say); a
  // packet "lost" on its way in (true: dropped)
  int forceFec = 0;
  bool noAcks = false; // tests: a viewer that does not confirm its frames (as an older one)
  bool commonNumbers = false; // tests: a sharer that numbers its packets the same for every viewer (as an older one)
  std::function<bool(uint8_t type, const uint8_t* body, size_t n)> dropIncoming;
  /** Viewer: packets rebuilt from parity (without waiting for them again). */
  uint64_t fecRebuilt() const { return fecRebuilt_; }

  struct Peer;
  struct Rinfo {
    std::string address;
    uint16_t port = 0;
    bool tcp = false;
    bool turn = false;
    bool operator==(const Rinfo& o) const { return port == o.port && tcp == o.tcp && turn == o.turn && address == o.address; }
  };
  void onMessage(const uint8_t* msg, size_t n, const Rinfo& from);
  void transmitRaw(const std::string& ip, uint16_t port, const uint8_t* data, size_t n) { socket_.sendTo(ip, port, data, n); }
  void log(const std::string& line) { if (ev_.log) ev_.log(line); }
  Loop& loop() { return loop_; }

 private:
  friend class TurnClient;
  void onReadable();
  void tick();
  void transmit(const Bytes& packet, const std::string& address, uint16_t port);
  void sendTo(Peer& p, const std::string& address, uint16_t port, uint8_t type, const uint8_t* payload, size_t n);
  void send(Peer& p, uint8_t type, const uint8_t* payload, size_t n);
  void resolveServer(uint16_t port, std::function<void(bool)> done);
  void registerPeer(const std::string& id, std::function<void()> done);
  void ensureTurn(const TurnInfo& info, std::function<void()> done);
  void openTcp(Peer& p);
  void setState(Peer& p, const std::string& state, const Json& diag = Json());
  /** The AEADs this side offers, the fastest here first: with the CPU's AES instructions AEGIS-128L, without
   *  them (or as a browser, in the tests) ChaCha20-Poly1305. */
  std::vector<std::string> aeadList() const;
  void look(Peer& p, double t);
  void moved(Peer& p, Routes::Change why, double t);
  void onProbeAck(Peer& p, const uint8_t* body, size_t n);
  void onPong(Peer& p, double t1, double t2, double t3);
  void onMedia(Peer& p, const uint8_t* body, size_t n, double t);
  void onFec(Peer& p, const uint8_t* body, size_t n, double t);
  bool rebuild(Peer& p, uint32_t frameId, uint16_t first);
  int fecGroup(const Peer& p, double t) const;
  void trackSequence(Peer& p, uint32_t seq, uint16_t index, double t);
  double giveUpMs(Peer& p);
  void deliver(Peer& p, double t);
  void requestKeyframe(Peer& p, double t);
  void scheduleNack(Peer& p);
  void sendNacks(Peer& p, double t);
  void sendWhole(Peer& p, const MediaMeta& meta, uint32_t frameId, const uint8_t* data, size_t n);
  void pumpParts();
  void giveTcp(Peer& p, const Bytes& packet, bool picture);
  size_t pictureWaits(const Peer& p) const;
  void enqueue(Peer& p, std::shared_ptr<const Bytes> payload, uint8_t type);
  void sendNumbered(Peer& p, uint8_t type, const Bytes& payload);
  size_t sendIndependentPacket(Peer& p);
  void drain();
  void onNack(Peer& p, const uint8_t* body, size_t n);
  void onAck(Peer& p, const uint8_t* body, size_t n, double t);
  void report(Peer& p, double t);
  void adapt(Peer& p, const Json& r, double t);
  void pumpBulk(Peer& p, double t, int packets);
  void pumpBulks(int packets);
  void scheduleBulk();
  Peer* bySession(uint32_t s);

  Loop& loop_;
  Role role_;
  std::string serverHost_;
  std::string tcpUrl_;
  WebSocketFactory wsFactory_;
  Events ev_;
  UdpSocket socket_;
  std::optional<Candidate> server_; // the server's UDP address
  std::unique_ptr<TurnClient> turn_;
  int turnState_ = 0; // 0 none, 1 allocating, 2 ready
  std::vector<std::function<void()>> turnWaiters_;
  std::map<std::string, std::unique_ptr<Peer>> peers_;
  uint32_t videoSeq_ = 0;
  uint64_t fecRebuilt_ = 0;
  uint32_t videoFrame_ = 0;
  uint32_t audioSeq_ = 0;
  std::vector<std::shared_ptr<const Bytes>> ring_;
  std::vector<uint32_t> ringSeq_;
  double bitrate_ = 0;
  bool draining_ = false;
  bool pumping_ = false; // (the WebSocket path: parts wait for their turn – see pumpParts)
  int bulkTimer_ = 0;    // when a Bulk has something to do again: its timer, and for when it is (-1: none)
  double bulkDue_ = -1;
  uint64_t bulkTurn_ = 0;
  int tickTimer_ = 0;
  bool closed_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true); // for callbacks from other threads
};

/* exposed for tests */
namespace direct_detail {
struct Keys {
  std::array<uint8_t, 32> toViewer{}; // (AES-128-GCM: the first 16 bytes)
  std::array<uint8_t, 32> toHost{};
};
/** The cipher both sides use (the same answer on both): ChaCha20-Poly1305 when both have it and one prefers
 *  it (a browser, or a CPU without AES instructions); else AEGIS-128L when both have it (two apps); else
 *  AES-128-GCM (an older side). */
const char* chooseAead(const std::vector<std::string>& mine, const std::vector<std::string>& theirs);
bool deriveKeys(const X25519& mine, const Bytes& peerPub, uint32_t session, Keys& out, const Bytes& psk = Bytes(), const std::string& aead = kAes128Gcm);
Bytes seal(Aead& key, uint8_t dir, uint8_t type, uint32_t session, uint64_t counter, const uint8_t* payload, size_t n);
bool unseal(Aead& key, uint8_t dir, const uint8_t* packet, size_t n, Bytes& body);
Bytes registration(int role, uint32_t session, const Bytes& secret);
bool isPrivate(const std::string& address);
bool validCandidate(const Json& c);
}  // namespace direct_detail

}  // namespace ss
