#include "files_window.h"

#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <cstring>

#include "clock.h"
#include "text.h"
#include "win_parts.h"

namespace ss::ui {

namespace {

const wchar_t* kFilesClass = L"SSFiles";
const UINT_PTR kFrames = 1, kWaits = 2;

/* ---- files on the clipboard, or dragged: as Windows' file manager gives and takes them */

/** Rows of the other computer's list: only a mark for this window. No name, no path, no content goes with it. */
CLIPFORMAT farRows() {
  static const UINT f = RegisterClipboardFormatW(L"ZeyluFarRows");
  return CLIPFORMAT(f);
}
CLIPFORMAT dropEffect() {
  static const UINT f = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
  return CLIPFORMAT(f);
}

HGLOBAL memoryOf(const void* data, size_t n) {
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, n);
  void* p = mem ? GlobalLock(mem) : nullptr;
  if (!p) return nullptr;
  std::memcpy(p, data, n);
  GlobalUnlock(mem);
  return mem;
}

HGLOBAL filesOf(const std::vector<std::string>& paths) {
  std::wstring names;
  for (const std::string& p : paths) names += widen(p) + L'\0';
  names += L'\0';
  std::vector<BYTE> all(sizeof(DROPFILES) + names.size() * sizeof(wchar_t));
  DROPFILES head{};
  head.pFiles = sizeof head;
  head.fWide = TRUE;
  std::memcpy(all.data(), &head, sizeof head);
  std::memcpy(all.data() + sizeof head, names.data(), names.size() * sizeof(wchar_t));
  return memoryOf(all.data(), all.size());
}

/** What goes out of here: these files, to be copied (never moved) – or the mark. */
std::vector<std::pair<CLIPFORMAT, HGLOBAL>> outOf(const std::vector<std::string>& paths) {
  const DWORD copy = DROPEFFECT_COPY, one = 1;
  if (paths.empty()) return {{farRows(), memoryOf(&one, sizeof one)}};
  return {{CLIPFORMAT(CF_HDROP), filesOf(paths)}, {dropEffect(), memoryOf(&copy, sizeof copy)}};
}

std::vector<std::string> filesIn(HDROP drop) {
  std::vector<std::string> all;
  if (!drop) return all;
  const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
  for (UINT i = 0; i < n; i++) {
    std::wstring path(size_t(DragQueryFileW(drop, i, nullptr, 0)) + 1, L'\0');
    path.resize(DragQueryFileW(drop, i, &path[0], UINT(path.size())));
    if (!path.empty()) all.push_back(narrow(path));
  }
  return all;
}

FORMATETC formatOf(CLIPFORMAT f) { return FORMATETC{f, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }

/** … held while it is dragged. */
class Carried : public IDataObject {
 public:
  explicit Carried(std::vector<std::pair<CLIPFORMAT, HGLOBAL>> what) : what_(std::move(what)) {}
  virtual ~Carried() {
    for (const auto& w : what_)
      if (w.second) GlobalFree(w.second);
  }

  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (!out) return E_POINTER;
    *out = IsEqualIID(id, IID_IUnknown) || IsEqualIID(id, IID_IDataObject) ? static_cast<IDataObject*>(this) : nullptr;
    if (*out) AddRef();
    return *out ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs_)); }
  STDMETHODIMP_(ULONG) Release() override {
    const LONG left = InterlockedDecrement(&refs_);
    if (!left) delete this;
    return ULONG(left);
  }

  STDMETHODIMP GetData(FORMATETC* f, STGMEDIUM* m) override {
    if (!f || !m) return E_INVALIDARG;
    const HGLOBAL mem = held(*f);
    if (!mem) return DV_E_FORMATETC;
    *m = STGMEDIUM{};
    m->tymed = TYMED_HGLOBAL;
    m->hGlobal = OleDuplicateData(mem, f->cfFormat, 0);
    return m->hGlobal ? S_OK : E_OUTOFMEMORY;
  }
  STDMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return DATA_E_FORMATETC; }
  STDMETHODIMP QueryGetData(FORMATETC* f) override { return f && held(*f) ? S_OK : DV_E_FORMATETC; }
  STDMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
    if (out) out->ptd = nullptr;
    return E_NOTIMPL;
  }
  STDMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
  STDMETHODIMP EnumFormatEtc(DWORD way, IEnumFORMATETC** out) override {
    if (way != DATADIR_GET) return E_NOTIMPL;
    std::vector<FORMATETC> all;
    for (const auto& w : what_) all.push_back(formatOf(w.first));
    return SHCreateStdEnumFmtEtc(UINT(all.size()), all.data(), out);
  }
  STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
  STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
  STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

 private:
  HGLOBAL held(const FORMATETC& f) const {
    if (!(f.tymed & TYMED_HGLOBAL) || f.dwAspect != DVASPECT_CONTENT) return nullptr;
    for (const auto& w : what_)
      if (w.first == f.cfFormat) return w.second;
    return nullptr;
  }
  LONG refs_ = 1;
  std::vector<std::pair<CLIPFORMAT, HGLOBAL>> what_;
};

