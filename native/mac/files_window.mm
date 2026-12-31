// Zeylu for macOS – the „Fájlok” window (files_window.h).
#import "files_window.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <map>
#include <set>
#include <vector>

#include "channel.h"
#include "disk.h"
#include "views_mac.h"

using namespace ss;
using filepanel::By;
using filepanel::Card;
using filepanel::Panel;
using filepanel::Question;
using filepanel::Row;
using filepanel::Side;

/** The other computer's rows on a pasteboard: only a mark of this window's, no path and no content. */
static NSPasteboardType const kFarRows = @"hu.mozizas.screenshare.far-rows";

static NSColor* cardColor(panel::Tone t) {
  switch (t) {
    case panel::Tone::On: return NSColor.systemGreenColor;
    case panel::Tone::Remote: return NSColor.controlAccentColor;
    case panel::Tone::Warn: return NSColor.systemOrangeColor;
    case panel::Tone::Off: break;
  }
  return NSColor.tertiaryLabelColor;
}

static bool put(NSTextField* l, const std::string& text) { // (only what changed is laid out again)
  NSString* s = S(text);
  if ([l.stringValue isEqualToString:s]) return false;
  l.stringValue = s;
  return true;
}

/** A row's picture, as the Finder has it for that kind of file (never read from the file: the other computer's are not here). */
static NSImage* iconOf(const Row& r) {
  static NSMutableDictionary<NSString*, NSImage*>* kept;
  if (!kept) kept = [NSMutableDictionary dictionary];
  const bool named = r.kind == "f" || r.kind == "x";
  NSString* key = named ? [@"." stringByAppendingString:S(r.name).pathExtension.lowercaseString] : S(r.kind);
  if (NSImage* had = kept[key]) return had;
  UTType* type = r.kind == "d" || r.kind == "p" ? UTTypeFolder
                 : r.kind == "v"                ? UTTypeVolume
                 : r.kind == "l"                ? UTTypeAliasFile
                 : key.length > 1               ? [UTType typeWithFilenameExtension:[key substringFromIndex:1]]
                                                : nil;
  NSImage* image = [[NSWorkspace.sharedWorkspace iconForContentType:type ?: UTTypeData] copy];
  image.size = NSMakeSize(18, 18);
  if (kept.count < 500) kept[key] = image;
  return image;
}

@class SSFileSide;

/** A list of files: Return and ⌘↓ open a folder, ⌘↑ goes up; copy and paste as in the Finder. */
@interface SSFileTable : NSTableView
@property(nonatomic, weak) SSFileSide* side;
@end

@interface SSFilesWindow ()
- (Panel*)model;
- (void)refresh;
- (void)copySide:(bool)toThere rows:(const std::vector<size_t>&)rows;
- (void)mark:(bool)there rows:(const std::vector<size_t>&)rows;
- (void)paste:(bool)intoThere;
- (bool)canPaste:(bool)intoThere;
- (void)newFolder:(bool)there;
- (void)chooseFolder;
- (void)reveal:(const std::vector<size_t>&)rows;
@end

/** One computer's folder: whose, where, how much room; the list; what the button below would do. */
@interface SSFileSide : NSView <NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate, NSMenuDelegate>
@property(nonatomic, readonly) SSFileTable* table;
- (instancetype)initThere:(bool)there owner:(SSFilesWindow*)owner;
- (void)show;
- (std::vector<size_t>)chosen;
- (void)openChosen;
- (void)goUp;
- (void)copyMarked;
- (void)pasteHere;
- (bool)canPaste;
- (bool)command:(NSString*)key shift:(bool)shift;
- (NSMenu*)menuForRow:(NSInteger)row;
@end

@implementation SSFileTable
- (void)keyDown:(NSEvent*)e {
  const bool cmd = e.modifierFlags & NSEventModifierFlagCommand;
  NSString* c = e.charactersIgnoringModifiers;
  const unichar k = c.length ? [c characterAtIndex:0] : 0;
  if (k == NSCarriageReturnCharacter || k == NSEnterCharacter || (cmd && k == NSDownArrowFunctionKey)) return [self.side openChosen];
  if (cmd && k == NSUpArrowFunctionKey) return [self.side goUp];
  [super keyDown:e];
}
- (BOOL)performKeyEquivalent:(NSEvent*)e {
  const NSEventModifierFlags f = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagOption | NSEventModifierFlagControl | NSEventModifierFlagShift);
  if (self.window.firstResponder == self && (f & ~NSEventModifierFlagShift) == NSEventModifierFlagCommand &&
      [self.side command:e.charactersIgnoringModifiers.lowercaseString shift:f & NSEventModifierFlagShift])
    return YES;
  return [super performKeyEquivalent:e];
}
- (void)copy:(id)sender {
  [self.side copyMarked];
}
- (void)paste:(id)sender {
  [self.side pasteHere];
}
- (BOOL)validateUserInterfaceItem:(id<NSValidatedUserInterfaceItem>)item {
  if (item.action == @selector(copy:)) return self.selectedRow >= 0;
  if (item.action == @selector(paste:)) return [self.side canPaste];
  return [super validateUserInterfaceItem:item];
}
- (NSMenu*)menuForEvent:(NSEvent*)e {
  const NSInteger row = [self rowAtPoint:[self convertPoint:e.locationInWindow fromView:nil]];
  if (row >= 0 && ![self isRowSelected:row]) [self selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(row)] byExtendingSelection:NO];
  else if (row < 0) [self deselectAll:nil];
  [self.window makeFirstResponder:self];
  return [self.side menuForRow:row];
}
@end

@implementation SSFileSide {
  __weak SSFilesWindow* _owner;
  bool _there, _showing;
  bool _fresh, _waits, _slow; // (another folder whose rows are not seen yet; the old ones are still there; for a while already)
  NSTextField *_name, *_free, *_empty, *_count, *_target;
  NSButton *_up, *_refresh, *_folder, *_copy;
  NSPopUpButton* _more;
  NSPathControl* _path;
  NSSearchField* _search;
  NSProgressIndicator* _busy;
  std::vector<Row> _rows;
  std::vector<std::string> _crumbs;
  int _revision, _opened;
  CGFloat _wide; // the list, when its columns were fitted into it
}

static NSUserInterfaceItemIdentifier const kName = @"name", kSize = @"size", kDate = @"date";

