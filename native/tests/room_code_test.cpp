// What is typed or pasted into "Szobakód vagy meghívólink" (common/room_code.h) against the examples that the page's is held
// to as well (test/fixtures/room-codes.json, test/room-codes.test.js): a room's code, a temporary invitation's own, a link
// with the room's key and an invitation's token. Run from the project's folder (CTest does).
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "computers.h"
#include "room_code.h"

using namespace ss;

int main() {
  std::ifstream in("test/fixtures/room-codes.json", std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const Json examples = Json::parse(text);
  int cases = 0, failures = 0;
  for (const Json& c : examples["cases"].items()) {
    cases++;
    const auto same = [&](const char* what, const std::string& got, const std::string& want) {
      if (got == want) return;
      failures++;
      std::printf("FAILED (%s, %s): got [%s], not [%s]\n", c["name"].str("").c_str(), what, got.c_str(), want.c_str());
    };
    const std::string room = roomcode::read(c["typed"].str("")), code = roomcode::only(room);
    same("room", room, c["room"].str("?"));
    same("code", code, c["code"].str("?"));
    same("guest", roomcode::guest(room) ? "yes" : "no", c["guest"].b(false) ? "yes" : "no");
    same("shown", roomkey::invitePass(code) ? home::passText(code) : code, c["shown"].str("?"));
    same("read once more", roomcode::read(room), room);
  }
  if (cases < 10) {
    std::printf("FAILED: %d examples (run from the project's folder)\n", cases);
    return 1;
  }
  if (!failures) std::printf("room codes: %d examples ok\n", cases);
  return failures ? 1 : 0;
}
