// Zeylu for macOS – the pieces of its windows that are classes (views_mac.h).
#import "views_mac.h"

@implementation SSFlipped
- (BOOL)isFlipped {
  return YES;
}
@end

@implementation SSGroup {
  NSStackView* _stack;
  BOOL _glass;
}
- (instancetype)init {
  if ((self = [super initWithFrame:NSZeroRect])) {
    self.translatesAutoresizingMaskIntoConstraints = NO;
    self.wantsLayer = YES;
    self.layer.cornerRadius = 12;
    self.layer.borderWidth = 1;
    _stack = vstack(@[], 0);
    // Liquid Glass under the rows on macOS 26 (before: the tinted layer below)
    Class glass = NSClassFromString(@"NSGlassEffectView");
    if (glass) {
      NSView* g = [glass new];
      @try {
        [g setValue:@(12) forKey:@"cornerRadius"];
        g.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:g];
        pin(g, self);
        [g setValue:_stack forKey:@"contentView"];
        pin(_stack, g);
        _glass = YES;
        return self;
      } @catch (NSException*) {
        [g removeFromSuperview];
      }
    }
    [self addSubview:_stack];
    pin(_stack, self);
  }
  return self;
}
- (BOOL)wantsUpdateLayer {
  return YES;
}
- (void)updateLayer {
  // the colours follow light and dark mode (updateLayer runs again when it changes)
  BOOL dark = [[self.effectiveAppearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]] isEqualToString:NSAppearanceNameDarkAqua];
  self.layer.backgroundColor = _glass ? NSColor.clearColor.CGColor : [NSColor colorWithWhite:dark ? 1 : 0 alpha:dark ? 0.075 : 0.035].CGColor;
  self.layer.borderColor = [NSColor colorWithWhite:dark ? 1 : 0 alpha:_glass ? 0.0 : dark ? 0.11 : 0.06].CGColor;
}
- (void)setRows:(NSArray<NSView*>*)rows {
  for (NSView* v in [_stack.arrangedSubviews copy]) [v removeFromSuperview];
  for (NSUInteger i = 0; i < rows.count; i++) {
    if (i) {
      NSBox* line = [NSBox new];
      line.boxType = NSBoxSeparator;
      sizeTo(line, 0, 1);
      [_stack addArrangedSubview:line];
      stretch(line, _stack, 12);
    }
    [_stack addArrangedSubview:rows[i]];
    stretch(rows[i], _stack);
  }
}
@end
