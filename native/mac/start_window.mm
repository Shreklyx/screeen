// Zeylu for macOS – the „Indítás és BIOS” window (start_window.h).
#import "start_window.h"

#include <map>
#include <vector>

#include "views_mac.h"

using namespace ss;
using powerwords::Page;

static const CGFloat kWide = 680, kMargin = 20, kInside = kWide - 2 * kMargin, kPress = 312;

/** yes, set, no, new (power_rules.h) – and the steps' done, now, bad. (Not the Mac's accent colour: that may be red.) */
static NSColor* stateColor(const std::string& s) {
  return s == "yes" || s == "done" ? NSColor.systemGreenColor : s == "set" ? NSColor.systemOrangeColor : s == "new" || s == "now" ? NSColor.systemBlueColor : s == "bad" ? NSColor.systemRedColor : NSColor.systemGrayColor;
}

static NSTextField* quietLabel(const std::string& text, CGFloat width) { return label(S(text), 11.5, NSFontWeightRegular, NSColor.secondaryLabelColor, width); }
static NSTextField* headOf(NSString* text) { return label(text, 13, NSFontWeightSemibold, NSColor.labelColor); }

/** A dot beside the first line of a text. */
static NSView* dotBeside(NSColor* color, CGFloat line) {
  NSView *cell = [NSView new], *dot = makeDot(color);
  sizeTo(cell, 8, line);
  [cell addSubview:dot];
  [dot.centerXAnchor constraintEqualToAnchor:cell.centerXAnchor].active = YES;
  [dot.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor].active = YES;
  return cell;
}

/** A text that wraps at this width, and has it. */
static NSTextField* column(NSTextField* l, CGFloat width) {
  l.preferredMaxLayoutWidth = width;
  sizeTo(l, width, 0);
  return l;
}

static NSStackView* leading(NSArray<NSView*>* views, CGFloat spacing) {
  NSStackView* s = vstack(views, spacing);
  s.alignment = NSLayoutAttributeLeading;
  return s;
}

/** What one part of the page says, as one text: it is built anew only when that changes. */
static std::string textOf(std::initializer_list<std::string> parts) {
  std::string s;
  for (const std::string& p : parts) s += p + "\x1f";
  return s;
}

@implementation SSStartWindow {
  Page _page;
  NSTextField *_name, *_line, *_checked, *_verdict, *_rowsHead, *_valuesHead;
  NSView *_dot, *_verdictDot;
  NSButton* _check;
  std::map<std::string, NSButton*> _press; // wake restart firmware console
  std::map<std::string, NSTextField*> _why;
  SSGroup *_way, *_wake, *_rows, *_values;
  std::map<std::string, std::string> _shown; // (each part, as it was built last)
  Json _of;                                  // what it was given last
  std::string _called;
  bool _online;
  NSAlert* _sheet;                           // the question that is being asked,
  std::string _sheetFor;                     // … before what
  NSButton *_sheetYes, *_sheetTick;
  bool _closed;
}

