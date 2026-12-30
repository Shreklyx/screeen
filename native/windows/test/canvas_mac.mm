// The tests' canvas (ui.h): what the Windows app draws, drawn on a Mac into a picture – its screens can be seen and measured
// where no Windows is. The letters are the Mac's own, set as tall as Segoe UI's lines are; `wider` stretches them, to show
// what would not fit with wider ones. How it looks on Windows only Windows shows (--ui-shot).
#include "ui.h"

#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace ss::ui {

namespace {
constexpr float kLine = 1.33f, kAscent = 1.079f; // Segoe UI's, to its size

template <typename T>
struct Held { // (Core Foundation's things, let go at the end)
  T ref = nullptr;
  explicit Held(T r) : ref(r) {}
  Held(Held&& o) noexcept : ref(o.ref) { o.ref = nullptr; }
  Held(const Held&) = delete;
  Held& operator=(const Held&) = delete;
  ~Held() {
    if (ref) CFRelease(ref);
  }
  operator T() const { return ref; }
};

NSString* ns(const std::wstring& s) {
  return [[NSString alloc] initWithBytes:s.data() length:s.size() * sizeof(wchar_t) encoding:NSUTF32LittleEndianStringEncoding] ?: @"";
}
CGRect cg(const Rect& r) { return CGRectMake(r.x, r.y, r.w, r.h); }
}  // namespace

struct Canvas::Picture {
  CGContextRef ctx = nullptr;
  float wider = 1, scale = 1;
  int depth = 0; // translations, scales and clips not taken back yet
  std::vector<std::wstring> cut;
  std::vector<std::pair<std::wstring, Rect>> said;
  std::map<int, id> fonts;

  ~Picture() {
    if (ctx) CGContextRelease(ctx);
  }

  CTFontRef font(float size, int weight, bool mono) {
    weight = weight < 600 ? 600 : weight; // (every text semibold at least: the app's look)
    const int key = ((int(size * 10) * 1000 + weight) * 2 + (mono ? 1 : 0)) * 100 + int(std::lround((wider - 1) * 100));
    __strong id& f = fonts[key];
    if (!f) {
      const NSFontWeight w = weight >= 700 ? NSFontWeightBold : NSFontWeightSemibold;
      NSFont* plain = mono ? [NSFont monospacedSystemFontOfSize:size weight:w] : [NSFont systemFontOfSize:size weight:w];
      const CGAffineTransform stretch = CGAffineTransformMakeScale(wider, 1);
      f = CFBridgingRelease(CTFontCreateCopyWithAttributes((__bridge CTFontRef)plain, size, wider == 1 ? nullptr : &stretch, nullptr));
    }
    return (__bridge CTFontRef)f;
  }

  NSAttributedString* set(const std::wstring& s, float size, int weight, bool mono, const Color& c) {
    NSColor* color = [NSColor colorWithSRGBRed:c.r green:c.g blue:c.b alpha:c.a];
    return [[NSAttributedString alloc] initWithString:ns(s) attributes:@{
      (__bridge NSString*)kCTFontAttributeName : (__bridge id)font(size, weight, mono),
      (__bridge NSString*)kCTForegroundColorAttributeName : (__bridge id)color.CGColor,
    }];
  }

