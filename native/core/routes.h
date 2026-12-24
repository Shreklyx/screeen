// Screen Share native core – which way the packets go to the other end.
//
// There are several: the addresses it told (a cable's, a Wi-Fi's, a VPN's, its router's), addresses it never told but
// its packets come from, the server's relay, TURN, the WebSocket. Each is asked again and again (a probe, answered at
// once) and the one that answers soonest is used – by the time it takes, not by what it is called: a VPN's address
// looks like the local network's and may be the slowest of all.
//
//  - A search asks all of them ten times a second: at the start, when the other end's packets come from somewhere new,
//    and when the way in use falls silent.
//  - After that all of them are asked every two seconds, for as long as the connection lives: a better way that opens
//    later is found, and the other ones stay open for the day the one in use dies.
//  - The way in use is asked ten times a second. It is dead when it stays silent while another one answers – then that
//    one is used, within about half a second. (All silent at once: the network's hiccup, nothing to change.) These
//    small packets also keep a Wi-Fi from dozing off between two pictures, which costs a few milliseconds each time.
//
// No sockets and no clock in here: direct.cpp sends what tick() says and hands in what was answered.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ss {

class Routes {
 public:
  enum class By : uint8_t { Direct, Relay, Turn, Tcp };

  struct Route {
    std::string address;
    uint16_t port = 0;
    By by = By::Direct;
    bool local = false; // an address of a local network (or of a VPN)
    bool seen = false;  // nobody told it: the other end's packets came from there
    double since = 0;   // known since
    int answers = 0;
    double least = 1e9; // the least time an answer took: the way itself, without what waited on it
    double asked = -1e9;
    std::deque<double> took;    // its last answers' times (the rounds', in which all the ways are asked at once)
    std::deque<double> rounds;  // … and when those rounds went
    std::deque<double> silent;  // what went after its last answer and was not answered
    int ahead = 0;              // for how many rounds it has been better than the one in use

    /** How long it takes there and back: the middle one of its last answers. */
    double rtt() const;
    /** What the rest of the app calls it: "lan", "internet", "relay", "turn" or "tcp". (A local address that takes as
     *  long as the internet is a VPN's: it gets what the internet gets.) */
    const char* kind() const;
  };

  struct Ask {
    std::string address;
    uint16_t port = 0;
    By by = By::Direct;
    std::array<uint8_t, 8> id{};
  };

  /** What happened to the way in use: nothing; the first one was found; a better one took its place; it died and
   *  another one took its place (what was on it is lost). */
  enum class Change { None, First, Better, Dead };

  /** Which ways may be asked now (the others wait). */
  using Usable = std::function<bool(const Route&)>;

  /** A way to the other end. False when it is known already (or there are too many). */
  bool add(const std::string& address, uint16_t port, By by, bool local, double t);
  /** An authentic packet came from there. True when that is news: the address is taken up, and a search begins. */
  bool came(const std::string& address, uint16_t port, By by, bool local, double t);
  /** Every way ten times a second for this long. */
  void search(double t, double ms);
  /** Time went by: what to ask now goes into `out`. */
  Change tick(double t, const Usable& usable, std::vector<Ask>& out);
  /** The answer to a probe came. */
  Change answered(const uint8_t* id, double t);
  /** The connection was lost: everything from the start, the ways themselves stay. */
  void restart(double t);
  void clear();

  const Route* used() const { return used_; }
  /** Whether the way in use has not answered for a while (as far as its probes tell). */
  bool silent(double t) const;
  /** Whether a way of UDP answers. */
  bool udpAnswers(double t) const;
  size_t size() const { return routes_.size(); }

  static constexpr size_t kMaxTold = 12, kMaxSeen = 4;

 private:
  struct Sent {
    std::array<uint8_t, 8> id;
    int route;
    double at;
    bool round;
  };
  struct Entry : Route {
    int number = 0;
  };
  Entry* find(const std::string& address, uint16_t port, By by);
  Entry* byNumber(int number);
  void ask(Entry& r, double t, bool round, std::vector<Ask>& out);
  Change use(Entry* r, double t, Change why);
  Change better(double t);
  Change dead(double t);

  std::vector<std::unique_ptr<Entry>> routes_;
  Entry* used_ = nullptr;
  std::deque<Sent> sent_;
  int numbers_ = 0;
  double startedAt_ = -1, searchUntil_ = -1e9, alertUntil_ = -1e9, nextRound_ = -1e9, changedAt_ = -1e9;
};

}  // namespace ss
