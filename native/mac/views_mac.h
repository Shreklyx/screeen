// Zeylu for macOS – the small pieces its windows are built of: labels, buttons, rows and stacks (constraints, no nib), the
// springs, the glass. In a header: the app's window and the files' window (files_window.mm) look the same.
#pragma once

#import <AppKit/AppKit.h>
#import <CoreImage/CoreImage.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <string>

static inline NSString* S(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
static inline std::string U(NSString* s) { return s.UTF8String ?: ""; }

static inline NSImage* symbol(NSString* name, CGFloat size, NSFontWeight weight = NSFontWeightRegular) {
  NSImage* img = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
  if (!img) return [NSImage new];
  return [img imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:size weight:weight]] ?: img;
}

// AppKit selects the Retina representation and tints the template for the current menu bar.
static inline NSStatusItem* menuBarItem(NSString* title) {
  NSStatusItem* item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
  NSImage* image = [[NSImage imageNamed:@"MenuBarTemplate"] copy];
  if (image) image.size = NSMakeSize(18, 18);
  else image = symbol(@"display", 15);
  [image setTemplate:YES];
  item.button.image = image;
  item.button.toolTip = title;
  [item.button setAccessibilityLabel:title];
  return item;
}

/** A label; with `wrapWidth` it wraps at that width. */
static inline NSTextField* label(NSString* text, CGFloat size, NSFontWeight weight, NSColor* color, CGFloat wrapWidth = 0) {
  NSTextField* l = wrapWidth > 0 ? [NSTextField wrappingLabelWithString:text] : [NSTextField labelWithString:text];
  // every text semibold at least (the app's look)
  l.font = [NSFont systemFontOfSize:size weight:weight < NSFontWeightSemibold ? NSFontWeightSemibold : weight];
  l.textColor = color;
  l.translatesAutoresizingMaskIntoConstraints = NO;
  if (wrapWidth > 0) {
    l.preferredMaxLayoutWidth = wrapWidth;
    l.selectable = NO;
  } else {
    l.lineBreakMode = NSLineBreakByTruncatingTail;
  }
  return l;
}

static inline void pin(NSView* v, NSView* to) {
  v.translatesAutoresizingMaskIntoConstraints = NO;
  [NSLayoutConstraint activateConstraints:@[
    [v.leadingAnchor constraintEqualToAnchor:to.leadingAnchor], [v.trailingAnchor constraintEqualToAnchor:to.trailingAnchor],
    [v.topAnchor constraintEqualToAnchor:to.topAnchor], [v.bottomAnchor constraintEqualToAnchor:to.bottomAnchor]
  ]];
}

static inline NSStackView* vstack(NSArray<NSView*>* views, CGFloat spacing) {
  NSStackView* s = [NSStackView stackViewWithViews:views];
  s.orientation = NSUserInterfaceLayoutOrientationVertical;
  s.alignment = NSLayoutAttributeCenterX;
  s.spacing = spacing;
  s.translatesAutoresizingMaskIntoConstraints = NO;
  return s;
}

static inline NSStackView* hstack(NSArray<NSView*>* views, CGFloat spacing) {
  NSStackView* s = [NSStackView stackViewWithViews:views];
  s.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  s.alignment = NSLayoutAttributeCenterY;
  s.spacing = spacing;
  s.translatesAutoresizingMaskIntoConstraints = NO;
  return s;
}

/** A row's margins. (Above and below, a stack gives in as soon as one of its views is lower than another: the text would
 *  touch the edge. So each of them keeps away from it by itself, too.) */
static inline void setMargins(NSStackView* row, NSEdgeInsets m) {
  row.edgeInsets = m;
  for (NSView* v in row.arrangedSubviews) {
    NSLayoutConstraint *over = [v.topAnchor constraintGreaterThanOrEqualToAnchor:row.topAnchor constant:m.top],
                       *under = [v.bottomAnchor constraintLessThanOrEqualToAnchor:row.bottomAnchor constant:-m.bottom];
    over.priority = under.priority = NSLayoutPriorityRequired - 1;
    over.active = under.active = YES;
  }
}

/** The child as wide as the (vertical) stack, less `inset` on each side. */
static inline void stretch(NSView* child, NSStackView* stack, CGFloat inset = 0) {
  [child.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-2 * inset].active = YES;
}

static inline NSView* spacer() {
  NSView* v = [NSView new];
  v.translatesAutoresizingMaskIntoConstraints = NO;
  [v setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  [v setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
  return v;
}

static inline void sizeTo(NSView* v, CGFloat w, CGFloat h) {
  v.translatesAutoresizingMaskIntoConstraints = NO;
  if (w > 0) [v.widthAnchor constraintEqualToConstant:w].active = YES;
  if (h > 0) [v.heightAnchor constraintEqualToConstant:h].active = YES;
}

/** A fade only changes how a view looks: at 0 it still takes the clicks (see SSPassThrough, -hidePop). */
static inline void animateAlpha(NSView* v, CGFloat to, double seconds = 0.22, void (^done)(void) = nil) {
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext* ctx) {
    ctx.duration = seconds;
    ctx.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    v.animator.alphaValue = to;
  } completionHandler:done];
}