/** The mouse that drags: let go, it is dropped; Esc, or the window closes: not. */
class Carrier : public IDropSource {
 public:
  explicit Carrier(const FilesWindow& w) : w_(w) {}
  virtual ~Carrier() = default;
  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (!out) return E_POINTER;
    *out = IsEqualIID(id, IID_IUnknown) || IsEqualIID(id, IID_IDropSource) ? static_cast<IDropSource*>(this) : nullptr;
    if (*out) AddRef();
    return *out ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs_)); }
  STDMETHODIMP_(ULONG) Release() override {
    const LONG left = InterlockedDecrement(&refs_);
    if (!left) delete this;
    return ULONG(left);
  }
  STDMETHODIMP QueryContinueDrag(BOOL escape, DWORD keys) override {
    if (escape || w_.ending()) return DRAGDROP_S_CANCEL;
    return keys & MK_LBUTTON ? S_OK : DRAGDROP_S_DROP;
  }
  STDMETHODIMP GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

 private:
  LONG refs_ = 1;
  const FilesWindow& w_; // (the drag ends before the window does)
};

}  // namespace

/** What is dragged over the window: from its other list, or files from any program. */
class FilesDrop : public IDropTarget {
 public:
  explicit FilesDrop(FilesWindow* w) : w_(w) {}
  virtual ~FilesDrop() = default;
  void over() { w_ = nullptr; } // (the window is gone)
  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (!out) return E_POINTER;
    *out = IsEqualIID(id, IID_IUnknown) || IsEqualIID(id, IID_IDropTarget) ? static_cast<IDropTarget*>(this) : nullptr;
    if (*out) AddRef();
    return *out ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs_)); }
  STDMETHODIMP_(ULONG) Release() override {
    const LONG left = InterlockedDecrement(&refs_);
    if (!left) delete this;
    return ULONG(left);
  }

  STDMETHODIMP DragEnter(IDataObject* data, DWORD keys, POINTL at, DWORD* effect) override {
    FORMATETC f = formatOf(CLIPFORMAT(CF_HDROP));
    files_ = data && data->QueryGetData(&f) == S_OK;
    return DragOver(keys, at, effect);
  }
  STDMETHODIMP DragOver(DWORD, POINTL at, DWORD* effect) override {
    float x = 0, y = 0;
    if (w_) w_->at({at.x, at.y}, x, y);
    *effect = w_ && w_->takes(x, y, files_) ? *effect & DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (w_) UpdateWindow(w_->handle()); // (where it would go is shown at once)
    return S_OK;
  }
  STDMETHODIMP DragLeave() override {
    if (w_) w_->dragGone();
    return S_OK;
  }
  STDMETHODIMP Drop(IDataObject* data, DWORD, POINTL at, DWORD* effect) override {
    float x = 0, y = 0;
    if (w_) w_->at({at.x, at.y}, x, y);
    *effect = w_ && w_->takes(x, y, files_) ? *effect & DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (!w_) return S_OK;
    std::vector<std::string> paths;
    FORMATETC f = formatOf(CLIPFORMAT(CF_HDROP));
    STGMEDIUM m{};
    if (*effect && data && files_ && SUCCEEDED(data->GetData(&f, &m))) {
      paths = filesIn(HDROP(m.hGlobal));
      ReleaseStgMedium(&m);
    }
    if (*effect) w_->dropped(x, y, paths);
    else w_->dragGone();
    return S_OK;
  }

 private:
  LONG refs_ = 1;
  FilesWindow* w_;
  bool files_ = false;
};

