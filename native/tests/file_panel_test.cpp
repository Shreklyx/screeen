// The „Fájlok” panel's words and what it does (common/file_words.h, common/files_panel.h), against the examples that the
// page's twin is held to as well (test/fixtures/file-words.json, test/file-panel.test.js): every reason has its sentence;
// what the exchange tells becomes the two folders, the cards and the question; what is pressed becomes the right request –
// and nothing is asked twice, copied into the wrong folder, or replaced without a word.
// Run from the project's folder (CTest does).
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "files_panel.h"

using namespace ss;
using namespace ss::filepanel;

static int failures = 0, checks = 0;
static std::string current;

static void same(const std::string& what, const std::string& got, const std::string& want) {
  checks++;
  if (got == want) return;
  failures++;
  std::printf("FAILED (%s, %s):\n  got %s\n  not %s\n", current.c_str(), what.c_str(), got.c_str(), want.c_str());
}

static const char* toneOf(panel::Tone t) { return t == panel::Tone::On ? "on" : t == panel::Tone::Remote ? "remote" : t == panel::Tone::Warn ? "warn" : "off"; }

static Json said(const std::string& what, const Json& a) {
  const std::vector<Json>& f = a.items();
  auto n = [&](size_t i) { return i < f.size() ? f[i].num(0) : 0; };
  auto s = [&](size_t i) { return i < f.size() ? f[i].str("") : std::string(); };
  if (what == "count") return filewords::count(uint64_t(n(1)));
  if (what == "size") return filewords::size(bytesOf(f[1]));
  if (what == "left") return filewords::left(n(1));
  if (what == "why") return filewords::why(s(1), f[2].b(false));
  if (what == "noFiles") return filewords::noFiles(s(1));
  if (what == "title") return filewords::title(s(1), uint64_t(n(2)));
  if (what == "line") return filewords::line(f[1]);
  if (what == "percent") return filewords::percent(filewords::part(f[1]));
  if (what == "before") return before(s(1), s(2));
  if (what == "date") return dateText(n(1));
  if (what == "parent") return Panel::parent(s(1));
  if (what == "join") return Panel::join(s(1), s(2));
  if (what == "hostRoute") return filewords::hostRoute(f[1]);
  if (what == "hostLine") return filewords::hostLine(f[1]);
  if (what == "leaving") return filewords::leaving(int(n(1)));
  return "?";
}

/** What is asked for of a side, a card, the question: only those keys. */
static Json shown(const Side& s, const Json& want) {
  Json rows = Json::array();
  const bool notes = want["notes"].b(false);
  for (const Row& r : s.rows) {
    Json row = Json::array().push(r.kind).push(r.name).push(r.size);
    if (notes) row.push(r.note);
    rows.push(row);
  }
  Json all = Json::object().set("computer", s.computer).set("path", s.path).set("crumbs", listOf(s.crumbs)).set("free", s.free).set("empty", s.empty).set("rows", rows);
  all.set("search", s.search).set("searching", s.searching).set("loading", s.loading).set("more", s.more).set("takes", s.takes).set("gives", s.gives).set("notes", notes);
  all.set("old", s.old).set("opened", s.opened).set("came", s.came);
  Json only = Json::object();
  for (const auto& k : want.fields()) only.set(k.first, all[k.first]);
  return only;
}
static Json shown(const Card& c, const Json& want) {
  Json actions = Json::array();
  for (const panel::Action& a : c.actions) actions.push(a.id);
  Json all = Json::object().set("id", c.id).set("title", c.title).set("route", c.route).set("line", c.line).set("percent", c.percent).set("tone", toneOf(c.tone)).set("actions", actions).set("over", c.over).set("folder", c.folder).set("sure", c.sure);
  Json only = Json::object();
  for (const auto& k : want.fields()) only.set(k.first, all[k.first]);
  return only;
}
static Json shown(const Question* q, const Json& want) {
  if (!q) return Json();
  if (want.has("heading")) { // (as it is read)
    Json options = Json::array();
    for (const Question::Option& o : q->options()) options.push(Json::array().push(o.id).push(o.label).push(o.detail));
    return Json::object().set("heading", q->heading()).set("body", q->body()).set("options", options).set("forRest", q->forRest()).set("goOn", q->goOn());
  }
  Json all = Json::object().set("id", q->id).set("title", q->title).set("text", q->text).set("full", q->full).set("rest", double(q->rest()));
  if (q->at < q->taken.size()) {
    const Question::Taken& t = q->taken[q->at];
    all.set("now", Json::array().push(t.path).push(t.name).push(t.comes).push(t.there).push(t.replaces));
  }
  return all;
}

