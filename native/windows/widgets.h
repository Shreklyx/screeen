// The app's widgets – groups, rows, buttons, switches, pop-ups, lists – drawn on a canvas (ui.h) and remembered as places to
// click (Stage). While `measuring` they are only laid out. No Windows in it: the tests draw them on a Mac too.
#pragma once

#include <functional>
#include <initializer_list>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "ui.h"

namespace ss::ui {

// the palette: grey and white glass (as the website) – a dark grey ground, whitish glass on it, white
// light on the edges; what is chosen or pressed is white with dark text on it
inline constexpr Color cWin1 = rgb(0x2E2E32), cWin2 = rgb(0x222225), cText = rgb(0xF2F2F5), cMuted = rgb(0xA6A6AD), cFaint = rgb(0x77777F),
                       cAccent = rgb(0xEDEDF2), cField = rgb(0x1B1B1E), cOk = rgb(0x32D74B), cWarn = rgb(0xFF9F0A), cErr = rgb(0xFF6961),
                       cWhite = rgb(0xFFFFFF), cOnAccent = rgb(0x18181B), cRemote = rgb(0xFF9F0A), cYellow = rgb(0xFFD60A);

constexpr int ID_NONE = 0; // (nothing to click there)

/** Keys, by Windows' own numbers (VK_…); letters and figures are their own. */
enum Vk { VkBack = 0x08, VkTab = 0x09, VkReturn = 0x0D, VkEscape = 0x1B, VkSpace = 0x20, VkPageUp = 0x21, VkPageDown, VkEnd, VkHome, VkLeft, VkUp, VkRight, VkDown, VkDelete = 0x2E, VkApps = 0x5D, VkF5 = 0x74, VkF10 = 0x79 };
/** … and what is held down with them. */
struct Mods {
  bool ctrl = false, shift = false, alt = false;
};

struct Hit {
  Rect r;
  int id;
};

/** What is drawn on, and what the widgets remember of it: the places to click, where the text boxes go, what moves. */
struct Stage {
  Canvas canvas;
  Anims anim;
  std::vector<Hit> hits;
  std::map<int, std::wstring> tips; // what a button does or why it does nothing now (shown when the mouse rests on it)
  std::map<int, Rect> tipRects;     // … and where it is: one that is off has no place to click
  std::map<int, Rect> fieldRects;   // where the text boxes go (DIPs, in the scrolled content)
  std::map<int, Rect> controlRects; // where the pop-ups are (their menus open under them)
  std::map<int, std::wstring> cues; // what an empty text box says
  int focus = ID_NONE, hover = ID_NONE, pressed = ID_NONE;
  int resting = ID_NONE; // what the mouse rests on (one that is off too: it says why) …
  double restingSince = 0;
  bool measuring = false, transitioning = false;
  float paneDx = 0; // the home pane slides in (a new tab) or shakes (a wrong password): fields and hits follow

  // the About window: its own canvas, animations and buttons; while it paints, the widgets draw there
  Canvas aboutCanvas;
  Anims aboutAnim;
  std::vector<Hit> aboutHits;
  int aboutHover = ID_NONE, aboutPressed = ID_NONE;
  bool paintingAbout = false;

  Stage();
  enum class Second {};
  explicit Stage(Second) {} // another window's: drawn on only while On holds it
  virtual ~Stage();
  Stage(const Stage&) = delete;
  Stage& operator=(const Stage&) = delete;

  int hitAt(float x, float y) const;
  /** The mouse is there now (on the window): what it is over, and what it rests on. True: that changed. */
  bool point(float x, float y);
  /** Everything drawn moved up by this much (scrolled): the places to click with it. */
  void scrolled(float by);
  /** A new frame: nothing to click yet. */
  void clearPlaces();

