// Zeylu for macOS – the „Indítás és BIOS” window of one of the account's computers: what that one can do about its own start,
// what was asked of it from here and how far that is, what is known of its firmware. What it says is common/power_words.h (the
// same on Windows and on the page); this draws it, and asks before a restart.
#pragma once

#import <AppKit/AppKit.h>

#include <string>

#include "power_words.h"

@interface SSStartWindow : NSObject <NSWindowDelegate>
@property(nonatomic, readonly) NSWindow* window;
/** The computer's key. */
@property(nonatomic, readonly) std::string host;
/** What was pressed: check wake restart firmware console – done (the restart's steps are put away), open (its desktop). near:
 *  it was confirmed that somebody is at it. */
@property(nonatomic, copy) void (^onAction)(const std::string& what, bool near);
@property(nonatomic, copy) void (^onClosed)(void);

- (instancetype)initWithHost:(const std::string&)host;
/** of: as powerwords::page wants it; name, online: as the account's list has them. */
- (void)show:(const ss::Json&)of name:(const std::string&)name online:(bool)online;
- (void)open;
- (void)close;
@end
