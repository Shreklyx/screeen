// A test build and the released app are two apps to the computer (core/channel.h): what each finished program has in it
// of the names, addresses and folders. Neither may know the other's – one forgotten name, and a test build would use the
// released app's settings, close its windows or be replaced by its update.
//   channel_test                                  how a server is typed in
//   channel_test mac|windows <program> [released|teszt]   … and that program (the channel: this test's own)
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "channel.h"

static int failed = 0;

static void check(bool ok, const std::string& what) {
  if (!ok) failed++;
  if (!ok) std::printf("HIBA: %s\n", what.c_str());
}

/** Is the text in the program – as it is, or in 16-bit characters (Windows, and what is not plain ASCII on the Mac)? */
static bool has(const std::string& program, const std::string& text) {
  std::string wide;
  for (char c : text) wide += {c, '\0'};
  return program.find(text) != std::string::npos || program.find(wide) != std::string::npos;
}

struct Names {
  std::vector<std::string> own, none; // in it; not in it anywhere
};

static Names names(bool windows, bool test) {
  const std::vector<std::string> live = {"https://mozizas.hu", "releases/download/desktop-latest"};
  const std::vector<std::string> released = windows
      ? std::vector<std::string>{"Software\\ScreenShare", "ScreeenAgent", "ScreeenHost", "Global\\ScreeenAgentStop"}
      : std::vector<std::string>{"hu.mozizas.screenshare.show", "hu.mozizas.screenshare.always.plist", "hu.mozizas.screenshare.agent.plist"};
  const std::vector<std::string> tested = windows
      ? std::vector<std::string>{"Software\\ZeyluTeszt", "ZeyluTesztAgent", "ZeyluTesztHost", "Global\\ZeyluTesztAgentStop", "Zeylu Teszt", "http://127.0.0.1:8080"}
      : std::vector<std::string>{"hu.mozizas.screenshare.teszt.show", "hu.mozizas.screenshare.teszt.always.plist", "Zeylu Teszt", "http://127.0.0.1:8080"};
  Names n{test ? tested : released, test ? released : std::vector<std::string>{"ZeyluTeszt", "Zeylu Teszt", "screenshare.teszt"}};
  (test ? n.none : n.own).insert((test ? n.none : n.own).end(), live.begin(), live.end());
  return n;
}

static void program(bool windows, const char* path, bool test) {
  std::ifstream in(path, std::ios::binary);
  const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  check(all.size() > 100000, std::string("ez nem az elkészült program: ") + path);
  if (failed) return;
  const Names n = names(windows, test);
  for (const std::string& s : n.own) check(has(all, s), "hiányzik belőle: " + s);
  for (const std::string& s : n.none) check(!has(all, s), "a másik változaté, mégis benne van: " + s);
  std::printf("%s (%s, %s): %zu saját név, %zu tiltott\n", path, windows ? "Windows" : "Mac", test ? "tesztváltozat" : "kiadott", n.own.size(), n.none.size());
}

static void typedServers() {
  const struct { const char *typed, *address; } cases[] = {
    {"192.168.1.20:8080", "http://192.168.1.20:8080"}, {" teszt-gep.local \n", "http://teszt-gep.local"}, {"HTTPS://Teszt.pelda/", "https://Teszt.pelda"},
    {"http://localhost:1", "http://localhost:1"}, {"[::1]:8080", "http://[::1]:8080"}, {"x:65535", "http://x:65535"},
    {"", ""}, {"  ", ""}, {"http://", ""}, {"https:///", ""}, {"a b", ""}, {"x:", ""}, {"x:0", ""}, {"x:65536", ""}, {"x:123456", ""}, {"x:80a", ""}, {"x/y", ""},
    {"http://x:80/y", ""}, {"nev:jelszo@x", ""}, {"valaki@x", ""}, {"file:///etc/passwd", ""}, {"[::1", ""}, {"[]:80", ""}, {"árvíz", ""}, {"x\n:80", ""},
  };
  for (const auto& c : cases) {
    const std::string got = ss::serverAddress(c.typed);
    check(got == c.address, std::string("„") + c.typed + "” → „" + got + "”, ennek kellene: „" + c.address + "”");
  }
}

int main(int argc, char** argv) {
  typedServers();
  if (argc > 2) program(std::string(argv[1]) == "windows", argv[2], argc > 3 ? std::string(argv[3]) == "teszt" : ss::kTestBuild);
  std::printf(failed ? "%d hiba\n" : "rendben\n", failed);
  return failed ? 1 : 0;
}
