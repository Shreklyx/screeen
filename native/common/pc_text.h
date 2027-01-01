// What a Windows PC writes of itself as text, taken apart: its maker's settings (Lenovo's own form), and events as the log
// gives them (XML). Portable, so that it is tested everywhere; windows/machine_win.cpp and windows/firmware_desk.cpp ask for it.
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace ss::pctext {

inline std::string trimmed(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

/** A setting that may be shown: nothing about passwords or codes, not even whether there is one. */
inline bool shown(const std::string& name) {
  std::string low;
  for (char c : name) low += char(std::tolower(uint8_t(c)));
  for (const char* bad : {"password", "passcode", "passphrase", "pincode", "pin code", "recovery key", "serial", "asset", "uuid", "owner"})
    if (low.find(bad) != std::string::npos) return false;
  return !low.empty();
}

/** Lenovo_BiosSetting.CurrentSetting: "WakeOnLAN,Primary;[Optional:Primary,Automatic,Disabled][Status:ShowOnly]". */
inline bool lenovo(const std::string& s, std::string& name, std::string& value) {
  const size_t comma = s.find(',');
  if (comma == std::string::npos || !comma) return false;
  name = trimmed(s.substr(0, comma));
  size_t end = s.find(';', comma + 1);
  const size_t more = s.find('[', comma + 1);
  if (more != std::string::npos && (end == std::string::npos || more < end)) end = more;
  value = trimmed(s.substr(comma + 1, end == std::string::npos ? std::string::npos : end - comma - 1));
  return !name.empty() && !value.empty();
}

/** An event's <Data Name='…'>value</Data>. */
inline std::string data(const std::string& xml, const std::string& name) {
  for (const char quote : {'\'', '"'}) {
    const size_t at = xml.find("Name=" + std::string(1, quote) + name + quote);
    if (at == std::string::npos) continue;
    const size_t open = xml.find('>', at), close = open == std::string::npos ? open : xml.find('<', open);
    if (close == std::string::npos || xml[open - 1] == '/') return "";
    return trimmed(xml.substr(open + 1, close - open - 1));
  }
  return "";
}

/** "2026-12-31T10:20:30.1234567Z" (UTC) as ms since 1970; 0: it is not one. */
inline double utc(const std::string& s) {
  int y, mo, d, h, mi;
  double sec;
  if (std::sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%lf", &y, &mo, &d, &h, &mi, &sec) != 6 || y < 1971 || y > 9999 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
  const int64_t a = y - (mo <= 2), era = a / 400, yoe = a - era * 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return double((era * 146097 + doe - 719468) * 86400 + h * 3600 + mi * 60) * 1000 + sec * 1000;
}

/** When the event was written. */
inline double written(const std::string& xml) {
  const size_t at = xml.find("SystemTime=");
  return at == std::string::npos || at + 12 > xml.size() ? 0 : utc(xml.substr(at + 12, 40));
}

/** The number a field holds: 1, "0x1"; -1: none. */
inline long number(const std::string& s) {
  if (s.empty() || !std::isdigit(uint8_t(s[0]))) return -1;
  return std::strtol(s.c_str(), nullptr, 0);
}

/** A network adapter as the power manager and as the network calls it: the second of two like ones is "… #2" in one of them. */
inline bool same(const std::string& a, const std::string& b) {
  auto plain = [](const std::string& s) {
    const size_t at = s.rfind(" #");
    return at != std::string::npos && at + 2 < s.size() && s.find_first_not_of("0123456789", at + 2) == std::string::npos ? s.substr(0, at) : s;
  };
  return !a.empty() && (a == b || (plain(a) == plain(b) && (plain(a) == a || plain(b) == b)));
}

}  // namespace ss::pctext
