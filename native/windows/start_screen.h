// The Windows app's „Indítás és BIOS” window of one of the account's computers – or of this one itself: what it can do about
// its own start, what was asked of it from here and how far that is, what is known of its firmware. What it says is
// common/power_words.h (the same on the Mac and on the page); this draws it, is worked with the mouse and the keys, and asks
// before a restart. No Windows in it: start_window.cpp puts it into a window of its own, the tests (test/start_test.cpp) into a
// picture.
#pragma once

#include <string>

#include "json.h"
#include "power_words.h"
#include "widgets.h"

namespace ss::ui {

enum StartId { S_CHECK = 300, S_WAKE, S_RESTART, S_FIRMWARE, S_CONSOLE, S_OPEN, S_DONE, S_TICK, S_YES, S_NO };

struct StartScreen : Stage {
  static constexpr float kFirstW = 780, kFirstH = 800, kLeastW = 620, kLeastH = 420;
  StartScreen() : Stage(Second{}) {}

  /* ---- what the window round it does */

  /** What was pressed: check wake restart firmware console – done (the restart's steps are put away), open (its desktop).
   *  attended: it was confirmed that somebody is at it. */
  virtual void does(const std::string& what, bool attended) = 0;
  virtual void redraw() = 0; // drawn anew, soon
  virtual void rename(const std::wstring& title) = 0;
  virtual double wall() = 0;
  virtual void front() {}  // on the screen, before the others
  virtual void close() {}  // … gone from it: nobody is told // ms, by the clock on the wall

  std::wstring boxText(int) override { return L""; }
  bool boxSecret(int) override { return false; }
  bool asking() const override { return !asked_.empty(); }

  /* ---- what it shows */

  /** of: as powerwords::page wants it; name, online: as the account's list has them. */
  void show(const Json& of, const std::string& name, bool online);
  /** The same once more: another day may have begun since. */
  void again();
  const powerwords::Page& page() const { return page_; }
  void draw(float W, float H);

  /* ---- the mouse, in the units it is drawn in; the keys (true: used) */

  bool hand() const { return hover != ID_NONE; }
  void down(float x, float y);
  void moved(float x, float y);
  void up(float x, float y);
  void left(); // it left the window
  void wheel(float x, float y, float notches);
  bool key(int vk, Mods m);

 protected:
  Json of_;

 private:
  const powerwords::Button* buttonOf(const std::string& id) const;
  bool can(const std::string& id) const;
  void ask(const std::string& what);
  void answer(bool yes);
  void click(int id);
  void step(int by);
  float content(float x, float y, float w); // … returns where it ends
  float head(float x, float y, float w);
  float actions(float x, float y, float w);
  float way(float x, float y, float w);
  float woken(float x, float y, float w);
  float abilities(float x, float y, float w);
  float values(float x, float y, float w);
  float question(float x, float y, float w); // … how tall it is
  void ring();

  std::string name_, title_;
  bool online_ = false, local_ = false;
  powerwords::Page page_;
  std::string asked_; // the question that is asked: before a restart, or one into the firmware's menu
  bool tick_ = false;
  Scroll scroll_;
  bool bar_ = false;  // its bar is held, this far from the thumb's top
  float hold_ = 0;
  float mx_ = -1, my_ = -1;
  std::vector<Hit> spots_; // all that can be pressed, in this order; what is scrolled out of sight, too
  int ring_ = ID_NONE;     // what the keys are on,
  bool keys_ = false;      // … shown once they are used
};

}  // namespace ss::ui
