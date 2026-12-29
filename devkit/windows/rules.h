// What the owner's desktop takes from the runner (devkit/runner/desk.mjs asks): one of these tests, as a build in a
// project's folder made it, with the arguments a test has. Everything else is refused, with the reason. Nothing of
// Windows in here: tested on every system (rules_test.cpp).
#pragma once

#include <string>
#include <vector>

#include "../../native/core/json.h"

namespace desk {

struct Test {
  const char* id;
  const char* program; // (its file's name, without .exe)
  const char* title;
  int minutes; // at the most
};
const std::vector<Test>& tests();

struct Request {
  std::string runId, nonce, program, sha256;
  std::string line; // the whole command line
  const Test* test = nullptr;
  int minutes = 0;
};

/** Why the desktop does not start this ("" – it does, `out` says how). `state`: the runner's folder, C:\ZeyluDev\adat. */
std::string refusal(const ss::Json& asked, const std::string& state, Request& out);

/** A run's name: also a folder's, so nothing else than letters, digits and - _ */
bool isRunId(const std::string& s);

/** One argument as a Windows program reads it back. */
std::string quoted(const std::string& argument);

/** The runner's status.json, in words for the owner's window. */
struct Shown {
  bool connected = false, running = false;
  std::string title;       // the window's (and its button on the taskbar)
  std::string connections; // "MacBook, 14:05 óta"
  std::string work;        // what runs
};
Shown shown(const ss::Json& status, int utcOffsetMinutes);

}  // namespace desk
