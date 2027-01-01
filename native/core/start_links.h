// Screen Share native core – the connections „Indítás és BIOS” needs (power.h): with the computer that is looked at, without
// its picture and its sound (EngineConfig::quiet) – and, to wake one that is not on this device's network, with others of the
// same owner that are there. Only as long as somebody looks; none with a computer that one of the app's windows has a
// connection with already; and none with a computer that the account does not show as reachable. One for the app; everything
// here is called, and calls back, on its main thread.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

#include "engine.h"
#include "json.h"

namespace ss::power {

/** A connection of its own into a computer's control room, that takes neither picture nor sound. config: as for a window that
 *  watches. says: why there is no connection (yet), in the engine's words, "" once there is one – on the engine's thread.
 *  It ends with what is given back. */
std::shared_ptr<void> quietly(EngineConfig config, const std::string& room, std::function<void(const std::string& why)> says);

class Links {
 public:
  using Says = std::function<void(const std::string& why)>;
  struct Setup {
    std::function<std::shared_ptr<void>(const std::string& room, Says says)> open; // (quietly; says on the main thread, never at once)
    std::function<void(const Json& request)> ask;                                  // the exchange's (exchange.h)
    std::function<void(const std::string& host)> changed;                          // says() of this one is another
    size_t helpers = 4;                                                            // to wake one, so many others are connected to at most
  };
  explicit Links(Setup setup) : setup_(std::move(setup)) {}
  ~Links() { *alive_ = false; }
  Links(const Links&) = delete;
  Links& operator=(const Links&) = delete;

  /** The account as it is now (none: signed out – what was found out about its computers is forgotten). taken: the computers
   *  that a window has a connection with. */
  void account(const Json& account, std::set<std::string> taken);
  /** The windows' connections alone. */
  void taken(std::set<std::string> taken);
  /** This computer is looked at, or no longer. */
  void look(const std::string& host, bool yes);
  void wake(const std::string& host);
  /** What the exchange tells ({type: power, what: of}). */
  void told(const Json& of);

  bool online(const std::string& host) const;
  std::string says(const std::string& host) const;

 private:
  struct Computer {
    std::string room; // its control room ("": none now)
    bool online = false, own = false;
  };
  struct Link {
    std::string room, says;
    int number = 0;
    std::shared_ptr<void> connection;
  };
  void settle();
  Setup setup_;
  std::map<std::string, Computer> computers_;
  std::map<std::string, Link> links_;
  std::set<std::string> looked_, taken_, help_, mayHelp_; // (help: connected to for `waking_`)
  std::string waking_;
  std::set<std::string> approved_; // the account's approved devices
  int number_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace ss::power
