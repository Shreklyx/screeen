// What the release's native-latest.json says of updates, read the same way by the Mac and the Windows app. An answer
// that is not one – an error page, a hotel network's sign-in page, a file cut in two – is "could not be checked", never
// "this is the newest version".
#pragma once

#include <cstdint>
#include <string>

#include "crypto.h"
#include "json.h"

namespace ss::feed {

enum class State { Unknown, Current, Available };

struct Update {
  State state = State::Unknown;
  std::string version, file;
  std::string sha256; // of the file, lower-case hex (empty: a release from before it was said)
};

/** 2.2.152 */
inline bool dotted(const std::string& v) {
  bool digit = false;
  for (char c : v) {
    if (c >= '0' && c <= '9') digit = true;
    else if (c == '.' && digit) digit = false;
    else return false;
  }
  return digit && v.size() < 32;
}

/** a > b, part by part: 2.10 is newer than 2.9 */
inline bool newer(const std::string& a, const std::string& b) {
  size_t i = 0, j = 0;
  while (i < a.size() || j < b.size()) {
    unsigned long long x = 0, y = 0;
    for (; i < a.size() && a[i] != '.'; i++) x = x * 10 + unsigned(a[i] - '0');
    for (; j < b.size() && b[j] != '.'; j++) y = y * 10 + unsigned(b[j] - '0');
    if (x != y) return x > y;
    i++;
    j++;
  }
  return false;
}

/** A file of the release by its name alone: no folder, no other address. */
inline bool plainName(const std::string& f) {
  if (f.empty() || f.size() > 120 || f[0] == '.') return false;
  for (char c : f)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return false;
  return true;
}

inline bool hash(const std::string& h) {
  if (h.size() != 64) return false;
  for (char c : h)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

/** `platform`: "mac" or "windows". `current`: the version that asks. */
inline Update read(const std::string& text, const char* platform, const std::string& current) {
  const Json j = Json::parse(text);
  if (!j.isObject()) return {};
  Update u;
  u.version = j["version"].str("");
  u.file = j[platform].str("");
  u.sha256 = j["sha256"].isObject() ? j["sha256"][platform].str("") : "";
  if (!dotted(u.version) || !plainName(u.file) || (!u.sha256.empty() && !hash(u.sha256))) return {};
  u.state = newer(u.version, current) ? State::Available : State::Current;
  return u;
}

/** What was downloaded is what the release says it is (one that says nothing: taken as it is). */
inline bool arrived(const uint8_t* data, size_t n, const std::string& sha256) {
  if (sha256.empty()) return n > 0;
  uint8_t sum[32];
  ss::sha256(data, n, sum);
  std::string hex;
  for (uint8_t b : sum) {
    hex += "0123456789abcdef"[b >> 4];
    hex += "0123456789abcdef"[b & 15];
  }
  return hex == sha256;
}

}  // namespace ss::feed