/* ------------------------------------------------ the window */

std::shared_ptr<FilesWindow> FilesWindow::open(Setup s) {
  auto w = std::make_shared<FilesWindow>(std::move(s));
  if (!w->make()) return nullptr;
  w->begin();
  w->show();
  return w;
}

FilesWindow::FilesWindow(Setup s) : FilesScreen(s.host, s.name, s.own, s.home, s.ask), setup_(std::move(s)) {}

FilesWindow::~FilesWindow() { destroy(); }

bool FilesWindow::make() {
  static const bool known = [this] {
    WNDCLASSEXW c{sizeof c};
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.hInstance = setup_.inst;
    c.hIcon = c.hIconSm = LoadIconW(setup_.inst, MAKEINTRESOURCEW(1));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = CreateSolidBrush(kBgGdi);
    c.lpszClassName = kFilesClass;
    return RegisterClassExW(&c) != 0;
  }();
  if (!known) return false;
  active = false; // (until it is told)
  // over the app's window, as large as it wants where there is room
  RECT app{};
  if (setup_.beside) GetWindowRect(setup_.beside, &app);
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(setup_.beside, MONITOR_DEFAULTTOPRIMARY), &mi);
  const RECT& room = mi.rcWork;
  if (!setup_.beside) app = room;
  dpi_ = setup_.beside ? GetDpiForWindow(setup_.beside) : GetDpiForSystem();
  RECT want{0, 0, px(kFirstW), px(kFirstH)};
  const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
  AdjustWindowRectExForDpi(&want, style, FALSE, 0, dpi_);
  const int w = std::min<int>(want.right - want.left, room.right - room.left), h = std::min<int>(want.bottom - want.top, room.bottom - room.top);
  const int x = std::clamp<int>((app.left + app.right - w) / 2, room.left, room.right - w), y = std::clamp<int>((app.top + app.bottom - h) / 2, room.top, room.bottom - h);
  if (!CreateWindowExW(0, kFilesClass, L"Fájlok", style, x, y, w, h, nullptr, nullptr, setup_.inst, this)) return false;
  dpi_ = GetDpiForWindow(wnd_);
  styleTitleBar(wnd_);
  field_ = CreateSolidBrush(kFieldGdi);
  makeFont();
  for (const int id : {ID_FIND_HERE, ID_FIND_THERE, ID_FILE_NAME}) {
    HWND h2 = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10, 10, wnd_, reinterpret_cast<HMENU>(intptr_t(id)), setup_.inst, nullptr);
    if (!h2) return false;
    SendMessageW(h2, WM_SETFONT, WPARAM(font_), TRUE);
    SendMessageW(h2, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SendMessageW(h2, EM_LIMITTEXT, 255, 0);
    if (id != ID_FILE_NAME) SendMessageW(h2, EM_SETCUEBANNER, TRUE, LPARAM(cues[id].c_str()));
    SetWindowSubclass(h2, boxProc, UINT_PTR(id), DWORD_PTR(this));
    boxes_[id] = h2;
  }
  ole_ = SUCCEEDED(OleInitialize(nullptr)); // (files can be dragged with it only)
  if (ole_) {
    drop_ = new FilesDrop(this);
    if (FAILED(RegisterDragDrop(wnd_, drop_))) drop_->Release(), drop_ = nullptr;
  }
  return true;
}

void FilesWindow::show() {
  if (!wnd_) return;
  if (IsIconic(wnd_)) ShowWindow(wnd_, SW_RESTORE);
  ShowWindow(wnd_, SW_SHOW);
  SetForegroundWindow(wnd_);
}

void FilesWindow::close() {
  if (!wnd_ || ending_) return;
  setup_.onClosed = nullptr;
  if (!busy_) return destroy();
  // a menu, a drag or the folder picker is open: that ends first, and what it says then is no answer
  ending_ = true;
  ShowWindow(wnd_, SW_HIDE);
  EndMenu();
  if (const HWND over = GetLastActivePopup(wnd_); over && over != wnd_) PostMessageW(over, WM_CLOSE, 0, 0);
}

FilesWindow::Busy::~Busy() {
  if (--w.busy_ == 0 && w.ending_) w.destroy();
}