- (instancetype)initThere:(bool)there owner:(SSFilesWindow*)owner {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  _there = there;
  _owner = owner;
  _revision = -1;
  self.translatesAutoresizingMaskIntoConstraints = NO;
  NSColor *quiet = NSColor.secondaryLabelColor, *plain = NSColor.labelColor;

  NSImageView* icon = [NSImageView imageViewWithImage:symbol(there ? @"desktopcomputer" : @"laptopcomputer", 15, NSFontWeightSemibold)];
  icon.contentTintColor = there ? NSColor.systemOrangeColor : NSColor.systemGreenColor; // (the control panel's colours for the two)
  sizeTo(icon, 24, 20);
  _name = label(@"", 14, NSFontWeightBold, plain);
  _free = label(@"", 11.5, NSFontWeightRegular, quiet);
  _name.accessibilityIdentifier = there ? @"far-name" : @"near-name";
  [_name setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSStackView* head = hstack(@[ icon, _name, spacer(), _free ], 6);

  _up = iconButton(@"arrow.up", self, @selector(goUp));
  _up.toolTip = @"Egy mappával feljebb (⌘↑)";
  _path = [NSPathControl new];
  _path.pathStyle = NSPathStyleStandard;
  _path.backgroundColor = NSColor.clearColor;
  _path.target = self;
  _path.action = @selector(crumb);
  _path.focusRingType = NSFocusRingTypeNone;
  _path.translatesAutoresizingMaskIntoConstraints = NO;
  [_path setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  [_path setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  _refresh = iconButton(@"arrow.clockwise", self, @selector(refresh));
  _refresh.toolTip = @"Frissítés (⌘R)";
  _folder = iconButton(@"folder.badge.plus", self, @selector(makeFolder));
  _folder.toolTip = @"Új mappa… (⇧⌘N)";
  _more = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:YES];
  _more.bordered = NO;
  ((NSPopUpButtonCell*)_more.cell).arrowPosition = NSPopUpNoArrow;
  _more.toolTip = there ? @"További lehetőségek" : @"Más mappák, további lehetőségek";
  _more.menu.delegate = self;
  sizeTo(_more, 30, 28);
  [self menuNeedsUpdate:_more.menu];
  for (NSButton* b in @[ _up, _refresh, _folder, _more ]) b.accessibilityLabel = b.toolTip;
  NSStackView* ways = hstack(@[ _up, _path, _refresh, _folder, _more ], 2);

  _search = [NSSearchField new];
  _search.placeholderString = @"Keresés ebben a mappában és az alatta lévőkben";
  _search.sendsWholeSearchString = NO;
  _search.sendsSearchStringImmediately = NO;
  _search.target = self;
  _search.action = @selector(searched);
  _search.delegate = self;
  _search.controlSize = NSControlSizeRegular;
  _search.translatesAutoresizingMaskIntoConstraints = NO;

  _table = [SSFileTable new];
  _table.side = self;
  _table.dataSource = self;
  _table.delegate = self;
  _table.style = NSTableViewStyleFullWidth;
  _table.rowHeight = 26;
  _table.backgroundColor = NSColor.clearColor;
  _table.usesAlternatingRowBackgroundColors = NO;
  _table.allowsMultipleSelection = YES;
  _table.allowsColumnReordering = NO;
  _table.columnAutoresizingStyle = NSTableViewFirstColumnOnlyAutoresizingStyle;
  _table.target = self;
  _table.doubleAction = @selector(openClicked);
  _table.accessibilityLabel = there ? @"A másik gép fájljai" : @"Ennek a gépnek a fájljai";
  const struct {
    NSUserInterfaceItemIdentifier id;
    NSString* title;
    CGFloat width, least;
  } columns[] = {{kName, @"Név", 220, 110}, {kSize, @"Méret", 90, 60}, {kDate, @"Módosítva", 122, 80}};
  for (const auto& c : columns) {
    NSTableColumn* t = [[NSTableColumn alloc] initWithIdentifier:c.id];
    t.title = c.title;
    t.width = c.width;
    t.minWidth = c.least;
    if (c.id == kSize) t.headerCell.alignment = NSTextAlignmentRight;
    [_table addTableColumn:t];
  }
  // copied out of here, never moved: the source stays, whatever takes it
  [_table setDraggingSourceOperationMask:NSDragOperationCopy forLocal:YES];
  [_table setDraggingSourceOperationMask:NSDragOperationCopy forLocal:NO];
  [_table registerForDraggedTypes:there ? @[ NSPasteboardTypeFileURL ] : @[ kFarRows ]];
  NSScrollView* scroll = [NSScrollView new];
  scroll.translatesAutoresizingMaskIntoConstraints = NO;
  scroll.documentView = _table;
  scroll.hasVerticalScroller = YES;
  scroll.autohidesScrollers = YES;
  scroll.drawsBackground = NO;
  scroll.wantsLayer = YES;
  scroll.layer.cornerRadius = 8;
  scroll.layer.borderWidth = 1;
  scroll.layer.borderColor = [NSColor colorWithWhite:1 alpha:0.1].CGColor;
  scroll.layer.backgroundColor = [NSColor colorWithWhite:1 alpha:0.035].CGColor;

  _empty = label(@"", 12.5, NSFontWeightRegular, quiet, 260);
  _empty.alignment = NSTextAlignmentCenter;
  _busy = [NSProgressIndicator new];
  _busy.style = NSProgressIndicatorStyleSpinning;
  _busy.controlSize = NSControlSizeSmall;
  _busy.displayedWhenStopped = NO;
  _busy.translatesAutoresizingMaskIntoConstraints = NO;

  _count = label(@"", 11.5, NSFontWeightRegular, quiet);
  _copy = button(S(Panel::copyLabel(!there)), there ? @"arrow.left" : @"arrow.right", self, @selector(copyOver));
  if (!there) _copy.imagePosition = NSImageTrailing;
  _copy.accessibilityIdentifier = there ? @"copy-here" : @"copy-there";
  _target = label(@"", 11, NSFontWeightRegular, quiet, 300);
  _target.maximumNumberOfLines = 2;
  _target.lineBreakMode = NSLineBreakByTruncatingMiddle;
  _target.alignment = NSTextAlignmentRight;
  [_target setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSStackView* foot = hstack(@[ _count, spacer(), _copy ], 8);

  NSStackView* all = vstack(@[ head, ways, _search, scroll, foot, _target ], 6);
  all.distribution = NSStackViewDistributionFill;
  all.edgeInsets = NSEdgeInsetsMake(12, 12, 8, 12);
  for (NSView* v in all.arrangedSubviews) stretch(v, all, 12);
  [self addSubview:all];
  pin(all, self);
  [self addSubview:_empty];
  [self addSubview:_busy];
  [NSLayoutConstraint activateConstraints:@[
    [scroll.heightAnchor constraintGreaterThanOrEqualToConstant:120], [self.widthAnchor constraintGreaterThanOrEqualToConstant:330],
    [_empty.centerXAnchor constraintEqualToAnchor:scroll.centerXAnchor], [_empty.centerYAnchor constraintEqualToAnchor:scroll.centerYAnchor constant:8],
    [_empty.widthAnchor constraintLessThanOrEqualToAnchor:scroll.widthAnchor constant:-32],
    [_busy.centerXAnchor constraintEqualToAnchor:scroll.centerXAnchor], [_busy.centerYAnchor constraintEqualToAnchor:scroll.centerYAnchor constant:8]
  ]];
  for (NSView* v in all.arrangedSubviews) [v setContentHuggingPriority:v == scroll ? 1 : NSLayoutPriorityDefaultHigh forOrientation:NSLayoutConstraintOrientationVertical];
  return self;
}

- (void)layout { // (the name has what the other columns leave)
  [super layout];
  const CGFloat wide = NSWidth(_table.enclosingScrollView.contentView.bounds);
  if (std::abs(wide - _wide) < 0.5) return;
  _wide = wide;
  NSTableColumn* name = _table.tableColumns.firstObject;
  name.width = std::max(name.minWidth, std::floor(name.width - (NSMaxX([_table rectOfColumn:_table.numberOfColumns - 1]) - wide)));
}

/* ---- what the model has now */

- (void)show {
  Panel* p = _owner.model;
  const Side& s = p->side(_there);
  put(_name, s.computer);
  _name.toolTip = _name.stringValue;
  put(_free, s.free);
  if (s.crumbs != _crumbs) {
    _crumbs = s.crumbs;
    NSMutableArray<NSPathControlItem*>* items = [NSMutableArray array];
    for (const std::string& c : _crumbs) {
      NSPathControlItem* item = [NSPathControlItem new];
      item.title = S(c);
      [items addObject:item];
    }
    _path.pathItems = items;
    _path.toolTip = S(p->where(_there));
  }
  _up.enabled = p->canGoUp(_there) || !s.search.empty();
  _folder.enabled = s.takes;
  if (!_search.currentEditor && ![_search.stringValue isEqualToString:S(s.search)]) _search.stringValue = S(s.search);
  _search.enabled = s.gives || s.takes;

  if (s.opened != _opened) { // (what is chosen goes with its folder: the next one may have something of the same name)
    _opened = s.opened;
    _fresh = true;
    _showing = true;
    [_table deselectAll:nil];
    _showing = false;
  }
  if (s.revision != _revision) {
    // chosen by name: the list may come again, longer or shorter, or in another order
    std::set<std::pair<filepanel::Way, std::string>> had;
    for (const size_t i : self.chosen) had.insert({_rows[i].way, _rows[i].name});
    _revision = s.revision;
    _rows = s.rows;
    NSMutableIndexSet* again = [NSMutableIndexSet indexSet];
    for (size_t i = 0; i < _rows.size(); i++)
      if (had.count({_rows[i].way, _rows[i].name})) [again addIndex:i];
    NSInteger at = -1;
    if (_fresh && !s.old) { // another folder is seen from its top – or from the one that was left by going up
      _fresh = false;
      at = 0;
      for (size_t i = 0; i < _rows.size(); i++)
        if (!s.came.empty() && _rows[i].name == s.came) again = [NSMutableIndexSet indexSetWithIndex:i], at = NSInteger(i);
    }
    _showing = true;
    [_table reloadData];
    [_table selectRowIndexes:again byExtendingSelection:NO];
    if (at >= 0) [_table scrollRowToVisible:0];
    if (at > 0) [_table scrollRowToVisible:at];
    _showing = false;
  }
  // the rows of the folder before stay until the new ones are here; when that takes long, it is seen that they are not them
  if (s.old != _waits) {
    _waits = s.old;
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(tooSlow) object:nil];
    if (_waits) [self performSelector:@selector(tooSlow) withObject:nil afterDelay:0.25 inModes:@[ NSRunLoopCommonModes ]];
    else _slow = false, _table.alphaValue = 1;
  }
  for (NSTableColumn* c in _table.tableColumns) {
    const By by = c.identifier == kName ? By::Name : c.identifier == kSize ? By::Size : By::Date;
    [_table setIndicatorImage:by == s.by ? [NSImage imageNamed:s.down ? @"NSDescendingSortIndicator" : @"NSAscendingSortIndicator"] : nil inTableColumn:c];
  }
  const bool busy = (s.loading || s.searching) && (_rows.empty() || _slow);
  put(_empty, busy ? "" : s.empty);
  if (busy) [_busy startAnimation:nil];
  else [_busy stopAnimation:nil];
  [self chosenChanged];
}

- (void)tooSlow {
  _slow = true;
  _table.alphaValue = 0.35;
  [_busy startAnimation:nil];
}

- (void)chosenChanged {
  const Panel* p = _owner.model;
  const std::vector<size_t> rows = self.chosen;
  const bool searching = p->side(_there).searching;
  put(_count, p->counted(_there, rows) + (searching && !_rows.empty() ? " · keresés…" : ""));
  _copy.enabled = p->copies(!_there, rows);
  if (put(_target, p->target(!_there))) _target.toolTip = _target.stringValue;
  _target.textColor = p->cannot(!_there).empty() ? NSColor.secondaryLabelColor : NSColor.systemOrangeColor;
  _copy.toolTip = _target.stringValue;
}

- (std::vector<size_t>)chosen {
  __block std::vector<size_t> rows;
  const size_t n = _rows.size();
  [_table.selectedRowIndexes enumerateIndexesUsingBlock:^(NSUInteger i, BOOL*) {
    if (i < n) rows.push_back(i);
  }];
  return rows;
}

/* ---- what is pressed */

- (void)openClicked {
  if (_table.clickedRow < 0) return;
  [_owner model]->open(_there, size_t(_table.clickedRow)); // (a file stays closed: nothing is started from here)
  [_owner refresh];
}
- (void)openChosen {
  const std::vector<size_t> rows = self.chosen;
  if (rows.size() != 1) return;
  [_owner model]->open(_there, rows[0]);
  [_owner refresh];
}
- (void)goUp {
  [_owner model]->up(_there);
  [_owner refresh];
}
- (void)refresh {
  [_owner model]->refresh(_there);
  [_owner refresh];
}
- (void)crumb {
  NSPathControlItem* at = _path.clickedPathItem;
  const NSUInteger i = at ? [_path.pathItems indexOfObjectIdenticalTo:at] : NSNotFound;
  if (i == NSNotFound) return;
  [_owner model]->jump(_there, i);
  [_owner refresh];
}
- (void)searched {
  [_owner model]->search(_there, U([_search.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]));
  [_owner refresh];
}
- (void)makeFolder {
  [_owner newFolder:_there];
}
- (void)copyOver {
  [_owner copySide:!_there rows:self.chosen];
}
- (void)copyMarked {
  [_owner mark:_there rows:self.chosen];
}
- (void)pasteHere {
  [_owner paste:_there];
}
- (bool)canPaste {
  return [_owner canPaste:_there];
}
- (void)toggleHidden {
  [_owner model]->showHidden(_there, !_owner.model->side(_there).hidden);
  [_owner refresh];
}
- (void)goTo:(NSMenuItem*)item {
  [_owner model]->go(U(item.representedObject));
  [_owner refresh];
}
- (void)otherFolder {
  [_owner chooseFolder];
}
- (void)reveal {
  [_owner reveal:self.chosen];
}
/** The Finder's own keys, while the list has them. */
- (bool)command:(NSString*)key shift:(bool)shift {
  if ([key isEqualToString:@"r"] && !shift) [self refresh];
  else if ([key isEqualToString:@"n"] && shift) [self makeFolder];
  else if ([key isEqualToString:@"."] && shift) [self toggleHidden];
  else if ([key isEqualToString:@"f"] && !shift) [self.window makeFirstResponder:_search];
  else return false;
  return true;
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
  [menu removeAllItems];
  NSMenuItem* face = [menu addItemWithTitle:@"" action:nil keyEquivalent:@""]; // (a pull-down button shows its first item)
  face.image = symbol(@"ellipsis.circle", 15);
  auto add = [&](NSString* title, SEL action, NSString* path) {
    NSMenuItem* it = [menu addItemWithTitle:title action:action keyEquivalent:@""];
    it.target = self;
    it.representedObject = path;
    return it;
  };
  if (!_there) {
    NSFileManager* fm = NSFileManager.defaultManager;
    const struct {
      NSString* title;
      NSSearchPathDirectory which;
    } own[] = {{@"Letöltések", NSDownloadsDirectory}, {@"Asztal", NSDesktopDirectory}, {@"Dokumentumok", NSDocumentDirectory}, {@"Képek", NSPicturesDirectory}, {@"Filmek", NSMoviesDirectory}};
    for (const auto& o : own)
      if (NSString* path = [fm URLsForDirectory:o.which inDomains:NSUserDomainMask].firstObject.path) add(o.title, @selector(goTo:), path);
    add(@"Saját mappa", @selector(goTo:), NSHomeDirectory());
    add(@"Meghajtók", @selector(goTo:), @"");
    [menu addItem:[NSMenuItem separatorItem]];
    add(@"Másik mappa…", @selector(otherFolder), nil);
    [menu addItem:[NSMenuItem separatorItem]];
  }
  NSMenuItem* hidden = add(@"Rejtett fájlok mutatása", @selector(toggleHidden), nil);
  Panel* p = _owner.model;
  hidden.state = p && p->side(_there).hidden ? NSControlStateValueOn : NSControlStateValueOff;
}

/** What a right click offers (row < 0: beside the rows). */
- (NSMenu*)menuForRow:(NSInteger)row {
  NSMenu* m = [NSMenu new];
  m.autoenablesItems = NO;
  Panel* p = _owner.model;
  const std::vector<size_t> rows = self.chosen;
  auto add = [&](NSString* title, SEL action, bool on, NSString* key = @"") {
    NSMenuItem* it = [m addItemWithTitle:title action:action keyEquivalent:key];
    it.target = self;
    it.enabled = on;
    return it;
  };
  if (row >= 0 && size_t(row) < _rows.size()) {
    if (rows.size() == 1 && _rows[rows[0]].opens()) add(@"Megnyitás", @selector(openChosen), true);
    add(S(Panel::copyLabel(!_there)), @selector(copyOver), p->copies(!_there, rows)).toolTip = S(p->target(!_there));
    add(@"Másolás", @selector(copyMarked), p->side(_there).gives, @"c");
    if (!_there) add(@"Megjelenítés a Finderben", @selector(reveal), true);
    [m addItem:[NSMenuItem separatorItem]];
  }
  add(@"Beillesztés ide", @selector(pasteHere), self.canPaste, @"v");
  add(@"Új mappa…", @selector(makeFolder), p->side(_there).takes);
  add(@"Frissítés", @selector(refresh), true, @"r");
  return m;
}

/* ---- the list */

- (NSInteger)numberOfRowsInTableView:(NSTableView*)t {
  return NSInteger(_rows.size());
}

- (NSView*)tableView:(NSTableView*)t viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
  const Row& r = _rows[size_t(row)];
  NSTableCellView* cell = [t makeViewWithIdentifier:column.identifier owner:self];
  if (!cell) {
    cell = [NSTableCellView new];
    cell.identifier = column.identifier;
    const bool name = column.identifier == kName;
    NSTextField* text = [NSTextField labelWithString:@""];
    text.font = name ? [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium] : [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightRegular];
    text.lineBreakMode = name ? NSLineBreakByTruncatingMiddle : NSLineBreakByTruncatingTail;
    if (column.identifier == kSize) text.alignment = NSTextAlignmentRight;
    text.translatesAutoresizingMaskIntoConstraints = NO;
    [cell addSubview:text];
    cell.textField = text;
    CGFloat left = 2;
    if (name) {
      NSImageView* icon = [NSImageView new];
      sizeTo(icon, 18, 18);
      [cell addSubview:icon];
      cell.imageView = icon;
      [NSLayoutConstraint activateConstraints:@[ [icon.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2], [icon.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor] ]];
      left = 26;
    }
    [NSLayoutConstraint activateConstraints:@[
      [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:left], [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-2],
      [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor]
    ]];
  }
  if (column.identifier == kName) {
    cell.imageView.image = iconOf(r);
    NSMutableParagraphStyle* one = [NSMutableParagraphStyle new]; // (one line)
    one.lineBreakMode = NSLineBreakByTruncatingMiddle;
    NSMutableAttributedString* s = [[NSMutableAttributedString alloc] initWithString:S(r.name) attributes:@{NSForegroundColorAttributeName : NSColor.labelColor, NSParagraphStyleAttributeName : one}];
    if (!r.note.empty())
      [s appendAttributedString:[[NSAttributedString alloc] initWithString:S("  " + r.note)
                                                                attributes:@{NSForegroundColorAttributeName : NSColor.secondaryLabelColor, NSFontAttributeName : [NSFont systemFontOfSize:11], NSParagraphStyleAttributeName : one}]];
    cell.textField.attributedStringValue = s;
    cell.toolTip = S(r.name + (r.note.empty() ? "" : "\n" + r.note));
  } else {
    cell.textField.stringValue = S(column.identifier == kSize ? r.size : r.date);
    cell.textField.textColor = NSColor.secondaryLabelColor;
  }
  cell.alphaValue = r.hidden || r.kind == "l" ? 0.55 : 1;
  return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification*)n {
  if (!_showing) [self chosenChanged];
}

- (NSString*)tableView:(NSTableView*)t typeSelectStringForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
  return column.identifier == kName ? S(_rows[size_t(row)].name) : nil;
}