  /** The lines it takes: broken where they are full (`width` < 0: only where the text says so). */
  std::vector<Held<CTLineRef>> lines(NSAttributedString* text, double width) {
    std::vector<Held<CTLineRef>> out;
    const Held<CTTypesetterRef> setter(CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)text));
    const CFIndex all = CFIndex(text.length);
    for (CFIndex at = 0; at < all;) {
      CFIndex n = CTTypesetterSuggestLineBreak(setter, at, width < 0 ? 1e7 : width);
      if (n <= 0) n = all - at;
      out.emplace_back(CTTypesetterCreateLine(setter, CFRangeMake(at, n)));
      at += n;
    }
    if ([text.string hasSuffix:@"\n"]) out.emplace_back(CTTypesetterCreateLine(setter, CFRangeMake(all - 1, 1))); // (… and an empty one)
    return out;
  }

  static double widthOf(CTLineRef line) { return CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr); }

  void color(const Color& c, float alpha, bool line) {
    const CGFloat a = std::clamp(c.a * alpha, 0.0f, 1.0f);
    if (line) CGContextSetRGBStrokeColor(ctx, c.r, c.g, c.b, a);
    else CGContextSetRGBFillColor(ctx, c.r, c.g, c.b, a);
  }

  /** … a path filled, or drawn along. */
  void draw(CGPathRef path, const Color& c, float alpha, float width) {
    color(c, alpha, width > 0);
    CGContextAddPath(ctx, path);
    if (width > 0) {
      CGContextSetLineWidth(ctx, width);
      CGContextStrokePath(ctx);
    } else {
      CGContextFillPath(ctx);
    }
  }

  float write(const std::wstring& s, const Rect& r, float size, int weight, bool mono, Color c, float alpha, Align align, bool vcenter, bool wrap) {
    c.a = std::clamp(c.a * alpha, 0.0f, 1.0f);
    std::vector<Held<CTLineRef>> all = lines(set(s, size, weight, mono, c), wrap ? std::max(1.0f, r.w) : -1);
    if (ctx && c.a > 0.05f) { // (on the picture, in its own units: moved and scaled as it is drawn)
      const CGRect on = CGRectApplyAffineTransform(cg(r), CGContextGetCTM(ctx)); // (from the bottom up, in pixels)
      const double units = scale, tall = CGBitmapContextGetHeight(ctx) / units;
      said.push_back({s, {float(on.origin.x / units), float(tall - (on.origin.y + on.size.height) / units), float(on.size.width / units), float(on.size.height / units)}});
    }
    const float height = float(all.size()) * size * kLine;
    if (wrap && height > r.h + 3) cut.push_back(s);
    float y = vcenter ? r.y + (r.h - height) / 2 : r.y;
    for (const Held<CTLineRef>& whole : all) {
      const bool over = !wrap && widthOf(whole) - CTLineGetTrailingWhitespaceWidth(whole) > r.w + 0.5;
      Held<CTLineRef> shorter(nullptr);
      if (over) {
        cut.push_back(s);
        const Held<CTLineRef> dots(CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)set(L"…", size, weight, mono, c)));
        shorter.ref = CTLineCreateTruncatedLine(whole, std::max(1.0f, r.w), kCTLineTruncationEnd, dots);
      }
      CTLineRef line = over ? shorter.ref : whole.ref;
      if (line && ctx) {
        const double w = widthOf(line) - CTLineGetTrailingWhitespaceWidth(line);
        const double x = align == Center ? r.x + (r.w - w) / 2 : align == Right ? r.right() - w : r.x;
        CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1, -1));
        CGContextSetTextPosition(ctx, x, y + size * kAscent);
        CTLineDraw(line, ctx);
      }
      y += size * kLine;
    }
    return height;
  }
};

Canvas::Canvas() : picture_(new Picture) {}
Canvas::~Canvas() = default;

bool Canvas::begin(float w, float h, float scale, float wider) {
  Picture& p = *picture_;
  if (p.ctx) CGContextRelease(p.ctx);
  const size_t pw = size_t(std::lround(w * scale)), ph = size_t(std::lround(h * scale));
  const Held<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
  p.ctx = CGBitmapContextCreate(nullptr, pw, ph, 8, 0, space, uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Host));
  if (!p.ctx) return false;
  CGContextTranslateCTM(p.ctx, 0, CGFloat(ph)); // (the first line is the top one)
  CGContextScaleCTM(p.ctx, scale, -scale);
  p.wider = wider;
  p.scale = scale;
  p.depth = 0;
  p.cut.clear();
  p.said.clear();
  dpi_ = 96 * scale;
  width_ = w;
  height_ = h;
  alpha_.assign(1, 1.0f);
  return true;
}

void Canvas::end() {
  if (picture_->depth == 0 && alpha_.size() == 1) return;
  fprintf(stderr, "canvas: %d transforms or clips and %zu alphas were not taken back\n", picture_->depth, alpha_.size() - 1);
  abort();
}

