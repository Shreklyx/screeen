// The „Indítás és BIOS” window on Windows: start_screen.h drawn into a window of its own.
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

#include "start_screen.h"

namespace ss::ui {

/** One, for one computer. (Held by whoever opened it.) */
class StartWindow : public StartScreen, public std::enable_shared_from_this<StartWindow> {
 public:
  struct Setup {
    HINSTANCE inst = nullptr;
    HWND beside = nullptr;                                            // the app's window: this one opens over it
    std::function<void(const std::string& what, bool attended)> does; // (StartScreen)
    std::function<void()> onClosed;                                   // its user closed it
  };
  /** Made, not on the screen yet: show() it with something in it, then front(). Nothing: Windows did not make it. */
  static std::shared_ptr<StartWindow> make(Setup s);
  explicit StartWindow(Setup s) : setup_(std::move(s)) {} // (make() makes it)
  ~StartWindow() override { destroy(); }

  HWND handle() const { return wnd_; }

  /* ---- what the screen wants of it */
  void front() override;
  void close() override;
  void does(const std::string& what, bool attended) override;
  void redraw() override;
  void rename(const std::wstring& title) override;
  double wall() override;

 private:
  bool create();
  void destroy();
  void paint();
  int px(float v) const;
  LRESULT on(UINT msg, WPARAM wp, LPARAM lp);
  static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

  Setup setup_;
  HWND wnd_ = nullptr;
  UINT dpi_ = 96;
  bool moving_ = false, tracking_ = false, again_ = false;
  bool held_ = false; // the mouse is pressed, since it was here
};

}  // namespace ss::ui
