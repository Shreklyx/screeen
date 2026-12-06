#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ss::hevc {
constexpr size_t maxAccessUnit = 32u << 20;
struct Nal { const uint8_t* data; size_t size; uint8_t type; };
inline size_t startCode(const uint8_t* data, size_t n, size_t i) {
  if (i + 3 <= n && data[i] == 0 && data[i+1] == 0) {
    if (data[i+2] == 1) return 3;
    if (i + 4 <= n && data[i+2] == 0 && data[i+3] == 1) return 4;
  }
  return 0;
}
// Bounded Annex B framing; codec syntax and parameter sets are validated by the platform decoder.
inline bool parse(const uint8_t* data, size_t n, std::vector<Nal>& out) {
  out.clear();
  if (!data || n > maxAccessUnit || n < 6 || !startCode(data,n,0)) return false;
  size_t i = 0;
  while (i < n) {
    size_t code = startCode(data,n,i);
    if (!code) return false;
    size_t begin = i + code, end = begin;
    while (end < n && !startCode(data,n,end)) ++end;
    size_t stop = end;
    while (stop > begin && data[stop-1] == 0) --stop;
    if (stop-begin < 2 || (data[begin] & 128) || !(data[begin+1] & 7) || out.size() >= 4096) { out.clear(); return false; }
    out.push_back({data+begin,stop-begin,uint8_t((data[begin]>>1)&63)});
    i = end;
  }
  return !out.empty();
}
inline void appendLength(std::vector<uint8_t>& out, size_t n) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(n >> shift));
}
inline void appendAnnexB(std::vector<uint8_t>& out, const uint8_t* d, size_t n) {
  out.insert(out.end(), {0,0,0,1}); out.insert(out.end(), d, d+n);
}
inline bool hasParameterSets(const std::vector<Nal>& nal) {
  unsigned mask=0; for (auto& v:nal) if(v.type>=32&&v.type<=34) mask|=1u<<(v.type-32);
  return mask==7;
}
inline bool isMain10(const std::vector<Nal>& nal) {
  for (const auto& v : nal) if (v.type == 33 && v.size >= 4) return (v.data[3] & 31) == 2;
  return false;
}
inline bool isIrap(const std::vector<Nal>& nal) { for(auto& v:nal) if(v.type>=16&&v.type<=23)return true; return false; }
}
