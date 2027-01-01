#include "start_screen.h"

#include <cmath>

#include "text.h"

namespace ss::ui {

using powerwords::Button;
using powerwords::Page;

namespace {

constexpr float kPad = 20, kTop = 18, kBottom = 22, kMost = 820, kGap = 14, kIn = 14, kPress = 312, kTimeW = 70;
constexpr Color cNews = rgb(0x6CB4FF); // (not known yet, or going on now)

/** yes, set, no, new (power_rules.h) – and the steps' done, now, bad. */
Color stateColor(const std::string& s) {
  return s == "yes" || s == "done" ? cOk : s == "set" ? cWarn : s == "new" || s == "now" ? cNews : s == "bad" ? cErr : cFaint;
}

const struct {
  const char* id;
  int place;
  Icon icon;
} kActions[] = {{"wake", S_WAKE, Icon::Sunrise}, {"restart", S_RESTART, Icon::Refresh}, {"firmware", S_FIRMWARE, Icon::Chip}, {"console", S_CONSOLE, Icon::Monitor}};

bool drawn() { return !stage->measuring; }

/** How tall it is in this width ("": nothing). */
float tallOf(const std::string& s, float w, float size, int weight) {
  float h = 0;
  if (!s.empty()) C().measure(widen(s), size, weight, w, &h);
  return std::ceil(h);
}

/** The middle of the first line of a text that begins here. */
float middleOf(float y, float size) { return y + std::round(size * 0.72f); }

}  // namespace

/* ------------------------------------------------ what it shows */

void StartScreen::show(const Json& of, const std::string& name, bool online) {
  of_ = of, name_ = name, online_ = online;
  again();
}

void StartScreen::again() {
  local_ = of_["local"].b(false);
  page_ = powerwords::page(of_, name_, online_, wall());
  if (page_.name.empty()) page_.name = local_ ? "Ez a gép" : "A másik gép";
  const std::string title = std::string(powerwords::kName) + " – " + page_.name;
  if (title != title_) rename(widen(title_ = title));
  // what the question is about cannot be done any more: nobody is to answer it
  if (!asked_.empty() && !can(asked_)) answer(false);
  redraw();
}

const Button* StartScreen::buttonOf(const std::string& id) const {
  for (const Button& b : page_.buttons)
    if (b.id == id) return &b;
  return nullptr;
}

bool StartScreen::can(const std::string& id) const {
  const Button* b = buttonOf(id);
  return b && b->on;
}

void StartScreen::draw(float W, float H) {
  const On on(*this);
  clearPlaces();
  Canvas& c = C();
  c.verticalGradient({0, 0, W, H}, cWin1, cWin2);
  const float w = std::min(W - 2 * kPad, kMost), x = std::floor((W - w) / 2);
  measuring = true;
  const float whole = content(0, 0, w) + kTop + kBottom;
  measuring = false;
  const Rect view{0, 0, W, H};
  scroll_.in("scroll", view, whole, bar_);
  content(x, std::round(kTop - scroll_.at), w);
  spots_ = hits;
  hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const Hit& h) { return h.r.bottom() <= 0 || h.r.y >= H; }), hits.end());
  for (Hit& h : hits) { // (only where they can be seen)
    const float y = std::max(h.r.y, 0.0f);
    h.r = {h.r.x, y, h.r.w, std::min(h.r.bottom(), H) - y};
  }
  scroll_.bar("bar", bar_ || (!asking() && scroll_.track.contains(mx_, my_)));
  const float k = A().to("over", asking() ? 1.0f : 0.0f, 150);
  if (asking()) {
    questionCard(W, H, 460, k, [this](float qx, float qy, float qw) { return question(qx, qy, qw); });
    spots_ = hits;
  }
  ring();
  if (!bar_ && my_ >= 0 && point(mx_, my_)) A().keepGoing(); // (something else is under the mouse now)
  drawTip(W, H);
}

/** What the keys are on. */
void StartScreen::ring() {
  if (!keys_) return;
  for (const Hit& h : spots_)
    if (h.id == ring_) {
      const Rect r = h.r.inset(-3, -3);
      C().strokeRound(r, h.id == S_TICK ? 7 : r.h / 2, withAlpha(cAccent, 0.75f), 2);
    }
}