- (void)tableView:(NSTableView*)t didClickTableColumn:(NSTableColumn*)column {
  [_owner model]->order(_there, column.identifier == kName ? By::Name : column.identifier == kSize ? By::Size : By::Date);
  [_owner refresh];
}

/* ---- dragging: what leaves this Mac's list is a copy of the file for whoever takes it; the other computer's rows are only
 *  taken by this window's other list */

- (id<NSPasteboardWriting>)tableView:(NSTableView*)t pasteboardWriterForRow:(NSInteger)row {
  const Row& r = _rows[size_t(row)];
  const Side& s = _owner.model->side(_there);
  if (!r.copies() || !s.gives) return nil;
  if (_there) {
    NSPasteboardItem* item = [NSPasteboardItem new];
    [item setString:[NSString stringWithFormat:@"%ld", long(row)] forType:kFarRows];
    return item;
  }
  std::string path = s.path;
  for (const std::string& w : r.way) path = Panel::join(path, w);
  return [NSURL fileURLWithPath:S(Panel::join(path, r.name))];
}

- (NSDragOperation)tableView:(NSTableView*)t validateDrop:(id<NSDraggingInfo>)info proposedRow:(NSInteger)row proposedDropOperation:(NSTableViewDropOperation)op {
  // from the other list of this window; into the other computer's from the Finder, too. Never within one list.
  const bool ours = info.draggingSource == [self otherTable];
  if (info.draggingSource == _table || (!_there && !ours) || !_owner.model->cannot(_there).empty()) return NSDragOperationNone;
  [t setDropRow:-1 dropOperation:NSTableViewDropOn]; // (the folder that is open, all of it)
  return NSDragOperationCopy;
}