/* ---- motion: springs, as the system's own (none with "Reduce motion") */

static inline bool reduceMotion() { return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion; }

/** A spring as SwiftUI gives one: `response` seconds, `damping` 1 – no overshoot, less – a hair past. */
static inline CASpringAnimation* springAnim(NSString* keyPath, double response, double damping) {
  CASpringAnimation* a = [CASpringAnimation animationWithKeyPath:keyPath];
  double w = 2 * M_PI / response;
  a.mass = 1;
  a.stiffness = w * w;
  a.damping = 2 * damping * w;
  a.duration = a.settlingDuration;
  return a;
}

/** The view comes from `dx`, `dy` points away into place on a spring (on top of where its layout puts
 *  it: the layout is not touched). */
static inline void springIn(NSView* v, CGFloat dx, CGFloat dy, double response = 0.42, double damping = 0.78) {
  if (!v.layer || reduceMotion()) return;
  for (int axis = 0; axis < 2; axis++) {
    CGFloat from = axis ? dy : dx;
    if (from == 0) continue;
    NSString* path = axis ? @"transform.translation.y" : @"transform.translation.x";
    CASpringAnimation* a = springAnim(path, response, damping);
    a.additive = YES;
    a.fromValue = @(from);
    a.toValue = @0;
    [v.layer addAnimation:a forKey:path];
  }
}

/** From `scale` times its size back to its own on a spring, around its middle (a button toggled, the
 *  picture arriving). */
static inline void springScale(NSView* v, CGFloat scale, double response = 0.4, double damping = 0.6) {
  if (!v.layer || reduceMotion()) return;
  CGRect b = v.layer.bounds;
  CATransform3D t = CATransform3DMakeTranslation(-CGRectGetMidX(b), -CGRectGetMidY(b), 0);
  t = CATransform3DConcat(t, CATransform3DMakeScale(scale, scale, 1));
  t = CATransform3DConcat(t, CATransform3DMakeTranslation(CGRectGetMidX(b), CGRectGetMidY(b), 0));
  CASpringAnimation* a = springAnim(@"transform", response, damping);
  a.fromValue = [NSValue valueWithCATransform3D:t];
  a.toValue = [NSValue valueWithCATransform3D:v.layer.transform];
  [v.layer addAnimation:a forKey:@"springScale"];
}

/** What was wrong (a password, a code) shakes, as the Mac's login. */
static inline void shake(NSView* v) {
  if (!v.layer || reduceMotion()) return;
  CAKeyframeAnimation* a = [CAKeyframeAnimation animationWithKeyPath:@"transform.translation.x"];
  a.additive = YES;
  a.values = @[ @0, @-10, @9, @-7, @5, @-3, @1, @0 ];
  a.duration = 0.45;
  a.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
  [v.layer addAnimation:a forKey:@"shake"];
}

static inline void fade(NSView* v, double seconds = 0.22) {
  CATransition* t = [CATransition animation];
  t.type = kCATransitionFade;
  t.duration = seconds;
  t.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
  [v.layer addAnimation:t forKey:@"fade"];
}

static inline NSView* makeDot(NSColor* color, CGFloat d = 8) {
  NSView* v = [NSView new];
  v.wantsLayer = YES;
  v.layer.backgroundColor = color.CGColor;
  v.layer.cornerRadius = d / 2;
  sizeTo(v, d, d);
  return v;
}

static inline void setDotColor(NSView* dot, NSColor* color) {
  dot.layer.backgroundColor = color.CGColor;
}

static inline NSSwitch* makeSwitch(BOOL on) {
  NSSwitch* s = [NSSwitch new];
  s.state = on ? NSControlStateValueOn : NSControlStateValueOff;
  s.controlSize = NSControlSizeSmall;
  s.translatesAutoresizingMaskIntoConstraints = NO;
  return s;
}

static inline NSButton* button(NSString* title, NSString* sym, id target, SEL action) {
  NSButton* b = sym ? [NSButton buttonWithTitle:title image:symbol(sym, 13) target:target action:action] : [NSButton buttonWithTitle:title target:target action:action];
  if (sym) b.imagePosition = NSImageLeading;
  b.translatesAutoresizingMaskIntoConstraints = NO;
  return b;
}

