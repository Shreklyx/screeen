// Screen Share – remote control: the viewer's mouse and keyboard on the sharer's computer.
//
// Only when the sharer allows it, for one viewer at a time (Engine: control-request / allowControl): watching
// never gives control. The events travel in INPUT packets of the encrypted direct path (the same keys as the
// picture; the server and the relay only see ciphertext), viewer → sharer, ahead of the picture's packets.
//
// One INPUT packet: one or more blocks, the newest first, then up to kRedundant older ones again (a lost packet
// is rebuilt from the next one at once – no waiting for a resend; input is never worth waiting for).
//   block: seq (u32, big-endian), sent (f64, estimated sharer clock in ms, 0 before sync), count (u8), the events
//   event: type (u8), then its fields (big-endian):
//     kMoveRel  dx i16, dy i16          raw relative motion (no acceleration added here or by the sharer)
//     kMoveAbs  x u16, y u16            on the shared picture, 0…65535 each way
//     kButton   button u8, down u8      1 left, 2 right, 3 middle, 4 back, 5 forward
//     kWheel    dy i16, dx i16          in 1/120 of a notch (as Windows' WHEEL_DELTA)
//     kKey      usage u16, down u8      USB HID keyboard usage (page 7): the same key on every platform
//     kState    buttons u8, keys 32 B   what is held now (bit per HID usage 0…255): stuck keys are let go
//     kPad      pad u8, buttons u16, lt u8, rt u8, lx i16, ly i16, rx i16, ry i16
//                                       a game controller's whole state (XInput's layout: buttons as its bits,
//                                       triggers 0…255, sticks −32768…32767 with up positive); sent only to a
//                                       sharer that said it has virtual controllers (control's "pads")
//     kText     n u32, len u8, len B    typed as text, not as keys (a phone's keyboard, its corrections, an emoji):
//                                       UTF-8, whole characters; of the control characters only \b (Backspace), \t
//                                       (Tab) and \n (Enter), pressed as those keys. Sent only to a sharer that said it
//                                       can type (control's "text"). n counts the pieces from 0 in each control: the
//                                       sharer takes each once and in order, and tells how many it has ("typed");
//                                       what it has not is sent again – a text is neither lost nor doubled
// The sharer applies each seq once, in order (a block older than the last applied one, or seen already, is
// skipped – a duplicate or a replayed packet does nothing); a gap the redundancy could not fill is let go
// (the next kState puts the held keys right). When the viewer stops, loses control, goes away or is quiet for
// kQuietMs with something held, everything held is released.
#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace ss::input {

enum Type : uint8_t { kMoveRel = 1, kMoveAbs = 2, kButton = 3, kWheel = 4, kKey = 5, kState = 6, kPad = 7, kText = 8 };
enum Button : uint8_t { kLeft = 1, kRight = 2, kMiddle = 3, kBack = 4, kForward = 5 };

constexpr int kMaxPads = 4;
// XInput's button bits (the same on every platform here)
enum PadButton : uint16_t {
  kPadUp = 0x0001, kPadDown = 0x0002, kPadLeft = 0x0004, kPadRight = 0x0008, kPadStart = 0x0010, kPadBack = 0x0020,
  kPadLeftThumb = 0x0040, kPadRightThumb = 0x0080, kPadLeftShoulder = 0x0100, kPadRightShoulder = 0x0200, kPadGuide = 0x0400,
  kPadA = 0x1000, kPadB = 0x2000, kPadX = 0x4000, kPadY = 0x8000,
};

struct Pad {
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
  int16_t lx = 0, ly = 0, rx = 0, ry = 0;
  bool neutral() const { return !buttons && !lt && !rt && !lx && !ly && !rx && !ry; }
  bool operator==(const Pad& o) const { return buttons == o.buttons && lt == o.lt && rt == o.rt && lx == o.lx && ly == o.ly && rx == o.rx && ry == o.ry; }
  bool operator!=(const Pad& o) const { return !(*this == o); }
};