float StartScreen::content(float x, float y, float w) {
  y = head(x, y, w) + kGap;
  // whether its firmware can be seen from here: the first thing to know
  const float tw = w - 2 * kIn - 20, h = tallOf(page_.verdict, tw, 13, Semibold) + 24;
  group({x, y, w, h});
  dot(x + kIn + 5, middleOf(y + 12, 13), stateColor(page_.verdictState), 5);
  words(widen(page_.verdict), x + kIn + 20, y + 12, tw, 13, Semibold, cText);
  y += h;
  y = actions(x, y, w);
  y = way(x, y, w);
  y = woken(x, y, w);
  y = abilities(x, y, w);
  return values(x, y, w);
}

/** Which computer, whether it is there, when it was looked at. */
float StartScreen::head(float x, float y, float w) {
  Canvas& c = C();
  const float tx = x + 54, tw = w - 54;
  if (drawn()) {
    c.fillCircle(x + 20, y + 21, 20, rgb(0xFFFFFF, 0.1f));
    c.icon(local_ ? Icon::Laptop : Icon::Monitor, x + 20, y + 21, 21, local_ ? cText : cRemote, 1.8f); // (the control panel's colour for the other computer)
    c.text(widen(page_.name), {tx, y, tw, 24}, 18, Bold, cText);
  }
  const float ly = y + 25;
  dot(tx + 4, middleOf(ly, 13), local_ || page_.there ? cOk : online_ ? cWarn : cFaint);
  y = std::max(y + 42, ly + words(widen(page_.line), tx + 16, ly, tw - 16, 13, Regular, cText)) + kGap;
  if (const Button* b = buttonOf("check")) {
    const std::wstring title = widen(b->title);
    const Rect r{x, y, buttonWidth(title) + 22, 30};
    button(S_CHECK, r, title, Style::Secondary, true, Icon::Check, b->on);
    if (!b->on) tip(S_CHECK, r, widen(b->why));
    if (drawn()) c.text(widen(page_.checked), {r.right() + 12, y, x + w - r.right() - 12, 30}, 12, Regular, cMuted);
    y += 30;
  }
  return y;
}

/** What can be asked of it, and beside each why it does nothing now. */
float StartScreen::actions(float x, float y, float w) {
  const float wx = kIn + kPress + 14, ww = w - wx - kIn;
  const float top = y + kGap;
  float at = top;
  std::vector<std::pair<float, float>> rows; // (how tall each is, and its words)
  for (const auto& a : kActions) {
    const Button* b = buttonOf(a.id);
    const float h = b ? tallOf(b->why, ww, 12, Regular) : 0;
    rows.push_back({b ? std::max(46.0f, h + 18) : 0, h});
    at += rows.back().first;
  }
  if (at <= top) return y; // (this computer itself: nothing is asked of it here)
  group({x, top, w, at - top});
  y = top;
  for (size_t i = 0; i < rows.size(); i++) {
    const auto& a = kActions[i];
    const Button* b = buttonOf(a.id);
    if (!b) continue;
    if (y > top) rowLine(x, y, w);
    button(a.place, {x + kIn, std::floor(y + (rows[i].first - 30) / 2), kPress, 30}, widen(b->title), Style::Secondary, true, a.icon, b->on);
    if (!b->why.empty()) words(widen(b->why), x + wx, std::floor(y + (rows[i].first - rows[i].second) / 2), ww, 12, Regular, cMuted);
    y += rows[i].first;
  }
  return y;
}

/** A restart that was asked for from here: its steps, each with its time. */
float StartScreen::way(float x, float y, float w) {
  const Page& p = page_;
  if (p.wayTitle.empty()) return y;
  const float top = y + kGap, tx = x + kIn + kTimeW + 22, tw = w - 2 * kIn - kTimeW - 22;
  auto steps = [&](float at) {
    at += 12;
    at += words(widen(p.wayTitle), x + kIn, at, w - 2 * kIn, 14, Bold, cText) + 9;
    for (const powerwords::Step& s : p.way) {
      if (drawn()) C().monoText(widen(s.time), {x + kIn, at, kTimeW, 17}, 12, Semibold, cMuted);
      dot(x + kIn + kTimeW + 8, middleOf(at, 13), stateColor(s.kind));
      at += words(widen(s.text), tx, at, tw, 13, Regular, s.kind == "bad" ? cErr : cText) + 7;
    }
    if (!p.wayNote.empty()) at += words(widen(p.wayNote), x + kIn, at + 1, w - 2 * kIn, 12, Regular, cMuted) + 8;
    if (p.wayOpen || p.wayOver) {
      float bx = x + kIn;
      at += 4;
      if (p.wayOpen) {
        const std::wstring open = L"Asztal megnyitása";
        const float bw = buttonWidth(open) + 22;
        button(S_OPEN, {bx, at, bw, 30}, open, Style::Primary, true, Icon::Monitor);
        bx += bw + 10;
      }
      if (p.wayOver) {
        const Rect r{bx, at, 110, 30};
        button(S_DONE, r, L"Rendben", Style::Secondary);
        tip(S_DONE, r, L"Eltünteti ezeket a lépéseket");
      }
      at += 30 + 6;
    }
    return at + 6;
  };
  const bool only = measuring;
  measuring = true;
  const float end = steps(top);
  measuring = only;
  group({x, top, w, end - top});
  return only ? end : steps(top);
}

