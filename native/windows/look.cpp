// What the app's look is made of beyond the canvas' own strokes: the icons, soft shadows, the animations. No Windows in it.
#include "ui.h"

#include <cmath>
#include <initializer_list>

namespace ss::ui {

Color mix(const Color& a, const Color& b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

Color withAlpha(const Color& c, float a) { return {c.r, c.g, c.b, c.a * a}; }

void Canvas::strokeRound(const Rect& r, float radius, const Color& c, float width) { strokeBox(r.inset(width / 2, width / 2), std::max(0.0f, radius - width / 2), c, width); }

void Canvas::strokeCircle(float cx, float cy, float radius, const Color& c, float width) { strokeOval(cx, cy, radius, radius, c, width); }

void Canvas::arc(float cx, float cy, float radius, float startDeg, float sweepDeg, const Color& c, float width) {
  // short straight pieces (every ~4°): smooth at these sizes, and drawn the same everywhere
  const int steps = std::max(2, int(std::fabs(sweepDeg) / 4.0f));
  std::vector<Point> points;
  for (int i = 0; i <= steps; i++) {
    const float a = (startDeg + sweepDeg * float(i) / float(steps)) * 3.14159265f / 180;
    points.push_back({cx + radius * std::cos(a), cy + radius * std::sin(a)});
  }
  stroke(points, false, c, width);
}

void Canvas::shadow(const Rect& r, float radius, float strength) {
  for (int i = 4; i >= 1; i--) {
    float g = float(i) * 2.5f;
    fillRound({r.x - g, r.y - g + 4, r.w + 2 * g, r.h + 2 * g}, radius + g, rgb(0x000000, 0.045f * strength));
  }
}

/** On a grid of 24 × 24 around the middle. */
void Canvas::icon(Icon i, float cx, float cy, float size, const Color& c, float width) {
  const float s = size / 24.0f;
  auto X = [&](float x) { return cx + (x - 12) * s; };
  auto Y = [&](float y) { return cy + (y - 12) * s; };
  auto L = [&](float x1, float y1, float x2, float y2) { line(X(x1), Y(y1), X(x2), Y(y2), c, width); };
  auto poly = [&](std::initializer_list<Point> pts, bool filled, bool closed) {
    std::vector<Point> at;
    for (const Point& p : pts) at.push_back({X(p.x), Y(p.y)});
    if (filled) fill(at, c);
    else stroke(at, closed, c, width);
  };
  auto box = [&](float x, float y, float w, float h, float r, bool filled) {
    const Rect b{X(x), Y(y), w * s, h * s};
    if (filled) fillRound(b, r * s, c);
    else strokeBox(b, r * s, c, width);
  };
  switch (i) {
    case Icon::Monitor:
      box(3, 4, 18, 12, 2, false);
      L(12, 16, 12, 20);
      L(8, 20, 16, 20);
      break;
    case Icon::Remote: // a computer, and the pointer that comes to it from elsewhere
      box(3, 4, 18, 12, 2, false);
      L(8, 20, 16, 20);
      poly({{9.4f, 6.8f}, {15.8f, 9.6f}, {13.1f, 10.8f}, {11.9f, 13.4f}}, true, true);
      break;
    case Icon::Eye:
      strokeOval(cx, cy, 9.5f * s, 6 * s, c, width);
      fillCircle(cx, cy, 2.6f * s, c);
      break;
    case Icon::Play: poly({{8, 5}, {19, 12}, {8, 19}}, true, true); break;
    case Icon::FullScreen:
      poly({{4, 9}, {4, 4}, {9, 4}}, false, false);
      poly({{15, 4}, {20, 4}, {20, 9}}, false, false);
      poly({{20, 15}, {20, 20}, {15, 20}}, false, false);
      poly({{9, 20}, {4, 20}, {4, 15}}, false, false);
      break;
    case Icon::Volume:
    case Icon::Sound:
    case Icon::Mute:
      poly({{3, 9}, {7, 9}, {12, 5}, {12, 19}, {7, 15}, {3, 15}}, true, true);
      if (i == Icon::Mute) {
        L(16, 9, 21, 15);
        L(21, 9, 16, 15);
      } else {
        arc(X(12), Y(12), 4.5f * s, -45, 90, c, width);
        arc(X(12), Y(12), 8 * s, -50, 100, c, width);
      }
      break;
    case Icon::Info:
      strokeCircle(cx, cy, 9.5f * s, c, width);
      fillCircle(X(12), Y(7.8f), 1.3f * s, c);
      L(12, 11, 12, 16.5f);
      break;
    case Icon::Warning:
      poly({{12, 3.2f}, {21.6f, 20}, {2.4f, 20}}, false, true);
      L(12, 9.6f, 12, 14.2f);
      fillCircle(X(12), Y(17), 1.2f * s, c);
      break;
    case Icon::Copy:
      box(8, 8, 12, 12, 2.5f, false);
      poly({{5, 15}, {5, 6.5f}, {6.5f, 5}, {15, 5}}, false, false);
      break;
    case Icon::Check: poly({{5, 12.5f}, {10, 17.5f}, {19.5f, 7}}, false, false); break;
    case Icon::Back: poly({{14, 5}, {7, 12}, {14, 19}}, false, false); break;
    case Icon::Next: poly({{10, 5}, {17, 12}, {10, 19}}, false, false); break;
    case Icon::More:
      for (float x : {5.0f, 12.0f, 19.0f}) fillCircle(X(x), Y(12), 1.9f * s, c);
      break;
    case Icon::Pause:
      box(6.5f, 5, 4, 14, 1.2f, true);
      box(13.5f, 5, 4, 14, 1.2f, true);
      break;
    case Icon::Stop: box(6, 6, 12, 12, 2.5f, true); break;
    case Icon::Download:
      L(12, 4, 12, 15);
      poly({{7, 10.5f}, {12, 15.5f}, {17, 10.5f}}, false, false);
      L(5, 20, 19, 20);
      break;
    case Icon::Link:
      box(2.5f, 8.5f, 11, 7, 3.5f, false);
      box(10.5f, 8.5f, 11, 7, 3.5f, false);
      break;
    case Icon::Users:
      strokeCircle(X(9), Y(8), 3.4f * s, c, width);
      arc(X(9), Y(20), 6 * s, 180, 180, c, width);
      strokeCircle(X(17), Y(9), 2.6f * s, c, width);
      arc(X(17.5f), Y(19.5f), 4.5f * s, 200, 140, c, width);
      break;
    case Icon::Lock:
      box(5, 11, 14, 9.5f, 2.2f, false);
      arc(X(12), Y(9.5f), 4 * s, 180, 180, c, width);
      L(8, 9.5f, 8, 11);
      L(16, 9.5f, 16, 11);
      break;
    case Icon::Close:
      L(6.5f, 6.5f, 17.5f, 17.5f);
      L(17.5f, 6.5f, 6.5f, 17.5f);
      break;
    case Icon::Refresh:
      arc(cx, cy, 7.5f * s, -80, 290, c, width);
      poly({{11.5f, 2}, {14.5f, 4.6f}, {11.2f, 7}}, false, false);
      break;
    case Icon::Bolt: poly({{13.5f, 2}, {5, 13.5f}, {11, 13.5f}, {10, 22}, {19, 10}, {13, 10}}, true, true); break;
    case Icon::Plus:
      L(12, 5, 12, 19);
      L(5, 12, 19, 12);
      break;
    case Icon::Chat: // a speech bubble
      poly({{4.5f, 5.5f}, {19.5f, 5.5f}, {19.5f, 15.5f}, {11, 15.5f}, {6.5f, 19.5f}, {6.5f, 15.5f}, {4.5f, 15.5f}}, false, true);
      break;
    case Icon::Send: // a paper plane
      poly({{3.5f, 11}, {20.5f, 4}, {14, 20.5f}, {11, 13}}, false, true);
      L(11, 13, 20.5f, 4);
      break;
    case Icon::Headphones: // a band over the head, two ear cups
      poly({{4.5f, 15}, {4.6f, 11.3f}, {5.6f, 8.4f}, {7.6f, 6.1f}, {9.6f, 5}, {12, 4.5f}, {14.4f, 5}, {16.4f, 6.1f}, {18.4f, 8.4f}, {19.4f, 11.3f}, {19.5f, 15}}, false, false);
      poly({{3.5f, 13.5f}, {7.5f, 13.5f}, {7.5f, 20}, {3.5f, 20}}, true, true);
      poly({{16.5f, 13.5f}, {20.5f, 13.5f}, {20.5f, 20}, {16.5f, 20}}, true, true);
      break;
    case Icon::Sliders: // the control panel: three sliders
      L(4, 6.5f, 20, 6.5f);
      L(4, 12, 20, 12);
      L(4, 17.5f, 20, 17.5f);
      fillCircle(X(15.5f), Y(6.5f), 2.5f * s, c);
      fillCircle(X(8.5f), Y(12), 2.5f * s, c);
      fillCircle(X(14), Y(17.5f), 2.5f * s, c);
      break;
    case Icon::Laptop: // this computer
      box(5, 5, 14, 10, 1.8f, false);
      L(2.5f, 18.8f, 21.5f, 18.8f);
      break;
    case Icon::Mouse:
      box(7, 3, 10, 18, 5, false);
      L(12, 6.5f, 12, 10);
      break;
    case Icon::Keyboard:
      box(2.5f, 6, 19, 12, 2.2f, false);
      for (float x : {6.4f, 10.1f, 13.9f, 17.6f}) fillCircle(X(x), Y(10), 1 * s, c);
      L(8, 14.2f, 16, 14.2f);
      break;
    case Icon::Pad: // a game controller: the cross, the buttons
      box(2.5f, 6.5f, 19, 11, 5.5f, false);
      L(8, 10, 8, 14);
      L(6, 12, 10, 12);
      fillCircle(X(15), Y(13.4f), 1.2f * s, c);
      fillCircle(X(17.6f), Y(10.6f), 1.2f * s, c);
      break;
    case Icon::Shield: // allowed
      poly({{12, 2.8f}, {19.5f, 5.6f}, {19.5f, 11.5f}, {17.4f, 16.6f}, {12, 21.2f}, {6.6f, 16.6f}, {4.5f, 11.5f}, {4.5f, 5.6f}}, false, true);
      poly({{8.6f, 11.8f}, {11, 14.2f}, {15.4f, 9.4f}}, false, false);
      break;
    case Icon::Picture:
      box(3, 5, 18, 14, 2.2f, false);
      fillCircle(X(8), Y(9.6f), 1.5f * s, c);
      poly({{4.6f, 16.8f}, {9.4f, 12.6f}, {12.4f, 15.2f}, {15.8f, 11.6f}, {19.4f, 15.2f}}, false, false);
      break;
    case Icon::User:
      strokeCircle(X(12), Y(8), 3.9f * s, c, width);
      arc(X(12), Y(21), 7.4f * s, 180, 180, c, width);
      break;
    case Icon::Folder:
      poly({{3, 18.5f}, {3, 6}, {4, 5}, {9, 5}, {11, 7.5f}, {20, 7.5f}, {21, 8.5f}, {21, 18.5f}, {20, 19.5f}, {4, 19.5f}}, false, true);
      break;
    case Icon::NewFolder: // … with a plus where its corner was
      poly({{13, 19.5f}, {4, 19.5f}, {3, 18.5f}, {3, 6}, {4, 5}, {9, 5}, {11, 7.5f}, {20, 7.5f}, {21, 8.5f}, {21, 12}}, false, false);
      L(18.5f, 15, 18.5f, 22);
      L(15, 18.5f, 22, 18.5f);
      break;
    case Icon::File: // a sheet with its corner folded
      poly({{14, 3}, {6.5f, 3}, {5.5f, 4}, {5.5f, 20}, {6.5f, 21}, {17.5f, 21}, {18.5f, 20}, {18.5f, 7.5f}}, false, true);
      poly({{14, 3}, {14, 7.5f}, {18.5f, 7.5f}}, false, false);
      break;
    case Icon::Drive:
      box(3, 7, 18, 10, 2.4f, false);
      L(3.6f, 12.5f, 20.4f, 12.5f);
      fillCircle(X(17.4f), Y(14.8f), 0.9f * s, c);
      break;
    case Icon::Up:
      L(12, 5, 12, 19.5f);
      poly({{6, 11}, {12, 5}, {18, 11}}, false, false);
      break;
    case Icon::ToLeft:
      L(5, 12, 19.5f, 12);
      poly({{11, 6}, {5, 12}, {11, 18}}, false, false);
      break;
    case Icon::ToRight:
      L(4.5f, 12, 19, 12);
      poly({{13, 6}, {19, 12}, {13, 18}}, false, false);
      break;
    case Icon::Search:
      strokeCircle(X(10.5f), Y(10.5f), 6.2f * s, c, width);
      L(15.2f, 15.2f, 20, 20);
      break;
    case Icon::Chip: // the computer's own, under Windows: a chip with its legs
      box(6, 6, 12, 12, 2, false);
      box(9.7f, 9.7f, 4.6f, 4.6f, 1, true);
      for (float at : {9.5f, 14.5f}) L(at, 2.8f, at, 6), L(at, 18, at, 21.2f), L(2.8f, at, 6, at), L(18, at, 21.2f, at);
      break;
    case Icon::Sunrise: // woken
      L(2.5f, 19, 21.5f, 19);
      arc(X(12), Y(19), 5 * s, 180, 180, c, width);
      L(12, 9.4f, 12, 3.4f);
      poly({{9.2f, 6}, {12, 3.2f}, {14.8f, 6}}, false, false);
      L(4.2f, 11.4f, 5.9f, 13);
      L(19.8f, 11.4f, 18.1f, 13);
      break;
  }
}

/* ------------------------------------------------ animations */

float Anims::to(const std::string& key, float target, float ms) {
  auto it = values_.find(key);
  if (it == values_.end()) {
    values_[key] = target;
    return target;
  }
  float& v = it->second;
  if (std::fabs(v - target) < 0.002f) {
    v = target;
    return v;
  }
  float k = 1.0f - std::exp(-float(dt_) / std::max(1.0f, ms / 3.0f));
  v += (target - v) * k;
  moving_ = true;
  return v;
}

float Anims::spring(const std::string& key, float target, float responseMs, float damping) {
  auto it = values_.find(key);
  if (it == values_.end()) {
    values_[key] = target;
    speeds_[key] = 0;
    return target;
  }
  float& x = it->second;
  float& v = speeds_[key];
  if (std::fabs(target - x) < 0.0005f && std::fabs(v) < 0.005f) {
    x = target;
    v = 0;
    return x;
  }
  // a damped spring, in steps of at most 4 ms (steady whatever the frame rate)
  float w = 2.0f * 3.14159265f / std::max(0.02f, responseMs / 1000.0f);
  float k = w * w, c = 2.0f * damping * w;
  for (double left = dt_ / 1000.0; left > 1e-6;) {
    float h = float(std::min(left, 0.004));
    v += (k * (target - x) - c * v) * h;
    x += v * h;
    left -= h;
  }
  moving_ = true;
  return x;
}

float Anims::velocity(const std::string& key) const {
  auto it = speeds_.find(key);
  return it == speeds_.end() ? 0.0f : it->second;
}

void Anims::kick(const std::string& key, float velocity) {
  values_.try_emplace(key, 0.0f);
  speeds_[key] += velocity;
  moving_ = true;
}

void Anims::set(const std::string& key, float value) {
  values_[key] = value;
  speeds_[key] = 0;
}

float Anims::get(const std::string& key, float fallback) const {
  auto it = values_.find(key);
  return it == values_.end() ? fallback : it->second;
}

void Anims::frame(double nowMs) {
  dt_ = now_ > 0 ? std::clamp(nowMs - now_, 1.0, 50.0) : 16.0;
  now_ = nowMs;
  moving_ = false;
}

}  // namespace ss::ui
