// The ways between the two ends. First the choice alone (core/routes.h) on made-up networks, where time is only counted:
// which way it takes, how soon it leaves a dead one, and that it does not run to and fro. Then two real endpoints
// (core/direct.cpp), and between them a stand-in for what a network does – an address that changes (another network, a
// router that gave the connection a new port), a direct way that dies while the server's still works, one that opens
// late, an address the other end never told, a server that answers only later. The picture and the mouse have to go on by
// themselves, and soon: no waiting for a new connection, no picture that stands still for good. And what went through the
// WebSocket meanwhile is not taken for lost once the picture goes over UDP again.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "clock.h"
#include "crypto.h"
#include "crypto_core.h"
#include "direct.h"
#include "net.h"
#include "routes.h"
#include "websocket.h"

using namespace ss;

static std::mutex gOut;
static std::atomic<int> failures{0};
static void check(bool ok, const std::string& what) {
  std::lock_guard<std::mutex> l(gOut);
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  std::fflush(stdout);
  if (!ok) failures++;
}

static std::string ms(double v) { return std::to_string(long(std::lround(v))) + " ms"; }

/* ------------------------------------------------ the choice alone */

using By = Routes::By;

/** A network that is only counted: ways that answer after a time, or do not. */
struct Net {
  struct Way {
    std::string name;
    By by;
    bool local;
    double rtt;        // there and back (ms)
    double jitter = 0; // up to this much more, each time anew
    double loss = 0;   // of the questions and answers together (0–1)
    bool up = true;
  };
  std::vector<Way> ways;
  Routes routes;
  std::mt19937 rng{7};
  double t = 1000;
  std::multimap<double, std::array<uint8_t, 8>> answers; // when → which
  int asked = 0;
  struct Changed {
    double at;
    Routes::Change why;
    std::string to;
  };
  std::vector<Changed> changes;

  Way& operator[](const std::string& name) {
    return *std::find_if(ways.begin(), ways.end(), [&](const Way& w) { return w.name == name; });
  }
  void begin() {
    for (const Way& w : ways) routes.add(w.name, 1, w.by, w.local, t);
    routes.search(t, 10000);
  }
  void note(Routes::Change c) {
    if (c != Routes::Change::None) changes.push_back({t, c, routes.used()->address});
  }
  void run(double forMs) {
    std::uniform_real_distribution<double> part(0, 1);
    const double end = t + forMs;
    // the server's way only after half a second, the WebSocket when no UDP answers (as direct.cpp does)
    auto usable = [&](const Routes::Route& r) { return r.by == By::Direct || (r.by == By::Relay && t >= 1500) || (r.by == By::Tcp && t >= 2500 && !routes.udpAnswers(t)) || &r == routes.used(); };
    for (double tick = t; tick < end;) {
      while (!answers.empty() && answers.begin()->first <= tick) {
        t = answers.begin()->first;
        const auto id = answers.begin()->second;
        answers.erase(answers.begin());
        note(routes.answered(id.data(), t));
      }
      t = tick;
      std::vector<Routes::Ask> asks;
      note(routes.tick(t, usable, asks));
      for (const Routes::Ask& a : asks) {
        ++asked;
        auto w = std::find_if(ways.begin(), ways.end(), [&](const Way& x) { return x.name == a.address; });
        if (w != ways.end() && w->up && part(rng) >= w->loss) answers.insert({t + w->rtt + w->jitter * part(rng), a.id});
      }
      tick += 5;
    }
    t = end;
  }
  std::string used() const { return routes.used() ? routes.used()->address : ""; }
  std::string kind() const { return routes.used() ? routes.used()->kind() : ""; }
  int count(Routes::Change why) const {
    return int(std::count_if(changes.begin(), changes.end(), [&](const Changed& c) { return c.why == why; }));
  }
};

