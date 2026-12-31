#include "files_screen.h"

#include <cmath>

#include "text.h"

namespace ss::ui {

using filepanel::By;
using filepanel::Card;
using filepanel::Panel;
using filepanel::Question;
using filepanel::Row;
using filepanel::Side;

namespace {

constexpr float kPad = 14, kHead = 26, kTool = 28, kNames = 24, kRow = 26, kSizeW = 84, kFreeW = 108, kDateW = 128, kFoot = 32, kCardsHead = 38, kUpLeast = 330, kLowLeast = 110;
constexpr double kFindAfter = 350, kNoticeFor = 10000, kSlow = 180; // ms: typed, then looked for; said for so long; waited for, then shown so
constexpr size_t kCrumbs = 500, kRows = 1000000;                     // (ids for each side)
constexpr Color cFolder = rgb(0xEFC971);

/** What the menus' entries are. */
enum Menu { M_OPEN = 1, M_ACROSS, M_COPY, M_REVEAL, M_PASTE, M_NEW, M_REFRESH, M_OTHER, M_DRIVES, M_HIDDEN, M_FOLDER = 100 };

Color toneColor(panel::Tone t) {
  switch (t) {
    case panel::Tone::On: return cOk;
    case panel::Tone::Remote: return cRemote;
    case panel::Tone::Warn: return cYellow;
    default: return cFaint;
  }
}

std::wstring trimmed(const std::wstring& s) {
  const wchar_t* const space = L" \t\r\n\u00A0";
  const size_t a = s.find_first_not_of(space);
  return a == std::wstring::npos ? L"" : s.substr(a, s.find_last_not_of(space) - a + 1);
}

/** A small '>' between two folders of a way. */
void chevron(float cx, float cy, const Color& c) {
  C().line(cx - 2, cy - 4, cx + 2, cy, c, 1.4f);
  C().line(cx + 2, cy, cx - 2, cy + 4, c, 1.4f);
}

const Card* cardOf(const Panel& p, const std::string& id) {
  for (const Card& c : p.cards())
    if (c.id == id) return &c;
  return nullptr;
}

}  // namespace

FilesScreen::FilesScreen(const std::string& host, const std::string& name, const std::string& own, const std::string& home, Panel::Ask ask)
    : Stage(Second{}), panel(host, name.empty() ? "A másik gép" : name, home, std::move(ask), own), kept_(home) {
  cues[ID_FIND_HERE] = cues[ID_FIND_THERE] = L"Keresés ebben a mappában és az alatta lévőkben";
}

/* ------------------------------------------------ what the panel shows now */

/** The rows as the panel has them; what was chosen stays so by its name, and goes with the folder. */
void FilesScreen::follow() {
  for (const bool there : {false, true}) {
    const Side& s = panel.side(there);
    List& l = lists_[there];
    if (l.opened != s.opened) {
      l.opened = s.opened;
      l.on.assign(l.rows.size(), 0);
      l.at = l.from = kNone;
      l.fresh = true;
    }
    if (!s.loading) l.since = -1;
    else if (l.since < 0) l.since = now();
    if (l.seen == s.revision) continue;
    l.seen = s.revision;
    std::vector<Name> on;
    Name at, from;
    for (size_t i = 0; i < l.rows.size(); i++)
      if (l.on[i]) on.emplace_back(l.rows[i].way, l.rows[i].name);
    std::sort(on.begin(), on.end());
    if (l.at < l.rows.size()) at = {l.rows[l.at].way, l.rows[l.at].name};
    if (l.from < l.rows.size()) from = {l.rows[l.from].way, l.rows[l.from].name};
    l.rows = s.rows;
    l.on.assign(l.rows.size(), 0);
    l.at = l.from = kNone;
    for (size_t i = 0; i < l.rows.size(); i++) {
      const Name n(l.rows[i].way, l.rows[i].name);
      l.on[i] = std::binary_search(on.begin(), on.end(), n);
      if (n == at) l.at = i;
      if (n == from) l.from = i;
    }
    if (l.fresh && !s.old) {
      l.fresh = false;
      scrollTo(there, 0);
      for (size_t i = 0; i < l.rows.size(); i++)
        if (!s.came.empty() && l.rows[i].name == s.came) only(l, i), show(there, i);
    }
  }
}

/** Something is not as it was: what the panel says of it, what it asks, and the window with it. */
void FilesScreen::changed() {
  follow();
  if (const std::string s = panel.notice(); !s.empty()) say(s);
  if (auto d = panel.details(); d && over_ == Over::None) {
    details_ = std::move(*d);
    scrolls_[kDetails] = {};
    open(Over::Details);
  }
  askTaken();
  for (const bool there : {false, true}) {
    // (the panel leaves a search by itself: another folder was opened)
    const int id = ID_FIND_HERE + int(there);
    if (findAt_[there] == 0 && narrow(trimmed(boxText(id)).c_str()) != panel.side(there).search) setBox(id, widen(panel.side(there).search));
  }
  const Side& here = panel.side(false);
  if (!here.loading && here.gives && here.path != kept_) keepFolder(kept_ = here.path);
  if (const std::string t = "Fájlok – " + panel.side(true).computer; t != title_) rename(widen(title_ = t));
  if (panel.last() != newest_)
    for (size_t i = 0; i < panel.cards().size(); i++)
      if (panel.cards()[i].id == panel.last()) {
        newest_ = panel.last();
        if (i < cards_.size()) scrollTo(kCards, cards_[i].y - scrolls_[kCards].view.y + scrolls_[kCards].at); // (as far as it was drawn)
      }
  if (card_ != kNone && card_ >= panel.cards().size()) card_ = panel.cards().empty() ? kNone : panel.cards().size() - 1;
  redraw();
}

void FilesScreen::event(const Json& e) {
  panel.event(e);
  changed();
}

void FilesScreen::say(const std::string& text) {
  notice_ = text;
  noticeUntil_ = now() + kNoticeFor;
  redraw();
}

void FilesScreen::quiet() {
  notice_.clear();
  redraw();
}

void FilesScreen::tick() {
  const double t = now();
  for (const bool there : {false, true})
    if (findAt_[there] > 0 && t >= findAt_[there]) find(there);
  if (!notice_.empty() && t >= noticeUntil_) quiet();
}

/* ------------------------------------------------ what is asked over it */

bool FilesScreen::boxShown(int id) const {
  if (id == ID_FIND_HERE || id == ID_FIND_THERE) {
    const Side& s = panel.side(id == ID_FIND_THERE);
    return over_ == Over::None && (s.gives || s.takes);
  }
  if (id != ID_FILE_NAME) return false;
  const Question* q = panel.question();
  return over_ == Over::Folder || (over_ == Over::Taken && q && q->now());
}

void FilesScreen::open(Over what) {
  over_ = what;
  pressed = hover = ID_NONE;
  bar_ = -1, splitting_ = false;
  grabbed_.reset();
  if (focus != ID_NONE) focusBox(ID_NONE);
  redraw();
}

void FilesScreen::closeOver() {
  over_ = Over::None;
  asked_.clear();
  if (focus != ID_NONE) focusBox(ID_NONE);
  changed();
}

/** A name that is taken: asked when nothing else is, one after the other; gone when it is no question any more. */
void FilesScreen::askTaken() {
  const Question* q = panel.question();
  const std::string which = q ? q->id + "/" + std::to_string(q->at) : "";
  if (over_ == Over::Taken && which == asked_) return;
  if (over_ == Over::Taken) over_ = Over::None;
  if (over_ != Over::None || !q) return;
  asked_ = which;
  way_ = 0; // (both: nothing is lost with it)
  rest_ = false;
  setBox(ID_FILE_NAME, q->now() ? widen(q->now()->name) : L"");
  open(Over::Taken);
  if (!active) flash();
}

void FilesScreen::chooseWay(int way) {
  const Question* q = panel.question();
  if (over_ != Over::Taken || !q || way < 0 || size_t(way) >= q->options().size()) return;
  way_ = way;
  // (a name is for one file: the others cannot have the same)
  if (q->options()[size_t(way)].id == "name") {
    rest_ = false;
    if (focus != ID_FILE_NAME) focusBox(ID_FILE_NAME);
  } else if (focus != ID_NONE) {
    focusBox(ID_NONE);
  }
  redraw();
}

void FilesScreen::yes() {
  quiet();
  switch (over_) {
    case Over::Taken: {
      const Question* q = panel.question();
      if (!q) break;
      const auto ways = q->options();
      if (ways.empty()) panel.answer("both");
      else if (const std::string& w = ways[size_t(way_)].id; w == "name") {
        const std::string name = narrow(trimmed(boxText(ID_FILE_NAME)).c_str());
        if (name.empty()) return focusBox(ID_FILE_NAME);
        panel.answer("both", name);
      } else {
        panel.answer(w, "", rest_ && !q->forRest().empty());
      }
      return changed(); // (the next one, or what is wrong with that name)
    }
    case Over::Cancel: {
      const std::string id = cancel_;
      panel.press(id, "cancel");
      break;
    }
    case Over::Folder: {
      const std::string name = narrow(trimmed(boxText(ID_FILE_NAME)).c_str());
      if (name.empty()) return focusBox(ID_FILE_NAME);
      panel.makeFolder(folderThere_, name);
      if (!names::single(name)) return changed();
      break;
    }
    default: break;
  }
  closeOver();
}

void FilesScreen::no() {
  quiet();
  if (over_ == Over::Taken) {
    panel.later();
    return changed();
  }
  closeOver();
}

void FilesScreen::askCancel(const Card& card) {
  if (card.sure.empty()) return panel.press(card.id, "cancel");
  cancel_ = card.id, cancelTitle_ = card.title, cancelText_ = card.sure;
  open(Over::Cancel);
}

/* ------------------------------------------------ what a press does */

std::vector<size_t> FilesScreen::chosen(bool there) const {
  std::vector<size_t> all;
  const List& l = lists_[there];
  for (size_t i = 0; i < l.on.size(); i++)
    if (l.on[i]) all.push_back(i);
  return all;
}

void FilesScreen::click(int id) {
  quiet();
  if (id >= F_CARD && size_t(id - F_CARD) < cardDoes_.size()) {
    const auto [card, action] = cardDoes_[size_t(id - F_CARD)];
    return press(card, action);
  }
  if (id >= F_CRUMB && id < F_CRUMB + 2 * int(kCrumbs)) {
    const bool there = id - F_CRUMB >= int(kCrumbs);
    keysTo(there);
    panel.jump(there, size_t(id - F_CRUMB) % kCrumbs);
    return changed();
  }
  if (id >= F_WAY && id < F_WAY + 10) return chooseWay(id - F_WAY);
  if (id >= F_BY && id < F_BY + 6) {
    panel.order(id >= F_BY + 3, By((id - F_BY) % 3));
    return changed();
  }
  switch (id) {
    case F_YES: return yes();
    case F_NO: return no();
    case F_STOP: panel.giveUp(); return changed();
    case F_REST: rest_ = !rest_; return redraw();
    case F_FORGET: panel.forgetOver(); return changed();
    case F_NOTICE: return;
  }
  const bool there = id & 1;
  switch (id & ~1) {
    case F_UP: keysTo(there); panel.up(there); return changed();
    case F_REFRESH: panel.refresh(there); return changed();
    case F_NEW: return newFolder(there);
    case F_MORE: {
      const Rect r = controlRects[id];
      return sideMenu(there, r.x, r.bottom() + 3);
    }
    case F_COPY: panel.copy(!there, chosen(there)); return changed();
    case F_FIND: return focusBox(ID_FIND_HERE + int(there));
    case F_UNFIND:
      setBox(ID_FIND_HERE + int(there), L"");
      return find(there);
  }
}

void FilesScreen::press(const std::string& id, const std::string& action) {
  const Card* card = cardOf(panel, id);
  if (!card) return;
  if (action == "folder") openFolder(card->folder);
  else if (action == "cancel") askCancel(*card);
  else panel.press(id, action);
  changed();
}

void FilesScreen::keysTo(int list) {
  keys_ = list;
  if (focus != ID_NONE) focusBox(ID_NONE);
  if (list == kCards && card_ == kNone && !panel.cards().empty()) card_ = 0;
  redraw();
}

/** A folder is opened; a file never is: nothing of the other computer's is started here, and nothing of this one's by a slip. */
void FilesScreen::openRow(bool there, size_t row) {
  if (row >= lists_[there].rows.size() || !lists_[there].rows[row].opens()) return;
  panel.open(there, row);
  changed();
}

void FilesScreen::copyRows(bool there) {
  const std::vector<size_t> rows = chosen(there);
  if (panel.mark(there, rows)) copyFiles(there ? std::vector<std::string>() : paths(rows, true));
  changed();
}

bool FilesScreen::canPaste(bool intoThere) {
  if (!panel.side(intoThere).takes) return false;
  return copiedHere() || (intoThere && !copiedFiles().empty());
}

/** What was chosen in the other list, or – there – files copied in any program of this computer. */
void FilesScreen::paste(bool intoThere) {
  if (!(copiedHere() && panel.pasteMarked(intoThere))) {
    const std::vector<std::string> files = intoThere ? copiedFiles() : std::vector<std::string>();
    if (!files.empty()) panel.put(files);
    else say(intoThere ? "Nincs másolt fájl. Jelölj ki egyet ennek a gépnek az oldalán vagy a Fájlkezelőben, és másold (Ctrl+C)." : "Nincs másolt fájl a másik gépről. Jelölj ki egyet a másik oldalon, és másold (Ctrl+C).");
  }
  changed();
}

void FilesScreen::newFolder(bool there) {
  if (!panel.side(there).takes) {
    panel.makeFolder(there, "x"); // (it says why not)
    return changed();
  }
  folderThere_ = there;
  setBox(ID_FILE_NAME, L"Új mappa");
  open(Over::Folder);
  focusBox(ID_FILE_NAME);
}

/** What is in the box now, looked for at once. */
void FilesScreen::find(bool there) {
  findAt_[there] = 0;
  if (panel.side(there).gives || panel.side(there).takes) panel.search(there, narrow(trimmed(boxText(ID_FIND_HERE + int(there))).c_str()));
  changed();
}

std::vector<std::string> FilesScreen::paths(const std::vector<size_t>& rows, bool copied) const {
  std::vector<std::string> all;
  const Side& s = panel.side(false);
  for (const size_t i : rows) {
    if (i >= lists_[0].rows.size()) continue;
    const Row& r = lists_[0].rows[i];
    if (copied && !r.copies()) continue;
    std::string in = s.path;
    for (const std::string& w : r.way) in = Panel::join(in, w);
    all.push_back(r.kind == "v" ? r.id : Panel::join(in, r.name));
  }
  return all;
}

/* ---- the menus */

void FilesScreen::sideMenu(bool there, float x, float y) {
  const Side& s = panel.side(there);
  std::vector<MenuItem> items;
  std::vector<std::pair<std::wstring, std::string>> own;
  if (!there) {
    own = ownFolders();
    for (size_t i = 0; i < own.size(); i++) items.push_back({M_FOLDER + int(i), own[i].first, own[i].second == s.path});
    items.push_back({M_DRIVES, L"Meghajtók", s.path.empty()});
    items.push_back({});
    items.push_back({M_OTHER, L"Másik mappa…"});
    items.push_back({});
  }
  items.push_back({M_HIDDEN, L"Rejtett fájlok mutatása\tCtrl+H", s.hidden});
  const int id = menu(items, x, y);
  if (id >= M_FOLDER && size_t(id - M_FOLDER) < own.size()) {
    keysTo(kHere);
    panel.go(own[size_t(id - M_FOLDER)].second);
    return changed();
  }
  chosenIn(id, there);
}

void FilesScreen::rowMenu(bool there, bool row, float x, float y) {
  const std::vector<size_t> rows = chosen(there);
  const List& l = lists_[there];
  std::vector<MenuItem> items;
  if (row && !rows.empty()) {
    if (rows.size() == 1 && l.rows[rows[0]].opens()) items.push_back({M_OPEN, L"Megnyitás"});
    if (l.rows[rows[0]].kind != "p" && l.rows[rows[0]].kind != "v") {
      items.push_back({M_ACROSS, widen(Panel::copyLabel(!there)), false, panel.copies(!there, rows)});
      items.push_back({M_COPY, L"Másolás\tCtrl+C", false, panel.side(there).gives && !panel.side(there).old});
      if (!there) items.push_back({M_REVEAL, L"Megjelenítés a Fájlkezelőben"});
    }
    items.push_back({});
  }
  items.push_back({M_PASTE, L"Beillesztés ide\tCtrl+V", false, canPaste(there)});
  items.push_back({M_NEW, L"Új mappa…\tCtrl+Shift+N", false, panel.side(there).takes});
  items.push_back({M_REFRESH, L"Frissítés\tF5"});
  chosenIn(menu(items, x, y), there);
}

void FilesScreen::cardMenu(size_t card, float x, float y) {
  if (card >= panel.cards().size()) return;
  const Card c = panel.cards()[card]; // (what is on its way goes on while the menu is open)
  std::vector<MenuItem> items;
  for (size_t i = 0; i < c.actions.size(); i++) items.push_back({int(i) + 1, widen(c.actions[i].label)});
  const int id = menu(items, x, y);
  if (id > 0 && size_t(id) <= c.actions.size()) press(c.id, c.actions[size_t(id) - 1].id);
}

void FilesScreen::chosenIn(int id, bool there) {
  switch (id) {
    case M_OPEN:
      if (const std::vector<size_t> rows = chosen(there); rows.size() == 1) openRow(there, rows[0]);
      return;
    case M_ACROSS: panel.copy(!there, chosen(there)); return changed();
    case M_COPY: return copyRows(there);
    case M_REVEAL: return reveal(paths(chosen(false), false));
    case M_PASTE: return paste(there);
    case M_NEW: return newFolder(there);
    case M_REFRESH: panel.refresh(there); return changed();
    case M_DRIVES: keysTo(kHere); panel.go(""); return changed();
    case M_HIDDEN: panel.showHidden(there, !panel.side(there).hidden); return changed();
    case M_OTHER:
      if (const std::string path = pickFolder(panel.side(false).path); !path.empty()) {
        keysTo(kHere);
        panel.go(path);
      }
      return changed();
  }
}

/* ------------------------------------------------ which rows are chosen */

void FilesScreen::only(List& l, size_t row) {
  std::fill(l.on.begin(), l.on.end(), char(0));
  if (row < l.on.size()) l.on[row] = 1, l.at = l.from = row;
}

void FilesScreen::range(List& l, size_t from, size_t to, bool more) {
  if (!more) std::fill(l.on.begin(), l.on.end(), char(0));
  for (size_t i = std::min(from, to); i <= std::max(from, to) && i < l.on.size(); i++) l.on[i] = 1;
  l.from = from, l.at = to;
}

/** … by the keys. */
void FilesScreen::go(bool there, size_t row, Mods m) {
  List& l = lists_[there];
  if (l.rows.empty()) return;
  row = std::min(row, l.rows.size() - 1);
  if (m.shift) range(l, l.from != kNone ? l.from : l.at != kNone ? l.at : row, row, false);
  else if (m.ctrl) l.at = row;
  else only(l, row);
  show(there, row);
  redraw();
}

/** Scrolled so far that this row is seen. */
void FilesScreen::show(bool there, size_t row) {
  const Scroll& s = scrolls_[there];
  const float y = float(row) * kRow;
  if (y < s.target) scrollTo(there, y);
  else if (y + kRow > s.target + s.view.h) scrollTo(there, y + kRow - s.view.h);
}

/* ------------------------------------------------ scrolling */

void FilesScreen::scrollTo(int which, float at) {
  Scroll& s = scrolls_[which];
  if (which <= kThere) s.whole = float(lists_[which].rows.size()) * kRow; // (more may have come than was drawn)
  s.target = std::clamp(at, 0.0f, std::max(0.0f, s.whole - s.view.h));
}

/** Where it stands in this frame: the thing is so tall, and seen through there. */
void FilesScreen::scrollIn(int which, const Rect& view, float whole) {
  Scroll& s = scrolls_[which];
  s.view = view, s.whole = whole;
  s.target = std::clamp(s.target, 0.0f, std::max(0.0f, whole - view.h));
  const std::string name = ui::key("scroll", which);
  if (bar_ == which) anim.set(name, s.target); // (held: at once)
  s.at = std::clamp(anim.to(name, s.target, 90), 0.0f, std::max(0.0f, whole - view.h));
  s.track = {view.right() - 10, view.y + 2, 9, view.h - 4};
  s.thumb = {};
  if (whole <= view.h + 0.5f || view.h < 24) return;
  const float h = std::max(28.0f, s.track.h * view.h / whole);
  s.thumb = {s.track.x, s.track.y + (s.track.h - h) * s.at / (whole - view.h), s.track.w, h};
}

void FilesScreen::drawBar(int which) {
  const Scroll& s = scrolls_[which];
  if (s.thumb.h <= 0) return;
  const bool on = bar_ == which || (bar_ < 0 && s.track.contains(mx_, my_));
  const float k = A().to(ui::key("bar", which), on ? 1.0f : 0.0f, 120), w = 5 + 2 * k;
  C().fillRound({s.thumb.right() - w - 1, s.thumb.y, w, s.thumb.h}, w / 2, rgb(0xFFFFFF, 0.24f + 0.2f * k));
}

/** The places that were added since, only where they can be seen. */
void FilesScreen::clipPlaces(size_t from, const Rect& view) {
  auto cut = [&](Rect r) {
    const float x = std::max(r.x, view.x), y = std::max(r.y, view.y);
    return Rect{x, y, std::min(r.right(), view.right()) - x, std::min(r.bottom(), view.bottom()) - y};
  };
  for (size_t i = from; i < hits.size();) {
    const Rect r = cut(hits[i].r);
    if (const auto t = tipRects.find(hits[i].id); t != tipRects.end()) t->second = r;
    if (r.w > 2 && r.h > 2) hits[i++].r = r;
    else hits.erase(hits.begin() + long(i));
  }
}

/* ------------------------------------------------ the mouse */

int FilesScreen::listAt(float x, float y) const {
  for (const int side : {kHere, kThere})
    if (sides_[side].contains(x, y)) return side;
  return y >= split_ ? int(kCards) : -1;
}

size_t FilesScreen::rowAt(bool there, float x, float y) const {
  const Scroll& s = scrolls_[there];
  if (!s.view.contains(x, y)) return kNone;
  const size_t i = size_t(std::max(0.0f, (y - s.view.y + s.at) / kRow));
  return i < lists_[there].rows.size() ? i : kNone;
}

FilesScreen::Cursor FilesScreen::cursor() const {
  if (splitting_) return Cursor::Split;
  if (hover != ID_NONE) return Cursor::Hand;
  return !asking() && bar_ < 0 && my_ >= 0 && std::fabs(my_ - split_) <= 4 ? Cursor::Split : Cursor::Arrow;
}

void FilesScreen::down(float x, float y, Mods m, int clicks) {
  mx_ = px_ = x, my_ = py_ = y;
  grabbed_.reset();
  later_ = Later::None;
  redraw();
  for (const int which : {kHere, kThere, kCards, kDetails}) {
    if (asking() != (which == kDetails) || (which == kDetails && over_ != Over::Details)) continue;
    const Scroll& s = scrolls_[which];
    if (s.thumb.h <= 0 || !s.track.contains(x, y)) continue;
    if (s.thumb.contains(x, y)) bar_ = which, hold_ = y - s.thumb.y;
    else scrollTo(which, s.target + (y < s.thumb.y ? -s.view.h : s.view.h));
    return;
  }
  point(x, y);
  if (const int id = hitAt(x, y); id != ID_NONE || asking()) {
    pressed = id;
    return;
  }
  if (std::fabs(y - split_) <= 4) {
    splitting_ = true;
    return;
  }
  const int list = listAt(x, y);
  if (list < 0) return;
  quiet();
  if (list == kCards) {
    for (size_t i = 0; i < cards_.size(); i++)
      if (cards_[i].contains(x, y)) card_ = i;
    return keysTo(kCards);
  }
  keysTo(list);
  const bool there = list == kThere;
  List& l = lists_[there];
  const size_t row = rowAt(there, x, y);
  if (row == kNone) {
    if (!m.ctrl && !m.shift) std::fill(l.on.begin(), l.on.end(), char(0));
    return;
  }
  if (clicks > 1 && !m.ctrl && !m.shift) {
    only(l, row);
    return openRow(there, row);
  }
  if (m.shift) {
    range(l, l.from != kNone ? l.from : row, row, m.ctrl);
  } else if (l.on[row]) { // (one of the chosen ones: all of them may be dragged now, so what it does waits for the release)
    later_ = m.ctrl ? Later::Toggle : Later::Only;
    l.at = row;
  } else if (m.ctrl) {
    l.on[row] = 1;
    l.at = l.from = row;
  } else {
    only(l, row);
  }
  pressedRow_ = row;
  grabbed_ = there;
}

void FilesScreen::moved(float x, float y) {
  const int was = int(rowAt(false, mx_, my_)) ^ int(rowAt(true, mx_, my_)) << 1;
  const bool wasSplit = cursor() == Cursor::Split;
  mx_ = x, my_ = y;
  if (bar_ >= 0) {
    const Scroll& s = scrolls_[bar_];
    const float room = s.track.h - s.thumb.h;
    if (room > 0) scrollTo(bar_, (y - hold_ - s.track.y) / room * (s.whole - s.view.h));
    return redraw();
  }
  if (splitting_) {
    low_ = std::clamp(H_ - y, kLowLeast, std::max(kLowLeast, H_ - kUpLeast));
    return redraw();
  }
  if (grabbed_ && std::hypot(x - px_, y - py_) > 5) return startDrag();
  if (point(x, y) || was != (int(rowAt(false, x, y)) ^ int(rowAt(true, x, y)) << 1) || wasSplit != (cursor() == Cursor::Split)) redraw();
}

void FilesScreen::up(float x, float y) {
  const int was = std::exchange(pressed, ID_NONE);
  const Later later = std::exchange(later_, Later::None);
  const auto grabbed = std::exchange(grabbed_, std::nullopt);
  bar_ = -1;
  splitting_ = false;
  redraw();
  if (was != ID_NONE) {
    if (hitAt(x, y) == was) click(was);
    return;
  }
  if (!grabbed || later == Later::None || pressedRow_ >= lists_[*grabbed].on.size()) return;
  List& l = lists_[*grabbed];
  if (later == Later::Only) only(l, pressedRow_);
  else l.on[pressedRow_] = 0, l.at = l.from = pressedRow_;
}

void FilesScreen::left() {
  mx_ = my_ = -1;
  if (point(-1, -1)) redraw();
  redraw();
}

void FilesScreen::rightClick(float x, float y) {
  if (asking()) return;
  mx_ = x, my_ = y;
  const int list = listAt(x, y);
  if (list < 0) return;
  quiet();
  if (list == kCards) {
    for (size_t i = 0; i < cards_.size(); i++)
      if (cards_[i].contains(x, y)) {
        card_ = i;
        keysTo(kCards);
        return cardMenu(i, x, y);
      }
    return;
  }
  const bool there = list == kThere;
  if (!scrolls_[there].view.contains(x, y)) return;
  keysTo(list);
  List& l = lists_[there];
  const size_t row = rowAt(there, x, y);
  if (row == kNone) std::fill(l.on.begin(), l.on.end(), char(0));
  else if (!l.on[row]) only(l, row);
  rowMenu(there, row != kNone, x, y);
}

void FilesScreen::wheel(float x, float y, float notches) {
  const int which = asking() ? (over_ == Over::Details ? int(kDetails) : -1) : listAt(x, y);
  if (which < 0) return;
  scrollTo(which, scrolls_[which].target - notches * 3 * kRow);
  redraw();
}

/* ------------------------------------------------ the keys */

bool FilesScreen::key(int vk, Mods m) {
  if (asking()) {
    const Question* q = over_ == Over::Taken ? panel.question() : nullptr;
    const int ways = q ? int(q->options().size()) : 0;
    if (vk == VkReturn) yes();
    else if (vk == VkEscape) no();
    else if (vk == VkUp && ways) chooseWay(std::max(0, way_ - 1));
    else if (vk == VkDown && ways) chooseWay(std::min(ways - 1, way_ + 1));
    else if (vk == VkSpace && ways && !q->forRest().empty() && q->options()[size_t(way_)].id != "name") rest_ = !rest_, redraw();
    else if (vk == VkUp || vk == VkDown || vk == VkPageUp || vk == VkPageDown) {
      const float by = vk == VkUp || vk == VkDown ? kRow : scrolls_[kDetails].view.h;
      scrollTo(kDetails, scrolls_[kDetails].target + (vk == VkUp || vk == VkPageUp ? -by : by));
      redraw();
    }
    return true;
  }
  if (vk == VkTab && !m.ctrl && !m.alt) {
    quiet();
    keysTo((keys_ + (m.shift ? 2 : 1)) % 3);
    return true;
  }
  if (vk == VkEscape) {
    if (!notice_.empty()) return quiet(), true;
    if (keys_ == kCards || panel.side(keys_ == kThere).search.empty()) return false;
    setBox(ID_FIND_HERE + keys_, L"");
    find(keys_ == kThere);
    return true;
  }
  if (keys_ == kCards) {
    if (panel.cards().empty() || card_ == kNone) return false;
    const Card& c = panel.cards()[card_];
    if (vk == VkUp || vk == VkDown) {
      card_ = vk == VkUp ? card_ - (card_ > 0) : std::min(card_ + 1, panel.cards().size() - 1);
      if (card_ < cards_.size()) {
        const Rect &r = cards_[card_], &v = scrolls_[kCards].view;
        if (r.y < v.y) scrollTo(kCards, scrolls_[kCards].at - (v.y - r.y));
        else if (r.bottom() > v.bottom()) scrollTo(kCards, scrolls_[kCards].at + r.bottom() - v.bottom());
      }
      redraw();
      return true;
    }
    if (vk == VkReturn || vk == VkSpace || vk == VkApps || (vk == VkF10 && m.shift)) {
      const Rect r = card_ < cards_.size() ? cards_[card_] : Rect{kPad, split_, 0, 0};
      cardMenu(card_, r.x + 30, std::min(r.bottom(), H_ - 8));
      return true;
    }
    if (vk == VkDelete && c.over) return press(std::string(c.id), "forget"), true;
    return false;
  }
  const bool there = keys_ == kThere;
  List& l = lists_[there];
  const size_t page = size_t(std::max(1.0f, std::floor(scrolls_[there].view.h / kRow) - 1)), at = l.at == kNone ? 0 : l.at;
  if (m.ctrl && !m.alt) {
    switch (vk) {
      case 'A':
        std::fill(l.on.begin(), l.on.end(), char(1));
        redraw();
        return true;
      case 'C': return copyRows(there), true;
      case 'V': return quiet(), paste(there), true;
      case 'N':
        if (!m.shift) return false;
        return quiet(), newFolder(there), true;
      case 'F':
        if (boxShown(ID_FIND_HERE + int(there))) focusBox(ID_FIND_HERE + int(there));
        return true;
      case 'H': return chosenIn(M_HIDDEN, there), true;
      case VkSpace:
        if (l.at < l.on.size()) l.on[l.at] = !l.on[l.at], l.from = l.at;
        redraw();
        return true;
    }
  }
  switch (vk) {
    case VkUp:
      if (m.alt) return click(F_UP + int(there)), true;
      return go(there, l.at == kNone ? 0 : at - (at > 0), m), true;
    case VkDown: return go(there, l.at == kNone ? 0 : at + 1, m), true;
    case VkHome: return go(there, 0, m), true;
    case VkEnd: return go(there, l.rows.size(), m), true;
    case VkPageUp: return go(there, at - std::min(at, page), m), true;
    case VkPageDown: return go(there, at + page, m), true;
    case VkBack: return click(F_UP + int(there)), true;
    case VkF5: return click(F_REFRESH + int(there)), true;
    case VkReturn:
      quiet();
      if (l.at < l.on.size()) {
        only(l, l.at);
        openRow(there, l.at);
      }
      return true;
    case VkSpace:
      if (!word_.empty() && now() - wordAt_ < 1000) return false; // (a letter of the name that is being typed)
      if (l.at < l.on.size()) l.on[l.at] = 1, l.from = l.at;
      redraw();
      return true;
    case VkApps:
    case VkF10: {
      if (vk == VkF10 && !m.shift) return false;
      const Scroll& s = scrolls_[there];
      const bool row = l.at < l.on.size() && l.on[l.at];
      if (row) show(there, l.at);
      rowMenu(there, row, s.view.x + 30, row ? std::clamp(s.view.y + float(l.at + 1) * kRow - s.target, s.view.y, s.view.bottom()) : s.view.y + 8);
      return true;
    }
  }
  return false;
}

/** Letters: to the next name that begins so. */
void FilesScreen::typed(wchar_t c) {
  if (asking() || keys_ == kCards || c < 32 || c == 127) return;
  List& l = lists_[keys_];
  if (now() - wordAt_ > 1000) word_.clear();
  wordAt_ = now();
  if (c == L' ' && word_.empty()) return;
  word_ += names::folded(narrow(std::wstring(1, c).c_str()));
  const size_t n = l.rows.size(), first = l.at == kNone ? 0 : word_.size() > 1 ? l.at : l.at + 1;
  for (size_t k = 0; k < n; k++) {
    const size_t i = (first + k) % n;
    if (names::folded(l.rows[i].name).compare(0, word_.size(), word_) == 0) return go(keys_ == kThere, i, {});
  }
}

bool FilesScreen::boxKey(int id, int vk, Mods m) {
  if (id == ID_FILE_NAME) {
    if (vk == VkReturn) return yes(), true;
    if (vk == VkEscape) return no(), true;
    if ((vk == VkUp || vk == VkDown) && over_ == Over::Taken) return key(vk, m);
    return false;
  }
  const bool there = id == ID_FIND_THERE;
  if (vk == VkReturn) return find(there), true;
  if (vk == VkEscape) {
    setBox(id, L"");
    find(there);
    keysTo(there);
    return true;
  }
  if (vk == VkDown || vk == VkTab) {
    keysTo(there);
    if (List& l = lists_[there]; vk == VkDown && l.at == kNone) go(there, 0, {});
    return true;
  }
  return false;
}

void FilesScreen::boxChanged(int id) {
  if (id == ID_FIND_HERE || id == ID_FIND_THERE) findAt_[id == ID_FIND_THERE] = now() + kFindAfter;
  redraw();
}

void FilesScreen::boxFocused(int id) {
  focus = id;
  if (id == ID_FIND_HERE || id == ID_FIND_THERE) keys_ = id == ID_FIND_THERE;
  if (const Question* q = panel.question(); id == ID_FILE_NAME && over_ == Over::Taken && q) // (typed there: the new one gets that name)
    for (size_t i = 0; i < q->options().size(); i++)
      if (q->options()[i].id == "name") way_ = int(i), rest_ = false;
  redraw();
}

/* ------------------------------------------------ files dragged */

void FilesScreen::startDrag() {
  const bool there = *std::exchange(grabbed_, std::nullopt);
  later_ = Later::None;
  const std::vector<size_t> rows = chosen(there);
  const Side& s = panel.side(there);
  if (!s.gives || s.old || std::none_of(rows.begin(), rows.end(), [&](size_t i) { return lists_[there].rows[i].copies(); })) return;
  dragged_ = there;
  drag(there ? std::vector<std::string>() : paths(rows, true));
  dragged_.reset();
  dragGone();
}

/** Whether what is dragged can be let go here: this window's rows on the other side, files from anywhere on the other
 *  computer's. (Within one computer its own file manager copies.) */
bool FilesScreen::takes(float x, float y, bool files) {
  mx_ = x, my_ = y;
  const int list = asking() ? -1 : listAt(x, y);
  bool ok = false;
  if (list == kHere || list == kThere) {
    const bool there = list == kThere;
    ok = dragged_ ? *dragged_ != there && panel.cannot(there).empty() : files && there && panel.side(true).takes;
  }
  if (const int aim = ok ? list : -1; aim != aim_) aim_ = aim, redraw();
  return ok;
}

void FilesScreen::dropped(float x, float y, const std::vector<std::string>& paths) {
  const bool ok = takes(x, y, !paths.empty());
  const auto from = dragged_;
  aim_ = -1;
  if (!ok) return redraw();
  quiet();
  if (from) panel.copy(!*from, chosen(*from));
  else panel.put(paths);
  changed();
}

void FilesScreen::dragGone() {
  aim_ = -1;
  redraw();
}

/* ------------------------------------------------ drawn */

/** The text as it fits: what is too long loses its middle (the beginning tells it apart, the end says what it is). */
std::wstring FilesScreen::fitted(const std::wstring& s, float room, float size, int weight) {
  Canvas& c = C();
  if (s.size() < 3 || c.measure(s, size, weight) <= room) return s;
  const auto k = std::make_pair(s, int(room * 2) * 64 + int(size * 2));
  if (const auto it = fitted_.find(k); it != fitted_.end()) return it->second;
  const size_t point = s.rfind(L'.'), ext = point == std::wstring::npos || s.size() - point > 8 ? 0 : s.size() - point;
  auto with = [&](size_t n) { // n of its letters
    size_t tail = std::min(n - 1, std::max(n / 2, ext)), head = n - tail;
    if constexpr (sizeof(wchar_t) == 2) { // (a letter of two halves stays whole)
      if (head && (s[head - 1] & 0xFC00) == 0xD800) head--;
      if (tail && (s[s.size() - tail] & 0xFC00) == 0xDC00) tail--;
    }
    return s.substr(0, head) + L"…" + s.substr(s.size() - tail);
  };
  size_t least = 1, most = s.size() - 1;
  while (least < most) {
    const size_t n = (least + most + 1) / 2;
    if (c.measure(with(n), size, weight) <= room) least = n;
    else most = n - 1;
  }
  if (fitted_.size() > 4000) fitted_.clear();
  return fitted_[k] = with(least);
}

/** Text in so many lines as it takes; returns how tall it is. */
float FilesScreen::words(const std::wstring& s, float x, float y, float w, float size, int weight, const Color& c) {
  float h = 0;
  C().measure(s, size, weight, w, &h);
  h = std::ceil(h);
  if (!measuring) C().text(s, {x, y, w, h + 2}, size, weight, c, Left, false, true);
  return h;
}

/** A small button with an icon only. */
void FilesScreen::tool(int id, float x, float y, Icon icon, const wchar_t* says, bool enabled) {
  const Rect r{x, y, kTool, kTool};
  controlRects[id] = r;
  button(id, r, L"", Style::Ghost, true, icon, enabled);
  tip(id, r, says);
}

void FilesScreen::draw(float W, float H) {
  const On on(*this);
  follow();
  W_ = W, H_ = H;
  clearPlaces();
  fieldRects.clear();
  Canvas& c = C();
  if (const float wide = c.measure(L"Nagyon hosszú fájlnév (2).tar.gz", 13, Regular); wide != letters_) letters_ = wide, fitted_.clear(); // (another display)
  c.verticalGradient({0, 0, W, H}, cWin1, cWin2);
  const float low = std::clamp(low_, kLowLeast, std::max(kLowLeast, H - kUpLeast));
  split_ = H - low;
  const float half = std::floor((W - 3 * kPad) / 2);
  foot_ = std::max(footOf(false, half), footOf(true, half));
  for (const bool there : {false, true}) {
    sides_[there] = {kPad + float(there) * (half + kPad), 12, half, split_ - 12 - 10};
    drawSide(there, sides_[there]);
  }
  const bool held = splitting_ || (!asking() && my_ >= 0 && cursor() == Cursor::Split);
  c.fillRect({0, split_, W, 1}, rgb(0xFFFFFF, 0.1f + 0.3f * A().to("split", held ? 1.0f : 0.0f, 120)));
  drawCards({kPad, split_ + 1, W - 2 * kPad, H - split_ - 1});
  if (!asking()) drawNotice(W);
  drawOver(W, H); // (… and says it itself)
  drawTip(W, H);
}

float FilesScreen::footOf(bool there, float w) {
  float h = 0;
  C().measure(widen(panel.target(!there)), 11, Regular, w - 4, &h);
  return kFoot + 5 + std::clamp(std::ceil(h), 15.0f, 45.0f);
}

/** One computer's side: whose it is, where one is in it, what is there, and the button that copies it to the other. */
void FilesScreen::drawSide(bool there, const Rect& r) {
  Canvas& c = C();
  const Side& s = panel.side(there);
  float y = r.y;
  c.icon(there ? Icon::Monitor : Icon::Laptop, r.x + 10, y + kHead / 2, 17, there ? cRemote : cOk, 1.7f);
  const std::wstring free = widen(s.free), whole = widen(s.computer);
  const float freeW = free.empty() ? 0 : std::ceil(c.measure(free, 12, Regular)) + 14;
  const Rect at{r.x + 28, y, r.w - 28 - freeW, kHead};
  const std::wstring name = fitted(whole, at.w, 15, Semibold);
  c.text(name, {at.x, at.y, at.w + 1, at.h}, 15, Semibold, cText);
  if (name != whole) tip(F_WHOSE + int(there), at, whole);
  if (freeW > 0) c.text(free, {r.right() - freeW, y, freeW, kHead}, 12, Regular, cMuted, Right);
  y += kHead + 6;

  const float tools = r.right() - 3 * kTool - 4;
  tool(F_UP + int(there), r.x, y, Icon::Up, L"Egy mappával feljebb (Backspace)", panel.canGoUp(there) || !s.search.empty());
  drawWay(there, {r.x + kTool + 8, y, tools - 8 - (r.x + kTool + 8), kTool});
  tool(F_REFRESH + int(there), tools, y, Icon::Refresh, L"Frissítés (F5)", true);
  tool(F_NEW + int(there), tools + kTool + 2, y, Icon::NewFolder, L"Új mappa… (Ctrl+Shift+N)", s.takes);
  tool(F_MORE + int(there), tools + 2 * kTool + 4, y, Icon::More, there ? L"További lehetőségek" : L"Más mappák, további lehetőségek", true);
  y += kTool + 6;
  drawFind(there, {r.x, y, r.w, 28});
  y += 28 + 8;
  drawRows(there, {r.x, y, r.w, r.bottom() - foot_ - 8 - y});

  // what is chosen, and where it would go
  y = r.bottom() - foot_;
  const std::vector<size_t> rows = chosen(there);
  const std::wstring label = widen(Panel::copyLabel(!there));
  const bool can = panel.copies(!there, rows);
  const float bw = buttonWidth(label) + 20;
  button(F_COPY + int(there), {r.right() - bw, y + 1, bw, 30}, label, can ? Style::Primary : Style::Secondary, true, there ? Icon::ToLeft : Icon::ToRight, can);
  std::wstring count = widen(panel.counted(there, rows));
  if (s.searching) count += count.empty() ? L"Keresés…" : L" · keresés…";
  const float cw = r.w - bw - 14;
  float ch = 0;
  c.measure(count, 12, Regular, cw, &ch);
  if (ch > kFoot + 2) count = fitted(count, cw * 1.7f, 12, Regular);
  c.text(count, {r.x + 2, y, cw, kFoot}, 12, Regular, cMuted, Left, true, true);
  y += kFoot + 5;
  const std::wstring target = widen(panel.target(!there));
  c.text(target, {r.x + 2, y, r.w - 4, r.bottom() - y + 1}, 11, Regular, panel.cannot(!there).empty() ? cFaint : cWarn, Left, false, true);
}

/** The way to the folder that is open: each part leads back there; the first ones step aside where there is no room. */
void FilesScreen::drawWay(bool there, const Rect& r) {
  Canvas& c = C();
  const Side& s = panel.side(there);
  const size_t n = s.crumbs.size();
  if (!n || r.w < 30) return;
  constexpr float kArrow = 16, kDots = 20;
  std::vector<std::wstring> names;
  std::vector<float> wide;
  for (size_t i = 0; i < n; i++) {
    names.push_back(widen(s.crumbs[i]));
    if (i + 1 < n) names[i] = fitted(names[i], r.w * 0.45f, 13, Regular);
    wide.push_back(std::ceil(c.measure(names[i], 13, i + 1 < n ? Regular : Semibold)) + 1);
  }
  size_t first = n - 1;
  float used = std::min(wide[first], r.w);
  while (first > 0 && used + wide[first - 1] + kArrow + (first > 1 ? kDots + kArrow : 0) <= r.w) used += wide[--first] + kArrow;
  float x = r.x;
  auto part = [&](size_t i, const std::wstring& text, float w) {
    const int id = F_CRUMB + int(there) * int(kCrumbs) + int(i);
    const Rect at{x - 4, r.y + 2, w + 8, r.h - 4};
    if (i < kCrumbs) hit(id, at);
    const float k = A().to(ui::key("h", id), hover == id ? 1.0f : 0.0f, 120);
    if (k > 0.01f) c.fillRound(at, 6, rgb(0xFFFFFF, 0.1f * k));
    c.text(text, {x, r.y, w + 1, r.h}, 13, Regular, mix(cMuted, cText, k));
    x += w;
    chevron(x + kArrow / 2, r.cy() + 0.5f, cFaint);
    x += kArrow;
    return id;
  };
  if (first > 0) {
    if (r.right() - x > kDots + kArrow + 40) {
      std::wstring all;
      for (size_t i = 0; i < first; i++) all += (i ? L" › " : L"") + widen(s.crumbs[i]);
      const Rect at{x - 4, r.y + 2, kDots + 8, r.h - 4};
      tip(part(first - 1, L"…", kDots - 6), at, all);
    }
  }
  for (size_t i = first; i + 1 < n; i++) part(i, names[i], wide[i]);
  const Rect last{x, r.y, r.right() - x, r.h};
  c.text(fitted(names[n - 1], last.w, 13, Semibold), {last.x, last.y, last.w + 1, last.h}, 13, Semibold, cText);
  tip(F_PATH + int(there), last, widen(s.path));
}

void FilesScreen::drawFind(bool there, const Rect& r) {
  Canvas& c = C();
  const Side& s = panel.side(there);
  const int id = ID_FIND_HERE + int(there);
  const bool can = s.gives || s.takes;
  const std::wstring text = boxText(id);
  if (!can) c.pushAlpha(0.45f);
  const float f = A().to(ui::key("f", id), focus == id && can ? 1.0f : 0.0f, 150);
  if (f > 0.01f) c.strokeRound({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, r.h / 2 + 2, withAlpha(cAccent, 0.6f * f), 2);
  c.fillRound(r, r.h / 2, cField);
  c.strokeRound(r, r.h / 2, rgb(0xFFFFFF, 0.14f), 1);
  c.icon(Icon::Search, r.x + 15, r.cy(), 14, cMuted, 1.7f);
  const bool clear = can && !text.empty();
  const Rect in{r.x + 28, r.y, r.w - 28 - (clear ? 30.0f : 12.0f), r.h};
  if (boxShown(id)) fieldRects[id] = in; // (the window's text box is there)
  else c.text(text.empty() ? fitted(cues[id], in.w, 13, Regular) : text, in, 13, Regular, text.empty() ? cFaint : cText);
  if (can) hit(F_FIND + int(there), {r.x, r.y, in.x - r.x, r.h}); // (beside the box itself)
  if (clear) {
    const Rect x{r.right() - 28, r.y, 28, r.h};
    hit(F_UNFIND + int(there), x);
    c.icon(Icon::Close, x.cx() - 1, x.cy(), 12, hover == F_UNFIND + int(there) ? cText : cMuted, 1.8f);
    tip(F_UNFIND + int(there), x, L"A keresés törlése (Esc)");
  }
  if (!can) c.popAlpha();
}

void FilesScreen::drawKind(const Row& r, float cx, float cy) {
  Canvas& c = C();
  if (r.opens() && r.kind != "v") {
    // a folder: filled, so that it is told from a sheet at a glance
    c.fillRound({cx - 8, cy - 6.5f, 7.5f, 5}, 1.6f, mix(cFolder, rgb(0x000000), 0.18f));
    c.fillRound({cx - 8, cy - 4.5f, 16, 11}, 2, cFolder);
    if (r.kind == "p") c.icon(Icon::Check, cx, cy + 1, 9, rgb(0x2A2206), 2.2f); // (one that the owner allowed)
    return;
  }
  const Icon i = r.kind == "v" ? Icon::Drive : r.kind == "l" ? Icon::Link : Icon::File;
  c.icon(i, cx, cy, 17, r.kind == "v" ? cText : cMuted, 1.5f);
}

void FilesScreen::drawRows(bool there, const Rect& r) {
  Canvas& c = C();
  const Side& s = panel.side(there);
  List& l = lists_[there];
  const bool keys = keys_ == int(there) && active && focus == ID_NONE && !asking();
  c.fillRound(r, 10, rgb(0x000000, 0.2f));
  const float right = r.right() - 14; // (the scroll bar is beside the columns)
  const bool drives = !l.rows.empty() && (l.rows[0].kind == "v" || l.rows[0].kind == "p"); // (or folders allowed: with the room in them)
  const bool dates = r.w >= 400 && !drives;
  const float sizeRight = dates ? right - kDateW : right, nameRight = sizeRight - (drives ? kFreeW : kSizeW);

  // the columns' names: pressed, they order the rows
  const Rect heads[3] = {{r.x + 1, r.y, nameRight - r.x - 1, kNames}, {nameRight, r.y, sizeRight - nameRight, kNames}, {sizeRight, r.y, right - sizeRight, kNames}};
  const wchar_t* const kHeads[3] = {L"Név", drives ? L"Szabad hely" : L"Méret", L"Módosítva"};
  for (int i = 0; i < (dates ? 3 : 2); i++) {
    const int id = F_BY + int(there) * 3 + i;
    const Rect& h = heads[i];
    hit(id, h);
    const bool by = int(s.by) == i;
    const float k = A().to(ui::key("h", id), hover == id ? 1.0f : 0.0f, 120), w = std::ceil(c.measure(kHeads[i], 11, Semibold));
    const float x = i ? h.right() - w - 4 : h.x + 9;
    c.text(kHeads[i], {x, h.y, w + 1, h.h}, 11, Semibold, by ? cText : mix(cMuted, cText, k));
    if (by) {
      const float ax = i ? x - 9 : x + w + 9, ay = h.cy(), d = s.down ? 1.0f : -1.0f;
      c.line(ax - 3, ay - 1.5f * d, ax, ay + 1.5f * d, cText, 1.4f);
      c.line(ax, ay + 1.5f * d, ax + 3, ay - 1.5f * d, cText, 1.4f);
    }
  }
  c.fillRect({r.x + 1, r.y + kNames, r.w - 2, 1}, rgb(0xFFFFFF, 0.08f));

  const Rect view{r.x + 1, r.y + kNames + 1, r.w - 2, r.h - kNames - 2};
  scrollIn(there, view, float(l.rows.size()) * kRow);
  const Scroll& roll = scrolls_[there];
  // waited for: at first nothing is said of it (most are there at once)
  const bool slow = l.since >= 0 && A().now() - l.since > kSlow;
  if (l.since >= 0) A().keepGoing();
  const float dim = A().to(ui::key("dim", there), s.old && slow ? 0.35f : 1.0f, 120);
  c.pushClip(view);
  c.pushAlpha(dim);
  for (size_t i = size_t(roll.at / kRow); i < l.rows.size(); i++) {
    const Rect line{view.x + 4, view.y + float(i) * kRow - roll.at, right - view.x - 2, kRow};
    if (line.y >= view.bottom()) break;
    const Row& row = l.rows[i];
    if (l.on[i]) c.fillRound(line.inset(0, 1), 5, rgb(0xFFFFFF, keys ? 0.26f : 0.13f));
    else if (!asking() && !dragged_ && line.contains(mx_, my_) && view.contains(mx_, my_)) c.fillRound(line.inset(0, 1), 5, rgb(0xFFFFFF, 0.05f));
    if (keys && i == l.at) c.strokeRound(line.inset(0, 1), 5, rgb(0xFFFFFF, 0.38f), 1);
    const bool faint = row.hidden || row.kind == "l" || row.kind == "o";
    if (faint) c.pushAlpha(0.55f);
    drawKind(row, line.x + 14, line.cy());
    const float x = line.x + 30, room = nameRight - 6 - x;
    const std::wstring name = widen(row.name), note = widen(row.note);
    const float nameW = c.measure(name, 13, Regular), noteW = note.empty() ? 0 : c.measure(note, 11, Regular) + 1;
    // (where both cannot be whole: the name keeps more than half)
    const float noteRoom = note.empty() ? 0 : std::min(noteW, std::max(room - 10 - nameW, room * 0.42f)), nameRoom = room - (note.empty() ? 0 : noteRoom + 10);
    const std::wstring shown = fitted(name, nameRoom, 13, Regular), beside = note.empty() ? L"" : fitted(note, noteRoom, 11, Regular);
    c.text(shown, {x, line.y, nameRoom + 1, kRow}, 13, Regular, cText);
    if (!note.empty()) c.text(beside, {x + std::min(nameW, nameRoom) + 10, line.y + 1, noteRoom + 1, kRow}, 11, Regular, cMuted);
    if (shown != name || beside != note) {
      const float top = std::max(line.y, view.y);
      tip(F_ROW + int(there) * int(kRows) + int(i), {x, top, room, std::min(line.bottom(), view.bottom()) - top}, note.empty() ? name : name + L"\n" + note);
    }
    if (!row.size.empty()) c.text(widen(row.size), {nameRight, line.y, sizeRight - nameRight - 4, kRow}, 12, Regular, cMuted, Right);
    if (dates && !row.date.empty()) c.text(widen(row.date), {sizeRight, line.y, right - sizeRight - 4, kRow}, 12, Regular, cMuted, Right);
    if (faint) c.popAlpha();
  }
  c.popAlpha();
  if ((l.rows.empty() || s.old) && s.loading && slow) {
    spinner(view.cx(), view.cy() - 12, 11, cMuted);
    c.text(s.searching ? L"Keresés…" : L"Betöltés…", {view.x, view.cy() + 6, view.w, 20}, 12, Regular, cMuted, Center);
  } else if (l.rows.empty() && !s.loading && !s.empty.empty()) {
    const std::wstring why = widen(s.empty);
    const float w = std::min(view.w - 40, 340.0f);
    float h = 0;
    c.measure(why, 12.5f, Regular, w, &h);
    c.text(why, {view.cx() - w / 2, view.cy() - h / 2, w, h + 2}, 12.5f, Regular, cMuted, Center, false, true);
  }
  c.popClip();
  drawBar(there);
  c.strokeRound(r, 10, rgb(0xFFFFFF, keys ? 0.32f : 0.1f), 1);
  if (aim_ == int(there)) {
    c.fillRound(r, 10, rgb(0xFFFFFF, 0.06f));
    c.strokeRound(r, 10, cAccent, 2);
    const std::wstring to = fitted(L"Ide másolja: " + widen(panel.where(there)), r.w - 60, 13, Semibold);
    const float w = c.measure(to, 13, Semibold) + 28;
    const Rect say{r.cx() - w / 2, r.bottom() - 44, w, 30};
    c.shadow(say, 15, 0.8f);
    c.fillRound(say, 15, cAccent);
    c.text(to, {say.x + 14, say.y, w - 27, say.h}, 13, Semibold, cOnAccent);
  }
}

/* ---- what is on its way */

int FilesScreen::cardId(const std::string& id, const std::string& action) {
  const auto [it, added] = cardIds_.insert({{id, action}, F_CARD + int(cardDoes_.size())});
  if (added) cardDoes_.emplace_back(id, action);
  return it->second;
}

float FilesScreen::drawCard(const Card& card, float x, float y, float w, bool keys) {
  Canvas& c = C();
  const float in = w - 44, left = x + 30;
  const std::wstring line = widen(card.line);
  std::vector<std::pair<std::wstring, float>> labels;
  float bw = -6;
  for (const panel::Action& a : card.actions) {
    labels.emplace_back(widen(a.label), buttonWidth(widen(a.label)) - 8);
    bw += labels.back().second + 6;
  }
  // the buttons beside the line, or under it where it would be squeezed
  const bool under = in - bw - 14 < 250;
  const float room = under ? in : in - bw - 14;
  float lineH = 0;
  c.measure(line, 12, Regular, room, &lineH);
  lineH = std::ceil(lineH);
  const float bar = card.part >= 0 ? 12.0f : 0.0f, below = under ? lineH + 7 + 24 : std::max(lineH, 24.0f);
  const float h = 10 + 18 + 1 + 15 + bar + 6 + below + 10;
  if (measuring) return h;

  const Rect r{x, y, w, h};
  c.fillRound(r, 10, rgb(0xFFFFFF, 0.065f));
  c.strokeRound(r, 10, rgb(0xFFFFFF, keys ? 0.4f : 0.1f), 1);
  dot(x + 17, y + 10 + 9, toneColor(card.tone), 4);
  const std::wstring percent = widen(card.percent), title = widen(card.title), route = widen(card.route);
  const float pw = percent.empty() ? 0 : std::ceil(c.measure(percent, 13, Semibold)) + 12;
  y += 10;
  const std::wstring shown = fitted(title, in - pw, 13, Semibold), way = fitted(route, in, 11, Regular);
  c.text(shown, {left, y, in - pw + 1, 18}, 13, Semibold, cText);
  if (pw > 0) c.text(percent, {left + in - pw, y, pw, 18}, 13, Semibold, cText, Right);
  c.text(way, {left, y + 19, in + 1, 15}, 11, Regular, cMuted);
  if (shown != title || way != route) tip(cardId(card.id, ""), {left, y, in - pw, 34}, title + L"\n" + route);
  y += 34;
  if (bar > 0) {
    const Rect track{left, y + 6, in, 5};
    c.fillRound(track, 2.5f, rgb(0xFFFFFF, 0.13f));
    const float k = A().to("part" + card.id, float(card.part), 250);
    if (k > 0.001f) c.fillRound({track.x, track.y, std::max(5.0f, track.w * std::clamp(k, 0.0f, 1.0f)), track.h}, 2.5f, card.tone == panel::Tone::Warn ? cYellow : card.tone == panel::Tone::On ? cOk : cAccent);
    y += bar;
  }
  y += 6;
  c.text(line, {left, under || lineH > 24 ? y : y + (24 - lineH) / 2, room, lineH + 2}, 12, Regular, card.tone == panel::Tone::Warn ? cWarn : cMuted, Left, false, true);
  float bx = under ? left : r.right() - 14 - bw;
  if (under) y += lineH + 7;
  for (size_t i = 0; i < labels.size(); i++) {
    const std::string& does = card.actions[i].id;
    button(cardId(card.id, does), {bx, y, labels[i].second, 24}, labels[i].first, does == "choose" || does == "go" ? Style::Primary : Style::Secondary);
    bx += labels[i].second + 6;
  }
  return h;
}

void FilesScreen::drawCards(const Rect& r) {
  Canvas& c = C();
  const std::vector<Card>& all = panel.cards();
  float x = r.x + 2;
  const float w = std::ceil(c.measure(L"Átvitelek", 14, Bold)) + 1;
  c.text(L"Átvitelek", {x, r.y, w, kCardsHead}, 14, Bold, cText);
  x += w + 12;
  if (const std::wstring s = widen(panel.summary()); !s.empty()) c.text(s, {x, r.y + 1, 300, kCardsHead}, 12, Regular, cMuted);
  if (panel.anyOver()) {
    const std::wstring label = L"Befejezettek eltávolítása";
    const Rect b{r.right() - buttonWidth(label) + 8, r.y + 7, buttonWidth(label) - 8, 24};
    button(F_FORGET, b, label, Style::Secondary);
    tip(F_FORGET, b, L"Csak a listáról: a fájlok megmaradnak");
  }
  const Rect view{r.x, r.y + kCardsHead, r.w, r.h - kCardsHead - 6};
  cards_.assign(all.size(), {});
  if (all.empty()) {
    scrolls_[kCards] = {};
    const std::wstring none = L"Még nem másoltál semmit. Jelölj ki fájlokat vagy mappákat az egyik oldalon, és másold át a gombbal, húzással, vagy Ctrl+C és Ctrl+V billentyűkkel.";
    const float nw = std::min(560.0f, view.w - 40);
    float h = 0;
    c.measure(none, 12, Regular, nw, &h);
    c.text(none, {view.cx() - nw / 2, view.y + (view.h - 16 - h) / 2, nw, h + 2}, 12, Regular, cMuted, Center, false, true);
    return;
  }
  const float cw = view.w - 14;
  std::vector<float> tall;
  float whole = 0;
  measuring = true;
  for (const Card& card : all) tall.push_back(drawCard(card, 0, 0, cw, false)), whole += tall.back() + 8;
  measuring = false;
  scrollIn(kCards, view, whole);
  c.pushClip(view);
  const size_t places = hits.size();
  float y = view.y - scrolls_[kCards].at;
  for (size_t i = 0; i < all.size(); i++) {
    cards_[i] = {view.x, y, cw, tall[i]};
    if (y < view.bottom() && y + tall[i] > view.y) drawCard(all[i], view.x, y, cw, keys_ == kCards && active && focus == ID_NONE && !asking() && card_ == i);
    y += tall[i] + 8;
  }
  c.popClip();
  clipPlaces(places, view);
  drawBar(kCards);
}

/** What was pressed and could not be done, or what to do next: said here, for a while. */
void FilesScreen::drawNotice(float W) {
  const float k = A().to("notice", notice_.empty() ? 0.0f : 1.0f, 140);
  if (notice_.empty() || k < 0.01f) return;
  Canvas& c = C();
  const std::wstring s = widen(notice_);
  const float most = std::min(620.0f, W - 80), w = std::min(most, c.measure(s, 13, Semibold) + 1);
  float h = 0;
  c.measure(s, 13, Semibold, w, &h);
  h = std::ceil(h);
  const Rect r{std::floor((W - w - 50) / 2), std::floor(sides_[0].bottom() - foot_ - h - 18 - 12 + (1 - k) * 8), w + 50, h + 18}; // (over the ends of the lists)
  c.pushAlpha(k);
  c.shadow(r, 14, 1.1f);
  c.fillRound(r, 14, rgb(0x3A3A40));
  c.strokeRound(r, 14, rgb(0xFFFFFF, 0.16f), 1);
  c.icon(Icon::Info, r.x + 20, r.cy(), 17, cWarn, 1.8f);
  c.text(s, {r.x + 36, r.y + 9, w, h + 2}, 13, Semibold, cText, Left, false, true);
  c.popAlpha();
  hit(F_NOTICE, r);
}

/* ---- the questions */

void FilesScreen::drawOver(float W, float H) {
  const float k = A().to("over", over_ != Over::None ? 1.0f : 0.0f, 150);
  if (over_ == Over::None) return;
  Canvas& c = C();
  clearPlaces(); // (only it answers)
  c.fillRect({0, 0, W, H}, rgb(0x000000, 0.5f * k));
  const float w = std::min(over_ == Over::Details ? 580.0f : over_ == Over::Taken ? 480.0f : 380.0f, W - 40), in = w - 48;
  measuring = true;
  const float h = std::ceil(over(0, 0, in)) + 24 + 22;
  measuring = false;
  const Rect r{std::floor((W - w) / 2), std::max(8.0f, std::floor((H - h) / 2)), w, h};
  c.pushAlpha(k);
  c.shadow(r, 14, 1.4f);
  c.fillRound(r, 14, rgb(0x2E2E33));
  c.strokeRound(r, 14, rgb(0xFFFFFF, 0.12f), 1);
  over(r.x + 24, r.y + 24, in);
  c.popAlpha();
}

float FilesScreen::over(float x, float y, float w) {
  const float top = y;
  switch (over_) {
    case Over::Taken: return overTaken(x, y, w);
    case Over::Details: return overDetails(x, y, w);
    case Over::Cancel:
      y += words(L"Megszakítod ezt az átvitelt?", x, y, w, 15, Semibold, cText) + 8;
      y += words(fitted(widen(cancelTitle_), w, 13, Semibold), x, y, w, 13, Semibold, cText) + 4;
      y += words(widen(cancelText_), x, y, w, 13, Regular, cMuted) + 22;
      return y + buttons(x, y, w, L"Megszakítás", Style::Danger, L"Mégse") - top;
    case Over::Folder: {
      y += words(L"Új mappa", x, y, w, 15, Semibold, cText) + 8;
      y += words(L"Itt: " + widen(panel.where(folderThere_)), x, y, w, 13, Regular, cMuted) + 14;
      field(ID_FILE_NAME, {x, y, w, 28});
      y += 28;
      if (!notice_.empty()) y += 7 + words(widen(notice_), x, y + 7, w, 12, Semibold, cWarn);
      y += 22;
      return y + buttons(x, y, w, L"Létrehozás", Style::Primary, L"Mégse") - top;
    }
    default: return 0;
  }
}

float FilesScreen::overTaken(float x, float y, float w) {
  Canvas& c = C();
  const Question* q = panel.question();
  if (!q) return 0;
  const float top = y;
  y += words(widen(q->heading()), x, y, w, 15, Semibold, cText) + 8;
  y += words(widen(q->body()), x, y, w, 12.5f, Regular, cMuted) + 16;
  const auto ways = q->options();
  for (size_t i = 0; i < ways.size(); i++) {
    const int id = F_WAY + int(i);
    const float start = y;
    if (!measuring) {
      const float k = A().to(ui::key("r", id), way_ == int(i) ? 1.0f : 0.0f, 120);
      c.strokeCircle(x + 8, y + 9, 7, mix(rgb(0xFFFFFF, 0.4f), cAccent, k), 1.5f);
      if (k > 0.01f) c.fillCircle(x + 8, y + 9, 4 * k, cAccent);
    }
    y += words(widen(ways[i].label), x + 26, y, w - 26, 13, Semibold, cText) + 1;
    y += words(widen(ways[i].detail), x + 26, y, w - 26, 12, Regular, cMuted);
    if (!measuring) hit(id, {x, start, w, y - start});
    if (ways[i].id == "name") {
      field(ID_FILE_NAME, {x + 26, y + 5, w - 26, 28});
      y += 5 + 28;
      if (!notice_.empty()) y += 6 + words(widen(notice_), x + 26, y + 6, w - 26, 12, Semibold, cWarn);
    }
    y += 10;
  }
  if (const std::wstring rest = widen(q->forRest()); !rest.empty()) {
    const bool can = ways[size_t(way_)].id != "name";
    y += 4;
    if (!measuring) {
      if (!can) c.pushAlpha(0.45f);
      const Rect box{x + 1, y + 1, 15, 15};
      c.fillRound(box, 4, rest_ ? cAccent : cField);
      c.strokeRound(box, 4, rgb(0xFFFFFF, rest_ ? 0.9f : 0.35f), 1);
      if (rest_) c.icon(Icon::Check, box.cx(), box.cy(), 12, cOnAccent, 2.4f);
      if (can) hit(F_REST, {x, y - 2, w, 22});
    }
    y += std::max(17.0f, words(rest, x + 26, y, w - 26, 13, Regular, cText)) + 10;
    if (!measuring && !can) c.popAlpha();
  }
  y += ways.empty() ? 6.0f : 8.0f;
  return y + buttons(x, y, w, widen(q->goOn()), Style::Primary, L"Később", L"Az átvitel megszakítása") - top;
}

/** What did not come over, each with why. */
float FilesScreen::overDetails(float x, float y, float w) {
  Canvas& c = C();
  const float top = y, rw = w - 30;
  y += words(L"Ami nem jött át: " + widen(details_.title), x, y, w, 15, Semibold, cText) + 12;
  if (details_.bad.empty()) y += words(L"Nincs mit felsorolni.", x, y, w, 13, Regular, cMuted);
  const bool only = measuring;
  float whole = 8;
  std::vector<float> tall;
  measuring = true;
  for (const auto& [name, why] : details_.bad) {
    tall.push_back(words(widen(name), 0, 0, rw, 12.5f, Semibold, cText) + 1 + words(widen(why), 0, 0, rw, 12, Regular, cMuted) + 9);
    whole += tall.back();
  }
  measuring = only;
  if (!details_.bad.empty()) {
    const Rect box{x, y, w, std::min(whole, std::max(80.0f, H_ - 230))};
    if (!measuring) {
      c.fillRound(box, 8, rgb(0x000000, 0.22f));
      scrollIn(kDetails, box, whole);
      c.pushClip(box);
      float at = box.y + 8 - scrolls_[kDetails].at;
      for (size_t i = 0; i < tall.size(); at += tall[i++]) {
        if (at > box.bottom() || at + tall[i] < box.y) continue;
        const float h = words(widen(details_.bad[i].first), x + 12, at, rw, 12.5f, Semibold, cText) + 1;
        words(widen(details_.bad[i].second), x + 12, at + h, rw, 12, Regular, cMuted);
      }
      c.popClip();
      drawBar(kDetails);
    }
    y += box.h;
  }
  y += 18;
  return y + buttons(x, y, w, L"Rendben", Style::Primary, L"") - top;
}

/** The buttons under a question: what goes on at the right, the other beside it; a third apart, on the left or under them. */
float FilesScreen::buttons(float x, float y, float w, const std::wstring& yes, Style style, const std::wstring& no, const std::wstring& stop) {
  const float a = buttonWidth(yes), b = no.empty() ? 0 : buttonWidth(no), s = stop.empty() ? 0 : buttonWidth(stop);
  if (no.empty()) {
    button(F_YES, {x + (w - std::max(a, 140.0f)) / 2, y, std::max(a, 140.0f), 30}, yes, style);
    return 30;
  }
  const bool beside = !stop.empty() && s + 24 + b + 10 + a <= w;
  if (beside) {
    button(F_STOP, {x, y, s, 30}, stop, Style::Danger);
    button(F_NO, {x + w - a - 10 - b, y, b, 30}, no, Style::Secondary);
    button(F_YES, {x + w - a, y, a, 30}, yes, style);
    return 30;
  }
  // side by side, as wide as each other where both have room
  const float room = w - 10, half = room / 2, yesW = a > half ? std::min(a, room - b) : b > half ? room - b : half;
  button(F_NO, {x, y, room - yesW, 30}, no, Style::Secondary);
  button(F_YES, {x + room - yesW + 10, y, yesW, 30}, yes, style);
  if (stop.empty()) return 30;
  button(F_STOP, {x, y + 38, w, 30}, stop, Style::Danger);
  return 68;
}

}  // namespace ss::ui