static void play(const Json& c) {
  std::vector<Json> asked; // (every request that is answered; those already looked at are gone from `news`)
  std::vector<Json> news;
  Panel p(c["host"].str(""), c["hostName"].str(""), c["home"].str(""), [&](const Json& r) {
    if (r.has("ask") && r["do"].str() != "stop") asked.push_back(r);
    news.push_back(r);
  }, c["ownName"].str(""));
  int step = 0;
  for (const Json& s : c["steps"].items()) {
    step++;
    const std::string at = "step " + std::to_string(step);
    if (s.has("event")) {
      Json e = s["event"];
      e.set("type", "files");
      if (e.has("ask")) { // (-1: the answer to the last request, -2: to the one before it)
        const size_t back = size_t(-e["ask"].num(-1));
        e.set("ask", back <= asked.size() ? asked[asked.size() - back]["ask"] : Json(-1));
      }
      p.event(e);
    } else if (s.has("do")) {
      const std::vector<Json>& f = s["do"].items();
      const std::string what = f[0].str("");
      auto b = [&](size_t i) { return f.size() > i && f[i].b(false); };
      auto t = [&](size_t i) { return f.size() > i ? f[i].str("") : std::string(); };
      auto n = [&](size_t i) { return f.size() > i ? size_t(f[i].num(0)) : 0; };
      std::vector<size_t> rows;
      std::vector<std::string> names;
      if (f.size() > 2)
        for (const Json& x : f[2].items()) rows.push_back(size_t(x.num(0)));
      if (f.size() > 1)
        for (const Json& x : f[1].items()) names.push_back(x.str(""));
      if (what == "open") p.open(b(1), n(2));
      else if (what == "up") p.up(b(1));
      else if (what == "jump") p.jump(b(1), n(2));
      else if (what == "go") p.go(t(1));
      else if (what == "refresh") p.refresh(b(1));
      else if (what == "hidden") p.showHidden(b(1), b(2));
      else if (what == "search") p.search(b(1), t(2));
      else if (what == "order") p.order(b(1), t(2) == "size" ? By::Size : t(2) == "date" ? By::Date : By::Name);
      else if (what == "folder") p.makeFolder(b(1), t(2));
      else if (what == "copy") p.copy(b(1), rows);
      else if (what == "put") p.put(names);
      else if (what == "mark") p.mark(b(1), rows);
      else if (what == "paste") p.pasteMarked(b(1));
      else if (what == "press") p.press(t(1), t(2));
      else if (what == "later") p.later();
      else if (what == "giveUp") p.giveUp();
      else if (what == "forgetOver") p.forgetOver();
      else if (what == "answer") p.answer(t(1), t(2), b(3));
      else same(at, what, "something that is known");
    } else if (s.has("asked")) {
      Json got = Json::array();
      for (Json r : news) {
        Json one = Json::object();
        for (const auto& k : r.fields())
          if (k.first != "ask") one.set(k.first, k.second);
        got.push(one);
      }
      news.clear();
      same(at + ", asked", got.dump(), s["asked"].dump());
    } else if (s.has("side")) {
      const Json& want = s["side"].items()[1];
      same(at + ", side", shown(p.side(s["side"].items()[0].b(false)), want).dump(), want.dump());
    } else if (s.has("cards")) {
      Json got = Json::array();
      const std::vector<Json>& want = s["cards"].items();
      for (size_t i = 0; i < p.cards().size(); i++) got.push(shown(p.cards()[i], i < want.size() ? want[i] : Json::object().set("title", "")));
      same(at + ", cards", got.dump(), s["cards"].dump());
    } else if (s.has("question")) {
      same(at + ", question", shown(p.question(), s["question"]).dump(), s["question"].dump());
    } else if (s.has("notice")) {
      same(at + ", notice", p.notice(), s["notice"].str(""));
    } else if (s.has("summary")) {
      same(at + ", summary", p.summary(), s["summary"].str(""));
    } else if (s.has("summaryOf")) {
      same(at + ", summaryOf", Panel::summaryOf(s["summaryOf"].items()[0], s["summaryOf"].items()[1].str("")), s["summaryOf"].items()[2].str(""));
    } else if (s.has("where")) {
      same(at + ", where", p.where(s["where"].items()[0].b(false)), s["where"].items()[1].str(""));
    } else if (s.has("target")) {
      same(at + ", target", p.target(s["target"].items()[0].b(false)), s["target"].items()[1].str(""));
    } else if (s.has("counted")) {
      std::vector<size_t> rows;
      for (const Json& x : s["counted"].items()[1].items()) rows.push_back(size_t(x.num(0)));
      const bool there = s["counted"].items()[0].b(false);
      same(at + ", counted", p.counted(there, rows) + (p.copies(!there, rows) ? " +" : ""), s["counted"].items()[2].str(""));
    } else if (s.has("cannot")) {
      same(at + ", cannot", p.cannot(s["cannot"].items()[0].b(false)), s["cannot"].items()[1].str(""));
    } else if (s.has("details")) {
      const std::optional<Details> d = p.details();
      Json got = Json::array();
      if (d)
        for (const auto& b : d->bad) got.push(Json::array().push(b.first).push(b.second));
      same(at + ", details", got.dump(), s["details"].dump());
    } else {
      same(at, "?", "a step that is known");
    }
  }
}

int main() {
#ifdef _WIN32
  _putenv_s("TZ", "UTC0");
  _tzset();
#else
  setenv("TZ", "UTC", 1);
  tzset();
#endif
  std::ifstream in("test/fixtures/file-words.json", std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const Json examples = Json::parse(text);
  if (examples["words"].items().empty() || examples["panel"].items().empty()) {
    std::printf("FAILED: no examples (is this the project's folder?)\n");
    return 1;
  }
  current = "words";
  for (const Json& w : examples["words"].items()) {
    const Json& want = w.items().back();
    same(w.dump(), said(w.items()[0].str(""), w).dump(), want.dump());
  }
  for (const Json& c : examples["panel"].items()) {
    current = c["name"].str("");
    play(c);
  }
  std::printf("%s (%d checks)\n", failures ? "FAILED" : "file panel: all right", checks);
  return failures ? 1 : 0;
}
