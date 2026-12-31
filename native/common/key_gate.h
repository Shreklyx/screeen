// Screen Share – between the keys pressed at the computer that controls and what goes to the other one (engine.cpp, before
// the INPUT packets; in the browser: public/key-gate.js, the same). Two things happen here, both only to what is pressed:
//
// 1. The other system's shortcuts. The hand knows Cmd+C, the Windows computer Ctrl+C. The left Cmd (Ctrl) goes there as Ctrl
//    (Cmd) together with the keys of kOwnShortcuts, a click or the wheel, and as itself together with any other. Until it is
//    known which, it waits; pressed alone, it goes as itself. The right one is always itself: the way to Win+S, or to
//    Control+A in a terminal. With Alt held nothing is translated (AltGr+V is an „@”, not a paste).
//
// 2. A paste waits for what it pastes. Keys take another way than contents, and would be there first: the V stays here while
//    the app looks (clip.h), with all that was pressed after it, in order. Usually that is over in a few ms. If it is not in
//    kQueueMs, the rest goes on without the V; the paste is made when its content is there – unless anything else was
//    pressed since: then it is not made at all. Nothing is ever pasted late into something else.
#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "input.h"

namespace ss::input {

constexpr int kKeyV = 0x19, kKeyInsert = 0x49;
constexpr int kLeftCtrl = 0xE0, kLeftShift = 0xE1, kLeftAlt = 0xE2, kLeftGui = 0xE3, kRightCtrl = 0xE4, kRightShift = 0xE5, kRightAlt = 0xE6, kRightGui = 0xE7;
inline constexpr bool modifier(int usage) { return usage >= kLeftCtrl && usage <= kRightGui; }

/** Shortcuts that both systems have, one with Cmd, the other with Ctrl: A B C F I N O P S T U V W X Y Z. */
inline bool ownShortcut(int usage) {
  static constexpr uint8_t kOwnShortcuts[] = {0x04, 0x05, 0x06, 0x09, 0x0C, 0x11, 0x12, 0x13, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D};
  for (const uint8_t u : kOwnShortcuts)
    if (u == usage) return true;
  return false;
}

class KeyGate {
 public:
  static constexpr double kQueueMs = 700, kMostWaitMs = 30000;
  static constexpr size_t kMostQueued = 2000;

  struct Out {
    std::function<void(const Event*, size_t)> send;    // these go, now
    std::function<void(uint32_t p, bool plain)> paste; // a paste was pressed: pasted() tells what becomes of it
    /** It is not waited for any more. why: "" (control ended, or it was pressed again), "keys" (something else was pressed
     *  meanwhile), "late" (it took too long). */
    std::function<void(uint32_t p, const char* why)> over;
    std::function<void(uint32_t p)> slow; // it takes its time: the one who pressed it should know
  };
  explicit KeyGate(Out out) : out_(std::move(out)) {}

  /** What the two computers are ("mac", "windows"; anything else: nothing is translated); whether shortcuts are translated,
   *  and whether a paste waits (there is somebody who looks for its content). */
  void set(const std::string& here, const std::string& there, bool translate, bool wait) {
    const bool toWindows = here == "mac" && there == "windows", toMac = here == "windows" && there == "mac";
    const int from = !translate ? 0 : toWindows ? kLeftGui : toMac ? kLeftCtrl : 0;
    if (from != from_) letGo();
    from_ = from, to_ = toWindows ? kLeftCtrl : kLeftGui;
    mac_ = there == "mac";
    waits_ = wait && (mac_ || there == "windows");
    if (!waits_) drop("");
  }

  /** Control begins, or it ended: nothing is held, nothing waits. */
  void reset() {
    drop("");
    down_ = used_ = false, as_ = 0;
    there_.reset();
    here_.reset();
  }

  /** What was pressed (moved, …) here. */
  void on(const Event* e, size_t n, double nowMs) {
    now_ = nowMs;
    for (size_t i = 0; i < n; i++) translate(e[i]);
    flush();
  }

  /** A paste that no key made (a button of the app's); false: it cannot be. */
  bool paste(bool plain, double nowMs) {
    if (!waits_) return false;
    now_ = nowMs;
    drop("");
    begin(kKeyV, {mac_ ? kLeftGui : kLeftCtrl}, plain);
    open_ = true;
    flush();
    return true;
  }

