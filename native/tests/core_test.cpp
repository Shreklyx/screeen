// Core tests: JSON, packets, room keys, and two endpoints exchanging frames over loopback (with lost
// packets asked for again). The cryptography's own tests: crypto_test.cpp.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>

#include "clock.h"
#include "crypto.h"
#include "crypto_core.h"
#include "direct.h"
#include "engine.h"
#include "json.h"
#include "net.h"
#include "websocket.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

using namespace ss;

static int failures = 0;
#define CHECK(c, what)                                     \
  do {                                                     \
    if (c) std::printf("ok   %s\n", what);                 \
    else { std::printf("FAIL %s\n", what); failures++; }   \
  } while (0)

static Bytes hex(const char* s) {
  Bytes b;
  for (size_t i = 0; s[i] && s[i + 1]; i += 2) {
    unsigned v;
    std::sscanf(s + i, "%2x", &v);
    b.push_back(uint8_t(v));
  }
  return b;
}

static std::string hexOf(const uint8_t* p, size_t n) { return toHex(p, n); }

static void jsonTests() {
  Json j = Json::parse(R"({"t":"signal","data":{"type":"direct-offer","udp":4294967295,"cands":[{"address":"10.0.0.2","port":5000}],"tcp":true,"s":"é\n\"x\""},"n":-1.5,"z":null})");
  CHECK(j["t"].str() == "signal" && j["data"]["udp"].num() == 4294967295.0 && j["data"]["cands"].items().size() == 1 && j["data"]["tcp"].b() && j["n"].num() == -1.5 && j["z"].isNull(), "JSON parse");
  CHECK(j["data"]["s"].str() == "é\n\"x\"", "JSON strings");
  Json again = Json::parse(j.dump());
  CHECK(again.dump() == j.dump(), "JSON round trip");
  CHECK(Json::parse("{bad").isNull() && Json::parse("[1,2").isNull(), "JSON rejects bad input");
  Offer o = Offer::fromJson(Json::parse(R"({"pub":"abc","cands":[{"address":"10.0.0.2","port":5000},{"address":"0.1.2.3","port":1},{"address":"1.2.3.4","port":70000},{"address":"5.6.7.8","port":9,"turn":true}]})"));
  CHECK(o.cands.size() == 2 && o.cands[1].turn, "candidates are checked");
  CHECK(direct_detail::isPrivate("192.168.1.5") && direct_detail::isPrivate("100.64.0.1") && !direct_detail::isPrivate("8.8.8.8"), "private ranges");
}