static void choice() {
  {
    Net n;
    n.ways = {{"wifi", By::Direct, true, 3}, {"cable", By::Direct, true, 0.7}};
    n["cable"].up = false; // (its answer comes a moment later)
    n.begin();
    n.run(40);
    n["cable"].up = true;
    const bool first = n.used() == "wifi";
    n.run(1000);
    check(first && n.used() == "cable" && n.kind() == "lan", "cable and Wi-Fi: the cable, although the Wi-Fi answered first (after " + ms(n.changes.back().at - 1000) + ")");
  }
  {
    Net n;
    n.ways = {{"a", By::Direct, true, 0.7}, {"b", By::Direct, true, 0.9}, {"c", By::Direct, true, 0.6}};
    for (auto& w : n.ways) w.jitter = 0.4;
    n.begin();
    n.run(600000);
    check(n.changes.size() == 1, "three ways as good as each other: the first one stays in use for ten minutes (" + std::to_string(n.changes.size() - 1) + " changes)");
  }
  {
    Net n;
    n.ways = {{"vpn", By::Direct, true, 25}, {"router", By::Direct, false, 12}};
    n["router"].up = false;
    n.begin();
    n.run(100);
    const std::string before = n.kind();
    n.run(900);
    const std::string alone = n.kind();
    n["router"].up = true;
    n.run(3000);
    check(before == "lan" && alone == "internet" && n.used() == "router", "a VPN's local address that is slow gets what the internet gets, and the faster way is used instead");
  }
  {
    Net n;
    n.ways = {{"router", By::Direct, false, 18}, {"server", By::Relay, false, 17}};
    n["router"].up = false;
    n.begin();
    n.run(30000);
    const bool relay = n.used() == "server";
    n["router"].up = true;
    const double t = n.t;
    n.run(5000);
    check(relay && n.used() == "router" && n.count(Routes::Change::Dead) == 0, "a direct way that opens after half a minute is used, even when the server's is a little faster (after " + ms(n.changes.back().at - t) + ")");
  }
  {
    Net n, m;
    n.ways = {{"router", By::Direct, false, 60}, {"server", By::Relay, false, 17}};
    n.begin();
    n.run(5000);
    m.ways = {{"router", By::Direct, false, 24}, {"server", By::Relay, false, 17}};
    m.begin();
    m.run(60000);
    check(n.used() == "server" && m.used() == "router", "the server's way instead of a direct one only when it saves a lot (17 ms for 60, not for 24)");
  }
  {
    // half an hour of a bad line, and the way through the server as bad as the direct one
    Net n;
    n.ways = {{"router", By::Direct, false, 20, 25, 0.03}, {"server", By::Relay, false, 28, 25, 0.03}, {"other", By::Direct, true, 0, 0, 0, false}};
    n.begin();
    n.run(1800000);
    check(n.changes.size() <= 3 && n.used() == "router", "a bad line (3% lost, up to 25 ms late) for half an hour: it does not run to and fro (" + std::to_string(n.changes.size() - 1) + " changes)");
    check(n.asked < 1800 * 25, "… and asks little: " + std::to_string(n.asked / 1800) + " small packets a second");
  }
  {
    Net n;
    n.ways = {{"router", By::Direct, false, 20}, {"server", By::Relay, false, 26}};
    n.begin();
    n.run(20000);
    for (int i = 0; i < 50; ++i) {
      for (auto& w : n.ways) w.up = false;
      n.run(700 + 13 * i);
      for (auto& w : n.ways) w.up = true;
      n.run(4000);
    }
    check(n.changes.size() == 1 && n.used() == "router", "the whole network stops for a second, fifty times: nothing to change (" + std::to_string(n.changes.size() - 1) + " changes)");
  }
  for (double rtt : {1.0, 20.0, 90.0}) {
    double longest = 0;
    bool all = true;
    for (int i = 0; i < 40; ++i) {
      Net n;
      n.rng.seed(unsigned(i));
      n.ways = {{"direct", By::Direct, rtt < 10, rtt}, {"server", By::Relay, false, 17}};
      if (rtt > 40) n.ways[1].rtt = 88;
      n.begin();
      n.run(20000 + 51 * i);
      const bool was = n.used() == "direct";
      n["direct"].up = false;
      const double t = n.t;
      n.run(3000);
      all = all && was && n.used() == "server" && n.count(Routes::Change::Dead) == 1;
      longest = std::max(longest, n.changes.back().at - t);
    }
    check(all && longest < 700, "a direct way of " + ms(rtt) + " dies: the server's is used after " + ms(longest) + " at the most");
  }
  {
    Net n;
    n.ways = {{"router", By::Direct, false, 20}, {"server", By::Relay, false, 26}, {"websocket", By::Tcp, false, 27}};
    for (auto& w : n.ways) w.up = w.by == By::Tcp;
    n.begin();
    n.run(4000);
    const bool socket = n.used() == "websocket" && n.kind() == "tcp";
    n["server"].up = true;
    n.run(15000);
    const bool back = n.used() == "server";
    for (auto& w : n.ways) w.up = w.by == By::Tcp;
    const double t = n.t;
    n.run(4000);
    check(socket && back && n.used() == "websocket", "the WebSocket only while no UDP gets through (back to it after " + ms(n.changes.back().at - t) + ")");
  }
  {
    Routes r;
    r.add("told", 1, By::Direct, true, 0);
    r.search(0, 1000);
    bool news = r.came("seen", 5, By::Direct, true, 10), again = r.came("seen", 5, By::Direct, true, 20), told = r.came("told", 1, By::Direct, true, 20);
    for (int i = 0; i < 100; ++i) r.came("x" + std::to_string(i), 9, By::Direct, true, 30 + i);
    const size_t flood = r.size();
    check(news && !again && !told && flood == 1 + Routes::kMaxSeen, "addresses that were seen: taken up once, never more than a few");
    check(r.came("later", 9, By::Direct, true, 5000) && r.size() == flood, "… a later one takes the oldest one's place");
  }
}

/* ------------------------------------------------ two endpoints and a network */

static const char* const kHere = "127.0.0.1";
static const uint8_t kSecret[] = "0123456789abcdef";

/** Between the two ends, both ways: the viewer reaches the sharer at `forViewer`, the sharer the viewer at
 *  `forSharer` – as through a router. (Everything on the loop's thread.) */
class Middle {
 public:
  explicit Middle(Loop& loop, double delayMs = 0) : loop_(loop), delay_(delayMs) {
    renew(viewerSide_, true);
    renew(sharerSide_, false);
  }
  ~Middle() {
    loop_.unwatch(viewerSide_->handle());
    loop_.unwatch(sharerSide_->handle());
  }
  uint16_t forViewer() const { return viewerSide_->port(); }
  uint16_t forSharer() const { return sharerSide_->port(); }
  /** Where the two really are. */
  void between(uint16_t sharer, uint16_t viewer) {
    sharer_ = sharer;
    viewer_ = viewer;
  }
  /** The viewer comes from another port from now on; what is sent to the earlier one is lost. */
  void changeViewersAddress() { renew(sharerSide_, false); }
  void open(bool on) { open_ = on; }

