// What each of the app's windows has of Windows' own: the dark title bar, the menus, choosing a folder, the user's folders,
// the file manager.
#pragma once

#include <windows.h>

#include <string>
#include <utility>
#include <vector>

#include "file_places.h"
#include "widgets.h"

namespace ss::ui {

// the text boxes' colours, and the ground before the first frame (widgets.h's cField, cText, cWin1)
inline constexpr COLORREF kFieldGdi = RGB(0x1B, 0x1B, 0x1E), kTextGdi = RGB(0xF2, 0xF2, 0xF5), kBgGdi = RGB(0x2E, 0x2E, 0x32);

void styleTitleBar(HWND wnd);

/** Windows' own menu of these entries. (A name may have "&" in it: that would only underline the letter after it.) */
HMENU makeMenu(const std::vector<MenuItem>& items);
/** … opened there on the screen, until something is chosen: its id (0: nothing). */
int openMenu(HWND wnd, const std::vector<MenuItem>& items, POINT at);

/** The user chooses a folder, or more than one (none: they closed it). */
std::vector<std::string> pickFolders(HWND owner, const std::wstring& title, const std::wstring& ok, const std::string& from, bool several);

/** The folders that most things are in: Letöltések, Asztal, Dokumentumok … */
std::vector<places::Place> usualFolders();
/** … and the others that a „Fájlok” window offers, each with its path. */
std::vector<std::pair<std::wstring, std::string>> ownFolders();
std::string homeFolder();
/** On one of its own drives (one on another computer may take long to answer, or be away). */
bool onThisComputer(const std::string& path);
/** What a folder is called by the file manager ("Downloads" is „Letöltések” where Windows speaks Hungarian). */
std::string folderName(const std::string& path);
/** Whether it can be opened now: "", or why not (disk::word). */
std::string tryFolder(const std::string& path);

/** Shown in the file manager – a folder only: a file is never started from here. */
void openFolder(HWND owner, const std::string& path);
void revealFiles(const std::vector<std::string>& paths);

/** Where the app's exchange keeps what it has to know of its transfers (exchange.h). */
std::string filesNotes();

}  // namespace ss::ui
