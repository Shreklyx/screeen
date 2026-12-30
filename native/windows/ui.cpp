// The Windows app's canvas: Direct2D and DirectWrite (what is drawn with it: look.cpp, widgets.cpp, shell*.cpp).
#include "ui.h"

#include <wincodec.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace ss::ui {

namespace {
/** Wine draws gradient brushes without their transparency: there, plainer stand-ins. */
bool isWine() {
  static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
  return wine;
}
D2D1_COLOR_F d2d(const Color& c, float alpha) { return D2D1::ColorF(c.r, c.g, c.b, std::clamp(c.a * alpha, 0.0f, 1.0f)); }
D2D1_ROUNDED_RECT rr(const Rect& r, float radius) { return D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), radius, radius); }
D2D1_RECT_F rf(const Rect& r) { return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h); }
}  // namespace

Canvas::Canvas() {
  D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf());
  DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
  // the first of these the system has (Windows 11, Windows 10, then anything sensible)
  family_ = L"Segoe UI";
  mono_ = L"Consolas";
  ComPtr<IDWriteFontCollection> fonts;
  if (dwrite_ && SUCCEEDED(dwrite_->GetSystemFontCollection(&fonts, FALSE))) {
    auto first = [&](std::initializer_list<const wchar_t*> names, std::wstring& out) {
      for (const wchar_t* name : names) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists) {
          out = name;
          return;
        }
      }
    };
    first({L"Segoe UI Variable Text", L"Segoe UI", L"Tahoma", L"Arial", L"Liberation Sans", L"DejaVu Sans"}, family_);
    first({L"Cascadia Mono", L"Consolas", L"Liberation Mono", L"DejaVu Sans Mono", L"Courier New"}, mono_);
  }
  if (factory_) {
    D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory_->CreateStrokeStyle(p, nullptr, 0, round_.GetAddressOf());
  }
}

Canvas::~Canvas() = default;

bool Canvas::begin(HWND wnd, float dpi) {
  if (!factory_) return false;
  RECT rc;
  GetClientRect(wnd, &rc);
  const D2D1_SIZE_U size = D2D1::SizeU(UINT32(std::max<LONG>(1, rc.right)), UINT32(std::max<LONG>(1, rc.bottom)));
  if (!window_ || wnd != wnd_) {
    lose();
    wnd_ = wnd;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(factory_->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(wnd, size, D2D1_PRESENT_OPTIONS_NONE), window_.GetAddressOf()))) return false;
    target_ = window_.Get();
    target_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), brush_.GetAddressOf());
  } else {
    D2D1_SIZE_U now = window_->GetPixelSize();
    if (now.width != size.width || now.height != size.height) window_->Resize(size);
  }
  start(size, dpi);
  return true;
}

bool Canvas::begin(HDC dc, int w, int h, float dpi) {
  if (!factory_) return false;
  if (!bitmap_) {
    lose();
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    if (FAILED(factory_->CreateDCRenderTarget(&props, bitmap_.GetAddressOf()))) return false;
    target_ = bitmap_.Get();
    target_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), brush_.GetAddressOf());
  }
  const RECT all{0, 0, w, h};
  if (FAILED(bitmap_->BindDC(dc, &all))) return false;
  start(D2D1::SizeU(UINT32(w), UINT32(h)), dpi);
  target_->Clear(D2D1::ColorF(0, 0, 0, 0));
  return true;
}

void Canvas::start(D2D1_SIZE_U size, float dpi) {
  dpi_ = dpi;
  target_->SetDpi(dpi, dpi);
  width_ = float(size.width) * 96.0f / dpi;
  height_ = float(size.height) * 96.0f / dpi;
  alpha_.assign(1, 1.0f);
  transforms_.assign(1, D2D1::Matrix3x2F::Identity());
  target_->BeginDraw();
  target_->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Canvas::lose() {
  target_.Reset();
  window_.Reset();
  bitmap_.Reset();
  brush_.Reset();
  icons_.clear();
}

void Canvas::end() {
  if (!target_) return;
  last_ = target_->EndDraw();
  if (last_ == HRESULT(D2DERR_RECREATE_TARGET)) lose();
}

void Canvas::resized() {
  if (!window_ || !wnd_) return;
  RECT rc;
  GetClientRect(wnd_, &rc);
  window_->Resize(D2D1::SizeU(UINT32(std::max<LONG>(1, rc.right)), UINT32(std::max<LONG>(1, rc.bottom))));
}

ID2D1SolidColorBrush* Canvas::brush(const Color& c) {
  brush_->SetColor(d2d(c, alpha_.back()));
  return brush_.Get();
}

void Canvas::clear(const Color& c) { target_->Clear(d2d(c, 1)); }

void Canvas::fillRect(const Rect& r, const Color& c) { target_->FillRectangle(rf(r), brush(c)); }

void Canvas::fillRound(const Rect& r, float radius, const Color& c) { target_->FillRoundedRectangle(rr(r, radius), brush(c)); }

void Canvas::strokeBox(const Rect& r, float radius, const Color& c, float width) { target_->DrawRoundedRectangle(rr(r, radius), brush(c), width); }

void Canvas::fillCircle(float cx, float cy, float radius, const Color& c) { target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush(c)); }