 private:
  void renew(std::unique_ptr<UdpSocket>& s, bool viewers) {
    if (s) loop_.unwatch(s->handle());
    s.reset(new UdpSocket);
    s->open(true);
    loop_.watch(s->handle(), [this, viewers] { pass(viewers); });
  }
  void pass(bool fromViewer) {
    UdpSocket& in = fromViewer ? *viewerSide_ : *sharerSide_;
    static thread_local std::vector<uint8_t> buf(65536);
    std::string ip;
    uint16_t port;
    for (int n; (n = in.recvFrom(buf.data(), buf.size(), ip, port)) >= 0;) {
      if (!open_ || port != (fromViewer ? viewer_ : sharer_)) continue;
      if (delay_ <= 0) {
        go(fromViewer, buf.data(), size_t(n));
      } else {
        auto kept = std::make_shared<Bytes>(buf.data(), buf.data() + n);
        loop_.setTimer(delay_, [this, fromViewer, kept] { go(fromViewer, kept->data(), kept->size()); });
      }
    }
  }
  void go(bool fromViewer, const uint8_t* d, size_t n) {
    if (fromViewer) sharerSide_->sendTo(kHere, sharer_, d, n);
    else viewerSide_->sendTo(kHere, viewer_, d, n);
  }
  Loop& loop_;
  double delay_;
  bool open_ = true;
  uint16_t sharer_ = 0, viewer_ = 0;
  std::unique_ptr<UdpSocket> viewerSide_, sharerSide_;
};

/** The server's UDP port, as much of it as the ends need (server/direct-relay.js): registration, and one end's packets
 *  passed on to the other. */
class Server {
 public:
  explicit Server(Loop& loop) : loop_(loop) {
    socket_.open(true);
    loop_.watch(socket_.handle(), [this] { read(); });
  }
  ~Server() { loop_.unwatch(socket_.handle()); }
  uint16_t port() const { return socket_.port(); }
  /** Whether anything gets through to it (a firewall; the server not running). */
  void open(bool on) { open_ = on; }
  int passed = 0;

 private:
  void read() {
    static thread_local std::vector<uint8_t> buf(65536);
    std::string ip;
    uint16_t port;
    for (int n; (n = socket_.recvFrom(buf.data(), buf.size(), ip, port)) >= 0;) {
      if (!open_) continue;
      if (n >= 30 && buf[0] == 0x52) {
        ends_[buf[1]] = port;
        uint8_t ack[37] = {0x41, buf[1]}, mac[32];
        std::memcpy(ack + 2, &buf[2], 12);
        ack[14] = 4;
        ack[15] = 127;
        ack[18] = 1;
        ack[19] = uint8_t(port >> 8);
        ack[20] = uint8_t(port);
        crypto::hmacSha256(kSecret, 16, ack, 21, mac);
        std::memcpy(ack + 21, mac, 16);
        socket_.sendTo(ip, port, ack, sizeof ack);
      } else if (n >= 30 && buf[0] == 0x53) {
        for (int role : {1, 2})
          if (ends_.count(role) && ends_.count(3 - role) && ends_[role] == port) {
            ++passed;
            socket_.sendTo(kHere, ends_[3 - role], buf.data(), size_t(n));
          }
      }
    }
  }
  Loop& loop_;
  UdpSocket socket_;
  bool open_ = true;
  std::map<int, uint16_t> ends_; // 1: the sharer's port, 2: the viewer's
};

/** The server's WebSocket path, as much of it as the ends need: what one end sends, the other one gets – in order, and
 *  `delay` later. (Everything on the loop's thread.) */
class Sockets {
 public:
  Sockets(Loop& loop, double delayMs) : loop_(loop), delay_(delayMs) {}
  WebSocketFactory factory(int side) {
    return [this, side](const std::string&, WebSocketEvents ev) -> std::unique_ptr<WebSocket> {
      ends_[side] = std::make_shared<End>();
      ends_[side]->ev = std::move(ev);
      auto end = ends_[side];
      loop_.post([end] { if (!end->closed && end->ev.open) end->ev.open(); });
      return std::make_unique<Socket>(*this, side, end);
    };
  }

 private:
  struct End {
    WebSocketEvents ev;
    bool ready = false, closed = false;
  };
  struct Socket : WebSocket {
    Sockets& bus;
    int side;
    std::shared_ptr<End> end;
    Socket(Sockets& b, int s, std::shared_ptr<End> e) : bus(b), side(s), end(std::move(e)) {}
    ~Socket() override { close(); }
    void sendText(const std::string&) override {
      auto e = end;
      bus.loop_.post([e] {
        if (e->closed) return;
        e->ready = true;
        e->ev.text("ok");
      });
    }
    void sendBinary(const uint8_t* d, size_t n) override {
      auto kept = std::make_shared<Bytes>(d, d + n);
      Sockets* b = &bus;
      const int other = 1 - side;
      bus.loop_.setTimer(bus.delay_, [b, other, kept] {
        auto to = b->ends_[other];
        if (to && to->ready && !to->closed) to->ev.binary(kept->data(), kept->size());
      });
    }
    size_t bufferedAmount() const override { return 0; }
    bool isOpen() const override { return end->ready && !end->closed; }
    void close() override { end->closed = true; }
  };
  Loop& loop_;
  double delay_;
  std::shared_ptr<End> ends_[2]; // 0: the sharer's, 1: the viewer's
};

/** A sharer and a viewer: a small picture every 10 ms one way, the mouse every 10 ms the other way – and when each of
 *  them arrived. */
