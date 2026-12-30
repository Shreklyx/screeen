// What was typed or pasted into "Szobakód vagy meghívólink", read the same in both apps: a room's code, a temporary
// invitation's own code, or a whole link. (The page reads the same – public/app.js, `parseCode`, and room-key.js –, and
// test/fixtures/room-codes.json holds all of them to it.)
#pragma once

#include <algorithm>
#include <string>

#include "engine.h"

namespace ss::roomcode {

/** The room in it: its code – and from a link its own key ("abc123.<26 letters>"), which stays with it (the engine sends
 *  only the code to the server; the key proves the sharer), and a temporary invitation's token after "~". */
inline std::string read(std::string s) {
  const size_t hash = s.find('#');
  if (hash != std::string::npos) s = s.substr(hash + 1);
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  const auto letter = [](char c) { return c >= 'a' && c <= 'z'; };
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
  std::string code, key, invite;
  // the invitation's token as it is: its letters' case counts
  const size_t tilde = s.find('~');
  if (tilde != std::string::npos) {
    for (const char c : s.substr(tilde + 1))
      if (letter(lower(c)) || digit(c) || c == '-' || c == '_') invite += c;
    s = s.substr(0, tilde);
    if (invite.size() != 22) invite.clear();
  }
  bool inKey = false;
  for (const char ch : s) {
    if (ch == '.' && !inKey) {
      inKey = true;
      continue;
    }
    const char c = lower(ch);
    if (!inKey && (letter(c) || digit(c))) code += c;
    else if (inKey && (letter(c) || (c >= '2' && c <= '7'))) key += c;
  }
  return (key.size() == 26 ? code + "." + key : code) + (invite.empty() ? "" : "~" + invite);
}

/** The code alone, as shown (without the key, or an invitation). */
inline std::string only(const std::string& room) { return room.substr(0, std::min(room.find('.'), room.find('~'))); }

/** Opened as a temporary invitation's guest: with its link – or its own code, typed. Such a one only ever watches. */
inline bool guest(const std::string& room) { return room.find('~') != std::string::npos || roomkey::invitePass(room); }

}  // namespace ss::roomcode
