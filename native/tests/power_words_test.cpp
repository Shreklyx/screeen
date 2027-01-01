// What „Indítás és BIOS” shows (common/power_words.h), held to test/fixtures/power-words.json – as the page's view is
// (test/power-words.test.js) –, and what is concluded from what a computer says of itself (common/power_rules.h): the rows in
// the fixture are the ones that come of its facts. A case: what the exchange told last, the account's list, the moment; then
// the whole view and the question before each restart.
// power_words_test print: the fixture as it would be with today's rules and words (to be read before it is kept).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "power_words.h"

using namespace ss;

static Json toJson(const powerwords::Page& p) {
  Json j = Json::object().set("name", p.name).set("line", p.line).set("checked", p.checked).set("verdict", p.verdict).set("verdictState", p.verdictState).set("there", p.there);
  Json buttons = Json::array(), rows = Json::array(), values = Json::array();
  for (const auto& b : p.buttons) buttons.push(Json::array().push(b.id).push(b.title).push(b.on).push(b.why));
  for (const auto& r : p.rows) rows.push(Json::array().push(r.id).push(r.title).push(r.state).push(r.badge).push(r.why));
  for (const auto& v : p.values) values.push(Json::array().push(v.name).push(v.value).push(v.from));
  j.set("buttons", buttons).set("rows", rows).set("values", values).set("valuesTitle", p.valuesTitle);
  if (!p.wayTitle.empty()) {
    Json way = Json::array();
    for (const auto& s : p.way) way.push(Json::array().push(s.time).push(s.text).push(s.kind));
    j.set("way", way).set("wayTitle", p.wayTitle).set("wayNote", p.wayNote).set("wayOver", p.wayOver).set("wayOpen", p.wayOpen);
  }
  if (!p.wake.empty()) j.set("wake", p.wake).set("wakeBad", p.wakeBad);
  for (const char* id : {"restart", "firmware"}) {
    const powerwords::Question q = powerwords::question(id, p);
    j.set(std::string("ask-") + id, Json::array().push(q.title).push(q.text).push(q.tick).push(q.yes).push(q.no));
  }
  return j;
}

int main(int argc, char** argv) {
#ifdef _WIN32
  _putenv_s("TZ", "UTC0");
  _tzset();
#else
  setenv("TZ", "UTC", 1);
  tzset();
#endif
  std::ifstream f("test/fixtures/power-words.json", std::ios::binary);
  const Json all = Json::parse(std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()));
  const bool print = argc > 1 && !std::strcmp(argv[1], "print");
  int cases = 0, bad = 0;
  Json out = Json::array();
  auto differ = [&](const Json& c, const char* what, const std::string& now, const std::string& want) {
    if (now == want) return;
    ++bad;
    std::printf("HIBA: %s – %s\n  %s\n  helyett %s\n", c["title"].str("").c_str(), what, now.c_str(), want.c_str());
  };
  for (const Json& c : all.items()) {
    ++cases;
    Json of = c["of"];
    if (of["report"].isObject()) {
      const Json rows = power::rows(of["report"]["facts"], of["report"]["trials"]);
      if (!print) differ(c, "a sorok", rows.dump(), of["report"]["rows"].dump());
      of.set("report", Json(of["report"]).set("rows", rows));
    }
    Json now = toJson(powerwords::page(of, c["name"].str(""), c["online"].b(false), c["now"].num(0)));
    if (of["way"].isObject()) {
      now.set("over", powerwords::overPicture(of["way"]));
      Json notes = Json::object(); // (after these states)
      for (const char* was : {"", "sent", "seen"}) {
        const powerwords::Note n = powerwords::noteOf(was, of["way"]);
        if (!n.title.empty()) notes.set(was, Json::array().push(n.title).push(n.text).push(n.tone).push(n.seconds).push(n.steps));
      }
      now.set("notes", notes);
    }
    if (print) out.push(Json(c).set("of", of).set("page", now));
    else
      for (const auto& part : now.fields()) differ(c, part.first.c_str(), part.second.dump(), c["page"][part.first].dump());
    if (!print && now.size() != c["page"].size()) differ(c, "a részek száma", std::to_string(now.size()), std::to_string(c["page"].size()));
  }
  const Json seen = Json::object().set("state", "seen"); // (a note after every state of one that runs, and after no other)
  for (const char* was : {"sent", "going", "waits", "gone", "back", "desk"}) bad += powerwords::noteOf(was, seen).title.empty();
  for (const char* was : {"no", "unsure", "seen", "", "x"}) bad += !powerwords::noteOf(was, seen).title.empty();
  if (print) {
    std::printf("[\n");
    for (size_t i = 0; i < out.size(); i++) std::printf("  %s%s\n", out.items()[i].dump().c_str(), i + 1 < out.size() ? "," : "");
    std::printf("]\n");
    return 0;
  }
  std::printf("power_words_test: %d eset, %d hiba\n", cases, bad);
  return bad || !cases ? 1 : 0;
}
