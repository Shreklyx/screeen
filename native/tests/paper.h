// A clipboard made up for the tests (core/clip.h's Board): what its computer's apps copy, whether its system lets it be read,
// which folder is open in front. No test here looks at the real one.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "clip.h"

/** What a picture looks like from outside: its head, and bytes that no compression made smaller. */
inline ss::Bytes madeUpPng(size_t size, uint32_t w = 640, uint32_t h = 480, uint32_t salt = 1) {
  static const uint8_t head[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
  ss::Bytes b(std::max<size_t>(size, 45));
  uint32_t x = salt * 2654435761u + 1;
  for (uint8_t& one : b) x = x * 1664525 + 1013904223, one = uint8_t(x >> 24);
  std::memcpy(b.data(), head, sizeof head);
  ss::putU32(&b[16], w), ss::putU32(&b[20], h);
  return b;
}

/** A computer's clipboard. */
class Paper : public ss::clip::Board {
 public:
  uint64_t number() override {
    std::lock_guard<std::mutex> lock(m);
    return n;
  }
  bool mayRead(bool pressed) override { return pressed ? !shut : !shut && !asks; }
  bool read(ss::clip::Content& c) override {
    std::lock_guard<std::mutex> lock(m);
    reads++;
    if (busy > 0) return busy--, false;
    c = now;
    if (!c.picture.empty()) c.raw = std::move(c.picture), c.picture.clear(), c.rawKind = 7; // (as the system has it)
    return true;
  }
  bool write(const ss::clip::Content& c) override {
    std::lock_guard<std::mutex> lock(m);
    writes++;
    if (stuck) return false;
    n++;
    now = c;
    if (!now.raw.empty()) now.picture = std::move(now.raw), now.raw.clear();
    now.rawKind = 0;
    log.push_back(c.text.empty() ? c.raw.empty() ? c.sign ? "sign" : "-" : "picture" : c.text);
    if (wrote) wrote(now);
    return true;
  }
  std::string front() override {
    std::lock_guard<std::mutex> lock(m);
    return folder;
  }
  void fit(ss::clip::Content& c) override {
    if (c.rawKind == 7) c.picture = std::move(c.raw), c.raw.clear(), c.rawKind = 0;
  }
  void unfit(ss::clip::Content& c) override {
    if (!c.picture.empty()) c.raw = c.picture, c.rawKind = 8;
  }

  /* what its own apps, and the tests, do */
  void copy(ss::clip::Content c) {
    std::lock_guard<std::mutex> lock(m);
    n++;
    now = std::move(c);
  }
  void copy(const std::string& s) {
    ss::clip::Content c;
    c.text = s;
    copy(std::move(c));
  }
  ss::clip::Content there() {
    std::lock_guard<std::mutex> lock(m);
    return now;
  }
  std::string words() { return there().text; }
  int looked() {
    std::lock_guard<std::mutex> lock(m);
    return reads;
  }
  std::vector<std::string> written() {
    std::lock_guard<std::mutex> lock(m);
    return log;
  }
  void open(const std::string& path) {
    std::lock_guard<std::mutex> lock(m);
    folder = path;
  }
  std::function<void(const ss::clip::Content&)> wrote; // (set before anything is written)
  std::atomic<bool> asks{false}, shut{false}, stuck{false};
  std::atomic<int> busy{0};

 private:
  std::mutex m;
  uint64_t n = 100;
  int reads = 0, writes = 0;
  ss::clip::Content now;
  std::string folder;
  std::vector<std::string> log;
};
