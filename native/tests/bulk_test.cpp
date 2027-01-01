// What must arrive whole (core/bulk.h), over a line that is only counted: its speed, its length, what waits on it, what it
// loses, turns round or brings twice – and a picture beside it, which must not wait. Nothing here takes real time, no socket
// is opened; every run is the same one again (the "chance" is counted out too).
#include "bulk.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace ss;

namespace {

int checks = 0, failures = 0;
void check(bool ok, const std::string& what, int line) {
  ++checks;
  if (ok) return;
  ++failures;
  std::printf("HIBA (%d. sor): %s\n", line, what.c_str());
}
#define CHECK(ok, what) check((ok), (what), __LINE__)

std::string num(double v, int digits = 1) {
  char b[48];
  std::snprintf(b, sizeof b, "%.*f", digits, v);
  return b;
}

/** Chance, the same every time. */
struct Dice {
  uint64_t s;
  explicit Dice(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
  uint64_t next() {
    s ^= s >> 12, s ^= s << 25, s ^= s >> 27;
    return s * 0x2545F4914F6CDD1Dull;
  }
  double part() { return double(next() >> 11) / 9007199254740992.0; }
  size_t upTo(size_t n) { return size_t(next() % n); }
};

struct Line {
  double kbit = 100000, wayMs = 10; // its speed, and how long it is
  size_t queue = 256 * 1024;        // what may wait before it
  double lose = 0, turn = 0, twice = 0, jitterMs = 0;
};

/** Two ends, two lines between them (there and back), one clock. */
class Net {
 public:
  struct End {
    std::unique_ptr<Bulk> bulk;
    std::vector<Bytes> got[2];    // the records, as they came
    uint64_t gotBytes = 0;        // (of Data)
    bool keep = true, release = true, broken = false;
    size_t unreleased = 0, mostKept = 0, mostEarly = 0;
    int64_t timer = -1;
    std::function<void()> more;   // the app: writes the next records when little waits
  };
  End a, b;
  Line there, back;
  double now = 1000;
  Dice dice{7};
  uint64_t lost = 0;
  bool cut = false; // nothing gets through
  // the picture beside it: how long its packets waited, and how many there was no room for
  std::vector<double> waited;
  uint64_t others = 0, othersLost = 0;

  explicit Net(Line l, Bulk::Limits limits = Bulk::Limits(), uint64_t seed = 7) : there(l), back(l), dice(seed) {
    make(a, b, there, busyThere_, limits);
    make(b, a, back, busyBack_, limits);
  }

  void touch(End& e) { // (as the loop does after anything happened)
    if (e.more) e.more();
    const double wait = e.bulk->pump(now);
    e.mostKept = std::max(e.mostKept, e.bulk->kept(Bulk::Data));
    e.mostEarly = std::max(e.mostEarly, e.bulk->stats().early);
    ++e.timer;
    if (wait < 0) return;
    const int64_t mine = e.timer;
    at(now + std::max(wait, 0.05), [this, &e, mine] { if (e.timer == mine) touch(e); });
  }
  void at(double when, std::function<void()> fn) { events_.emplace(when, std::move(fn)); }
  /** So many ms go by, or less when `done` says so. */
  bool run(double ms, const std::function<bool()>& done = {}) {
    const double end = now + ms;
    while (!events_.empty() && events_.begin()->first <= end) {
      if (done && done()) return true;
      auto next = events_.extract(events_.begin());
      now = std::max(now, next.key());
      next.mapped()();
    }
    if (done && done()) return true;
    now = end;
    return false;
  }
  /** A packet of something else goes the same way (the picture). */
  void other(size_t bytes, bool wayThere = true) {
    const Line& l = wayThere ? there : back;
    double& busy = wayThere ? busyThere_ : busyBack_;
    const double start = std::max(now, busy);
    others++;
    if ((start - now) * l.kbit / 8 > double(l.queue)) return void(othersLost++);
    waited.push_back(start - now);
    busy = start + double(bytes) * 8 / l.kbit;
  }
  double busyUntil(bool wayThere) const { return wayThere ? busyThere_ : busyBack_; }