static void packetTests() {
  X25519 h = X25519::generate(), v = X25519::generate();
  direct_detail::Keys kh, kv;
  Bytes vp(v.pub.begin(), v.pub.end()), hp(h.pub.begin(), h.pub.end());
  CHECK(direct_detail::deriveKeys(h, vp, 42, kh) && direct_detail::deriveKeys(v, hp, 42, kv) && kh.toViewer == kv.toViewer && kh.toHost == kv.toHost, "both sides derive the same keys");
  AesGcm send(kh.toViewer.data()), recv(kv.toViewer.data()), wrong(kv.toHost.data());
  const char* msg = "frame";
  Bytes packet = direct_detail::seal(send, 1, 3, 42, 7, reinterpret_cast<const uint8_t*>(msg), 5);
  Bytes body;
  CHECK(direct_detail::unseal(recv, 1, packet.data(), packet.size(), body) && std::string(body.begin(), body.end()) == "frame", "packet opens with the right key");
  CHECK(!direct_detail::unseal(recv, 2, packet.data(), packet.size(), body) && !direct_detail::unseal(wrong, 1, packet.data(), packet.size(), body), "not with the wrong direction or key");
  // the room's own key mixed in: the same on both sides, other keys than without it (or with another)
  Bytes psk(16, 7), other(16, 8);
  direct_detail::Keys ph, pv, po;
  CHECK(direct_detail::deriveKeys(h, vp, 42, ph, psk) && direct_detail::deriveKeys(v, hp, 42, pv, psk) && ph.toViewer == pv.toViewer && ph.toHost == pv.toHost, "with the room's key: both sides the same keys");
  CHECK(direct_detail::deriveKeys(v, hp, 42, po, other) && po.toViewer != ph.toViewer && ph.toViewer != kh.toViewer, "another room key (or none): other keys");
  // the cipher: AEGIS-128L between two apps (with AES instructions), ChaCha20-Poly1305 with a browser (or a
  // CPU without them), AES-128-GCM with an older side – the same answer on both sides
  using direct_detail::chooseAead;
  const std::vector<std::string> app = {kAegis128L, kAes128Gcm, kChaCha20Poly1305}, web = {kChaCha20Poly1305, kAes128Gcm}, slowCpu = web,
                                 lastVersion = {kAes128Gcm, kChaCha20Poly1305}, older;
  auto both = [&](const std::vector<std::string>& a, const std::vector<std::string>& b, const char* want) {
    return std::string(chooseAead(a, b)) == want && std::string(chooseAead(b, a)) == want;
  };
  CHECK(both(app, app, kAegis128L) && both(app, web, kChaCha20Poly1305) && both(web, web, kChaCha20Poly1305) && both(app, slowCpu, kChaCha20Poly1305),
        "the cipher: AEGIS-128L between two apps, ChaCha20-Poly1305 with a browser or a CPU without AES");
  CHECK(both(app, lastVersion, kAes128Gcm) && both(app, older, kAes128Gcm) && both(web, older, kAes128Gcm), "an older app: AES-128-GCM");
  direct_detail::Keys ch, cv, ah, av;
  CHECK(direct_detail::deriveKeys(h, vp, 42, ch, psk, kChaCha20Poly1305) && direct_detail::deriveKeys(v, hp, 42, cv, psk, kChaCha20Poly1305) && ch.toViewer == cv.toViewer &&
            ch.toHost == cv.toHost && !std::equal(ch.toViewer.begin(), ch.toViewer.begin() + 16, ph.toViewer.begin()),
        "ChaCha20-Poly1305's keys: the same on both sides, 32 bytes, not AES's");
  CHECK(direct_detail::deriveKeys(h, vp, 42, ah, psk, kAegis128L) && direct_detail::deriveKeys(v, hp, 42, av, psk, kAegis128L) && ah.toViewer == av.toViewer && ah.toHost == av.toHost &&
            !std::equal(ah.toViewer.begin(), ah.toViewer.begin() + 16, ph.toViewer.begin()) && !std::equal(ah.toViewer.begin(), ah.toViewer.begin() + 16, ch.toViewer.begin()),
        "AEGIS-128L's keys: the same on both sides, its own");
  Aegis128L asend(ah.toViewer.data()), arecv(av.toViewer.data()), awrong(av.toHost.data());
  packet = direct_detail::seal(asend, 1, 3, 42, 9, reinterpret_cast<const uint8_t*>(msg), 5);
  CHECK(direct_detail::unseal(arecv, 1, packet.data(), packet.size(), body) && std::string(body.begin(), body.end()) == "frame" && !direct_detail::unseal(awrong, 1, packet.data(), packet.size(), body),
        "AEGIS-128L packets: open with the right key only");
  ChaCha20Poly1305 csend(ch.toViewer.data()), crecv(cv.toViewer.data()), cwrong(cv.toHost.data());
  packet = direct_detail::seal(csend, 1, 3, 42, 8, reinterpret_cast<const uint8_t*>(msg), 5);
  CHECK(direct_detail::unseal(crecv, 1, packet.data(), packet.size(), body) && std::string(body.begin(), body.end()) == "frame" && !direct_detail::unseal(cwrong, 1, packet.data(), packet.size(), body),
        "ChaCha20-Poly1305 packets: open with the right key only");
  Offer withList;
  withList.aead = web;
  Offer back = Offer::fromJson(withList.toJson());
  CHECK(back.aead == web && Offer::fromJson(Offer().toJson()).aead.empty(), "the offer carries the list (none from an older side)");
}

static void roomKeyTests() {
  // the same values as the website's (test/room-key.test.js) – computed apart, with Python's hmac
  Bytes key;
  for (int i = 0; i < 16; i++) key.push_back(uint8_t(i));
  CHECK(roomkey::base32(key) == "aaaqeayeaudaocajbifqydiob4" && roomkey::unbase32("aaaqeayeaudaocajbifqydiob4") == key, "the key in a link: base32 both ways");
  CHECK(roomkey::fromRoom("abc123.aaaqeayeaudaocajbifqydiob4") == key && roomkey::fromRoom("abc123").empty() && roomkey::fromRoom("abc123.aaaq").empty() && roomkey::fromRoom("abc123.AAAQEAYEAUDAOCAJBIFQYDIOB4").empty(), "the key from code.key");
  const char* pub = "QUJDREVGR0hJSktMTU5PUFFSU1RVVldYWVowMTIzNDU=";
  CHECK(roomkey::proof(key, "host", "0011223344556677", pub) == "UK0D35ordS81pSx+UUzQHQ==", "the sharer's proof");
  CHECK(roomkey::proof(key, "viewer", "0011223344556677", pub) == "svWv4TCw/ObLMyKUqLi+xg==", "the viewer's proof");
}

