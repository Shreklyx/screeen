// What the apps say of the shared clipboard (common/clip_words.h), held to test/fixtures/clip-words.json – as the page's words
// are (test/clip-words.test.js). A case: this device, the other computer's name, and what is told one after the other; of the
// last one the note, and then what the control panel says. (Two are not told but done here: "saving" – the button for the files
// that were copied there, and the folder chosen for them –, "refused" – not even the beginning of a transfer was made.)
// clip_words_test print: the fixture as it would be with today's words (to be read before it is kept).
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "clip_words.h"

using namespace ss;

static Json noteOf(const clipwords::Note& n) {
  Json j = Json::object();
  if (n.title.empty()) return j;
  j.set("title", n.title).set("sub", n.sub);
  if (!n.action.empty()) j.set("action", n.action);
  if (n.wrong) j.set("wrong", true);
  return j;
}

int main(int argc, char** argv) {
  std::ifstream f("test/fixtures/clip-words.json", std::ios::binary);
  const Json all = Json::parse(std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()));
  const bool print = argc > 1 && !std::strcmp(argv[1], "print");
  int cases = 0, bad = 0;
  Json out = Json::array();
  for (const Json& c : all.items()) {
    clipwords::State s;
    s.begin(c["os"].str("mac"), c["there"].str(""));
    if (c["use"].isBool()) s.use(c["use"].b());
    clipwords::Note note;
    Json files;
    for (const Json& e : c["told"].items()) {
      const std::string type = e["type"].str("");
      if (type == "asked") files = s.take();
      else note = type == "saving" ? s.saving(files, e["folder"].str("")) : type == "refused" ? s.refused(e["no"].str(""), e["put"].b(false)) : s.on(e, "14:32");
    }
    const Json now = noteOf(note), panel = Json::array().push(s.state()).push(s.text()).push(s.takeText());
    ++cases;
    if (print) {
      out.push(Json(c).set("note", now).set("panel", panel));
    } else if (now.dump() != c["note"].dump() || panel.dump() != c["panel"].dump()) {
      ++bad;
      std::printf("HIBA: %s\n  %s\n  helyett %s\n  %s\n  helyett %s\n", c["told"].dump().c_str(), now.dump().c_str(), c["note"].dump().c_str(), panel.dump().c_str(), c["panel"].dump().c_str());
    }
  }
  if (print) {
    std::printf("[\n");
    for (size_t i = 0; i < out.size(); i++) std::printf("  %s%s\n", out.items()[i].dump().c_str(), i + 1 < out.size() ? "," : "");
    std::printf("]\n");
    return 0;
  }
  std::printf("clip_words_test: %d eset, %d hiba\n", cases, bad);
  return bad || !cases ? 1 : 0;
}
