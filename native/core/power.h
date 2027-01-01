// Screen Share native core – a computer's own start, asked for from another device of its owner: what the computer can do about
// it (looked up there, read only: common/power_rules.h), a restart that was confirmed – once, never asked for again –, and being
// woken over the network. A part of the exchange (exchange.h): messages with "power" in them, on the same sealed channel and by
// the same permission as the files. Nothing of it goes over the server, and no room's code and no guest leads here.
//
// On the channel, from the one that asks: {power: hello} · check · restart {x, how: windows | firmware, near} · seen {x} ·
// wake {x, nets: [{mac, v4: […]}]} · woken {ago: ms}
// and back: there {can, why, os, name, started, locked, checking, report: {at, facts, rows, trials}, asked: {x, how, stage},
// back: {x, how}} · restart {x, stage: going | waits | no, why} · wake {x, sent: […], no}
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "files.h"
#include "json.h"
#include "net.h"
#include "wake.h"

namespace ss::power {

/** This computer, as its app can look at it and start it again (windows/machine_win.h). All of it is called on a thread of its
 *  own, one after the other; none: nothing can be asked here. */
struct Machine {
  std::function<Json()> facts;                       // looked up now, nothing changed by it (power_rules.h)
  std::function<double()> started;                   // when this system started (ms, by its clock)
  /** Asks the system to start again, into its firmware's menu when `firmware`. "": it has taken it on. Else why not: noright
   *  service legacy untold users locked failed. No program is ended by force. */
  std::function<std::string(bool firmware)> restart;
  std::function<bool()> ending;                      // the system is on its way down now
  std::function<void()> cancel;                      // a start into the firmware's menu that did not come about is not kept
};

struct Setup {
  std::string folder;  // the notes' ("": nothing outlives the app)
  std::string os, name; // this computer's
  Machine machine;     // the always-available computer's
  bool asks = true;    // (false: only others ask here)
  double lookMs = 1000;       // a restart: how often it is looked at …
  double waitsMs = 8000;      // … still here after so long: a program keeps the system waiting
  double notBegunMs = 20000;  // … and the system did not begin at all
  double silentMs = 6000;     // a computer that does not answer for so long has an app from before all this
  double helpMs = 20000;      // another of the owner's computers that is to wake one is waited for so long
  // tests: this computer's networks, and what goes out on them
  std::function<std::vector<wake::Net>()> nets;
  std::function<bool(const wake::Net&, const uint8_t mac[6])> send;
};

/** What was found out last about the computer this runs on, as its always-available program keeps it in the notes' folder:
 *  {report: {facts, trials, rows}}, as in an event about another one; {}: nothing yet. For the app there (common/power_words.h). */
Json kept(const std::string& folder);

class Power {
 public:
  Power(Loop& loop, files::Tell tell, Setup setup);
  ~Power();
  Power(const Power&) = delete;
  Power& operator=(const Power&) = delete;

  void opened(files::Wire& wire, bool keeper, const std::string& peer, const std::string& name, bool allowed);
  void allowed(int channel, bool yes);
  void closed(int channel);
  void said(int channel, const Json& m);

  /* the computer it is about */
  void locked(bool yes); // its desktop cannot be shown now: locked, or nobody has signed in

  /* the device that asks */
  void picture(int channel); // this session's first picture is here
  void noPassage(const std::string& host, const char* why); // old: its app is from before all this; service: see exchange.h
  /** {host, check: true}; {host, restart: windows | firmware, near: true (somebody is at it)}; {host, wake: true, help: n
   *  (so many others of the owner's computers are being connected to, which may wake it: start_links.h)};
   *  {host, online: true | false} (as the account has it); {host, done: true} (what became of the last request is read);
   *  {host, forget: true}; {}: all once more. {look: true}: this computer itself, asked for at it (kept()). */
  void ask(const Json& request);

 private:
  /* the computer it is about */
  struct Caller {
    files::Wire* wire;
    std::string device, name;
    bool allowed;
  };
  struct Asked { // a restart that was asked for here
    std::string x, how, stage, device; // (x "": none)
    double at = 0;                     // by this computer's clock
    double begun = 0;                  // nowMs, when the system took it on
    bool ending = false;               // … and it has been on its way since
  };
  Json report() const;
  Json there(const Caller& c) const;
  void tellThere();
  void look();
  void looked(const Json& facts);
  void restart(Caller& c, const Json& m);
  void watch();
  void over(const char* why); // the restart does not come about
  void save();
  std::map<int, Caller> callers_;
  Json facts_, trials_;
  Asked asked_, back_; // (back: this start came of it, and nobody has seen a picture since)
  std::vector<std::string> used_; // (each request counts once, whatever became of it)
  double started_ = 0, wokenBy_ = 0;
  bool checking_ = false, locked_ = false, known_ = false;
  int timer_ = 0;
  std::unique_ptr<Loop> work_; // the machine's thread

  /* the device that asks */
  struct Peer {
    files::Wire* wire;
    std::string host;
    bool picture = false, told = false; // (told: it has said what it can)
    int timer = 0;
  };
  struct Way { // a restart, as it is seen from here
    std::string x, how, state, why; // state: sent going waits gone back desk seen · no unsure ("": none)
    std::vector<std::pair<std::string, double>> times;
  };
  struct Woken {
    std::string x, state, why, by; // state: sent asked here · no
    double at = 0, here = 0;
    std::vector<std::string> nets;
    int asked = 0, help = 0; // asked: so many others were asked for it; help: so many are still to come,
    std::set<int> waits;     // and these sessions' answers
    int timer = 0;
  };
  struct Host {
    Json report;
    double told = 0; // … and when it came (by this device's clock: that computer's may have been set back)
    std::string os, name, why;
    double started = 0;
    bool open = false, can = false, locked = false, checking = false, asked = false; // (asked: a check that has not begun yet)
    Way way;
    Woken wake;
  };
  Peer* peerOf(const std::string& host);
  void heard(Peer& p, Host& h, const Json& m);
  void step(Host& h, const char* state, const char* why = "");
  void follow(Peer& p, Host& h);
  void wakeUp(const std::string& host, Host& h, int help);
  void askOthers(const std::string& host, Host& h, Peer* one); // (one: only that one)
  void wakeOver(const std::string& host, Host& h); // nobody is left that could wake it
  void putAway(Host& h);
  std::vector<std::string> sendTo(const Json& nets, std::string& why) const;
  void tell(const std::string& host);
  void recall();
  void keep();
  void store();
  std::map<int, Peer> peers_;
  std::map<std::string, Host> hosts_;

  Loop& loop_;
  files::Tell tell_;
  Setup setup_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace ss::power
