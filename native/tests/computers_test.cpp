// The home screen's lists (common/computers.h) against the examples that the page's are held to as well
// (test/fixtures/home-words.json, test/home-words.test.js): one row a computer, whatever it shares; Nézés and Irányítás
// open the right room or nothing, and then the row says why and what helps; a computer's own background line is no room;
// the devices, and what their owner has to know about them.
// Run from the project's folder (CTest does).
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "computers.h"

using namespace ss;
using namespace ss::home;

static int failures = 0;
static std::string current;
static void check(bool ok, const char* what, int line) {
  if (ok) return;
  std::printf("FAILED (line %d, %s): %s\n", line, current.c_str(), what);
  failures++;
}
#define CHECK(x) check((x), #x, __LINE__)

static std::string yes(bool b) { return b ? "true" : "false"; }

/** The rows of a list as the examples write them. */
static std::vector<std::vector<std::string>> rowsOf(const Json& list) {
  std::vector<std::vector<std::string>> out;
  for (const Json& row : list.items()) {
    std::vector<std::string> r;
    for (const Json& x : row.items()) r.push_back(x.isString() ? x.str() : yes(x.b(false)));
    out.push_back(r);
  }
  return out;
}

static void same(const char* what, const std::vector<std::vector<std::string>>& got, const std::vector<std::vector<std::string>>& want) {
  if (got.size() != want.size()) {
    std::printf("FAILED (%s, %s): %zu rows, not %zu\n", current.c_str(), what, got.size(), want.size());
    failures++;
    return;
  }
  for (size_t i = 0; i < got.size(); i++) {
    if (got[i] == want[i]) continue;
    failures++;
    std::printf("FAILED (%s, %s, row %zu):\n", current.c_str(), what, i);
    for (const auto* r : {&got[i], &want[i]}) {
      std::printf(r == &got[i] ? "  got " : "  not ");
      for (const std::string& x : *r) std::printf(" [%s]", x.c_str());
      std::printf("\n");
    }
  }
}