- (BOOL)tableView:(NSTableView*)t acceptDrop:(id<NSDraggingInfo>)info row:(NSInteger)row dropOperation:(NSTableViewDropOperation)op {
  if (info.draggingSource == [self otherTable]) {
    [_owner copySide:_there rows:[(SSFileSide*)((SSFileTable*)info.draggingSource).side chosen]];
    return YES;
  }
  if (!_there) return NO;
  const bool did = [_owner model]->put([SSFileSide pathsOn:info.draggingPasteboard]);
  [_owner refresh];
  return did;
}

- (NSTableView*)otherTable {
  for (NSView* v in self.superview.subviews)
    if (v != self && [v isKindOfClass:SSFileSide.class]) return ((SSFileSide*)v).table;
  return nil;
}

+ (std::vector<std::string>)pathsOn:(NSPasteboard*)board {
  std::vector<std::string> paths;
  for (NSURL* u in [board readObjectsForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}])
    if (u.filePathURL.path.length) paths.push_back(U(u.filePathURL.path)); // (a reference URL: as a path)
  return paths;
}
@end

/* ------------------------------------------------ a transfer */

@interface SSTransferCard : NSView
@property(nonatomic, copy) void (^onPress)(const std::string& action);
- (void)show:(const Card&)c;
@end

@implementation SSTransferCard {
  NSView *_dot, *_bar, *_done;
  NSTextField *_title, *_percent, *_route, *_line;
  NSStackView* _buttons;
  NSLayoutConstraint* _part;
  std::vector<std::string> _actions;
}