void FilesWindow::destroy() {
  const HWND wnd = std::exchange(wnd_, nullptr);
  if (drop_) {
    drop_->over();
    if (wnd) RevokeDragDrop(wnd);
    drop_->Release();
    drop_ = nullptr;
  }
  if (wnd) {
    SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
    boxes_.clear();
    DestroyWindow(wnd);
  }
  if (std::exchange(ole_, false)) OleUninitialize();
  if (font_) DeleteObject(std::exchange(font_, nullptr));
  if (field_) DeleteObject(std::exchange(field_, nullptr));
}

int FilesWindow::px(float v) const { return int(std::lround(v * float(dpi_) / 96)); }

void FilesWindow::at(POINT screen, float& x, float& y) const {
  if (wnd_) ScreenToClient(wnd_, &screen);
  x = float(screen.x) * 96 / float(dpi_), y = float(screen.y) * 96 / float(dpi_);
}

Mods FilesWindow::mods() const { return {(GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0, (GetKeyState(VK_MENU) & 0x8000) != 0}; }

void FilesWindow::makeFont() {
  const HFONT old = font_;
  font_ = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  for (const auto& [id, h] : boxes_) SendMessageW(h, WM_SETFONT, WPARAM(font_), TRUE);
  if (old) DeleteObject(old);
  placed_.clear();
}

/* ---- drawn, with the text boxes in their places */

void FilesWindow::paint() {
  if (!canvas.begin(wnd_, float(dpi_))) return;
  anim.frame(nowMs());
  draw(canvas.width(), canvas.height());
  canvas.end();
  if (canvas.lastResult() != S_OK && !std::exchange(again_, true)) redraw(); // (the graphics driver was changed: once more, on a new one)
  if (canvas.lastResult() == S_OK) again_ = false;
  placeBoxes();
  // frames while something moves; a look now and then while something waits for its time
  if (const bool m = anim.active(); m != moving_) {
    if ((moving_ = m)) SetTimer(wnd_, kFrames, 15, nullptr);
    else KillTimer(wnd_, kFrames);
  }
  if (const bool w = waits(); w != waiting_) {
    if ((waiting_ = w)) SetTimer(wnd_, kWaits, 100, nullptr);
    else KillTimer(wnd_, kWaits);
  }
}

void FilesWindow::placeBoxes() {
  for (const auto& [id, h] : boxes_) {
    const auto it = fieldRects.find(id);
    const bool shown = it != fieldRects.end() && boxShown(id);
    if (shown) {
      const Rect& r = it->second;
      const float in = id == ID_FILE_NAME ? 8.0f : 0.0f;
      TEXTMETRICW tm{};
      HDC dc = GetDC(h);
      const HGDIOBJ old = SelectObject(dc, font_);
      GetTextMetricsW(dc, &tm);
      SelectObject(dc, old);
      ReleaseDC(h, dc);
      const int x = px(r.x + in), w = px(r.w - 2 * in), tall = tm.tmHeight + 2, y = px(r.y + r.h / 2) - tall / 2;
      const RECT want{x, y, x + w, y + tall};
      if (RECT& was = placed_[id]; !EqualRect(&was, &want)) {
        was = want;
        SetWindowPos(h, nullptr, x, y, w, tall, SWP_NOZORDER | SWP_NOACTIVATE);
      }
    }
    if ((GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE ? true : false) != shown) ShowWindow(h, shown ? SW_SHOWNA : SW_HIDE);
  }
}

/* ---- what the screen wants */

std::wstring FilesWindow::boxText(int id) {
  const auto it = boxes_.find(id);
  if (it == boxes_.end()) return L"";
  std::wstring s(size_t(GetWindowTextLengthW(it->second)) + 1, L'\0');
  s.resize(size_t(GetWindowTextW(it->second, &s[0], int(s.size()))));
  return s;
}

void FilesWindow::setBox(int id, const std::wstring& text) {
  const auto it = boxes_.find(id);
  if (it == boxes_.end()) return;
  setting_ = true;
  SetWindowTextW(it->second, text.c_str());
  setting_ = false;
}

void FilesWindow::focusBox(int id) {
  if (!wnd_) return;
  const auto it = boxes_.find(id);
  if (!active) { // (what its user types elsewhere stays there: the box has the keys once this window is in front)
    if (it != boxes_.end() && back_ != id) SendMessageW(it->second, EM_SETSEL, 0, -1);
    back_ = it != boxes_.end() ? id : int(ID_NONE);
    return;
  }
  if (it == boxes_.end()) {
    SetFocus(wnd_);
    return;
  }
  InvalidateRect(wnd_, nullptr, FALSE);
  UpdateWindow(wnd_); // (it may be a question's that was asked just now: in its place first)
  SetFocus(it->second);
  SendMessageW(it->second, EM_SETSEL, 0, -1);
}

void FilesWindow::redraw() {
  if (wnd_) InvalidateRect(wnd_, nullptr, FALSE);
}

double FilesWindow::now() { return nowMs(); }

void FilesWindow::rename(const std::wstring& title) {
  if (wnd_) SetWindowTextW(wnd_, title.c_str());
}

void FilesWindow::flash() {
  if (!wnd_ || GetForegroundWindow() == wnd_) return;
  FLASHWINFO f{sizeof f, wnd_, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
  FlashWindowEx(&f);
}

int FilesWindow::menu(const std::vector<MenuItem>& items, float x, float y) {
  if (!wnd_) return 0;
  const Busy busy(*this);
  POINT p{px(x), px(y)};
  ClientToScreen(wnd_, &p);
  const int id = openMenu(wnd_, items, p);
  return ending_ ? 0 : id;
}

std::vector<std::pair<std::wstring, std::string>> FilesWindow::ownFolders() { return ui::ownFolders(); }

std::string FilesWindow::pickFolder(const std::string& from) {
  if (!wnd_) return "";
  const Busy busy(*this);
  const std::vector<std::string> chosen = pickFolders(wnd_, L"Melyik mappa látszódjon ennek a gépnek az oldalán?", L"Megnyitás", from, false);
  return ending_ || chosen.empty() ? "" : chosen[0];
}

void FilesWindow::openFolder(const std::string& path) { ui::openFolder(wnd_, path); }
void FilesWindow::reveal(const std::vector<std::string>& paths) { revealFiles(paths); }

void FilesWindow::keepFolder(const std::string& path) {
  if (setup_.onFolder) setup_.onFolder(path);
}

/* ---- the clipboard: looked at when its user pastes here (or opens the menu for it), never by itself */

static bool openClipboard(HWND wnd) {
  for (int i = 0; i < 10; i++) { // (another program may have it for a moment)
    if (OpenClipboard(wnd)) return true;
    Sleep(10);
  }
  return false;
}

void FilesWindow::copyFiles(const std::vector<std::string>& paths) {
  copied_ = 0;
  if (!wnd_ || !openClipboard(wnd_)) return;
  EmptyClipboard();
  for (const auto& [format, mem] : outOf(paths))
    if (mem && !SetClipboardData(format, mem)) GlobalFree(mem);
  CloseClipboard();
  copied_ = GetClipboardSequenceNumber();
}

bool FilesWindow::copiedHere() { return copied_ && GetClipboardSequenceNumber() == copied_; }

std::vector<std::string> FilesWindow::copiedFiles() {
  if (!wnd_ || !IsClipboardFormatAvailable(CF_HDROP) || !openClipboard(wnd_)) return {};
  const std::vector<std::string> all = filesIn(HDROP(GetClipboardData(CF_HDROP)));
  CloseClipboard();
  return all;
}

void FilesWindow::drag(const std::vector<std::string>& paths) {
  if (!wnd_ || !ole_) return;
  const Busy busy(*this);
  held_ = false; // (the drag has the mouse now)
  ReleaseCapture();
  Carried* what = new Carried(outOf(paths));
  Carrier* by = new Carrier(*this);
  DWORD effect = 0;
  DoDragDrop(what, by, DROPEFFECT_COPY, &effect); // (copied only: nothing is ever taken from where it is)
  what->Release();
  by->Release();
}

/* ------------------------------------------------ what Windows tells */

LRESULT CALLBACK FilesWindow::proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    auto* w = static_cast<FilesWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    w->wnd_ = h;
    SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(w));
  }
  auto* w = reinterpret_cast<FilesWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (!w) return DefWindowProcW(h, msg, wp, lp);
  const std::shared_ptr<FilesWindow> kept = w->weak_from_this().lock(); // (whoever holds it may let it go meanwhile)
  return w->on(msg, wp, lp);
}

