// The Mac's clipboard for the shared one of a control session (core/clip.h).
#pragma once

#import <AppKit/AppKit.h>

#include <memory>

#include "clip.h"

namespace ss {

/** Whether macOS lets this app read what other apps copied (macOS 15.4: Rendszerbeállítások › Adatvédelem és biztonság ›
 *  Beillesztés más appokból). New: it has never read any, and is not in that list yet. What a paste asks for is not subject
 *  to it, macOS says. */
enum class ClipAccess { Yes, New, Ask, No };
ClipAccess macClipAccess(NSPasteboard* of);
/** Looks at it once, and keeps nothing: macOS asks its user, and lists the app there from then on. */
void macClipLook(NSPasteboard* of);

/** This Mac's clipboard; only used on the main thread. (Tests: a pasteboard of their own.) */
std::shared_ptr<clip::Board> macBoard(NSPasteboard* of);
/** nil: one that no other app sees (a trial of the app leaves this Mac's alone). */
clip::Setup macClipboard(NSPasteboard* of);

/** The picture in the form the other system takes it (PNG); empty: it is none, or too big. */
Bytes macPng(const Bytes& picture);

} // namespace ss