void Canvas::strokeOval(float cx, float cy, float rx, float ry, const Color& c, float width) {
  target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), brush(c), width, round_.Get());
}

void Canvas::line(float x1, float y1, float x2, float y2, const Color& c, float width) {
  target_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush(c), width, round_.Get());
}

void Canvas::path(const std::vector<Point>& points, bool closed, const Color& c, float width) {
  ComPtr<ID2D1PathGeometry> path;
  ComPtr<ID2D1GeometrySink> sink;
  if (points.size() < 2 || FAILED(factory_->CreatePathGeometry(path.GetAddressOf())) || FAILED(path->Open(sink.GetAddressOf()))) return;
  sink->BeginFigure(D2D1::Point2F(points[0].x, points[0].y), width > 0 ? D2D1_FIGURE_BEGIN_HOLLOW : D2D1_FIGURE_BEGIN_FILLED);
  for (size_t i = 1; i < points.size(); i++) sink->AddLine(D2D1::Point2F(points[i].x, points[i].y));
  sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
  sink->Close();
  if (width > 0) target_->DrawGeometry(path.Get(), brush(c), width, round_.Get());
  else target_->FillGeometry(path.Get(), brush(c));
}

void Canvas::stroke(const std::vector<Point>& points, bool closed, const Color& c, float width) { path(points, closed, c, width); }
void Canvas::fill(const std::vector<Point>& points, const Color& c) { path(points, true, c, 0); }

void Canvas::verticalGradient(const Rect& r, const Color& top, const Color& bottom) {
  if (isWine() && (top.a < 1 || bottom.a < 1 || alpha_.back() < 1)) return fillRect(r, mix(top, bottom, 0.5f));
  D2D1_GRADIENT_STOP stops[2] = {{0, d2d(top, alpha_.back())}, {1, d2d(bottom, alpha_.back())}};
  ComPtr<ID2D1GradientStopCollection> coll;
  ComPtr<ID2D1LinearGradientBrush> g;
  if (FAILED(target_->CreateGradientStopCollection(stops, 2, coll.GetAddressOf())) ||
      FAILED(target_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.x, r.y), D2D1::Point2F(r.x, r.bottom())), coll.Get(), g.GetAddressOf())))
    return fillRect(r, top);
  target_->FillRectangle(rf(r), g.Get());
}

IDWriteTextFormat* Canvas::format(float size, int weight, bool mono) {
  weight = weight < 600 ? 600 : weight; // every text semibold at least (the app's look)
  int key = (int(size * 10) * 1000 + weight) * 2 + (mono ? 1 : 0);
  auto it = formats_.find(key);
  if (it != formats_.end()) return it->second.Get();
  ComPtr<IDWriteTextFormat> f;
  dwrite_->CreateTextFormat((mono ? mono_ : family_).c_str(), nullptr, DWRITE_FONT_WEIGHT(weight), DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"hu-hu",
                            f.GetAddressOf());
  formats_[key] = f;
  return f.Get();
}

