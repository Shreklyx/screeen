// The Windows app's look: everything but the text boxes and the video is drawn with Direct2D /
// DirectWrite (rounded cards, icons, a spinner), in device-independent pixels, and every change is
// animated – a value eases towards where it should be on each frame (Anims).
//
// ui.cpp is Direct2D's part, look.cpp what is made of it (the icons, the animations) – that one, and all that draws the
// app's own screens (widgets.cpp, shell*.cpp), has no Windows in it: the tests draw them on a Mac too, on a canvas of
// their own (test/canvas_mac.mm).
#pragma once

#ifdef _WIN32
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ss::ui {

struct Color {
  float r = 0, g = 0, b = 0, a = 1;
};
constexpr Color rgb(uint32_t hex, float a = 1) { return {float((hex >> 16) & 0xFF) / 255.0f, float((hex >> 8) & 0xFF) / 255.0f, float(hex & 0xFF) / 255.0f, a}; }
Color mix(const Color& a, const Color& b, float t);
Color withAlpha(const Color& c, float a);

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  Rect inset(float dx, float dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
  Rect offset(float dx, float dy) const { return {x + dx, y + dy, w, h}; }
  float right() const { return x + w; }
  float bottom() const { return y + h; }
  float cx() const { return x + w / 2; }
  float cy() const { return y + h / 2; }
};

struct Point {
  float x = 0, y = 0;
};

enum class Icon { Monitor, Eye, Play, FullScreen, Volume, Mute, Info, Copy, Check, Back, Pause, Stop, Download, Link, Users, Lock, Sound, Close, Refresh, Bolt, Plus, Chat, Send, Headphones,
                  Sliders, Laptop, Mouse, Keyboard, Pad, Shield, Picture, User, More, Remote, Warning, Next, Folder, NewFolder, File, Drive, Up, ToLeft, ToRight, Search, Chip, Sunrise };

enum Align { Left, Center, Right };

/** Fonts: the UI face (Segoe UI Variable on Windows 11, Segoe UI before). */
enum Weight { Regular = 400, Medium = 500, Semibold = 600, Bold = 700 };

class Canvas {
 public:
  Canvas();
  ~Canvas();
#ifdef _WIN32
  /** Starts a frame for the window (creates / resizes the target as needed). */
  bool begin(HWND wnd, float dpi);
  /** Starts one in a device context with a 32-bit bitmap of w × h pixels: clear (premultiplied alpha) where nothing is drawn. */
  bool begin(HDC dc, int w, int h, float dpi);
  void resized();
  /** How the last frame ended (EndDraw's result: anything but S_OK, the frame did not show). */
  HRESULT lastResult() const { return last_; }
#else
  /** (the tests') Starts a picture of this size, `scale` pixels to each unit; every text `wider` than this computer's fonts make it. */
  bool begin(float w, float h, float scale, float wider = 1);
  bool save(const std::string& png) const;
  /** … and the texts of the last one that were cut, for want of room; and all of them, with where they stand. */
  const std::vector<std::wstring>& cut() const;
  const std::vector<std::pair<std::wstring, Rect>>& said() const;
#endif
  /** Ends it (a lost target: the next begin makes a new one). */
  void end();

  void clear(const Color& c);
  void fillRect(const Rect& r, const Color& c);
  void fillRound(const Rect& r, float radius, const Color& c);
  /** A border, inside the rectangle … */
  void strokeRound(const Rect& r, float radius, const Color& c, float width = 1);
  /** … and one whose middle is on its edge. */
  void strokeBox(const Rect& r, float radius, const Color& c, float width);
  void fillCircle(float cx, float cy, float radius, const Color& c);
  void strokeCircle(float cx, float cy, float radius, const Color& c, float width = 1);
  void strokeOval(float cx, float cy, float rx, float ry, const Color& c, float width);
  void line(float x1, float y1, float x2, float y2, const Color& c, float width = 1.5f);
  /** From point to point: a line (closed: back to the first), or the shape between them filled. */
  void stroke(const std::vector<Point>& points, bool closed, const Color& c, float width);
  void fill(const std::vector<Point>& points, const Color& c);
  void arc(float cx, float cy, float radius, float startDeg, float sweepDeg, const Color& c, float width);
  void verticalGradient(const Rect& r, const Color& top, const Color& bottom);
  void shadow(const Rect& r, float radius, float strength = 1);

  /** Draws text in r; returns the height it took. */
  float text(const std::wstring& s, const Rect& r, float size, int weight, const Color& c, Align align = Left, bool vcenter = true, bool wrap = false);
  /** The width (and height) the text needs. */
  float measure(const std::wstring& s, float size, int weight, float maxWidth = 100000, float* height = nullptr);
  /** Text in the fixed-width face (Cascadia Mono, Consolas). */
  float monoText(const std::wstring& s, const Rect& r, float size, int weight, const Color& c, Align align = Left);

  /** The app's own icon (the .exe's icon resource 1), as sharp as the screen allows. */
  void appIcon(const Rect& r);

  void icon(Icon i, float cx, float cy, float size, const Color& c, float stroke = 1.7f);

  /** Everything drawn until pop is this much more transparent / moved / clipped. */
  void pushAlpha(float a);
  void popAlpha();
  void pushTranslate(float dx, float dy);
  void popTranslate();
  void pushClip(const Rect& r);
  void popClip();
  void pushScale(float s, float cx, float cy);
  void popScale();

  float width() const { return width_; }
  float height() const { return height_; }
  /** One of the screen's own pixels, in these units. */
  float pixel() const { return 96.0f / dpi_; }

 private:
  float dpi_ = 96, width_ = 0, height_ = 0;
  std::vector<float> alpha_{1.0f};
#ifdef _WIN32
  ID2D1SolidColorBrush* brush(const Color& c);
  IDWriteTextFormat* format(float size, int weight, bool mono = false);
  void applyTransform();
  void start(D2D1_SIZE_U size, float dpi);
  void lose();
  void path(const std::vector<Point>& points, bool closed, const Color& c, float width); // (width 0: filled)
  Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
  Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target_; // one of these two
  Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> window_;
  Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> bitmap_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
  // (made by this canvas' factory: Direct2D refuses one from another factory – the whole frame)
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> round_;
  std::map<int, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formats_;
  std::map<int, Microsoft::WRL::ComPtr<ID2D1Bitmap>> icons_; // the app icon by its size in pixels (this target's)
  std::wstring family_, mono_;
  HRESULT last_ = S_OK;
  HWND wnd_ = nullptr;
  std::vector<D2D1_MATRIX_3X2_F> transforms_;
#else
  struct Picture;
  std::unique_ptr<Picture> picture_;
#endif
};

/** Values that ease towards their targets, one per key; paint() asks, the frame loop goes on while any moves. */
class Anims {
 public:
  /** Exponential approach: about `ms` to get (almost) there. */
  float to(const std::string& key, float target, float ms = 140);
  /** A spring (as the Mac's own): `responseMs` how quick, `damping` 1 – no overshoot, less – a little
   *  past and back. It has a speed of its own: a target that changes on the way keeps the motion going. */
  float spring(const std::string& key, float target, float responseMs = 380, float damping = 0.8f);
  /** A spring's speed now (units a second) – for a shape that stretches while it moves. */
  float velocity(const std::string& key) const;
  /** A push to a spring (units a second): a shake is a kick to one held at 0. */
  void kick(const std::string& key, float velocity);
  /** Sets at once (and stops it). */
  void set(const std::string& key, float value);
  float get(const std::string& key, float fallback = 0) const;
  /** Call at the start of each frame. */
  void frame(double nowMs);
  /** Something still moves (or wants frames: keepGoing()). */
  bool active() const { return moving_; }
  void keepGoing() { moving_ = true; }
  double now() const { return now_; }

 private:
  std::map<std::string, float> values_;
  std::map<std::string, float> speeds_; // (the springs')
  double now_ = 0, dt_ = 16;
  bool moving_ = false;
};

/** 0..1 → 0..1, fast then gentle. */
inline float easeOut(float t) {
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  float u = 1 - t;
  return 1 - u * u * u;
}

}  // namespace ss::ui
