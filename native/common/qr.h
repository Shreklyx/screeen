// A QR code, for the authenticator app's key: Windows has nothing of its own that makes one (the Mac does: CoreImage). The
// text goes in as bytes, with error correction M (15 % of it may be lost), in the smallest code that holds it. ISO/IEC 18004.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace ss::qr {

/** Its modules, without the white edge a camera needs around it (4 modules wide). */
struct Code {
  int size = 0; // (as many to a side)
  std::vector<uint8_t> modules;
  bool dark(int x, int y) const { return modules[size_t(y) * size_t(size) + size_t(x)] != 0; }
};

constexpr int kMostVersion = 40;

namespace detail {

/* error correction M, by the version: the correction bytes in a block, and how many blocks there are */
constexpr std::array<int, 41> kCorrection = {0,  10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
                                             26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28};
constexpr std::array<int, 41> kBlocks = {0,  1,  1,  1,  2,  2,  4,  4,  4,  5,  5,  5,  8,  9,  9,  10, 10, 11, 13, 14, 16,
                                         17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49};

/** How many bytes a version holds, the correction's too: what its fixed patterns leave. */
inline int bytesOf(int version) {
  int bits = (16 * version + 128) * version + 64;
  if (version >= 2) {
    const int aligns = version / 7 + 2;
    bits -= (25 * aligns - 10) * aligns - 55;
    if (version >= 7) bits -= 36;
  }
  return bits / 8;
}
inline int dataBytesOf(int version) { return bytesOf(version) - kCorrection[size_t(version)] * kBlocks[size_t(version)]; }

inline uint8_t multiply(uint8_t a, uint8_t b) { // (in GF(256), modulo x^8 + x^4 + x^3 + x^2 + 1)
  int out = 0;
  for (int i = 7; i >= 0; i--) {
    out = (out << 1) ^ ((out >> 7) * 0x11D);
    out ^= ((b >> i) & 1) * a;
  }
  return uint8_t(out);
}

/** The Reed–Solomon bytes of a block. */
inline std::vector<uint8_t> correction(const std::vector<uint8_t>& data, int n) {
  std::vector<uint8_t> divisor(static_cast<size_t>(n), 0); // (the product of (x - 2^i), its leading 1 left out)
  divisor.back() = 1;
  uint8_t root = 1;
  for (int i = 0; i < n; i++) {
    for (size_t j = 0; j < divisor.size(); j++) {
      divisor[j] = multiply(divisor[j], root);
      if (j + 1 < divisor.size()) divisor[j] ^= divisor[j + 1];
    }
    root = multiply(root, 2);
  }
  std::vector<uint8_t> rest(static_cast<size_t>(n), 0);
  for (const uint8_t b : data) {
    const uint8_t factor = uint8_t(b ^ rest.front());
    rest.erase(rest.begin());
    rest.push_back(0);
    for (size_t j = 0; j < rest.size(); j++) rest[j] ^= multiply(divisor[j], factor);
  }
  return rest;
}

/** The text's bytes, filled up to what the version holds, in blocks with their correction, interleaved. */
inline std::vector<uint8_t> bytes(const std::string& text, int version) {
  std::vector<bool> bits;
  const auto put = [&bits](unsigned v, int n) {
    for (int i = n - 1; i >= 0; i--) bits.push_back(((v >> i) & 1) != 0);
  };
  put(4, 4); // (bytes)
  put(unsigned(text.size()), version < 10 ? 8 : 16);
  for (const char c : text) put(uint8_t(c), 8);
  const size_t room = size_t(dataBytesOf(version)) * 8;
  put(0, int(std::min<size_t>(4, room - bits.size())));
  put(0, int((8 - bits.size() % 8) % 8));
  for (unsigned pad = 0xEC; bits.size() < room; pad ^= 0xEC ^ 0x11) put(pad, 8);
  std::vector<uint8_t> data(bits.size() / 8, 0);
  for (size_t i = 0; i < bits.size(); i++) data[i / 8] = uint8_t(data[i / 8] | (bits[i] ? 0x80 >> (i % 8) : 0));

  const int blocks = kBlocks[size_t(version)], extra = kCorrection[size_t(version)], all = bytesOf(version);
  const int longer = all % blocks, least = all / blocks - extra; // (the last ones are a byte longer)
  std::vector<std::vector<uint8_t>> parts, corrections;
  size_t at = 0;
  for (int i = 0; i < blocks; i++) {
    const size_t n = size_t(least + (i >= blocks - longer ? 1 : 0));
    parts.emplace_back(data.begin() + long(at), data.begin() + long(at + n));
    corrections.push_back(correction(parts.back(), extra));
    at += n;
  }
  std::vector<uint8_t> out;
  for (size_t i = 0; i <= size_t(least); i++)
    for (const auto& p : parts)
      if (i < p.size()) out.push_back(p[i]);
  for (size_t i = 0; i < size_t(extra); i++)
    for (const auto& c : corrections) out.push_back(c[i]);
  return out;
}

class Drawing {
 public:
  explicit Drawing(int version) : n_(version * 4 + 17), dark_(size_t(n_) * size_t(n_), 0), fixed_(dark_.size(), 0) {
    for (int i = 0; i < n_; i++) { // the timing lines
      fix(6, i, i % 2 == 0);
      fix(i, 6, i % 2 == 0);
    }
    finder(3, 3);
    finder(n_ - 4, 3);
    finder(3, n_ - 4);
    std::vector<int> at; // where the alignment patterns are, along either side
    if (version > 1) {
      const int count = version / 7 + 2, step = version == 32 ? 26 : (version * 4 + count * 2 + 1) / (count * 2 - 2) * 2;
      for (int i = 0, p = n_ - 7; i < count - 1; i++, p -= step) at.insert(at.begin(), p);
      at.insert(at.begin(), 6);
    }
    for (size_t i = 0; i < at.size(); i++)
      for (size_t j = 0; j < at.size(); j++) {
        if ((i == 0 && j == 0) || (i == 0 && j + 1 == at.size()) || (i + 1 == at.size() && j == 0)) continue; // (a finder is there)
        for (int y = -2; y <= 2; y++)
          for (int x = -2; x <= 2; x++) fix(at[i] + x, at[j] + y, std::max(std::abs(x), std::abs(y)) != 1);
      }
    format(0); // (its place is taken; what it says comes with the mask)
    if (version >= 7) {
      int rest = version;
      for (int i = 0; i < 12; i++) rest = (rest << 1) ^ ((rest >> 11) * 0x1F25);
      const int bits = version << 12 | rest;
      for (int i = 0; i < 18; i++) {
        const int a = n_ - 11 + i % 3, b = i / 3;
        fix(a, b, ((bits >> i) & 1) != 0);
        fix(b, a, ((bits >> i) & 1) != 0);
      }
    }
  }