int main() {
  std::ifstream in("test/fixtures/home-words.json", std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const Json examples = Json::parse(text);
  int cases = 0;
  for (const Json& c : examples["cases"].items()) {
    cases++;
    current = c["name"].str("");
    const Json& account = c["account"];
    const Paired paired = [&](const std::string& id) {
      if (c["paired"].isArray())
        for (const Json& p : c["paired"].items())
          if (p.str("") == id) return true;
      return false;
    };
    std::vector<std::vector<std::string>> rows;
    for (const Computer& x : computers(account, paired)) rows.push_back({x.state, x.help, x.watch, x.control});
    same("computers", rows, rowsOf(c["computers"]));
    rows.clear();
    for (const OpenRoom& r : openRooms(account)) rows.push_back({r.code, r.title, r.state, yes(r.own), yes(r.sharing), yes(r.permanent)});
    same("rooms", rows, rowsOf(c["rooms"]));
    rows.clear();
    for (const Device& d : devices(account)) rows.push_back({d.name, d.state, yes(d.here), yes(d.approved)});
    same("devices", rows, rowsOf(c["devices"]));
    if (deviceNotice(account) != c["notice"].str("")) {
      failures++;
      std::printf("FAILED (%s, notice):\n  got  [%s]\n  not  [%s]\n", current.c_str(), deviceNotice(account).c_str(), c["notice"].str("").c_str());
    }
  }
  CHECK(cases >= 7); // (the file was there, and read)

  // what the rows keep beside their words
  current = "rows";
  const Json account = Json::parse(R"({"user":"anna","computer":"mac","computers":[
    {"id":"mac","name":"Anna MacBookja","os":"mac","online":true,"room":"own111","kind":"screen","rooms":[{"code":"own111","kind":"screen"}]},
    {"id":"pc","name":"ANNA-PC","os":"windows","online":true,"room":"abc123","kind":"remote",
     "rooms":[{"code":"abc123","kind":"remote"},{"code":"def456","kind":"screen"}]},
    {"id":"off","name":"Iroda","os":"mac","online":false,"room":"zzz999","kind":"remote","rooms":[{"code":"zzz999","kind":"remote"}]}]})");
  const auto list = computers(account);
  CHECK(list.size() == 3 && list[0].own && !list[1].own && list[1].id == "pc" && list[1].name == "ANNA-PC" && list[1].online && !list[2].online);

  // the name in the control panel: by any of the computer's rooms
  CHECK(computerSharing(account, "def456") && (*computerSharing(account, "def456"))["name"].str("") == "ANNA-PC");
  CHECK(computerSharing(account, "abc123") && !computerSharing(account, "zzz999") && !computerSharing(account, "") && !computerSharing(Json(), "abc123"));
  // one that shares nothing now is still known, by its device – what shares the room goes before it
  const Json away = Json::parse("{\"computers\": [{\"id\": \"a\", \"name\": \"Irodai gép\", \"os\": \"windows\", \"online\": false},"
                                "{\"id\": \"b\", \"name\": \"Laptop\", \"os\": \"mac\", \"online\": true, \"rooms\": [{\"code\": \"abc123\", \"kind\": \"remote\"}]}]}");
  CHECK(!computerSharing(away, "def456") && computerWatched(away, "def456", "a") && (*computerWatched(away, "def456", "a"))["os"].str("") == "windows");
  CHECK((*computerWatched(away, "abc123", "a"))["name"].str("") == "Laptop");
  CHECK(!computerWatched(away, "def456", "") && !computerWatched(away, "def456", "c") && !computerWatched(Json(), "def456", "a"));

  // who may approve: an approved device, and only the one this app runs on
  const Json two = Json::parse(R"({"device":"b","devices":[{"id":"a","approved":true},{"id":"b","approved":false}]})");
  CHECK(approved(two, "a") && !approved(two, "b") && !approved(two, "") && !canApprove(two) && !canApprove(Json()));

  // a yes in the account would do: only where that computer lets the account's own devices in
  const Json waits = Json::parse(R"({"device":"b","devices":[{"id":"a","approved":true},{"id":"b","approved":false}],"computers":[
    {"id":"a","online":true,"own":true,"rooms":[{"code":"abc123","kind":"remote"}]},
    {"id":"c","online":true,"own":false,"rooms":[{"code":"def456","kind":"remote"}]}]})");
  CHECK(waitsForYes(waits, "abc123") && !waitsForYes(waits, "def456") && !waitsForYes(waits, "zzz999") && !waitsForYes(Json(), "abc123"));
  CHECK(passText("k7x2pq9m4t") == "k7x2p-q9m4t" && passText("abc123") == "abc123");

  // who is connected to an always-available computer: those who see its screen first
  const auto viewers = [](const char* list) { return Json::parse(list); };
  const Json phone = viewers(R"([{"device":"Anna telefonja","name":"anna"}])"), quiet = viewers(R"([{"device":"Anna MacBookja","quiet":true}])");
  const Json both = viewers(R"([{"device":"Anna MacBookja","quiet":true},{"device":"Anna telefonja"}])"), none = Json::array();
  CHECK(lookedAt(none, true) == lookedAt(none, false) && lookedAt(none, true) == lookedAt(Json(), true) && lookedAt(none, true).find("Gépek fülön") != std::string::npos);
  CHECK(lookedAt(phone, true) == "Elérhető – most Anna telefonja nézi" && lookedAt(phone, false) == "Elérhető – Anna telefonja kapcsolódott, a képernyőt nem látja");
  CHECK(lookedAt(quiet, true) == "Elérhető – Anna MacBookja kapcsolódott, a képernyőt nem nézi" && lookedAt(quiet, false) == "Elérhető – Anna MacBookja kapcsolódott, a képernyőt nem látja");
  CHECK(lookedAt(both, true) == "Elérhető – most Anna telefonja nézi" && lookedAt(both, false) == "Elérhető – 2 eszköz kapcsolódott, a képernyőt nem látják");
  CHECK(lookedAt(viewers(R"([{"name":"anna"},{}])"), true) == "Elérhető – most 2 eszköz nézi" && lookedAt(viewers(R"([{"quiet":true},{"quiet":true}])"), true) == "Elérhető – 2 eszköz kapcsolódott, a képernyőt nem nézik");
  CHECK(deviceName(phone.items()[0]) == "Anna telefonja" && deviceName(viewers(R"([{"name":"anna"}])").items()[0]) == "anna" && deviceName(Json::object()) == "Egy eszköz");

  // nothing to read: nothing shown
  CHECK(computers(Json()).empty() && openRooms(Json::object()).empty() && devices(Json()).empty() && deviceNotice(Json()).empty());

  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