  /** What was asked for with this number: its content is there (go), or it is not to be pasted. True: it is made. */
  bool pasted(uint32_t p, bool go, double nowMs) {
    if (!wait_ || p != wait_) return false;
    now_ = nowMs;
    const std::vector<Event> then = std::exchange(queue_, {});
    const bool open = open_;
    const int chord = chord_;
    end();
    if (!open) { // (just now: as if it had never waited)
      if (go) put(key(chord, true));
      bool up = go;
      for (const Event& e : then) {
        if (!up && e.type == kKey && e.a == chord && !e.b) up = true; // (the key that never went down there)
        else hold(e);
      }
    } else if (go) {
      bool other = false; // (Shift is held by now: it would be another shortcut)
      for (int u = kLeftCtrl; u <= kRightGui; u++) other = other || (there_[size_t(u)] && !has(u));
      if (other) {
        go = false;
        if (out_.over) out_.over(p, "keys");
      } else {
        std::vector<int> made;
        for (const int u : with_)
          if (!there_[size_t(u)]) made.push_back(u), put(key(u, true));
        put(key(chord, true)), put(key(chord, false));
        for (auto u = made.rbegin(); u != made.rend(); ++u) put(key(*u, false));
      }
    }
    flush();
    return go;
  }

  /** When tick is to be called next (< 0: not at all). */
  double wait(double nowMs) const { return !wait_ ? -1 : std::max(0.0, since_ + (open_ ? kMostWaitMs : kQueueMs) - nowMs); }
  void tick(double nowMs) {
    if (!wait_ || wait(nowMs) > 0) return;
    now_ = nowMs;
    if (open_) return drop("late");
    if (pressed_) {
      goOn();
    } else {
      const std::vector<Event> then = std::exchange(queue_, {});
      open_ = true;
      for (const Event& e : then)
        if (e.type != kKey || e.a != chord_) put(e);
      if (out_.slow) out_.slow(wait_);
    }
    flush();
  }
  bool waiting() const { return wait_ != 0; }
  bool waitsFor(uint32_t p) const { return p && p == wait_; }

 private:
  static Event key(int usage, bool down) {
    Event e;
    e.type = kKey, e.a = usage, e.b = down;
    return e;
  }
  static bool move(const Event& e) { return e.type == kMoveAbs || e.type == kMoveRel; }
  static bool press(const Event& e) { return (e.type == kKey && e.b && !modifier(e.a)) || (e.type == kButton && e.b) || e.type == kWheel || e.type == kText; }

  /* ---- 1. */
  void translate(const Event& e) {
    if (e.type == kState) { // (all let go: the window is not in front any more)
      down_ = used_ = false, as_ = 0;
      for (int u = 0; u < 256; u++) here_[size_t(u)] = (e.keys[size_t(u) / 8] >> (u % 8)) & 1;
      return hold(e);
    }
    if (e.type == kKey && e.a >= 0 && e.a < 256) here_[size_t(e.a)] = e.b != 0;
    if (!from_) return hold(e);
    if (e.type == kKey && e.a == from_) {
      if (e.b) {
        if (!down_) down_ = true, used_ = false, as_ = 0; // (which one it is: the next key says)
        return;
      }
      if (!down_) return hold(e);
      down_ = false;
      if (as_) hold(key(as_, false));
      else if (!used_) hold(key(from_, true)), hold(key(from_, false)); // (alone)
      as_ = 0;
      return;
    }
    used_ = used_ || press(e) || (e.type == kKey && e.b);
    if (down_ && press(e) && e.type != kText) {
      const bool alt = here_[kLeftAlt] || here_[kRightAlt];
      // (AltGr on Windows: a left Ctrl that nobody pressed comes with it – to a Mac, whose Option alone does the same, it does not go)
      const int as = from_ == kLeftCtrl && here_[kRightAlt] ? 0 : !alt && (e.type != kKey || ownShortcut(e.a)) ? to_ : from_;
      if (as != as_) {
        if (as_) hold(key(as_, false));
        if (as) hold(key(as, true));
        as_ = as;
      }
    }
    hold(e);
  }
  void letGo() {
    if (as_) hold(key(as_, false));
    down_ = used_ = false, as_ = 0;
    flush();
  }