struct Pair {
  Loop loop;
  std::unique_ptr<Middle> middle, second;
  std::unique_ptr<Server> server;
  std::unique_ptr<Sockets> sockets;
  std::unique_ptr<DirectEndpoint> sharer, viewer;
  std::mutex mu;
  std::condition_variable cv;
  std::vector<double> pictures, moves; // when they arrived
  std::vector<double> took;            // … the picture's way (ms)
  std::string sharerPath, viewerPath, sharerState, viewerState;
  std::vector<std::string> ways; // the sharer's, one after the other
  int losts = 0;
  int sending = 0;

  ~Pair() {
    onLoop([&] {
      loop.cancel(sending);
      viewer.reset();
      sharer.reset();
      middle.reset();
      second.reset();
      server.reset();
    });
    loop.stop();
  }
  void onLoop(const std::function<void()>& fn) {
    std::mutex m;
    std::condition_variable c;
    bool done = false;
    loop.post([&] {
      fn();
      std::lock_guard<std::mutex> l(m);
      done = true;
      c.notify_all();
    });
    std::unique_lock<std::mutex> l(m);
    c.wait(l, [&] { return done; });
  }

  struct Setup {
    bool server = false;
    bool open = true;         // the direct way, at first
    bool tellViewers = true;  // the sharer is told where the viewer is (else a wrong port)
    double delay = 0;         // of the direct way (each way, ms)
    double secondDelay = -1;  // another direct way, if there is one
    bool sockets = false;     // the server's WebSocket path is there too
    bool serverOpen = true;   // the server's UDP port, at first
  };
  void start(const Setup& s) {
    loop.start();
    onLoop([&] {
      middle.reset(new Middle(loop, s.delay));
      if (s.secondDelay >= 0) second.reset(new Middle(loop, s.secondDelay));
      if (s.server) server.reset(new Server(loop));
      if (server) server->open(s.serverOpen);
      if (s.sockets) sockets.reset(new Sockets(loop, 15));
      const std::string url = s.sockets ? "ws://stand-in/direct" : "";
      middle->open(s.open);
      DirectEndpoint::Events he, ve;
      he.state = [this](const std::string&, const Json& i) { state(i, sharerState, sharerPath, true); };
      ve.state = [this](const std::string&, const Json& i) { state(i, viewerState, viewerPath, false); };
      he.input = [this](const std::string&, const uint8_t*, size_t, double) {
        std::lock_guard<std::mutex> l(mu);
        moves.push_back(nowMs());
        cv.notify_all();
      };
      ve.media = [this](const MediaMeta& m, const uint8_t*, size_t) {
        std::lock_guard<std::mutex> l(mu);
        pictures.push_back(nowMs());
        took.push_back(pictures.back() - m.capture);
        cv.notify_all();
      };
      sharer.reset(new DirectEndpoint(loop, DirectEndpoint::Role::Host, kHere, url, sockets ? sockets->factory(0) : nullptr, he));
      viewer.reset(new DirectEndpoint(loop, DirectEndpoint::Role::Viewer, kHere, url, sockets ? sockets->factory(1) : nullptr, ve));
      sharer->open();
      viewer->open();
      middle->between(sharer->port(), viewer->port());
      if (second) second->between(sharer->port(), viewer->port());
      PeerInfo info;
      info.session = 77;
      info.secret = base64Encode(kSecret, 16);
      info.port = server ? server->port() : 0;
      sharer->addPeer("v", info, [this, info, s](bool, Offer offer) {
        viewer->addPeer("host", info, [this, s, offer](bool, Offer answer) {
          Offer o = offer, a = answer;
          o.cands = {{kHere, middle->forViewer(), false}};
          a.cands = {{kHere, s.tellViewers ? middle->forSharer() : uint16_t(9), false}};
          if (second) {
            o.cands.push_back({kHere, second->forViewer(), false});
            a.cands.push_back({kHere, second->forSharer(), false});
          }
          viewer->connectPeer("host", o);
          sharer->connectPeer("v", a);
        });
      });
      sending = loop.setTimer(10, [this] {
        auto frame = std::make_shared<Bytes>(900, uint8_t(1));
        MediaMeta m;
        m.key = m.independent = true;
        m.capture = nowMs();
        sharer->sendIndependent(m, frame);
        const uint8_t move[12] = {};
        viewer->sendInput("host", move, sizeof move);
      }, true);
    });
  }
  void state(const Json& i, std::string& st, std::string& path, bool isSharer) {
    std::lock_guard<std::mutex> l(mu);
    st = i["state"].str();
    path = i["path"].str("");
    if (st == "lost" || st == "failed") losts++;
    if (isSharer && st == "connected" && (ways.empty() || ways.back() != path)) ways.push_back(path);
    cv.notify_all();
  }
  bool wait(double ms, const std::function<bool()>& what) {
    std::unique_lock<std::mutex> l(mu);
    return cv.wait_for(l, std::chrono::duration<double, std::milli>(ms), what);
  }
  bool connected(double ms = 7000) {
    return wait(ms, [&] { return sharerState == "connected" && viewerState == "connected" && pictures.size() > 20 && moves.size() > 20; });
  }
  /** How long nothing came after `since`, and that it goes on after it (the last ones are newer than `fresh` ms). */
  struct Pause {
    double ms = 0;
    bool goesOn = false;
  };
  Pause pause(std::vector<double>& at, double since) {
    std::lock_guard<std::mutex> l(mu);
    Pause p;
    double last = since;
    for (double t : at) {
      if (t < since) continue;
      p.ms = std::max(p.ms, t - last);
      last = t;
    }
    p.goesOn = nowMs() - last < 300;
    if (!p.goesOn) p.ms = nowMs() - last;
    return p;
  }
};

static void sleepMs(double v) { std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(v)); }