struct Event {
  Type type = kMoveRel;
  int32_t a = 0, b = 0; // dx/dy, x/y, button/down, wheel dy/dx, usage/down; kPad: a = the pad (0…kMaxPads-1)
  uint8_t buttons = 0;  // kState
  std::array<uint8_t, 32> keys{};
  Pad pad; // kPad
  bool repeat = false; // kKey, only what the sharer's own Repeater makes: the key is held, pressed once more
  uint32_t n = 0;      // kText: which piece
  std::string text;    // kText
};

constexpr size_t kMaxPacket = 1100; // (fits one encrypted UDP packet with room to spare)
constexpr int kRedundant = 2;       // older blocks carried again in each packet
constexpr int kMaxEvents = 64;      // per block
constexpr double kQuietMs = 600;    // nothing from the controlling viewer for this long: let go of what it holds
constexpr double kStateEveryMs = 100;
constexpr size_t kMaxText = 240;    // bytes of one piece of text
// the keys a text's control characters are
constexpr int kEnterKey = 0x28, kBackspaceKey = 0x2A, kTabKey = 0x2B;

inline size_t eventSize(Type t) {
  switch (t) {
    case kMoveRel: case kMoveAbs: case kWheel: return 5;
    case kButton: return 3;
    case kKey: return 4;
    case kState: return 34;
    case kPad: return 14;
    case kText: return 0; // (6 and its text)
  }
  return 0;
}

