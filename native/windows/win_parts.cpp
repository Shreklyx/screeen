#include "win_parts.h"

#include <dwmapi.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstring>

#include "channel.h"
#include "disk.h"
#include "text.h"

namespace ss::ui {

using Microsoft::WRL::ComPtr;

/** The dark title bar and rounded corners (Windows 11; ignored where unknown). */
void styleTitleBar(HWND wnd) {
  typedef HRESULT(WINAPI * SetAttr)(HWND, DWORD, LPCVOID, DWORD);
  static SetAttr set = [] {
    SetAttr f = nullptr;
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
      FARPROC p = GetProcAddress(dwm, "DwmSetWindowAttribute");
      std::memcpy(&f, &p, sizeof f);
    }
    return f;
  }();
  if (!set) return;
  BOOL dark = TRUE;
  set(wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
  COLORREF caption = kBgGdi, text = kTextGdi;
  set(wnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
  set(wnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof text);
  DWORD round = 2; // DWMWCP_ROUND
  set(wnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
}

HMENU makeMenu(const std::vector<MenuItem>& items) {
  HMENU m = CreatePopupMenu();
  for (const MenuItem& i : items) {
    std::wstring text;
    for (wchar_t c : i.text) text.append(c == L'&' ? 2 : 1, c);
    const UINT flags = (i.checked ? MF_CHECKED : 0u) | (i.enabled ? 0u : MF_GRAYED);
    if (!i.sub.empty()) AppendMenuW(m, MF_POPUP | flags, UINT_PTR(makeMenu(i.sub)), text.c_str()); // (it goes with this one)
    else if (text.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    else AppendMenuW(m, MF_STRING | flags, UINT_PTR(i.id), text.c_str());
  }
  return m;
}

int openMenu(HWND wnd, const std::vector<MenuItem>& items, POINT at) {
  HMENU m = makeMenu(items);
  const int chosen = int(TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, at.x, at.y, wnd, nullptr));
  DestroyMenu(m);
  return chosen;
}

std::vector<std::string> pickFolders(HWND owner, const std::wstring& title, const std::wstring& ok, const std::string& from, bool several) {
  ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return {};
  DWORD options = 0;
  dialog->GetOptions(&options);
  if (several) options |= FOS_ALLOWMULTISELECT;
  dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
  dialog->SetTitle(title.c_str());
  dialog->SetOkButtonLabel(ok.c_str());
  ComPtr<IShellItem> start;
  if (!from.empty() && SUCCEEDED(SHCreateItemFromParsingName(widen(from).c_str(), nullptr, IID_PPV_ARGS(&start)))) dialog->SetFolder(start.Get());
  ComPtr<IShellItemArray> chosen;
  if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResults(&chosen)) || !chosen) return {};
  std::vector<std::string> paths;
  DWORD n = 0;
  chosen->GetCount(&n);
  for (DWORD i = 0; i < n; i++) {
    ComPtr<IShellItem> item;
    wchar_t* path = nullptr;
    if (FAILED(chosen->GetItemAt(i, &item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) continue;
    paths.push_back(narrow(path));
    CoTaskMemFree(path);
  }
  return paths;
}

/* ---- the user's folders */

static std::string known(REFKNOWNFOLDERID id, bool make = false) {
  wchar_t* path = nullptr;
  std::string s;
  if (SUCCEEDED(SHGetKnownFolderPath(id, make ? KF_FLAG_CREATE : KF_FLAG_DEFAULT, nullptr, &path)) && path) s = narrow(path);
  CoTaskMemFree(path);
  return s;
}

std::vector<places::Place> usualFolders() {
  std::vector<places::Place> all;
  const std::pair<REFKNOWNFOLDERID, const char*> own[] = {{FOLDERID_Downloads, "Letöltések"}, {FOLDERID_Desktop, "Asztal"}, {FOLDERID_Documents, "Dokumentumok"}};
  for (const auto& [id, name] : own)
    if (const std::string path = known(id); !path.empty()) all.push_back({path, name});
  return all;
}

std::vector<std::pair<std::wstring, std::string>> ownFolders() {
  std::vector<std::pair<std::wstring, std::string>> all;
  for (const places::Place& p : usualFolders()) all.emplace_back(widen(p.name), p.path);
  const std::pair<REFKNOWNFOLDERID, const wchar_t*> more[] = {{FOLDERID_Pictures, L"Képek"}, {FOLDERID_Videos, L"Videók"}, {FOLDERID_Profile, L"Saját mappa"}};
  for (const auto& [id, name] : more)
    if (const std::string path = known(id); !path.empty()) all.emplace_back(name, path);
  return all;
}

std::string homeFolder() { return known(FOLDERID_Profile); }

bool onThisComputer(const std::string& path) {
  if (path.size() < 3 || path[1] != ':') return false;
  const UINT kind = GetDriveTypeW(widen(path.substr(0, 2) + "\\").c_str());
  return kind != DRIVE_REMOTE && kind != DRIVE_NO_ROOT_DIR && kind != DRIVE_UNKNOWN;
}

std::string folderName(const std::string& path) {
  SHFILEINFOW info{};
  if (SHGetFileInfoW(widen(path).c_str(), 0, &info, sizeof info, SHGFI_DISPLAYNAME) && info.szDisplayName[0]) return narrow(info.szDisplayName);
  return places::last(path);
}

std::string tryFolder(const std::string& path) {
  disk::Error e = disk::Error::None;
  const disk::Dir d = disk::Dir::open(path, e);
  if (d) e = d.list([](const disk::Entry&) { return false; });
  return disk::word(e);
}

/* ---- the file manager */

void openFolder(HWND owner, const std::string& path) {
  const std::wstring p = widen(path);
  const DWORD kind = GetFileAttributesW(p.c_str());
  if (kind == INVALID_FILE_ATTRIBUTES || !(kind & FILE_ATTRIBUTE_DIRECTORY)) return;
  ShellExecuteW(owner, L"explore", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void revealFiles(const std::vector<std::string>& paths) {
  if (paths.empty()) return;
  std::string folder, name;
  if (!disk::split(paths[0], folder, name)) return;
  PIDLIST_ABSOLUTE in = ILCreateFromPathW(widen(folder).c_str());
  if (!in) return;
  std::vector<PIDLIST_ABSOLUTE> all;
  std::vector<LPCITEMIDLIST> chosen;
  for (const std::string& p : paths) { // (what a search found may be in several folders: those of the first one's)
    std::string f, n;
    if (all.size() >= 200 || !disk::split(p, f, n) || f != folder) continue;
    if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(widen(p).c_str())) all.push_back(id), chosen.push_back(ILFindLastID(id));
  }
  SHOpenFolderAndSelectItems(in, UINT(chosen.size()), chosen.data(), 0);
  for (PIDLIST_ABSOLUTE id : all) ILFree(id);
  ILFree(in);
}

std::string filesNotes() {
  std::string dir = known(FOLDERID_LocalAppData, true);
  if (dir.empty()) return "";
  for (const char* part : {SS_PICK("Zeylu", "Zeylu Teszt"), "files"}) {
    dir += std::string("\\") + part;
    CreateDirectoryW(widen(dir).c_str(), nullptr);
  }
  return dir;
}

}  // namespace ss::ui
