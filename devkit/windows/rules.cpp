#include "rules.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace desk {

const std::vector<Test>& tests() {
  static const std::vector<Test> list = {
    {"gpu", "zeylu_gputest", "Kép: rögzítés, kódolás, megjelenítés", 10},
    {"audio", "zeylu_audiotest", "Hang: rendszerhang, mikrofon, szinkron", 10},
    {"hid", "zeylu_gputest", "Bemenet a tesztablakban", 10},
    {"session", "zeylu_gputest", "Élőkép a tesztablakból", 90},
  };
  return list;
}

static bool all(const std::string& s, size_t least, size_t most, const char* others) {
  return s.size() >= least && s.size() <= most && std::all_of(s.begin(), s.end(), [&](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c && std::string(others).find(c) != std::string::npos);
  });
}
static bool hex(const std::string& s, size_t n) {
  return s.size() == n && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
static std::string lower(std::string s) {
  for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
  return s;
}

bool isRunId(const std::string& s) { return all(s, 4, 60, "-_") && s[0] != '-'; }

std::string quoted(const std::string& a) {
  if (!a.empty() && a.find_first_of(" \t\n\v\"") == std::string::npos) return a;
  std::string out = "\"";
  size_t slashes = 0;
  for (char c : a) {
    if (c == '\\') { slashes++; continue; }
    out.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
    slashes = 0;
    out += c;
  }
  out.append(slashes * 2, '\\');
  return out + '"';
}

/** Is `file` below `dir` as it is written – no step up, no other stream or device, no name Windows reads otherwise? */
static bool below(const std::string& file, const std::string& dir) {
  if (file.size() <= dir.size() + 1 || lower(file.substr(0, dir.size())) != lower(dir) || file[dir.size()] != '\\') return false;
  std::string part;
  for (char c : file.substr(dir.size() + 1) + '\\') {
    if (c != '\\') {
      if ((unsigned char)c < 32 || std::string("/:*?\"<>|").find(c) != std::string::npos) return false;
      part += c;
      continue;
    }
    if (part.empty() || part.back() == '.' || part.back() == ' ') return false;
    part.clear();
  }
  return true;
}

std::string refusal(const ss::Json& asked, const std::string& state, Request& out) {
  out = Request{};
  out.runId = asked["runId"].str("");
  out.nonce = asked["nonce"].str("");
  if (!isRunId(out.runId)) return "hibás futásazonosító";
  if (!hex(out.nonce, 32)) return "hibás kérés";
  for (const Test& t : tests()) if (asked["test"].str("") == t.id) out.test = &t;
  if (!out.test) return "ismeretlen próba";
  out.program = asked["program"].str("");
  const std::string name = std::string("\\") + out.test->program + ".exe";
  if (!below(out.program, state + "\\work") || lower(out.program).size() < name.size() || lower(out.program).substr(out.program.size() - name.size()) != name)
    return "nem a projekt lefordított tesztprogramja";
  out.sha256 = asked["sha256"].str("");
  if (!hex(out.sha256, 64)) return "hiányzik a program ellenőrzőösszege";
  out.minutes = int(asked["minutes"].num(0));
  if (out.minutes < 1) return "hiányzik az időkorlát";
  out.minutes = std::min(out.minutes, out.test->minutes);
  // --test <name> --run <run> --out <its own folder>, then words without anything special in them
  const std::vector<std::string> first = {"--test", out.test->id, "--run", out.runId, "--out", state + "\\desk\\out\\" + out.runId};
  const auto& args = asked["args"].items();
  if (!asked["args"].isArray() || args.size() < first.size() || args.size() > first.size() + 24) return "hibás paraméterek";
  out.line = quoted(out.program);
  for (size_t i = 0; i < args.size(); i++) {
    const std::string a = args[i].str("");
    if (i < first.size() ? lower(a) != lower(first[i]) : !all(a, 1, 200, "-_=.,:+[]/~#")) return "hibás paraméterek";
    out.line += ' ' + quoted(a);
  }
  return "";
}

/** "2026-12-29T13:05:09.123Z" → "14:05" where the clock is `offset` minutes ahead of UTC. */
static std::string clock(const std::string& iso, int offset) {
  int h = 0, m = 0;
  if (iso.size() < 16 || iso[10] != 'T' || std::sscanf(iso.c_str() + 11, "%2d:%2d", &h, &m) != 2) return "";
  const int at = ((h * 60 + m + offset) % 1440 + 1440) % 1440;
  char out[16];
  std::snprintf(out, sizeof out, "%02d:%02d", at / 60, at % 60);
  return out;
}

Shown shown(const ss::Json& status, int offset) {
  Shown s;
  std::string names;
  for (const ss::Json& c : status["clients"].items()) {
    const std::string name = c["name"].str("ismeretlen"), since = clock(c["since"].str(""), offset);
    names += (names.empty() ? "" : ", ") + name;
    s.connections += (s.connections.empty() ? "" : "\n") + name + (since.empty() ? "" : ", " + since + " óta");
  }
  for (const ss::Json& j : status["running"].items()) s.work += (s.work.empty() ? "" : "\n") + j["title"].str("");
  s.connected = !names.empty();
  s.running = !s.work.empty();
  if (!s.connected) s.connections = "Most senki nem csatlakozik.";
  if (!s.running) s.work = "Most nem fut semmi.";
  s.title = s.connected ? "● Fejlesztői kapcsolat: " + names : "Zeylu fejlesztői tesztgép";
  return s;
}

}  // namespace desk
