// In-app updates: native-latest.json on the "desktop-latest" release says the newest version; the
// installer is downloaded and run silently (it starts the app again).
#include "update.h"

#include <windows.h>
#include <winhttp.h>

#include <vector>
#include <cstdint>

#include "channel.h"
#include "gpu.h"
#include "json.h"

namespace ss {

const char* kFeed = SS_PICK("https://github.com/Shreklyx/screeen/releases/download/desktop-latest", ""); // (a test build has none)

namespace {

/** GET a URL (following redirects); the body is passed on in pieces. False on any error. */
bool httpGet(const std::string& url, const std::function<bool(const uint8_t*, size_t, uint64_t total)>& body) {
  std::wstring w = widen(url);
  URL_COMPONENTS u{};
  u.dwStructSize = sizeof u;
  wchar_t host[256] = L"", path[2048] = L"";
  u.lpszHostName = host;
  u.dwHostNameLength = 255;
  u.lpszUrlPath = path;
  u.dwUrlPathLength = 2047;
  if (!WinHttpCrackUrl(w.c_str(), 0, 0, &u)) return false;
  HINTERNET s = WinHttpOpen(L"ScreenShare", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!s) s = WinHttpOpen(L"ScreenShare", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!s) return false;
  bool ok = false;
  HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
  HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
  if (r && WinHttpSendRequest(r, L"Cache-Control: no-cache\r\n", DWORD(-1), nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    wchar_t len[32] = L"";
    DWORD lenSize = sizeof len;
    uint64_t total = WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len, &lenSize, WINHTTP_NO_HEADER_INDEX) ? _wcstoui64(len, nullptr, 10) : 0;
    if (status == 200) {
      std::vector<uint8_t> buf(64 * 1024);
      ok = true;
      for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(r, buf.data(), DWORD(buf.size()), &got)) {
          ok = false;
          break;
        }
        if (!got) break;
        if (!body(buf.data(), got, total)) {
          ok = false;
          break;
        }
      }
    }
  }
  if (r) WinHttpCloseHandle(r);
  if (c) WinHttpCloseHandle(c);
  WinHttpCloseHandle(s);
  return ok;
}

}  // namespace

feed::State checkForUpdate(const std::string& current, UpdateInfo& out) {
  if (kTestBuild) return feed::State::Current; // (the updates are the released app's)
  std::string text;
  if (!httpGet(std::string(kFeed) + "/native-latest.json", [&](const uint8_t* d, size_t n, uint64_t) {
        text.append(reinterpret_cast<const char*>(d), n);
        return text.size() < 65536;
      }))
    return feed::State::Unknown;
  const feed::Update found = feed::read(text, "windows", current);
  if (found.state == feed::State::Available) out = {found.version, std::string(kFeed) + "/" + found.file, found.sha256};
  return found.state;
}

bool downloadAndInstall(const UpdateInfo& info, const std::function<void(int)>& progress) {
  if (kTestBuild) return false;
  // whole in memory first (a few MB): nothing is started, or left on the disk, that did not arrive as it should
  std::vector<uint8_t> file;
  uint64_t expected = 0;
  int lastPct = -1;
  const bool came = httpGet(info.url, [&](const uint8_t* d, size_t n, uint64_t total) {
    if (file.size() + n > 256u << 20) return false;
    file.insert(file.end(), d, d + n);
    expected = total;
    int pct = total ? int(file.size() * 100 / total) : -1;
    if (pct != lastPct && progress) progress(lastPct = pct);
    return true;
  });
  if (!came || file.size() < 100000 || (expected && file.size() != expected) || !feed::arrived(file.data(), file.size(), info.sha256)) return false;
  wchar_t dir[MAX_PATH];
  if (!GetTempPathW(MAX_PATH, dir)) return false;
  std::wstring path = std::wstring(dir) + L"ScreenShare-Setup-" + widen(info.version) + L".exe";
  HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool kept = WriteFile(f, file.data(), DWORD(file.size()), &written, nullptr) && written == file.size();
  CloseHandle(f);
  if (!kept) { // (no room on the disk)
    DeleteFileW(path.c_str());
    return false;
  }
  // silent install; the installer starts the new version when it is done
  std::wstring cmd = L"\"" + path + L"\" /S /run";
  STARTUPINFOW si{sizeof si};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

}  // namespace ss