  /** The bytes into what is left: two columns at a time from the right, up and down in turns. */
  void fill(const std::vector<uint8_t>& data) {
    size_t i = 0;
    for (int right = n_ - 1; right >= 1; right -= 2) {
      if (right == 6) right = 5;
      const bool up = ((right + 1) & 2) == 0;
      for (int k = 0; k < n_; k++)
        for (int j = 0; j < 2; j++) {
          const int x = right - j, y = up ? n_ - 1 - k : k;
          if (fixed_[index(x, y)] || i >= data.size() * 8) continue;
          dark_[index(x, y)] = (data[i / 8] >> (7 - i % 8)) & 1;
          i++;
        }
    }
  }

  /** The mask that leaves the fewest shapes a reader could take for something else. */
  Code best() {
    int least = -1, chosen = 0;
    for (int m = 0; m < 8; m++) {
      format(m);
      mask(m);
      const int p = penalty();
      if (least < 0 || p < least) least = p, chosen = m;
      mask(m); // (off again)
    }
    format(chosen);
    mask(chosen);
    return {n_, dark_};
  }

 private:
  size_t index(int x, int y) const { return size_t(y) * size_t(n_) + size_t(x); }
  void fix(int x, int y, bool dark) {
    dark_[index(x, y)] = dark ? 1 : 0;
    fixed_[index(x, y)] = 1;
  }
  void finder(int cx, int cy) { // (with the light edge around it)
    for (int y = -4; y <= 4; y++)
      for (int x = -4; x <= 4; x++) {
        const int d = std::max(std::abs(x), std::abs(y));
        if (cx + x >= 0 && cx + x < n_ && cy + y >= 0 && cy + y < n_) fix(cx + x, cy + y, d != 2 && d != 4);
      }
  }
  /** Which correction (M: 0) and which mask it has, twice. */
  void format(int m) {
    int rest = m;
    for (int i = 0; i < 10; i++) rest = (rest << 1) ^ ((rest >> 9) * 0x537);
    const int bits = (m << 10 | rest) ^ 0x5412;
    const auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };
    for (int i = 0; i <= 5; i++) fix(8, i, bit(i));
    fix(8, 7, bit(6));
    fix(8, 8, bit(7));
    fix(7, 8, bit(8));
    for (int i = 9; i < 15; i++) fix(14 - i, 8, bit(i));
    for (int i = 0; i < 8; i++) fix(n_ - 1 - i, 8, bit(i));
    for (int i = 8; i < 15; i++) fix(8, n_ - 15 + i, bit(i));
    fix(8, n_ - 8, true);
  }
  void mask(int m) {
    for (int y = 0; y < n_; y++)
      for (int x = 0; x < n_; x++) {
        const bool turn = m == 0   ? (x + y) % 2 == 0
                          : m == 1 ? y % 2 == 0
                          : m == 2 ? x % 3 == 0
                          : m == 3 ? (x + y) % 3 == 0
                          : m == 4 ? (x / 3 + y / 2) % 2 == 0
                          : m == 5 ? x * y % 2 + x * y % 3 == 0
                          : m == 6 ? (x * y % 2 + x * y % 3) % 2 == 0
                                   : ((x + y) % 2 + x * y % 3) % 2 == 0;
        if (turn && !fixed_[index(x, y)]) dark_[index(x, y)] ^= 1;
      }
  }
  int penalty() const {
    int out = 0, darks = 0;
    const auto at = [this](int a, int b, bool across) { return dark_[across ? index(a, b) : index(b, a)] != 0; };
    for (int way = 0; way < 2; way++)
      for (int b = 0; b < n_; b++) {
        int run = 0;
        bool colour = false;
        for (int a = 0; a < n_; a++) { // five and more of a colour in a line
          const bool d = at(a, b, way == 0);
          if (a > 0 && d == colour) {
            run++;
            out += run == 5 ? 3 : run > 5 ? 1 : 0;
          } else {
            run = 1;
            colour = d;
          }
        }
        for (int a = 0; a + 11 <= n_; a++) { // what looks like a finder, with its light edge on one side
          static constexpr int shape[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
          bool forward = true, backward = true;
          for (int i = 0; i < 11 && (forward || backward); i++) {
            const bool d = at(a + i, b, way == 0);
            forward = forward && d == (shape[i] != 0);
            backward = backward && d == (shape[10 - i] != 0);
          }
          out += (forward ? 40 : 0) + (backward ? 40 : 0);
        }
      }
    for (int y = 0; y < n_; y++)
      for (int x = 0; x < n_; x++) {
        const uint8_t d = dark_[index(x, y)];
        darks += d;
        if (x + 1 < n_ && y + 1 < n_ && d == dark_[index(x + 1, y)] && d == dark_[index(x, y + 1)] && d == dark_[index(x + 1, y + 1)]) out += 3;
      }
    const int all = n_ * n_;
    return out + std::abs(darks * 20 - all * 10) / all * 10; // (as far from half and half, in steps of 5 %)
  }

  int n_;
  std::vector<uint8_t> dark_, fixed_;
};

}  // namespace detail

/** nullopt: too long for one (more than 2331 bytes). */
inline std::optional<Code> encode(const std::string& text) {
  for (int version = 1; version <= kMostVersion; version++) {
    if (text.size() + (version < 10 ? 2 : 3) > size_t(detail::dataBytesOf(version))) continue; // (with what says how long it is)
    detail::Drawing d(version);
    d.fill(detail::bytes(text, version));
    return d.best();
  }
  return std::nullopt;
}

}  // namespace ss::qr