- (instancetype)initWithHost:(const std::string&)host {
  if (!(self = [super init])) return nil;
  _host = host;
  _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, kWide, 780)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                          backing:NSBackingStoreBuffered
                                            defer:YES];
  _window.releasedWhenClosed = NO;
  _window.delegate = self;
  _window.contentMinSize = NSMakeSize(kWide, 420);
  _window.contentMaxSize = NSMakeSize(kWide, 4000);
  _window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary; // (beside a picture over the whole screen, too)
  NSColor *plain = NSColor.labelColor, *quiet = NSColor.secondaryLabelColor;

  // which computer, whether it is there, when it was looked at
  NSImageView* icon = [NSImageView imageViewWithImage:symbol(@"desktopcomputer", 26, NSFontWeightSemibold)];
  icon.contentTintColor = NSColor.systemOrangeColor; // (the control panel's colour for the other computer)
  sizeTo(icon, 40, 34);
  _name = label(@"", 18, NSFontWeightBold, plain);
  _name.accessibilityIdentifier = @"name";
  [_name setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  _dot = makeDot(NSColor.systemGrayColor);
  _line = label(@"", 12.5, NSFontWeightRegular, plain, kInside - 52 - 16);
  _line.accessibilityIdentifier = @"line";
  NSStackView* state = hstack(@[ _dot, _line ], 8);
  NSStackView* head = hstack(@[ icon, leading(@[ _name, state ], 3) ], 12);
  _check = button(@"", @"checklist", self, @selector(pressed:));
  _check.identifier = @"check";
  _checked = label(@"", 11.5, NSFontWeightRegular, quiet);
  _checked.accessibilityIdentifier = @"checked";
  NSStackView* look = hstack(@[ _check, _checked ], 10);

  // whether its firmware can be seen from here: the first thing to know
  _verdictDot = makeDot(NSColor.systemGrayColor, 9);
  _verdict = label(@"", 13, NSFontWeightSemibold, plain, kInside - 24 - 19);
  _verdict.accessibilityIdentifier = @"verdict";
  NSStackView* verdict = hstack(@[ _verdictDot, _verdict ], 10);
  setMargins(verdict, NSEdgeInsetsMake(11, 12, 11, 12));
  SSGroup* told = [SSGroup new];
  [told setRows:@[ verdict ]];

  // what can be asked of it, and beside each why it does nothing now
  NSMutableArray<NSView*>* actions = [NSMutableArray array];
  const struct {
    const char* id;
    NSString* sym;
  } kinds[] = {{"wake", @"sunrise"}, {"restart", @"arrow.clockwise"}, {"firmware", @"cpu"}, {"console", @"display"}};
  for (const auto& k : kinds) {
    NSButton* b = button(@"", k.sym, self, @selector(pressed:));
    b.identifier = @(k.id);
    b.imageHugsTitle = YES;
    sizeTo(b, kPress, 0);
    NSTextField* why = column(quietLabel("", 100), kInside - 24 - kPress - 12);
    why.accessibilityIdentifier = [@"why-" stringByAppendingString:@(k.id)];
    _press[k.id] = b, _why[k.id] = why;
    NSStackView* row = hstack(@[ b, why ], 12);
    setMargins(row, NSEdgeInsetsMake(8, 12, 8, 12));
    [actions addObject:row];
  }
  SSGroup* asks = [SSGroup new];
  [asks setRows:actions];

  _way = [SSGroup new];
  _wake = [SSGroup new];
  _rows = [SSGroup new];
  _values = [SSGroup new];
  _rowsHead = headOf(@"Mit tud ez a gép?");
  _valuesHead = headOf(@"");

  NSStackView* all = leading(@[ head, look, told, asks, _way, _wake, _rowsHead, _rows, _valuesHead, _values ], 14);
  all.detachesHiddenViews = YES;
  [all setCustomSpacing:8 afterView:_rowsHead];
  [all setCustomSpacing:8 afterView:_valuesHead];
  [all setCustomSpacing:22 afterView:_rows];
  for (NSView* v in @[ told, asks, _way, _wake, _rows, _values ]) stretch(v, all);
  NSView* page = [SSFlipped new];
  page.translatesAutoresizingMaskIntoConstraints = NO;
  [page addSubview:all];
  NSScrollView* scroll = [NSScrollView new];
  scroll.translatesAutoresizingMaskIntoConstraints = NO;
  scroll.drawsBackground = NO;
  scroll.hasVerticalScroller = YES;
  scroll.autohidesScrollers = YES;
  scroll.documentView = page;
  NSView* content = [NSView new];
  [content addSubview:scroll];
  pin(scroll, content);
  [NSLayoutConstraint activateConstraints:@[
    [page.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor], [page.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
    [page.widthAnchor constraintEqualToConstant:kWide], [all.topAnchor constraintEqualToAnchor:page.topAnchor constant:18],
    [all.leadingAnchor constraintEqualToAnchor:page.leadingAnchor constant:kMargin], [all.widthAnchor constraintEqualToConstant:kInside],
    [all.bottomAnchor constraintEqualToAnchor:page.bottomAnchor constant:-20]
  ]];
  _window.contentView = content;
  [_window setContentSize:NSMakeSize(kWide, 780)];
  return self;
}

/* ---- what it shows */

/** This part has changed since it was built. */
- (bool)anew:(const char*)part text:(const std::string&)text {
  std::string& was = _shown[part];
  if (was == text && !was.empty()) return false;
  was = text;
  return true;
}

- (void)show:(const Json&)of name:(const std::string&)name online:(bool)online {
  if (_closed) return;
  _of = of, _called = name, _online = online;
  _page = powerwords::page(of, name, online, NSDate.date.timeIntervalSince1970 * 1000);
  const Page& p = _page;
  const std::string called = p.name.empty() ? "A másik gép" : p.name;
  _window.title = S(std::string(powerwords::kName) + " – " + called);
  _name.stringValue = S(called);
  _name.toolTip = _name.stringValue;
  _line.stringValue = S(p.line);
  setDotColor(_dot, p.there ? NSColor.systemGreenColor : online ? NSColor.systemOrangeColor : NSColor.systemGrayColor);
  _checked.stringValue = S(p.checked);
  _verdict.stringValue = S(p.verdict);
  setDotColor(_verdictDot, stateColor(p.verdictState));
  for (const powerwords::Button& b : p.buttons) {
    NSButton* press = b.id == "check" ? _check : _press.count(b.id) ? _press[b.id] : nil;
    press.title = S(b.title);
    press.enabled = b.on;
    press.toolTip = b.on ? nil : S(b.why);
    press.accessibilityHelp = press.toolTip;
    if (b.id != "check" && press) _why[b.id].stringValue = S(b.why);
  }
  [self wayRows];
  [self wakeRow];
  [self abilityRows];
  [self valueRows];
  // what the question is about cannot be done any more: nobody is to answer it
  if (_sheet && !_sheetFor.empty() && !_press[_sheetFor].enabled) [_window endSheet:_sheet.window returnCode:NSModalResponseCancel];
}

/** In front again: what was „ma” may be „tegnap” by now. */
- (void)windowDidBecomeKey:(NSNotification*)n {
  if (_of.isObject()) [self show:_of name:_called online:_online];
}

/** A restart that was asked for from here: its steps, each with its time. */
- (void)wayRows {
  const Page& p = _page;
  _way.hidden = p.wayTitle.empty();
  std::string now = textOf({p.wayTitle, p.wayNote, p.wayOver ? "1" : "", p.wayOpen ? "1" : ""});
  for (const powerwords::Step& s : p.way) now += textOf({s.time, s.text, s.kind});
  if (![self anew:"way" text:now] || _way.hidden) return;
  NSMutableArray<NSView*>* lines = [NSMutableArray arrayWithObject:label(S(p.wayTitle), 13.5, NSFontWeightBold, NSColor.labelColor)];
  for (const powerwords::Step& s : p.way) {
    NSTextField* time = label(S(s.time), 11.5, NSFontWeightRegular, NSColor.secondaryLabelColor);
    time.font = [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightSemibold];
    sizeTo(time, 58, 0);
    NSTextField* text = column(label(S(s.text), 12.5, NSFontWeightRegular, s.kind == "bad" ? NSColor.systemRedColor : NSColor.labelColor, 100), kInside - 24 - 58 - 8 - 16);
    NSStackView* line = hstack(@[ time, dotBeside(stateColor(s.kind), 16), text ], 8);
    line.alignment = NSLayoutAttributeTop;
    [lines addObject:line];
  }
  if (!p.wayNote.empty()) [lines addObject:column(quietLabel(p.wayNote, 100), kInside - 24)];
  NSMutableArray<NSView*>* after = [NSMutableArray array];
  if (p.wayOpen) {
    NSButton* open = button(@"Asztal megnyitása", @"display", self, @selector(pressed:));
    open.identifier = @"open";
    open.bezelColor = NSColor.controlAccentColor;
    [after addObject:open];
  }
  if (p.wayOver) {
    NSButton* done = button(@"Rendben", nil, self, @selector(pressed:));
    done.identifier = @"done";
    done.toolTip = @"Eltünteti ezeket a lépéseket";
    [after addObject:done];
  }
  if (after.count) [lines addObject:hstack(after, 8)];
  NSStackView* card = leading(lines, 7);
  [card setCustomSpacing:9 afterView:lines[0]];
  setMargins(card, NSEdgeInsetsMake(12, 12, 12, 12));
  [_way setRows:@[ card ]];
}

- (void)wakeRow {
  const Page& p = _page;
  _wake.hidden = p.wake.empty();
  if (![self anew:"wake" text:textOf({p.wake, p.wakeBad ? "1" : ""})] || _wake.hidden) return;
  NSImageView* icon = [NSImageView imageViewWithImage:symbol(p.wakeBad ? @"exclamationmark.triangle.fill" : @"sunrise", 14)];
  icon.contentTintColor = p.wakeBad ? NSColor.systemOrangeColor : NSColor.secondaryLabelColor;
  sizeTo(icon, 22, 18);
  NSTextField* text = column(label(S(p.wake), 12.5, NSFontWeightRegular, NSColor.labelColor, 100), kInside - 24 - 30);
  text.accessibilityIdentifier = @"wake-text";
  NSStackView* row = hstack(@[ icon, text ], 8);
  setMargins(row, NSEdgeInsetsMake(10, 12, 10, 12));
  [_wake setRows:@[ row ]];
}

- (void)abilityRows {
  const Page& p = _page;
  _rows.hidden = _rowsHead.hidden = p.rows.empty();
  std::string now;
  for (const powerwords::Row& r : p.rows) now += textOf({r.id, r.title, r.state, r.badge, r.why});
  if (![self anew:"rows" text:now] || _rows.hidden) return;
  NSMutableArray<NSView*>* rows = [NSMutableArray array];
  for (const powerwords::Row& r : p.rows) {
    NSTextField* badge = label(S(r.badge), 12, NSFontWeightSemibold, r.state == "no" ? NSColor.secondaryLabelColor : stateColor(r.state));
    badge.alignment = NSTextAlignmentRight;
    sizeTo(badge, 138, 0);
    NSStackView* text = leading(@[ label(S(r.title), 13, NSFontWeightSemibold, NSColor.labelColor), column(quietLabel(r.why, 100), kInside - 24 - 18 - 148) ], 2);
    NSStackView* row = hstack(@[ makeDot(stateColor(r.state)), text, badge ], 10);
    setMargins(row, NSEdgeInsetsMake(8, 12, 8, 12));
    row.accessibilityIdentifier = S("row-" + r.id);
    [rows addObject:row];
  }
  [_rows setRows:rows];
}

- (void)valueRows {
  const Page& p = _page;
  _values.hidden = _valuesHead.hidden = p.values.empty();
  _valuesHead.stringValue = S(p.valuesTitle);
  std::string now;
  for (const powerwords::Value& v : p.values) now += textOf({v.name, v.value, v.from});
  if (![self anew:"values" text:now] || _values.hidden) return;
  NSMutableArray<NSView*>* rows = [NSMutableArray array];
  for (const powerwords::Value& v : p.values) {
    NSTextField* name = column(label(S(v.name), 12, NSFontWeightRegular, NSColor.secondaryLabelColor, 100), 170);
    NSTextField* value = column(label(S(v.value), 12.5, NSFontWeightSemibold, NSColor.labelColor, 100), 262);
    value.selectable = YES;
    NSTextField* from = label(S(v.from), 11, NSFontWeightRegular, NSColor.secondaryLabelColor);
    from.toolTip = from.stringValue;
    from.alignment = NSTextAlignmentRight;
    sizeTo(from, kInside - 24 - 170 - 262 - 20, 0);
    NSStackView* row = hstack(@[ name, value, from ], 10);
    row.alignment = NSLayoutAttributeFirstBaseline;
    setMargins(row, NSEdgeInsetsMake(6, 12, 6, 12));
    [rows addObject:row];
  }
  [_values setRows:rows];
}

/* ---- what is pressed */

- (void)tell:(const std::string&)what near:(bool)near {
  if (self.onAction) self.onAction(what, near);
}

- (void)pressed:(NSButton*)b {
  const std::string what = U(b.identifier);
  if (what == "restart" || what == "firmware") return [self askBefore:what];
  [self tell:what near:false];
}

/** Nothing of the other computer's is ended before it was read and answered here. */
- (void)askBefore:(const std::string&)what {
  if (_sheet || _closed) return;
  const powerwords::Question q = powerwords::question(what, _page);
  NSAlert* a = [NSAlert new];
  a.messageText = S(q.title);
  a.informativeText = S(q.text);
  a.icon = symbol(what == "firmware" ? @"cpu" : @"arrow.clockwise", 30, NSFontWeightSemibold);
  _sheetYes = [a addButtonWithTitle:S(q.yes)];
  _sheetYes.keyEquivalent = @""; // (Return, pressed for something else, is no answer to this)
  [a addButtonWithTitle:S(q.no)].keyEquivalent = @"\x1b";
  _sheetTick = nil;
  if (!q.tick.empty()) {
    _sheetTick = [NSButton checkboxWithTitle:S(q.tick) target:self action:@selector(ticked)];
    [_sheetTick sizeToFit];
    a.accessoryView = _sheetTick;
    _sheetYes.enabled = NO;
  }
  _sheet = a;
  _sheetFor = what;
  __weak SSStartWindow* weak = self;
  [a beginSheetModalForWindow:_window completionHandler:^(NSModalResponse r) {
    SSStartWindow* me = weak;
    if (!me) return;
    const bool near = me->_sheetTick.state == NSControlStateValueOn;
    const std::string asked = me->_sheetFor;
    me->_sheet = nil, me->_sheetYes = me->_sheetTick = nil;
    me->_sheetFor.clear();
    if (r == NSAlertFirstButtonReturn && !me->_closed) [me tell:asked near:near];
  }];
}

- (void)ticked {
  _sheetYes.enabled = _sheetTick.state == NSControlStateValueOn;
}

/* ---- the window */

- (void)open {
  if (!_window.visible) [_window center];
  if (_window.miniaturized) [_window deminiaturize:nil];
  [_window makeKeyAndOrderFront:nil];
}

- (void)close {
  if (!_closed) [_window close];
}

- (void)windowWillClose:(NSNotification*)n {
  if (_closed) return;
  _closed = true;
  if (_sheet) [_window endSheet:_sheet.window returnCode:NSModalResponseCancel];
  if (self.onClosed) self.onClosed();
}

- (void)dealloc {
  _window.delegate = nil;
}
@end