/** What became of waking it. */
float StartScreen::woken(float x, float y, float w) {
  const Page& p = page_;
  if (p.wake.empty()) return y;
  const float top = y + kGap, tw = w - 2 * kIn - 30, h = tallOf(p.wake, tw, 13, Regular) + 22;
  group({x, top, w, h});
  if (drawn()) C().icon(p.wakeBad ? Icon::Warning : Icon::Sunrise, x + kIn + 9, top + h / 2, 17, p.wakeBad ? cWarn : cMuted, 1.7f);
  words(widen(p.wake), x + kIn + 30, top + 11, tw, 13, Regular, cText);
  return top + h;
}

float StartScreen::abilities(float x, float y, float w) {
  const Page& p = page_;
  if (p.rows.empty()) return y;
  const float badge = 160, tw = w - 2 * kIn - 18 - badge - 12;
  y = heading(L"Mit tud ez a gép?", x, y + kGap + 6, w);
  std::vector<float> tall;
  float whole = 0;
  for (const powerwords::Row& r : p.rows) {
    tall.push_back(9 + tallOf(r.title, tw, 13, Semibold) + 1 + tallOf(r.why, tw, 12, Regular) + 9);
    whole += tall.back();
  }
  group({x, y, w, whole});
  for (size_t i = 0; i < tall.size(); y += tall[i++]) {
    const powerwords::Row& r = p.rows[i];
    if (i) rowLine(x, y, w);
    dot(x + kIn + 4, std::floor(y + tall[i] / 2), stateColor(r.state));
    const float h = words(widen(r.title), x + kIn + 18, y + 9, tw, 13, Semibold, cText);
    words(widen(r.why), x + kIn + 18, y + 9 + h + 1, tw, 12, Regular, cMuted);
    if (drawn()) C().text(widen(r.badge), {x + w - kIn - badge, std::floor(y + tall[i] / 2) - 10, badge, 20}, 12, Semibold, r.state == "no" ? cMuted : stateColor(r.state), Right);
  }
  return y;
}

/** What is known of its firmware: each with where it is from, and since when. */
float StartScreen::values(float x, float y, float w) {
  const Page& p = page_;
  if (p.values.empty()) return y;
  const float in = w - 2 * kIn - 2 * 12, nw = std::floor(in * 0.28f), fw = std::floor(in * 0.28f), vw = in - nw - fw;
  y = heading(widen(p.valuesTitle), x, y + kGap + 6, w);
  std::vector<float> tall;
  float whole = 0;
  for (const powerwords::Value& v : p.values) {
    tall.push_back(7 + std::max({tallOf(v.name, nw, 12, Regular) + 1, tallOf(v.value, vw, 13, Semibold), tallOf(v.from, fw, 11, Regular) + 1}) + 7);
    whole += tall.back();
  }
  group({x, y, w, whole});
  for (size_t i = 0; i < tall.size(); y += tall[i++]) {
    const powerwords::Value& v = p.values[i];
    if (i) rowLine(x, y, w);
    words(widen(v.name), x + kIn, y + 8, nw, 12, Regular, cMuted);
    words(widen(v.value), x + kIn + nw + 12, y + 7, vw, 13, Semibold, cText);
    words(widen(v.from), x + w - kIn - fw, y + 8, fw, 11, Regular, cMuted, Right);
  }
  return y;
}

/* ------------------------------------------------ nothing of the other computer's is ended before it was read and answered here */

float StartScreen::question(float x, float y, float w) {
  const powerwords::Question q = powerwords::question(asked_, page_);
  const float top = y;
  y += words(widen(q.title), x, y, w, 15, Semibold, cText) + 10;
  y += words(widen(q.text), x, y, w, 13, Regular, cMuted) + 18;
  if (!q.tick.empty()) y += checkBox(S_TICK, x, y, w, widen(q.tick), tick_) + 20;
  return y + answers(x, y, w, S_YES, widen(q.yes), Style::Primary, S_NO, widen(q.no), q.tick.empty() || tick_) - top;
}

