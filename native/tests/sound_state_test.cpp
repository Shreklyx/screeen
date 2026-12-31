// What the apps say of the sound on its way (common/sound_state.h), against the examples that the page is held to as well
// (test/fixtures/sound-words.json, test/sound-state.test.js), and what a sharer says of it (core/sound_json.h).
// Run from the project's folder (CTest does).
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "sound_json.h"

using namespace ss;
using namespace ss::sound;

static int failures = 0, checks = 0;
static std::string current;
static void check(bool ok, const std::string& what, int line) {
  ++checks;
  if (ok) return;
  std::printf("FAILED (line %d, %s): %s\n", line, current.c_str(), what.c_str());
  failures++;
}
#define CHECK(x) check((x), #x, __LINE__)
#define SAME(got, want) check((got) == (want), "\n  got " + (got) + "\n  not " + (want), __LINE__)

int main() {
  std::ifstream in("test/fixtures/sound-words.json", std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const Json examples = Json::parse(text);
  CHECK(examples["cases"].size() > 20 && examples["failures"].size() > 8);

  const double now = 5000000;
  for (const Json& c : examples["cases"].items()) {
    current = c["name"].str();
    const Json here = c["here"], flow = here["flow"], output = here["output"];
    const auto at = [&](const char* name) { const Json ago = flow[std::string(name) + "Ago"]; return ago.isNumber() ? now - ago.num() : 0; };
    Here h;
    h.since = here["since"].num(0) > 0 ? now - here["since"].num() : 0;
    h.muted = here["muted"].b(false);
    h.source = sourceFrom(here["source"]);
    h.flow.received = uint64_t(flow["received"].num(0));
    h.flow.receivedAt = at("received"), h.flow.decodedAt = at("decoded"), h.flow.askedAt = at("asked"), h.flow.audibleAt = at("audible"), h.flow.heardAt = at("heard");
    if (output["step"].isString()) h.output.why = {output["step"].str(), output["code"].str()};
    h.output.muted = output["muted"].b(false);
    const Told told = tell(h, now);
    SAME(std::string(nameOf(told.state)), c["state"].str());
    SAME(told.text, c["text"].str());
    SAME(told.detail, c["detail"].str());
  }
  for (const Json& f : examples["failures"].items()) {
    const Failure why{f["step"].str(), f["code"].str()};
    current = why.step;
    SAME(sourceText(why, true), f["here"].str());
    SAME(sourceText(why, false), f["there"].str());
    if (f["output"].isString()) SAME(outputText(why), f["output"].str());
  }

  current = "what a sharer says";
  for (const char* x : {"null", "7", "\"on\"", "{}", R"({"state":"ON"})", R"({"state":1})", R"({"state":["on"]})", R"({"state":"playing"})"}) CHECK(sourceFrom(Json::parse(x)) == Source());
  CHECK(sourceFrom(Json::parse(R"({"state":"on","step":"busy","code":"x","elsewhere":true})")) == Source::of(Source::State::On));
  const Source odd = sourceFrom(Json::object().set("state", "failed").set("step", std::string(99, 'x')).set("code", "a\n\x01" "b\x7f" + std::string(99, '9')).set("elsewhere", true));
  CHECK(odd.why.step.size() == 16 && odd.why.code == "ab" + std::string(46, '9') && !odd.elsewhere);
  CHECK(sourceFrom(Json::parse(R"({"state":"failed","step":5})")).why.step == "start");
  // there and back again: what one app says is what the other one takes
  Source silent = Source::of(Source::State::Silent);
  silent.elsewhere = true;
  for (const Source& s : {Source::of(Source::State::Off), Source::of(Source::State::Starting), Source::of(Source::State::Listening), Source::of(Source::State::Silent), silent, Source::of(Source::State::On),
                          Source::failed({"busy", "0x8889000A"}), Source::failed({"output", ""})}) {
    CHECK(sourceFrom(Json::parse(toJson(s).dump())) == s);
    CHECK(toJson(s).dump().size() < 100);
  }

  current = "the sharer's own line";
  SAME(ownText(Source::of(Source::State::Off), "", "", ""), std::string("hang nélkül"));
  SAME(ownText(Source::of(Source::State::On), "48000 Hz, 2 csatorna", "Hangszóró", ""), std::string("hang: 48000 Hz, 2 csatorna"));
  SAME(ownText(Source::of(Source::State::Silent), "", "Hangszóró", ""), std::string("hang: most nem szól semmi („Hangszóró”)"));
  SAME(ownText(Source::of(Source::State::Listening), "", "", ""), std::string("a hang rögzítése fut, de a rendszer most nem ad át hangot (lehet, hogy nem szól semmi)"));
  SAME(ownText(silent, "", "Monitor", "Fejhallgató"),
       std::string("a hang most itt szól: „Fejhallgató”, a megosztás viszont ezt hallja: „Monitor”. Állítsd a kettőt ugyanarra."));
  SAME(ownText(Source::failed({"output", ""}), "", "", ""), "nincs hang: " + sourceText({"output", ""}, true));

  current = "a sharer whose system hands blocks over";
  {
    using S = Source::State;
    Blocks b;
    b.open(10000);
    CHECK(b.at(10000).state == S::Starting && b.at(12500).state == S::Starting && b.at(12600).state == S::Listening);
    b.took(0, 13000); // (quiet blocks: nothing plays there)
    CHECK(b.at(13010).state == S::Silent);
    b.took(kAudible / 2, 13020);
    CHECK(b.at(13030).state == S::Silent);
    b.took(0.2f, 13040);
    CHECK(b.at(13050).state == S::On);
    for (double t = 13060; t < 16000; t += 20) b.took(0, t);
    CHECK(b.at(16000).state == S::On); // (a rest in the music)
    for (double t = 16000; t < 16100; t += 20) b.took(0, t);
    CHECK(b.at(16100).state == S::Silent);
    CHECK(b.at(18000).state == S::Silent && b.at(18200).state == S::Listening); // (no more blocks: it cannot be said why)
    b.refused({"format", "1819304813/1/16 bit"}, 19000);
    CHECK(b.at(19010) == Source::failed({"format", "1819304813/1/16 bit"}));
    b.took(0.5f, 19020);
    CHECK(b.at(19030).state == S::On);
    b.open(20000); // (opened again: nothing of before counts)
    CHECK(b.at(20010).state == S::Starting);
  }

  current = "what is wrong, and what only begins";
  {
    Here h;
    CHECK(!tell(h, now).wrong());
    h.since = now - 1000, h.flow.askedAt = now;
    CHECK(tell(h, now).detail == kSoon && !tell(h, now).wrong());
    h.since = now - 60000;
    CHECK(tell(h, now).wrong());
    h.source = Source::of(Source::State::Silent);
    CHECK(!tell(h, now).wrong());
    h.output.why = {"output", ""};
    CHECK(tell(h, now).wrong());
  }

  current = "the level";
  Peak p;
  p.add(0.5f, 1000);
  p.add(0.2f, 1100);
  CHECK(p.value(1100) == 0.5f && p.value(1200) == 0.5f && p.value(1600) == 0);
  p.add(0.1f, 1300); // (the part before it still counts, a quarter of a second)
  CHECK(p.value(1300) == 0.5f && p.value(1560) == 0.1f);

  std::printf("sound states: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
