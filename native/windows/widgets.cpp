#include "widgets.h"

#include <cmath>

namespace ss::ui {

Stage* stage = nullptr;

Stage::Stage() { stage = this; }
Stage::~Stage() {
  if (stage == this) stage = nullptr;
}

int Stage::hitAt(float x, float y) const {
  for (auto it = hits.rbegin(); it != hits.rend(); ++it)
    if (it->r.contains(x, y)) return it->id;
  return ID_NONE;
}

bool Stage::point(float x, float y) {
  const int over = hitAt(x, y);
  int on = ID_NONE;
  for (const auto& [id, r] : tipRects)
    if (r.contains(x, y)) on = id;
  const bool changed = over != hover || on != resting;
  if (on != resting) restingSince = anim.now();
  hover = over;
  resting = on;
  return changed;
}

void Stage::scrolled(float by) {
  for (Hit& h : hits) h.r.y -= by;
  for (auto& [id, r] : tipRects) r.y -= by;
}

void Stage::clearPlaces() {
  hits.clear();
  tips.clear();
  tipRects.clear();
}

Canvas& C() { return stage->paintingAbout ? stage->aboutCanvas : stage->canvas; }
Anims& A() { return stage->paintingAbout ? stage->aboutAnim : stage->anim; }

namespace {
bool hovered(int id) { return (stage->paintingAbout ? stage->aboutHover : stage->hover) == id; }
bool held(int id) { return (stage->paintingAbout ? stage->aboutPressed : stage->pressed) == id; }
}  // namespace

void hit(int id, const Rect& r) {
  if (stage->paintingAbout) stage->aboutHits.push_back({r, id});
  else if (!stage->measuring && !stage->transitioning) stage->hits.push_back({r.offset(stage->paneDx, 0), id});
}

std::string key(const char* what, int id) { return std::string(what) + std::to_string(id); }

void tip(int id, const Rect& r, const std::wstring& text) {
  if (stage->measuring || stage->paintingAbout || stage->transitioning || text.empty()) return;
  stage->tips[id] = text;
  stage->tipRects[id] = r.offset(stage->paneDx, 0);
}

void drawTip(float W, float H) {
  const auto it = stage->tips.find(stage->resting);
  const auto place = stage->tipRects.find(stage->resting);
  if (it == stage->tips.end() || place == stage->tipRects.end() || stage->asking() || stage->pressed != ID_NONE) return;
  const Rect at = place->second;
  double rested = A().now() - stage->restingSince;
  if (rested < 600) {
    A().keepGoing();
    return;
  }
  float a = std::clamp(float((rested - 600) / 120), 0.0f, 1.0f);
  if (a < 1) A().keepGoing();
  Canvas& c = C();
  // (a sentence takes more lines, no wider than the window)
  const float most = std::min(320.0f, W - 12 - 18);
  float th = 0;
  const float tw = std::min(most, c.measure(it->second, 12, Regular)) + 1;
  c.measure(it->second, 12, Regular, tw, &th);
  const float w = tw + 18, h = std::ceil(th) + 8;
  float x = std::clamp(at.cx() - w / 2, 6.0f, std::max(6.0f, W - w - 6)), y = at.bottom() + 6;
  if (y + h > H - 6) y = std::max(6.0f, at.y - h - 6);
  c.pushAlpha(a);
  c.fillRound({x, y, w, h}, 6, rgb(0x18181C, 0.97f));
  c.strokeRound({x, y, w, h}, 6, rgb(0xFFFFFF, 0.12f), 1);
  c.text(it->second, {x + 9, y + 4, tw, h - 8 + 2}, 12, Regular, cText, Left, false, true);
  c.popAlpha();
}

void group(const Rect& r, std::initializer_list<float> lines) {
  if (stage->measuring) return;
  Canvas& c = C();
  // glass: a whitish fill, its rim lit along the top and faint below
  c.fillRound(r, 12, rgb(0xFFFFFF, 0.075f));
  c.strokeRound(r, 12, rgb(0xFFFFFF, 0.11f), 1);
  c.fillRound({r.x + 10, r.y + 0.5f, r.w - 20, 1}, 0.5f, rgb(0xFFFFFF, 0.22f));
  for (float y : lines) rowLine(r.x, y, r.w);
}

void rowTitle(const Rect& row, const std::wstring& title, const std::wstring& sub, float room) {
  if (stage->measuring) return;
  Canvas& c = C();
  if (room <= 0) room = row.w / 2;
  if (sub.empty()) {
    c.text(title, {row.x + 12, row.y, room, row.h}, 13, Regular, cText);
    return;
  }
  c.text(title, {row.x + 12, row.cy() - 17, room, 18}, 13, Regular, cText);
  c.text(sub, {row.x + 12, row.cy() + 1, room, 15}, 11, Regular, cMuted);
}

float rowHeight(const std::wstring& sub, float tw, float least) {
  float h = 0;
  C().measure(sub, 11, Regular, tw, &h);
  return std::max(least, std::ceil(h) + 19 + 16);
}

void wrappedRow(const Rect& row, float tw, const std::wstring& title, const std::wstring& sub) {
  if (stage->measuring) return;
  Canvas& c = C();
  float h = 0;
  c.measure(sub, 11, Regular, tw, &h);
  const float y = std::floor(row.cy() - (19 + h) / 2);
  c.text(title, {row.x + 12, y, tw, 18}, 13, Regular, cText);
  c.text(sub, {row.x + 12, y + 19, tw, h + 2}, 11, Regular, cMuted, Left, false, true);
}

void rowLine(float x, float y, float w) {
  if (!stage->measuring) C().fillRect({x + 12, std::floor(y), w - 24, 1}, rgb(0xFFFFFF, 0.09f));
}

void button(int id, const Rect& r, const std::wstring& label, Style style, bool hasIcon, Icon icon, bool enabled) {
  if (stage->measuring) return;
  if (enabled) hit(id, r);
  float hov = A().to(key("h", id), enabled && hovered(id) ? 1.0f : 0.0f, 120);
  // pressed in at once, back on a spring – a hair past, as the Mac's and the iPhone's buttons
  bool down = enabled && held(id) && hovered(id);
  float push = down ? A().spring(key("p", id), 1.0f, 110, 1.0f) : A().spring(key("p", id), 0.0f, 360, 0.5f);
  float prs = std::clamp(push, 0.0f, 1.0f);
  Canvas& c = C();
  c.pushScale(1.0f - 0.045f * push, r.cx(), r.cy());
  if (!enabled) c.pushAlpha(0.45f);
  float radius = r.h / 2;
  Color text = cText;
  switch (style) {
    case Style::Primary: // white glass, dark text
      c.fillRound(r, radius, mix(mix(cAccent, cWhite, 0.6f * hov), rgb(0x000000), 0.12f * prs));
      c.fillRound({r.x + radius * 0.6f, r.y + 0.5f, r.w - radius * 1.2f, 1}, 0.5f, rgb(0xFFFFFF, 0.9f));
      text = cOnAccent;
      break;
    case Style::Secondary:
      c.fillRound(r, radius, rgb(0xFFFFFF, 0.12f + 0.05f * hov + 0.05f * prs));
      break;
    case Style::Danger:
      c.fillRound(r, radius, rgb(0xFFFFFF, 0.12f + 0.05f * hov + 0.05f * prs));
      text = cErr;
      break;
    case Style::Success:
      c.fillRound(r, radius, withAlpha(cOk, 0.16f + 0.05f * hov));
      text = cOk;
      break;
    case Style::Ghost:
      c.fillRound(r, radius, rgb(0xFFFFFF, 0.08f * hov + 0.05f * prs));
      text = mix(cMuted, cText, hov);
      break;
    case Style::Remote: // (the other computer's colour: the way back from it)
      c.fillRound(r, radius, mix(mix(cRemote, cWhite, 0.18f * hov), rgb(0x000000), 0.12f * prs));
      text = cOnAccent;
      break;
  }
  float tw = label.empty() ? 0 : c.measure(label, 13, Semibold);
  float iw = hasIcon ? 15 : 0, gap = hasIcon && !label.empty() ? 7 : 0;
  tw = std::min(tw, r.w - iw - gap - 12);
  float x = r.cx() - (tw + iw + gap) / 2;
  if (hasIcon) c.icon(icon, x + iw / 2, r.cy(), 15, text, 1.7f);
  if (!label.empty()) c.text(label, {x + iw + gap, r.y, tw + 4, r.h}, 13, Semibold, text);
  if (!enabled) c.popAlpha();
  c.popScale();
}

float buttonWidth(const std::wstring& label) { return std::ceil(C().measure(label, 13, Semibold)) + 32; }

void toggleSwitch(int id, const Rect& row, bool on, bool enabled) {
  if (stage->measuring) return;
  if (enabled) hit(id, row);
  Canvas& c = C();
  if (!enabled) c.pushAlpha(0.4f);
  // the knob on a spring (a hair past and back); held – and while it moves – it stretches, as the Mac's
  float k = A().spring(key("t", id), on ? 1.0f : 0.0f, 360, 0.66f);
  float hov = A().to(key("h", id), hovered(id) ? 1.0f : 0.0f, 120);
  float down = A().to(key("k", id), held(id) ? 1.0f : 0.0f, 110);
  float on01 = std::clamp(k, 0.0f, 1.0f);
  Rect track{row.right() - 12 - 42, row.cy() - 11, 42, 22};
  c.fillRound(track, 11, mix(rgb(0xFFFFFF, 0.16f + 0.05f * hov), cAccent, on01));
  float kw = 25 + 5 * down + std::min(5.0f, std::fabs(A().velocity(key("t", id))) * 0.8f);
  float kx = std::clamp(track.x + 2 + k * (track.w - 4 - kw), track.x + 1, track.right() - 1 - kw);
  Rect knob{kx, track.y + 2, kw, track.h - 4};
  c.fillRound(knob.offset(0, 0.7f), knob.h / 2, rgb(0x000000, 0.25f));
  c.fillRound(knob, knob.h / 2, mix(cWhite, rgb(0x2A2A2E), on01)); // (on: a dark knob on the white track)
  if (!enabled) c.popAlpha();
}

void field(int id, const Rect& r) {
  stage->fieldRects[id] = r.offset(stage->paneDx, 0); // (the edit control goes where the pane is drawn)
  if (stage->measuring) return;
  Canvas& c = C();
  float f = A().to(key("f", id), stage->focus == id ? 1.0f : 0.0f, 150);
  if (f > 0.01f) c.strokeRound({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, 9, withAlpha(cAccent, 0.6f * f), 3); // the focus ring
  c.fillRound(r, 6, cField);
  c.strokeRound(r, 6, rgb(0xFFFFFF, 0.14f), 1);
  // while the screens cross-fade, or a question is over them, the edit control is hidden: its text is drawn instead
  if (stage->transitioning || stage->asking()) {
    std::wstring t = stage->boxText(id);
    const bool cue = t.empty() && stage->cues.count(id) != 0;
    if (cue) t = stage->cues[id];
    else if (stage->boxSecret(id)) t = std::wstring(t.size(), L'\x25CF');
    c.text(t, {r.x + 8, r.y, r.w - 16, r.h}, 13, Regular, cue ? cFaint : cText);
  }
}

void popup(int id, const Rect& r, const std::wstring& label, bool enabled) {
  stage->controlRects[id] = r;
  if (stage->measuring) return;
  if (enabled) hit(id, r);
  Canvas& c = C();
  float hov = A().to(key("h", id), enabled && hovered(id) ? 1.0f : 0.0f, 120);
  float prs = A().to(key("p", id), enabled && held(id) ? 1.0f : 0.0f, 70);
  c.fillRound(r, 6, rgb(0xFFFFFF, 0.165f + 0.05f * hov + 0.06f * prs));
  c.strokeRound(r, 6, rgb(0xFFFFFF, 0.05f), 1);
  Color tc = enabled ? cText : cFaint;
  c.text(label, {r.x + 10, r.y, r.w - 34, r.h}, 13, Regular, tc);
  float ax = r.right() - 14, ay = r.cy();
  c.line(ax - 3, ay - 2, ax, ay - 5, tc, 1.4f);
  c.line(ax, ay - 5, ax + 3, ay - 2, tc, 1.4f);
  c.line(ax - 3, ay + 2, ax, ay + 5, tc, 1.4f);
  c.line(ax, ay + 5, ax + 3, ay + 2, tc, 1.4f);
}

void segmented(const Rect& r, const std::vector<std::pair<int, const wchar_t*>>& parts, int selected, const std::string& animKey, bool enabled) {
  if (stage->measuring) return;
  Canvas& c = C();
  const float sw = r.w / float(parts.size());
  // the pill slides on a spring and stretches while it moves (liquid glass); where none is chosen it fades away, and comes
  // back at the next one
  const float shown = A().to(animKey + "shown", selected < 0 ? 0.0f : 1.0f, 160);
  if (selected >= 0 && shown < 0.02f) A().set(animKey, float(selected));
  float pos = selected < 0 ? A().get(animKey, 0) : A().spring(animKey, float(selected), 420, 0.72f);
  float stretch = selected < 0 ? 0.0f : std::min(22.0f, std::fabs(A().velocity(animKey)) * 7.0f);
  c.fillRound(r, r.h / 2, rgb(0xFFFFFF, 0.12f));
  Rect pill{r.x + 2 + pos * sw - stretch / 2, r.y + 2, sw - 4 + stretch, r.h - 4};
  pill.x = std::clamp(pill.x, r.x + 2, r.right() - 2 - pill.w);
  c.fillRound(pill, pill.h / 2, withAlpha(cAccent, shown));
  for (size_t i = 0; i < parts.size(); i++) {
    Rect seg{r.x + float(i) * sw, r.y, sw, r.h};
    const int id = parts[i].first;
    if (enabled && int(i) != selected) hit(id, seg);
    float hov = A().to(key("h", id), enabled && hovered(id) ? 1.0f : 0.0f, 120);
    if (hov > 0.01f) c.fillRound(seg.inset(2, 2), (r.h - 4) / 2, rgb(0xFFFFFF, 0.07f * hov));
    float on = std::clamp(1 - std::fabs(pos - float(i)), 0.0f, 1.0f) * shown;
    c.text(parts[i].second, seg, 13, Semibold, mix(cText, cOnAccent, on), Center);
  }
}

void spinner(float cx, float cy, float radius, const Color& col) {
  if (stage->measuring) return;
  Canvas& c = C();
  double t = A().now();
  float spin = float(std::fmod(t * 0.40, 360.0));
  float sweep = 70 + 110 * float(0.5 + 0.5 * std::sin(t / 420.0));
  c.strokeCircle(cx, cy, radius, withAlpha(col, 0.18f), 2.2f);
  c.arc(cx, cy, radius, spin, sweep, col, 2.2f);
  A().keepGoing();
}

void dot(float cx, float cy, const Color& col, float r) {
  if (!stage->measuring) C().fillCircle(cx, cy, r, col);
}

float note(const std::wstring& s, float x, float y, float w, float size, const Color& col, Align align) {
  float h = 0;
  C().measure(s, size, Regular, w, &h);
  if (!stage->measuring) C().text(s, {x, y, w, h + 2}, size, Regular, col, align, false, true);
  return h;
}

float errorText(const std::wstring& s, const char* animKey, float x, float y, float w) {
  if (s.empty()) return y;
  y += 12;
  if (stage->measuring) return y + note(s, x, y, w, 12, cErr, Center);
  const float a = A().spring(animKey, 1, 380, 0.78f); // (down into place on a spring)
  C().pushAlpha(std::clamp(a, 0.0f, 1.0f));
  C().pushTranslate(0, (1 - a) * -8);
  y += note(s, x, y, w, 12, cErr, Center);
  C().popTranslate();
  C().popAlpha();
  return y;
}

float heading(const std::wstring& s, float x, float y, float w) {
  if (!stage->measuring) C().text(s, {x + 12, y, w - 24, 18}, 13, Semibold, cText);
  return y + 18 + 8;
}

/* ---- lists */

namespace {
constexpr float kRowPad = 8, kRowButton = 24, kRowGap = 8;

float widthOf(const RowButton& b) { return b.icon ? 30.0f : std::max(64.0f, buttonWidth(b.label) - 6); }

/** How a row is laid out: its words beside the buttons, what helps under both. */
struct RowPlan {
  float left = 0, side = 0, aside = 0, words = 0, nameH = 0, stateH = 0, helpH = 0, upper = 0, height = 0;
};
RowPlan planOf(const ListRow& row, float w) {
  RowPlan p;
  p.left = row.dot.a > 0 ? 30.0f : 12.0f; // (the words start after the dot)
  for (const RowButton& b : row.buttons) p.side += widthOf(b) + kRowGap;
  if (!row.side.empty()) p.side += p.aside = std::ceil(C().measure(row.side, 11, Regular)) + 2 + kRowGap;
  p.words = w - p.left - 12 - (p.side > 0 ? p.side + 2 : 0);
  C().measure(row.name, 13, Regular, p.words, &p.nameH);
  if (!row.state.empty()) C().measure(row.state, 11, Regular, p.words, &p.stateH);
  p.upper = std::max(kRowButton + 6, std::ceil(p.nameH) + std::ceil(p.stateH));
  if (!row.help.empty()) {
    C().measure(row.help, 11, Regular, w - p.left - 12, &p.helpH);
    p.helpH = std::ceil(p.helpH) + 4;
  }
  p.height = std::max(46.0f, kRowPad + p.upper + p.helpH + kRowPad);
  return p;
}
}  // namespace

float list(float x, float y, float w, const std::vector<ListRow>& rows, const std::wstring& empty) {
  if (rows.empty()) {
    float words = 0;
    C().measure(empty, 13, Regular, w - 24, &words);
    const float all = std::max(46.0f, std::ceil(words) + 2 * kRowPad + 8);
    group({x, y, w, all});
    if (!stage->measuring) C().text(empty, {x + 12, std::floor(y + (all - words) / 2), w - 24, words + 2}, 13, Regular, cMuted, Left, false, true);
    return y + all;
  }
  std::vector<RowPlan> plans;
  float all = 0;
  for (const ListRow& row : rows) {
    plans.push_back(planOf(row, w));
    all += plans.back().height;
  }
  group({x, y, w, all});
  for (size_t i = 0; i < rows.size(); i++) {
    const ListRow& row = rows[i];
    const RowPlan& p = plans[i];
    if (i > 0) rowLine(x, y, w);
    const float pad = (p.height - p.upper - p.helpH) / 2, middle = y + pad + p.upper / 2;
    if (!stage->measuring) {
      if (row.dot.a > 0) dot(x + 18, middle, row.dot);
      const float top = std::floor(middle - (p.nameH + p.stateH) / 2);
      C().text(row.name, {x + p.left, top, p.words, p.nameH + 2}, 13, Regular, cText, Left, false, true);
      if (!row.state.empty()) C().text(row.state, {x + p.left, top + p.nameH, p.words, p.stateH + 2}, 11, Regular, cMuted, Left, false, true);
      if (!row.help.empty()) C().text(row.help, {x + p.left, y + pad + p.upper + 4, w - p.left - 12, p.helpH}, 11, Regular, cMuted, Left, false, true);
      if (!row.side.empty()) C().text(row.side, {x + w - 12 - p.side, middle - 10, p.aside, 20}, 11, Regular, cMuted, Right);
    }
    float bx = x + w - 12 - p.side + p.aside + kRowGap;
    for (const RowButton& b : row.buttons) {
      const Rect at{bx, std::floor(middle - kRowButton / 2), widthOf(b), kRowButton};
      stage->controlRects[b.id] = at; // (a menu may open under it)
      button(b.id, at, b.icon ? L"" : b.label, b.style, b.icon, b.picture, b.enabled);
      if (b.icon || !b.enabled) tip(b.id, at, b.why);
      bx += at.w + kRowGap;
    }
    y += p.height;
  }
  return y;
}

float choice(int id, float x, float y, float w, Icon icon, const std::wstring& title, const std::wstring& sentence) {
  const float tw = w - 62 - 34;
  float sh = 0;
  C().measure(sentence, 12, Regular, tw, &sh);
  const float h = std::max(68.0f, 14 + 20 + 3 + std::ceil(sh) + 14);
  if (stage->measuring) return y + h;
  const Rect r{x, y, w, h};
  hit(id, r);
  Canvas& c = C();
  const float hov = A().to(key("h", id), hovered(id) ? 1.0f : 0.0f, 120);
  const bool down = held(id) && hovered(id);
  const float push = down ? A().spring(key("p", id), 1.0f, 110, 1.0f) : A().spring(key("p", id), 0.0f, 360, 0.5f);
  c.pushScale(1.0f - 0.015f * push, r.cx(), r.cy());
  c.fillRound(r, 14, rgb(0xFFFFFF, 0.085f + 0.045f * hov));
  c.strokeRound(r, 14, rgb(0xFFFFFF, 0.12f + 0.08f * hov), 1);
  c.fillRound({r.x + 12, r.y + 0.5f, r.w - 24, 1}, 0.5f, rgb(0xFFFFFF, 0.24f));
  c.fillCircle(r.x + 33, r.cy(), 19, rgb(0xFFFFFF, 0.11f + 0.04f * hov));
  c.icon(icon, r.x + 33, r.cy(), 21, cText, 1.7f);
  const float top = std::floor(r.cy() - (20 + 3 + sh) / 2);
  c.text(title, {r.x + 62, top, tw, 20}, 15, Semibold, cText);
  c.text(sentence, {r.x + 62, top + 23, tw, sh + 2}, 12, Regular, cMuted, Left, false, true);
  c.icon(Icon::Next, r.right() - 20 + 2 * hov, r.cy(), 14, mix(cMuted, cText, hov), 1.8f);
  c.popScale();
  return y + h;
}

/* ---- what the windows beside the main one are made of */

float words(const std::wstring& s, float x, float y, float w, float size, int weight, const Color& c, Align align) {
  float h = 0;
  C().measure(s, size, weight, w, &h);
  h = std::ceil(h);
  if (!stage->measuring) C().text(s, {x, y, w, h + 2}, size, weight, c, align, false, true);
  return h;
}

void Scroll::to(float where) { target = std::clamp(where, 0.0f, std::max(0.0f, whole - view.h)); }

void Scroll::in(const std::string& key, const Rect& through, float tall, bool held) {
  view = through, whole = tall;
  to(target);
  if (held) A().set(key, target); // (at once)
  at = std::clamp(A().to(key, target, 90), 0.0f, std::max(0.0f, whole - view.h));
  track = {view.right() - 10, view.y + 2, 9, view.h - 4};
  thumb = {};
  if (whole <= view.h + 0.5f || view.h < 24) return;
  const float h = std::max(28.0f, track.h * view.h / whole);
  thumb = {track.x, track.y + (track.h - h) * at / (whole - view.h), track.w, h};
}

float Scroll::under(float top) const {
  const float room = track.h - thumb.h;
  return room > 0 ? (top - track.y) / room * (whole - view.h) : target;
}

void Scroll::bar(const std::string& key, bool on) const {
  if (thumb.h <= 0) return;
  const float k = A().to(key, on ? 1.0f : 0.0f, 120), w = 5 + 2 * k;
  C().fillRound({thumb.right() - w - 1, thumb.y, w, thumb.h}, w / 2, rgb(0xFFFFFF, 0.24f + 0.2f * k));
}

float checkBox(int id, float x, float y, float w, const std::wstring& label, bool on, bool enabled) {
  Canvas& c = C();
  const bool drawn = !stage->measuring;
  if (drawn) {
    if (!enabled) c.pushAlpha(0.45f);
    const Rect box{x + 1, y + 1, 15, 15};
    c.fillRound(box, 4, on ? cAccent : cField);
    c.strokeRound(box, 4, rgb(0xFFFFFF, on ? 0.9f : 0.35f), 1);
    if (on) c.icon(Icon::Check, box.cx(), box.cy(), 12, cOnAccent, 2.4f);
  }
  const float h = std::max(17.0f, words(label, x + 26, y, w - 26, 13, Regular, cText));
  if (drawn && enabled) hit(id, {x, y - 2, w, h + 5});
  if (drawn && !enabled) c.popAlpha();
  return h;
}

void questionCard(float W, float H, float w, float k, const std::function<float(float x, float y, float w)>& in) {
  Canvas& c = C();
  stage->clearPlaces(); // (only it answers)
  c.fillRect({0, 0, W, H}, rgb(0x000000, 0.5f * k));
  w = std::min(w, W - 40);
  stage->measuring = true;
  const float h = std::ceil(in(0, 0, w - 48)) + 24 + 22;
  stage->measuring = false;
  const Rect r{std::floor((W - w) / 2), std::max(8.0f, std::floor((H - h) / 2)), w, h};
  c.pushAlpha(k);
  c.shadow(r, 14, 1.4f);
  c.fillRound(r, 14, rgb(0x2E2E33));
  c.strokeRound(r, 14, rgb(0xFFFFFF, 0.12f), 1);
  in(r.x + 24, r.y + 24, w - 48);
  c.popAlpha();
}

float answers(float x, float y, float w, int yesId, const std::wstring& yes, Style style, int noId, const std::wstring& no, bool on) {
  const float a = buttonWidth(yes), b = buttonWidth(no), room = w - 10, half = room / 2;
  const float yesW = a > half ? std::min(a, room - b) : b > half ? room - b : half;
  button(noId, {x, y, room - yesW, 30}, no, Style::Secondary);
  button(yesId, {x + room - yesW + 10, y, yesW, 30}, yes, style, false, Icon::Play, on);
  return 30;
}

}  // namespace ss::ui