void StartScreen::ask(const std::string& what) {
  if (!can(what)) return;
  asked_ = what;
  tick_ = false;
  ring_ = S_NO; // (Enter, pressed for something else, is no yes to this)
  anim.set("over", 0);
}

void StartScreen::answer(bool yes) {
  const powerwords::Question q = powerwords::question(asked_, page_);
  if (yes && ((!q.tick.empty() && !tick_) || !can(asked_))) return;
  const std::string what = std::exchange(asked_, "");
  const bool attended = std::exchange(tick_, false);
  pressed = ID_NONE;
  ring_ = what == "firmware" ? S_FIRMWARE : S_RESTART;
  if (yes) does(what, attended);
}

/* ------------------------------------------------ the mouse, the keys */

void StartScreen::click(int id) {
  switch (id) {
    case S_CHECK: return does("check", false);
    case S_WAKE: return does("wake", false);
    case S_RESTART: return ask("restart");
    case S_FIRMWARE: return ask("firmware");
    case S_CONSOLE: return does("console", false);
    case S_OPEN: return does("open", false);
    case S_DONE: return does("done", false);
    case S_TICK: tick_ = !tick_; return;
    case S_YES: return answer(true);
    case S_NO: return answer(false);
  }
}

void StartScreen::down(float x, float y) {
  mx_ = x, my_ = y;
  keys_ = false;
  redraw();
  if (!asking() && scroll_.thumb.h > 0 && scroll_.track.contains(x, y)) {
    if (scroll_.thumb.contains(x, y)) bar_ = true, hold_ = y - scroll_.thumb.y;
    else scroll_.to(scroll_.target + (y < scroll_.thumb.y ? -1 : 1) * (scroll_.view.h - 40));
    return;
  }
  point(x, y);
  pressed = hitAt(x, y);
}

void StartScreen::moved(float x, float y) {
  mx_ = x, my_ = y;
  if (bar_) scroll_.to(scroll_.under(y - hold_));
  else if (!point(x, y) && !scroll_.track.contains(x, y)) return;
  redraw();
}

void StartScreen::up(float x, float y) {
  const int was = std::exchange(pressed, ID_NONE);
  bar_ = false;
  redraw();
  if (was != ID_NONE && hitAt(x, y) == was) click(was);
}

void StartScreen::left() {
  mx_ = my_ = -1;
  point(-1, -1);
  redraw();
}

void StartScreen::wheel(float, float, float notches) {
  if (asking() || bar_) return;
  scroll_.to(scroll_.target - notches * 72);
  redraw();
}

/** To the next (or the one before) of what can be pressed. */
void StartScreen::step(int by) {
  if (spots_.empty()) return;
  const int n = int(spots_.size());
  int at = -1;
  for (int i = 0; i < n; i++)
    if (spots_[size_t(i)].id == ring_) at = i;
  if (keys_ || at < 0) at = at < 0 ? (by > 0 ? 0 : n - 1) : (at + by + n) % n; // (the first time: what it is on is only shown)
  ring_ = spots_[size_t(at)].id;
  keys_ = true;
  if (asking()) return;
  const Rect& r = spots_[size_t(at)].r;
  if (r.y < 16) scroll_.to(scroll_.at + r.y - 16);
  else if (r.bottom() > scroll_.view.h - 16) scroll_.to(scroll_.at + r.bottom() - scroll_.view.h + 16);
}

bool StartScreen::key(int vk, Mods m) {
  if (m.alt || (m.ctrl && vk != VkHome && vk != VkEnd)) return false;
  redraw();
  if (vk == VkTab) return step(m.shift ? -1 : 1), true;
  if (vk == VkSpace || vk == VkReturn) {
    for (const Hit& h : spots_)
      if (keys_ && h.id == ring_) return click(h.id), true;
    return true;
  }
  if (asking()) {
    if (vk == VkEscape) answer(false);
    return true;
  }
  switch (vk) {
    case VkUp: scroll_.to(scroll_.target - 48); return true;
    case VkDown: scroll_.to(scroll_.target + 48); return true;
    case VkPageUp: scroll_.to(scroll_.target - scroll_.view.h + 40); return true;
    case VkPageDown: scroll_.to(scroll_.target + scroll_.view.h - 40); return true;
    case VkHome: scroll_.to(0); return true;
    case VkEnd: scroll_.to(scroll_.whole); return true;
  }
  return false;
}

}  // namespace ss::ui
