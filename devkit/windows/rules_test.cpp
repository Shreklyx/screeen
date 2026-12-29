// What the owner's desktop program starts, and what it does not (rules.h).
#include <cstdio>
#include <functional>

#include "rules.h"

static int failed = 0;
static void check(bool ok, const std::string& what) {
  if (!ok) { failed++; std::printf("HIBA: %s\n", what.c_str()); }
}

int main() {
  const std::string state = "C:\\ZeyluDev\\adat", run = "r-20261229-120000-ab12";
  const std::string program = state + "\\work\\zeylu\\build\\Release\\windows\\zeylu_gputest.exe";
  auto good = [&] {
    ss::Json j = ss::Json::object(), args = ss::Json::array();
    for (const std::string& a : {std::string("--test"), std::string("gpu"), std::string("--run"), run, std::string("--out"), state + "\\desk\\out\\" + run, std::string("--fps"), std::string("60")}) args.push(a);
    j.set("runId", run).set("nonce", std::string(32, 'a')).set("test", "gpu").set("program", program).set("sha256", std::string(64, '0')).set("args", args).set("minutes", 10);
    return j;
  };
  desk::Request r;
  std::string why = desk::refusal(good(), state, r);
  check(why.empty(), "a jó kérést visszautasította: " + why);
  check(r.line == program + " --test gpu --run " + run + " --out " + state + "\\desk\\out\\" + run + " --fps 60", "parancssor: " + r.line);
  check(r.minutes == 10 && std::string(r.test->id) == "gpu", "időkorlát, próba");
  auto much = good();
  check(desk::refusal(much.set("minutes", 9999), state, r).empty() && r.minutes == 10, "az időkorlát a próbáé marad");

  const std::string work = state + "\\work\\zeylu\\";
  const std::pair<const char*, std::function<void(ss::Json&)>> bad[] = {
    {"üres kérés", [](ss::Json& j) { j = ss::Json(); }},
    {"mappanévnek rossz futásazonosító", [](ss::Json& j) { j.set("runId", "..\\..\\x"); }},
    {"kapcsolónak látszó futásazonosító", [](ss::Json& j) { j.set("runId", "--exec"); }},
    {"rövid egyszeri kód", [](ss::Json& j) { j.set("nonce", "abc"); }},
    {"ismeretlen próba", [](ss::Json& j) { j.set("test", "parancs"); }},
    {"más program", [&](ss::Json& j) { j.set("program", work + "build\\powershell.exe"); }},
    {"csak a vége hasonlít", [&](ss::Json& j) { j.set("program", work + "build\\nem_zeylu_gputest.exe"); }},
    {"a projekten kívül", [](ss::Json& j) { j.set("program", "C:\\Windows\\zeylu_gputest.exe"); }},
    {"felfelé lép", [&](ss::Json& j) { j.set("program", work + "..\\..\\..\\zeylu_gputest.exe"); }},
    {"más mappa, ugyanazzal a kezdettel", [&](ss::Json& j) { j.set("program", state + "\\workshop\\zeylu_gputest.exe"); }},
    {"hálózati út", [](ss::Json& j) { j.set("program", "\\\\gep\\megosztas\\zeylu_gputest.exe"); }},
    {"perjeles út", [&](ss::Json& j) { j.set("program", work + "build/../../zeylu_gputest.exe"); }},
    {"rejtett adatfolyam", [&](ss::Json& j) { j.set("program", work + "a.txt:b\\zeylu_gputest.exe"); }},
    {"ponttal végződő mappa", [&](ss::Json& j) { j.set("program", work + "build.\\zeylu_gputest.exe"); }},
    {"nincs ellenőrzőösszeg", [](ss::Json& j) { j.set("sha256", ""); }},
    {"nincs időkorlát", [](ss::Json& j) { j.set("minutes", 0); }},
    {"nincs paraméter", [](ss::Json& j) { j.set("args", ss::Json::array()); }},
    {"másik futás mappája", [&](ss::Json& j) { auto a = j["args"].items(); a[5] = state + "\\desk\\out\\masik"; j.set("args", ss::Json(a)); }},
    {"idézőjel a paraméterben", [](ss::Json& j) { auto a = j["args"].items(); a[7] = "60\" --x \""; j.set("args", ss::Json(a)); }},
    {"útvonal a paraméterben", [](ss::Json& j) { auto a = j["args"].items(); a[7] = "C:\\Users"; j.set("args", ss::Json(a)); }},
    {"szám a paraméterek között", [](ss::Json& j) { auto a = j["args"].items(); a[7] = 60; j.set("args", ss::Json(a)); }},
  };
  for (const auto& [what, change] : bad) {
    ss::Json j = good();
    change(j);
    check(!desk::refusal(j, state, r).empty(), std::string("elfogadta: ") + what);
  }

  for (const auto& [a, q] : {std::pair<std::string, std::string>{"egy", "egy"}, {"", "\"\""}, {"két szó", "\"két szó\""}, {"C:\\a b\\", "\"C:\\a b\\\\\""}, {"a\\\"b", "\"a\\\\\\\"b\""}})
    check(desk::quoted(a) == q, a + " → " + desk::quoted(a));

  const auto idle = desk::shown(ss::Json::parse(R"j({"clients":[],"running":[]})j"), 60);
  check(!idle.connected && !idle.running && idle.title == "Zeylu fejlesztői tesztgép", "nyugalmi állapot");
  const auto busy = desk::shown(ss::Json::parse(R"j({"clients":[{"name":"Mac","since":"2026-12-29T23:05:09.123Z"}],"running":[{"title":"Fordítás (Release)"},{"title":"Teszt"}]})j"), 60);
  check(busy.connected && busy.running && busy.title == "● Fejlesztői kapcsolat: Mac" && busy.connections == "Mac, 00:05 óta" && busy.work == "Fordítás (Release)\nTeszt", busy.title + " | " + busy.connections + " | " + busy.work);
  check(!desk::shown(ss::Json(), 0).connected, "hiányzó állapotfájl");
  std::printf(failed ? "%d hiba\n" : "rendben\n", failed);
  return failed ? 1 : 0;
}