/** The viewer's address changes in the middle of it (another network; its router gave the connection another port). */
static void addressChanges() {
  Pair p;
  p.start({});
  check(p.connected(), "address change: connected");
  sleepMs(500);
  const double t = nowMs();
  p.onLoop([&] { p.middle->changeViewersAddress(); });
  sleepMs(4500);
  auto picture = p.pause(p.pictures, t), mouse = p.pause(p.moves, t);
  check(picture.goesOn && picture.ms < 1500, "the viewer's address changed: the picture goes on (" + std::string(picture.goesOn ? "after " : "NOT for ") + ms(picture.ms) + ")");
  check(mouse.goesOn && mouse.ms < 300, "… and the mouse never stopped (longest " + ms(mouse.ms) + ")");
  check(p.losts == 0, "… without a new connection");
}

/** The direct way dies; the server's is there. */
static void directDies() {
  Pair p;
  Pair::Setup s;
  s.server = true;
  p.start(s);
  check(p.connected() && p.sharerPath == "lan", "direct way dies: connected directly at first");
  sleepMs(1500);
  const double t = nowMs();
  p.onLoop([&] { p.middle->open(false); });
  sleepMs(4500);
  auto picture = p.pause(p.pictures, t), mouse = p.pause(p.moves, t);
  check(picture.goesOn && picture.ms < 1500, "the direct way died: the picture goes on through the server (" + std::string(picture.goesOn ? "after " : "NOT for ") + ms(picture.ms) + ")");
  check(mouse.goesOn && mouse.ms < 1500, "… the mouse too (" + std::string(mouse.goesOn ? "after " : "NOT for ") + ms(mouse.ms) + ")");
  check(p.losts == 0 && p.sharerPath == "relay" && p.viewerPath == "relay", "… both know it (" + p.sharerPath + ", " + p.viewerPath + ")");
}

/** Only the server's way at first; a direct one is there later (the first search is over by then). */
static void directOpensLate() {
  Pair p;
  Pair::Setup s;
  s.server = true;
  s.open = false;
  p.start(s);
  const double t0 = nowMs();
  check(p.connected() && p.sharerPath == "relay", "direct way late: through the server at first (after " + ms(nowMs() - t0) + ")");
  sleepMs(std::max(0.0, t0 + 11500 - nowMs()));
  const double t = nowMs();
  p.onLoop([&] { p.middle->open(true); });
  const bool found = p.wait(6000, [&] { return p.sharerPath == "lan" && p.viewerPath == "lan"; });
  check(found, "a direct way opened later: both use it" + (found ? " (after " + ms(nowMs() - t) + ")" : std::string(" – NOT")));
  auto picture = p.pause(p.pictures, t), mouse = p.pause(p.moves, t);
  check(picture.goesOn && picture.ms < 300 && mouse.goesOn && mouse.ms < 300, "… and nothing stops while they change (longest " + ms(std::max(picture.ms, mouse.ms)) + ")");
}

/** The sharer was told a wrong address (a router that uses another port for every address): it sees the right one. */
static void addressNotTold() {
  Pair p;
  Pair::Setup s;
  s.tellViewers = false;
  p.start(s);
  const bool ok = p.connected();
  check(ok && p.sharerPath == "lan", std::string("an address that was not told: the sharer answers where the viewer's packets come from") + (ok ? "" : " – NOT (" + p.sharerState + ")"));
}

/** Nothing gets through any more: the connection is given up (and made anew by the app), not kept as it is. */
static void nothingLeft() {
  Pair p;
  p.start({});
  check(p.connected(), "no way left: connected");
  const double t = nowMs();
  p.onLoop([&] { p.middle->open(false); });
  const bool lost = p.wait(8000, [&] { return p.sharerState == "lost" && p.viewerState == "lost"; });
  check(lost, "no way left: both give the connection up" + (lost ? " (after " + ms(nowMs() - t) + ")" : std::string(" – NOT")));
}

/** A picture whose frames need the one before them (H.265's), sent one by one – and what is asked for again. */
struct Frames {
  Loop loop;
  std::unique_ptr<Middle> middle;
  std::unique_ptr<Sockets> sockets;
  std::unique_ptr<DirectEndpoint> sharer, viewer;
  std::mutex mu;
  std::condition_variable cv;
  std::string paths[2];
  uint32_t next = 0;               // the frame that has to come now
  double firstAt = 0;              // (when the first one was there)
  bool inOrder = true;             // … and every one did, whole
  std::set<uint32_t> asked;        // the packets asked for again
  int keyframes = 0, udp = 0, tcp = 0;
  double loss = 0;                 // the most the viewer reported (%)
  int timer = 0, toSend = 0;
  uint32_t sent = 0;
  double ticked = 0;
  std::atomic<double> late{0};     // the longest that this computer let the loop wait beyond its time
  std::function<bool(uint32_t frame, uint16_t index)> lose; // (UDP: this packet is lost, the first time)
  std::vector<double> took;                                 // from sending a frame to having it
  // what must arrive whole, beside the picture (bulk.h): from the sharer, from the viewer
  struct Whole {
    uint32_t wrote = 0, all = 0, got = 0;
    bool same = true, broken = false;
  } whole[2];
  static constexpr size_t kLittle = 512 * 1024; // (written on while less than this waits)
  static Bytes record(int from, uint32_t n) {
    Bytes b(100000 + (n * 7919 + size_t(from)) % 100000);
    for (size_t i = 0; i < b.size(); i++) b[i] = uint8_t(((n * 2 + uint32_t(from)) * 2654435761u + uint32_t(i) * 40503u) >> 13);
    return b;
  }
  void feed(int from) {
    DirectEndpoint& e = from ? *viewer : *sharer;
    const std::string id = from ? "host" : "v";
    Whole& w = whole[from];
    while (w.wrote < w.all && e.bulkWaiting(id) < kLittle)
      if (!e.writeBulk(id, Bulk::Data, record(from, w.wrote++))) w.same = false;
    if (w.wrote < w.all) e.askBulkRoom(id, kLittle);
  }
  void events(DirectEndpoint::Events& ev, int at) { // (at: whose they are)
    ev.bulk = [this, at](const std::string& id, Bulk::Stream s, Bytes r) {
      Whole& w = whole[1 - at];
      (at ? *viewer : *sharer).releaseBulk(id, r.size());
      std::lock_guard<std::mutex> l(mu);
      w.same = w.same && s == Bulk::Data && r == record(1 - at, w.got);
      w.got++;
      cv.notify_all();
    };
    ev.bulkRoom = [this, at](const std::string&) { feed(at); };
    ev.bulkBroken = [this, at](const std::string&) { whole[1 - at].broken = true; };
  }
  /** So many records both ways from now on, while everything else goes on. */
  void sendWhole(uint32_t records) {
    onLoop([&] {
      sharer->openBulk("v");
      viewer->openBulk("host");
      for (int from = 0; from < 2; from++) {
        whole[from].all += records;
        feed(from);
      }
    });
  }