LRESULT FilesWindow::on(UINT msg, WPARAM wp, LPARAM lp) {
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
      if (wp == kWaits) tick();
      redraw();
      return 0;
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
      makeFont();
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      redraw();
      return 0;
    }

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
    case WM_LBUTTONDBLCLK:
      SetCapture(h);
      held_ = true;
      down(x, y, mods(), msg == WM_LBUTTONDBLCLK ? 2 : 1);
      return 0;
    case WM_LBUTTONUP:
      if (!std::exchange(held_, false)) return 0;
      ReleaseCapture();
      up(x, y);
      return 0;
    case WM_CAPTURECHANGED: // (taken away: what was pressed is let go of outside)
      if (HWND(lp) != h && std::exchange(held_, false)) up(-1000, -1000);
      return 0;
    case WM_RBUTTONUP: rightClick(x, y); return 0;
    case WM_CONTEXTMENU: return 0; // (the key's menu is opened by the key)
    case WM_MOUSEWHEEL: {
      float sx = 0, sy = 0;
      at({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, sx, sy);
      wheel(sx, sy, float(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA);
      return 0;
    }
    case WM_SETCURSOR:
      if (LOWORD(lp) != HTCLIENT || HWND(wp) != h) break;
      SetCursor(LoadCursorW(nullptr, cursor() == Cursor::Hand ? IDC_HAND : cursor() == Cursor::Split ? IDC_SIZENS : IDC_ARROW));
      return TRUE;

    /* ---- the keys */

    case WM_KEYDOWN:
      if (wp == 'W' && mods().ctrl && !mods().alt) return PostMessageW(h, WM_CLOSE, 0, 0), 0;
      if (key(int(wp), mods())) return 0;
      break;
    case WM_SYSKEYDOWN: // (the rest is Windows' own: Alt+F4, the window's menu)
      if ((wp == VK_UP || wp == VK_F10) && key(int(wp), mods())) return 0;
      break;
    case WM_CHAR:
      if (!mods().ctrl || mods().alt) typed(wchar_t(wp)); // (AltGr is Ctrl and Alt)
      return 0;
    case WM_ACTIVATE:
      active = LOWORD(wp) != WA_INACTIVE;
      if (!active) back_ = focus;
      redraw();
      break; // (then it gets the keys)
    case WM_SETFOCUS:
      if (const auto it = boxes_.find(std::exchange(back_, ID_NONE)); it != boxes_.end() && boxShown(it->first)) SetFocus(it->second);
      return 0;
    case WM_COMMAND:
      if (HIWORD(wp) == EN_CHANGE && !setting_) boxChanged(LOWORD(wp));
      return 0;
    case WM_CTLCOLOREDIT:
      SetTextColor(HDC(wp), kTextGdi);
      SetBkColor(HDC(wp), kFieldGdi);
      return LRESULT(field_);

    case WM_CLOSE: {
      if (busy_ || ending_) return 0;
      const std::function<void()> closed = std::exchange(setup_.onClosed, nullptr);
      destroy();
      if (closed) closed();
      return 0;
    }
  }
  return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK FilesWindow::boxProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR self) {
  if (msg == WM_NCDESTROY) RemoveWindowSubclass(h, boxProc, id);
  auto* w = reinterpret_cast<FilesWindow*>(self);
  if (!w->wnd_) return DefSubclassProc(h, msg, wp, lp);
  const std::shared_ptr<FilesWindow> kept = w->weak_from_this().lock();
  if (msg == WM_KEYDOWN) {
    const Mods m = w->mods();
    if (wp == 'A' && m.ctrl && !m.alt) return SendMessageW(h, EM_SETSEL, 0, -1), 0;
    if (wp == 'W' && m.ctrl && !m.alt) return PostMessageW(w->wnd_, WM_CLOSE, 0, 0), 0;
    if (w->boxKey(int(id), int(wp), m)) return 0;
  }
  if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == 1 || wp == 10 || wp == 23)) return 0; // (no beep; 1: Ctrl+A, 23: Ctrl+W)
  if (msg == WM_SETFOCUS) w->boxFocused(int(id));
  if (msg == WM_KILLFOCUS && w->focus == int(id)) w->boxFocused(ID_NONE);
  return DefSubclassProc(h, msg, wp, lp);
}

}  // namespace ss::ui
