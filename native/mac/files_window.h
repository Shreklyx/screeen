// Zeylu for macOS – the „Fájlok” window of a control session: a folder of this Mac on the left, one of the other computer's
// on the right, what is on its way between them below. What it says and does is common/files_panel.h (the same on Windows);
// this draws it, and is AppKit's part: the lists, dragging, copy and paste, the sheets.
#pragma once

#import <AppKit/AppKit.h>

#include <memory>
#include <string>
#include <vector>

#include "file_places.h"
#include "files_panel.h"

/** Where the app keeps what it knows of its transfers (core/exchange.h), made if need be. */
NSString* macFilesNotes();
/** The folders of this Mac that everybody has, the downloads first. */
std::vector<ss::places::Place> macUsualFolders();
/** Opens a folder, only to see whether that can be done: "" – or why not (core/disk.h: word). macOS asks this Mac's user the
 *  first time for the folders it looks after: so here, and not when one of their devices wants it and nobody is at the Mac. */
std::string macTryFolder(const std::string& path);

@interface SSFilesWindow : NSObject <NSWindowDelegate>
@property(nonatomic, readonly) NSWindow* window;
/** The other computer's key. */
@property(nonatomic, readonly) std::string host;
/** What copy and paste in the lists use (tests: one of their own). */
@property(nonatomic, strong) NSPasteboard* pasteboard;
/** Opens a folder of this Mac in the Finder – the folder, never a file that came (tests: only noted). */
@property(nonatomic, copy) void (^openFolder)(NSString* path);
/** Another folder of this Mac is open: where the next window begins. */
@property(nonatomic, copy) void (^onFolder)(NSString* path);
@property(nonatomic, copy) void (^onClosed)(void);

/** home: the folder of this Mac to begin with; ask: the exchange's (core/exchange.h). */
- (instancetype)initWithHost:(const std::string&)host name:(const std::string&)name own:(const std::string&)own home:(NSString*)home ask:(ss::filepanel::Panel::Ask)ask;
/** What the exchange tells ({type: "files"}), on the main thread. */
- (void)event:(const ss::Json&)e;
- (void)show;
/** The connection is over: the window goes, what is on its way stays with the exchange. */
- (void)close;
- (const ss::filepanel::Panel&)panel;
@end