  /** What a text box holds now, and whether it is typed unseen (drawn here while the box itself is hidden). */
  virtual std::wstring boxText(int id) = 0;
  virtual bool boxSecret(int id) = 0;
  /** A question is over the screen: only it answers. */
  virtual bool asking() const = 0;
};
/** The one that is drawn on: the app's main window's … */
extern Stage* stage;
/** … or, while this lives, another window's. (Only round the drawing of it: what else runs meanwhile draws its own.) */
struct On {
  explicit On(Stage& s) : was(stage) { stage = &s; }
  ~On() { stage = was; }
  On(const On&) = delete;
  On& operator=(const On&) = delete;
  Stage* const was;
};

Canvas& C();
Anims& A();

void hit(int id, const Rect& r);
std::string key(const char* what, int id);
/** What a button without a label does – or why one is off: shown under it once the mouse rests there. */
void tip(int id, const Rect& r, const std::wstring& text);
void drawTip(float W, float H);

/** A settings group, as in the Mac app (and System Settings): a faint panel, its rows split by lines. */
void group(const Rect& r, std::initializer_list<float> lines = {});
/** A row's title on the left (with a smaller second line under it), in this much room (0: half of the row). */
void rowTitle(const Rect& row, const std::wstring& title, const std::wstring& sub = L"", float room = 0);
/** A row whose second line may need more lines (`tw`: how wide the words may be): how tall it is, and the row. */
float rowHeight(const std::wstring& sub, float tw, float least = 46);
void wrappedRow(const Rect& row, float tw, const std::wstring& title, const std::wstring& sub);
/** The line between two rows of a group. */
void rowLine(float x, float y, float w);

enum class Style { Primary, Secondary, Danger, Ghost, Success, Remote };
/** A button: a capsule, as on macOS 26 (the white one is the screen's main action). */
void button(int id, const Rect& r, const std::wstring& label, Style style, bool hasIcon = false, Icon icon = Icon::Play, bool enabled = true);
/** How wide a button with these words is. */
float buttonWidth(const std::wstring& label);
/** An on/off switch (the Mac's) at the right of its row; the whole row toggles it. */
void toggleSwitch(int id, const Rect& row, bool on, bool enabled = true);
/** A text box: drawn here, the Windows edit control sits inside it. */
void field(int id, const Rect& r);
/** A pop-up button (the Mac's): the choice and the up-down arrows; a click opens its menu. */
void popup(int id, const Rect& r, const std::wstring& label, bool enabled = true);
/** How wide a pop-up is for these choices (as wide as the longest, as the Mac's). */
template <typename Fn>
float popupWidth(size_t n, Fn name, float most) {
  float w = 60;
  for (size_t i = 0; i < n; i++) w = std::max(w, C().measure(name(i), 13, Regular));
  return std::min(most, float(int(w + 0.999f)) + 10 + 30);
}
/** The tabs, or the gate's two (the Mac's segmented control): the pill slides to the chosen one (-1: none of them is). */
void segmented(const Rect& r, const std::vector<std::pair<int, const wchar_t*>>& parts, int selected, const std::string& animKey, bool enabled = true);
void spinner(float cx, float cy, float radius, const Color& col);
void dot(float cx, float cy, const Color& col, float r = 4);
/** Wrapped text under something (the hints); returns its height. */
float note(const std::wstring& s, float x, float y, float w, float size, const Color& col, Align align = Left);
/** An error under a button (fades in); returns where it ends. */
float errorText(const std::wstring& s, const char* animKey, float x, float y, float w);
/** A heading over a group; returns where the group starts. */
float heading(const std::wstring& s, float x, float y, float w);

/** A menu, as the app opens it: a line (no id, no words), an entry, or one with more under it. */
struct MenuItem {
  int id = 0;
  std::wstring text;
  bool checked = false, enabled = true;
  std::vector<MenuItem> sub{};
};

/** A button in a list's row. */
struct RowButton {
  int id = 0;
  std::wstring label;
  Style style = Style::Secondary;
  bool enabled = true;
  std::wstring why;  // (off: why, and what helps; one with an icon only: what it does)
  bool icon = false; // a picture instead of words: the three dots for what else there is, or another
  Icon picture = Icon::More;
};
/** A line in a list: whether it is there (the dot), its name and what it does, its buttons – and under them, what helps. */
struct ListRow {
  Color dot; // (one that cannot be seen: none)
  std::wstring name, state, help;
  std::vector<RowButton> buttons;
  std::wstring side; // … words before them, or in their place
};
/** The rows in a group, or what an empty list says; returns where it ends. */
float list(float x, float y, float w, const std::vector<ListRow>& rows, const std::wstring& empty = L"");

/** A large choice: what it is, and in a sentence who controls. */
float choice(int id, float x, float y, float w, Icon icon, const std::wstring& title, const std::wstring& sentence);

/* ---- what the windows beside the main one are made of (files_screen.h, start_screen.h) */

/** Text in so many lines as it takes; returns how tall it is. */
float words(const std::wstring& s, float x, float y, float w, float size, int weight, const Color& c, Align align = Left);

/** Something longer than its place: where it stands, and its bar. */
struct Scroll {
  Rect view, track, thumb;
  float whole = 0, target = 0, at = 0;
  void to(float at); // (as far as there is)
  /** Where it stands in this frame: the thing is so tall, and seen through there. key: its own name; held: its bar is. */
  void in(const std::string& key, const Rect& view, float whole, bool held);
  /** … so that its bar's thumb begins here. */
  float under(float top) const;
  void bar(const std::string& key, bool on) const;
};

/** A box to tick, with its words beside it; returns how tall that is. */
float checkBox(int id, float x, float y, float w, const std::wstring& label, bool on, bool enabled = true);
/** A question over the window, so wide: the rest is darkened, and only it can be pressed. k: how far it has come in (0 … 1).
 *  in: what it holds, from there, in this width – returns how tall that is (called twice: it is measured first). */
void questionCard(float W, float H, float w, float k, const std::function<float(float x, float y, float w)>& in);
/** The two buttons under it: what goes on at the right, the other beside it – as wide as each other where both have room. */
float answers(float x, float y, float w, int yesId, const std::wstring& yes, Style style, int noId, const std::wstring& no, bool on = true);

}  // namespace ss::ui
