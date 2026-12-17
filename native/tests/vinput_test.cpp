// Screeen Virtual Input: the report descriptors parse, each report id's length is what the driver and the app use,
// and the reports carry what they should (hat, buttons, sticks the right way up, mouse). Portable: no driver here.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "vinput_shared.h"

static int failures = 0;
#define CHECK(c, ...)                                   \
  do {                                                  \
    if (!(c)) {                                         \
      ++failures;                                       \
      std::printf("not ok - %s:%d: ", __FILE__, __LINE__); \
      std::printf(__VA_ARGS__);                         \
      std::printf("\n");                                \
    }                                                   \
  } while (0)

struct Parsed {
  std::map<int, int> inputBits; // report id → input bits (the id byte not counted)
  std::vector<int> appUsages;   // (usage page << 16 | usage) of each application collection
  int depth = 0, maxDepth = 0;
  bool ok = true;
  std::string error;
};

// A small HID report descriptor reader: short items, the globals that matter for lengths, collections.
static Parsed parse(const unsigned char* d, size_t n) {
  Parsed p;
  int usagePage = 0, reportSize = 0, reportCount = 0, reportId = 0, lastUsage = 0;
  long logicalMin = 0, logicalMax = 0;
  size_t i = 0;
  while (i < n) {
    const unsigned char prefix = d[i++];
    if (prefix == 0xFE) { p.ok = false; p.error = "long item"; break; }
    int size = prefix & 3;
    if (size == 3) size = 4;
    if (i + size > n) { p.ok = false; p.error = "item runs past the end"; break; }
    unsigned long u = 0;
    for (int k = 0; k < size; ++k) u |= static_cast<unsigned long>(d[i + k]) << (8 * k);
    long s = long(u);
    if (size == 1 && (u & 0x80)) s = long(u) - 0x100;
    if (size == 2 && (u & 0x8000)) s = long(u) - 0x10000;
    i += size;
    const int type = (prefix >> 2) & 3, tag = prefix >> 4;
    if (type == 0) { // main
      if (tag == 0x8) { // input
        if (reportSize <= 0 || reportCount <= 0) { p.ok = false; p.error = "input without size or count"; }
        p.inputBits[reportId] += reportSize * reportCount;
        if (!(u & 1) && logicalMin > logicalMax) { p.ok = false; p.error = "logical min above max"; }
      } else if (tag == 0xA) { // collection
        if (u == 1 && p.depth == 0) p.appUsages.push_back(usagePage << 16 | lastUsage);
        if (++p.depth > p.maxDepth) p.maxDepth = p.depth;
      } else if (tag == 0xC) { // end collection
        if (--p.depth < 0) { p.ok = false; p.error = "end without collection"; }
      }
    } else if (type == 1) { // global
      if (tag == 0x0) usagePage = int(u);
      else if (tag == 0x1) logicalMin = s;
      else if (tag == 0x2) logicalMax = s;
      else if (tag == 0x7) reportSize = int(u);
      else if (tag == 0x8) { reportId = int(u); if (reportId == 0) { p.ok = false; p.error = "report id 0"; } }
      else if (tag == 0x9) reportCount = int(u);
    } else if (type == 2) { // local
      if (tag == 0x0) lastUsage = int(u);
    }
  }
  if (p.depth != 0) { p.ok = false; p.error = "collections not closed"; }
  return p;
}

static int bytesOf(const Parsed& p, int id) {
  auto it = p.inputBits.find(id);
  return it == p.inputBits.end() ? -1 : (it->second + 7) / 8 + 1; // + the id byte
}

static int get16(const unsigned char* b) { return short(b[0] | b[1] << 8); }

