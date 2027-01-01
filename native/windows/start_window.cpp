#include "start_window.h"

#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include "clock.h"
#include "text.h"
#include "win_parts.h"

namespace ss::ui {

namespace {
const wchar_t* kStartClass = L"SSStart";
const UINT_PTR kFrames = 1;

Mods modsNow() { return {(GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0, (GetKeyState(VK_MENU) & 0x8000) != 0}; }
}  // namespace

std::shared_ptr<StartWindow> StartWindow::make(Setup s) {
  auto w = std::make_shared<StartWindow>(std::move(s));
  return w->create() ? w : nullptr;
}

bool StartWindow::create() {
  static const bool known = [this] {
    WNDCLASSEXW c{sizeof c};
    c.lpfnWndProc = proc;
    c.hInstance = setup_.inst;
    c.hIcon = c.hIconSm = LoadIconW(setup_.inst, MAKEINTRESOURCEW(1));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = CreateSolidBrush(kBgGdi);
    c.lpszClassName = kStartClass;
    return RegisterClassExW(&c) != 0;
  }();
  if (!known) return false;
  // over the app's window, as large as it wants where there is room
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(setup_.beside, MONITOR_DEFAULTTOPRIMARY), &mi);
  const RECT& room = mi.rcWork;
  RECT app = room;
  if (setup_.beside) GetWindowRect(setup_.beside, &app);
  dpi_ = setup_.beside ? GetDpiForWindow(setup_.beside) : GetDpiForSystem();
  RECT want{0, 0, px(kFirstW), px(kFirstH)};
  AdjustWindowRectExForDpi(&want, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi_);
  const int w = std::min<int>(want.right - want.left, room.right - room.left), h = std::min<int>(want.bottom - want.top, room.bottom - room.top);
  const int x = std::clamp<int>((app.left + app.right - w) / 2, room.left, room.right - w), y = std::clamp<int>((app.top + app.bottom - h) / 2, room.top, room.bottom - h);
  if (!CreateWindowExW(0, kStartClass, widen(powerwords::kName).c_str(), WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, setup_.inst, this)) return false;
  dpi_ = GetDpiForWindow(wnd_);
  styleTitleBar(wnd_);
  return true;
}

void StartWindow::front() {
  if (!wnd_) return;
  ShowWindow(wnd_, IsIconic(wnd_) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(wnd_);
}

void StartWindow::close() {
  setup_.onClosed = nullptr;
  destroy();
}

void StartWindow::destroy() {
  const HWND wnd = std::exchange(wnd_, nullptr);
  if (!wnd) return;
  SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
  DestroyWindow(wnd);
}

int StartWindow::px(float v) const { return int(std::lround(v * float(dpi_) / 96)); }

void StartWindow::paint() {
  if (!canvas.begin(wnd_, float(dpi_))) return;
  anim.frame(nowMs());
  draw(canvas.width(), canvas.height());
  canvas.end();
  if (canvas.lastResult() != S_OK && !std::exchange(again_, true)) redraw(); // (the graphics driver was changed: once more, on a new one)
  if (canvas.lastResult() == S_OK) again_ = false;
  if (const bool m = anim.active(); m != moving_) { // (frames while something moves)
    if ((moving_ = m)) SetTimer(wnd_, kFrames, 15, nullptr);
    else KillTimer(wnd_, kFrames);
  }
}

/* ---- what the screen wants */

void StartWindow::does(const std::string& what, bool attended) {
  if (const auto does = setup_.does) does(what, attended); // (a copy: it may close this window)
}

void StartWindow::redraw() {
  if (wnd_) InvalidateRect(wnd_, nullptr, FALSE);
}

void StartWindow::rename(const std::wstring& title) {
  if (wnd_) SetWindowTextW(wnd_, title.c_str());
}

double StartWindow::wall() { return double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }

/* ------------------------------------------------ what Windows tells */

LRESULT CALLBACK StartWindow::proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    auto* w = static_cast<StartWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    w->wnd_ = h;
    SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(w));
  }
  auto* w = reinterpret_cast<StartWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (!w) return DefWindowProcW(h, msg, wp, lp);
  const std::shared_ptr<StartWindow> kept = w->weak_from_this().lock(); // (whoever holds it may let it go meanwhile)
  return w->on(msg, wp, lp);
}

LRESULT StartWindow::on(UINT msg, WPARAM wp, LPARAM lp) {
  const HWND h = wnd_;
  const float k = 96.0f / float(dpi_), x = float(GET_X_LPARAM(lp)) * k, y = float(GET_Y_LPARAM(lp)) * k;
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(h, &ps);
      paint();
      EndPaint(h, &ps);
      return 0;
    }
    case WM_TIMER:
    case WM_SIZE: redraw(); return 0;
    case WM_GETMINMAXINFO: {
      RECT least{0, 0, px(kLeastW), px(kLeastH)};
      AdjustWindowRectExForDpi(&least, DWORD(GetWindowLongPtrW(h, GWL_STYLE)), FALSE, 0, dpi_);
      reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {least.right - least.left, least.bottom - least.top};
      return 0;
    }
    case WM_DPICHANGED: {
      dpi_ = HIWORD(wp);
      const RECT* r = reinterpret_cast<const RECT*>(lp);
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      redraw();
      return 0;
    }
    case WM_ACTIVATE:
      if (LOWORD(wp) != WA_INACTIVE) again(); // (another day may have begun)
      break;                                  // (then it gets the keys)

    /* ---- the mouse */

    case WM_MOUSEMOVE:
      if (!tracking_) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        tracking_ = TrackMouseEvent(&t) != FALSE;
      }
      moved(x, y);
      return 0;
    case WM_MOUSELEAVE:
      tracking_ = false;
      left();
      return 0;
    case WM_LBUTTONDOWN:
      SetCapture(h);
      held_ = true;
      down(x, y);
      return 0;
    case WM_LBUTTONUP:
      if (!std::exchange(held_, false)) return 0;
      ReleaseCapture();
      up(x, y);
      return 0;
    case WM_CAPTURECHANGED: // (taken away: what was pressed is let go of outside)
      if (HWND(lp) != h && std::exchange(held_, false)) up(-1000, -1000);
      return 0;
    case WM_MOUSEWHEEL: {
      POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(h, &p);
      wheel(float(p.x) * k, float(p.y) * k, float(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA);
      return 0;
    }
    case WM_SETCURSOR:
      if (LOWORD(lp) != HTCLIENT) break;
      SetCursor(LoadCursorW(nullptr, hand() ? IDC_HAND : IDC_ARROW));
      return TRUE;

    /* ---- the keys */

    case WM_KEYDOWN: {
      const Mods m = modsNow();
      if (wp == 'W' && m.ctrl && !m.alt) return PostMessageW(h, WM_CLOSE, 0, 0), 0;
      // (held down, a key scrolls on – but it presses once: what was asked by it is not answered by it, too)
      if ((lp & (1 << 30)) && (wp == VK_RETURN || wp == VK_SPACE)) return 0;
      if (key(int(wp), m)) return 0;
      break;
    }
    case WM_CHAR: return 0;

    case WM_CLOSE: {
      const std::function<void()> closed = std::exchange(setup_.onClosed, nullptr);
      destroy();
      if (closed) closed();
      return 0;
    }
  }
  return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace ss::ui