  explicit Frames(double socketDelay, bool olderSharer = false) {
    loop.start();
    onLoop([&] {
      middle.reset(new Middle(loop));
      sockets.reset(new Sockets(loop, socketDelay));
      DirectEndpoint::Events he, ve;
      he.state = [this](const std::string&, const Json& i) { path(0, i); };
      ve.state = [this](const std::string&, const Json& i) { path(1, i); };
      he.keyframe = [this](const std::string&) {
        std::lock_guard<std::mutex> l(mu);
        // (the first one is asked for as soon as there is a connection, and again until it is there: that question may
        // still be on its way when it is)
        if (next > 0 && nowMs() - firstAt > 100) keyframes++;
      };
      he.report = [this](const std::string&, const Json& r) {
        std::lock_guard<std::mutex> l(mu);
        loss = std::max(loss, r["lossRaw"].num(0));
      };
      ve.media = [this](const MediaMeta& m, const uint8_t* d, size_t n) {
        std::lock_guard<std::mutex> l(mu);
        inOrder = inOrder && m.id == next && n == size(m.id) && std::all_of(d, d + n, [&](uint8_t b) { return b == uint8_t(m.id); });
        if (!next) firstAt = nowMs();
        next = m.id + 1;
        took.push_back(nowMs() - m.capture);
        cv.notify_all();
      };
      events(he, 0);
      events(ve, 1);
      sharer.reset(new DirectEndpoint(loop, DirectEndpoint::Role::Host, kHere, "ws://stand-in/direct", sockets->factory(0), he));
      viewer.reset(new DirectEndpoint(loop, DirectEndpoint::Role::Viewer, kHere, "ws://stand-in/direct", sockets->factory(1), ve));
      sharer->commonNumbers = olderSharer;
      sharer->open();
      viewer->open();
      sharer->dropIncoming = [this](uint8_t type, const uint8_t* d, size_t n) {
        std::lock_guard<std::mutex> l(mu);
        if (type == 4) for (size_t i = 0; i + 4 <= n; i += 4) asked.insert(getU32(d + i));
        return false;
      };
      viewer->dropIncoming = [this](uint8_t type, const uint8_t* d, size_t n) {
        if (type != 3 || n < 32 || d[0] != 0) return false;
        std::lock_guard<std::mutex> l(mu);
        if (d[1] & 4) return tcp++, false;
        if (!(d[1] & 2) && lose && lose(getU32(d + 8), getU16(d + 12))) return true;
        return udp++, false;
      };
      middle->between(sharer->port(), viewer->port());
      PeerInfo info;
      info.session = 78;
      info.secret = base64Encode(kSecret, 16);
      sharer->addPeer("v", info, [this, info](bool, Offer offer) {
        viewer->addPeer("host", info, [this, offer](bool, Offer answer) {
          Offer o = offer, a = answer;
          o.cands = {{kHere, middle->forViewer(), false}};
          a.cands = {{kHere, middle->forSharer(), false}};
          viewer->connectPeer("host", o);
          sharer->connectPeer("v", a);
        });
      });
      timer = loop.setTimer(8, [this] {
        const double t = nowMs();
        if (ticked) late = std::max(late.load(), t - ticked - 8);
        ticked = t;
        if (toSend <= 0) return;
        toSend--;
        const Bytes frame(size(sent), uint8_t(sent));
        MediaMeta m;
        m.key = sent == 0;
        m.hevc = true;
        m.capture = nowMs();
        sharer->sendMedia(m, frame.data(), frame.size());
        sent++;
      }, true);
    });
  }
  ~Frames() {
    onLoop([&] {
      loop.cancel(timer);
      viewer.reset();
      sharer.reset();
      middle.reset();
    });
    loop.stop();
  }
  /** One packet, or a few (a picture that moves). */
  static size_t size(uint32_t frame) { return frame % 3 == 1 ? 5200 : 900; }
  void path(int side, const Json& i) {
    std::lock_guard<std::mutex> l(mu);
    paths[side] = i["path"].str("");
    cv.notify_all();
  }
  void onLoop(const std::function<void()>& fn) {
    std::mutex m;
    std::condition_variable c;
    bool done = false;
    loop.post([&] {
      fn();
      std::lock_guard<std::mutex> l(m);
      done = true;
      c.notify_all();
    });
    std::unique_lock<std::mutex> l(m);
    c.wait(l, [&] { return done; });
  }
  bool wait(double ms, const std::function<bool()>& what) {
    std::unique_lock<std::mutex> l(mu);
    return cv.wait_for(l, std::chrono::duration<double, std::milli>(ms), what);
  }
  bool on(const std::string& way, double ms = 9000) {
    return wait(ms, [&] { return paths[0] == way && paths[1] == way; });
  }
  void open(bool direct) { onLoop([&] { middle->open(direct); }); }
  /** So many more frames; true when all of them came. */
  bool send(int n) {
    onLoop([&] { toSend += n; });
    const uint32_t end = [&] { uint32_t e = 0; onLoop([&] { e = sent + uint32_t(toSend); }); return e; }();
    return wait(3000 + 10.0 * n, [&] { return next == end; });
  }
};