  /* ---- 2. */
  bool has(int usage) const {
    for (const int u : with_)
      if (u == usage) return true;
    return false;
  }
  bool isPaste(const Event& e) const {
    if (!waits_ || e.type != kKey || !e.b || (e.a != kKeyV && e.a != kKeyInsert)) return false;
    auto held = [&](int left, int right) { return there_[size_t(left)] || there_[size_t(right)]; };
    const bool ctrl = held(kLeftCtrl, kRightCtrl), shift = held(kLeftShift, kRightShift), alt = held(kLeftAlt, kRightAlt), gui = held(kLeftGui, kRightGui);
    if (mac_) return e.a == kKeyV && gui && !ctrl;
    return !alt && !gui && (e.a == kKeyV ? ctrl : shift && !ctrl);
  }
  void hold(const Event& e) {
    if (!wait_) {
      if (e.type == kKey && e.b && e.a >= 0 && e.a < 256 && there_[size_t(e.a)]) return put(e); // (held already)
      if (!isPaste(e)) return put(e);
      std::vector<int> with;
      for (int u = kLeftCtrl; u <= kRightGui; u++)
        if (there_[size_t(u)]) with.push_back(u);
      return begin(e.a, std::move(with), false);
    }
    if (e.type == kPad || (move(e) && !pressed_)) return put(e); // (a click stays where it was made)
    if (e.type == kState) return drop(""), put(e);
    if (e.type == kKey && e.a == chord_ && e.b && !up_) return; // (held: it repeats)
    if (e.type == kKey && e.a == chord_ && !e.b) up_ = true;
    if (!open_) {
      queue_.push_back(e);
      pressed_ = pressed_ || press(e), others_ = others_ || (press(e) && !(e.type == kKey && e.a == chord_));
      if (queue_.size() >= kMostQueued) goOn();
      return;
    }
    if (e.type == kKey && e.a == chord_ && !e.b) return;
    if (!press(e)) return put(e);
    const bool again = isPaste(e); // (pressed once more: it is still the one paste)
    drop(again ? "" : "keys");
    hold(e);
  }
  /** It is not waited for: typed on meanwhile, that does not wait any longer. */
  void goOn() {
    const std::vector<Event> then = std::exchange(queue_, {});
    const int chord = chord_;
    drop(others_ ? "keys" : "");
    bool up = false; // (the key that never went down there)
    for (const Event& e : then) {
      if (!up && e.type == kKey && e.a == chord && !e.b) up = true;
      else hold(e);
    }
  }
  void begin(int usage, std::vector<int> with, bool plain) {
    wait_ = ++last_ ? last_ : ++last_;
    since_ = now_;
    chord_ = usage, with_ = std::move(with);
    open_ = up_ = pressed_ = others_ = false;
    queue_.clear();
    asks_.emplace_back(wait_, plain);
  }
  void end() {
    wait_ = 0, open_ = up_ = pressed_ = others_ = false;
    queue_.clear();
  }
  void drop(const char* why) {
    const uint32_t p = wait_;
    end();
    if (p && out_.over) out_.over(p, why);
  }

  void put(const Event& e) {
    if (e.type == kKey && e.a >= 0 && e.a < 256) there_[size_t(e.a)] = e.b != 0;
    if (e.type == kState)
      for (int u = 0; u < 256; u++) there_[size_t(u)] = (e.keys[size_t(u) / 8] >> (u % 8)) & 1;
    go_.push_back(e);
  }
  /** What was decided goes out (in packets that hold it), and then the app is asked. */
  void flush() {
    const std::vector<Event> all = std::exchange(go_, {});
    for (size_t from = 0, at = 0, bytes = 0; at <= all.size(); at++) {
      const size_t size = at == all.size() ? 0 : all[at].type == kText ? 6 + all[at].text.size() : eventSize(all[at].type);
      if (at == all.size() || at - from == 32 || bytes + size > 800) {
        if (at > from && out_.send) out_.send(&all[from], at - from);
        from = at, bytes = 0;
      }
      bytes += size;
    }
    const auto asks = std::exchange(asks_, {});
    for (const auto& a : asks)
      if (a.first == wait_ && out_.paste) out_.paste(a.first, a.second);
  }

  Out out_;
  double now_ = 0;
  // 1.
  int from_ = 0, to_ = 0, as_ = 0; // (as_: what it is held as at the other computer; 0: not yet)
  bool down_ = false, used_ = false; // (used: something else was pressed while it was held)
  std::bitset<256> here_;            // what is held here
  // 2.
  bool mac_ = false, waits_ = false;
  std::bitset<256> there_; // … and there
  uint32_t wait_ = 0, last_ = 0;
  double since_ = 0;
  int chord_ = 0;
  std::vector<int> with_;
  bool open_ = false, up_ = false;           // (open: what was pressed after it is not held back any more)
  bool pressed_ = false, others_ = false;    // (among what is: something is pressed; something other than the same again)
  std::vector<Event> queue_, go_;
  std::vector<std::pair<uint32_t, bool>> asks_;
};

}  // namespace ss::input
