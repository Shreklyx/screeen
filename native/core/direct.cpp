#include "direct.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <thread>

#include "clock.h"
#include "crypto_core.h"

namespace ss {

namespace {

const uint8_t PEER = 0x53; // 'S': packets between the two ends (the relay forwards them as they are)
const uint8_t REG = 0x52;  // 'R': registration at the server
const uint8_t REG_ACK = 0x41;
// (FEC: parity for a group of a frame's packets – a type of its own, which older viewers ignore)
// PART: the WebSocket path – part 1, 2, … of a frame sent in parts (part 0 is a MEDIA packet)
// INPUT: remote control's events, viewer → sharer (common/input.h); CTRL: remote control's asks and answers (JSON),
// both ways. BULK, BULK_ACK: what must arrive whole (bulk.h), both ways. Older apps ignore all four (an unknown type).
enum T : uint8_t { PROBE = 1, PROBE_ACK = 2, MEDIA = 3, NACK = 4, PLI = 5, PING = 6, PONG = 7, REPORT = 8, BYE = 9, FEC = 10, ACK = 11, PART = 12, INPUT = 13, CTRL = 14, BULK = 15, BULK_ACK = 16 };
const uint8_t INDEPENDENT = 8;
const uint8_t WHOLE = 4; // media flag: the whole frame in this one packet (the WebSocket path)
const uint8_t PARTS = 16; // media flag (with WHOLE): one part of a frame sent in parts, in order, one after the other
// media flag (with WHOLE): this frame took none of the numbers of the packets sent over UDP. (An older sharer numbers
// its packets the same for every viewer: what it sends through the WebSocket takes numbers too – see trackSequence.)
const uint8_t OWN_NUMBERS = 32;
// The WebSocket path: a frame bigger than this goes in parts, each its own message – the sound, the
// confirmations and the pings get through between them (they wait for one part, not a whole frame), and the
// viewer hears from the sharer all the while a big frame is on its way.
constexpr size_t kPart = 64 * 1024;
// the parts given to the socket at a time: while less than this waits in it (it doubles when the socket took
// everything at once – a fast line – and halves when it could not)
constexpr size_t kPartsLowMin = 128 * 1024, kPartsLowMax = 16u << 20;
// what must arrive whole (bulk.h): its biggest piece over the WebSocket, and how many packets of it go at once (then
// everybody else has a turn)
constexpr size_t kBulkPiece = 16 * 1024;
constexpr int kBulkPackets = 32;
// the WebSocket path: how long a frame may wait beyond the path's own time on its way to the viewer (it confirms
// each one) before the next ones are not sent – no queue builds up, a slow line drops frames instead (and the
// encoder is asked for a keyframe and for less). A keyframe may take longer: it is big, and what comes after
// it needs it. kTcpQueueMax: what may wait in the socket in any case (memory).
const double kTcpQueueMs = 50, kKeyQueueMs = 300;
const double kInFlightGone = 1000; // (a frame not confirmed for this long beyond the path's time: not coming)
// The server's UDP port: asked every 250 ms at the start, and the connection waits for its answer this many times (a
// port that nothing gets to must not hold up the picture). Not answered: asked again every few seconds, for as long as
// the connection lives – a server that started later, a firewall opened, another network.
const double kRegisterMs = 250, kRegisterLaterMs = 4000;
const int kRegisterWait = 4, kRegisterTries = 10;
constexpr size_t kTcpQueueMax = 16u << 20;
// UDP: how fast a frame's packets leave for a viewer (bit/s) – its line's speed: from kPaceStart (the internet;
// kPaceLan on the local network) up while the line takes them as fast as they go (to kPaceMax / kPaceLanMax), down
// to just above what the line carries when a frame's packets arrive spread out by it, or are lost. Faster than
// the line only fills a queue on the way; slower makes every frame wait.
const double kPaceStart = 100e6, kPaceMax = 1e9, kPaceLan = 1e9, kPaceLanMax = 5e9;
constexpr size_t kMaxFrame = (64u << 20) + 13;
constexpr size_t kMaxParts = (kMaxFrame + kMaxData - 1) / kMaxData;
constexpr size_t kMaxWholeParts = (kMaxFrame + kPart - 1) / kPart; // (the WebSocket path: 1025)
constexpr size_t kDrainPackets = 64;
constexpr size_t kRepairQueue = 280;

struct OutgoingFrame {
  std::shared_ptr<const Bytes> data;
  MediaMeta meta;
  uint32_t id, seq;
  uint16_t count;

  Bytes fragment(size_t index, bool repair = false) const {
    const size_t offset = index * kMaxData;
    const size_t len = std::min(kMaxData, data->size() - offset);
    Bytes b(kMediaHeader + len);
    b[1] = uint8_t(1 | INDEPENDENT | (repair ? 2 : 0));
    putU32(&b[4], seq + uint32_t(index));
    putU32(&b[8], id);
    putU16(&b[12], uint16_t(index));
    putU16(&b[14], count);
    putF64(&b[16], meta.capture);
    putF64(&b[24], meta.ts);
    std::memcpy(&b[kMediaHeader], data->data() + offset, len);
    return b;
  }

  Bytes parity(size_t first, size_t end) const {
    const size_t longest = std::min(kMaxData, data->size() - first * kMaxData);
    Bytes b(kMediaHeader + longest);
    putU32(&b[0], id);
    putU16(&b[4], count);
    putU16(&b[6], uint16_t(first));
    b[8] = uint8_t(end - first);
    b[9] = 1 | INDEPENDENT;
    putU32(&b[10], seq + uint32_t(first));
    putF64(&b[16], meta.capture);
    putF64(&b[24], meta.ts);
    uint16_t lens = 0;
    for (size_t i = first; i < end; i++) {
      const size_t offset = i * kMaxData;
      const size_t len = std::min(kMaxData, data->size() - offset);
      lens ^= uint16_t(len);
      for (size_t j = 0; j < len; j++) b[kMediaHeader + j] ^= (*data)[offset + j];
    }
    putU16(&b[14], lens);
    return b;
  }
};

const size_t RING = 1 << 16; // video packets kept for retransmission
const size_t MAX_CANDS = 8;
const char* INFO = "screenshare-direct-v1";
const char* INFO2 = "screenshare-direct-v2"; // (the room's own key mixed in)
const char* INFO_CHACHA = "screenshare-direct-v1-chacha20"; // (ChaCha20-Poly1305's keys: 32 bytes each way)
const char* INFO2_CHACHA = "screenshare-direct-v2-chacha20";
const char* INFO_AEGIS = "screenshare-direct-v1-aegis128l"; // (AEGIS-128L's: 16 bytes each way)
const char* INFO2_AEGIS = "screenshare-direct-v2-aegis128l";
const double NaN = std::nan("");

/** Parity for a frame's packets, a group of g at a time: each the XOR of the group's data (padded to
 *  the longest), with the XOR of their lengths – any one of the group can be rebuilt from the rest.
 *  Header: frame id (4), packets in the frame (2), the group's first index (2), packets in it (1),
 *  key flag (1), the first one's sequence number (4), the lengths' XOR (2), capture (8), ts (8). */
std::vector<std::shared_ptr<const Bytes>> makeParity(const std::vector<std::shared_ptr<Bytes>>& pkts, uint32_t frameId, uint32_t seq0, const MediaMeta& meta, int g) {
  std::vector<std::shared_ptr<const Bytes>> out;
  size_t count = pkts.size();
  for (size_t first = 0; first < count; first += size_t(g)) {
    size_t k = std::min(count - first, size_t(g)), longest = 0;
    uint16_t lens = 0;
    for (size_t i = first; i < first + k; i++) {
      size_t len = pkts[i]->size() - kMediaHeader;
      longest = std::max(longest, len);
      lens ^= uint16_t(len);
    }
    auto b = std::make_shared<Bytes>(kMediaHeader + longest, 0);
    Bytes& par = *b;
    putU32(&par[0], frameId);
    putU16(&par[4], uint16_t(count));
    putU16(&par[6], uint16_t(first));
    par[8] = uint8_t(k);
    par[9] = uint8_t((meta.key ? 1 : 0) | (meta.independent ? INDEPENDENT : 0));
    putU32(&par[10], seq0 + uint32_t(first));
    putU16(&par[14], lens);
    putF64(&par[16], meta.capture);
    putF64(&par[24], meta.ts);
    for (size_t i = first; i < first + k; i++) {
      const Bytes& d = *pkts[i];
      for (size_t j = kMediaHeader; j < d.size(); j++) par[j] ^= d[j];
    }
    out.push_back(b);
  }
  return out;
}

Bytes hmac16(const Bytes& secret, const uint8_t* data, size_t n) {
  uint8_t mac[32];
  hmacSha256(secret.data(), secret.size(), data, n, mac);
  return Bytes(mac, mac + 16);
}

bool parseIPv4(const std::string& s, uint8_t out[4]) {
  int a, b, c, d;
  char tail;
  if (std::sscanf(s.c_str(), "%d.%d.%d.%d%c", &a, &b, &c, &d, &tail) != 4) return false;
  for (int v : {a, b, c, d}) if (v < 0 || v > 255) return false;
  out[0] = uint8_t(a); out[1] = uint8_t(b); out[2] = uint8_t(c); out[3] = uint8_t(d);
  return true;
}

std::string ipString(const uint8_t* p) {
  return std::to_string(p[0]) + "." + std::to_string(p[1]) + "." + std::to_string(p[2]) + "." + std::to_string(p[3]);
}

}  // namespace

/* ------------------------------------------------ crypto & packets */

namespace direct_detail {

// The keys from the key agreement – and, when both ends proved they hold the room's link, its own key
// too (v2): a key the server never sees, so a server that put its own public key in between would not
// have the keys even then.
const char* chooseAead(const std::vector<std::string>& mine, const std::vector<std::string>& theirs) {
  auto has = [](const std::vector<std::string>& l, const char* name) { return std::find(l.begin(), l.end(), name) != l.end(); };
  auto first = [](const std::vector<std::string>& l, const char* name) { return !l.empty() && l[0] == name; };
  if (has(mine, kChaCha20Poly1305) && has(theirs, kChaCha20Poly1305) && (first(mine, kChaCha20Poly1305) || first(theirs, kChaCha20Poly1305))) return kChaCha20Poly1305;
  if (has(mine, kAegis128L) && has(theirs, kAegis128L)) return kAegis128L;
  return kAes128Gcm;
}

bool deriveKeys(const X25519& mine, const Bytes& peerPub, uint32_t session, Keys& out, const Bytes& psk, const std::string& aead) {
  const bool chacha = aead == kChaCha20Poly1305, aegis = aead == kAegis128L;
  if (peerPub.size() != 32) return false;
  uint8_t ikm[48];
  if (!mine.shared(peerPub.data(), ikm)) return false;
  size_t ikmLen = 32;
  if (psk.size() == 16) {
    std::memcpy(ikm + 32, psk.data(), 16);
    ikmLen = 48;
  }
  const bool v2 = ikmLen == 48;
  const char* info = chacha ? (v2 ? INFO2_CHACHA : INFO_CHACHA) : aegis ? (v2 ? INFO2_AEGIS : INFO_AEGIS) : (v2 ? INFO2 : INFO);
  const size_t keyLen = chacha ? 32 : 16;
  uint8_t salt[4];
  putU32(salt, session);
  Bytes okm = hkdfSha256(salt, 4, ikm, ikmLen, reinterpret_cast<const uint8_t*>(info), std::strlen(info), 2 * keyLen);
  std::memset(ikm, 0, sizeof ikm);
  out = Keys();
  std::memcpy(out.toViewer.data(), okm.data(), keyLen);
  std::memcpy(out.toHost.data(), okm.data() + keyLen, keyLen);
  std::fill(okm.begin(), okm.end(), uint8_t(0));
  return true;
}

static void nonceFor(uint8_t dir, const uint8_t* packet, uint8_t iv[12]) {
  std::memset(iv, 0, 12);
  iv[0] = dir;
  std::memcpy(iv + 4, packet + 6, 8);
}

Bytes seal(Aead& key, uint8_t dir, uint8_t type, uint32_t session, uint64_t counter, const uint8_t* payload, size_t n) {
  Bytes out(kHeader + n + kTag);
  out[0] = PEER;
  out[1] = type;
  putU32(&out[2], session);
  putU64(&out[6], counter);
  if (n) std::memcpy(&out[kHeader], payload, n);
  uint8_t iv[12];
  nonceFor(dir, out.data(), iv);
  key.seal(iv, out.data(), kHeader, &out[kHeader], n, &out[kHeader + n]);
  return out;
}

bool unseal(Aead& key, uint8_t dir, const uint8_t* packet, size_t n, Bytes& body) {
  if (n < kHeader + kTag) return false;
  uint8_t iv[12];
  nonceFor(dir, packet, iv);
  body.assign(packet + kHeader, packet + n - kTag);
  return key.open(iv, packet, kHeader, body.data(), body.size(), packet + n - kTag);
}

Bytes registration(int role, uint32_t session, const Bytes& secret) {
  Bytes b(64, 0);
  b[0] = REG;
  b[1] = uint8_t(role);
  putU32(&b[2], session);
  randomBytes(&b[6], 8);
  Bytes mac = hmac16(secret, b.data(), 14);
  std::memcpy(&b[14], mac.data(), 16);
  return b;
}

bool isPrivate(const std::string& address) {
  uint8_t ip[4];
  if (!parseIPv4(address, ip)) return false;
  int a = ip[0], b = ip[1];
  return a == 10 || a == 127 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254) || (a == 100 && b >= 64 && b < 128);
}

bool validCandidate(const Json& c) {
  if (!c.isObject() || !c["address"].isString()) return false;
  uint8_t ip[4];
  if (!parseIPv4(c["address"].str(), ip) || ip[0] == 0 || ip[0] >= 224) return false;
  double port = c["port"].num(-1);
  return port == std::floor(port) && port > 0 && port < 65536;
}

}  // namespace direct_detail

using namespace direct_detail;

const char* const kAegis128L = "aegis-128l";
const char* const kAes128Gcm = "aes-128-gcm";
const char* const kChaCha20Poly1305 = "chacha20-poly1305";

std::vector<std::string> DirectEndpoint::aeadList() const {
  if (!onlyAead.empty()) return {onlyAead};
  if (preferChaCha || !crypto::hasAesInstructions()) return {kChaCha20Poly1305, kAes128Gcm};
  return {kAegis128L, kAes128Gcm, kChaCha20Poly1305};
}

Json Offer::toJson() const {
  Json c = Json::array();
  for (const Candidate& k : cands) {
    Json o = Json::object();
    o.set("address", k.address).set("port", int(k.port));
    if (k.turn) o.set("turn", true);
    c.push(o);
  }
  Json j = Json::object();
  j.set("pub", pub).set("cands", c);
  if (tcp) j.set("tcp", true);
  if (!aead.empty()) {
    Json a = Json::array();
    for (const std::string& name : aead) a.push(Json(name));
    j.set("aead", a);
  }
  return j;
}

Offer Offer::fromJson(const Json& j) {
  Offer o;
  o.pub = j["pub"].str("");
  o.tcp = j["tcp"].b(false);
  for (const Json& a : j["aead"].items()) {
    if (o.aead.size() >= 4) break;
    if (a.isString() && a.str().size() <= 32) o.aead.push_back(a.str());
  }
  for (const Json& c : j["cands"].items()) {
    if (o.cands.size() >= MAX_CANDS) break;
    if (!validCandidate(c)) continue;
    o.cands.push_back({c["address"].str(), uint16_t(c["port"].num()), c["turn"].b(false)});
  }
  return o;
}