float Canvas::text(const std::wstring& s, const Rect& r, float size, int weight, const Color& c, Align align, bool vcenter, bool wrap) {
  if (s.empty() || !dwrite_) return 0;
  IDWriteTextFormat* f = format(size, weight);
  if (!f) return 0;
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(dwrite_->CreateTextLayout(s.c_str(), UINT32(s.size()), f, std::max(1.0f, r.w), std::max(1.0f, r.h), layout.GetAddressOf()))) return 0;
  layout->SetTextAlignment(align == Center ? DWRITE_TEXT_ALIGNMENT_CENTER : align == Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
  layout->SetParagraphAlignment(vcenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
  layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
  if (!wrap) {
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(f, ellipsis.GetAddressOf()))) {
      DWRITE_TRIMMING t = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      layout->SetTrimming(&t, ellipsis.Get());
    }
  }
  target_->DrawTextLayout(D2D1::Point2F(r.x, r.y), layout.Get(), brush(c), D2D1_DRAW_TEXT_OPTIONS_NONE);
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  return m.height;
}

float Canvas::measure(const std::wstring& s, float size, int weight, float maxWidth, float* height) {
  if (height) *height = 0;
  if (s.empty() || !dwrite_) return 0;
  IDWriteTextFormat* f = format(size, weight);
  ComPtr<IDWriteTextLayout> layout;
  if (!f || FAILED(dwrite_->CreateTextLayout(s.c_str(), UINT32(s.size()), f, maxWidth, 100000, layout.GetAddressOf()))) return 0;
  layout->SetWordWrapping(maxWidth < 99999 ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  if (height) *height = m.height;
  return m.widthIncludingTrailingWhitespace;
}

float Canvas::monoText(const std::wstring& s, const Rect& r, float size, int weight, const Color& c, Align align) {
  if (s.empty() || !dwrite_) return 0;
  IDWriteTextFormat* f = format(size, weight, true);
  ComPtr<IDWriteTextLayout> layout;
  if (!f || FAILED(dwrite_->CreateTextLayout(s.c_str(), UINT32(s.size()), f, std::max(1.0f, r.w), std::max(1.0f, r.h), layout.GetAddressOf()))) return 0;
  layout->SetTextAlignment(align == Center ? DWRITE_TEXT_ALIGNMENT_CENTER : align == Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
  layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  target_->DrawTextLayout(D2D1::Point2F(r.x, r.y), layout.Get(), brush(c), D2D1_DRAW_TEXT_OPTIONS_NONE);
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  return m.width;
}

void Canvas::appIcon(const Rect& r) {
  // the icon at the size it shows in pixels: Windows picks the best image of the .ico and scales it
  int size = std::max(16, int(std::lround(r.w * dpi_ / 96.0f)));
  ComPtr<ID2D1Bitmap>& bitmap = icons_[size];
  if (!bitmap) {
    HICON icon = HICON(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> source;
    ComPtr<IWICFormatConverter> premultiplied;
    if (icon && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
        SUCCEEDED(wic->CreateBitmapFromHICON(icon, &source)) && SUCCEEDED(wic->CreateFormatConverter(&premultiplied)) &&
        SUCCEEDED(premultiplied->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
      target_->CreateBitmapFromWicBitmap(premultiplied.Get(), nullptr, bitmap.GetAddressOf());
    if (icon) DestroyIcon(icon);
    if (!bitmap) {
      icons_.erase(size);
      return;
    }
  }
  target_->DrawBitmap(bitmap.Get(), rf(r), std::clamp(alpha_.back(), 0.0f, 1.0f), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

void Canvas::pushAlpha(float a) { alpha_.push_back(alpha_.back() * a); }
void Canvas::popAlpha() {
  if (alpha_.size() > 1) alpha_.pop_back();
}

void Canvas::applyTransform() {
  if (target_) target_->SetTransform(transforms_.back()); // (while measuring there may be none yet)
}

void Canvas::pushTranslate(float dx, float dy) {
  transforms_.push_back(D2D1::Matrix3x2F::Translation(dx, dy) * transforms_.back());
  applyTransform();
}

void Canvas::popTranslate() {
  if (transforms_.size() > 1) transforms_.pop_back();
  applyTransform();
}

void Canvas::pushScale(float k, float cx, float cy) {
  transforms_.push_back(D2D1::Matrix3x2F::Scale(k, k, D2D1::Point2F(cx, cy)) * transforms_.back());
  applyTransform();
}

void Canvas::popScale() { popTranslate(); }

void Canvas::pushClip(const Rect& r) { target_->PushAxisAlignedClip(rf(r), D2D1_ANTIALIAS_MODE_ALIASED); }
void Canvas::popClip() { target_->PopAxisAlignedClip(); }

}  // namespace ss::ui