 private:
  void make(End& from, End& to, Line& line, double& busy, Bulk::Limits limits) {
    Bulk::Events ev;
    auto carry = [this, &to, &line, &busy](const uint8_t* d, size_t n, bool ack) {
      const double start = std::max(now, busy);
      if (cut || (start - now) * line.kbit / 8 > double(line.queue) || dice.part() < line.lose) return void(lost++);
      busy = start + double(n + 58) * 8 / line.kbit;
      const int times = dice.part() < line.twice ? 2 : 1;
      for (int i = 0; i < times; i++) {
        double when = busy + line.wayMs + dice.part() * line.jitterMs;
        if (dice.part() < line.turn) when += 0.2 + dice.part() * 5;
        at(when, [this, &to, copy = Bytes(d, d + n), ack] {
          if (ack) to.bulk->onAck(copy.data(), copy.size(), now);
          else to.bulk->onPacket(copy.data(), copy.size(), now);
          touch(to);
        });
      }
    };
    ev.send = [carry](const uint8_t* d, size_t n) { carry(d, n, false); };
    ev.ack = [carry](const uint8_t* d, size_t n) { carry(d, n, true); };
    ev.record = [&from](Bulk::Stream s, Bytes r) {
      if (s == Bulk::Data) {
        from.gotBytes += r.size();
        if (from.release) from.bulk->release(r.size());
        else from.unreleased += r.size();
      }
      if (from.keep) from.got[s].push_back(std::move(r));
    };
    ev.broken = [&from] { from.broken = true; };
    from.bulk.reset(new Bulk(ev, limits));
  }
  std::multimap<double, std::function<void()>> events_;
  double busyThere_ = 0, busyBack_ = 0;
};

/** A record whose every byte is known from its number and the place in it. */
Bytes record(uint32_t n, size_t size) {
  Bytes b(size);
  for (size_t i = 0; i < size; i++) b[i] = uint8_t((n * 2654435761u + uint32_t(i) * 40503u) >> 13);
  return b;
}
bool same(const std::vector<Bytes>& got, const std::vector<Bytes>& sent) { return got == sent; }

/* ------------------------------------------------ everything arrives, once, whole and in order */

void arrives() {
  struct Case { const char* name; Line line; uint64_t startAt; };
  const std::vector<Case> cases = {
      {"tiszta vonal", {}, 0},
      {"1% vesztés", {50000, 10, 256 * 1024, 0.01}, 0},
      {"20% vesztés", {50000, 5, 256 * 1024, 0.2}, 0},
      {"sorrendcsere, kétszer jövő csomagok", {50000, 5, 256 * 1024, 0, 0.3, 0.1, 3}, 0},
      {"minden egyszerre", {20000, 30, 64 * 1024, 0.1, 0.2, 0.05, 8}, 0},
      {"4 GiB határán át", {50000, 5, 256 * 1024, 0.05}, (uint64_t(1) << 32) - 100000},
      {"1 TiB fölött", {50000, 5, 256 * 1024, 0.05}, (uint64_t(1) << 40) + 12345},
      {"2^53 határán át", {50000, 5, 256 * 1024, 0.05}, (uint64_t(1) << 53) - 77777},
      {"a 64 bit végéhez közel", {50000, 5, 256 * 1024, 0.05}, ~uint64_t(0) - (uint64_t(64) << 20)},
  };
  for (const Case& c : cases) {
    Bulk::Limits limits;
    limits.startAt = c.startAt;
    Net net(c.line, limits);
    std::vector<Bytes> toB[2], toA[2];
    const size_t sizes[] = {1, 2, 3, 4, 5, 1099, 1100, 1101, 1145, 1146, 1147, 65535, 65536, 7, 1, 262144, 262208, 30000};
    uint32_t n = 0;
    for (size_t size : sizes)
      for (auto* way : {&toB, &toA}) {
        (*way)[Bulk::Data].push_back(record(++n, size));
        (*way)[Bulk::Talk].push_back(record(++n, std::min<size_t>(size, Bulk::kTalkMax)));
      }
    for (int s = 0; s < 2; s++) {
      for (const Bytes& r : toB[s]) CHECK(net.a.bulk->write(Bulk::Stream(s), r), "nem fogadta el a küldeni valót");
      for (const Bytes& r : toA[s]) CHECK(net.b.bulk->write(Bulk::Stream(s), r), "nem fogadta el a küldeni valót");
    }
    net.touch(net.a);
    net.touch(net.b);
    const bool done = net.run(60000, [&] {
      return net.b.got[0].size() == toB[0].size() && net.b.got[1].size() == toB[1].size() && net.a.got[0].size() == toA[0].size() && net.a.got[1].size() == toA[1].size();
    });
    CHECK(done, std::string(c.name) + ": nem ért át minden");
    for (int s = 0; s < 2; s++) CHECK(same(net.b.got[s], toB[s]) && same(net.a.got[s], toA[s]), std::string(c.name) + ": nem ugyanaz érkezett");
    net.run(5000);
    CHECK(!net.a.bulk->kept(Bulk::Data) && !net.a.bulk->kept(Bulk::Talk) && !net.b.bulk->kept(Bulk::Data) && !net.b.bulk->kept(Bulk::Talk), std::string(c.name) + ": a végén is őriz valamit");
    CHECK(net.b.got[0].size() == toB[0].size() && net.b.got[1].size() == toB[1].size(), std::string(c.name) + ": valami kétszer jött");
    CHECK(!net.a.broken && !net.b.broken && !net.a.bulk->stats().early && !net.b.bulk->stats().early, std::string(c.name) + ": elromlott");
    CHECK(net.a.bulk->stats().inFlight == 0, std::string(c.name) + ": valami örökre úton maradt");
    std::printf("ok   %-36s %6.0f ms, %llu csomag, ebből %llu újra\n", c.name, net.now - 6000, (unsigned long long)net.a.bulk->stats().sent, (unsigned long long)net.a.bulk->stats().again);
  }
}

/** Pieces that overlap in every way, in any order, make the same stream. */
void overlaps() {
  Dice dice(5);
  int wrong = 0;
  for (uint32_t round = 0; round < 300; round++) {
    std::vector<Bytes> sent, got;
    Bytes whole;
    for (uint32_t i = 0, n = 1 + uint32_t(dice.upTo(12)); i < n; i++) {
      sent.push_back(record(round * 100 + i, 1 + dice.upTo(dice.upTo(3) ? 40 : 900)));
      uint8_t length[4];
      putU32(length, uint32_t(sent.back().size()));
      whole.insert(whole.end(), length, length + 4);
      whole.insert(whole.end(), sent.back().begin(), sent.back().end());
    }
    Bulk::Events ev;
    ev.send = [](const uint8_t*, size_t) {};
    ev.ack = ev.send;
    ev.record = [&](Bulk::Stream, Bytes r) { got.push_back(std::move(r)); };
    Bulk b(ev);
    uint64_t number = 0;
    auto give = [&](size_t at, size_t n) {
      Bytes p(Bulk::kHead + n);
      p[0] = uint8_t(Bulk::Data);
      putU64(&p[8], ++number);
      putU64(&p[16], at);
      std::copy_n(whole.begin() + long(at), n, p.begin() + long(Bulk::kHead));
      b.onPacket(p.data(), p.size(), double(number));
    };
    for (int i = 0; i < 60; i++) {
      const size_t at = dice.upTo(whole.size());
      give(at, 1 + dice.upTo(std::min<size_t>(whole.size() - at, dice.upTo(2) ? 30 : 400)));
    }
    if (got.size() > sent.size() || !std::equal(got.begin(), got.end(), sent.begin())) wrong++;
    for (size_t at = 0; at < whole.size(); at += 500) give(at, std::min<size_t>(whole.size() - at, 777));
    if (b.broken() || b.stats().early || !same(got, sent)) wrong++;
  }
  CHECK(!wrong, "átfedő darabokból nem ugyanaz lett: " + std::to_string(wrong));
}

/* ------------------------------------------------ how fast, and what waits behind it */

struct Speed {
  double mbit = 0, queueP95 = 0, pictureP95 = 0, pictureMost = 0, startMost = 0, pictureLost = 0; // (startMost: in the first two seconds)
  uint64_t again = 0, sent = 0;
};

/** A file that never ends, for so many seconds (the first two are not counted) – or, to compare, only the picture. */
Speed speed(const Line& line, double seconds, double pictureMbit = 0, bool file = true) {
  Net net(line);
  net.b.keep = false;
  uint32_t n = 0;
  if (file) net.a.more = [&] {
    while (net.a.bulk->waiting(Bulk::Data) < 512 * 1024) net.a.bulk->write(Bulk::Data, Bytes(256 * 1024, uint8_t(++n)));
  };
  net.a.bulk->setBusy(pictureMbit > 0);
  net.touch(net.a);
  std::vector<double> queue;
  std::function<void()> look = [&] { // (what waits before the line, looked at every 2 ms)
    queue.push_back(std::max(0.0, net.busyUntil(true) - net.now));
    net.at(net.now + 2, look);
  };
  std::function<void()> frame = [&] { // 60 pictures a second
    for (double left = pictureMbit * 1e6 / 8 / 60; left > 0; left -= 1200) net.other(1228);
    net.at(net.now + 1000.0 / 60, frame);
  };
  if (pictureMbit > 0) frame();
  net.run(2000);
  const uint64_t from = net.b.gotBytes;
  Speed s;
  for (double w : net.waited) s.startMost = std::max(s.startMost, w);
  queue.clear();
  net.waited.clear();
  look();
  net.run(seconds * 1000);
  s.mbit = double(net.b.gotBytes - from) * 8 / (seconds * 1e6);
  const auto p95 = [](std::vector<double>& v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() * 95 / 100];
  };
  s.queueP95 = p95(queue);
  s.pictureP95 = p95(net.waited);
  s.pictureMost = net.waited.empty() ? 0 : net.waited.back();
  s.pictureLost = 100.0 * double(net.othersLost) / double(std::max<uint64_t>(1, net.others));
  s.sent = net.a.bulk->stats().sent;
  s.again = net.a.bulk->stats().again;
  CHECK(!net.a.broken && !net.b.broken, "elromlott");
  CHECK(net.a.mostKept < (Bulk::Limits().dataWindow + (1 << 20)), "a küldő többet őrzött, mint az ablak: " + std::to_string(net.a.mostKept));
  return s;
}

void fast() {
  struct Case { const char* name; Line line; double least, most; double seconds; };
  const std::vector<Case> cases = {
      // (of the line's own speed: a packet of 1146 bytes of a file costs 1228 on the wire)
      {"1 Gbit/s, 0,3 ms (helyi hálózat)", {1e6, 0.15, 512 * 1024}, 0.80, 45, 2},
      {"500 Mbit/s, 10 ms", {5e5, 5, 1 << 20}, 0.75, 45, 4},
      {"100 Mbit/s, 20 ms", {1e5, 10, 512 * 1024}, 0.80, 45, 8},
      {"100 Mbit/s, 20 ms, 0,5% vesztés (Wi-Fi)", {1e5, 10, 512 * 1024, 0.005, 0.01, 0, 1}, 0.75, 45, 8},
      {"20 Mbit/s, 40 ms", {2e4, 20, 256 * 1024}, 0.80, 45, 12},
      {"2 Mbit/s, 60 ms", {2e3, 30, 64 * 1024}, 0.70, 70, 20},
      {"100 Mbit/s, 20 ms, 20 KiB-os sor", {1e5, 10, 20 * 1024}, 0.35, 20, 8},
      {"100 Mbit/s, 20 ms, 5% vesztés", {1e5, 10, 512 * 1024, 0.05}, 0.05, 45, 8},
  };
  for (const Case& c : cases) {
    const Speed s = speed(c.line, c.seconds);
    const double part = s.mbit * 1000 / (c.line.kbit * 1146 / 1228);
    std::printf("%-44s %7.1f Mbit/s (a vonal %3.0f%%-a), sor p95 %5.1f ms, újra %.2f%%\n", c.name, s.mbit, part * 100, s.queueP95, 100.0 * double(s.again) / double(std::max<uint64_t>(1, s.sent)));
    CHECK(part >= c.least, std::string(c.name) + ": lassú, a vonal " + num(part * 100) + "%-a");
    CHECK(s.queueP95 <= c.most, std::string(c.name) + ": hosszú sor, p95 " + num(s.queueP95) + " ms");
    CHECK(double(s.again) <= (0.02 + 1.5 * c.line.lose) * double(s.sent), std::string(c.name) + ": sokat küld újra");
  }
}

/** With a picture beside it: how long the picture's packets wait – and how long they do without the file. */
void besidePicture() {
  struct Case { const char* name; Line line; double picture, most, least; };
  const std::vector<Case> cases = {
      {"kép 40 Mbit/s, vonal 1 Gbit/s, 0,3 ms", {1e6, 0.15, 512 * 1024}, 40, 3, 600},
      {"kép 30 Mbit/s, vonal 100 Mbit/s, 20 ms", {1e5, 10, 512 * 1024}, 30, 8, 45},
      {"kép 10 Mbit/s, vonal 25 Mbit/s, 30 ms", {2.5e4, 15, 256 * 1024}, 10, 12, 8},
      {"kép 40 Mbit/s, vonal 300 Mbit/s, 4 ms, rövid sor", {3e5, 2, 160 * 1024, 0.002, 0.01, 0, 1}, 40, 3, 150},
      {"kép 20 Mbit/s, vonal 22 Mbit/s, 30 ms", {2.2e4, 15, 256 * 1024}, 20, 12, 0.1},
  };
  for (const Case& c : cases) {
    // (alone, a picture's own packets wait for each other too)
    const Speed s = speed(c.line, 8, c.picture), alone = speed(c.line, 8, c.picture, false);
    std::printf("%-49s fájl %6.1f Mbit/s; a kép csomagja p95 %4.1f ms-t várt (nélküle %4.1f), legfeljebb %4.1f-et (nélküle %4.1f), induláskor %4.1f-et; elveszett %.2f%%\n", c.name, s.mbit,
                s.pictureP95, alone.pictureP95, s.pictureMost, alone.pictureMost, s.startMost, s.pictureLost);
    CHECK(s.pictureP95 - alone.pictureP95 <= c.most, std::string(c.name) + ": a kép vár a fájlra: " + num(s.pictureP95 - alone.pictureP95) + " ms");
    CHECK(s.pictureLost - alone.pictureLost <= 0.2, std::string(c.name) + ": a fájl miatt elvész a kép: " + num(s.pictureLost, 2) + "%");
    CHECK(s.mbit >= c.least, std::string(c.name) + ": a fájl alig halad: " + num(s.mbit) + " Mbit/s");
  }
}

/** What is asked and answered does not wait behind the contents. */
void talkFirst() {
  Net net(Line{5e4, 10, 512 * 1024});
  net.b.keep = true;
  uint32_t n = 0;
  net.a.more = [&] {
    while (net.a.bulk->waiting(Bulk::Data) < 4 * 1024 * 1024) net.a.bulk->write(Bulk::Data, Bytes(256 * 1024, uint8_t(++n)));
  };
  net.touch(net.a);
  net.run(3000);
  std::vector<double> took;
  for (int i = 0; i < 50; i++) {
    const size_t before = net.b.got[Bulk::Talk].size();
    const double from = net.now;
    net.a.bulk->write(Bulk::Talk, record(uint32_t(i), 300));
    net.touch(net.a);
    CHECK(net.run(2000, [&] { return net.b.got[Bulk::Talk].size() > before; }), "a kérdés nem ért át");
    took.push_back(net.now - from);
    net.run(37);
  }
  std::sort(took.begin(), took.end());
  std::printf("kérdés egy fájl mellett (10 ms-os út): p50 %.1f, legrosszabb %.1f ms\n", took[25], took.back());
  CHECK(took[25] < 60 && took.back() < 120, "a kérdés a fájl mögött várt: " + num(took.back()) + " ms");
}

/* ------------------------------------------------ what goes wrong on the way */

void cutLine() {
  Net net(Line{5e4, 10, 256 * 1024});
  std::vector<Bytes> sent;
  for (uint32_t i = 0; i < 200; i++) sent.push_back(record(i, 100000));
  size_t next = 0;
  net.a.more = [&] {
    while (next < sent.size() && net.a.bulk->waiting(Bulk::Data) < 512 * 1024) net.a.bulk->write(Bulk::Data, sent[next++]);
  };
  net.touch(net.a);
  net.run(800);
  const size_t before = net.b.got[1].size();
  net.cut = true;
  net.run(8000); // (the line is gone for eight seconds)
  const uint64_t asked = net.a.bulk->stats().sent;
  net.run(20000);
  CHECK(net.a.bulk->stats().sent - asked < 30, "szakadt vonalra is küldött: " + std::to_string(net.a.bulk->stats().sent - asked) + " csomag 20 s alatt");
  net.cut = false;
  const double from = net.now;
  CHECK(net.run(3000, [&] { return net.b.got[1].size() > before + 3; }), "a szakadás után nem indul újra");
  std::printf("28 s szakadás után %.0f ms múlva ment tovább\n", net.now - from);
  CHECK(net.run(60000, [&] { return net.b.got[1].size() == sent.size(); }) && same(net.b.got[1], sent), "a szakadás után nem ugyanaz érkezett");
  // another way: as if new, nothing lost
  for (uint32_t i = 0; i < 100; i++) sent.push_back(record(1000 + i, 100000));
  net.touch(net.a);
  net.run(200);
  net.there = net.back = Line{2e4, 60, 256 * 1024, 0.02};
  net.a.bulk->moved();
  net.b.bulk->moved();
  CHECK(net.run(60000, [&] { return net.b.got[1].size() == sent.size(); }) && same(net.b.got[1], sent), "másik úton nem ugyanaz érkezett");
}

/** The other end's disk is slow, or stands still: no more is sent than there is room for, and it goes on by itself. */
void slowDisk() {
  Bulk::Limits limits;
  limits.dataWindow = 1 << 20;
  Net net(Line{1e5, 5, 256 * 1024, 0.02}, limits);
  net.b.release = false;
  net.b.keep = false;
  uint32_t n = 0;
  net.a.more = [&] {
    while (n < 200 && net.a.bulk->waiting(Bulk::Data) < 512 * 1024) net.a.bulk->write(Bulk::Data, record(n++, 100000));
  };
  net.touch(net.a);
  net.run(10000);
  CHECK(net.b.unreleased >= 900000 && net.b.unreleased <= (1u << 20), "álló lemeznél nem az ablak végéig ment: " + std::to_string(net.b.unreleased));
  const uint64_t sent = net.a.bulk->stats().sent;
  net.run(20000);
  CHECK(net.a.bulk->stats().sent - sent < 20, "álló lemeznél is küldött");
  // the word that there is room again is lost: it is asked for
  net.cut = true;
  net.b.bulk->release(net.b.unreleased);
  net.b.unreleased = 0;
  net.b.release = true;
  net.touch(net.b);
  net.run(100);
  net.cut = false;
  CHECK(net.run(60000, [&] { return net.b.gotBytes == 200 * 100000u; }), "a lemez indulása után nem ment tovább: " + std::to_string(net.b.gotBytes));
}

/** Sizes that are refused, and that nothing else is sent in their place. */
void refuses() {
  Net net(Line{});
  CHECK(!net.a.bulk->write(Bulk::Talk, Bytes()), "üres rekordot elfogadott");
  CHECK(!net.a.bulk->write(Bulk::Talk, Bytes(Bulk::kTalkMax + 1)), "túl nagy kérdést elfogadott");
  CHECK(!net.a.bulk->write(Bulk::Data, Bytes(Bulk::kDataMax + 1)), "túl nagy darabot elfogadott");
  CHECK(!net.a.bulk->waiting(Bulk::Data) && !net.a.bulk->waiting(Bulk::Talk) && net.a.bulk->pump(net.now) < 0, "az elutasítottból mégis maradt valami");
}

/* ------------------------------------------------ another end that does not keep to the rules */

Bytes packet(uint32_t head, uint64_t number, uint64_t at, size_t n) {
  Bytes b(Bulk::kHead + n, 1);
  putU32(&b[0], head);
  putU32(&b[4], 0);
  putU64(&b[8], number);
  putU64(&b[16], at);
  return b;
}

void hostile() {
  auto brokenBy = [](const std::function<void(Bulk&)>& f, size_t written = 0) {
    bool broken = false, record = false;
    Bulk::Events ev;
    ev.send = [](const uint8_t*, size_t) {};
    ev.ack = ev.send;
    ev.record = [&](Bulk::Stream, Bytes) { record = true; };
    ev.broken = [&] { broken = true; };
    Bulk b(ev);
    if (written) b.write(Bulk::Data, Bytes(written)), b.pump(1);
    f(b);
    return broken && b.broken() && b.pump(5) < 0 && !b.write(Bulk::Talk, Bytes(1)) && !record;
  };
  auto takes = [&](const Bytes& p) { return brokenBy([&](Bulk& b) { b.onPacket(p.data(), p.size(), 1); }); };
  CHECK(takes(Bytes(Bulk::kHead - 1)), "csonka csomagot elfogadott");
  CHECK(takes(packet(0x02000000, 1, 0, 5)), "nem létező folyamot elfogadott");
  CHECK(takes(packet(0x00000001, 1, 0, 5)), "nem nulla kitöltést elfogadott");
  CHECK(takes(packet(0x01000000, 0, 0, 5)), "nulladik csomagot elfogadott");
  CHECK(takes(packet(0x01000000, 1, 0, 0)), "üres darabot elfogadott");
  CHECK(takes(packet(0x81000000, 1, 0, 5)), "tartalmas kérdést elfogadott");
  CHECK(takes(packet(0x01000000, 1, uint64_t(17) << 20, 5)), "az ablakon túli darabot elfogadott");
  CHECK(takes(packet(0x01000000, 1, ~uint64_t(0) - 2, 5)), "körbeforduló helyet elfogadott");
  CHECK(takes(packet(0x01000000, uint64_t(1) << 40, 0, 5)), "ugró sorszámot elfogadott");
  {
    Bytes p = packet(0x01000000, 1, 0, 8); // a record's length: more than one may be
    putU32(&p[Bulk::kHead], uint32_t(Bulk::kDataMax + 1));
    CHECK(takes(p), "túl hosszú rekordot elfogadott");
    putU32(&p[Bulk::kHead], 0);
    CHECK(takes(p), "nulla hosszú rekordot elfogadott");
  }
  auto answer = [](uint8_t runs, uint64_t newest, uint64_t here, uint64_t may, uint32_t missing, uint32_t count) {
    Bytes b(Bulk::kAckHead + size_t(runs) * 8);
    b[0] = runs;
    putU64(&b[12], newest);
    putU64(&b[28], 65536); // (Talk's window)
    putU64(&b[36], here);
    putU64(&b[44], may);
    for (size_t i = 0; i < runs; i++) putU32(&b[Bulk::kAckHead + i * 8], i ? 1 : missing), putU32(&b[Bulk::kAckHead + i * 8 + 4], count);
    return b;
  };
  auto hears = [&](const Bytes& p) { return brokenBy([&](Bulk& b) { b.onAck(p.data(), p.size(), 2); }, 100000); };
  CHECK(hears(Bytes(3)), "csonka nyugtát elfogadott");
  CHECK(hears(answer(1, 5000, 0, 65536, 0, 1)), "soha el nem küldött csomag nyugtáját elfogadta");
  CHECK(hears(answer(1, 1, 99999999, 99999999, 0, 1)), "el nem küldött bájtok nyugtáját elfogadta");
  CHECK(hears(answer(1, 1, 100, 50, 0, 1)), "visszafelé szűkülő ablakot elfogadott");
  CHECK(hears(answer(1, 1, 0, 65536, 0, 2)), "a sorszámok elé nyúló nyugtát elfogadta");
  CHECK(hears(answer(1, 1, 0, 65536, 0, 0)), "üres futamot elfogadott");
  CHECK(hears(answer(1, 2, 0, 65536, 1, 1)), "hézaggal kezdődő nyugtát elfogadott");
  CHECK(!hears(answer(1, 1, 0, 65536, 0, 1)), "a szabályos nyugtát elutasította");

  // crumbs that wait for the first byte: no more is kept than the window's share, however many come
  {
    Bulk::Events ev;
    ev.send = [](const uint8_t*, size_t) {};
    ev.ack = ev.send;
    ev.record = [](Bulk::Stream, Bytes) {};
    Bulk b(ev);
    uint64_t n = 0;
    for (uint64_t at = 1; at < 400000; at += 2) {
      const Bytes p = packet(0x01000000, ++n, at, 1);
      b.onPacket(p.data(), p.size(), 1);
      if (n % 1000 == 0) b.pump(double(n) / 1000);
    }
    CHECK(!b.broken() && b.stats().early <= (16u << 20) / 512 + 65, "morzsákból " + std::to_string(b.stats().early) + " darabot őrzött");
  }

  // Anything at all: it breaks or it does not, and never keeps more than it may. Mostly what an end would really get –
  // packets and answers, out of order, some twice, most of them untouched – so that the changed ones come in the middle of
  // something.
  for (const bool spoil : {false, true}) {
  Dice dice(99);
  int broke = 0;
  uint64_t taken = 0, records = 0;
  for (int round = 0; round < (spoil ? 3000 : 1000); round++) {
    struct Way {
      Bytes d;
      bool ack;
    };
    std::vector<Way> toA, toB;
    std::unique_ptr<Bulk> ends[2];
    for (int e = 0; e < 2; e++) {
      std::vector<Way>& out = e ? toA : toB;
      Bulk::Events ev;
      ev.send = [&out](const uint8_t* d, size_t n) { out.push_back({Bytes(d, d + n), false}); };
      ev.ack = [&out](const uint8_t* d, size_t n) { out.push_back({Bytes(d, d + n), true}); };
      ev.record = [&, e](Bulk::Stream s, Bytes r) {
        records++;
        if (s == Bulk::Data) ends[e]->release(r.size());
      };
      ends[e].reset(new Bulk(ev));
    }
    double t = 1;
    for (int i = 0; i < 80 && !ends[0]->broken() && !ends[1]->broken(); i++) {
      t += dice.part() * 10;
      for (auto& e : ends) {
        if (!dice.upTo(3)) e->write(dice.upTo(2) ? Bulk::Data : Bulk::Talk, Bytes(1 + dice.upTo(dice.upTo(2) ? 60000 : 50)));
        e->pump(t, 6);
      }
      for (int e = 0; e < 2; e++) {
        std::vector<Way>& in = e ? toB : toA;
        for (size_t k = std::min<size_t>(in.size(), dice.upTo(12)); k--;) {
          const size_t which = dice.upTo(in.size());
          Way p = in[which];
          if (dice.upTo(10)) in.erase(in.begin() + long(which)); // (else it comes once more)
          if (!spoil) {
          } else if (!dice.upTo(600)) {
            for (size_t c = 1 + dice.upTo(3); c--;) p.d[dice.upTo(std::min<size_t>(p.d.size(), 60))] = uint8_t(dice.next());
          } else if (!dice.upTo(2000)) {
            p.d.resize(dice.upTo(p.d.size() + 1));
          } else if (!dice.upTo(2000)) {
            p.d.resize(dice.upTo(200));
            for (auto& c : p.d) c = dice.upTo(3) ? uint8_t(0) : uint8_t(dice.next());
          }
          if (p.ack) ends[e]->onAck(p.d.data(), p.d.size(), t);
          else ends[e]->onPacket(p.d.data(), p.d.size(), t);
          taken++;
        }
      }
    }
    broke += ends[0]->broken() || ends[1]->broken();
  }
  std::printf("%d kapcsolat összekevert és ismételt%s csomagokkal (%llu csomag, %llu rekord): %d szakadt meg\n", spoil ? 3000 : 1000, spoil ? ", néha elrontott" : "", (unsigned long long)taken,
              (unsigned long long)records, broke);
  CHECK(spoil ? broke > 300 && broke < 2900 : !broke, "ennyi szakadt meg: " + std::to_string(broke));
  }
}

/** The work itself: how much of a processor a fast line takes (reported, only a wild number fails). */
void cost() {
  const std::clock_t from = std::clock();
  Net net(Line{1e7, 0.1, 4 << 20});
  net.b.keep = false;
  uint32_t n = 0;
  net.a.more = [&] {
    while (net.a.bulk->waiting(Bulk::Data) < 2 << 20) net.a.bulk->write(Bulk::Data, Bytes(256 * 1024, uint8_t(++n)));
  };
  net.touch(net.a);
  net.run(2000);
  const double took = double(std::clock() - from) / CLOCKS_PER_SEC;
  std::printf("%.0f MB %.2f s processzoridő alatt (a hálózat eljátszásával együtt): %.0f MB/s\n", double(net.b.gotBytes) / 1e6, took, double(net.b.gotBytes) / 1e6 / std::max(0.001, took));
  CHECK(double(net.b.gotBytes) / 1e6 / std::max(0.001, took) > 50, "a csatorna lassú");
}

}  // namespace

int main() {
  arrives();
  overlaps();
  refuses();
  fast();
  besidePicture();
  talkFirst();
  cutLine();
  slowDisk();
  hostile();
  cost();
  std::printf("%d ellenőrzés, %d hiba (szimulált hálózat, valódi forgalom nélkül)\n", checks, failures);
  return failures ? 1 : 0;
}