bool Canvas::save(const std::string& png) const {
  if (!picture_->ctx) return false;
  const Held<CGImageRef> image(CGBitmapContextCreateImage(picture_->ctx));
  NSURL* to = [NSURL fileURLWithPath:@(png.c_str())];
  const Held<CGImageDestinationRef> file(CGImageDestinationCreateWithURL((__bridge CFURLRef)to, CFSTR("public.png"), 1, nullptr));
  if (!image.ref || !file.ref) return false;
  CGImageDestinationAddImage(file, image, nullptr);
  return CGImageDestinationFinalize(file);
}

const std::vector<std::wstring>& Canvas::cut() const { return picture_->cut; }
const std::vector<std::pair<std::wstring, Rect>>& Canvas::said() const { return picture_->said; }

void Canvas::clear(const Color& c) {
  if (picture_->ctx) fillRect({0, 0, width_, height_}, {c.r, c.g, c.b, 1});
}

void Canvas::fillRect(const Rect& r, const Color& c) {
  if (!picture_->ctx) return;
  picture_->color(c, alpha_.back(), false);
  CGContextFillRect(picture_->ctx, cg(r));
}

void Canvas::fillRound(const Rect& r, float radius, const Color& c) {
  if (!picture_->ctx || r.w <= 0 || r.h <= 0) return;
  const float k = std::max(0.0f, std::min({radius, r.w / 2, r.h / 2}));
  const Held<CGPathRef> path(CGPathCreateWithRoundedRect(cg(r), k, k, nullptr));
  picture_->draw(path, c, alpha_.back(), 0);
}

void Canvas::strokeBox(const Rect& r, float radius, const Color& c, float width) {
  if (!picture_->ctx || r.w <= 0 || r.h <= 0) return;
  const float k = std::max(0.0f, std::min({radius, r.w / 2, r.h / 2}));
  const Held<CGPathRef> path(CGPathCreateWithRoundedRect(cg(r), k, k, nullptr));
  picture_->draw(path, c, alpha_.back(), width);
}

void Canvas::fillCircle(float cx, float cy, float radius, const Color& c) {
  if (!picture_->ctx) return;
  picture_->color(c, alpha_.back(), false);
  CGContextFillEllipseInRect(picture_->ctx, CGRectMake(cx - radius, cy - radius, 2 * radius, 2 * radius));
}

void Canvas::strokeOval(float cx, float cy, float rx, float ry, const Color& c, float width) {
  if (!picture_->ctx) return;
  picture_->color(c, alpha_.back(), true);
  CGContextSetLineWidth(picture_->ctx, width);
  CGContextStrokeEllipseInRect(picture_->ctx, CGRectMake(cx - rx, cy - ry, 2 * rx, 2 * ry));
}

void Canvas::line(float x1, float y1, float x2, float y2, const Color& c, float width) { stroke({{x1, y1}, {x2, y2}}, false, c, width); }

void Canvas::stroke(const std::vector<Point>& points, bool closed, const Color& c, float width) {
  if (!picture_->ctx || points.size() < 2) return;
  CGMutablePathRef path = CGPathCreateMutable();
  const Held<CGPathRef> held(path);
  CGPathMoveToPoint(path, nullptr, points[0].x, points[0].y);
  for (size_t i = 1; i < points.size(); i++) CGPathAddLineToPoint(path, nullptr, points[i].x, points[i].y);
  if (closed) CGPathCloseSubpath(path);
  CGContextSetLineCap(picture_->ctx, kCGLineCapRound);
  CGContextSetLineJoin(picture_->ctx, kCGLineJoinRound);
  picture_->draw(path, c, alpha_.back(), width);
}

void Canvas::fill(const std::vector<Point>& points, const Color& c) {
  stroke(points, true, c, 0);
}

