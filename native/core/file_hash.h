// Screen Share native core – the SHA-256 of a file as its pieces come (the system's own: it uses the processor's instructions
// for it where there are any). It can be read, or copied, at any point: what was hashed so far is one state.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace ss {

class FileHash {
 public:
  using Digest = std::array<uint8_t, 32>;
  FileHash();
  FileHash(const FileHash& o);
  FileHash& operator=(const FileHash& o);
  FileHash(FileHash&&) noexcept;
  FileHash& operator=(FileHash&&) noexcept;
  ~FileHash();
  void update(const uint8_t* data, size_t n);
  /** Of all until now; more may follow. */
  Digest digest() const;
  uint64_t bytes() const { return bytes_; }

  static std::string hex(const Digest& d);
  static bool fromHex(const std::string& s, Digest& d);

 private:
  struct State;
  std::unique_ptr<State> s_;
  uint64_t bytes_ = 0;
};

}  // namespace ss