/* ------------------------------------------------ TURN (RFC 8656), the fallback relay */

namespace {

const uint32_t STUN_COOKIE = 0x2112A442;
enum Attr : uint16_t {
  USERNAME = 0x0006, MESSAGE_INTEGRITY = 0x0008, ERROR_CODE = 0x0009, CHANNEL_NUMBER = 0x000C, LIFETIME = 0x000D,
  XOR_PEER_ADDRESS = 0x0012, DATA = 0x0013, REALM = 0x0014, NONCE = 0x0015, XOR_RELAYED_ADDRESS = 0x0016,
  REQUESTED_TRANSPORT = 0x0019, XOR_MAPPED_ADDRESS = 0x0020,
};
enum Method : uint16_t { ALLOCATE = 0x0003, REFRESH = 0x0004, CHANNEL_BIND = 0x0009 };
const uint16_t DATA_INDICATION = 0x0017;

struct StunMsg {
  uint16_t type = 0;
  std::string tid;
  std::map<uint16_t, Bytes> attrs;
  const Bytes* attr(uint16_t t) const {
    auto it = attrs.find(t);
    return it == attrs.end() ? nullptr : &it->second;
  }
};

using Attrs = std::vector<std::pair<uint16_t, Bytes>>;

Bytes u32b(uint32_t v) {
  Bytes b(4);
  putU32(b.data(), v);
  return b;
}

Bytes stunEncode(uint16_t type, const uint8_t tid[12], const Attrs& attrs, const Bytes* key) {
  Bytes body;
  for (const auto& a : attrs) {
    uint8_t h[4];
    putU16(h, a.first);
    putU16(h + 2, uint16_t(a.second.size()));
    body.insert(body.end(), h, h + 4);
    body.insert(body.end(), a.second.begin(), a.second.end());
    body.resize(body.size() + (4 - a.second.size() % 4) % 4, 0);
  }
  Bytes header(20, 0);
  putU16(&header[0], type);
  putU32(&header[4], STUN_COOKIE);
  std::memcpy(&header[8], tid, 12);
  if (key) {
    // MESSAGE-INTEGRITY: HMAC-SHA1 over everything before it, the length already counting it
    putU16(&header[2], uint16_t(body.size() + 24));
    Bytes all = header;
    all.insert(all.end(), body.begin(), body.end());
    uint8_t mac[20];
    hmacSha1(key->data(), key->size(), all.data(), all.size(), mac);
    uint8_t h[4];
    putU16(h, MESSAGE_INTEGRITY);
    putU16(h + 2, 20);
    body.insert(body.end(), h, h + 4);
    body.insert(body.end(), mac, mac + 20);
  }
  putU16(&header[2], uint16_t(body.size()));
  header.insert(header.end(), body.begin(), body.end());
  return header;
}

bool stunParse(const uint8_t* m, size_t n, StunMsg& out) {
  if (n < 20 || (m[0] & 0xC0) != 0 || getU32(m + 4) != STUN_COOKIE) return false;
  size_t end = 20 + getU16(m + 2);
  if (end > n) return false;
  out.type = getU16(m);
  out.tid = toHex(m + 8, 12);
  for (size_t o = 20; o + 4 <= end;) {
    uint16_t t = getU16(m + o);
    uint16_t l = getU16(m + o + 2);
    if (o + 4 + l > end) break;
    if (!out.attrs.count(t)) out.attrs[t] = Bytes(m + o + 4, m + o + 4 + l);
    o += 4 + l + (4 - l % 4) % 4;
  }
  return true;
}

std::optional<Candidate> xorDecode(const Bytes* v) {
  if (!v || v->size() < 8 || (*v)[1] != 1) return std::nullopt;
  uint8_t ip[4];
  for (int i = 0; i < 4; i++) ip[i] = uint8_t((*v)[4 + i] ^ ((STUN_COOKIE >> (24 - i * 8)) & 0xFF));
  return Candidate{ipString(ip), uint16_t(getU16(v->data() + 2) ^ (STUN_COOKIE >> 16)), false};
}

Bytes xorEncode(const Candidate& c) {
  Bytes v(8, 0);
  v[1] = 1;
  putU16(&v[2], uint16_t(c.port ^ (STUN_COOKIE >> 16)));
  uint8_t ip[4] = {0, 0, 0, 0};
  parseIPv4(c.address, ip);
  for (int i = 0; i < 4; i++) v[4 + i] = uint8_t(ip[i] ^ ((STUN_COOKIE >> (24 - i * 8)) & 0xFF));
  return v;
}

int stunError(const StunMsg& m) {
  const Bytes* v = m.attr(ERROR_CODE);
  return v && v->size() >= 4 ? ((*v)[2] & 7) * 100 + (*v)[3] : 0;
}

}  // namespace

/** One allocation on the TURN server; the other end is reached through channels (4-byte header). */
class TurnClient {
 public:
  struct Channel {
    uint16_t number;
    Candidate peer;
    bool ready = false;
  };

  TurnClient(DirectEndpoint& ep, std::string address, uint16_t port, std::string username, std::string password)
      : server{std::move(address), port, false}, ep_(ep), username_(std::move(username)), password_(std::move(password)) {}

  ~TurnClient() { close(); }

  Candidate server;
  std::optional<Candidate> relayed;
  std::optional<Candidate> mapped;

  void allocate(std::function<void(bool)> done) {
    Attrs attrs = {{REQUESTED_TRANSPORT, Bytes{17, 0, 0, 0}}, {LIFETIME, u32b(600)}};
    request(ALLOCATE, attrs, 0, [this, done](const StunMsg* res) {
      if (res) {
        relayed = xorDecode(res->attr(XOR_RELAYED_ADDRESS));
        mapped = xorDecode(res->attr(XOR_MAPPED_ADDRESS));
      }
      if (!relayed) return done(false);
      // allocations live 10 minutes, channels 10, permissions 5: refresh well before
      refreshTimer_ = ep_.loop().setTimer(120000, [this] {
        request(REFRESH, {{LIFETIME, u32b(600)}}, 0, [](const StunMsg*) {});
        for (auto& kv : channels_) if (kv.second.ready) channelBind(kv.second, [](bool) {});
      }, true);
      done(true);
    });
  }

  /** A channel to the other end's relayed address (also opens the permission for it). */
  void bind(const Candidate& peer) {
    std::string key = peer.address + ":" + std::to_string(peer.port);
    auto it = channels_.find(key);
    if (it == channels_.end()) {
      if (nextChannel_ > 0x7FFE) return;
      Channel ch{nextChannel_++, peer, false};
      it = channels_.emplace(key, ch).first;
      byNumber_[ch.number] = key;
    }
    if (it->second.ready) return;
    channelBind(it->second, [this, key](bool ok) {
      auto c = channels_.find(key);
      if (ok && c != channels_.end()) c->second.ready = true;
      if (!ok) ep_.log("direct: TURN channel failed");
    });
  }

  bool bound(const std::string& address, uint16_t port) const {
    auto it = channels_.find(address + ":" + std::to_string(port));
    return it != channels_.end() && it->second.ready;
  }

  /** The packet in a ChannelData message, or empty when there is no channel to that address. */
  Bytes wrap(const std::string& address, uint16_t port, const Bytes& packet) const {
    auto it = channels_.find(address + ":" + std::to_string(port));
    if (it == channels_.end() || !it->second.ready) return {};
    Bytes out(4 + packet.size());
    putU16(&out[0], it->second.number);
    putU16(&out[2], uint16_t(packet.size()));
    std::memcpy(&out[4], packet.data(), packet.size());
    return out;
  }

  /** A packet from the TURN server: true and the other end's packet, or false (handled here). */
  bool onMessage(const uint8_t* m, size_t n, Candidate& peer, Bytes& data) {
    if (n >= 4 && m[0] >= 0x40 && m[0] <= 0x7F) {
      auto key = byNumber_.find(getU16(m));
      size_t len = getU16(m + 2);
      if (key == byNumber_.end() || 4 + len > n) return false;
      peer = channels_.at(key->second).peer;
      data.assign(m + 4, m + 4 + len);
      return true;
    }
    StunMsg msg;
    if (!stunParse(m, n, msg)) return false;
    if (msg.type == DATA_INDICATION) {
      auto p = xorDecode(msg.attr(XOR_PEER_ADDRESS));
      const Bytes* d = msg.attr(DATA);
      if (!p || !d) return false;
      peer = *p;
      data = *d;
      return true;
    }
    auto it = pending_.find(msg.tid);
    if (it != pending_.end()) {
      auto cb = it->second.done;
      ep_.loop().cancel(it->second.timer);
      pending_.erase(it);
      cb(&msg);
    }
    return false;
  }

  void close() {
    if (closed_) return;
    ep_.loop().cancel(refreshTimer_);
    if (relayed && !key_.empty()) {
      // give the allocation back (sent once, no waiting)
      uint8_t tid[12];
      randomBytes(tid, 12);
      Attrs attrs = {{LIFETIME, u32b(0)}};
      addAuth(attrs);
      Bytes m = stunEncode(REFRESH, tid, attrs, &key_);
      ep_.transmitRaw(server.address, server.port, m.data(), m.size());
    }
    closed_ = true;
    auto pending = std::move(pending_);
    pending_.clear();
    for (auto& kv : pending) {
      ep_.loop().cancel(kv.second.timer);
      kv.second.done(nullptr);
    }
  }

 private:
  struct Pending {
    Bytes msg;
    int tries = 0;
    int timer = 0;
    std::function<void(const StunMsg*)> done;
  };

  void addAuth(Attrs& attrs) {
    if (realm_.empty()) return;
    attrs.push_back({USERNAME, Bytes(username_.begin(), username_.end())});
    attrs.push_back({REALM, Bytes(realm_.begin(), realm_.end())});
    attrs.push_back({NONCE, Bytes(nonce_.begin(), nonce_.end())});
  }

  void transaction(const uint8_t tid[12], Bytes msg, std::function<void(const StunMsg*)> done) {
    std::string key = toHex(tid, 12);
    pending_[key] = Pending{std::move(msg), 0, 0, std::move(done)};
    resend(key);
  }

  void resend(const std::string& key) {
    auto it = pending_.find(key);
    if (it == pending_.end()) return;
    Pending& p = it->second;
    if (closed_ || p.tries++ >= 4) {
      auto cb = p.done;
      pending_.erase(it);
      cb(nullptr);
      return;
    }
    ep_.transmitRaw(server.address, server.port, p.msg.data(), p.msg.size());
    p.timer = ep_.loop().setTimer(250.0 * p.tries, [this, key] { resend(key); });
  }

  /** A request, authenticated with the long-term credential once the server asks for it. */
  void request(uint16_t method, Attrs attrs, int attempt, std::function<void(const StunMsg*)> done) {
    if (attempt >= 4 || closed_) return done(nullptr);
    Attrs all = attrs;
    addAuth(all);
    uint8_t tid[12];
    randomBytes(tid, 12);
    Bytes msg = stunEncode(method, tid, all, realm_.empty() ? nullptr : &key_);
    transaction(tid, std::move(msg), [this, method, attrs, attempt, done](const StunMsg* answer) {
      if (!answer) return done(nullptr);
      if ((answer->type & 0x0110) == 0x0100) return done(answer);
      int code = stunError(*answer);
      if (code == 401 || code == 438) {
        // (new) realm and nonce: authenticate with the long-term credential
        if (const Bytes* r = answer->attr(REALM)) realm_.assign(r->begin(), r->end());
        if (const Bytes* nn = answer->attr(NONCE)) nonce_.assign(nn->begin(), nn->end());
        std::string k = username_ + ":" + realm_ + ":" + password_;
        key_.resize(16);
        md5(reinterpret_cast<const uint8_t*>(k.data()), k.size(), key_.data());
        return request(method, attrs, attempt + 1, done);
      }
      ep_.log("direct: TURN error " + std::to_string(code));
      done(nullptr);
    });
  }

  void channelBind(Channel& ch, std::function<void(bool)> done) {
    Bytes n(4, 0);
    putU16(n.data(), ch.number);
    request(CHANNEL_BIND, {{CHANNEL_NUMBER, n}, {XOR_PEER_ADDRESS, xorEncode(ch.peer)}}, 0, [done](const StunMsg* r) { done(r != nullptr); });
  }

  DirectEndpoint& ep_;
  std::string username_, password_, realm_, nonce_;
  Bytes key_;
  std::map<std::string, Pending> pending_;
  std::map<std::string, Channel> channels_;
  std::map<uint16_t, std::string> byNumber_;
  uint16_t nextChannel_ = 0x4000;
  int refreshTimer_ = 0;
  bool closed_ = false;
};

/* ------------------------------------------------ one connection */

struct DirectEndpoint::Peer {
  struct Path {
    std::string address;
    uint16_t port = 0;
    std::string kind;
    double rtt = 0;
  };
  struct Missing {
    double first, last;
    int tries;
  };
  struct Parity {
    uint8_t k = 0;
    uint32_t firstSeq = 0;
    uint16_t lens = 0;
    Bytes body;
  };
  struct Frame {
    uint32_t id;
    uint16_t count;
    std::vector<Bytes> parts;
    std::vector<bool> have;
    uint16_t got = 0;
    size_t bytes = 0, reserved = 0;
    bool key;
    bool independent = false;
    double ts, capture, first;
    // when its first packet came, and how big that was; clean: nothing of it came again or was rebuilt (then its
    // packets' arrival shows how fast the line is)
    double start = 0;
    size_t firstBytes = 0;
    bool clean = true;
    std::map<uint16_t, Parity> fec; // by the group's first index
    // UDP: the number of its first packet (its packets are numbered one after the other) – what is still
    // missing of it, by number: asked for again, or forgotten when the frame is given up
    uint32_t seq0 = 0;
    bool numbered = false;
  };

