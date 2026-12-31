#include "names.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace ss::names {

namespace {

constexpr size_t kLongest = 255; // (bytes: nothing longer fits everywhere)
const char kPrefix[] = ".zeylu-", kSuffix[] = ".resz";

bool forWindows(unsigned char c) { return c >= 0x20 && !std::strchr("<>:\"/\\|?*", c); }

/** CON, NUL, COM1 …: devices on Windows, whatever comes after a dot. */
bool device(const std::string& name) {
  std::string stem = name.substr(0, name.find('.'));
  while (!stem.empty() && stem.back() == ' ') stem.pop_back();
  std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  for (const char* d : {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"})
    if (stem == d) return true;
  if (stem.compare(0, 3, "COM") != 0 && stem.compare(0, 3, "LPT") != 0) return false;
  const std::string digit = stem.substr(3);
  return (digit.size() == 1 && std::isdigit(static_cast<unsigned char>(digit[0]))) || digit == "\xC2\xB9" || digit == "\xC2\xB2" || digit == "\xC2\xB3"; // (¹ ² ³ too)
}

/** Its first n bytes, no letter cut in two. */
std::string head(const std::string& s, size_t n) {
  if (s.size() <= n) return s;
  while (n && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
  return s.substr(0, n);
}

/** Where its ending begins (".tar.gz" is one; a hidden file's first dot is not). */
size_t ending(const std::string& name) {
  size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0) return name.size();
  if (dot >= 5 && name.compare(dot - 4, 4, ".tar") == 0) dot -= 4;
  return dot;
}

}  // namespace

System systemOf(const std::string& os) { return os == "windows" ? System::Windows : os == "mac" ? System::Mac : System::Other; }

bool utf8(const std::string& s) {
  for (size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    const size_t more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 9;
    if (more == 9 || i + more >= s.size()) return false;
    uint32_t point = more ? c & (0x3Fu >> more) : c;
    for (size_t k = 1; k <= more; k++) {
      const auto d = static_cast<unsigned char>(s[i + k]);
      if ((d & 0xC0) != 0x80) return false;
      point = point << 6 | (d & 0x3Fu);
    }
    if ((more == 2 && point < 0x800) || (more == 3 && point < 0x10000) || point > 0x10FFFF || (point >= 0xD800 && point < 0xE000)) return false;
    i += more + 1;
  }
  return true;
}

bool single(const std::string& name) {
  return !name.empty() && name.size() <= kLongest && name != "." && name != ".." && name.find('/') == std::string::npos && name.find('\\') == std::string::npos &&
         name.find('\0') == std::string::npos && utf8(name);
}

bool fits(const std::string& name, System system) {
  if (!single(name)) return false;
  if (system != System::Windows) return true;
  return std::all_of(name.begin(), name.end(), [](char c) { return forWindows(static_cast<unsigned char>(c)); }) && name.back() != ' ' && name.back() != '.' && !device(name);
}

std::string fitting(const std::string& name, System system) {
  std::string s;
  for (char c : name)
    s += !c || c == '/' || (system == System::Windows && !forWindows(static_cast<unsigned char>(c))) || c == '\\' ? '_' : c;
  if (system == System::Windows) {
    const size_t end = s.find_last_not_of(" .") + 1; // (npos + 1: 0)
    if (end < s.size()) s = s.substr(0, end) + "_";
    if (device(s)) s = "_" + s;
  }
  if (s.empty() || s == "." || s == "..") s = "_";
  if (s.size() > kLongest) {
    const std::string tail = s.substr(ending(s));
    s = tail.size() < 32 ? head(s.substr(0, s.size() - tail.size()), kLongest - tail.size()) + tail : head(s, kLongest);
  }
  return s;
}

std::string another(const std::string& name, unsigned n) {
  const std::string number = " (" + std::to_string(n) + ")";
  size_t dot = ending(name);
  if (name.size() - dot > 32) dot = name.size(); // (no ending: a sentence with a dot in it)
  return head(name.substr(0, dot), kLongest - number.size() - (name.size() - dot)) + number + name.substr(dot);
}

std::string lowered(const std::string& s) {
  std::string l;
  for (size_t i = 0; i < s.size(); i++) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      l += char(std::tolower(c));
      continue;
    }
    if (c < 0xC3 || c > 0xC5 || i + 1 >= s.size()) {
      l += s[i];
      continue;
    }
    unsigned u = unsigned(c & 0x1F) << 6 | (static_cast<unsigned char>(s[++i]) & 0x3F);
    if (u >= 0xC0 && u <= 0xDE && u != 0xD7) u += 0x20;
    else if (u == 0x178) u = 0xFF; // (Ÿ)
    else if ((u >= 0x139 && u <= 0x148) || (u >= 0x179 && u <= 0x17E)) u += u & 1; // (there the capital is the odd one)
    else if (u >= 0x100 && u <= 0x177 && u != 0x130 && u != 0x131 && u != 0x138 && u != 0x149) u |= 1;
    l += char(0xC0 | u >> 6);
    l += char(0x80 | (u & 0x3F));
  }
  return l;
}

std::string folded(const std::string& s) {
  // U+00C0 … U+017F
  static const char letters[] =
      "aaaaaaaceeeeiiiidnooooo?ouuuuytsaaaaaaaceeeeiiiidnooooo?ouuuuyty"
      "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkklllllll"
      "lllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
  std::string f;
  for (size_t i = 0; i < s.size(); i++) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      f += char(std::tolower(c));
    } else if (c >= 0xC3 && c <= 0xC5 && i + 1 < s.size()) {
      const char l = letters[(size_t(c & 0x1F) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3F)) - 0xC0];
      if (l == '?') f += s.substr(i, 2);
      else f += l;
      i++;
    } else if (c == 0xCC && i + 1 < s.size()) {
      i++; // (an accent of its own: the letter before it was said already)
    } else {
      f += s[i];
    }
  }
  return f;
}

std::string partial(const std::string& transfer, uint32_t index) { return kPrefix + transfer.substr(0, 32) + "-" + std::to_string(index) + kSuffix; }

bool isPartial(const std::string& name) {
  const size_t p = sizeof kPrefix - 1, s = sizeof kSuffix - 1;
  if (name.size() <= p + s || name.compare(0, p, kPrefix) != 0 || name.compare(name.size() - s, s, kSuffix) != 0) return false;
  return std::all_of(name.begin() + long(p), name.end() - long(s), [](unsigned char c) { return std::isxdigit(c) || c == '-'; });
}

}  // namespace ss::names