int main() {
  // keyboard + mouse
  const Parsed kbm = parse(screeen_vinput_kbm_descriptor, sizeof(screeen_vinput_kbm_descriptor));
  CHECK(kbm.ok, "keyboard+mouse descriptor: %s", kbm.error.c_str());
  CHECK(kbm.appUsages.size() == 2 && kbm.appUsages[0] == (1 << 16 | 6) && kbm.appUsages[1] == (1 << 16 | 2),
        "keyboard+mouse: a keyboard and a mouse collection (%zu)", kbm.appUsages.size());
  CHECK(bytesOf(kbm, SCREEEN_VINPUT_ID_KEYBOARD) == SCREEEN_VINPUT_KEYBOARD_LEN, "keyboard report: %d bytes, %d said",
        bytesOf(kbm, SCREEEN_VINPUT_ID_KEYBOARD), SCREEEN_VINPUT_KEYBOARD_LEN);
  CHECK(kbm.inputBits.at(SCREEEN_VINPUT_ID_KEYBOARD) == SCREEEN_VINPUT_KEYBOARD_USAGES, "a bit for every key usage");
  CHECK(bytesOf(kbm, SCREEEN_VINPUT_ID_MOUSE) == SCREEEN_VINPUT_MOUSE_LEN, "mouse report: %d bytes, %d said",
        bytesOf(kbm, SCREEEN_VINPUT_ID_MOUSE), SCREEEN_VINPUT_MOUSE_LEN);
  CHECK(kbm.inputBits.size() == 2, "only the two report ids");

  // a controller
  const Parsed pad = parse(screeen_vinput_pad_descriptor, sizeof(screeen_vinput_pad_descriptor));
  CHECK(pad.ok, "controller descriptor: %s", pad.error.c_str());
  CHECK(pad.appUsages.size() == 1 && pad.appUsages[0] == (1 << 16 | 5), "a game pad collection");
  CHECK(bytesOf(pad, SCREEEN_VINPUT_ID_PAD) == SCREEEN_VINPUT_PAD_LEN, "controller report: %d bytes, %d said",
        bytesOf(pad, SCREEEN_VINPUT_ID_PAD), SCREEEN_VINPUT_PAD_LEN);
  CHECK(pad.inputBits.at(SCREEEN_VINPUT_ID_PAD) % 8 == 0, "whole bytes");
  CHECK(SCREEEN_VINPUT_MAX_REPORT >= SCREEEN_VINPUT_KEYBOARD_LEN && SCREEEN_VINPUT_MAX_REPORT >= SCREEEN_VINPUT_PAD_LEN,
        "the largest report fits");

  // the hat: every d-pad combination
  struct { unsigned short b; unsigned char hat; } hats[] = {
    {0, 15}, {1, 0}, {1 | 8, 1}, {8, 2}, {2 | 8, 3}, {2, 4}, {2 | 4, 5}, {4, 6}, {1 | 4, 7}, {1 | 2, 15}, {4 | 8, 15},
    {1 | 2 | 8, 2}, {1 | 4 | 8, 0}};
  for (const auto& h : hats) CHECK(screeen_vinput_hat(h.b) == h.hat, "hat of %#x: %d, not %d", h.b, screeen_vinput_hat(h.b), h.hat);

  // a controller's report: A, Start, LB, RS; up-left on the d-pad; sticks up positive → HID down positive
  unsigned char r[SCREEEN_VINPUT_PAD_LEN];
  screeen_vinput_pad_report(r, 0x1000 | 0x0010 | 0x0100 | 0x0080 | 1 | 4, 12, 250, 1000, 2000, -32768, 32767);
  CHECK(r[0] == SCREEEN_VINPUT_ID_PAD, "the id first");
  CHECK((r[1] & 0x0F) == 7, "hat up-left");
  const unsigned buttons = (r[1] >> 4) | unsigned(r[2]) << 4;
  CHECK(buttons == (1u << 0 | 1u << 7 | 1u << 4 | 1u << 9), "buttons A(1) Start(8) LB(5) RS(10): %#x", buttons);
  CHECK(get16(r + 3) == 1000, "lx");
  CHECK(get16(r + 5) == -2000, "ly up → HID negative: %d", get16(r + 5));
  CHECK(get16(r + 7) == -32768, "rx");
  CHECK(get16(r + 9) == -32767, "ry 32767 up → -32767");
  CHECK(r[11] == 12 && r[12] == 250, "triggers");
  screeen_vinput_pad_report(r, 0, 0, 0, 0, -32768, 0, 0);
  CHECK(get16(r + 5) == 32767, "ly all the way down (-32768) → 32767, not an overflow");
  screeen_vinput_pad_report(r, 0, 0, 0, 0, 0, 0, 0);
  CHECK((r[1] & 0x0F) == 15 && (r[1] >> 4) == 0 && r[2] == 0, "neutral: hat none, no buttons");

  // the mouse
  unsigned char m[SCREEEN_VINPUT_MOUSE_LEN];
  screeen_vinput_mouse_report(m, 0x1F | 0x20, -300, 32767, -1, 3);
  CHECK(m[0] == SCREEEN_VINPUT_ID_MOUSE && m[1] == 0x1F, "five buttons, nothing beyond");
  CHECK(get16(m + 2) == -300 && get16(m + 4) == 32767, "16-bit motion");
  CHECK(static_cast<signed char>(m[6]) == -1 && static_cast<signed char>(m[7]) == 3, "wheels");

  // the control codes: buffered, device type 0x8353, write access for what changes, read for the info
  CHECK(IOCTL_SCREEEN_VINPUT_PLUG == 0x8353A004u, "plug code %#x", IOCTL_SCREEEN_VINPUT_PLUG);
  CHECK(IOCTL_SCREEEN_VINPUT_REPORT == 0x8353A00Cu, "report code %#x", IOCTL_SCREEEN_VINPUT_REPORT);
  CHECK(IOCTL_SCREEEN_VINPUT_INFO == 0x83536010u, "info code %#x", IOCTL_SCREEEN_VINPUT_INFO);

  if (failures) { std::printf("%d failed\n", failures); return 1; }
  std::printf("virtual input: descriptors and reports all passed\n");
  return 0;
}
