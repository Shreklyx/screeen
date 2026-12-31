// The „Fájlok” window on Windows: files_screen.h drawn into a window of its own, with Windows' text boxes, menus, clipboard,
// folder picker and dragging round it.
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "files_screen.h"

namespace ss::ui {

class FilesDrop;

/** One, for one connection. (Held by whoever opened it; what goes on in it while it closes – a menu, a drag – ends first.) */
class FilesWindow : public FilesScreen, public std::enable_shared_from_this<FilesWindow> {
 public:
  struct Setup {
    HINSTANCE inst = nullptr;
    HWND beside = nullptr;                               // the app's window: this one opens over it
    std::string host, name, own, home;                   // (FilesScreen)
    filepanel::Panel::Ask ask;
    std::function<void(const std::string&)> onFolder;    // this folder of this computer is shown now
    std::function<void()> onClosed;                      // its user closed it
  };
  static std::shared_ptr<FilesWindow> open(Setup s);
  explicit FilesWindow(Setup s); // (open() makes it)
  ~FilesWindow() override;

  HWND handle() const { return wnd_; }
  void show(); // in front
  void close(); // gone; nothing is told

  /* ---- what the screen wants of it */
  std::wstring boxText(int id) override;
  void setBox(int id, const std::wstring& text) override;
  void focusBox(int id) override;
  void redraw() override;
  double now() override;
  void rename(const std::wstring& title) override;
  void flash() override;
  int menu(const std::vector<MenuItem>& items, float x, float y) override;
  std::vector<std::pair<std::wstring, std::string>> ownFolders() override;
  std::string pickFolder(const std::string& from) override;
  void openFolder(const std::string& path) override;
  void reveal(const std::vector<std::string>& paths) override;
  void keepFolder(const std::string& path) override;
  void copyFiles(const std::vector<std::string>& paths) override;
  bool copiedHere() override;
  std::vector<std::string> copiedFiles() override;
  void drag(const std::vector<std::string>& paths) override;

  /** The mouse there (on the screen), in the units it is drawn in. */
  void at(POINT screen, float& x, float& y) const;
  bool ending() const { return ending_; }

 private:
  /** Something of Windows' own runs messages now (a menu, a drag, the folder picker): the window may be closed meanwhile. */
  struct Busy {
    explicit Busy(FilesWindow& w) : w(w) { w.busy_++; }
    ~Busy();
    FilesWindow& w;
  };

  bool make();
  void destroy();
  void paint();
  void placeBoxes();
  void makeFont();
  int px(float v) const;
  Mods mods() const;
  LRESULT on(UINT msg, WPARAM wp, LPARAM lp);
  static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
  static LRESULT CALLBACK boxProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR self);

  Setup setup_;
  HWND wnd_ = nullptr;
  UINT dpi_ = 96;
  std::map<int, HWND> boxes_;
  std::map<int, RECT> placed_;
  HFONT font_ = nullptr;
  HBRUSH field_ = nullptr;
  FilesDrop* drop_ = nullptr;
  int busy_ = 0;
  bool ending_ = false, ole_ = false;
  bool moving_ = false, waiting_ = false, tracking_ = false, setting_ = false, again_ = false;
  bool held_ = false;   // the mouse is pressed, since it was here
  int back_ = ID_NONE;  // the box that gets the keys once the window is in front
  DWORD copied_ = 0;    // the clipboard's number since something was put there from here
};

}  // namespace ss::ui