  std::string id;
  uint32_t session;
  Bytes secret;
  X25519 kp = X25519::generate();
  std::unique_ptr<Aead> sendKey, recvKey;
  std::string aead; // what they are: kAes128Gcm or kChaCha20Poly1305
  uint64_t counter = 0;
  std::string state = "new";
  std::optional<Path> path; // the way in use (see routes)
  std::vector<Candidate> cands;
  Routes routes;          // every way to the other end, and which one is the best
  double lookingFrom = 0; // since when they are asked
  double lastRecv = 0, lastSent = 0;
  // the last answer to this side's pings (the sharer: the viewer's last ping) – or until when the first one may take
  double heardAt = 0;
  Rinfo from;      // where its last packet came from
  Rinfo mediaFrom; // … and the picture's last one
  std::optional<Candidate> publicAddr;
  uint16_t serverPort = 0; // the server's UDP port (0: not used)
  int regTimer = 0, regTries = 0, failTimer = 0;
  double regAt = -1e9; // when it was registered once more, for want of an answer (on the way in use; at the start)
  std::function<void()> onRegistered;
  bool tcpOnly = false;
  std::unique_ptr<WebSocket> tcp;
  bool tcpReady = false;
  int tcpGen = 0;
  double tcpAt = -1e9;
  // sending (pacing)
  std::optional<OutgoingFrame> active, latest;
  uint32_t nextIndependentSeq = 0;
  size_t index = 0, parityFirst = 0;
  unsigned group = 0;
  bool parityDue = false;
  std::deque<OutgoingFrame> history;
  size_t historyBytes = 0;
  std::deque<Bytes> repairs;
  // the last packet of the frame sent last (UDP): sent once more when nothing follows it for a while – the
  // viewer sees a lost packet only from the gap before the next one, and the next frame may be a second away
  uint32_t tailSeq = 0;
  double tailAt = 0;
  bool tailDue = false;
  uint64_t droppedVideo = 0, droppedAudio = 0;
  bool opusAudio = false; // (host) its sound: Opus packets only (else FLAC only)
  bool quiet = false;     // (host) neither picture nor sound
  std::deque<std::pair<uint8_t, std::shared_ptr<const Bytes>>> out; // (type, payload)
  // The packets in `out` are every viewer's (ring_) and carry the common number. On its way each gets this viewer's own
  // one: only what really goes to it over UDP takes a number, so a gap is a loss – not a frame that went through the
  // WebSocket meanwhile. `numbers`: from which number on the common one is how far ahead (for what is asked for again).
  struct Ahead {
    uint32_t from, by;
  };
  uint32_t nextSeq = 0;
  std::deque<Ahead> numbers;
  double fecUntil = 0, fecLoss = 0; // parity for this viewer: while it loses packets (and a while after)
  size_t outBytes = 0;
  double tokens = 0, lastFill = nowMs();
  uint64_t sentBytes = 0;
  bool dropping = false;
  uint32_t wholeSeq = 0;
  uint64_t tcpDrops = 0; // times frames started to be dropped (the WebSocket path)
  // the WebSocket path, sending: the parts of the frame on its way that are not in the socket yet (given to it
  // while little waits there – see pumpParts)
  std::deque<Bytes> partsOut;
  size_t partsOutBytes = 0, partsLow = kPartsLowMin;
  bool partsGiven = false;
  uint64_t tcpGiven = 0, tcpPicture = 0; // bytes the socket got; … up to the end of the picture's newest part (see giveTcp)
  // the WebSocket path, receiving: the frame coming in parts, its next part, and the bytes of it so far
  std::optional<uint32_t> partsFrame;
  uint16_t partsNext = 0;
  size_t partsBytes = 0;
  // an older sharer: the numbers its frames through the WebSocket took since the last packet over UDP
  uint64_t wholeNumbers = 0;
  // the WebSocket path to a viewer that confirms its frames (ACK): the frames still on their way – a
  // queue anywhere between (the server, its proxy, the sockets) shows as frames confirmed late
  struct Sent {
    uint32_t id;
    double at;
    bool key;
    size_t bytes;
    uint64_t delivered; // the bytes confirmed when it was sent, and since when they were (see onAck)
    double deliveredAt;
  };
  std::deque<Sent> inFlight;
  bool acks = false;
  uint64_t acked = 0; // the picture's bytes confirmed, the last at ackedAt
  double ackedAt = 0;
  std::vector<double> deliveryKbps; // what the confirmations showed the line to carry since the last report
  double keyAsked = -1e9; // when a keyframe was last asked for this viewer (while frames are dropped)
  double ackMin[2] = {1e9, 1e9}; // the least time a frame took to be confirmed, in two 5 s windows: the path itself
  double ackWindowAt = 0;
  // receiving video (viewer)
  std::optional<uint32_t> expect;
  std::map<uint32_t, Missing> missing;
  std::set<uint32_t> rebuilt; // rebuilt from parity before their gap was seen: not to be asked for
  std::map<uint32_t, Frame> frames;
  std::deque<uint32_t> refused; // frames turned away when their first packet came: the rest of them too
  bool fitsFrame(size_t bytes) const {
    // Includes whole WebSocket frames and the worst-case payload of UDP frames.
    // FEC has disjoint groups, so cannot retain more than one extra MTU per part.
    // Room for two of the biggest frames: the next one comes while the last one waits for a lost packet.
    if (frames.size() >= 64) return false;
    for (const auto& entry : frames) bytes += entry.second.reserved;
    return bytes <= 2 * (kMaxFrame + kMaxData);
  }
  std::optional<uint32_t> next;
  uint32_t minNext = 0;
  double waitSince = 0, lastPli = -1e9;
  bool nackPending = false;
  struct Stats {
    uint64_t packets = 0, lost = 0, recovered = 0, nacks = 0, skips = 0, bytes = 0, frames = 0;
    double at = 0;
  } stats, prevStats;
  bool havePrev = false;
  struct Clock {
    double rtt = NaN, offset = NaN;
    std::deque<std::pair<double, double>> samples; // rtt, offset
  } clock;
  double lastPing = 0, lastReport = 0;
  // viewer: what the line does, for the report – how fast a frame's packets arrived (kbit/s), how long frames
  // waited in a queue on the way (ms: the time a frame's first packet took, less the least it took lately)
  std::vector<double> burstKbps, queueMs;
  double owdMin[2] = {1e9, 1e9}, owdWindowAt = 0;
  bool burstReported = false;
  // host: this viewer's line, from its reports – how fast its packets go (UDP, bit/s; set for the path's kind),
  // and the most the encoder may send it (kbit/s; 0: no limit below the target)
  double pace = 0, capKbps = 0, capHold = 0, adaptAt = 0, lineKbps = 0;
  std::string paceKind, capKind;
  uint64_t tcpDropsAt = 0;
  // host: what went to this viewer (sealed, on the way: headers, parity, what was sent again too), the sound's
  // part of it, and the picture's own bytes – what a byte of the picture costs on the way (see adapt)
  uint64_t wireSent = 0, wireSentAt = 0, audioWire = 0, audioWireAt = 0, videoGiven = 0, videoGivenAt = 0;
  // what must arrive whole (bulk.h). Its bytes count in none of the numbers above: they say nothing of the picture's line
  std::unique_ptr<Bulk> bulk;
  double bulkAt = -1;      // when it has something to do again (-1: nothing)
  bool bulkBehind = false; // … as soon as the picture's packets are gone
  double mediaAt = -1e9;   // when the picture, the sound or the mouse last used the line (either way)
  size_t bulkBelow = 0;    // bulkRoom is asked for: when less than this waits
  bool bulkBroken = false;
  int bulkGot = 0;         // packets since its last turn
  std::deque<std::pair<Bulk::Stream, Bytes>> bulkIn; // the records that came, until they are handed on (see pumpBulks)

  uint8_t sendDir(DirectEndpoint::Role r) const { return r == DirectEndpoint::Role::Host ? 1 : 2; }
  uint8_t recvDir(DirectEndpoint::Role r) const { return r == DirectEndpoint::Role::Host ? 2 : 1; }
};

namespace {

using FrameIt = std::map<uint32_t, DirectEndpoint::Peer::Frame>::iterator;

/** A lossless sound packet (see AudioRing::push: [rate word] header, the frame, the frame before it again): its
 *  length without the frame before it. */
size_t withoutPrevious(int sub, const uint8_t* d, size_t n) {
  if (!(sub & 8)) return n;
  const size_t prefix = sub & 4 ? 4 : 0;
  if (n < prefix + 2) return n;
  const size_t current = size_t(d[prefix] | d[prefix + 1] << 8) & 0x3fff;
  return current && prefix + 2 + current <= n ? prefix + 2 + current : n;
}

/** Packets seq0 .. seq0+count-1 (a frame's): the ones still missing are not asked for again. */
void forgetSeqs(DirectEndpoint::Peer& p, uint32_t seq0, uint32_t count) {
  if (p.missing.empty() || !count) return;
  const uint32_t end = seq0 + count;
  if (end > seq0) {
    p.missing.erase(p.missing.lower_bound(seq0), p.missing.lower_bound(end));
  } else { // (the numbers wrap around)
    p.missing.erase(p.missing.lower_bound(seq0), p.missing.end());
    p.missing.erase(p.missing.begin(), p.missing.lower_bound(end));
  }
}

/** A frame given up (skipped, replaced by a newer picture, or too old): what is still missing of it is not
 *  asked for again. */
FrameIt dropFrame(DirectEndpoint::Peer& p, FrameIt it) {
  const DirectEndpoint::Peer::Frame& f = it->second;
  if (f.numbered && f.got < f.count) forgetSeqs(p, f.seq0, f.count);
  return p.frames.erase(it);
}

bool wasRefused(const DirectEndpoint::Peer& p, uint32_t frameId) {
  return std::find(p.refused.begin(), p.refused.end(), frameId) != p.refused.end();
}

/** The frame cannot be taken (no room): nor the rest of its packets – a frame missing its first ones would
 *  hold its room and never be whole (those packets came, they are not asked for again). */
void refuse(DirectEndpoint::Peer& p, uint32_t frameId) {
  if (wasRefused(p, frameId)) return;
  p.refused.push_back(frameId);
  if (p.refused.size() > 16) p.refused.pop_front();
}

/** An independent frame newer than the incomplete ones waiting takes their place when there is no room for
 *  it: a newer whole picture is worth more than an older one still missing packets. */
void makeRoom(DirectEndpoint::Peer& p, uint32_t frameId, size_t reserved) {
  while (!p.fitsFrame(reserved) || p.frames.size() >= 4) {
    FrameIt oldest = p.frames.end();
    for (FrameIt it = p.frames.begin(); it != p.frames.end(); ++it) {
      const auto& f = it->second;
      if (!f.independent || f.got == f.count || int32_t(frameId - f.id) <= 0) continue;
      if (oldest == p.frames.end() || int32_t(f.id - oldest->first) < 0) oldest = it;
    }
    if (oldest == p.frames.end()) return;
    dropFrame(p, oldest);
  }
}

}  // namespace

/* ------------------------------------------------ the endpoint */

DirectEndpoint::DirectEndpoint(Loop& loop, Role role, std::string serverHost, std::string tcpUrl, WebSocketFactory ws, Events events)
    : loop_(loop), role_(role), serverHost_(std::move(serverHost)), tcpUrl_(std::move(tcpUrl)), wsFactory_(std::move(ws)), ev_(std::move(events)),
      ring_(RING), ringSeq_(RING, 0) {}

DirectEndpoint::~DirectEndpoint() { close(); }

bool DirectEndpoint::open() {
  if (!socket_.open()) return false;
  loop_.watch(socket_.handle(), [this] { onReadable(); });
  tickTimer_ = loop_.setTimer(5, [this] { tick(); }, true);
  return true;
}

void DirectEndpoint::close() {
  if (closed_) return;
  closed_ = true;
  *alive_ = false;
  std::vector<std::string> ids;
  for (auto& kv : peers_) ids.push_back(kv.first);
  for (auto& id : ids) removePeer(id);
  loop_.cancel(tickTimer_);
  loop_.cancel(bulkTimer_);
  if (turn_) turn_->close();
  turn_.reset();
  if (socket_.valid()) loop_.unwatch(socket_.handle());
  socket_.close();
}

DirectEndpoint::Peer* DirectEndpoint::bySession(uint32_t s) {
  for (auto& kv : peers_) if (kv.second->session == s) return kv.second.get();
  return nullptr;
}

void DirectEndpoint::onReadable() {
  static thread_local std::vector<uint8_t> buf(65536);
  bool more = true;
  for (int i = 0; i < 256; i++) {
    Rinfo from;
    int n = socket_.recvFrom(buf.data(), buf.size(), from.address, from.port);
    if (n < 0) {
      more = false;
      break;
    }
    onMessage(buf.data(), size_t(n), from);
    if (closed_) return;
  }
  // (packets of files take only the time that is left: while others still wait here to be read – the picture's, the
  // mouse's among them – no more than a few go out)
  pumpBulks(more ? kBulkPackets / 4 : kBulkPackets);
}

void DirectEndpoint::resolveServer(uint16_t port, std::function<void(bool)> done) {
  if (server_ && server_->port == port) return done(true);
  std::string host = serverHost_;
  std::weak_ptr<bool> alive = alive_;
  std::thread([this, host, port, done, alive] {
    std::string ip = resolveIPv4(host);
    loop_.post([this, ip, port, done, alive] {
      if (alive.expired() || !*alive.lock()) return;
      if (!ip.empty()) server_ = Candidate{ip, port, false};
      done(!ip.empty());
    });
  }).detach();
}

/** Registers at the server (public address, relay); repeated so the NAT mapping stays open. */
void DirectEndpoint::registerPeer(const std::string& id, std::function<void()> done) {
  auto it = peers_.find(id);
  if (it == peers_.end() || !server_) return done();
  Peer* p = it->second.get();
  auto sendReg = [this, id] {
    auto pi = peers_.find(id);
    if (pi == peers_.end() || !server_) return;
    Bytes r = registration(role_ == Role::Host ? 1 : 2, pi->second->session, pi->second->secret);
    socket_.sendTo(server_->address, server_->port, r.data(), r.size());
  };
  auto finished = std::make_shared<bool>(false);
  auto finish = [done, finished] {
    if (*finished) return;
    *finished = true;
    done();
  };
  p->onRegistered = [this, id, sendReg, finish] {
    auto pi = peers_.find(id);
    if (pi == peers_.end()) return;
    loop_.cancel(pi->second->regTimer);
    pi->second->regTimer = loop_.setTimer(15000, sendReg, true);
    finish();
  };
  p->regTries = 0;
  p->regAt = nowMs();
  p->regTimer = loop_.setTimer(kRegisterMs, [this, id, sendReg, finish] {
    auto pi = peers_.find(id);
    if (pi == peers_.end()) return finish();
    Peer& q = *pi->second;
    if (q.publicAddr) return;
    if (++q.regTries >= kRegisterWait) finish(); // (its answer may still come: used then)
    pi = peers_.find(id);
    if (pi == peers_.end() || pi->second.get() != &q) return;
    if (q.regTries > kRegisterTries) return loop_.cancel(q.regTimer); // (seldom from now on: see look)
    q.regAt = nowMs();
    sendReg();
  }, true);
  sendReg();
}

/** One TURN allocation per endpoint, shared by all connections. */
void DirectEndpoint::ensureTurn(const TurnInfo& info, std::function<void()> done) {
  if (turnState_ == 2) return done();
  turnWaiters_.push_back(std::move(done));
  if (turnState_ == 1) return;
  turnState_ = 1;
  std::weak_ptr<bool> alive = alive_;
  std::thread([this, info, alive] {
    std::string ip = resolveIPv4(info.host);
    loop_.post([this, ip, info, alive] {
      if (alive.expired() || !*alive.lock()) return;
      auto finish = [this, alive](bool ok) {
        if (!ok) {
          log("direct: no TURN allocation");
          if (turn_) turn_->close();
          // dropped after this call returns (it comes from inside the TURN client)
          std::shared_ptr<TurnClient> gone(turn_.release());
          loop_.post([gone] {});
        }
        turnState_ = ok ? 2 : 0; // a failure: the next connection tries again
        auto waiters = std::move(turnWaiters_);
        turnWaiters_.clear();
        for (auto& w : waiters) w();
      };
      if (ip.empty()) return finish(false);
      turn_.reset(new TurnClient(*this, ip, info.port, info.username, info.credential));
      turn_->allocate(finish);
    });
  }).detach();
}

