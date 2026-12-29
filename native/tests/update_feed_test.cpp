// The three answers of an update check – newest, there is a newer one, could not be checked – and what is downloaded.
#include <cstdio>
#include <cstring>

#include "update_feed.h"

using namespace ss;

static int failures = 0;
static void check(bool ok, const char* what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failures;
}

int main() {
  using feed::State;
  const std::string good = R"({"version":"2.2.153","windows":"ScreenShare-Setup.exe","mac":"ScreenShare-Native-Mac.zip"})";
  auto state = [](const std::string& text, const char* mine = "2.2.152") { return feed::read(text, "mac", mine).state; };

  check(state(good) == State::Available, "a newer version: available");
  check(feed::read(good, "mac", "2.2.152").file == "ScreenShare-Native-Mac.zip" && feed::read(good, "windows", "2.2.152").file == "ScreenShare-Setup.exe",
        "each computer gets its own file");
  check(state(good, "2.2.153") == State::Current, "the same version: this is the newest");
  check(state(good, "2.3.0") == State::Current, "an older one is not offered");
  check(feed::newer("2.10.0", "2.9.9") && feed::newer("2.2.153", "2.2") && !feed::newer("2.2", "2.2.0"), "versions are compared part by part");

  // what is no answer must not look like "this is the newest"
  check(state("") == State::Unknown, "nothing came: could not be checked");
  check(state("<!DOCTYPE html><title>Sign in to the network</title>") == State::Unknown, "a sign-in page: could not be checked");
  check(state("Not Found") == State::Unknown && state("null") == State::Unknown && state("[]") == State::Unknown, "an error's text: could not be checked");
  check(state(good.substr(0, good.size() / 2)) == State::Unknown, "cut in two: could not be checked");
  check(state(R"({"version":"2.2.153","windows":"ScreenShare-Setup.exe"})") == State::Unknown, "nothing for this computer: could not be checked");
  check(state(R"({"version":"latest","mac":"a.zip"})") == State::Unknown && state(R"({"version":"2..3","mac":"a.zip"})") == State::Unknown,
        "a version that is not one: could not be checked");
  for (const char* file : {"../a.zip", "https://example.org/a.zip", "a/b.zip", ".hidden", "a b.zip", ""})
    check(state(std::string(R"({"version":"9.0.0","mac":")") + file + "\"}") == State::Unknown, "only a file of the release itself is taken");

  // "abc", the standard's own example (FIPS 180-2)
  const std::string sum = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
  const auto* abc = reinterpret_cast<const uint8_t*>("abc");
  const feed::Update u = feed::read(R"({"version":"9.0.0","mac":"a.zip","sha256":{"mac":")" + sum + "\"}}", "mac", "1.0");
  check(u.state == State::Available && u.sha256 == sum, "the file's checksum is read");
  check(feed::arrived(abc, 3, u.sha256), "the file as it should be");
  check(!feed::arrived(abc, 2, u.sha256) && !feed::arrived(reinterpret_cast<const uint8_t*>("abd"), 3, u.sha256), "a shorter or another one is refused");
  check(feed::arrived(abc, 3, "") && !feed::arrived(abc, 0, ""), "a release without a checksum: anything but nothing");
  check(state(R"({"version":"9.0.0","mac":"a.zip","sha256":{"mac":"xyz"}})") == State::Unknown, "a checksum that is not one: could not be checked");

  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
