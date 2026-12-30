// UTF-8 (the engine, the server) ↔ the wide strings Windows takes. (Made here on a system whose wide characters are whole
// ones: the tests of the app's screens run there too.)
#pragma once

#include <cstdint>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace ss {

#ifdef _WIN32
inline std::string narrow(const wchar_t* w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return "";
  std::string s(size_t(n - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
  return s;
}

inline std::wstring widen(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
  return w;
}
#else
static_assert(sizeof(wchar_t) == 4, "a wide character is a whole one here");

inline std::string narrow(const wchar_t* w) {
  std::string s;
  for (; *w; w++) {
    const uint32_t c = uint32_t(*w);
    if (c < 0x80) s += char(c);
    else if (c < 0x800) s += {char(0xC0 | c >> 6), char(0x80 | (c & 63))};
    else if (c < 0x10000) s += {char(0xE0 | c >> 12), char(0x80 | (c >> 6 & 63)), char(0x80 | (c & 63))};
    else s += {char(0xF0 | c >> 18), char(0x80 | (c >> 12 & 63)), char(0x80 | (c >> 6 & 63)), char(0x80 | (c & 63))};
  }
  return s;
}

inline std::wstring widen(const std::string& s) {
  std::wstring w;
  for (size_t i = 0; i < s.size();) {
    const uint8_t b = uint8_t(s[i++]);
    const int more = b < 0x80 ? 0 : b >> 5 == 6 ? 1 : b >> 4 == 14 ? 2 : b >> 3 == 30 ? 3 : -1;
    uint32_t c = more <= 0 ? b : b & (0x3Fu >> more);
    bool good = more >= 0;
    for (int k = 0; good && k < more; k++) {
      good = i < s.size() && (uint8_t(s[i]) & 0xC0) == 0x80;
      if (good) c = c << 6 | (uint8_t(s[i++]) & 63);
    }
    w += good ? wchar_t(c) : wchar_t(0xFFFD);
  }
  return w;
}
#endif

inline std::string narrow(const std::wstring& w) { return narrow(w.c_str()); }

}  // namespace ss