/** What a scenario with the WebSocket found. The sharer drops pictures on purpose when they pile up on their way there
 *  (50 ms): on a computer that is busy with something else the line is not the one that is meant here. */
struct Found {
  std::vector<std::pair<bool, std::string>> checks;
  double late = 0;
  void check(bool ok, const std::string& what) { checks.push_back({ok, what}); }
};

/** Says what the scenario found. When something is wrong and the computer was late, it is played again – three times at
 *  the most; the last one counts, late or not. */
static void whenOnTime(const std::function<Found()>& scenario) {
  for (int again = 3;; --again) {
    const Found f = scenario();
    const bool ok = std::all_of(f.checks.begin(), f.checks.end(), [](auto& c) { return c.first; }), late = f.late > 25;
    if (!ok && late && again > 0) {
      std::lock_guard<std::mutex> l(gOut);
      std::printf("     (played again: this computer was %s late)\n", ms(f.late).c_str());
      continue;
    }
    for (auto& c : f.checks) check(c.first, c.second + (c.first || !late ? "" : " [this computer was " + ms(f.late) + " late]"));
    return;
  }
}

/** 30 frames over UDP, 100 through the WebSocket, 30 over UDP again: nothing was lost, nothing may be asked for again –
 *  and a real loss still is. `older`: a sharer from before, whose numbers count what went through the WebSocket too. */
static Found numbers(bool older) {
  Found found;
  const std::string who = older ? "an older sharer: " : "";
  Frames f(older ? 0 : 12, older);
  bool all = f.on("lan") && f.send(30);
  f.open(false);
  all = all && f.on("tcp") && f.send(100);
  f.open(true);
  all = all && f.on("lan", 15000) && f.send(30);
  sleepMs(1200); // (the next report)
  {
    std::lock_guard<std::mutex> l(f.mu);
    found.check(all && f.inOrder && f.next == 160 && f.udp > 0 && f.tcp == 100, who + "30 frames over UDP, 100 through the WebSocket, 30 over UDP: all 160 came, in order (" + std::to_string(f.next) + "; " + std::to_string(f.tcp) + " through the WebSocket)");
    found.check(f.asked.empty() && f.loss == 0, who + "… nothing asked for again (" + std::to_string(f.asked.size()) + " packets asked for, a loss of " + std::to_string(int(std::lround(f.loss))) + "% reported)");
    // now really lost: the first packet of the first frame after the next change, a middle one, a whole frame, a last one
    f.lose = [](uint32_t frame, uint16_t index) {
      return (frame == 181 && index == 0) || (frame == 184 && index == 2) || frame == 186 || (frame == 190 && index == 4);
    };
  }
  f.open(false);
  all = f.on("tcp") && f.send(21); // (160 … 180)
  f.open(true);
  all = all && f.on("lan", 15000) && f.send(20);
  std::lock_guard<std::mutex> l(f.mu);
  found.late = f.late;
  found.check(all && f.inOrder && f.next == 201 && f.asked.size() == 4 && f.keyframes == 0, who + "packets really lost after it: asked for again, and every frame came (" + std::to_string(f.asked.size()) + " packets asked for, " + std::to_string(f.keyframes) + " keyframes)");
  return found;
}

/** The frames go on while the way changes back to UDP: the last ones through the WebSocket come after the first ones over
 *  UDP – no reason to give the picture up. */
static Found numbersMeanwhile() {
  Found found;
  Frames f(40);
  bool ok = f.on("lan") && f.send(10);
  f.open(false);
  ok = ok && f.on("tcp") && f.send(20);
  f.onLoop([&] { f.toSend = 1000000; });
  f.open(true);
  ok = ok && f.on("lan", 15000);
  sleepMs(700);
  f.onLoop([&] { f.toSend = 0; });
  uint32_t end = 0;
  f.onLoop([&] { end = f.sent; });
  ok = f.wait(2000, [&] { return f.next == end; }) && ok;
  std::lock_guard<std::mutex> l(f.mu);
  found.late = f.late;
  found.check(ok && f.inOrder && f.asked.empty() && f.keyframes == 0, "the way changes from the WebSocket to UDP in the middle of the picture: every frame in order, nothing asked for (" + std::to_string(f.next) + " of " + std::to_string(end) + " frames, " + std::to_string(f.asked.size()) + " packets asked for, " + std::to_string(f.keyframes) + " keyframes)");
  return found;
}

/** What must arrive whole (files: bulk.h) goes beside the picture, both ways at once, while the way changes under it: all of
 *  it comes, once and in order – and the picture does not wait for it. */