- (instancetype)init {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  self.translatesAutoresizingMaskIntoConstraints = NO;
  self.wantsLayer = YES;
  self.layer.cornerRadius = 10;
  self.layer.backgroundColor = [NSColor colorWithWhite:1 alpha:0.055].CGColor;
  _dot = makeDot(NSColor.tertiaryLabelColor, 9);
  _title = label(@"", 13, NSFontWeightSemibold, NSColor.labelColor);
  _title.lineBreakMode = NSLineBreakByTruncatingMiddle;
  _percent = label(@"", 13, NSFontWeightBold, NSColor.labelColor);
  _percent.font = [NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightBold];
  _route = label(@"", 11.5, NSFontWeightRegular, NSColor.secondaryLabelColor);
  _route.lineBreakMode = NSLineBreakByTruncatingMiddle;
  _line = label(@"", 11.5, NSFontWeightRegular, NSColor.labelColor, 400);
  _line.maximumNumberOfLines = 2;
  for (NSTextField* t in @[ _title, _route, _line ]) [t setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  _bar = [NSView new];
  _bar.wantsLayer = YES;
  _bar.layer.cornerRadius = 2.5;
  _bar.layer.backgroundColor = [NSColor colorWithWhite:1 alpha:0.12].CGColor;
  _done = [NSView new];
  _done.wantsLayer = YES;
  _done.layer.cornerRadius = 2.5;
  sizeTo(_bar, 0, 5);
  _done.translatesAutoresizingMaskIntoConstraints = NO;
  [_bar addSubview:_done];
  _part = [_done.widthAnchor constraintEqualToConstant:0];
  [NSLayoutConstraint activateConstraints:@[
    [_done.leadingAnchor constraintEqualToAnchor:_bar.leadingAnchor], [_done.topAnchor constraintEqualToAnchor:_bar.topAnchor], [_done.bottomAnchor constraintEqualToAnchor:_bar.bottomAnchor], _part
  ]];
  _buttons = hstack(@[], 6);
  [_buttons setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSStackView* top = hstack(@[ _dot, _title, spacer(), _percent ], 7);
  NSStackView* low = hstack(@[ _line, spacer(), _buttons ], 10);
  NSStackView* all = vstack(@[ top, _route, _bar, low ], 5);
  all.alignment = NSLayoutAttributeLeading;
  all.detachesHiddenViews = YES;
  all.edgeInsets = NSEdgeInsetsMake(9, 12, 9, 12);
  for (NSView* v in all.arrangedSubviews) stretch(v, all, 12);
  [self addSubview:all];
  pin(all, self);
  self.accessibilityElement = YES;
  self.accessibilityRole = NSAccessibilityGroupRole;
  return self;
}

- (void)show:(const Card&)c {
  setDotColor(_dot, cardColor(c.tone));
  put(_title, c.title);
  put(_percent, c.percent);
  if (put(_route, c.route)) _route.toolTip = _route.stringValue;
  if (put(_line, c.line)) _line.toolTip = _line.stringValue;
  _line.textColor = c.tone == panel::Tone::Warn ? NSColor.systemOrangeColor : NSColor.labelColor;
  _bar.hidden = c.part < 0;
  _done.layer.backgroundColor = cardColor(c.tone).CGColor;
  _part.active = NO;
  _part = [_done.widthAnchor constraintEqualToAnchor:_bar.widthAnchor multiplier:std::clamp(c.part, 0.0001, 1.0)];
  _part.active = YES;
  self.accessibilityLabel = S(c.title + ", " + c.route + ", " + (c.percent.empty() ? "" : c.percent + ", ") + c.line);

  std::vector<std::string> actions;
  for (const panel::Action& a : c.actions) actions.push_back(a.id);
  if (actions == _actions) return; // (the same buttons: one that is being pressed stays under the pointer)
  _actions = actions;
  for (NSView* v in [_buttons.arrangedSubviews copy]) [v removeFromSuperview];
  for (const panel::Action& a : c.actions) {
    NSButton* b = button(S(a.label), nil, self, @selector(pressed:));
    b.controlSize = NSControlSizeSmall;
    b.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize weight:NSFontWeightMedium];
    b.identifier = S(a.id);
    if (a.id == "choose" || a.id == "go") b.bezelColor = NSColor.controlAccentColor;
    b.accessibilityLabel = S(a.label + ": " + c.title);
    [_buttons addArrangedSubview:b];
  }
}

- (void)layout {
  [super layout];
  const CGFloat room = NSWidth(self.bounds) - 24 - NSWidth(_buttons.frame) - 30; // (what the buttons leave of the row)
  if (room < 80 || std::abs(_line.preferredMaxLayoutWidth - room) < 1) return;
  _line.preferredMaxLayoutWidth = room;
  [super layout];
}

- (void)pressed:(NSButton*)b {
  if (self.onPress) self.onPress(U(b.identifier));
}
@end

/* ------------------------------------------------ the question about a name that is taken */

/** The ways to go on, one of them chosen; a new name typed where that is the one. */
@interface SSTakenChoice : NSView <NSTextFieldDelegate>
- (instancetype)initFor:(const Question&)q;
- (std::string)what; // both, skip, replace
- (std::string)name; // (both: under this one; empty: the next free one)
- (bool)forAll;
@end

@implementation SSTakenChoice {
  NSMutableArray<NSButton*>* _ways;
  NSTextField* _name;
  NSButton* _all;
}
- (instancetype)initFor:(const Question&)q {
  const CGFloat width = 380;
  if (!(self = [super initWithFrame:NSMakeRect(0, 0, width, 10)])) return nil;
  _ways = [NSMutableArray array];
  NSStackView* rows = vstack(@[], 3);
  rows.alignment = NSLayoutAttributeLeading;
  for (const Question::Option& o : q.options()) {
    NSButton* b = [NSButton radioButtonWithTitle:S(o.label) target:self action:@selector(chosen:)];
    b.identifier = S(o.id);
    b.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    [_ways addObject:b];
    [rows addArrangedSubview:b];
    NSTextField* detail = label(S(o.detail), 11, NSFontWeightRegular, NSColor.secondaryLabelColor, width - 24);
    NSView* under = detail;
    if (o.id == "name") {
      _name = [NSTextField textFieldWithString:S(q.now()->name)];
      _name.delegate = self;
      _name.accessibilityLabel = @"Az új fájl neve";
      sizeTo(_name, width - 24, 22);
      NSStackView* two = vstack(@[ detail, _name ], 3);
      two.alignment = NSLayoutAttributeLeading;
      under = two;
    }
    NSStackView* in = hstack(@[ under ], 0);
    in.edgeInsets = NSEdgeInsetsMake(0, 21, 5, 0);
    [rows addArrangedSubview:in];
  }
  _ways.firstObject.state = NSControlStateValueOn; // (nothing is lost with it)
  const std::string rest = q.forRest();
  if (!rest.empty()) {
    _all = [NSButton checkboxWithTitle:S(rest) target:nil action:nil];
    _all.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
    [rows addArrangedSubview:_all];
  }
  [self addSubview:rows];
  pin(rows, self);
  [self chosen:_ways.firstObject];
  [self.widthAnchor constraintEqualToConstant:width].active = YES;
  [self layoutSubtreeIfNeeded];
  self.frame = NSMakeRect(0, 0, width, rows.fittingSize.height);
  self.translatesAutoresizingMaskIntoConstraints = YES;
  return self;
}
- (void)chosen:(NSButton*)b {
  for (NSButton* w in _ways) w.state = w == b ? NSControlStateValueOn : NSControlStateValueOff;
  // (a name is for one file: the others cannot have the same)
  const bool named = [b.identifier isEqualToString:@"name"];
  _all.enabled = !named;
  if (named) {
    _all.state = NSControlStateValueOff;
    [self.window makeFirstResponder:_name];
  }
}
- (void)controlTextDidBeginEditing:(NSNotification*)n {
  for (NSButton* w in _ways)
    if ([w.identifier isEqualToString:@"name"] && w.state != NSControlStateValueOn) [self chosen:w];
}
- (NSString*)way {
  for (NSButton* w in _ways)
    if (w.state == NSControlStateValueOn) return w.identifier;
  return @"both";
}
- (std::string)what {
  return [self.way isEqualToString:@"name"] ? "both" : U(self.way);
}
- (std::string)name {
  return [self.way isEqualToString:@"name"] ? U([_name.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]) : "";
}
- (bool)forAll {
  return _all.state == NSControlStateValueOn;
}
@end

/* ------------------------------------------------ the window */

@interface SSCardList : NSView
@end
@implementation SSCardList
- (BOOL)isFlipped {
  return YES;
}
@end

@implementation SSFilesWindow {
  std::unique_ptr<Panel> _panel;
  SSFileSide *_here, *_far;
  NSStackView* _cards;
  NSScrollView* _cardScroll;
  std::map<std::string, SSTransferCard*> _views;
  std::vector<std::string> _order;
  NSTextField *_summary, *_noCards, *_notice;
  NSView* _noticeBar;
  NSButton* _forget;
  NSTimer* _noticeTimer;
  NSAlert* _sheet;     // the question that is being asked,
  std::string _asked;  // … about which name of which transfer
  std::string _folder; // the folder of this Mac that was told last (onFolder)
  NSInteger _marked;   // the pasteboard as it was when the lists' rows were copied to it
  int _revision;
  bool _refreshing, _closed;
}

- (instancetype)initWithHost:(const std::string&)host name:(const std::string&)name own:(const std::string&)own home:(NSString*)home ask:(Panel::Ask)ask {
  if (!(self = [super init])) return nil;
  _host = host;
  _revision = -1;
  _marked = -1;
  _pasteboard = NSPasteboard.generalPasteboard;
  self.openFolder = ^(NSString* path) { [NSWorkspace.sharedWorkspace selectFile:nil inFileViewerRootedAtPath:path]; };
  _panel = std::make_unique<Panel>(host, name.empty() ? "A másik gép" : name, U(home), std::move(ask), own);
  _folder = U(home);

  _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1000, 690)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                          backing:NSBackingStoreBuffered
                                            defer:YES];
  _window.releasedWhenClosed = NO;
  _window.delegate = self;
  _window.contentMinSize = NSMakeSize(740, 520);
  _window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary; // (beside a picture over the whole screen, too)

  _here = [[SSFileSide alloc] initThere:false owner:self];
  _far = [[SSFileSide alloc] initThere:true owner:self];
  NSSplitView* sides = [NSSplitView new];
  sides.vertical = YES;
  sides.dividerStyle = NSSplitViewDividerStyleThin;
  sides.translatesAutoresizingMaskIntoConstraints = NO;
  [sides addArrangedSubview:_here];
  [sides addArrangedSubview:_far];

  // what was pressed and could not be done: said here, for a while
  _notice = label(@"", 12.5, NSFontWeightSemibold, NSColor.labelColor, 700);
  NSImageView* mark = [NSImageView imageViewWithImage:symbol(@"info.circle.fill", 14)];
  mark.contentTintColor = NSColor.systemOrangeColor;
  sizeTo(mark, 20, 18);
  NSStackView* said = hstack(@[ mark, _notice, spacer() ], 6);
  setMargins(said, NSEdgeInsetsMake(7, 14, 7, 14));
  _noticeBar = [NSView new];
  _noticeBar.wantsLayer = YES;
  _noticeBar.layer.backgroundColor = [NSColor.systemOrangeColor colorWithAlphaComponent:0.16].CGColor;
  _noticeBar.translatesAutoresizingMaskIntoConstraints = NO;
  _noticeBar.hidden = YES;
  [_noticeBar addSubview:said];
  pin(said, _noticeBar);

  NSTextField* head = label(@"Átvitelek", 13.5, NSFontWeightBold, NSColor.labelColor);
  _summary = label(@"", 12, NSFontWeightRegular, NSColor.secondaryLabelColor);
  _forget = button(@"Befejezettek eltávolítása", nil, self, @selector(forgetOver));
  _forget.controlSize = NSControlSizeSmall;
  _forget.toolTip = @"Csak a listáról: a fájlok megmaradnak";
  NSStackView* cardHead = hstack(@[ head, _summary, spacer(), _forget ], 8);
  setMargins(cardHead, NSEdgeInsetsMake(8, 14, 2, 14));
  _cards = vstack(@[], 7);
  _cards.edgeInsets = NSEdgeInsetsMake(4, 0, 12, 0);
  _noCards = label(@"Még nem másoltál semmit. Jelölj ki fájlokat vagy mappákat az egyik oldalon, és másold át a gombbal, húzással, vagy ⌘C és ⌘V billentyűkkel.", 12, NSFontWeightRegular, NSColor.secondaryLabelColor, 520);
  _noCards.alignment = NSTextAlignmentCenter;
  NSView* page = [SSCardList new];
  page.translatesAutoresizingMaskIntoConstraints = NO;
  [page addSubview:_cards];
  _cardScroll = [NSScrollView new];
  _cardScroll.translatesAutoresizingMaskIntoConstraints = NO;
  _cardScroll.drawsBackground = NO;
  _cardScroll.hasVerticalScroller = YES;
  _cardScroll.autohidesScrollers = YES;
  _cardScroll.documentView = page;
  NSView* low = [NSView new];
  low.translatesAutoresizingMaskIntoConstraints = NO;
  for (NSView* v in @[ cardHead, _cardScroll, _noCards ]) [low addSubview:v];

  NSSplitView* halves = [NSSplitView new];
  halves.vertical = NO;
  halves.dividerStyle = NSSplitViewDividerStyleThin;
  halves.translatesAutoresizingMaskIntoConstraints = NO;
  [halves addArrangedSubview:sides];
  [halves addArrangedSubview:low];
  [halves setHoldingPriority:NSLayoutPriorityDefaultLow + 10 forSubviewAtIndex:1]; // (a taller window: longer lists)
  NSView* content = [NSView new];
  NSStackView* all = vstack(@[ halves, _noticeBar ], 0);
  all.distribution = NSStackViewDistributionFill;
  all.detachesHiddenViews = YES;
  [halves setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
  [_noticeBar setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationVertical];
  stretch(halves, all);
  stretch(_noticeBar, all);
  [content addSubview:all];
  pin(all, content);
  [NSLayoutConstraint activateConstraints:@[
    [low.heightAnchor constraintGreaterThanOrEqualToConstant:110],
    [cardHead.topAnchor constraintEqualToAnchor:low.topAnchor], [cardHead.leadingAnchor constraintEqualToAnchor:low.leadingAnchor], [cardHead.trailingAnchor constraintEqualToAnchor:low.trailingAnchor],
    [_cardScroll.topAnchor constraintEqualToAnchor:cardHead.bottomAnchor], [_cardScroll.leadingAnchor constraintEqualToAnchor:low.leadingAnchor],
    [_cardScroll.trailingAnchor constraintEqualToAnchor:low.trailingAnchor], [_cardScroll.bottomAnchor constraintEqualToAnchor:low.bottomAnchor],
    [page.topAnchor constraintEqualToAnchor:_cardScroll.contentView.topAnchor], [page.leadingAnchor constraintEqualToAnchor:_cardScroll.contentView.leadingAnchor],
    [page.trailingAnchor constraintEqualToAnchor:_cardScroll.contentView.trailingAnchor],
    [_cards.topAnchor constraintEqualToAnchor:page.topAnchor], [_cards.bottomAnchor constraintEqualToAnchor:page.bottomAnchor],
    [_cards.leadingAnchor constraintEqualToAnchor:page.leadingAnchor constant:14], [_cards.trailingAnchor constraintEqualToAnchor:page.trailingAnchor constant:-14],
    [_noCards.centerXAnchor constraintEqualToAnchor:_cardScroll.centerXAnchor], [_noCards.centerYAnchor constraintEqualToAnchor:_cardScroll.centerYAnchor constant:-6]
  ]];
  _window.contentView = content;
  [_window setContentSize:NSMakeSize(1000, 690)];
  [content layoutSubtreeIfNeeded];
  [halves setPosition:NSHeight(content.bounds) - 216 ofDividerAtIndex:0]; // (then wherever it is moved)
  [sides setPosition:NSWidth(content.bounds) / 2 ofDividerAtIndex:0];
  _window.initialFirstResponder = _here.table;
  [self refresh];
  return self;
}