void DirectEndpoint::addPeer(const std::string& id, const PeerInfo& info, std::function<void(bool, Offer)> done) {
  removePeer(id);
  auto p = std::make_unique<Peer>();
  p->id = id;
  p->session = info.session;
  p->secret = base64Decode(info.secret);
  if (!forceTurn) p->serverPort = info.port;
  Peer* peer = p.get();
  peers_[id] = std::move(p);
  // the server's UDP port and the TURN server, side by side
  auto left = std::make_shared<int>(2);
  auto step = [this, id, peer, left, done] {
    if (--*left > 0) return;
    auto it = peers_.find(id);
    if (it == peers_.end() || it->second.get() != peer) return done(false, {});
    bool forced = forceRelay || forceTurn || forceTcp;
    Offer o;
    o.pub = base64Encode(peer->kp.pub.data(), 32);
    o.tcp = forceTcp; // (as a browser: the other end reaches this one only in the WebSocket)
    o.aead = aeadList();
    if (!forced) for (const std::string& ip : localIPv4()) o.cands.push_back({ip, socket_.port(), false});
    // the public address: from the server's UDP port, or from the TURN server
    std::optional<Candidate> pub = peer->publicAddr;
    if (!pub && turn_ && turn_->mapped) pub = turn_->mapped;
    if (pub && !forced) o.cands.push_back({pub->address, pub->port, false});
    if (turn_ && turn_->relayed) o.cands.push_back({turn_->relayed->address, turn_->relayed->port, true});
    if (o.cands.size() > MAX_CANDS) o.cands.resize(MAX_CANDS);
    done(true, o);
  };
  if (info.port && !forceTurn) {
    resolveServer(info.port, [this, id, step](bool ok) {
      if (!ok) {
        log("direct: the server's address was not found");
        auto it = peers_.find(id);
        if (it != peers_.end()) it->second->regTries = kRegisterTries + 1; // (looked for again: see look)
        return step();
      }
      registerPeer(id, step);
    });
  } else {
    step();
  }
  if (info.turn && !forceRelay) ensureTurn(*info.turn, step);
  else step();
}

void DirectEndpoint::connectPeer(const std::string& id, const Offer& other, const Bytes& psk) {
  auto it = peers_.find(id);
  if (it == peers_.end()) return;
  Peer& p = *it->second;
  Keys keys;
  const std::string aead = chooseAead(aeadList(), other.aead); // (two apps: AEGIS-128L; with a browser: ChaCha20-Poly1305)
  if (!deriveKeys(p.kp, base64Decode(other.pub), p.session, keys, psk, aead)) {
    setState(p, "failed");
    return;
  }
  bool host = role_ == Role::Host;
  const uint8_t* send = host ? keys.toViewer.data() : keys.toHost.data();
  const uint8_t* recv = host ? keys.toHost.data() : keys.toViewer.data();
  if (aead == kChaCha20Poly1305) {
    p.sendKey.reset(new ChaCha20Poly1305(send));
    p.recvKey.reset(new ChaCha20Poly1305(recv));
  } else if (aead == kAegis128L) {
    p.sendKey.reset(new Aegis128L(send));
    p.recvKey.reset(new Aegis128L(recv));
  } else {
    p.sendKey.reset(new AesGcm(send));
    p.recvKey.reset(new AesGcm(recv));
  }
  p.aead = aead;
  keys = Keys();
  p.tcpOnly = other.tcp; // a browser: only the WebSocket reaches it
  p.cands = other.cands;
  // the other end's TURN address is reached through our own allocation
  for (const Candidate& c : p.cands) if (c.turn && turn_) turn_->bind(c);
  p.state = "connecting";
  const double t = nowMs();
  p.lookingFrom = t;
  p.routes.clear();
  for (const Candidate& c : p.cands) p.routes.add(c.address, c.port, c.turn ? Routes::By::Turn : Routes::By::Direct, isPrivate(c.address), t);
  if (server_) p.routes.add(server_->address, server_->port, Routes::By::Relay, false, t);
  p.routes.add("tcp:" + std::to_string(p.session), 0, Routes::By::Tcp, false, t);
  p.routes.search(t, 10000);
  p.failTimer = loop_.setTimer(8000, [this, id] {
    auto pi = peers_.find(id);
    if (pi == peers_.end() || pi->second->state != "connecting") return;
    Peer& q = *pi->second;
    // what could be reached, for the page to explain
    Json diag = Json::object();
    diag.set("server", bool(q.publicAddr)).set("turn", bool(turn_ && turn_->relayed)).set("tcp", q.tcpReady).set("remote", int(q.cands.size()));
    setState(q, "failed", diag);
  });
}

/** The WebSocket path: the server passes the packets to the other end. */
void DirectEndpoint::openTcp(Peer& p) {
  double t = nowMs();
  if (tcpUrl_.empty() || p.tcp || !wsFactory_ || t - p.tcpAt < 3000) return;
  p.tcpAt = t;
  int gen = ++p.tcpGen;
  std::string id = p.id;
  std::weak_ptr<bool> alive = alive_;
  // the events come from the socket's threads: onto the loop, and only for this very socket
  auto onLoop = [this, alive, id, gen](std::function<void(Peer&)> fn) {
    loop_.post([this, alive, id, gen, fn] {
      if (alive.expired() || !*alive.lock()) return;
      auto it = peers_.find(id);
      if (it == peers_.end() || it->second->tcpGen != gen || !it->second->tcp) return;
      fn(*it->second);
    });
  };
  WebSocketEvents ev;
  int role = role_ == Role::Host ? 1 : 2;
  ev.open = [onLoop, role] {
    onLoop([role](Peer& q) {
      uint8_t n[8];
      randomBytes(n, 8);
      std::string nonce = toHex(n, 8);
      std::string text = "tcp:" + std::to_string(q.session) + ":" + std::to_string(role) + ":" + nonce;
      Bytes mac = hmac16(q.secret, reinterpret_cast<const uint8_t*>(text.data()), text.size());
      Json auth = Json::object();
      auth.set("session", double(q.session)).set("role", role).set("nonce", nonce).set("mac", base64Encode(mac.data(), mac.size()));
      q.tcp->sendText(auth.dump());
    });
  };
  ev.text = [onLoop](std::string text) {
    if (text == "ok") onLoop([](Peer& q) { q.tcpReady = true; });
  };
  ev.binary = [this, onLoop](const uint8_t* d, size_t n) {
    auto data = std::make_shared<Bytes>(d, d + n);
    onLoop([this, data](Peer& q) {
      Rinfo from{"tcp:" + std::to_string(q.session), 0, true, false};
      onMessage(data->data(), data->size(), from);
      if (!closed_) pumpBulks(kBulkPackets);
    });
  };
  ev.closed = [onLoop] {
    onLoop([](Peer& q) {
      q.tcp.reset();
      q.tcpReady = false;
      q.inFlight.clear(); // (what went in it is never confirmed)
      q.partsOut.clear();
      q.partsOutBytes = 0;
      q.partsFrame.reset();
    });
  };
  p.tcpReady = false;
  p.inFlight.clear();
  p.partsOut.clear();
  p.partsOutBytes = 0;
  p.partsFrame.reset();
  p.tcp = wsFactory_(tcpUrl_, ev);
}

void DirectEndpoint::removePeer(const std::string& id) {
  auto it = peers_.find(id);
  if (it == peers_.end()) return;
  Peer& p = *it->second;
  if (p.path) {
    uint8_t b = 0;
    send(p, BYE, &b, 1);
  }
  if (p.tcp) p.tcp->close();
  loop_.cancel(p.regTimer);
  loop_.cancel(p.failTimer);
  peers_.erase(it);
}

void DirectEndpoint::setState(Peer& p, const std::string& state, const Json& diag) {
  p.state = state;
  if (!ev_.state) return;
  Json info = Json::object();
  info.set("state", state);
  info.set("path", p.path ? Json(p.path->kind) : Json());
  info.set("rtt", p.path ? Json(p.path->rtt) : Json());
  if (!p.aead.empty()) info.set("aead", p.aead);
  if (!diag.isNull()) info.set("diag", diag);
  ev_.state(p.id, info);
}

/* ---- sending packets */

/** Into the WebSocket – which says only how much waits in it altogether: how much of that came after the picture's newest
 *  part (files' packets, confirmations, the sound) is counted here. */
void DirectEndpoint::giveTcp(Peer& p, const Bytes& packet, bool picture) {
  p.tcp->sendBinary(packet.data(), packet.size());
  p.tcpGiven += packet.size() + 14; // (with a message's own head, at most)
  if (picture) p.tcpPicture = p.tcpGiven;
}

/** What still waits here of the picture, and before it in the line. */
size_t DirectEndpoint::pictureWaits(const Peer& p) const {
  const uint64_t buffered = p.tcp->bufferedAmount(), after = p.tcpGiven - p.tcpPicture;
  return p.partsOutBytes + size_t(buffered > after ? buffered - after : 0);
}

void DirectEndpoint::transmit(const Bytes& packet, const std::string& address, uint16_t port) {
  if (address.compare(0, 4, "tcp:") == 0) {
    Peer* p = bySession(uint32_t(std::stoul(address.substr(4))));
    // (control messages: always – what waits in the socket is kept small by the frames' parts, see pumpParts)
    if (p && p->tcp && p->tcpReady && p->tcp->bufferedAmount() < 2 * kTcpQueueMax) giveTcp(*p, packet, false);
    return;
  }
  if (!socket_.valid()) return;
  if (turn_) {
    Bytes wrapped = turn_->wrap(address, port, packet);
    if (!wrapped.empty()) {
      socket_.sendTo(turn_->server.address, turn_->server.port, wrapped.data(), wrapped.size());
      return;
    }
  }
  socket_.sendTo(address, port, packet.data(), packet.size());
}

void DirectEndpoint::sendTo(Peer& p, const std::string& address, uint16_t port, uint8_t type, const uint8_t* payload, size_t n) {
  if (!p.sendKey) return;
  Bytes packet = seal(*p.sendKey, p.sendDir(role_), type, p.session, ++p.counter, payload, n);
  transmit(packet, address, port);
}

void DirectEndpoint::send(Peer& p, uint8_t type, const uint8_t* payload, size_t n) {
  if (!p.path) return;
  p.lastSent = nowMs();
  if (type == BULK || type == BULK_ACK) return sendTo(p, p.path->address, p.path->port, type, payload, n);
  p.wireSent += n + kHeader + kTag;
  if (type == MEDIA && n && payload[0] == 1) p.audioWire += n + kHeader + kTag;
  if (type == MEDIA || type == INPUT) p.mediaAt = p.lastSent;
  sendTo(p, p.path->address, p.path->port, type, payload, n);
}

/* ---- finding a path */

/** The ways to the other end: asks the ones that are due (routes.h says which), and takes another one when it is
 *  better or the one in use died. */
void DirectEndpoint::look(Peer& p, double t) {
  const double since = t - p.lookingFrom;
  const bool tcpNow = forceTcp || p.tcpOnly, forced = forceRelay || forceTurn || tcpNow;
  auto usable = [&](const Routes::Route& r) {
    switch (r.by) {
      case Routes::By::Direct: return !forced;
      // (through somebody else only after a moment: most of the time the other end answers directly by then)
      case Routes::By::Relay: return forceRelay || (!forced && !directOnly && since > 500);
      case Routes::By::Turn: return (forceTurn || (!forced && !directOnly && since > 800)) && turn_ && turn_->bound(r.address, r.port);
      default: return (tcpNow || (!forced && !directOnly)) && p.tcp && p.tcpReady;
    }
  };
  // no UDP gets through (yet, or any more): the WebSocket (opened once, asked like the others)
  if (!tcpUrl_.empty() && (tcpNow || (!forced && !directOnly && since > 1500 && !p.routes.udpAnswers(t)))) openTcp(p);
  std::vector<Routes::Ask> asks;
  const Routes::Change change = p.routes.tick(t, usable, asks);
  for (const Routes::Ask& a : asks) sendTo(p, a.address, a.port, PROBE, a.id.data(), a.id.size());
  // the way in use is silent: perhaps this computer's address changed – the server's relay has to know the new one. Or
  // the server's port has not answered yet at all (its name may not have been found either)
  if (p.serverPort && (p.publicAddr ? p.routes.silent(t) && t - p.regAt > 1000 : p.regTries > kRegisterTries && t - p.regAt > kRegisterLaterMs)) {
    p.regAt = t;
    resolveServer(p.serverPort, [this, id = p.id, session = p.session](bool ok) {
      auto it = peers_.find(id);
      if (!ok || it == peers_.end() || it->second->session != session) return;
      const Bytes r = registration(role_ == Role::Host ? 1 : 2, session, it->second->secret);
      socket_.sendTo(server_->address, server_->port, r.data(), r.size());
    });
  }
  const Routes::Route* used = p.routes.used();
  if (change != Routes::Change::None || (used && p.path && p.path->kind != used->kind())) moved(p, change, t);
}

/** Another way is the one in use (or what it is turned out differently): the app hears of it. */
void DirectEndpoint::moved(Peer& p, Routes::Change why, double t) {
  const Routes::Route* used = p.routes.used();
  if (!used) return;
  p.path = Peer::Path{used->address, used->port, used->kind(), used->rtt()};
  if (p.bulk) {
    p.bulk->moved();
    p.bulkAt = t;
    scheduleBulk();
  }
  if (p.state != "connected") {
    loop_.cancel(p.failTimer);
    p.heardAt = t + 4000; // (the other end may still be looking for its own way)
    setState(p, "connected");
    return;
  }
  if (!ev_.state) return;
  Json info = Json::object();
  info.set("state", "connected").set("path", p.path->kind).set("rtt", p.path->rtt).set("aead", p.aead);
  if (why == Routes::Change::Dead) info.set("gap", true); // (what was on its way is lost)
  ev_.state(p.id, info);
}

void DirectEndpoint::onProbeAck(Peer& p, const uint8_t* body, size_t n) {
  if (n < 8) return;
  const double t = nowMs();
  const Routes::Change change = p.routes.answered(body, t);
  if (change != Routes::Change::None) moved(p, change, t);
}

/* ---- receiving */

