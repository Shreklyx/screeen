#include "pixel_lossless.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <vector>

using Clock = std::chrono::steady_clock;

static double ms(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double, std::milli>(b-a).count();
}

static void timings(const char* label, std::vector<double>& t) {
  std::sort(t.begin(), t.end());
  std::cout << ' ' << label << '=';
  for (size_t pct : {50u, 95u, 99u}) {
    if (pct != 50) std::cout << '/';
    std::cout << t[(t.size() * pct + 99) / 100 - 1];
  }
}

int main(int argc, char** argv) {
  const unsigned w = argc>1 ? std::strtoul(argv[1],nullptr,10) : 3840;
  const unsigned h = argc>2 ? std::strtoul(argv[2],nullptr,10) : 2160;
  const unsigned rounds = argc>3 ? std::strtoul(argv[3],nullptr,10) : 30;
  if (!w || !h || !rounds || uint64_t(w)*h > 64u*1024*1024/4) return 2;
  const size_t row = size_t(w)*4;
  const size_t stride = row+16;
  std::cout << "SLP1 " << w << 'x' << h << ", " << rounds << " samples; p50/p95/p99 ms\n" << std::fixed << std::setprecision(2);
  for (const std::string kind : {"flat", "desktop", "motion", "noise"}) {
    std::vector<uint8_t> input(row*h), surface(stride*h, 0x7f);
    std::mt19937 rng(42);
    for (unsigned y=0; y<h; ++y) for (unsigned x=0; x<w; ++x) {
      uint32_t v = kind=="noise" ? rng() : kind=="flat" ? 0xff234567u : 0xff000000u|((x/80+y/48)*2654435761u & 0xffffffu);
      for (unsigned j=0; j<4; ++j) input[y*row+4*x+j]=uint8_t(v>>(8*j));
    }
    std::vector<double> enc, dec, copied;
    size_t bytes = 0;
    for (unsigned r=0; r<=rounds; ++r) {
      if (kind=="motion") { // scrolling columns overlay the desktop fixture; pixels change each frame
        const unsigned x = (r*137)%w, width = std::min(w-x, 137u);
        for (unsigned y=0; y<h; ++y) {
          auto* p = input.data()+y*row+x*4;
          for (unsigned dx=0; dx<width; ++dx) {
            uint32_t v = rng()|0xff000000u;
            std::memcpy(p+4*dx, &v, 4);
          }
        }
      }
      auto start=Clock::now();
      auto b=ss::pixel::encode(input.data(),w,h,row);
      auto encoded=Clock::now();
      if (!ss::pixel::decodeInto(b.data(),b.size(),surface.data(),surface.size(),stride)) return 1;
      auto decoded=Clock::now();
      for (unsigned y=0; y<h; ++y) if (std::memcmp(input.data()+y*row,surface.data()+y*stride,row)) return 1;
      auto copyStart = Clock::now();
      ss::pixel::Frame f;
      if (!ss::pixel::decode(b.data(),b.size(),f)) return 1;
      for (unsigned y=0; y<h; ++y) std::memcpy(surface.data()+y*stride,f.pixels.data()+y*row,row);
      auto copyEnd = Clock::now();
      if (f.pixels != input) return 1;
      if (r) {
        enc.push_back(ms(start,encoded));
        dec.push_back(ms(encoded,decoded));
        copied.push_back(ms(copyStart,copyEnd));
      }
      bytes=b.size();
    }
    std::cout << kind << " final_bytes=" << bytes;
    timings("encode",enc); timings("surface",dec); timings("alloc_decode_and_copy",copied);
    std::cout << '\n';
  }
}