- (Panel*)model {
  return _panel.get();
}
- (const Panel&)panel {
  return *_panel;
}

- (void)event:(const Json&)e {
  if (_closed) return;
  _panel->event(e);
  [self redraw];
}

- (void)show {
  if (!_window.visible) [_window center];
  if (_window.miniaturized) [_window deminiaturize:nil];
  [_window makeKeyAndOrderFront:nil];
}

- (void)close {
  if (_closed) return;
  [_window close];
}

- (void)windowWillClose:(NSNotification*)n {
  if (_closed) return;
  _closed = true;
  [_noticeTimer invalidate];
  [self endSheet];
  if (self.onClosed) self.onClosed();
}

/* ---- drawn anew when the model says something else */

/** After something was pressed: what was said about the thing before that goes. */
- (void)refresh {
  if (_panel->revision() != _revision) _noticeBar.hidden = YES;
  [self redraw];
}

- (void)redraw {
  if (_refreshing || _closed || _revision == _panel->revision()) return;
  _refreshing = true;
  _revision = _panel->revision();
  _window.title = S("Fájlok – " + _panel->side(true).computer);
  [_here show];
  [_far show];
  [self showCards];
  if (const std::string said = _panel->notice(); !said.empty()) [self say:said];
  if (const Side& s = _panel->side(false); !s.loading && !s.path.empty() && s.path != _folder && s.takes) {
    _folder = s.path;
    if (self.onFolder) self.onFolder(S(_folder));
  }
  _refreshing = false;
  if (auto d = _panel->details()) [self details:*d];
  [self askTaken];
}