static void wholeBeside() {
  Frames f(10);
  bool ok = f.on("lan") && f.send(10);
  const uint32_t kRecords = 400; // (100 … 200 KB each: 60 MB each way)
  auto has = [&](uint32_t records) { return f.whole[0].got >= records && f.whole[1].got >= records; };
  auto p95 = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 0 : v[v.size() * 95 / 100];
  };
  auto pictures = [&](const std::string& way) {
    std::vector<double> t;
    std::lock_guard<std::mutex> l(f.mu);
    t.swap(f.took);
    check(f.inOrder && f.keyframes == 0, "files beside the picture, " + way + ": every frame in order (" + std::to_string(t.size()) + ")");
    std::printf("     (from sending a frame to having it: p95 %s, the longest %s)\n", ms(p95(t)).c_str(), ms(t.empty() ? 0 : *std::max_element(t.begin(), t.end())).c_str());
    return p95(t);
  };
  // alone, then beside the files
  ok = ok && f.send(100);
  const double alone = pictures("alone");
  f.late = 0;
  double t = nowMs();
  f.sendWhole(kRecords);
  f.onLoop([&] { f.toSend = 1000000; });
  ok = ok && f.wait(60000, [&] { return has(kRecords); });
  double took = nowMs() - t;
  f.onLoop([&] { f.toSend = 0; });
  std::printf("     (%d MB each way in %s, over UDP here: %.0f Mbit/s both ways together)\n", int(kRecords * 150 / 1000), ms(took).c_str(), kRecords * 0.15 * 16 / took * 1000);
  const double beside = pictures("over UDP");
  if (f.late < 25) check(beside - alone < 15, "… and hardly later than alone (" + ms(beside) + " instead of " + ms(alone) + ")");
  // the way dies while files are on it (no frames meanwhile: those would really be lost)
  f.sendWhole(kRecords);
  ok = f.wait(30000, [&] { return has(kRecords + kRecords / 4); }) && ok;
  t = nowMs();
  f.open(false);
  ok = f.on("tcp") && ok;
  ok = f.send(100) && ok;
  pictures("through the WebSocket");
  const uint32_t then = std::min(f.whole[0].got, f.whole[1].got);
  f.open(true);
  ok = f.on("lan", 15000) && f.wait(30000, [&] { return has(2 * kRecords); }) && ok;
  std::lock_guard<std::mutex> l(f.mu);
  check(ok && f.whole[0].got == 2 * kRecords && f.whole[1].got == 2 * kRecords && f.whole[0].same && f.whole[1].same && !f.whole[0].broken && !f.whole[1].broken,
        "files over UDP, the WebSocket and UDP again: all of them, once and in order (" + std::to_string(f.whole[0].got) + " and " + std::to_string(f.whole[1].got) + " of " + std::to_string(2 * kRecords) + "; " +
            std::to_string(then) + " when the way came back)");
}

/** The server's UDP port cannot be reached at first (a firewall, the server started later); no direct way. Through the
 *  WebSocket then – and through the server's UDP port once that answers, without a new connection. */
static void serverLate() {
  Pair p;
  Pair::Setup s;
  s.server = true;
  s.open = false;
  s.sockets = true;
  s.serverOpen = false;
  p.start(s);
  const double t0 = nowMs();
  check(p.connected(9000) && p.sharerPath == "tcp" && p.viewerPath == "tcp", "the server's UDP port unreachable: through the WebSocket at first (after " + ms(nowMs() - t0) + ")");
  check(nowMs() - t0 < 5500, "… without waiting for it for long");
  sleepMs(std::max(0.0, t0 + 7000 - nowMs())); // (every attempt of the start is over)
  const double t = nowMs();
  p.onLoop([&] { p.server->open(true); });
  const bool found = p.wait(20000, [&] { return p.sharerPath == "relay" && p.viewerPath == "relay"; });
  check(found && p.losts == 0, "… the port answers later: both use it, in the same connection" + (found ? " (after " + ms(nowMs() - t) + ")" : std::string(" – NOT")));
  auto picture = p.pause(p.pictures, t), mouse = p.pause(p.moves, t);
  check(picture.goesOn && picture.ms < 400 && mouse.goesOn && mouse.ms < 400, "… and nothing stops while they change (longest " + ms(std::max(picture.ms, mouse.ms)) + ")");
}

int main(int argc, char** argv) {
  const std::string only = argc > 1 ? argv[1] : "";
  Loop::exactTimers = true; // (whether anybody looks at this Mac or not: the ways here are as fast as they say)
  std::vector<std::thread> all;
  // (side by side: each one has its own thread, and mostly waits)
  if (only.empty() || only == "choice") all.emplace_back(choice);
  if (only.empty() || only == "address") all.emplace_back(addressChanges);
  if (only.empty() || only == "dies") all.emplace_back(directDies);
  if (only.empty() || only == "late") all.emplace_back(directOpensLate);
  if (only.empty() || only == "told") all.emplace_back(addressNotTold);
  if (only.empty() || only == "none") all.emplace_back(nothingLeft);
  if (only.empty() || only == "numbers") all.emplace_back(whenOnTime, [] { return numbers(false); });
  if (only.empty() || only == "older") all.emplace_back(whenOnTime, [] { return numbers(true); });
  if (only.empty() || only == "meanwhile") all.emplace_back(whenOnTime, numbersMeanwhile);
  if (only.empty() || only == "server") all.emplace_back(serverLate);
  for (auto& t : all) t.join();
  // (alone: it uses the whole line, and the others measure theirs)
  if (only.empty() || only == "whole") wholeBeside();
  std::printf(failures ? "%d FAILED\n" : "all right\n", failures.load());
  return failures ? 1 : 0;
}