/** A text that may be typed: whole UTF-8 characters, and of the control characters only the three that are keys. */
inline bool typable(const uint8_t* p, size_t n) {
  if (!n || n > kMaxText) return false;
  for (size_t i = 0; i < n;) {
    const uint8_t c = p[i];
    const size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (!len || i + len > n) return false;
    uint32_t v = len == 1 ? c : c & (0xffu >> (len + 1));
    for (size_t k = 1; k < len; ++k) {
      if ((p[i + k] & 0xc0) != 0x80) return false;
      v = v << 6 | (p[i + k] & 0x3f);
    }
    constexpr uint32_t least[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (v < least[len] || v > 0x10ffff || (v >= 0xd800 && v < 0xe000)) return false;
    if ((v < 0x20 && v != '\b' && v != '\t' && v != '\n') || (v >= 0x7f && v < 0xa0)) return false;
    i += len;
  }
  return true;
}
inline bool typable(const std::string& s) { return typable(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }

inline void put16(std::vector<uint8_t>& o, int v) { o.push_back(uint8_t(uint16_t(v) >> 8)); o.push_back(uint8_t(v)); }
inline int16_t s16(const uint8_t* p) { return int16_t(uint16_t(p[0] << 8 | p[1])); }
inline uint16_t u16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
inline uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

inline void encodeEvent(std::vector<uint8_t>& o, const Event& e) {
  o.push_back(e.type);
  switch (e.type) {
    case kMoveRel: case kWheel: put16(o, e.a); put16(o, e.b); break;
    case kMoveAbs: put16(o, e.a & 0xffff); put16(o, e.b & 0xffff); break;
    case kButton: o.push_back(uint8_t(e.a)); o.push_back(e.b ? 1 : 0); break;
    case kKey: put16(o, e.a & 0xffff); o.push_back(e.b ? 1 : 0); break;
    case kState: o.push_back(e.buttons); o.insert(o.end(), e.keys.begin(), e.keys.end()); break;
    case kPad:
      o.push_back(uint8_t(e.a));
      put16(o, e.pad.buttons);
      o.push_back(e.pad.lt); o.push_back(e.pad.rt);
      put16(o, e.pad.lx); put16(o, e.pad.ly); put16(o, e.pad.rx); put16(o, e.pad.ry);
      break;
    case kText:
      put16(o, int(e.n >> 16)); put16(o, int(e.n & 0xffff));
      o.push_back(uint8_t(e.text.size()));
      o.insert(o.end(), e.text.begin(), e.text.end());
      break;
  }
}

/** Decodes one event at p (n bytes left); 0: not a valid event. Values are range-checked. */
inline size_t decodeEvent(const uint8_t* p, size_t n, Event& e) {
  if (n < 1) return 0;
  const Type t = Type(p[0]);
  const size_t len = t == kText ? (n < 6 ? 0 : 6 + size_t(p[5])) : eventSize(t);
  if (!len || n < len) return 0;
  e = Event();
  e.type = t;
  switch (t) {
    case kMoveRel: case kWheel: e.a = s16(p + 1); e.b = s16(p + 3); break;
    case kMoveAbs: e.a = u16(p + 1); e.b = u16(p + 3); break;
    case kButton: e.a = p[1]; e.b = p[2]; if (e.a < kLeft || e.a > kForward || e.b > 1) return 0; break;
    case kKey: e.a = u16(p + 1); e.b = p[3]; if (e.a < 4 || e.a > 255 || e.b > 1) return 0; break;
    case kState: e.buttons = p[1]; std::memcpy(e.keys.data(), p + 2, 32); break;
    case kPad:
      e.a = p[1];
      if (e.a >= kMaxPads) return 0;
      e.pad.buttons = u16(p + 2);
      e.pad.lt = p[4]; e.pad.rt = p[5];
      e.pad.lx = s16(p + 6); e.pad.ly = s16(p + 8); e.pad.rx = s16(p + 10); e.pad.ry = s16(p + 12);
      break;
    case kText:
      if (!typable(p + 6, len - 6)) return 0;
      e.n = u32(p + 1);
      e.text.assign(reinterpret_cast<const char*>(p + 6), len - 6);
      break;
  }
  return len;
}

/** Viewer side: builds INPUT packets. Not thread-safe (the engine's loop owns it). */
class Sender {
 public:
  /** One packet with these events (and the last kRedundant blocks again); empty: nothing to send. */
  std::vector<uint8_t> packet(const Event* ev, size_t n, double nowMs) {
    std::vector<uint8_t> block;
    const uint32_t seq = ++seq_;
    block.reserve(13 + n * 5);
    block.push_back(uint8_t(seq >> 24)); block.push_back(uint8_t(seq >> 16)); block.push_back(uint8_t(seq >> 8)); block.push_back(uint8_t(seq));
    // Keep unsynchronised blocks readable by peers that require finite timestamps.
    if (std::isnan(nowMs)) nowMs = 0;
    uint64_t bits; std::memcpy(&bits, &nowMs, 8);
    for (int i = 7; i >= 0; --i) block.push_back(uint8_t(bits >> (i * 8)));
    const size_t countAt = block.size();
    block.push_back(0);
    int count = 0;
    for (size_t i = 0; i < n && count < kMaxEvents; ++i) {
      const size_t size = ev[i].type == kText ? (typable(ev[i].text) ? 6 + ev[i].text.size() : 0) : eventSize(ev[i].type);
      if (!size) continue;
      if (block.size() + size > kMaxPacket) break;
      encodeEvent(block, ev[i]);
      ++count;
    }
    block[countAt] = uint8_t(count);
    std::vector<uint8_t> out = block;
    for (const auto& old : recent_) {
      if (out.size() + old.size() > kMaxPacket) break;
      out.insert(out.end(), old.begin(), old.end());
    }
    recent_.push_front(std::move(block));
    while (recent_.size() > size_t(kRedundant)) recent_.pop_back();
    return out;
  }
  uint32_t lastSeq() const { return seq_; }
  void reset() { recent_.clear(); }
 private:
  uint32_t seq_ = 0;
  std::deque<std::vector<uint8_t>> recent_;
};

/** Sharer side: turns INPUT packets into the events to apply, once each, in order – and keeps what the viewer
 *  holds, so it can all be let go. Not thread-safe (the engine's loop owns it). */
class Receiver {
 public:
  struct Applied {
    Event event;
    uint32_t seq = 0;
    double sentMs = 0; // estimated sharer clock, NaN excludes this event from latency stats
  };
  using Sink = std::function<void(const Applied&)>;

  struct Stats {
    uint64_t packets = 0, blocks = 0, events = 0, duplicates = 0, recovered = 0, lostBlocks = 0, malformed = 0, released = 0;
  };

  /** One packet's body. Calls sink for every event to apply now (in order). false: malformed (nothing applied). */
  bool onPacket(const uint8_t* p, size_t n, double nowMs, const Sink& sink) {
    struct Block { uint32_t seq; double sent; std::vector<Event> events; };
    if (!p || n == 0 || n > kMaxPacket) { ++stats_.malformed; return false; }
    std::vector<Block> blocks;
    size_t at = 0;
    while (at < n) {
      if (n - at < 13 || blocks.size() > size_t(kRedundant)) { ++stats_.malformed; return false; }
      Block b;
      b.seq = u32(p + at);
      uint64_t bits = 0;
      for (int i = 0; i < 8; ++i) bits = bits << 8 | p[at + 4 + i];
      std::memcpy(&b.sent, &bits, 8);
      // Older senders use NaN before clock sync. These events and the newer
      // blocks that carry them again still have a valid sequence number.
      if (std::isnan(b.sent) || b.sent == 0) b.sent = NAN;
      else if (!std::isfinite(b.sent) || b.sent < 0) { ++stats_.malformed; return false; }
      const int count = p[at + 12];
      at += 13;
      if (count > kMaxEvents) { ++stats_.malformed; return false; }
      for (int i = 0; i < count; ++i) {
        Event e;
        const size_t len = decodeEvent(p + at, n - at, e);
        if (!len) { ++stats_.malformed; return false; }
        b.events.push_back(e);
        at += len;
      }
      blocks.push_back(std::move(b));
    }
    if (blocks.empty()) { ++stats_.malformed; return false; }
    ++stats_.packets;
    lastHeard_ = nowMs;
    // oldest first
    for (auto it = blocks.rbegin(); it != blocks.rend(); ++it) {
      const Block& b = *it;
      if (started_ && int32_t(b.seq - last_) <= 0) { if (it == blocks.rend() - 1) ++stats_.duplicates; continue; }
      if (started_ && b.seq != last_ + 1) stats_.lostBlocks += b.seq - last_ - 1;
      if (it != blocks.rend() - 1) ++stats_.recovered;
      started_ = true;
      last_ = b.seq;
      ++stats_.blocks;
      for (const Event& e : b.events) apply(e, b.seq, b.sent, sink);
    }
    return true;
  }

  /** Lets go of everything held (control ended, the viewer went away or fell silent). */
  void releaseAll(const Sink& sink) {
    for (int u = 0; u < 256; ++u)
      if (keys_[u]) emit(keyEvent(u, false), 0, 0, sink), ++stats_.released;
    for (int b = kLeft; b <= kForward; ++b)
      if (buttons_ & (1u << b)) emit(buttonEvent(b, false), 0, 0, sink), ++stats_.released;
    for (int i = 0; i < kMaxPads; ++i)
      if (!pads_[size_t(i)].neutral()) emit(padEvent(i, Pad()), 0, 0, sink), ++stats_.released; // (sticks centred, nothing pressed)
  }
  /** The loop's timer: quiet for too long with something held – let go. */
  void tick(double nowMs, const Sink& sink) {
    if (holding() && nowMs - lastHeard_ > kQuietMs) releaseAll(sink);
  }
  /** A new controlling viewer (or the same one again): its numbering starts over. */
  void reset() { started_ = false; last_ = 0; textNext_ = 0; textHeard_ = false; }
  /** How many pieces of text were taken in this control, once after each packet that brought any (a repeated one too:
   *  the viewer had not heard of it); else -1. */
  double typed() {
    if (!textHeard_) return -1;
    textHeard_ = false;
    return textNext_;
  }
  /** When the last packet came (the caller's clock). */
  double lastHeard() const { return lastHeard_; }
  bool holding() const {
    if (keys_.any() || buttons_) return true;
    for (const Pad& p : pads_) if (!p.neutral()) return true;
    return false;
  }
  const Pad& pad(int i) const { return pads_[size_t(i)]; }
  const Stats& stats() const { return stats_; }

 private:
  static Event keyEvent(int usage, bool down) { Event e; e.type = kKey; e.a = usage; e.b = down; return e; }
  static Event buttonEvent(int b, bool down) { Event e; e.type = kButton; e.a = b; e.b = down; return e; }
  static Event padEvent(int i, const Pad& p) { Event e; e.type = kPad; e.a = i; e.pad = p; return e; }
  void emit(const Event& e, uint32_t seq, double sent, const Sink& sink) {
    if (e.type == kKey) keys_[size_t(e.a)] = e.b != 0;
    if (e.type == kButton) buttons_ = e.b ? uint8_t(buttons_ | (1u << e.a)) : uint8_t(buttons_ & ~(1u << e.a));
    if (e.type == kPad) pads_[size_t(e.a)] = e.pad;
    ++stats_.events;
    if (sink) sink(Applied{e, seq, sent});
  }
  void apply(const Event& e, uint32_t seq, double sent, const Sink& sink) {
    if (e.type == kKey && (keys_[size_t(e.a)] == (e.b != 0))) return;        // (already so: no repeat)
    if (e.type == kButton && (((buttons_ >> e.a) & 1) == (e.b ? 1u : 0u))) return;
    if (e.type == kPad && pads_[size_t(e.a)] == e.pad) return; // (a state again – the heartbeat, a copy: nothing new)
    if (e.type == kText) return type(e, seq, sent, sink);
    if (e.type != kState) return emit(e, seq, sent, sink);
    // what the viewer holds now: release the rest, press what it holds and we do not know of (a lost press)
    for (int u = 0; u < 256; ++u) {
      const bool want = (e.keys[size_t(u) / 8] >> (u % 8)) & 1;
      if (u >= 4 && want != keys_[size_t(u)]) emit(keyEvent(u, want), seq, sent, sink);
    }
    for (int b = kLeft; b <= kForward; ++b) {
      const bool want = (e.buttons >> b) & 1, have = (buttons_ >> b) & 1;
      if (want != have) emit(buttonEvent(b, want), seq, sent, sink);
    }
  }
  /** The next piece of text: what is written goes on as text, its control characters as the keys they are. */
  void type(const Event& e, uint32_t seq, double sent, const Sink& sink) {
    textHeard_ = true;
    if (e.n != textNext_) { ++stats_.duplicates; return; } // (taken already – or one before it is missing: it comes again)
    ++textNext_;
    std::string run;
    auto write = [&] {
      if (run.empty()) return;
      Event t;
      t.type = kText;
      t.n = e.n;
      t.text.swap(run);
      emit(t, seq, sent, sink);
    };
    for (char c : e.text) {
      const int key = c == '\b' ? kBackspaceKey : c == '\t' ? kTabKey : c == '\n' ? kEnterKey : 0;
      if (!key) { run += c; continue; }
      write();
      if (keys_[size_t(key)]) emit(keyEvent(key, false), seq, sent, sink); // (held as a key too: let go of it first)
      emit(keyEvent(key, true), seq, sent, sink);
      emit(keyEvent(key, false), seq, sent, sink);
    }
    write();
  }

  bool started_ = false;
  uint32_t last_ = 0;
  uint32_t textNext_ = 0;  // the piece of text to take next
  bool textHeard_ = false; // a piece came since typed() was asked
  double lastHeard_ = 0;
  std::bitset<256> keys_;
  uint8_t buttons_ = 0;
  std::array<Pad, kMaxPads> pads_{};
  Stats stats_;
};

/** Sharer side: a key held down is pressed again and again, as this computer's own keyboard does it. (The system does
 *  that for its devices; what a program presses – SendInput, CGEventPost – stays one press.) The last key pressed
 *  repeats, until it is let go or another one is pressed. */
class Repeater {
 public:
  /** The computer's own keyboard settings; delay 0: no repeating. */
  void set(double delayMs, double everyMs) {
    delay_ = delayMs > 0 && everyMs > 0 ? std::max(100.0, delayMs) : 0;
    every_ = std::max(10.0, everyMs);
    if (!delay_) key_ = 0;
  }
  /** An event that was applied. true: what repeats has changed – look at wait() again. */
  bool on(const Event& e, double nowMs) {
    if (e.type != kKey || e.repeat || !repeats(e.a)) return false;
    if (e.b && delay_) { key_ = e.a; next_ = nowMs + delay_; return true; }
    if (e.a != key_) return false;
    key_ = 0;
    return true;
  }
  /** How long until the next press (ms); < 0: nothing repeats. */
  double wait(double nowMs) const { return key_ ? std::max(0.0, next_ - nowMs) : -1; }
  /** The press that is due now. A viewer not heard for a while may have let go of it: nothing until it is heard again. */
  bool take(double nowMs, double lastHeardMs, Event& e) {
    if (!key_ || nowMs + 0.5 < next_) return false;
    next_ = std::max(next_ + every_, nowMs + every_ / 2); // (late: not caught up in a burst)
    if (nowMs - lastHeardMs > 2.5 * kStateEveryMs) return false;
    e = Event();
    e.type = kKey;
    e.a = key_;
    e.b = 1;
    e.repeat = true;
    return true;
  }
  void stop() { key_ = 0; }

 private:
  // (a modifier, a lock key, Print Screen, Pause, power and mute: pressed once, however long they are held)
  static bool repeats(int usage) { return usage < 0xE0 && usage != 0x39 && (usage < 0x46 || usage > 0x48) && usage != 0x53 && usage != 0x66 && usage != 0x7F; }
  double delay_ = 0, every_ = 33, next_ = 0;
  int key_ = 0;
};

/** Viewer side: what is held right now, as a kState event (from the keys and buttons the app saw go down / up). */
class Held {
 public:
  void note(const Event& e) {
    // Focus loss sends an explicit empty snapshot. It also replaces our local state,
    // otherwise the periodic snapshot would press the released keys again.
    if (e.type == kState) {
      buttons_ = e.buttons;
      for (size_t u = 0; u < keys_.size(); ++u) keys_[u] = (e.keys[u / 8] >> (u % 8)) & 1;
      return;
    }
    if (e.type == kPad && e.a >= 0 && e.a < kMaxPads) { pads_[size_t(e.a)] = e.pad; used_ |= uint8_t(1u << e.a); }
    if (e.type == kKey && e.a >= 0 && e.a < 256) keys_[size_t(e.a)] = e.b != 0;
    if (e.type == kButton && e.a >= kLeft && e.a <= kForward) buttons_ = e.b ? uint8_t(buttons_ | (1u << e.a)) : uint8_t(buttons_ & ~(1u << e.a));
  }
  Event state() const {
    Event e;
    e.type = kState;
    e.buttons = buttons_;
    for (int u = 0; u < 256; ++u) if (keys_[size_t(u)]) e.keys[size_t(u) / 8] |= uint8_t(1u << (u % 8));
    return e;
  }
  /** The controllers used in this control, each its state now (the heartbeat sends them again: a lost one is put
   *  right within kStateEveryMs). */
  std::vector<Event> pads() const {
    std::vector<Event> out;
    for (int i = 0; i < kMaxPads; ++i) {
      if (!(used_ >> i & 1)) continue;
      Event e;
      e.type = kPad;
      e.a = i;
      e.pad = pads_[size_t(i)];
      out.push_back(e);
    }
    return out;
  }
  void clear() { keys_.reset(); buttons_ = 0; pads_ = {}; }
  bool any() const {
    if (keys_.any() || buttons_) return true;
    for (const Pad& p : pads_) if (!p.neutral()) return true;
    return false;
  }
 private:
  std::bitset<256> keys_;
  uint8_t buttons_ = 0;
  std::array<Pad, kMaxPads> pads_{};
  uint8_t used_ = 0;
};

}  // namespace ss::input