- (void)say:(const std::string&)text {
  put(_notice, text);
  _noticeBar.hidden = NO;
  NSAccessibilityPostNotificationWithUserInfo(_window, NSAccessibilityAnnouncementRequestedNotification, @{NSAccessibilityAnnouncementKey : S(text), NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)});
  [_noticeTimer invalidate];
  __weak NSView* bar = _noticeBar;
  _noticeTimer = [NSTimer scheduledTimerWithTimeInterval:10 repeats:NO block:^(NSTimer*) { bar.hidden = YES; }];
}

- (void)showCards {
  const std::vector<Card>& cards = _panel->cards();
  put(_summary, _panel->summary());
  _forget.hidden = !_panel->anyOver();
  _noCards.hidden = !cards.empty();
  std::vector<std::string> order;
  for (const Card& c : cards) order.push_back(c.id);
  __weak SSFilesWindow* weak = self;
  for (const Card& c : cards) {
    SSTransferCard* __strong& v = _views[c.id];
    if (!v) {
      v = [SSTransferCard new];
      const std::string id = c.id;
      v.onPress = ^(const std::string& action) { [weak press:id action:action]; };
    }
    [v show:c];
  }
  if (order == _order) return;
  const bool added = !order.empty() && (_order.empty() || order.front() != _order.front());
  _order = order;
  for (NSView* v in [_cards.arrangedSubviews copy]) [v removeFromSuperview];
  std::map<std::string, SSTransferCard*> stay;
  for (const std::string& id : order) {
    SSTransferCard* v = stay[id] = _views[id];
    [_cards addArrangedSubview:v];
    stretch(v, _cards);
  }
  _views.swap(stay);
  if (added) [_cardScroll.documentView scrollPoint:NSZeroPoint];
}

/* ---- what is pressed */

- (void)copySide:(bool)toThere rows:(const std::vector<size_t>&)rows {
  _panel->copy(toThere, rows);
  [self refresh];
}

- (void)press:(const std::string&)id action:(const std::string&)action {
  const Card* c = nullptr;
  for (const Card& one : _panel->cards())
    if (one.id == id) c = &one;
  if (!c) return;
  if (action == "folder") {
    if (self.openFolder && !c->folder.empty()) self.openFolder(S(c->folder));
    return;
  }
  if (action != "cancel" || c->sure.empty()) {
    _panel->press(id, action);
    return [self refresh];
  }
  NSAlert* a = [NSAlert new];
  a.messageText = S("Megszakítod ezt az átvitelt? " + c->title);
  a.informativeText = S(c->sure);
  a.alertStyle = NSAlertStyleWarning;
  [a addButtonWithTitle:@"Megszakítás"].hasDestructiveAction = YES;
  [a addButtonWithTitle:@"Mégse"].keyEquivalent = @"\033";
  const std::string which = id;
  __weak SSFilesWindow* weak = self;
  [a beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              if (r == NSAlertFirstButtonReturn) [weak cancelled:which];
            }];
}
- (void)cancelled:(const std::string&)id {
  _panel->press(id, "cancel");
  [self refresh];
}
- (void)forgetOver {
  _panel->forgetOver();
  [self refresh];
}

- (void)newFolder:(bool)there {
  if (!_panel->side(there).takes) { // (the model says why)
    _panel->makeFolder(there, "x");
    return [self refresh];
  }
  NSAlert* a = [NSAlert new];
  a.messageText = @"Új mappa";
  a.informativeText = S("Itt: " + _panel->where(there));
  a.icon = symbol(@"folder.badge.plus", 32);
  NSTextField* name = askField(@"a mappa neve", false);
  name.stringValue = @"Új mappa";
  name.frame = NSMakeRect(0, 0, 280, 24);
  a.accessoryView = name;
  [a addButtonWithTitle:@"Létrehozás"];
  [a addButtonWithTitle:@"Mégse"].keyEquivalent = @"\033";
  a.window.initialFirstResponder = name;
  __weak SSFilesWindow* weak = self;
  [a beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              SSFilesWindow* s = weak;
              if (!s || r != NSAlertFirstButtonReturn) return;
              [s model]->makeFolder(there, U([name.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]));
              [s refresh];
            }];
}

