// What a PC's firmware says of itself in its SMBIOS tables (DMTF DSP0134): who made it, which board and which firmware is in
// it, what started it this time, and whether it tells of a management controller. Serial numbers and the machine's own number
// are left out: nobody needs them here. Portable – Windows hands the tables over as they are (machine_win.cpp), the tests make
// them up –, and nothing in it is believed: lengths and strings are checked, whatever the firmware wrote.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ss::smbios {

struct Tables {
  bool any = false;                                 // there was at least one table that could be read
  std::string biosMaker, biosVersion, biosDate;     // type 0
  std::string biosRelease;                          // … "1.24" ("": it does not say)
  std::string maker, model, version, family;        // type 1
  std::string boardMaker, board, boardVersion;      // type 2
  std::string startedBy;                            // type 1: button lan timer power pme modem other ("": it does not say)
  std::string body;                                 // type 3: desktop laptop server other ("")
  bool controller = false;                          // type 38 (IPMI) or 42 (a management controller's host interface)
  bool amt = false;                                 // type 130, as Intel's firmware writes it: it has AMT. (Not that it is set up, let alone that it gives a picture.)
};

namespace detail {
/** A structure's string n (from 1), as text that can be shown: no control characters, no blanks around it, not endless. */
inline std::string text(const uint8_t* from, const uint8_t* end, uint8_t n) {
  if (!n) return "";
  while (--n) {
    while (from < end && *from) ++from;
    if (from >= end || ++from >= end || !*from) return ""; // (there is no such string)
  }
  std::string s;
  for (; from < end && *from && s.size() < 120; ++from) s += *from < 0x20 || *from == 0x7F ? ' ' : *from < 0x80 ? char(*from) : '?';
  const size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
/** What makers leave in there when they have nothing to say. */
inline std::string said(std::string s) {
  static const char* const nothing[] = {"To Be Filled By O.E.M.", "To be filled by O.E.M.", "System Product Name", "System manufacturer", "System Version", "Default string", "Not Applicable",
                                        "Not Specified", "None", "N/A", "INVALID", "Undefined", "SKU"};
  for (const char* one : nothing)
    if (s == one) return "";
  return s;
}
}  // namespace detail

/** The tables, one after the other (without the eight bytes that Windows puts before them). */
inline Tables read(const uint8_t* p, size_t n) {
  Tables t;
  const uint8_t* const end = p + n;
  while (size_t(end - p) >= 4 && p[1] >= 4 && size_t(end - p) >= p[1]) {
    const uint8_t type = p[0], length = p[1];
    const uint8_t* const strings = p + length;
    const uint8_t* next = strings; // (its strings end with two zeros, even when there are none)
    while (size_t(end - next) >= 2 && (next[0] || next[1])) ++next;
    if (size_t(end - next) < 2) break; // (cut off)
    auto at = [&](size_t i) { return i < length ? p[i] : uint8_t(0); };
    auto text = [&](size_t i) { return detail::said(detail::text(strings, next + 1, at(i))); };
    if (type == 0 && t.biosMaker.empty() && t.biosVersion.empty()) {
      t.biosMaker = text(4), t.biosVersion = text(5), t.biosDate = text(8);
      if (length > 0x15 && at(0x14) != 0xFF && at(0x15) != 0xFF) t.biosRelease = std::to_string(at(0x14)) + "." + std::to_string(at(0x15));
    } else if (type == 1 && t.maker.empty() && t.model.empty()) {
      t.maker = text(4), t.model = text(5), t.version = text(6), t.family = text(0x1A);
      const uint8_t by = at(0x18);
      t.startedBy = by == 3 ? "timer" : by == 4 ? "modem" : by == 5 ? "lan" : by == 6 ? "button" : by == 7 ? "pme" : by == 8 ? "power" : by == 1 ? "other" : "";
    } else if (type == 2 && t.board.empty()) {
      t.boardMaker = text(4), t.board = text(5), t.boardVersion = text(6);
    } else if (type == 3 && t.body.empty()) {
      const uint8_t kind = at(5) & 0x7F;
      if (kind >= 3 && kind <= 7) t.body = "desktop";
      else if ((kind >= 8 && kind <= 12) || kind == 14 || (kind >= 30 && kind <= 32)) t.body = "laptop";
      else if (kind == 17 || kind == 23 || kind == 28) t.body = "server";
      else if (kind == 13 || kind == 15 || kind == 16 || (kind >= 33 && kind <= 36)) t.body = "desktop";
      else if (kind) t.body = "other";
    } else if (type == 38 || type == 42) {
      t.controller = true;
    } else if (type == 130 && at(4) == '$' && at(5) == 'A' && at(6) == 'M' && at(7) == 'T') {
      t.amt = t.amt || at(8) == 1;
    }
    t.any = true;
    p = next + 2;
    if (type == 127) break; // (the last one)
  }
  return t;
}

}  // namespace ss::smbios
