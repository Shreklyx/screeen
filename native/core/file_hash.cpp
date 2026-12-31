#include "file_hash.h"

#include <algorithm>
#include <cstring>

#include "bytes.h"

#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#elif defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#include <stdexcept>
#endif

namespace ss {

#if defined(__APPLE__)

struct FileHash::State {
  CC_SHA256_CTX c;
  State() { CC_SHA256_Init(&c); }
  void update(const uint8_t* d, size_t n) {
    for (size_t k; n; d += k, n -= k) CC_SHA256_Update(&c, d, CC_LONG(k = std::min<size_t>(n, 1u << 30)));
  }
  void final(uint8_t out[32]) { CC_SHA256_Final(out, &c); }
};

#elif defined(_WIN32)

struct FileHash::State {
  BCRYPT_HASH_HANDLE h = nullptr;
  static BCRYPT_ALG_HANDLE algorithm() {
    static BCRYPT_ALG_HANDLE a = [] {
      BCRYPT_ALG_HANDLE made = nullptr;
      return BCryptOpenAlgorithmProvider(&made, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 ? made : nullptr;
    }();
    return a;
  }
  static void need(bool ok) { // (a file must never be taken for checked when it was not)
    if (!ok) throw std::runtime_error("SHA-256");
  }
  State() { need(BCryptCreateHash(algorithm(), &h, nullptr, 0, nullptr, 0, 0) >= 0); }
  State(const State& o) { need(BCryptDuplicateHash(o.h, &h, nullptr, 0, 0) >= 0); }
  ~State() {
    if (h) BCryptDestroyHash(h);
  }
  void update(const uint8_t* d, size_t n) {
    for (size_t k; n; d += k, n -= k) need(BCryptHashData(h, const_cast<PUCHAR>(d), ULONG(k = std::min<size_t>(n, 1u << 30)), 0) >= 0);
  }
  void final(uint8_t out[32]) { need(BCryptFinishHash(h, out, 32, 0) >= 0); }
};

#else

/** FIPS 180-4, as it is written there. */
struct FileHash::State {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint8_t block[64];
  size_t have = 0;
  uint64_t all = 0;
  static uint32_t turn(uint32_t x, int n) { return x >> n | x << (32 - n); }
  void one(const uint8_t* p) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = getU32(p + i * 4);
    for (int i = 16; i < 64; i++)
      w[i] = w[i - 16] + (turn(w[i - 15], 7) ^ turn(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (turn(w[i - 2], 17) ^ turn(w[i - 2], 19) ^ w[i - 2] >> 10);
    uint32_t v[8];
    std::memcpy(v, h, sizeof v);
    for (int i = 0; i < 64; i++) {
      const uint32_t t1 = v[7] + (turn(v[4], 6) ^ turn(v[4], 11) ^ turn(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
      const uint32_t t2 = (turn(v[0], 2) ^ turn(v[0], 13) ^ turn(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
      std::memmove(v + 1, v, 7 * sizeof v[0]);
      v[4] += t1;
      v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
  }
  void update(const uint8_t* d, size_t n) {
    all += n;
    while (n) {
      if (!have && n >= 64) {
        one(d);
        d += 64, n -= 64;
        continue;
      }
      const size_t k = std::min(n, 64 - have);
      std::memcpy(block + have, d, k);
      have += k, d += k, n -= k;
      if (have == 64) one(block), have = 0;
    }
  }
  void final(uint8_t out[32]) {
    const uint64_t bits = all * 8;
    const uint8_t first = 0x80, zero = 0;
    update(&first, 1);
    while (have != 56) update(&zero, 1);
    uint8_t length[8];
    putU64(length, bits);
    update(length, 8);
    for (int i = 0; i < 8; i++) putU32(out + i * 4, h[i]);
  }
};

#endif

FileHash::FileHash() : s_(new State) {}
FileHash::FileHash(const FileHash& o) : s_(new State(*o.s_)), bytes_(o.bytes_) {}
FileHash& FileHash::operator=(const FileHash& o) {
  if (this != &o) {
    s_.reset(new State(*o.s_));
    bytes_ = o.bytes_;
  }
  return *this;
}
FileHash::FileHash(FileHash&&) noexcept = default;
FileHash& FileHash::operator=(FileHash&&) noexcept = default;
FileHash::~FileHash() = default;

void FileHash::update(const uint8_t* data, size_t n) {
  if (!n) return;
  s_->update(data, n);
  bytes_ += n;
}

FileHash::Digest FileHash::digest() const {
  State copy(*s_);
  Digest d;
  copy.final(d.data());
  return d;
}

std::string FileHash::hex(const Digest& d) { return toHex(d.data(), d.size()); }

bool FileHash::fromHex(const std::string& s, Digest& d) {
  if (s.size() != 64) return false;
  for (size_t i = 0; i < 64; i++) {
    const char c = s[i];
    const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (v < 0) return false;
    d[i / 2] = uint8_t(i % 2 ? d[i / 2] | v : v << 4);
  }
  return true;
}

}  // namespace ss