static void timerTest() {
  Loop loop;
  std::promise<int> result;
  auto done = result.get_future();
  int id = 0, calls = 0;
  loop.start();
  loop.post([&] {
    id = loop.setTimer(2, [&, retries = 0]() mutable {
      ++calls;
      if (++retries <= 25) return;
      loop.cancel(id);
      result.set_value(calls);
    }, true);
  });
  bool completed = done.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
  loop.stop();
  CHECK(completed && done.get() == 26, "repeating timer retains its counter and can cancel itself after 25 retries");
}

/** A connection closed while it is still being made, as when a viewer leaves just then: close() comes back, and nothing
 *  stays held (the reader once waited there for itself, and the sharer's whole engine for it). */
static void closedWhileConnectingTest() {
  sockaddr_in at{};
  at.sin_family = AF_INET;
  at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t n = sizeof at;
  auto door = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); // (nobody answers: the system connects by itself)
  bool there = bind(door, reinterpret_cast<sockaddr*>(&at), n) == 0 && listen(door, 128) == 0 && getsockname(door, reinterpret_cast<sockaddr*>(&at), &n) == 0;
  CHECK(there, "a port to connect to");
  if (!there) return;
  auto done = std::make_shared<std::promise<void>>();
  auto finished = done->get_future();
  std::thread([done, url = "ws://127.0.0.1:" + std::to_string(ntohs(at.sin_port)) + "/direct"] {
    for (int i = 0; i < 100; i++) {
      auto ws = openPlainWebSocket(url, {});
      std::this_thread::sleep_for(std::chrono::microseconds(i % 10 * 20)); // (at one moment of it or another)
      ws->close();
      ws->bufferedAmount();
    }
    done->set_value();
  }).detach();
  CHECK(finished.wait_for(std::chrono::seconds(20)) == std::future_status::ready, "a hundred connections closed while they are being made: each lets go");
}

/** Two endpoints in one loop exchange frames over loopback. `lossy`: the third packet of every frame
 *  never arrives (nor when it is asked for again) – only the parity can bring it back. */