void Canvas::verticalGradient(const Rect& r, const Color& top, const Color& bottom) {
  if (!picture_->ctx) return;
  const float a = alpha_.back();
  const CGFloat parts[8] = {top.r, top.g, top.b, top.a * a, bottom.r, bottom.g, bottom.b, bottom.a * a}, at[2] = {0, 1};
  const Held<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
  const Held<CGGradientRef> g(CGGradientCreateWithColorComponents(space, parts, at, 2));
  CGContextSaveGState(picture_->ctx);
  CGContextClipToRect(picture_->ctx, cg(r));
  CGContextDrawLinearGradient(picture_->ctx, g, CGPointMake(r.x, r.y), CGPointMake(r.x, r.bottom()), 0);
  CGContextRestoreGState(picture_->ctx);
}

float Canvas::text(const std::wstring& s, const Rect& r, float size, int weight, const Color& c, Align align, bool vcenter, bool wrap) {
  return s.empty() ? 0 : picture_->write(s, r, size, weight, false, c, alpha_.back(), align, vcenter, wrap);
}

float Canvas::measure(const std::wstring& s, float size, int weight, float maxWidth, float* height) {
  if (height) *height = 0;
  if (s.empty()) return 0;
  const std::vector<Held<CTLineRef>> all = picture_->lines(picture_->set(s, size, weight, false, {}), maxWidth < 99999 ? maxWidth : -1);
  double w = 0;
  for (const Held<CTLineRef>& line : all) w = std::max(w, Picture::widthOf(line));
  if (height) *height = float(all.size()) * size * kLine;
  return float(w);
}

float Canvas::monoText(const std::wstring& s, const Rect& r, float size, int weight, const Color& c, Align align) {
  if (s.empty()) return 0;
  picture_->write(s, r, size, weight, true, c, alpha_.back(), align, true, false);
  return float(Picture::widthOf(picture_->lines(picture_->set(s, size, weight, true, {}), -1)[0]));
}

void Canvas::appIcon(const Rect& r) {
  if (!picture_->ctx) return;
  static NSImage* const icon = [[NSImage alloc] initWithContentsOfFile:@SS_ICON];
  CGImageRef image = [icon CGImageForProposedRect:nullptr context:nil hints:nil];
  if (!image) return;
  CGContextSaveGState(picture_->ctx);
  CGContextTranslateCTM(picture_->ctx, r.x, r.bottom());
  CGContextScaleCTM(picture_->ctx, 1, -1);
  CGContextSetAlpha(picture_->ctx, std::clamp(alpha_.back(), 0.0f, 1.0f));
  CGContextSetInterpolationQuality(picture_->ctx, kCGInterpolationHigh);
  CGContextDrawImage(picture_->ctx, CGRectMake(0, 0, r.w, r.h), image);
  CGContextRestoreGState(picture_->ctx);
}

void Canvas::pushAlpha(float a) { alpha_.push_back(alpha_.back() * a); }
void Canvas::popAlpha() {
  if (alpha_.size() > 1) alpha_.pop_back();
}

void Canvas::pushTranslate(float dx, float dy) {
  picture_->depth++;
  if (!picture_->ctx) return;
  CGContextSaveGState(picture_->ctx);
  CGContextTranslateCTM(picture_->ctx, dx, dy);
}

void Canvas::popTranslate() {
  picture_->depth--;
  if (picture_->ctx) CGContextRestoreGState(picture_->ctx);
}

void Canvas::pushScale(float k, float cx, float cy) {
  picture_->depth++;
  if (!picture_->ctx) return;
  CGContextSaveGState(picture_->ctx);
  CGContextTranslateCTM(picture_->ctx, cx, cy);
  CGContextScaleCTM(picture_->ctx, k, k);
  CGContextTranslateCTM(picture_->ctx, -cx, -cy);
}

void Canvas::popScale() { popTranslate(); }

void Canvas::pushClip(const Rect& r) {
  picture_->depth++;
  if (!picture_->ctx) return;
  CGContextSaveGState(picture_->ctx);
  CGContextClipToRect(picture_->ctx, cg(r));
}

void Canvas::popClip() { popTranslate(); }

}  // namespace ss::ui