void DirectEndpoint::onMessage(const uint8_t* msg, size_t n, const Rinfo& from) {
  if (n < 1 || closed_) return;
  if (turn_ && !from.tcp && !from.turn && from.address == turn_->server.address && from.port == turn_->server.port) {
    // through the TURN server: the other end's packet, as if it came from its relayed address
    Candidate peer;
    Bytes data;
    if (turn_->onMessage(msg, n, peer, data) && !data.empty() && data[0] == PEER) onMessage(data.data(), data.size(), Rinfo{peer.address, peer.port, false, true});
    return;
  }
  if (msg[0] == REG_ACK) {
    if (n < 37 || msg[14] != 4 || !server_ || from.address != server_->address) return;
    Peer* p = bySession(getU32(msg + 2));
    if (!p) return;
    Bytes mac = hmac16(p->secret, msg, 21);
    if (std::memcmp(mac.data(), msg + 21, 16) != 0) return;
    const bool late = !p->publicAddr && p->sendKey;
    p->publicAddr = Candidate{ipString(msg + 15), getU16(msg + 19), false};
    if (late) {
      // (it did not answer at the start: from now on the server passes our packets on – as soon as it knows the other
      // end too, which asks it as often)
      const double t = nowMs();
      p->routes.add(server_->address, server_->port, Routes::By::Relay, false, t);
      p->routes.search(t, 2 * kRegisterLaterMs);
    }
    if (p->onRegistered) {
      auto cb = std::move(p->onRegistered);
      p->onRegistered = nullptr;
      cb();
    }
    return;
  }
  if (msg[0] != PEER || n < kHeader + kTag) return;
  // Only a viewer takes a packet bigger than the MTU: the sharer's picture over the WebSocket. Anything
  // else that big is dropped before it is decrypted (a viewer sending 64 MiB messages would otherwise
  // make the sharer authenticate each one on this thread before throwing it away).
  // (And what must arrive whole: over the WebSocket in bigger pieces, both ways – only where it was agreed on.)
  const bool bulk = msg[1] == BULK || msg[1] == BULK_ACK;
  if (n > kMtu && (bulk ? !from.tcp || n > kBulkPiece + Bulk::kHead + kTag + kHeader
                        : role_ != Role::Viewer || !from.tcp || (msg[1] != MEDIA && msg[1] != PART) || n > kPart + kMediaHeader + kTag + kHeader)) return;
  Peer* pp = bySession(getU32(msg + 2));
  if (!pp || !pp->recvKey || (bulk && !pp->bulk)) return;
  Peer& p = *pp;
  Bytes body;
  if (!unseal(*p.recvKey, p.recvDir(role_), msg, n, body)) return;
  if (dropIncoming && dropIncoming(msg[1], body.data(), body.size())) return; // (tests)
  double t = nowMs();
  p.lastRecv = t;
  if (!from.tcp && !from.turn && !(from == p.from) && !(server_ && from.address == server_->address && from.port == server_->port)) {
    // (from an address nobody told: another network, or a router with a port of its own for every address – that is
    // where the other end is reached from now on, if it answers there)
    p.routes.came(from.address, from.port, Routes::By::Direct, isPrivate(from.address), t);
  }
  p.from = from;
  if ((msg[1] == MEDIA || msg[1] == FEC) && !(from == p.mediaFrom)) {
    // the picture takes another way: what its packets took on the earlier one says nothing of a queue on this one
    p.mediaFrom = from;
    p.owdMin[0] = p.owdMin[1] = 1e9;
  }
  if (!bulk) p.stats.bytes += n;
  if (msg[1] == MEDIA || msg[1] == PART || msg[1] == INPUT) p.mediaAt = t;
  switch (msg[1]) {
    case PROBE:
      if (body.size() >= 8) sendTo(p, from.address, from.port, PROBE_ACK, body.data(), 8);
      break;
    case PROBE_ACK:
      onProbeAck(p, body.data(), body.size());
      break;
    case MEDIA:
      // (a frame in parts: its first one – the others are PART packets)
      if (role_ == Role::Viewer && !(body.size() >= kMediaHeader && (body[1] & PARTS) && getU16(body.data() + 12) != 0))
        onMedia(p, body.data(), body.size(), t);
      break;
    case PART:
      if (role_ == Role::Viewer && from.tcp && body.size() >= kMediaHeader && (body[1] & PARTS) && getU16(body.data() + 12) > 0)
        onMedia(p, body.data(), body.size(), t);
      break;
    case FEC:
      if (role_ == Role::Viewer) onFec(p, body.data(), body.size(), t);
      break;
    case NACK:
      if (role_ == Role::Host) onNack(p, body.data(), body.size());
      break;
    case PLI:
      // (an independent frame still on its way to this viewer is the whole picture it asks for)
      if (role_ == Role::Host && ev_.keyframe && !p.active && !p.latest) ev_.keyframe(p.id);
      break;
    case ACK:
      if (role_ == Role::Host) onAck(p, body.data(), body.size(), t);
      break;
    case PING:
      p.heardAt = std::max(p.heardAt, t);
      if (body.size() >= 8) {
        uint8_t pong[16];
        std::memcpy(pong, body.data(), 8);
        putF64(pong + 8, t);
        send(p, PONG, pong, 16);
      }
      break;
    case PONG:
      if (body.size() >= 16) onPong(p, getF64(body.data()), getF64(body.data() + 8), t);
      break;
    case REPORT: {
      Json r = Json::parse(std::string(body.begin(), body.end()));
      if (!r.isObject()) break;
      if (role_ == Role::Host) {
        // parity follows the viewer's losses (before any recovery): on while it loses, ten seconds after – not
        // for the losses of a queue that overflowed (the line was too slow: parity would make it slower still)
        double loss = r["lossRaw"].num(0);
        if (loss >= 0.1 && r["qd"].num(0) <= 40 && r["qdMax"].num(0) <= 100) {
          p.fecUntil = t + 10000;
          p.fecLoss = loss;
        }
        adapt(p, r, t);
        r.set("capKbps", p.capKbps);
        if (p.pace > 0) r.set("paceMbps", std::round(p.pace / 1e5) / 10);
      }
      r.set("droppedVideo", double(p.droppedVideo)).set("droppedAudio", double(p.droppedAudio));
      if (ev_.report) ev_.report(p.id, r);
      break;
    }
    case INPUT:
      if (role_ == Role::Host && ev_.input) ev_.input(p.id, body.data(), body.size(), t);
      break;
    case CTRL:
      if (ev_.control && body.size() <= 512) {
        Json c = Json::parse(std::string(body.begin(), body.end()));
        if (c.isObject()) ev_.control(p.id, c);
      }
      break;
    case BULK:
    case BULK_ACK:
      if (msg[1] == BULK) p.bulk->onPacket(body.data(), body.size(), t);
      else p.bulk->onAck(body.data(), body.size(), t);
      p.bulkAt = t;
      // (many at once: answered on the way, so that the other end goes on evenly)
      if (++p.bulkGot >= 8) pumpBulk(p, t, 0);
      break;
    case BYE:
      p.path.reset();
      p.routes.clear();
      setState(p, "closed");
      break;
    default:
      break;
  }
}

void DirectEndpoint::onPong(Peer& p, double t1, double t2, double t3) {
  double rtt = t3 - t1;
  if (!(rtt >= 0 && rtt < 10000)) return;
  p.heardAt = std::max(p.heardAt, t3);
  auto& c = p.clock;
  c.samples.push_back({rtt, t2 - (t1 + t3) / 2});
  if (c.samples.size() > 20) c.samples.pop_front();
  auto best = c.samples.front();
  for (auto& s : c.samples) if (s.first < best.first) best = s;
  c.rtt = rtt;
  c.offset = best.second; // the least delayed sample says the most about the clocks
  if (p.path) p.path->rtt = rtt;
  if (ev_.clock) ev_.clock(p.id, rtt, c.offset);
}

void DirectEndpoint::onMedia(Peer& p, const uint8_t* body, size_t n, double t) {
  if (n < kMediaHeader) return;
  int stream = body[0];
  uint8_t flags = body[1];
  uint32_t seq = getU32(body + 4);
  uint32_t frameId = getU32(body + 8);
  uint16_t index = getU16(body + 12);
  uint16_t count = getU16(body + 14);
  double capture = getF64(body + 16);
  double ts = getF64(body + 24);
  const uint8_t* data = body + kMediaHeader;
  size_t len = n - kMediaHeader;
  const bool whole = flags & WHOLE, parts = whole && (flags & PARTS);
  if (stream > 1 || !count || index >= count ||
      (parts ? stream != 0 || count < 2 || count > kMaxWholeParts || !len || len > kPart
             : whole ? count != 1 || len > kMaxFrame : count > kMaxParts || len > kMaxData)) return;
  p.stats.packets++;
  if (stream == 1) {
    // audio: one packet per sound frame, played as it comes (late audio is useless)
    if (count == 1 && ev_.media) {
      MediaMeta m;
      m.stream = 1;
      m.sub = body[2];
      m.ts = ts;
      m.capture = capture;
      m.key = true;
      ev_.media(m, data, len);
    }
    return;
  }
  if (whole) {
    // the WebSocket path, a frame in parts: they come in order, one frame's after the other. A part that is
    // not the next one of the frame coming in – or another frame starting before it ended – means the server
    // dropped some (its queue was full): that frame is gone (the picture goes on from a keyframe). It is
    // confirmed all the same: the sharer counts what is still on its way.
    bool next = parts && p.partsFrame && *p.partsFrame == frameId && index == p.partsNext;
    if (p.partsFrame && !next) {
      auto old = p.frames.find(*p.partsFrame);
      if (old != p.frames.end() && old->second.got < old->second.count) dropFrame(p, old);
      if (!noAcks) {
        uint8_t ack[4];
        putU32(ack, *p.partsFrame);
        send(p, ACK, ack, 4);
      }
      p.partsFrame.reset();
    }
    if (parts && index == 0 && !next) {
      p.partsFrame = frameId;
      p.partsNext = 0;
      p.partsBytes = 0;
      next = true;
    }
    if (parts && !next) return; // (the rest of a frame already gone)
    p.partsBytes = parts ? p.partsBytes + len : len;
    if (!(flags & (OWN_NUMBERS | INDEPENDENT)) && (!parts || index + 1 == count)) p.wholeNumbers += std::max<size_t>(1, (p.partsBytes + kMaxData - 1) / kMaxData);
    if (parts && ++p.partsNext == count) p.partsFrame.reset();
  }
  if (!whole) {
    trackSequence(p, seq, index, t);
  } else if (!noAcks && (!parts || index + 1 == count)) {
    // the WebSocket path: the sharer learns how far the frames have come (see onAck) – a frame in parts once
    // all of it is here
    uint8_t ack[4];
    putU32(ack, frameId);
    send(p, ACK, ack, 4);
  }
  if (p.next && int32_t(frameId - *p.next) < 0) return; // already delivered or skipped
  if (flags & INDEPENDENT) {
    for (auto old = p.frames.begin(); old != p.frames.end();) {
      if (old->second.independent && int32_t(frameId - old->first) > 2) old = dropFrame(p, old); else ++old;
    }
  }
  auto it = p.frames.find(frameId);
  if (it == p.frames.end()) {
    size_t reserved = parts ? size_t(count) * kPart : whole ? len : size_t(count) * kMaxData;
    if (!wasRefused(p, frameId) && (flags & INDEPENDENT)) makeRoom(p, frameId, reserved);
    if (wasRefused(p, frameId) || !p.fitsFrame(reserved) || ((flags & INDEPENDENT) && p.frames.size() >= 4)) {
      refuse(p, frameId);
      if (!whole) forgetSeqs(p, seq - index, count); // (its gaps are not asked for)
      return;
    }
    Peer::Frame f;
    f.reserved = reserved;
    f.id = frameId;
    f.count = count;
    f.parts.resize(count);
    f.have.assign(count, false);
    f.key = flags & 1;
    f.independent = flags & INDEPENDENT;
    f.ts = ts;
    f.capture = capture;
    f.first = t;
    f.start = t;
    f.firstBytes = len;
    f.seq0 = seq - index;
    f.numbered = !whole;
    it = p.frames.emplace(frameId, std::move(f)).first;
    // how long it waited on the way beyond the least a frame took lately (the clocks' offset known): a queue
    if (!(flags & 2) && !std::isnan(p.clock.offset)) {
      double owd = t + p.clock.offset - capture;
      if (t - p.owdWindowAt > 5000) {
        p.owdMin[1] = p.owdMin[0];
        p.owdMin[0] = 1e9;
        p.owdWindowAt = t;
      }
      p.owdMin[0] = std::min(p.owdMin[0], owd);
      double queued = owd - std::min(p.owdMin[0], p.owdMin[1]);
      if (p.queueMs.size() < 1000) p.queueMs.push_back(queued);
      // a queue growing: the sharer hears of it at once (not at the next report, up to a second later) – what
      // it sees here is already old: the frames sent since wait behind it
      if (queued > 60 && t - p.lastReport > 100) report(p, t);
    }
  }
  Peer::Frame& f = it->second;
  if (count != f.count || f.have[index] || f.independent != bool(flags & INDEPENDENT) || len > kMaxFrame - f.bytes) return;
  f.parts[index].assign(data, data + len);
  f.have[index] = true;
  f.got++;
  f.first = t;
  f.bytes += len;
  if (flags & 2) f.clean = false;
  bool done = f.got == f.count;
  // a frame of many packets that came at once, each once: how fast its packets arrived is how fast the line is
  // (or the sharer sent them – it knows which). UDP: 8 packets at least; the WebSocket path: 3 parts.
  if (done && f.clean && f.count >= (whole ? 3 : 8) && t - f.start >= 0.5 && p.burstKbps.size() < 1000) {
    p.burstKbps.push_back(double(f.bytes - f.firstBytes) * 8 / (t - f.start));
    // the first one: the sharer hears of it at once – its encoder starts at the target, which may be more than
    // the line takes (a second of frames queuing and lost before the first report otherwise)
    if (!p.burstReported) {
      p.burstReported = true;
      report(p, t);
    }
  }
  // the rest of its group here and the parity too: the one still missing is rebuilt now
  auto group = f.fec.upper_bound(index);
  if (!done && group != f.fec.begin()) {
    --group;
    if (index < group->first + group->second.k) done = rebuild(p, frameId, group->first);
  }
  if (done) deliver(p, t);
}

void DirectEndpoint::onFec(Peer& p, const uint8_t* body, size_t n, double t) {
  if (n < kMediaHeader) return;
  uint32_t frameId = getU32(body);
  uint16_t count = getU16(body + 4), first = getU16(body + 6);
  uint8_t k = body[8];
  if (!count || count > kMaxParts || !k || k > 10 || first + k > count || n > kMediaHeader + kMaxData) return;
  if (p.next && int32_t(frameId - *p.next) < 0) return; // already delivered or skipped
  auto it = p.frames.find(frameId);
  if (it == p.frames.end()) {
    size_t reserved = size_t(count) * kMaxData;
    if (!wasRefused(p, frameId) && (body[9] & INDEPENDENT)) makeRoom(p, frameId, reserved);
    if (wasRefused(p, frameId) || !p.fitsFrame(reserved) || ((body[9] & INDEPENDENT) && p.frames.size() >= 4)) {
      refuse(p, frameId);
      forgetSeqs(p, getU32(body + 10) - first, count);
      return;
    }
    Peer::Frame f;
    f.reserved = reserved;
    f.id = frameId;
    f.count = count;
    f.parts.resize(count);
    f.have.assign(count, false);
    f.key = body[9] & 1;
    f.independent = body[9] & INDEPENDENT;
    f.capture = getF64(body + 16);
    f.ts = getF64(body + 24);
    f.first = t;
    f.seq0 = getU32(body + 10) - first; // (the group's first packet's number, less its place in the frame)
    f.numbered = true;
    f.start = t;
    f.clean = false; // (its first packets lost: how fast they came is not known)
    it = p.frames.emplace(frameId, std::move(f)).first;
  }
  if (it->second.count != count || it->second.independent != bool(body[9] & INDEPENDENT)) return;
  auto& parity = it->second.fec;
  auto after = parity.lower_bound(first);
  if (after != parity.end() && after->first < first + k) return;
  if (after != parity.begin()) {
    auto before = std::prev(after);
    if (before->first + before->second.k > first) return;
  }
  Peer::Parity& par = it->second.fec[first];
  par.k = k;
  par.firstSeq = getU32(body + 10);
  par.lens = getU16(body + 14);
  par.body.assign(body + kMediaHeader, body + n);
  if (rebuild(p, frameId, first)) deliver(p, t);
}

/** A group with its parity and exactly one packet missing: that one, rebuilt from the rest – no round
 *  trip to ask for it. True when the frame is complete. */