- (void)chooseFolder {
  NSOpenPanel* p = [NSOpenPanel openPanel];
  p.canChooseDirectories = YES;
  p.canChooseFiles = NO;
  p.canCreateDirectories = YES;
  p.prompt = @"Megnyitás";
  p.message = @"Melyik mappa látszódjon ennek a gépnek az oldalán?";
  if (!_panel->side(false).path.empty()) p.directoryURL = [NSURL fileURLWithPath:S(_panel->side(false).path)];
  __weak SSFilesWindow* weak = self;
  [p beginSheetModalForWindow:_window
            completionHandler:^(NSModalResponse r) {
              SSFilesWindow* s = weak;
              if (!s || r != NSModalResponseOK || !p.URL.path.length) return;
              [s model]->go(U(p.URL.path));
              [s refresh];
            }];
}

- (void)reveal:(const std::vector<size_t>&)rows {
  const Side& s = _panel->side(false);
  NSMutableArray<NSURL*>* urls = [NSMutableArray array];
  for (const size_t i : rows) {
    if (i >= s.rows.size()) continue;
    std::string path = s.path;
    for (const std::string& w : s.rows[i].way) path = Panel::join(path, w);
    [urls addObject:[NSURL fileURLWithPath:S(s.rows[i].kind == "v" ? s.rows[i].id : Panel::join(path, s.rows[i].name))]];
  }
  if (urls.count) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:urls];
}

/* ---- copy and paste: rows of one list for the other; files copied in the Finder for the other computer's */

- (void)mark:(bool)there rows:(const std::vector<size_t>&)rows {
  if (_panel->mark(there, rows)) {
    [_pasteboard clearContents];
    if (there) {
      NSPasteboardItem* item = [NSPasteboardItem new];
      [item setString:@"" forType:kFarRows];
      [_pasteboard writeObjects:@[ item ]];
    } else { // (this Mac's files: for the Finder as well)
      const Side& s = _panel->side(false);
      NSMutableArray<NSURL*>* urls = [NSMutableArray array];
      for (const size_t i : rows) {
        if (i >= s.rows.size() || !s.rows[i].copies()) continue;
        std::string path = s.path;
        for (const std::string& w : s.rows[i].way) path = Panel::join(path, w);
        [urls addObject:[NSURL fileURLWithPath:S(Panel::join(path, s.rows[i].name))]];
      }
      [_pasteboard writeObjects:urls];
    }
    _marked = _pasteboard.changeCount;
  }
  [self refresh];
}

- (bool)canPaste:(bool)intoThere {
  if (_pasteboard.changeCount == _marked) return true;
  return intoThere && [_pasteboard canReadObjectForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
}

/** What was copied last, wherever: in the lists, or in the Finder. */
- (void)paste:(bool)intoThere {
  if (_pasteboard.changeCount == _marked && _panel->pasteMarked(intoThere)) return [self refresh];
  const std::vector<std::string> paths = [SSFileSide pathsOn:_pasteboard];
  if (intoThere && !paths.empty()) {
    _panel->put(paths);
    return [self refresh];
  }
  [self say:intoThere ? "Nincs másolt fájl. Jelölj ki egyet ennek a gépnek az oldalán vagy a Finderben, és másold (⌘C)." : "Nincs másolt fájl a másik gépről. Jelölj ki egyet a másik oldalon, és másold (⌘C)."];
}

/* ---- the sheets */

- (void)details:(const filepanel::Details&)d {
  NSMutableAttributedString* text = [NSMutableAttributedString new];
  for (const auto& one : d.bad) {
    [text appendAttributedString:[[NSAttributedString alloc] initWithString:S(one.first + "\n")
                                                                 attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold], NSForegroundColorAttributeName : NSColor.labelColor}]];
    [text appendAttributedString:[[NSAttributedString alloc] initWithString:S(one.second + "\n\n")
                                                                 attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:11.5], NSForegroundColorAttributeName : NSColor.secondaryLabelColor}]];
  }
  NSScrollView* scroll = [NSTextView scrollableTextView];
  scroll.frame = NSMakeRect(0, 0, 440, 240);
  scroll.drawsBackground = NO;
  NSTextView* view = scroll.documentView;
  view.editable = NO;
  view.drawsBackground = NO;
  [view.textStorage setAttributedString:text];
  NSAlert* a = [NSAlert new];
  a.messageText = S("Ami nem jött át: " + d.title);
  a.informativeText = d.bad.empty() ? @"Nincs mit felsorolni." : @"";
  if (!d.bad.empty()) a.accessoryView = scroll;
  [a addButtonWithTitle:@"Rendben"];
  [a beginSheetModalForWindow:_window completionHandler:nil];
}

/** What has to be decided before a transfer begins: one sheet at a time – and none that is not a question any more. */
- (void)askTaken {
  const Question* q = _panel->question();
  const std::string now = q ? q->id + " " + std::to_string(q->at) + (q->full ? " full" : "") : "";
  if (_sheet && now == _asked) return;
  if (_sheet) return [self endSheet]; // (its answer brings us back here)
  if (!q || _closed) return;
  _asked = now;
  NSAlert* a = [NSAlert new];
  a.messageText = S(q->heading());
  a.informativeText = S(q->body());
  a.icon = q->now() ? symbol(@"doc.on.doc", 32) : [NSImage imageNamed:NSImageNameCaution];
  SSTakenChoice* choice = q->now() ? [[SSTakenChoice alloc] initFor:*q] : nil;
  a.accessoryView = choice;
  [a addButtonWithTitle:S(q->goOn())];
  [a addButtonWithTitle:@"Később"].keyEquivalent = @"\033";
  [a addButtonWithTitle:@"Az átvitel megszakítása"].hasDestructiveAction = YES;
  _sheet = a;
  __weak SSFilesWindow* weak = self;
  [a beginSheetModalForWindow:_window completionHandler:^(NSModalResponse r) { [weak answered:r with:choice]; }];
}

- (void)answered:(NSModalResponse)r with:(SSTakenChoice*)choice {
  _sheet = nil;
  _asked.clear();
  if (_closed) return;
  if (r == NSAlertFirstButtonReturn) _panel->answer(choice ? choice.what : "", choice ? choice.name : "", choice && choice.forAll);
  else if (r == NSAlertSecondButtonReturn) _panel->later();
  else if (r == NSAlertThirdButtonReturn) _panel->giveUp();
  [self redraw]; // (withdrawn: nothing to answer – what is asked now, if anything)
  [self askTaken];
}

- (void)endSheet {
  if (_sheet && _sheet.window.sheetParent) [_window endSheet:_sheet.window returnCode:NSModalResponseAbort];
}
@end

/* ---- this Mac's own folders */

NSString* macFilesNotes() {
  NSString* dir = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
  dir = [[dir stringByAppendingPathComponent:SS_PICK(@"Screen Share", @"Zeylu Teszt")] stringByAppendingPathComponent:@"files"];
  [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions : @0700} error:nil];
  return dir;
}

std::vector<ss::places::Place> macUsualFolders() {
  std::vector<ss::places::Place> all;
  const struct {
    NSSearchPathDirectory which;
    const char* name;
  } own[] = {{NSDownloadsDirectory, "Letöltések"}, {NSDesktopDirectory, "Asztal"}, {NSDocumentDirectory, "Dokumentumok"}};
  for (const auto& o : own)
    if (NSString* path = NSSearchPathForDirectoriesInDomains(o.which, NSUserDomainMask, YES).firstObject) all.push_back({path.UTF8String, o.name});
  return all;
}

std::string macTryFolder(const std::string& path) {
  ss::disk::Error e = ss::disk::Error::None;
  const ss::disk::Dir d = ss::disk::Dir::open(path, e);
  if (d) e = d.list([](const ss::disk::Entry&) { return false; });
  return ss::disk::word(e);
}
