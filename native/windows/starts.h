// The „Indítás és BIOS” windows of the app on Windows: one for each of the account's computers that is looked at, and one for
// this computer itself. What each of them shows, what a press in it comes to, and the connections they need
// (core/start_links.h). Nothing of Windows is in it: the Mac tries it, too (test/start_test.cpp).
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "computers.h"
#include "start_links.h"
#include "start_screen.h"

namespace ss::ui {

class Starts {
 public:
  using Does = std::function<void(const std::string& what, bool attended)>;
  struct Setup {
    std::function<std::shared_ptr<StartScreen>(Does does, std::function<void()> closed)> window; // a new one, not on the screen yet (null: none could be made); closed: by its user
    std::function<std::vector<home::Computer>()> computers;                                       // the account's, as its list is now
    std::function<std::shared_ptr<void>(const std::string& room, power::Links::Says says)> connect; // (power::quietly)
    std::function<void(const Json& request)> ask;                                                 // the exchange's
    std::function<void(const std::string& computer)> desktop;                                     // opened, to be driven
    // this computer itself: it is only looked at, without any connection
    std::string here;         // its name
    std::function<Json()> kept; // what is known of it: {report} (power::kept)
    std::function<void()> look; // it is looked at now; looked() says what came of it
  };
  explicit Starts(Setup s);
  ~Starts();
  Starts(const Starts&) = delete;
  Starts& operator=(const Starts&) = delete;

  /** Its window: opened, or in front again. "": this computer's own. */
  void open(const std::string& computer);
  /** The account's list, or the computer that this window of the app is connected with ("": none), has changed. */
  void settle(const Json& account, const std::string& connected);
  /** What the exchange tells ({type: power, what: of}). */
  void told(const Json& of);
  /** This computer was looked at: {report}. */
  void looked(const Json& of);

  std::shared_ptr<StartScreen> windowOf(const std::string& computer) const;

 private:
  std::unique_ptr<home::Computer> known(const std::string& computer) const;
  void show(const std::string& computer);
  void asked(std::string computer, std::string what, bool attended);
  void closed(std::string computer);
  void look();

  Setup setup_;
  std::unique_ptr<power::Links> links_;
  std::map<std::string, std::shared_ptr<StartScreen>> open_;
  std::map<std::string, Json> told_; // what the exchange told of each last
  Json here_;                        // … and what is known of this one
  bool looking_ = false;
};

}  // namespace ss::ui
