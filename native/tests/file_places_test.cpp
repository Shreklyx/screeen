// The folders an owner lets its other devices use (common/file_places.h): kept as text and read back the same, one folder
// once only, known by the same id whenever it is given, told apart by name at the other end – and what is said of a folder
// that holds more than one would think.
#include <cstdio>
#include <string>
#include <vector>

#include "file_places.h"

using namespace ss;
using namespace ss::places;

static int failures = 0, checks = 0;
static void check(bool ok, const char* what) {
  checks++;
  if (ok) return;
  failures++;
  std::printf("FAILED: %s\n", what);
}

int main() {
  std::vector<Place> all;
  check(add(all, {"/Users/anna/Downloads", "Letöltések"}).empty() && add(all, {"/Users/anna/Desktop/", "Asztal", true, false}).empty(), "two folders are given");
  check(add(all, {"/Users/anna/Downloads/", "Letöltések"}) == "Ez a mappa már a listán van." && all.size() == 2, "… the same one once only, with a separator at its end too");
  check(add(all, {"/Users/anna/downloads", "más"}).empty() && all.size() == 3, "… another one, where small and big letters differ");
  all.pop_back();

  const std::vector<Place> back = from(text(all));
  check(back.size() == 2 && back[0].path == "/Users/anna/Downloads" && back[0].name == "Letöltések" && back[0].read && back[0].write && back[1].read && !back[1].write, "kept as text, read back the same");
  check(from("").empty() && from("nem ez").empty() && from("{}").empty() && from("[1,\"a\",{}]").empty(), "what is not such a list gives no folder");
  check(from(R"([{"path":"Downloads","read":true,"write":true},{"path":"","read":true},{"path":"/a"},{"path":"/b","read":true}])").size() == 1, "a folder without a whole path, or with neither direction, is none");
  check(from(R"([{"path":"C:\\Munka","read":true},{"path":"c:/munka/","write":true},{"path":"\\\\szerver\\közös","write":true}])").size() == 2, "Windows: small and big letters and both separators are the same; a network folder is one too");
  std::vector<Place> many;
  for (int i = 0; i < 60; i++) add(many, {"/m/" + std::to_string(i), ""});
  check(many.size() == kMost && add(many, {"/m/x", ""}) == "Legfeljebb 40 mappa adható meg." && from(text(many)).size() == kMost, "no more than 40 of them");

  check(way({"", "", true, true}) == 0 && way({"", "", true, false}) == 1 && way({"", "", false, true}) == 2, "the direction, as it is chosen");
  for (int w = 0; w < 3; w++) {
    Place p;
    setWay(p, w);
    check(way(p) == w && (p.read || p.write), "… and set");
  }

  check(id("/a/b") == id("/a/b/") && id("/a/b") != id("/a/B") && id("/a/b").size() == 16, "a folder is known by its path");
  check(same("D:\\KÉPEK\\Őszi", "d:/képek/őszi/") && !same("D:\\Képek", "D:\\Kepek") && !same("/KÉPEK", "/képek"), "Windows: letters with an accent have a small form as well, and are not those without");
  check(names::lowered("ÁÉÍÓÖŐÚÜŰ ÀÞ× ĀŁŃŸŽ ŉĸ Ж") == "áéíóöőúüű àþ× āłńÿž ŉĸ Ж", "… each of them");
  check(id("C:\\Munka") == id("c:\\munka\\") && id("C:\\Munka") != id("C:\\Munka2"), "… on Windows whatever its letters are");
  check(plain("/") == "/" && plain("C:\\") == "C:\\" && last("C:\\") == "C:\\" && last("/a/b/") == "b" && last("D:\\Képek\\Nyár") == "Nyár", "a drive's own path stays whole");
  check(within("/a/b/c", "/a/b") && within("/a/b", "/a/b/") && !within("/a/bc", "/a/b") && within("/a", "/") && within("c:\\Munka\\x", "C:\\") && !within("/a", "/a/b"), "what is inside a folder, and what only begins alike");

  const std::vector<std::string> t = titles({{"/Users/anna/Képek", "Képek"}, {"/Volumes/Munka/Képek", ""}, {"/Users/anna/Desktop", "Asztal"}, {"/Képek", ""}});
  check(t[0] == "Képek (anna)" && t[1] == "Képek (Munka)" && t[2] == "Asztal" && t[3] == "Képek", "two of one name are told apart by where they are");

  const std::string home = "/Users/anna";
  check(risk("/Users/anna/Downloads", home).empty() && risk("/Volumes/Munka", home).empty() && risk("/Users/bela", home).empty(), "an ordinary folder: nothing to say");
  check(risk("/Users/anna/", home).find("teljes saját mappád") != std::string::npos, "the whole home folder: said what is in it");
  check(risk("/", home).find("teljes meghajtó") != std::string::npos && risk("/Users", home).find("teljes meghajtó") != std::string::npos, "… more than that: as well");
  check(risk("/Users/anna/Library/Keychains", home).find("jelszavak") != std::string::npos && risk("/Users/anna/.ssh", home).find("jelszavak") != std::string::npos && risk("/Users/anna/Library2", home).empty(), "the programs' own data: as well");
  check(risk("C:\\", "C:\\Users\\anna").find("teljes meghajtó") != std::string::npos && risk("C:\\Users\\Anna\\AppData\\Roaming", "C:\\Users\\anna").find("jelszavak") != std::string::npos && risk("D:\\", "C:\\Users\\anna").empty(), "the same on Windows");

  const Json p = policy(true, all);
  check(p.dump() == Json::parse(R"({"files":true,"places":[{"id":")" + id("/Users/anna/Downloads") + R"(","name":"Letöltések","path":"/Users/anna/Downloads","read":true,"write":true},{"id":")" + id("/Users/anna/Desktop") + R"(","name":"Asztal","path":"/Users/anna/Desktop/","read":true,"write":false}]})").dump(), "what the exchange is told");
  check(!policy(false, all)["files"].b(true), "… switched off");

  std::printf("%s (%d checks)\n", failures ? "FAILED" : "file places: all right", checks);
  return failures ? 1 : 0;
}
