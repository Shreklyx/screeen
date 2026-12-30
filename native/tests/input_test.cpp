// Remote control's input packets: in order, once each, recovered from the next packet when one is lost, nothing
// from a duplicate, a replay or a damaged packet, and everything held let go when it should be.
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "input.h"

using namespace ss::input;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static Event key(int u, bool d) { Event e; e.type = kKey; e.a = u; e.b = d; return e; }
static Event move(int dx, int dy) { Event e; e.type = kMoveRel; e.a = dx; e.b = dy; return e; }
static Event button(int b, bool d) { Event e; e.type = kButton; e.a = b; e.b = d; return e; }
static Event text(uint32_t n, const std::string& t) { Event e; e.type = kText; e.n = n; e.text = t; return e; }

struct Log {
  std::vector<Receiver::Applied> got;
  Receiver::Sink sink() { return [this](const Receiver::Applied& a) { got.push_back(a); }; }
  int sumDx() const { int s = 0; for (auto& a : got) if (a.event.type == kMoveRel) s += a.event.a; return s; }
};

int main() {
  // The first move precedes clock sync. Its timestamp also travels in the
  // next two packets, including when a lost first move is recovered.
  for (bool legacy : {false, true}) for (bool loseFirst : {false, true}) {
    Sender s; Receiver r; Log log;
    Event e = move(1, 0);
    for (int i = 0; i < 4; ++i) {
      auto p = s.packet(&e, 1, i == 0 ? NAN : 1000.0 + i);
      if (i <= kRedundant) {
        // The oldest block is last. Its timestamp follows the sequence number.
        auto* stamp = p.data() + p.size() - (13 + eventSize(e.type)) + 4;
        for (int j = 0; j < 8; ++j) CHECK(stamp[j] == 0);
        if (legacy) { stamp[0] = 0x7f; stamp[1] = 0xf8; } // quiet NaN in big-endian f64
      }
      if (i || !loseFirst) CHECK(r.onPacket(p.data(), p.size(), 1005 + i, log.sink()));
    }
    CHECK(log.sumDx() == 4 && log.got.size() == 4 && r.stats().malformed == 0);
    CHECK(log.got.size() == 4 && std::isnan(log.got[0].sentMs) && log.got[1].sentMs == 1001);
    CHECK(r.stats().recovered == (loseFirst ? 1u : 0u));
  }
  for (double bad : {-1.0, double(INFINITY), -double(INFINITY)}) {
    Sender s; Receiver r; Log log;
    Event e = move(1, 0);
    auto p = s.packet(&e, 1, bad);
    CHECK(!r.onPacket(p.data(), p.size(), 10, log.sink()) && log.got.empty());
  }
  {  // every event once, in order; a lost packet comes back with the next one
    Sender s; Receiver r; Log log;
    std::vector<std::vector<uint8_t>> pk;
    for (int i = 1; i <= 10; ++i) { Event e = move(i, -i); pk.push_back(s.packet(&e, 1, i)); }
    for (int i = 0; i < 10; ++i) if (i != 3 && i != 7) CHECK(r.onPacket(pk[i].data(), pk[i].size(), i, log.sink()));
    CHECK(log.got.size() == 10);
    for (size_t i = 0; i < log.got.size(); ++i) CHECK(log.got[i].event.a == int(i) + 1 && log.got[i].seq == i + 1);
    CHECK(r.stats().recovered == 2 && r.stats().lostBlocks == 0);
  }
  {  // duplicates and replays do nothing; an older packet after a newer one does nothing
    Sender s; Receiver r; Log log;
    Event a = key(4, true), b = key(4, false);
    auto p1 = s.packet(&a, 1, 0), p2 = s.packet(&b, 1, 1);
    r.onPacket(p1.data(), p1.size(), 0, log.sink());
    r.onPacket(p1.data(), p1.size(), 0, log.sink());
    r.onPacket(p2.data(), p2.size(), 0, log.sink());
    r.onPacket(p1.data(), p1.size(), 0, log.sink());
    r.onPacket(p2.data(), p2.size(), 0, log.sink());
    CHECK(log.got.size() == 2 && log.got[0].event.b == 1 && log.got[1].event.b == 0);
    CHECK(r.stats().duplicates == 3);
  }
  {  // three lost in a row: the redundancy cannot fill it – the gap is let go, the state puts the keys right
    Sender s; Receiver r; Log log;
    Held held;
    std::vector<std::vector<uint8_t>> pk;
    Event down = key(26, true); held.note(down); pk.push_back(s.packet(&down, 1, 0));  // W down
    for (int i = 0; i < 4; ++i) { Event m = move(1, 0); pk.push_back(s.packet(&m, 1, 0)); }
    Event up = key(26, false); held.note(up); pk.push_back(s.packet(&up, 1, 0));      // W up (lost below)
    for (int i = 0; i < 3; ++i) { Event m = move(1, 0); pk.push_back(s.packet(&m, 1, 0)); }
    Event st = held.state(); pk.push_back(s.packet(&st, 1, 0));
    for (size_t i = 0; i < pk.size(); ++i) if (i < 4 || i > 6 || i == pk.size() - 1) r.onPacket(pk[i].data(), pk[i].size(), 0, log.sink());
    // (packets 4, 5, 6 lost: 5 = W up; packet 7 carries 6 and 5 again, so W up arrives – the state then agrees)
    bool wUp = false; for (auto& a : log.got) if (a.event.type == kKey && a.event.a == 26 && !a.event.b) wUp = true;
    CHECK(wUp);
    CHECK(!r.holding());
  }
  {  // a key held when the packet with its release is lost for good: the next state lets it go
    Sender s; Receiver r; Log log; Held held;
    Event down = key(44, true); held.note(down);
    auto p1 = s.packet(&down, 1, 0);
    r.onPacket(p1.data(), p1.size(), 0, log.sink());
    CHECK(r.holding());
    Event up = key(44, false); held.note(up);
    s.packet(&up, 1, 0); s.packet(nullptr, 0, 0); s.packet(nullptr, 0, 0); // three lost
    Event st = held.state();
    auto p5 = s.packet(&st, 1, 0);
    r.onPacket(p5.data(), p5.size(), 0, log.sink());
    CHECK(!r.holding());
    CHECK(log.got.back().event.type == kKey && log.got.back().event.a == 44 && !log.got.back().event.b);
    CHECK(r.stats().lostBlocks == 1); // (seq 2, the release: 3 and 4 came again with 5)
  }
  {  // Focus loss: the empty snapshot must survive the next periodic snapshots.
    Sender s; Receiver r; Log log; Held held;
    auto send = [&](Event e, double now) {
      held.note(e);
      auto p = s.packet(&e, 1, now);
      CHECK(r.onPacket(p.data(), p.size(), now, log.sink()));
    };
    send(key(0xE0, true), 1);
    send(button(kLeft, true), 2);
    CHECK(held.any() && r.holding());
    Event empty; empty.type = kState;
    send(empty, 3);
    for (int i = 1; i <= 3; ++i) send(held.state(), 3 + i * kStateEveryMs);
    CHECK(!held.any() && !r.holding() && log.got.size() == 4);
    // A nonempty snapshot also replaces (rather than merges with) the previous state.
    held.note(key(0xE0, true)); held.note(button(kLeft, true));
    Event other = empty;
    other.keys[0] = 1u << 4; other.keys[31] = 1u << 7; other.buttons = 1u << kRight;
    held.note(other);
    CHECK(held.state().keys == other.keys && held.state().buttons == other.buttons);
  }
  {  // quiet with something held: let go; releaseAll lets go of keys and buttons
    Sender s; Receiver r; Log log;
    Event ev[2] = {key(225, true), button(kLeft, true)};
    auto p = s.packet(ev, 2, 0);
    r.onPacket(p.data(), p.size(), 1000, log.sink());
    r.tick(1000 + kQuietMs - 1, log.sink());
    CHECK(r.holding());
    r.tick(1000 + kQuietMs + 1, log.sink());
    CHECK(!r.holding() && log.got.size() == 4);
    Receiver r2; Log l2;
    r2.onPacket(p.data(), p.size(), 0, l2.sink());
    r2.releaseAll(l2.sink());
    CHECK(!r2.holding() && l2.got.size() == 4 && r2.stats().released == 2);
  }
  {  // a repeated press is not sent again to the system (no auto-repeat from a duplicate)
    Sender s; Receiver r; Log log;
    Event ev[3] = {key(4, true), key(4, true), key(4, false)};
    auto p = s.packet(ev, 3, 0);
    r.onPacket(p.data(), p.size(), 0, log.sink());
    CHECK(log.got.size() == 2);
  }
  {  // damaged or hostile packets: refused whole, nothing applied
    Receiver r; Log log;
    std::mt19937 rng(7);
    for (int i = 0; i < 20000; ++i) {
      std::vector<uint8_t> b(rng() % 200);
      for (auto& x : b) x = uint8_t(rng());
      r.onPacket(b.data(), b.size(), 0, log.sink());
    }
    for (auto& a : log.got) CHECK(a.event.type >= kMoveRel && a.event.type <= kText && a.event.type != kState);
    for (auto& a : log.got) if (a.event.type == kText) CHECK(typable(a.event.text));
    for (auto& a : log.got) if (a.event.type == kKey) CHECK(a.event.a >= 4 && a.event.a <= 255);
    Sender s; Event e = key(4, true);
    auto p = s.packet(&e, 1, 0);
    p.pop_back(); // cut short
    Receiver r2; Log l2;
    CHECK(!r2.onPacket(p.data(), p.size(), 0, l2.sink()) && l2.got.empty());
  }
  {  // big bursts stay within one packet; a mouse at 8000 Hz: every delta arrives with random loss up to 30% (2 redundant)
    Sender s;
    std::vector<Event> many(200, move(1, 1));
    auto p = s.packet(many.data(), many.size(), 0);
    CHECK(p.size() <= kMaxPacket);
    std::mt19937 rng(3);
    Sender s2; Receiver r2; Log l2;
    int sent = 0, lostRun = 0;
    for (int i = 0; i < 8000; ++i) {
      Event e = move(1, 0); ++sent;
      auto pk = s2.packet(&e, 1, i * 0.125);
      bool lose = (rng() % 100) < 30 && lostRun < 2;
      lostRun = lose ? lostRun + 1 : 0;
      if (!lose) r2.onPacket(pk.data(), pk.size(), i * 0.125, l2.sink());
    }
    CHECK(l2.sumDx() == sent);
    std::printf("8000 events, 30%% loss (at most 2 in a row): %d of %d deltas applied, %llu recovered from redundancy\n",
                l2.sumDx(), sent, (unsigned long long)r2.stats().recovered);
  }
  {  // a game controller's whole state: exact both ways; a bad pad number makes the packet bad; a state again does
     // nothing; when control ends the controller goes back to neutral (sticks centred, nothing pressed)
    Event p; p.type = kPad; p.a = 1;
    p.pad.buttons = kPadA | kPadLeftShoulder | kPadUp; p.pad.lt = 255; p.pad.rt = 7;
    p.pad.lx = -32768; p.pad.ly = 32767; p.pad.rx = 1234; p.pad.ry = -1;
    std::vector<uint8_t> enc;
    encodeEvent(enc, p);
    CHECK(enc.size() == eventSize(kPad) && enc.size() == 14);
    Event back;
    CHECK(decodeEvent(enc.data(), enc.size(), back) == 14 && back.type == kPad && back.a == 1 && back.pad == p.pad);
    enc[1] = kMaxPads; // (no such controller)
    CHECK(decodeEvent(enc.data(), enc.size(), back) == 0);
    Sender s; Receiver r; Log log;
    auto k1 = s.packet(&p, 1, 0);
    auto k2 = s.packet(&p, 1, 1); // (the same state: the heartbeat)
    CHECK(r.onPacket(k1.data(), k1.size(), 0, log.sink()) && r.onPacket(k2.data(), k2.size(), 1, log.sink()));
    CHECK(log.got.size() == 1 && log.got[0].event.pad == p.pad && r.holding());
    Event lost = p; lost.pad.lx = 0; // lost on the way: the next state puts it right
    auto k3 = s.packet(&lost, 1, 2);
    Event next = p; next.pad.lx = 100;
    auto k4 = s.packet(&next, 1, 3);
    (void)k3;
    CHECK(r.onPacket(k4.data(), k4.size(), 3, log.sink()));
    CHECK(r.pad(1).lx == 100 && r.stats().recovered == 1); // (k3 came again inside k4: both applied, in order)
    log.got.clear();
    r.releaseAll(log.sink());
    CHECK(log.got.size() == 1 && log.got[0].event.type == kPad && log.got[0].event.pad.neutral() && !r.holding());
    Held h; h.note(p);
    CHECK(h.any() && h.pads().size() == 1 && h.pads()[0].pad == p.pad);
    h.clear();
    CHECK(!h.any() && h.pads().size() == 1 && h.pads()[0].pad.neutral()); // (the heartbeat then says: neutral)
  }
  {  // text: exact both ways; only whole characters, and no control characters but the three that are keys
    const std::string hu = "árvíztűrő tükörfúrógép 😀👩‍💻\n";
    std::vector<uint8_t> enc;
    encodeEvent(enc, text(70000, hu));
    CHECK(enc.size() == 6 + hu.size());
    Event back;
    CHECK(decodeEvent(enc.data(), enc.size(), back) == enc.size() && back.type == kText && back.n == 70000 && back.text == hu);
    CHECK(decodeEvent(enc.data(), enc.size() - 1, back) == 0); // cut short
    for (const char* bad : {"", "\x1b", "a\rb", "\x7f", "\xc2\x85", "\xc3", "\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xff", "\x80"}) CHECK(!typable(std::string(bad)));
    CHECK(!typable(std::string(1, '\0')) && !typable(std::string(kMaxText + 1, 'a')) && typable(std::string(kMaxText, 'a')));
    for (const char* good : {"a", "ő", "€", "😀", "\t", "\b", "\n", " ~"}) CHECK(typable(std::string(good)));
    // the longest pieces, with the two blocks before them carried again: still one packet
    Sender s;
    for (int i = 0; i < 4; ++i) {
      Event e = text(uint32_t(i), std::string(kMaxText, 'x'));
      CHECK(s.packet(&e, 1, 0).size() <= kMaxPacket);
    }
  }
  {  // text over a bad line (half of the packets lost, some twice, some late), each piece sent until it is known to be
     // there: all of it, once, in order; Backspace, Tab and Enter come as the keys they are
    const std::string want = "Szia!\tőŐűŰ 😀\n\bvége";
    std::vector<std::string> pieces;
    for (int k = 0; k < 40; ++k) pieces.push_back(std::to_string(k) + ":" + want);
    std::mt19937 rng(11);
    Sender s; Receiver r; Log log;
    uint32_t known = 0; // (what the viewer has heard of)
    std::vector<uint8_t> late;
    int packets = 0;
    while (known < pieces.size() && packets < 5000) {
      Event e = text(known, pieces[known]);
      auto p = s.packet(&e, 1, 0);
      ++packets;
      if (rng() % 2) continue; // lost
      if (rng() % 5 == 0) { late = p; continue; }
      r.onPacket(p.data(), p.size(), 0, log.sink());
      if (rng() % 4 == 0) r.onPacket(p.data(), p.size(), 0, log.sink());
      if (!late.empty()) { r.onPacket(late.data(), late.size(), 0, log.sink()); late.clear(); }
      const double typed = r.typed();
      if (typed >= 0 && rng() % 3) known = uint32_t(typed); // (its answer can be lost too)
    }
    std::string got, all;
    for (auto& a : log.got) {
      if (a.event.type == kText) got += a.event.text;
      if (a.event.type == kKey && a.event.b) got += a.event.a == kEnterKey ? '\n' : a.event.a == kTabKey ? '\t' : a.event.a == kBackspaceKey ? '\b' : '?';
    }
    for (auto& p : pieces) all += p;
    CHECK(got == all);
    CHECK(!r.holding() && r.typed() == -1);
    // a new control counts from 0 again
    r.reset(); log.got.clear();
    Sender s2; Event first = text(0, "újra");
    auto p = s2.packet(&first, 1, 0);
    CHECK(r.onPacket(p.data(), p.size(), 0, log.sink()) && log.got.size() == 1 && log.got[0].event.text == "újra" && r.typed() == 1);
    // a piece before which another is missing waits: it is not taken, and what is there is told
    Event third = text(2, "c");
    p = s2.packet(&third, 1, 0);
    log.got.clear();
    CHECK(r.onPacket(p.data(), p.size(), 0, log.sink()) && log.got.empty() && r.typed() == 1);
  }
  {  // a held key repeats as the computer's own keyboard would; a modifier does not; the last one pressed does; let go: no more
    Repeater h;
    Event e;
    h.on(key(4, true), 0);
    CHECK(h.wait(0) < 0 && !h.take(1000, 1000, e)); // (no settings: nothing repeats)
    h.set(500, 30);
    CHECK(h.on(key(4, true), 1000) && h.wait(1000) == 500);
    CHECK(!h.take(1400, 1400, e));
    CHECK(h.take(1500, 1450, e) && e.type == kKey && e.a == 4 && e.b == 1 && e.repeat && h.wait(1500) == 30);
    CHECK(!h.on(key(0xE1, true), 1510) && h.take(1530, 1500, e)); // (Shift pressed meanwhile: it goes on)
    CHECK(!h.on(e, 1530)); // (its own presses are nothing new)
    CHECK(!h.take(1900, 1500, e) && h.wait(1900) > 0 && h.wait(1900) <= 30); // (the viewer is not heard: nothing pressed)
    CHECK(h.take(1940, 1935, e)); // (it is: on again, no burst)
    CHECK(h.on(key(5, true), 1950) && h.wait(1950) == 500); // (another key: that one, after its own delay)
    CHECK(!h.on(key(4, false), 1960) && h.wait(1960) == 490);
    CHECK(h.on(key(5, false), 1970) && h.wait(1970) < 0);
    for (int u : {0xE0, 0xE7, 0x39, 0x46, 0x47, 0x48, 0x53}) CHECK(!h.on(key(u, true), 2000));
    h.on(key(6, true), 2000);
    h.stop();
    CHECK(h.wait(2600) < 0);
  }
  if (failures) { std::printf("%d failures\n", failures); return 1; }
  std::printf("input_test: ok\n");
  return 0;
}