bool DirectEndpoint::rebuild(Peer& p, uint32_t frameId, uint16_t first) {
  Peer::Frame& f = p.frames.at(frameId);
  auto it = f.fec.find(first);
  if (it == f.fec.end()) return f.got == f.count;
  const Peer::Parity& par = it->second;
  int lost = -1;
  for (int i = first; i < first + par.k; i++) {
    if (f.have[size_t(i)]) continue;
    if (lost >= 0) return false; // two or more: the parity cannot help (asking again can)
    lost = i;
  }
  if (lost >= 0) {
    Bytes data = par.body;
    uint16_t len = par.lens;
    for (int i = first; i < first + par.k; i++) {
      if (i == lost) continue;
      const Bytes& d = f.parts[size_t(i)];
      if (d.size() > data.size()) return false; // (not this frame's parity)
      for (size_t j = 0; j < d.size(); j++) data[j] ^= d[j];
      len ^= uint16_t(d.size());
    }
    if (len > data.size() || len > kMaxFrame - f.bytes) return false;
    data.resize(len);
    uint32_t seq = par.firstSeq + uint32_t(lost - first);
    if (p.missing.erase(seq)) p.stats.recovered++;
    else if (int32_t(seq - (p.expect ? *p.expect : seq)) >= 0) p.rebuilt.insert(seq); // (its gap not seen yet)
    if (p.rebuilt.size() > 4096) p.rebuilt.clear();
    f.parts[size_t(lost)] = std::move(data);
    f.have[size_t(lost)] = true;
    f.got++;
    f.bytes += len;
    fecRebuilt_++;
  }
  f.fec.erase(it);
  return f.got == f.count;
}

/** Parity for this viewer: one per how many packets (0: none) – not on the local network (asking
 *  again takes a millisecond there), not over the WebSocket (nothing is lost there). */
int DirectEndpoint::fecGroup(const Peer& p, double t) const {
  if (!p.path || p.path->kind == "lan" || p.path->kind == "tcp" || t > p.fecUntil) return 0;
  return p.fecLoss >= 1.0 ? 5 : 10;
}

/** A packet over UDP, its frame's `index`th: the numbers skipped before it are packets lost (or late) – asked for again. */
void DirectEndpoint::trackSequence(Peer& p, uint32_t seq, uint16_t index, double t) {
  if (!p.expect) {
    p.expect = seq + 1;
    p.wholeNumbers = 0;
    return;
  }
  int32_t d = int32_t(seq - *p.expect);
  if (d >= 0) {
    // an older sharer, and frames came through the WebSocket since the last packet: they took the numbers skipped. Of
    // this frame only what was before the packet is missing
    if (d > 0 && p.wholeNumbers && uint64_t(d) >= p.wholeNumbers) {
      d = std::min<int32_t>(d, index);
      p.expect = seq - uint32_t(d);
    }
    p.wholeNumbers = 0;
  }
  if (d == 0) {
    p.expect = seq + 1;
  } else if (d > 0) {
    if (d < 4000 && p.missing.size() + size_t(d) <= 4096) {
      for (uint32_t s = *p.expect; s != seq; s++)
        if (!p.rebuilt.erase(s)) p.missing[s] = {t, 0, 0}; // (one rebuilt already is not asked for)
      p.stats.lost += uint64_t(d);
      scheduleNack(p);
    }
    p.expect = seq + 1;
  } else if (p.missing.erase(seq)) {
    p.stats.recovered++;
  }
}

// How long a frame with lost packets waits for the retransmission. Skipping costs more (a keyframe
// has to come), so not too eager – a busy computer can be late by a few ms too.
double DirectEndpoint::giveUpMs(Peer& p) {
  double rtt = !std::isnan(p.clock.rtt) ? p.clock.rtt : p.path ? p.path->rtt : 30;
  return std::min(300.0, std::max(60.0, rtt * 3 + 30));
}

/** Hands complete frames over in order; skips to the next keyframe when one cannot be completed. */
void DirectEndpoint::deliver(Peer& p, double t) {
  for (;;) {
    const Peer::Frame* newest = nullptr;
    for (auto& kv : p.frames) {
      const auto& f = kv.second;
      if (f.independent && f.got == f.count && (!p.next || int32_t(f.id - *p.next) >= 0) && (!newest || int32_t(f.id - newest->id) > 0)) newest = &f;
    }
    if (newest) {
      uint32_t id = newest->id;
      if (p.next) p.stats.skips += id - *p.next;
      p.next = id;
      for (auto it = p.frames.begin(); it != p.frames.end();) {
        if (int32_t(it->first - id) < 0) it = dropFrame(p, it); else ++it;
      }
    }
    if (!p.next) {
      const Peer::Frame* key = nullptr;
      for (auto& kv : p.frames) {
        const Peer::Frame& f = kv.second;
        if (f.key && f.got == f.count && int32_t(f.id - p.minNext) >= 0 && (!key || int32_t(f.id - key->id) < 0)) key = &f;
      }
      if (!key) {
        // not while a keyframe is still coming in (a big one takes a while): the one asked for already – a
        // new request would only make the sharer send another big one behind it. Its packets stopping
        // (one lost that does not come again) is what asks again.
        bool coming = false;
        for (auto& kv : p.frames) {
          const Peer::Frame& f = kv.second;
          if (f.key && f.got < f.count && int32_t(f.id - p.minNext) >= 0 && t - f.first < std::max(250.0, giveUpMs(p))) {
            coming = true;
            break;
          }
        }
        if (!coming) requestKeyframe(p, t);
        // without a keyframe, the frames after it are of no use
        for (auto it = p.frames.begin(); it != p.frames.end();) {
          if (!it->second.key && t - it->second.first > 1000) it = dropFrame(p, it);
          else ++it;
        }
        return;
      }
      uint32_t keyId = key->id;
      p.next = keyId;
      for (auto it = p.frames.begin(); it != p.frames.end();) {
        if (int32_t(it->first - keyId) < 0) it = dropFrame(p, it);
        else ++it;
      }
    }
    auto it = p.frames.find(*p.next);
    if (it != p.frames.end() && it->second.got == it->second.count) {
      Peer::Frame f = std::move(it->second);
      p.frames.erase(it);
      p.next = *p.next + 1;
      p.waitSince = 0;
      p.stats.frames++;
      if (ev_.media) {
        MediaMeta m;
        m.stream = 0;
        m.key = f.key;
        m.independent = f.independent;
        m.ts = f.ts;
        m.capture = f.capture;
        m.id = f.id;
        if (f.count == 1) {
          ev_.media(m, f.parts[0].data(), f.parts[0].size());
        } else {
          Bytes all;
          all.reserve(f.bytes);
          for (auto& part : f.parts) all.insert(all.end(), part.begin(), part.end());
          ev_.media(m, all.data(), all.size());
        }
      }
      if (closed_) return;
      continue;
    }
    // A later frame is here but this one is not complete: packets were lost. Wait for the
    // retransmission, but not long. (Without a later frame it is simply still arriving.)
    bool later = false, socket = false;
    for (auto& kv : p.frames) {
      if (int32_t(kv.first - *p.next) <= 0) continue;
      later = true;
      socket |= !kv.second.numbered;
    }
    if (!later) return;
    if (!p.waitSince) p.waitSince = t;
    // over the WebSocket nothing comes late: a frame missing before one that came through it was dropped on purpose.
    // (Before one over UDP it may still be on its way there: the picture just went back to UDP)
    if (!socket && t - p.waitSince < giveUpMs(p)) return;
    p.stats.skips++;
    p.minNext = *p.next + 1;
    p.next.reset();
    p.waitSince = 0;
  }
}

void DirectEndpoint::keyframe(const std::string& id) {
  auto it = peers_.find(id);
  if (it != peers_.end()) requestKeyframe(*it->second, nowMs());
}

bool DirectEndpoint::sendInput(const std::string& id, const uint8_t* data, size_t n) {
  if (role_ != Role::Viewer || !data || !n || n > kMtu - kHeader - kTag) return false;
  auto it = peers_.find(id);
  if (it == peers_.end() || !it->second->path) return false;
  send(*it->second, INPUT, data, n); // (at once: nothing of ours waits in front of it on this side)
  return true;
}

bool DirectEndpoint::sendControl(const std::string& id, const Json& message) {
  auto it = peers_.find(id);
  if (it == peers_.end() || !it->second->path) return false;
  const std::string text = message.dump();
  if (text.size() > 512) return false;
  send(*it->second, CTRL, reinterpret_cast<const uint8_t*>(text.data()), text.size());
  return true;
}

void DirectEndpoint::requestKeyframe(Peer& p, double t) {
  if (!p.path || t - p.lastPli < 150) return;
  p.lastPli = t;
  uint8_t b = 0;
  send(p, PLI, &b, 1);
}

void DirectEndpoint::scheduleNack(Peer& p) {
  if (p.nackPending) return;
  p.nackPending = true;
  std::string id = p.id;
  std::weak_ptr<bool> alive = alive_;
  loop_.post([this, id, alive] {
    if (alive.expired() || !*alive.lock()) return;
    auto it = peers_.find(id);
    if (it == peers_.end()) return;
    it->second->nackPending = false;
    sendNacks(*it->second, nowMs());
  });
}

void DirectEndpoint::sendNacks(Peer& p, double t) {
  if (p.missing.empty() || !p.path) return;
  double rtt = !std::isnan(p.clock.rtt) ? p.clock.rtt : p.path->rtt;
  double resend = std::max(8.0, rtt * 1.5);
  std::vector<uint32_t> seqs;
  for (auto it = p.missing.begin(); it != p.missing.end();) {
    Peer::Missing& m = it->second;
    if (t - m.first > 1000 || (m.tries >= 4 && t - m.last > resend)) {
      it = p.missing.erase(it);
      continue;
    }
    if (m.tries < 4 && (m.last == 0 || t - m.last > resend)) {
      m.last = t;
      m.tries++;
      seqs.push_back(it->first);
    }
    ++it;
  }
  for (size_t i = 0; i < seqs.size(); i += 280) {
    size_t k = std::min(seqs.size(), i + 280) - i;
    Bytes body(k * 4);
    for (size_t j = 0; j < k; j++) putU32(&body[j * 4], seqs[i + j]);
    send(p, NACK, body.data(), body.size());
    p.stats.nacks += k;
  }
}

/* ---- sending (host) */

void DirectEndpoint::setBitrate(double bps) {
  // (each viewer's packets go as fast as its line takes them – see adapt – but at least at twice this)
  bitrate_ = bps;
}

/** Host: what a viewer's report says about its line (see onMedia, report): how fast its packets go (UDP) and the
 *  most the encoder may send it – what the line carries with room to spare, less the sound, for what a byte of
 *  the picture costs on the way (its packets' headers, the parity, what is sent again). */
void DirectEndpoint::adapt(Peer& p, const Json& r, double t) {
  if (!p.path) return;
  const bool tcp = p.path->kind == "tcp", lan = p.path->kind == "lan";
  if (p.capKind != p.path->kind) {
    // another kind of path (UDP lost, the WebSocket path now, or back): its line is not known yet
    p.capKind = p.path->kind;
    p.capKbps = p.lineKbps = p.capHold = 0;
  }
  const double got = r["kbps"].num(0);    // what reached it (kbit/s, sealed: the sound and the parity included)
  const double loss = r["lossRaw"].num(0); // % of its packets lost on the way (before they came again)
  const double queued = r["qd"].num(0);    // ms its frames waited in a queue on the way (the middle value)
  // kbit/s a frame's packets arrived at (0: not measured) – the picture's bytes in them: sealed, a UDP packet is
  // this much bigger (on the WebSocket path the 64 KiB parts' few bytes more do not count)
  const double burst = r["burst"].num(0) * (tcp ? 1.0 : double(kMtu) / double(kMaxData));
  const double span = std::max(200.0, t - p.adaptAt);
  const double wire = double(p.wireSent - p.wireSentAt), audio = double(p.audioWire - p.audioWireAt);
  const double given = double(p.videoGiven - p.videoGivenAt);
  const double sound = p.adaptAt > 0 ? audio * 8 / span : 0;
  // (no picture since the last report: a packet's headers only)
  const double cost = p.adaptAt > 0 && given > 0 ? std::clamp((wire - audio) / given, 1.0, 3.0) : tcp ? 1.0 : double(kMtu) / double(kMaxData);
  p.wireSentAt = p.wireSent;
  p.audioWireAt = p.audioWire;
  p.videoGivenAt = p.videoGiven;
  p.adaptAt = t;
  const bool dropped = p.tcpDrops != p.tcpDropsAt; // (the WebSocket path: frames dropped since the last report)
  p.tcpDropsAt = p.tcpDrops;
  const bool congested = queued > 40 || (tcp ? dropped : loss > 3);
  double paceKbps = 0;
  if (!tcp) {
    if (p.paceKind != p.path->kind) {
      p.paceKind = p.path->kind;
      p.pace = lan ? kPaceLan : kPaceStart;
    }
    paceKbps = std::max(p.pace, 2 * bitrate_) / 1000;
    if (loss > 3) p.pace *= 0.7;
    else if (burst > 0 && burst < 0.85 * paceKbps) p.pace = burst * 1000 * 1.25; // the line spread them out
    else if (burst > 0) p.pace *= 2;                                            // it took them as they went
    p.pace = std::clamp(p.pace, 10e6, lan ? kPaceLanMax : kPaceMax);
  }
  // what the line carries: UDP – its speed as the frames' packets showed it (only when it, not the pacing, spread
  // them), or what got through while frames queued or were lost
  double carries = 0;
  if (!tcp) {
    if (burst > 0 && burst < 0.85 * paceKbps) carries = burst;
    if (congested && got > 0) carries = carries > 0 ? std::min(carries, got) : got;
  } else if (congested) {
    // the WebSocket path, while frames queue (else the sharer may be what limited them, not the line): what the
    // frames' confirmations showed it to carry (the sound too) or a big frame's parts – not what got through,
    // that is less when frames were dropped here. Neither: less by a third.
    // (the middle value: confirmations that come together would make one look faster than the line)
    double delivery = 0;
    if (!p.deliveryKbps.empty()) {
      std::nth_element(p.deliveryKbps.begin(), p.deliveryKbps.begin() + long(p.deliveryKbps.size() / 2), p.deliveryKbps.end());
      delivery = p.deliveryKbps[p.deliveryKbps.size() / 2] + sound;
    }
    carries = std::max(burst, delivery);
    if (carries <= 0) {
      if (p.capKbps > 0) p.capKbps = std::max(1000.0, p.capKbps * 0.67);
      else if (got > 0) carries = got;
    }
  }
  p.deliveryKbps.clear();
  if (congested) p.capHold = t + 2000;
  if (carries > 0) {
    // (while frames queue: less still, so that the queue empties in a few hundred ms, not seconds – at 85% of
    // the line it would empty at 15% of its speed)
    const double drain = congested ? std::min(0.6, queued / 500) : 0;
    p.capKbps = std::max(1000.0, ((0.85 - drain) * carries - sound) / cost);
    if (congested) p.lineKbps = carries;
  } else if (p.capKbps > 0 && !congested) {
    // the queue gone: back to what the line carried when it last queued, at once (less only while it emptied);
    // then a little more each second (the target is the ceiling) – near that speed, less (each time the line
    // queues again, a frame or more waits)
    const double steady = (0.85 * p.lineKbps - sound) / cost;
    if (p.capKbps < steady) p.capKbps = steady;
    else if (t > p.capHold) p.capKbps *= p.lineKbps > 0 && p.capKbps * cost < 1.1 * p.lineKbps ? 1.02 : 1.08;
  }
}

void DirectEndpoint::setAudio(const std::string& id, bool opus) {
  auto it = peers_.find(id);
  if (it != peers_.end()) it->second->opusAudio = opus;
}

void DirectEndpoint::setQuiet(const std::string& id, bool quiet) {
  auto it = peers_.find(id);
  if (it != peers_.end()) it->second->quiet = quiet;
}