static void endpointTest(bool lossy, bool chacha = false, bool independent = false) {
  Loop loop;
  loop.start();
  std::mutex mu;
  std::condition_variable cv;
  std::vector<std::pair<uint32_t, size_t>> got;
  std::vector<double> latencies;
  bool exact = true, audioFirst = false;
  size_t dropped = 0;
  size_t retransmitted = 0;
  std::string hostState, viewState, hostAead, viewAead;
  int keyframes = 0;
  DirectEndpoint *host = nullptr, *view = nullptr;
  bool ready = false;
  loop.post([&] {
    DirectEndpoint::Events he, ve;
    he.state = [&](const std::string&, const Json& i) {
      std::lock_guard<std::mutex> l(mu);
      hostState = i["state"].str() + "/" + i["path"].str("");
      hostAead = i["aead"].str(hostAead);
      cv.notify_all();
    };
    he.report = [&](const std::string&, const Json& r) {
      std::lock_guard<std::mutex> l(mu);
      dropped = size_t(r["droppedVideo"].num());
      cv.notify_all();
    };
    he.keyframe = [&](const std::string&) { keyframes++; };
    ve.state = [&](const std::string&, const Json& i) {
      std::lock_guard<std::mutex> l(mu);
      viewState = i["state"].str();
      viewAead = i["aead"].str(viewAead);
      cv.notify_all();
    };
    ve.media = [&](const MediaMeta& m, const uint8_t* d, size_t n) {
      std::lock_guard<std::mutex> l(mu);
      if (m.stream == 0) {
        const double delivered = nowMs();
        int id = d[0] | d[1] << 8;
        got.push_back({uint32_t(id), n});
        for (size_t i = 2; i < n; ++i) exact &= d[i] == uint8_t(i * 7 + id);
        if (independent && id >= 10) latencies.push_back(delivered - m.capture);
      } else {
        audioFirst = got.empty() && n == 4 && !std::memcmp(d, "pcm!", 4);
      }
      cv.notify_all();
    };
    host = new DirectEndpoint(loop, DirectEndpoint::Role::Host, "127.0.0.1", "", nullptr, he);
    view = new DirectEndpoint(loop, DirectEndpoint::Role::Viewer, "127.0.0.1", "", nullptr, ve);
    view->preferChaCha = chacha; // (the viewer as a browser: ChaCha20-Poly1305)
    if (lossy) {
      host->forceFec = 5;
      view->dropIncoming = [](uint8_t type, const uint8_t* b, size_t n) { return type == 3 && n >= kMediaHeader && b[0] == 0 && getU16(b + 12) == 2; };
    }
    if (independent) {
      host->forceFec = lossy ? 5 : 0;
      view->dropIncoming = [&](uint8_t type, const uint8_t* b, size_t n) {
        if (type != 3 || n < kMediaHeader || b[0] != 0 || getU32(b + 8) != 0 || getU16(b + 12) != 2) return false;
        // Hold one fragment behind its successors until encrypted repair.
        if (b[1] & 2) ++retransmitted;
        return lossy || !(b[1] & 2);
      };
    }
    host->open();
    view->open();
    PeerInfo info;
    info.session = 4242;
    info.secret = base64Encode(reinterpret_cast<const uint8_t*>("0123456789abcdef"), 16);
    host->addPeer("v", info, [&, info](bool ok1, Offer offer) {
      view->addPeer("host", info, [&, offer, ok1](bool ok2, Offer answer) {
        // both have their LAN addresses; loopback too, for a computer without a network
        Offer o = offer, a = answer;
        o.cands.push_back({"127.0.0.1", host->port(), false});
        a.cands.push_back({"127.0.0.1", view->port(), false});
        view->connectPeer("host", o);
        host->connectPeer("v", a);
        std::lock_guard<std::mutex> l(mu);
        ready = ok1 && ok2;
        cv.notify_all();
      });
    });
  });
  {
    std::unique_lock<std::mutex> l(mu);
    cv.wait_for(l, std::chrono::seconds(8), [&] { return hostState.rfind("connected", 0) == 0 && viewState == "connected"; });
  }
  CHECK(ready && hostState.rfind("connected", 0) == 0 && viewState == "connected", ("endpoints connect (" + hostState + ")").c_str());
  const std::string want = chacha || !crypto::hasAesInstructions() ? kChaCha20Poly1305 : kAegis128L;
  CHECK(hostAead == want && viewAead == want, ("both use " + want).c_str());
  // A frame's last packet lost and nothing after it (a still screen): no later packet shows the viewer the
  // gap – the sharer sends that packet again on its own, and the frame arrives whole.
  auto tailLost = [&](const char* what, std::function<void()> send, uint32_t id) {
    std::atomic<bool> set{false};
    loop.post([&] {
      view->dropIncoming = [](uint8_t type, const uint8_t* b, size_t n) {
        return type == 3 && n >= kMediaHeader && b[0] == 0 && !(b[1] & 2) && getU16(b + 12) + 1 == getU16(b + 14);
      };
      set = true;
    });
    while (!set) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const double t0 = nowMs();
    loop.post(send);
    std::unique_lock<std::mutex> l(mu);
    bool ok = cv.wait_for(l, std::chrono::seconds(3), [&] { return !got.empty() && got.back().first == id; });
    CHECK(ok && exact, (std::string(what) + ": the last frame's last packet lost – the sharer sends it again unasked, the frame arrives whole (" +
                        std::to_string(int(nowMs() - t0)) + " ms)").c_str());
  };
  if (independent) {
    auto sendFrame = [&](int id, size_t bytes) {
      auto frame = std::make_shared<Bytes>(bytes);
      for (size_t i = 0; i < bytes; ++i) (*frame)[i] = uint8_t(i * 7 + id);
      (*frame)[0] = uint8_t(id);
      (*frame)[1] = 0;
      MediaMeta m;
      m.key = m.independent = true;
      m.capture = nowMs();
      host->sendIndependent(m, frame);
    };
    loop.post([&] {
      sendFrame(0, 2u << 20);
      for (int id = 1; id < 10; ++id) sendFrame(id, 8192);
      MediaMeta m;
      m.stream = 1;
      host->sendMedia(m, reinterpret_cast<const uint8_t*>("pcm!"), 4);
    });
    {
      std::unique_lock<std::mutex> l(mu);
      cv.wait_for(l, std::chrono::seconds(5), [&] { return got.size() >= 2 && dropped == 8; });
      CHECK(got == (std::vector<std::pair<uint32_t, size_t>>{{0, 2u << 20}, {9, 8192}}) && dropped == 8, "busy peer finishes active frame, cancels eight stale waiting frames and delivers latest");
      CHECK(audioFirst, "audio arrives before paced video completes");
    }
    // A serial dispatch measures socket+packetization+decryption+reassembly on
    // this loopback path. It excludes device capture, codec and display time.
    for (int id = 10; id < 110; id++) {
      loop.post([&, id] { sendFrame(id, 8192); });
      std::unique_lock<std::mutex> l(mu);
      if (!cv.wait_for(l, std::chrono::seconds(2), [&] { return !got.empty() && got.back().first == uint32_t(id); })) break;
    }
    {
      std::lock_guard<std::mutex> l(mu);
      CHECK(exact && latencies.size() == 100, "independent frame bytes match before and after repair and pacing");
      if (latencies.size() == 100) {
        std::sort(latencies.begin(), latencies.end());
        std::printf("loopback 8192-byte independent transport, FEC=%d, n=100: p50 %.3f p95 %.3f p99 %.3f ms\n",
                    lossy, latencies[49], latencies[94], latencies[98]);
      }
      if (!lossy) CHECK(retransmitted > 0, "missing fragment arrives after successors by encrypted NACK");
    }
    if (!lossy) tailLost("independent frames", [&] { sendFrame(110, 5 * kMaxData - 3); }, 110);
  } else {
    // 30 frames of ~5 packets each
    loop.post([&] {
      for (int n = 0; n < 30; n++) {
        Bytes frame(5 * kMaxData + 17 + n);
        for (size_t i = 0; i < frame.size(); i++) frame[i] = uint8_t(i * 7 + n);
        frame[0] = uint8_t(n);
        frame[1] = 0;
        MediaMeta m;
        m.stream = 0;
        m.key = n == 0;
        m.ts = n;
        m.capture = nowMs();
        host->sendMedia(m, frame.data(), frame.size());
      }
    });
    {
      std::unique_lock<std::mutex> l(mu);
      cv.wait_for(l, std::chrono::seconds(5), [&] { return got.size() >= 30; });
    }
    bool inOrder = got.size() == 30;
    for (size_t i = 0; inOrder && i < got.size(); i++) inOrder = got[i].first == i && got[i].second == 5 * kMaxData + 17 + i;
    if (!lossy) {
      CHECK(inOrder, "30 frames arrive whole and in order");
      tailLost("frames in order", [&] {
        Bytes frame(5 * kMaxData + 47);
        for (size_t i = 0; i < frame.size(); i++) frame[i] = uint8_t(i * 7 + 30);
        frame[0] = 30;
        frame[1] = 0;
        MediaMeta m;
        m.stream = 0;
        m.ts = 30;
        m.capture = nowMs();
        host->sendMedia(m, frame.data(), frame.size());
      }, 30);
    } else {
      std::atomic<uint64_t> rebuilt{0};
      std::atomic<bool> asked{false};
      loop.post([&] {
        rebuilt = view->fecRebuilt();
        asked = true;
      });
      while (!asked) std::this_thread::sleep_for(std::chrono::milliseconds(2));
      CHECK(inOrder && rebuilt >= 30, ("a lost packet in every frame: parity rebuilds them, the frames arrive whole and in order (" + std::to_string(got.size()) + " frames, " +
                                       std::to_string(rebuilt.load()) + " rebuilt)").c_str());
    }
  }
  std::atomic<bool> closed{false};
  loop.post([&] {
    delete view;
    delete host;
    closed = true;
  });
  while (!closed) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  loop.stop();
}

int main() {
  static_assert(gamingSession(SessionType::LocalGaming) && !controlSession(SessionType::LocalGaming));
  static_assert(gamingSession(SessionType::EsportGaming) && controlSession(SessionType::EsportGaming));
  CHECK(std::string(sessionTypeName(SessionType::LocalGaming)) == "screen", "local controls stay on the host in a view-only room");
  netInit();
  jsonTests();
  packetTests();
  roomKeyTests();
  timerTest();
  closedWhileConnectingTest();
  endpointTest(false);
  endpointTest(true);
  endpointTest(false, false, true);
  endpointTest(true, true, true);
  endpointTest(false, true); // (with ChaCha20-Poly1305, as with a browser)
  std::printf(failures ? "%d FAILED\n" : "ALL PASS\n", failures);
  return failures ? 1 : 0;
}
