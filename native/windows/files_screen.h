// The Windows app's „Fájlok” window: a folder of this computer and one of the other's beside each other, what is on its way
// between them, and what has to be decided about it – drawn, and worked with the mouse and the keys. What the lists hold and
// what is asked for is the panel's (common/files_panel.h), the same as in the Mac app. No Windows in it: files_window.cpp
// puts it into a window of its own, the tests (test/files_test.cpp) into a picture.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "files_panel.h"
#include "widgets.h"

namespace ss::ui {

// its text boxes, and what can be pressed (+ 1: the other computer's side)
enum FilesId {
  ID_FIND_HERE = 100, ID_FIND_THERE, ID_FILE_NAME,
  F_UP = 200, F_REFRESH = 202, F_NEW = 204, F_MORE = 206, F_COPY = 208, F_FIND = 210, F_UNFIND = 212, F_WHOSE = 214, F_PATH = 216, F_TARGET = 218,
  F_BY = 220,      // the heads of the columns: three for each side
  F_FORGET = 230, F_YES, F_NO, F_STOP, F_REST, F_NOTICE,
  F_WAY = 240,     // the ways to go on with a name that is taken
  F_CRUMB = 1000,  // the parts of the way: 500 for each side
  F_CARD = 2000,   // the transfers' buttons, by what they are about: the list may change between the press and the click
  F_ROW = 1000000, // (what a row says when the mouse rests on it: a million for each side)
};

/** Keys, by Windows' own numbers (VK_…); letters and figures are their own. */
enum Vk { VkBack = 0x08, VkTab = 0x09, VkReturn = 0x0D, VkEscape = 0x1B, VkSpace = 0x20, VkPageUp = 0x21, VkPageDown, VkEnd, VkHome, VkLeft, VkUp, VkRight, VkDown, VkDelete = 0x2E, VkApps = 0x5D, VkF5 = 0x74, VkF10 = 0x79 };
/** … and what is held down with them. */
struct Mods {
  bool ctrl = false, shift = false, alt = false;
};

struct FilesScreen : Stage {
  static constexpr float kFirstW = 1000, kFirstH = 690, kLeastW = 740, kLeastH = 520;

  /** host: the other computer's key, name: what it is called; own: this one's name; home: the folder shown here at first. */
  FilesScreen(const std::string& host, const std::string& name, const std::string& own, const std::string& home, filepanel::Panel::Ask ask);

  filepanel::Panel panel;
  bool active = true; // the window has the keys

  /* ---- what the window round it does (some of it goes on for a while: a menu, a drag; it may be drawn meanwhile) */

  virtual void setBox(int id, const std::wstring& text) = 0; // (boxChanged() is not told of it)
  virtual void focusBox(int id) = 0;             // … all of it chosen; ID_NONE: the lists have the keys
  virtual void redraw() = 0;                     // drawn anew, soon
  virtual double now() = 0;
  virtual void rename(const std::wstring& title) = 0;
  virtual void flash() = 0;                      // (nobody looks at it: the taskbar button blinks)
  virtual int menu(const std::vector<MenuItem>& items, float x, float y) = 0;     // the id chosen (0: none)
  virtual std::vector<std::pair<std::wstring, std::string>> ownFolders() = 0;     // Letöltések, Asztal …, with their paths
  virtual std::string pickFolder(const std::string& from) = 0;                    // one of this computer (empty: none)
  virtual void openFolder(const std::string& path) = 0;                           // in Windows' own window
  virtual void reveal(const std::vector<std::string>& paths) = 0;                 // … these chosen in it
  virtual void keepFolder(const std::string& path) = 0;                           // the next time this one is shown first
  virtual void copyFiles(const std::vector<std::string>& paths) = 0;              // onto the clipboard (none: rows of the other computer)
  virtual bool copiedHere() = 0;                                                  // … and nothing else was put there since
  virtual std::vector<std::string> copiedFiles() = 0;                             // the files that are on it
  virtual void drag(const std::vector<std::string>& paths) = 0;                   // dragged from here until they are let go (none: as above)

  bool boxSecret(int) override { return false; }
  bool asking() const override { return over_ != Over::None; }
  /** Whether a text box is on the screen now. */
  bool boxShown(int id) const;

  /** The window is there: what it shows, and is called. */
  void begin() { changed(); }

  /* ---- drawn, whole; what it is asked for since */

  void draw(float W, float H);
  /** What the exchange tells ({type: "files"}). */
  void event(const Json& e);
  /** Something waits for its time: tick() is to be called now and then. */
  bool waits() const { return !notice_.empty() || findAt_[0] > 0 || findAt_[1] > 0; }
  void tick();

  /* ---- the mouse, in the units it is drawn in */

  enum class Cursor { Arrow, Hand, Split };
  Cursor cursor() const;
  void down(float x, float y, Mods m, int clicks);
  void moved(float x, float y);
  void up(float x, float y);
  void left(); // it left the window
  void rightClick(float x, float y);
  void wheel(float x, float y, float notches);

  /* ---- the keys (true: used) */

  bool key(int vk, Mods m);
  void typed(wchar_t c);
  bool boxKey(int id, int vk, Mods m); // … in a text box
  void boxChanged(int id);             // something was typed in it
  void boxFocused(int id);             // it has the keys now (ID_NONE: none of them)

  /* ---- files dragged over it (`files`: not rows of these lists) */