void DirectEndpoint::sendMedia(const MediaMeta& meta, const uint8_t* data, size_t n) {
  if (role_ != Role::Host || n > kMaxFrame || (n && !data)) return;
  if (meta.independent && meta.stream == 0) {
    if (n) sendIndependent(meta, std::make_shared<Bytes>(data, data + n));
    return;
  }
  bool video = meta.stream == 0;
  size_t count = std::max<size_t>(1, (n + kMaxData - 1) / kMaxData);
  if (count > 65535) return;
  uint32_t frameId = video ? videoFrame_ : audioSeq_;
  if (video) videoFrame_++;
  std::vector<Peer*> ready;
  for (auto& kv : peers_) {
    Peer& p = *kv.second;
    if (p.state != "connected" || !p.path || p.quiet) continue;
    if (!video && p.opusAudio != (meta.sub == ((2 << 4) | 4))) continue; // (not this viewer's sound format: Opus / FLAC)
    if (p.path->kind == "tcp") sendWhole(p, meta, frameId, data, n);
    else if (!video && count > 1) p.droppedAudio++; // UDP audio has one packet per block
    else if (video && p.outBytes > (8u << 20)) {
      // the viewer's path cannot keep up: start over from the next keyframe
      p.out.clear();
      p.outBytes = 0;
      if (ev_.keyframe) ev_.keyframe(p.id);
    } else {
      if (video) p.videoGiven += n;
      ready.push_back(&p);
    }
  }
  if (ready.empty()) {
    if (video) videoSeq_ += uint32_t(count); // (tests: as an older sharer – see commonNumbers)
    return;
  }
  // parity for the viewers that lose packets (see fecGroup)
  std::vector<int> groups(ready.size(), 0);
  bool fec = false;
  double t = nowMs();
  for (size_t r = 0; r < ready.size() && video; r++) fec |= (groups[r] = forceFec ? forceFec : fecGroup(*ready[r], t)) > 0;
  std::vector<std::shared_ptr<Bytes>> pkts;
  uint32_t seq0 = videoSeq_;
  for (size_t i = 0; i < count; i++) {
    size_t from = i * kMaxData;
    size_t len = std::min(n, from + kMaxData) - std::min(n, from);
    auto p = std::make_shared<Bytes>(kMediaHeader + len);
    Bytes& b = *p;
    b[0] = video ? 0 : 1;
    // (2: marked as a packet sent again is, not to be measured – a few packets tell the line's speed badly)
    b[1] = uint8_t((meta.key ? 1 : 0) | (meta.again ? 2 : 0) | (meta.independent ? INDEPENDENT : 0));
    b[2] = uint8_t(meta.sub);
    b[3] = 0;
    uint32_t seq = video ? videoSeq_++ : audioSeq_++;
    putU32(&b[4], seq);
    putU32(&b[8], frameId);
    putU16(&b[12], uint16_t(i));
    putU16(&b[14], uint16_t(count));
    putF64(&b[16], meta.capture);
    putF64(&b[24], meta.ts);
    if (len) std::memcpy(&b[kMediaHeader], data + from, len);
    if (video) {
      ring_[seq & (RING - 1)] = p;
      ringSeq_[seq & (RING - 1)] = seq;
    }
    if (fec) pkts.push_back(p);
    for (Peer* peer : ready) {
      if (video) enqueue(*peer, p, MEDIA);
      else send(*peer, MEDIA, b.data(), b.size()); // (the sound jumps the queue)
    }
  }
  // the parity right after the frame's packets, in the same queue (made once for each group size)
  std::map<int, std::vector<std::shared_ptr<const Bytes>>> parity;
  for (size_t r = 0; r < ready.size() && fec; r++) {
    if (groups[r] <= 0) continue;
    auto& par = parity[groups[r]];
    if (par.empty()) par = makeParity(pkts, frameId, seq0, meta, groups[r]);
    for (auto& b : par) enqueue(*ready[r], b, FEC);
  }
  drain();
}

void DirectEndpoint::sendIndependent(const MediaMeta& meta, std::shared_ptr<const Bytes> frame) {
  if (role_ != Role::Host || !frame || frame->empty() || frame->size() > kMaxFrame) return;
  const auto count = uint16_t((frame->size() + kMaxData - 1) / kMaxData);
  const uint32_t id = videoFrame_++;
  for (auto& kv : peers_) {
    Peer& p = *kv.second;
    if (p.state != "connected" || !p.path || p.quiet) continue;
    if (p.path->kind == "tcp") {
      sendWhole(p, meta, id, frame->data(), frame->size());
      continue;
    }
    if (p.latest) p.droppedVideo++;
    p.latest = OutgoingFrame{frame, meta, id, 0, count};
  }
  drain();
}

// Finish the active frame even when capture outruns the path. Replacing a partly
// sent frame on every capture would prevent a slow viewer displaying any picture.
size_t DirectEndpoint::sendIndependentPacket(Peer& p) {
  if (!p.active) {
    p.active = std::move(p.latest);
    p.latest.reset();
    p.active->seq = p.nextIndependentSeq;
    p.nextIndependentSeq += p.active->count;
    p.index = p.parityFirst = 0;
    p.parityDue = false;
    p.group = unsigned(std::clamp(forceFec ? forceFec : fecGroup(p, nowMs()), 0, 10));
  }
  OutgoingFrame& frame = *p.active;
  Bytes payload;
  if (p.parityDue) {
    payload = frame.parity(p.parityFirst, p.index);
    send(p, FEC, payload.data(), payload.size());
    p.parityFirst = p.index;
    p.parityDue = false;
  } else {
    payload = frame.fragment(p.index++);
    send(p, MEDIA, payload.data(), payload.size());
    p.parityDue = p.group && (p.index - p.parityFirst == p.group || p.index == frame.count);
    p.tailDue = p.index == frame.count;
    p.tailSeq = frame.seq + uint32_t(p.index - 1);
    p.tailAt = nowMs();
  }
  if (p.index == frame.count && !p.parityDue) {
    while (!p.history.empty() && (p.history.size() >= 128 || p.historyBytes + frame.data->size() > kMaxFrame)) {
      p.historyBytes -= p.history.front().data->size();
      p.history.pop_front();
    }
    p.historyBytes += frame.data->size();
    p.history.push_back(std::move(frame));
    p.active.reset();
  }
  return payload.size();
}

/** The WebSocket path: the frame at once – as one message, or in parts of 64 KiB when it is bigger (the server
 *  passes each on as it comes, never holding a whole frame, and the sound goes between them) – or dropped
 *  when frames already wait on the way: then the picture goes on from the next keyframe. */
void DirectEndpoint::sendWhole(Peer& p, const MediaMeta& meta, uint32_t frameId, const uint8_t* data, size_t n) {
  bool video = meta.stream == 0;
  if (!p.tcp || !p.tcpReady) return;
  double t = nowMs();
  // what waits here: in the socket and the parts not given to it yet
  double queued = double(p.tcp->bufferedAmount() + p.partsOutBytes);
  if (!video) {
    // the sound goes at once, past the parts waiting (only a socket that takes nothing any more drops it)
    if (p.tcp->bufferedAmount() > kTcpQueueMax) {
      ++p.droppedAudio;
      return;
    }
    // nothing is lost on this path: the copy of the sound before it that a lossless packet carries (for UDP's
    // losses) is left off – it would be half of what the sound takes here
    n = withoutPrevious(meta.sub, data, n);
  } else {
    // a viewer that confirms its frames: how long the oldest one still on its way has waited beyond the
    // path's own time – what queues between here and the viewer (the server, the sockets), where this
    // socket does not see it. A frame not confirmed for a second is not coming (the server dropped it):
    // forgotten, or the sharer would wait for it – sending nothing, so nothing would ever be confirmed.
    double base = std::min(p.ackMin[0], p.ackMin[1]);
    base = base < 1e8 ? base : 0;
    while (!p.inFlight.empty() && t - p.inFlight.front().at - base > kInFlightGone) p.inFlight.pop_front();
    bool late = false;
    if (p.acks && !p.inFlight.empty()) {
      const Peer::Sent& oldest = p.inFlight.front();
      late = t - oldest.at - base > (oldest.key ? kKeyQueueMs : kTcpQueueMs);
    }
    // before the first confirmation (or from a viewer that sends none): what the socket holds, ~150 ms of
    // video at most. (A picture of its own waits for nothing: the one before it must be out – what a file sent since
    // does not count.)
    double limit = std::max(256.0 * 1024, bitrate_ / 8 * 0.15);
    const double picture = double(pictureWaits(p));
    bool full = late || queued > kTcpQueueMax || (!p.acks && picture > limit) || (meta.independent && picture > 0);
    if (meta.independent && full) {
      ++p.droppedVideo;
      return;
    }
    if (full || (p.dropping && !meta.key)) {
      // dropped: the viewer's picture goes on only from a keyframe – asked for as the dropping starts, and
      // again once there is room (the one asked for may have come while there was none, and the viewer,
      // getting nothing, asks for nothing: the picture would stand still for good, the sound going on)
      if (ev_.keyframe && (!p.dropping || (!full && t - p.keyAsked > 300))) {
        p.keyAsked = t;
        ev_.keyframe(p.id);
      }
      if (full && !p.dropping) ++p.tcpDrops; // (the encoder's bitrate follows: see adapt)
      ++p.droppedVideo;
      p.dropping = true;
      return;
    }
    p.dropping = false;
  }
  const size_t count = n > kPart ? (n + kPart - 1) / kPart : 1;
  p.mediaAt = t;
  // the video goes in order: behind the parts still waiting (the sound does not wait for them)
  const bool queue = video && (count > 1 || !p.partsOut.empty());
  p.lastSent = t;
  for (size_t i = 0; i < count; i++) {
    size_t from = i * kPart, len = std::min(n, from + kPart) - from;
    Bytes b(kMediaHeader + len);
    b[0] = video ? 0 : 1;
    b[1] = uint8_t((meta.key ? 1 : 0) | WHOLE | (count > 1 ? PARTS : 0) | (meta.independent ? INDEPENDENT : 0) | (commonNumbers ? 0 : OWN_NUMBERS));
    b[2] = uint8_t(meta.sub);
    b[3] = 0;
    putU32(&b[4], ++p.wholeSeq);
    putU32(&b[8], frameId);
    putU16(&b[12], uint16_t(i));
    putU16(&b[14], uint16_t(count));
    putF64(&b[16], meta.capture);
    putF64(&b[24], meta.ts);
    if (len) std::memcpy(&b[kMediaHeader], data + from, len);
    Bytes packet = seal(*p.sendKey, p.sendDir(role_), i ? PART : MEDIA, p.session, ++p.counter, b.data(), b.size());
    p.wireSent += packet.size();
    if (!video) p.audioWire += packet.size();
    if (!queue) {
      giveTcp(p, packet, video);
      continue;
    }
    p.partsOutBytes += packet.size();
    p.partsOut.push_back(std::move(packet));
  }
  if (video) {
    p.videoGiven += n;
    // (an independent frame is a whole picture but nothing waits for it: dropped, the next one does as well –
    // the longer wait is for a keyframe the frames after it need)
    // (nothing on its way: the line was idle until now – what is confirmed is counted from here)
    p.inFlight.push_back({frameId, t, meta.key && !meta.independent, n, p.acked, p.inFlight.empty() || p.ackedAt <= 0 ? t : p.ackedAt});
    if (p.inFlight.size() > 600) p.inFlight.pop_front(); // (a viewer that confirms nothing any more)
  }
  if (queue) pumpParts();
}

/** The WebSocket path: the parts waiting go into each viewer's socket while little waits there – so what goes
 *  meanwhile (the sound, control messages) is sent after a little of a frame, not after all of it. What the
 *  socket gets at a time follows the path: more when it ran dry between two turns, less when more than half
 *  of it was still there. (Nothing waits longer for this: the frame's bytes would wait in the socket
 *  otherwise.) */
void DirectEndpoint::pumpParts() {
  bool more = false, bulk = false;
  for (auto& kv : peers_) {
    Peer& p = *kv.second;
    if (p.partsOut.empty()) continue;
    if (!p.tcp || !p.tcpReady) {
      p.partsOut.clear();
      p.partsOutBytes = 0;
      continue;
    }
    size_t buffered = p.tcp->bufferedAmount();
    if (p.partsGiven) {
      if (buffered == 0) p.partsLow = std::min(kPartsLowMax, p.partsLow * 2);
      else if (buffered > p.partsLow / 2) p.partsLow = std::max(kPartsLowMin, p.partsLow / 2);
      p.partsGiven = false;
    }
    while (!p.partsOut.empty() && buffered < p.partsLow) {
      Bytes& b = p.partsOut.front();
      giveTcp(p, b, true);
      buffered += b.size();
      p.partsOutBytes -= b.size();
      p.partsOut.pop_front();
      p.partsGiven = true;
    }
    more |= !p.partsOut.empty();
    if (p.partsOut.empty() && p.bulkBehind) p.bulkAt = 0, bulk = true;
  }
  if (bulk) scheduleBulk();
  // the rest at the next turn (a millisecond: the timers' resolution)
  if (more && !pumping_) {
    pumping_ = true;
    std::weak_ptr<bool> alive = alive_;
    loop_.setTimer(1, [this, alive] {
      if (alive.expired() || !*alive.lock()) return;
      pumping_ = false;
      pumpParts();
    });
  }
}

/** Host: the viewer has this frame (the WebSocket path) – and every one before it. */
void DirectEndpoint::onAck(Peer& p, const uint8_t* body, size_t n, double t) {
  if (n < 4) return;
  uint32_t id = getU32(body);
  p.acks = true;
  while (!p.inFlight.empty() && int32_t(p.inFlight.front().id - id) <= 0) {
    const Peer::Sent& s = p.inFlight.front();
    if (s.id == id) {
      if (t - p.ackWindowAt > 5000) {
        p.ackMin[1] = p.ackMin[0];
        p.ackMin[0] = 1e9;
        p.ackWindowAt = t;
      }
      p.ackMin[0] = std::min(p.ackMin[0], t - s.at);
      // how fast the line carried it: the bytes confirmed between the confirmation before it was sent and its
      // own – while frames queue, the line's speed (sent to an idle line: not counted, its trip would be in it)
      p.acked += s.bytes;
      if (s.deliveredAt < s.at && t - s.deliveredAt >= 5 && p.deliveryKbps.size() < 1000)
        p.deliveryKbps.push_back(double(p.acked - s.delivered) * 8 / (t - s.deliveredAt));
      p.ackedAt = t;
    }
    p.inFlight.pop_front();
  }
}

void DirectEndpoint::enqueue(Peer& p, std::shared_ptr<const Bytes> payload, uint8_t type) {
  p.outBytes += payload->size();
  p.out.push_back({type, std::move(payload)});
}

/** One of the common packets to this viewer over UDP, with this viewer's own number (see Peer::numbers). */
void DirectEndpoint::sendNumbered(Peer& p, uint8_t type, const Bytes& payload) {
  uint8_t own[kMtu];
  if (payload.size() < kMediaHeader || payload.size() > sizeof own) return;
  std::memcpy(own, payload.data(), payload.size());
  uint8_t* number = own + (type == FEC ? 10 : 4); // (parity: its group's first packet's)
  const uint32_t common = getU32(number);
  if (type == MEDIA) {
    const uint32_t seq = commonNumbers ? common : p.nextSeq;
    if (p.numbers.empty() || p.numbers.back().by != common - seq) p.numbers.push_back({seq, common - seq});
    if (p.numbers.size() > 64) p.numbers.pop_front();
    p.nextSeq = seq + 1;
    putU32(number, seq);
    p.tailDue = getU16(own + 12) + 1 == getU16(own + 14); // (its frame's last packet)
    p.tailSeq = seq;
    p.tailAt = nowMs();
  } else if (!p.numbers.empty()) {
    putU32(number, common - p.numbers.back().by); // (the group went just before it)
  }
  send(p, type, own, payload.size());
}