/** A field in a question (askAll). */
static inline NSTextField* askField(NSString* placeholder, bool secret) {
  NSTextField* f = secret ? [NSSecureTextField new] : [NSTextField new];
  f.placeholderString = placeholder;
  f.accessibilityLabel = placeholder;
  return f;
}

/** A QR code of `text`: black on white whatever the window's colours, with the white edge a camera needs. nil: it cannot be made. */
static inline NSImage* qrImage(const std::string& text, CGFloat size) {
  CIFilter* f = [CIFilter filterWithName:@"CIQRCodeGenerator"];
  [f setValue:[NSData dataWithBytes:text.data() length:text.size()] forKey:@"inputMessage"];
  [f setValue:@"M" forKey:@"inputCorrectionLevel"];
  CIImage* code = f.outputImage;
  const CGFloat n = code ? code.extent.size.width : 0;
  CGImageRef dots = n >= 1 ? [[CIContext context] createCGImage:code fromRect:code.extent] : nullptr;
  if (!dots) return nil;
  const int px = int(size * 2), dot = std::max(1, int(px / (n + 8))); // (a dot is whole pixels wide)
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:px pixelsHigh:px bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                              colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
  NSGraphicsContext* g = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
  CGContextSetRGBFillColor(g.CGContext, 1, 1, 1, 1);
  CGContextFillRect(g.CGContext, CGRectMake(0, 0, px, px));
  CGContextSetInterpolationQuality(g.CGContext, kCGInterpolationNone);
  const CGFloat side = dot * n, at = std::floor((px - side) / 2);
  CGContextDrawImage(g.CGContext, CGRectMake(at, at, side, side), dots);
  [g flushGraphics];
  CGImageRelease(dots);
  rep.size = NSMakeSize(size, size);
  NSImage* img = [[NSImage alloc] initWithSize:rep.size];
  [img addRepresentation:rep];
  return img;
}

/** A day, as the page writes it ("2026. 12. 30."); 0: nothing. */
static inline NSString* dayText(double ms) {
  if (ms <= 0) return @"";
  NSDateFormatter* f = [NSDateFormatter new];
  f.locale = [NSLocale localeWithLocaleIdentifier:@"hu_HU"];
  f.dateFormat = @"yyyy. MM. dd.";
  return [f stringFromDate:[NSDate dateWithTimeIntervalSince1970:ms / 1000]];
}

/** A button with only a symbol, no bezel (on the viewer's bar). */
static inline NSButton* iconButton(NSString* sym, id target, SEL action) {
  NSButton* b = [NSButton buttonWithImage:symbol(sym, 15) target:target action:action];
  b.bordered = NO;
  sizeTo(b, 30, 28);
  return b;
}

/** One row of a settings group: the title on the left (and a line under it), the control right. */
static inline NSStackView* formRow(NSString* title, NSString* sub, NSView* control) {
  NSTextField* t = label(title, 13, NSFontWeightRegular, NSColor.labelColor);
  NSView* text = t;
  if (sub) {
    NSStackView* two = vstack(@[ t, label(sub, 11, NSFontWeightRegular, NSColor.secondaryLabelColor) ], 1);
    two.alignment = NSLayoutAttributeLeading;
    text = two;
  }
  control.translatesAutoresizingMaskIntoConstraints = NO;
  NSStackView* r = hstack(@[ text, spacer(), control ], 12);
  setMargins(r, NSEdgeInsetsMake(7, 12, 7, 12));
  [r.heightAnchor constraintGreaterThanOrEqualToConstant:40].active = YES;
  return r;
}

/** The glass under the viewer's controls: Liquid Glass on macOS 26, the HUD blur before. */
static inline NSView* glassCapsule(NSView* content, CGFloat radius) {
  Class glass = NSClassFromString(@"NSGlassEffectView");
  if (glass) {
    NSView* g = [glass new];
    @try {
      [g setValue:@(radius) forKey:@"cornerRadius"];
      [g setValue:content forKey:@"contentView"];
      g.translatesAutoresizingMaskIntoConstraints = NO;
      pin(content, g);
      return g;
    } @catch (NSException*) {
    }
  }
  NSVisualEffectView* v = [NSVisualEffectView new];
  v.material = NSVisualEffectMaterialHUDWindow;
  v.blendingMode = NSVisualEffectBlendingModeWithinWindow;
  v.state = NSVisualEffectStateActive;
  v.wantsLayer = YES;
  v.layer.cornerRadius = radius;
  v.layer.masksToBounds = YES;
  v.translatesAutoresizingMaskIntoConstraints = NO;
  [v addSubview:content];
  pin(content, v);
  return v;
}

/** Content that runs top-down (a screen's, what is scrolled). */
@interface SSFlipped : NSView
@end

/** A settings group, as in System Settings: its rows one under the other, a line between them. */
@interface SSGroup : NSView
- (void)setRows:(NSArray<NSView*>*)rows;
@end