  bool takes(float x, float y, bool files);
  void dropped(float x, float y, const std::vector<std::string>& paths);
  void dragGone();

  /** A folder's rows that are chosen. */
  std::vector<size_t> chosen(bool there) const;

 private:
  static constexpr size_t kNone = size_t(-1);
  using Name = std::pair<filepanel::Way, std::string>;
  /** What is drawn of a folder, and what is chosen in it. */
  struct List {
    std::vector<filepanel::Row> rows;
    std::vector<char> on;
    size_t at = kNone, from = kNone; // where the keys are; where a range begins
    int seen = -1, opened = -1;      // (the side's, when the rows were taken over)
    bool fresh = false;              // another folder: its rows have not come yet
    double since = -1;               // (since when it is waited for)
  };
  /** Something longer than its place. */
  struct Scroll {
    Rect view, track, thumb;
    float whole = 0, target = 0, at = 0;
  };
  enum { kHere, kThere, kCards, kDetails };
  enum class Over { None, Taken, Cancel, Folder, Details };
  enum class Later { None, Only, Toggle };

  void follow();
  void changed();
  void quiet(); // something was pressed: what was said about the thing before that goes
  void say(const std::string& text);
  void askTaken();
  void open(Over what);
  void closeOver();
  void yes();
  void no();

  void click(int id);
  void press(const std::string& id, const std::string& action);
  void keysTo(int list);
  void openRow(bool there, size_t row);
  void only(List& l, size_t row);
  void range(List& l, size_t from, size_t to, bool more);
  void show(bool there, size_t row);
  void go(bool there, size_t row, Mods m);
  void sideMenu(bool there, float x, float y);
  void rowMenu(bool there, bool row, float x, float y);
  void cardMenu(size_t card, float x, float y);
  void chosenIn(int id, bool there);
  void copyRows(bool there);
  bool canPaste(bool intoThere);
  void paste(bool intoThere);
  void newFolder(bool there);
  void find(bool there);
  void startDrag();
  void askCancel(const filepanel::Card& card);
  void chooseWay(int way);
  std::vector<std::string> paths(const std::vector<size_t>& rows, bool copied) const;
  size_t rowAt(bool there, float x, float y) const;
  int listAt(float x, float y) const;
  int cardId(const std::string& id, const std::string& action);

  void drawSide(bool there, const Rect& r);
  void drawWay(bool there, const Rect& r);
  void drawFind(bool there, const Rect& r);
  void drawRows(bool there, const Rect& r);
  void drawKind(const filepanel::Row& r, float cx, float cy);
  void drawCards(const Rect& r);
  float drawCard(const filepanel::Card& card, float x, float y, float w, bool keys); // (measuring: only how tall it is)
  void drawNotice(float W);
  void drawOver(float W, float H);
  float over(float x, float y, float w); // … what is asked: how tall it is
  float overTaken(float x, float y, float w);
  float overDetails(float x, float y, float w);
  float buttons(float x, float y, float w, const std::wstring& yes, Style style, const std::wstring& no, const std::wstring& stop = L"");
  float words(const std::wstring& s, float x, float y, float w, float size, int weight, const Color& c);
  void tool(int id, float x, float y, Icon icon, const wchar_t* says, bool enabled);
  float footOf(bool there, float w);
  void scrollIn(int which, const Rect& view, float whole);
  void scrollTo(int which, float at);
  void drawBar(int which);
  void clipPlaces(size_t from, const Rect& view);
  std::wstring fitted(const std::wstring& s, float room, float size, int weight);

  List lists_[2];
  Rect sides_[2];                  // where each is drawn
  float foot_ = 0;                 // … and how tall what is under its list
  float W_ = 0, H_ = 0;            // … and the window
  Scroll scrolls_[4];
  int keys_ = kHere;               // which list has the keys (or the transfers)
  size_t card_ = kNone;            // … and which transfer
  std::vector<Rect> cards_;        // where they are drawn
  float low_ = 216, split_ = 0;    // how tall the transfers' part is, and where it begins
  float mx_ = -1, my_ = -1;        // the mouse
  float px_ = 0, py_ = 0;          // … where it was pressed
  std::optional<bool> grabbed_;    // rows of this side may be dragged now
  Later later_ = Later::None;      // what the press does once it is no drag
  size_t pressedRow_ = kNone;
  int bar_ = -1;                   // a scroll bar is held, this far from its thumb's top
  float hold_ = 0;
  bool splitting_ = false;
  std::optional<bool> dragged_;    // rows of this side are being dragged
  int aim_ = -1;                   // … over this list, which takes them
  std::map<std::pair<std::string, std::string>, int> cardIds_;
  std::vector<std::pair<std::string, std::string>> cardDoes_;
  std::map<std::pair<std::wstring, int>, std::wstring> fitted_;
  float letters_ = 0;              // (… how wide they were)
  std::string kept_, title_;       // the folder told last; the window's title
  std::string newest_;             // the transfer shown last because it is new
  std::string notice_;
  double noticeUntil_ = 0;
  double findAt_[2] = {0, 0};      // when what was typed is looked for
  std::string word_;               // typed in a list: the name to go to
  double wordAt_ = -1e9;

  Over over_ = Over::None;
  std::string asked_;              // which question is asked, about which name
  int way_ = 0;                    // the way chosen; for the others too
  bool rest_ = false;
  std::string cancel_, cancelTitle_, cancelText_;
  bool folderThere_ = false;
  filepanel::Details details_;
};

}  // namespace ss::ui