void DirectEndpoint::drain() {
  double t = nowMs();
  double wait = -1; // until the first viewer waiting for its turn has one (ms)
  bool bulk = false;
  for (auto& kv : peers_) {
    Peer& p = *kv.second;
    if (!p.path || p.path->kind == "tcp") {
      if (p.active) {
        ++p.droppedVideo;
        p.nextIndependentSeq = p.active->seq + uint32_t(p.index); // (the rest of its numbers were not sent)
      }
      if (p.latest) ++p.droppedVideo;
      p.active.reset();
      p.latest.reset();
      p.repairs.clear();
      p.out.clear();
      p.outBytes = 0;
      continue;
    }
    // Credits cap bursts. A per-peer work quota yields the event loop to control and audio.
    bool lan = p.path && p.path->kind == "lan";
    if (p.paceKind != p.path->kind) {
      p.paceKind = p.path->kind;
      p.pace = lan ? kPaceLan : kPaceStart;
    }
    double rate = std::max(p.pace, 2 * bitrate_) / 8 / 1000; // (bytes a millisecond)
    p.tokens = std::min(std::max(lan ? 256.0 * 1024 : 64.0 * 1024, rate * 1.5), p.tokens + (t - p.lastFill) * rate);
    p.lastFill = t;
    auto pending = [&] { return p.active || p.latest || !p.repairs.empty() || !p.out.empty(); };
    for (size_t i = 0; i < kDrainPackets && pending() && p.tokens > 0; ++i) {
      size_t bytes;
      if (!p.repairs.empty()) {
        auto packet = std::move(p.repairs.front());
        p.repairs.pop_front();
        bytes = packet.size();
        send(p, MEDIA, packet.data(), bytes);
      } else if (p.active || p.latest) {
        bytes = sendIndependentPacket(p);
      } else {
        auto packet = std::move(p.out.front());
        p.out.pop_front();
        bytes = packet.second->size();
        p.outBytes -= bytes;
        sendNumbered(p, packet.first, *packet.second);
      }
      p.tokens -= double(bytes + kHeader + kTag + 28);
      p.sentBytes += bytes;
    }
    if (pending()) {
      double w = std::max(0.0, -p.tokens / rate);
      wait = wait < 0 ? w : std::min(wait, w);
    } else if (p.bulkBehind) {
      p.bulkAt = 0, bulk = true;
    }
  }
  if (bulk) scheduleBulk();
  // the rest when its turn comes – a timer, not the loop spinning until then (a core at full load). Only this round's
  // share was used up: on as soon as the sockets had their turn (a timer is a millisecond on Windows, and a big
  // picture takes many rounds)
  if (wait >= 0 && !draining_) {
    draining_ = true;
    std::weak_ptr<bool> alive = alive_;
    auto on = [this, alive] {
      if (alive.expired() || !*alive.lock()) return;
      draining_ = false;
      drain();
    };
    if (wait > 0) loop_.setTimer(std::max(0.2, wait), on);
    else loop_.post(on);
  }
}

void DirectEndpoint::onNack(Peer& p, const uint8_t* body, size_t n) {
  if (!p.path || p.path->kind == "tcp" || n > 280 * 4 || n % 4) return;
  for (size_t i = 0; i < n && p.repairs.size() < kRepairQueue; i += 4) {
    uint32_t seq = getU32(body + i);
    const OutgoingFrame* found = nullptr;
    if (p.active && seq - p.active->seq < p.index) found = &*p.active;
    if (!found) {
      for (auto it = p.history.rbegin(); it != p.history.rend(); ++it) {
        if (seq - it->seq < it->count) { found = &*it; break; }
      }
    }
    if (found) {
      p.repairs.push_back(found->fragment(seq - found->seq, true));
    } else {
      // (this viewer's number: which of the common packets it was)
      auto run = std::find_if(p.numbers.rbegin(), p.numbers.rend(), [&](const Peer::Ahead& a) { return int32_t(seq - a.from) >= 0; });
      if (run == p.numbers.rend() || int32_t(p.nextSeq - seq) <= 0) continue;
      const uint32_t common = seq + run->by;
      auto& b = ring_[common & (RING - 1)];
      if (!b || ringSeq_[common & (RING - 1)] != common) continue;
      p.repairs.push_back(*b);
      putU32(&p.repairs.back()[4], seq);
      p.repairs.back()[1] |= 2;
    }
  }
  drain();
}

/* ---- what must arrive whole (bulk.h) */

bool DirectEndpoint::openBulk(const std::string& id, Bulk::Limits limits) {
  auto it = peers_.find(id);
  if (it == peers_.end() || closed_) return false;
  Peer& p = *it->second;
  if (p.bulk) return true;
  Bulk::Events ev;
  ev.send = [this, &p](const uint8_t* b, size_t n) { send(p, BULK, b, n); };
  ev.ack = [this, &p](const uint8_t* b, size_t n) { send(p, BULK_ACK, b, n); };
  // (handed on in pumpBulks: whoever gets them may close the connection)
  ev.record = [&p](Bulk::Stream s, Bytes record) { p.bulkIn.emplace_back(s, std::move(record)); };
  ev.broken = [&p] { p.bulkBroken = true; };
  p.bulk.reset(new Bulk(std::move(ev), limits));
  p.bulkBroken = false;
  p.bulkBelow = 0;
  return true;
}

void DirectEndpoint::closeBulk(const std::string& id) {
  auto it = peers_.find(id);
  if (it == peers_.end()) return;
  Peer& p = *it->second;
  p.bulk.reset();
  p.bulkIn.clear();
  p.bulkAt = -1;
}

bool DirectEndpoint::writeBulk(const std::string& id, Bulk::Stream stream, Bytes record) {
  auto it = peers_.find(id);
  if (it == peers_.end() || !it->second->bulk || !it->second->bulk->write(stream, std::move(record))) return false;
  it->second->bulkAt = 0;
  scheduleBulk();
  return true;
}

size_t DirectEndpoint::bulkWaiting(const std::string& id) const {
  auto it = peers_.find(id);
  return it == peers_.end() || !it->second->bulk ? 0 : it->second->bulk->waiting();
}

void DirectEndpoint::askBulkRoom(const std::string& id, size_t below) {
  auto it = peers_.find(id);
  if (it == peers_.end() || !it->second->bulk) return;
  it->second->bulkBelow = below;
  it->second->bulkAt = 0;
  scheduleBulk();
}

void DirectEndpoint::releaseBulk(const std::string& id, size_t n) {
  auto it = peers_.find(id);
  if (it == peers_.end() || !it->second->bulk) return;
  it->second->bulk->release(n);
  it->second->bulkAt = 0;
  scheduleBulk();
}

std::optional<Bulk::Stats> DirectEndpoint::bulkStats(const std::string& id) const {
  auto it = peers_.find(id);
  if (it == peers_.end() || !it->second->bulk) return std::nullopt;
  return it->second->bulk->stats();
}

/** Its turn: only when nothing of the picture or the sound waits here for its own (its answers go in any case). */
void DirectEndpoint::pumpBulk(Peer& p, double t, int packets) {
  p.bulkGot = 0;
  p.bulkBehind = false;
  if (!p.bulk || !p.path || p.state != "connected") {
    p.bulkAt = -1; // (on when there is a way again: see moved)
    return;
  }
  const bool tcp = p.path->kind == "tcp";
  if (tcp && !p.tcpReady) {
    p.bulkAt = -1;
    return;
  }
  const bool behind = tcp ? !p.partsOut.empty() || p.tcp->bufferedAmount() > 4 * kBulkPiece
                          : p.active || p.latest || !p.repairs.empty() || !p.out.empty();
  p.bulk->setPiece(tcp ? kBulkPiece : kMtu - kHeader - kTag - Bulk::kHead);
  p.bulk->setBusy(t - p.mediaAt < 1000);
  double wait = p.bulk->pump(t, behind ? 0 : packets);
  if (behind && wait >= 0) {
    p.bulkBehind = true;
    wait = std::max(wait, 1.0);
  }
  p.bulkAt = wait < 0 ? -1 : t + wait;
}

/** Everybody's turn whose time has come; then what arrived is handed on. */
void DirectEndpoint::pumpBulks(int packets) {
  const double t = nowMs();
  std::vector<std::string> told;
  for (auto& kv : peers_) {
    Peer& p = *kv.second;
    if (!p.bulk) continue;
    if (p.bulkAt >= 0 && p.bulkAt <= t) pumpBulk(p, t, packets);
    if (!p.bulkIn.empty() || p.bulkBroken || (p.bulkBelow && p.bulk->waiting() < p.bulkBelow)) told.push_back(kv.first);
  }
  for (const std::string& id : told) {
    // (whoever is told may close the connection, or make it anew)
    auto here = [&]() -> Peer* {
      if (closed_) return nullptr;
      auto it = peers_.find(id);
      return it == peers_.end() || !it->second->bulk ? nullptr : it->second.get();
    };
    while (Peer* p = here()) {
      if (p->bulkIn.empty()) break;
      auto next = std::move(p->bulkIn.front());
      p->bulkIn.pop_front();
      if (ev_.bulk) ev_.bulk(id, next.first, std::move(next.second));
    }
    Peer* p = here();
    if (p && p->bulkBroken) {
      p->bulk.reset();
      p->bulkAt = -1;
      p->bulkBroken = false;
      if (ev_.bulkBroken) ev_.bulkBroken(id);
      continue;
    }
    if (p && p->bulkBelow && p->bulk->waiting() < p->bulkBelow) {
      p->bulkBelow = 0;
      if (ev_.bulkRoom) ev_.bulkRoom(id);
    }
  }
  if (!closed_) scheduleBulk();
}

void DirectEndpoint::scheduleBulk() {
  double at = -1;
  for (auto& kv : peers_) {
    const Peer& p = *kv.second;
    if (p.bulk && p.bulkAt >= 0 && (at < 0 || p.bulkAt < at)) at = p.bulkAt;
  }
  if (at < 0 || (bulkDue_ >= 0 && bulkDue_ <= at)) return; // (it wakes up in time as it is)
  loop_.cancel(bulkTimer_);
  bulkTimer_ = 0;
  bulkDue_ = at;
  std::weak_ptr<bool> alive = alive_;
  auto on = [this, alive, turn = ++bulkTurn_] {
    if (alive.expired() || !*alive.lock() || turn != bulkTurn_) return;
    bulkTimer_ = 0;
    bulkDue_ = -1;
    pumpBulks(kBulkPackets);
  };
  const double wait = at - nowMs();
  if (wait > 0.05) bulkTimer_ = loop_.setTimer(std::max(0.2, wait), on);
  else loop_.post(on);
}

/* ---- timers */

void DirectEndpoint::tick() {
  double t = nowMs();
  std::vector<std::string> ids;
  for (auto& kv : peers_) ids.push_back(kv.first);
  for (const std::string& id : ids) {
    auto it = peers_.find(id);
    if (it == peers_.end()) continue;
    Peer& p = *it->second;
    if (p.sendKey) look(p, t);
    it = peers_.find(id);
    if (it == peers_.end() || it->second.get() != &p) continue; // (the app closed it)
    if (p.state != "connected") continue;
    // Nothing comes from it any more. Or it is there, but this side's pings are not answered (the sharer: the viewer's do
    // not come) although it answers the probes: an earlier version at the other end that sends to where nobody is, and
    // stays with that – only a new connection helps. (Not a browser: hidden, its pings wait for minutes.)
    const bool deaf = p.path && p.path->kind != "tcp" && t - p.heardAt > (role_ == Role::Host ? 6000 : 4000) && t - p.lastRecv < 1000;
    if (deaf || t - p.lastRecv > 6000) {
      p.path.reset();
      p.routes.restart(t);
      setState(p, "lost");
      continue;
    }
    if (role_ == Role::Host && p.tailDue && p.path && p.path->kind != "tcp" && !p.active && !p.latest && p.out.empty() &&
        p.repairs.empty()) {
      double rtt = !std::isnan(p.clock.rtt) ? p.clock.rtt : p.path->rtt;
      if (t - p.tailAt > std::max(25.0, rtt * 1.5)) {
        // nothing followed the frame's last packet: once more (lost, it completes the frame; the gap before
        // it shows the viewer what else is missing; arrived, it is ignored) – as a retransmission
        p.tailDue = false;
        uint8_t b[4];
        putU32(b, p.tailSeq);
        onNack(p, b, 4);
      }
    }
    if (role_ == Role::Viewer) {
      // Abandoned partial frames must release their reservation even before the
      // first complete keyframe arrives. Keep long, actively receiving frames.
      for (auto it = p.frames.begin(); it != p.frames.end();) {
        if (t - it->second.first > 5000 && it->second.got != it->second.count) it = dropFrame(p, it);
        else ++it;
      }
      if (t - p.lastPing >= 500) {
        p.lastPing = t;
        uint8_t ping[8];
        putF64(ping, t);
        send(p, PING, ping, 8);
      }
      if (!p.missing.empty()) sendNacks(p, t);
      if (!p.next || p.waitSince || !p.frames.empty()) deliver(p, t);
      if (closed_) return;
      if (t - p.lastReport >= 1000) report(p, t);
    }
  }
}

void DirectEndpoint::report(Peer& p, double t) {
  auto& s = p.stats;
  Peer::Stats prev = p.havePrev ? p.prevStats : Peer::Stats{};
  if (!p.havePrev) prev.at = t - 1000;
  double packets = double(s.packets - prev.packets);
  double lostRaw = double(s.lost - prev.lost) - double(s.recovered - prev.recovered);
  double lost = std::max(0.0, lostRaw);
  double span = std::max(1.0, t - prev.at);
  Json out = Json::object();
  out.set("loss", packets + lost > 0 ? std::round(lost / (packets + lost) * 1000) / 10 : 0.0);
  double lostAll = double(s.lost - prev.lost);
  out.set("lossRaw", packets + lostAll > 0 ? std::round(lostAll / (packets + lostAll) * 1000) / 10 : 0.0);
  out.set("kbps", std::round(double(s.bytes - prev.bytes) * 8 / span));
  out.set("fps", std::round(double(s.frames - prev.frames) * 1000 / span));
  out.set("skips", double(s.skips - prev.skips));
  out.set("rtt", !std::isnan(p.clock.rtt) ? Json(std::round(p.clock.rtt * 10) / 10) : Json());
  out.set("path", p.path ? Json(p.path->kind) : Json());
  // the line (see onMedia): the frames' arrival speed and the time they waited in a queue – the middle values
  auto median = [](std::vector<double>& v) {
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return v[v.size() / 2];
  };
  if (!p.burstKbps.empty()) out.set("burst", std::round(median(p.burstKbps)));
  if (!p.queueMs.empty()) {
    out.set("qdMax", std::round(*std::max_element(p.queueMs.begin(), p.queueMs.end()) * 10) / 10);
    out.set("qd", std::round(median(p.queueMs) * 10) / 10);
  }
  p.burstKbps.clear();
  p.queueMs.clear();
  p.prevStats = s;
  p.prevStats.at = t;
  p.havePrev = true;
  p.lastReport = t;
  std::string text = out.dump();
  send(p, REPORT, reinterpret_cast<const uint8_t*>(text.data()), text.size());
  if (ev_.stats) ev_.stats(p.id, out);
}

}  // namespace ss
