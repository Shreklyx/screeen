// What the tests of the Windows app's screens share: what is checked, how a picture is looked over, the mouse and the keys.
// (`Window`: what stands in for the app's – stand_in.h for the main one, files_test.cpp's own.)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "text.h"
#include "widgets.h"

namespace ss::ui {

inline int failures = 0;
inline std::string pictures; // where they go ("": nowhere)

inline void check(bool ok, const std::string& what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  fflush(stdout);
  if (!ok) failures++;
}

/* ---- how it looks */

inline std::string where(const Rect& r) {
  char b[80];
  snprintf(b, sizeof b, "(%.0f, %.0f, %.0f × %.0f)", r.x, r.y, r.w, r.h);
  return b;
}
inline bool over(const Rect& a, const Rect& b) { return a.x < b.right() - 0.5f && b.x < a.right() - 0.5f && a.y < b.bottom() - 0.5f && b.y < a.bottom() - 0.5f; }

/** What is wrong with the picture just drawn: as tall as it was measured, every place to click and to type on it, none over
 *  another, every text whole. */
template <typename Window>
std::string wrongWith(Window& t, const std::vector<std::wstring>& mayCut) {
  std::string out;
  if (std::fabs(t.drawn - t.contentHeight) > 0.01f) out += " measured " + std::to_string(t.contentHeight) + ", drawn " + std::to_string(t.drawn);
  std::vector<Hit> places = t.hits;
  for (const auto& [id, r] : t.fieldRects)
    if (t.boxShown(id)) places.push_back({r, id});
  const Rect window{0, 0, t.canvas.width(), t.canvas.height()};
  for (size_t i = 0; i < places.size(); i++) {
    const Rect& r = places[i].r;
    if (r.x < 0 || r.y < 0 || r.right() > window.w + 0.5f || r.bottom() > window.h + 0.5f) out += " outside: " + std::to_string(places[i].id) + where(r);
    for (size_t j = 0; j < i; j++)
      if (over(r, places[j].r)) out += " over each other: " + std::to_string(places[j].id) + where(places[j].r) + " and " + std::to_string(places[i].id) + where(r);
  }
  for (const std::wstring& s : t.canvas.cut())
    if (std::find(mayCut.begin(), mayCut.end(), s) == mayCut.end()) out += " cut: „" + narrow(s) + "”";
  return out;
}

template <typename Window>
void look(Window& t, const std::string& name, const std::vector<std::wstring>& mayCut = {}) {
  t.draw(2);
  if (!pictures.empty()) t.canvas.save(pictures + "/" + name + ".png");
  const std::string wrong = wrongWith(t, mayCut);
  check(wrong.empty(), "looks right: " + name + wrong);
  t.draw(1, 1.06f); // (letters a little wider than these: Segoe UI's are not the Mac's)
  const std::string wider = wrongWith(t, mayCut);
  check(wider.empty(), "… with wider letters too" + wider);
}

/* ---- using it */

/** Presses what has these words on it (the nth place that does), as the mouse would. */
template <typename Window>
bool press(Window& t, const std::wstring& words, size_t nth = 0) {
  t.draw();
  size_t n = 0;
  for (const auto& [text, r] : t.canvas.said()) {
    if (text != words) continue;
    const int id = t.hitAt(r.cx(), r.cy());
    if (id != ID_NONE && n++ == nth) return t.click(id);
  }
  return false;
}
/** … what has no words, by what it says when the mouse rests on it. */
template <typename Window>
bool pressIcon(Window& t, const std::wstring& says, size_t nth = 0) {
  t.draw();
  size_t n = 0;
  for (const auto& [id, text] : t.tips) {
    if (text != says) continue;
    const Rect& r = t.tipRects[id];
    if (t.hitAt(r.cx(), r.cy()) == id && n++ == nth) return t.click(id);
  }
  return false;
}
/** Whether this can be read there now. */
template <typename Window>
bool reads(Window& t, const std::wstring& words) {
  t.draw();
  return std::any_of(t.canvas.said().begin(), t.canvas.said().end(), [&](const auto& s) { return s.first.find(words) != std::wstring::npos; });
}
/** Types into a box – one that is on the screen. */
template <typename Window>
void type(Window& t, int id, const std::wstring& text) {
  if (!t.boxShown(id)) check(false, "the box " + std::to_string(id) + " is on the screen");
  t.typed[id] = text;
}

}  // namespace ss::ui
