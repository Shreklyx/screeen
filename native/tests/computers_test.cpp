// The home screen's lists (common/computers.h): one row a computer, whatever it shares; Nézés and Irányítás open the
// right room or nothing, and then the row says why and what helps; a computer's own background line is no room.
#include <cstdio>
#include <string>

#include "computers.h"

using namespace ss;
using namespace ss::home;

static int failures = 0;
static void check(bool ok, const char* what, int line) {
  if (ok) return;
  std::printf("FAILED (line %d): %s\n", line, what);
  failures++;
}
#define CHECK(x) check((x), #x, __LINE__)
static bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

int main() {
  const Json account = Json::parse(R"({"user":"anna","computer":"mac","computers":[
    {"id":"mac","name":"Anna MacBookja","os":"mac","online":true,"room":"own111","kind":"screen","rooms":[{"code":"own111","kind":"screen"}]},
    {"id":"pc","name":"ANNA-PC","os":"windows","online":true,"room":"abc123","kind":"remote",
     "rooms":[{"code":"abc123","kind":"remote"},{"code":"def456","kind":"screen"}]},
    {"id":"tv","name":"Nappali","os":"windows","online":true,"room":"ghi789","kind":"cinema","rooms":[{"code":"ghi789","kind":"cinema"}]},
    {"id":"idle","name":"Iroda","os":"windows","online":true,"room":null,"kind":null,"rooms":[]},
    {"id":"off","name":"Iroda","os":"mac","online":false,"room":"zzz999","kind":"remote","rooms":[{"code":"zzz999","kind":"remote"}]}]})");
  const auto list = computers(account);
  CHECK(list.size() == 5); // (two of them have the same name: they are two computers all the same)

  // this computer: marked, nothing to open – and whether the others reach it
  CHECK(list[0].own && list[0].state == "Mac · Ez a gép" && list[0].watch.empty() && list[0].control.empty());
  CHECK(has(list[0].help, "nem éri el") && has(list[0].help, "állandó elérést"));

  // its always-available room beside a shared screen: one row, both buttons open the room that can be controlled
  CHECK(list[1].state == "Windows · Elérhető" && list[1].watch == "abc123" && list[1].control == "abc123" && list[1].help.empty());
  CHECK(!list[1].own && list[1].online);

  // only watching, only online, off: what cannot be done says why
  CHECK(list[2].state == "Windows · Mozit vetít" && list[2].watch == "ghi789" && list[2].control.empty() && has(list[2].help, "állandó elérést"));
  CHECK(list[3].state == "Windows · Online" && list[3].watch.empty() && list[3].control.empty() && has(list[3].help, "indíts rajta megosztást"));
  CHECK(list[4].state == "Mac · Offline" && list[4].watch.empty() && list[4].control.empty() && has(list[4].help, "Kapcsold be a gépet"));

  // the rooms: what is shared to be watched; no background line, nothing of a computer that is off
  const auto rooms = openRooms(account);
  CHECK(rooms.size() == 3);
  CHECK(rooms[0].own && rooms[0].code == "own111");
  CHECK(rooms[1].title == "ANNA-PC" && rooms[1].code == "def456" && rooms[1].state == "Képernyőmegosztás · csak nézés · kód: def456" && !rooms[1].own);
  CHECK(rooms[2].code == "ghi789" && has(rooms[2].state, "Mozi"));

  // the name in the control panel: by any of the computer's rooms
  CHECK(computerSharing(account, "def456") && (*computerSharing(account, "def456"))["name"].str("") == "ANNA-PC");
  CHECK(computerSharing(account, "abc123") && !computerSharing(account, "zzz999") && !computerSharing(account, "") && !computerSharing(Json(), "abc123"));

  // a server from before `rooms`: the one room it tells
  const Json old = Json::parse(R"({"computers":[{"id":"pc","name":"PC","os":"windows","online":true,"room":"abc123","kind":"gaming"},
                                               {"id":"b","name":"B","os":"","online":true,"room":"def456","kind":"screen"}]})");
  const auto before = computers(old);
  CHECK(before.size() == 2 && before[0].control == "abc123" && before[0].watch == "abc123" && before[0].state == "Windows · Elérhető játékra");
  CHECK(before[1].watch == "def456" && before[1].control.empty() && before[1].state == "Képernyőt oszt meg" && !before[1].own);
  CHECK(openRooms(old).size() == 1);

  // nothing to read: nothing shown
  CHECK(computers(Json()).empty() && openRooms(Json::object()).empty());

  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
