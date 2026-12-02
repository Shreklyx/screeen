#include "pixel_lossless.h"
#include <cstring>
#include <algorithm>
namespace ss::pixel {
static constexpr size_t limit=64u*1024*1024;
static void put(std::vector<uint8_t>& v,uint32_t x){for(int i=0;i<4;i++)v.push_back(uint8_t(x>>(8*i)));}
static uint32_t get(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
static bool valid(uint32_t w,uint32_t h){return w&&h&&uint64_t(w)*h<=limit/4;}
static bool same(const uint8_t* a,const uint8_t* b){uint32_t x,y;std::memcpy(&x,a,4);std::memcpy(&y,b,4);return x==y;}
// Mode 2: row-local literal blocks, repeated pixel blocks, and exact copies from the preceding row.
// A token's high two bits are its kind, low six bits are count minus one (1..64 pixels).
// Every image is independent; no compression step can alter a pixel.
std::vector<uint8_t> encode(const uint8_t* src,uint32_t w,uint32_t h,size_t stride){
 if(!src||!valid(w,h)||stride<size_t(w)*4||stride>SIZE_MAX/h)return {};
 size_t bytes=size_t(w)*h*4; std::vector<uint8_t> v={'S','L','P','1'};put(v,w);put(v,h);v.push_back(2);
 v.reserve(std::min<size_t>(bytes+13, 1024*1024));
 for(uint32_t y=0;y<h && v.size()<bytes+13;y++){
  const auto* row=src+size_t(y)*stride; const auto* prev=y?row-stride:nullptr;
  // Common desktop case: an identical scanline. Compare in one optimized libc call,
  // then emit exactly the same 64-pixel reference tokens as the general encoder.
  if(prev && std::memcmp(row,prev,size_t(w)*4)==0){
   v.insert(v.end(),w/64,uint8_t(191));
   if(w%64)v.push_back(uint8_t(128+w%64-1));
   continue;
  }
  for(uint32_t x=0;x<w && v.size()<bytes+13;){
   uint32_t k=1, max=std::min<uint32_t>(64,w-x);
   if(prev&&same(row+4*x,prev+4*x)){
    while(k<max&&same(row+4*(x+k),prev+4*(x+k)))++k;
    v.push_back(uint8_t(128+k-1));
   }else if(max>=2&&same(row+4*x,row+4*(x+1))){
    while(k<max&&same(row+4*x,row+4*(x+k)))++k;
    v.push_back(uint8_t(64+k-1));v.insert(v.end(),row+4*x,row+4*x+4);
   }else{
    while(k<max){uint32_t p=x+k;if((prev&&same(row+4*p,prev+4*p))||(p+1<w&&same(row+4*p,row+4*(p+1))))break;++k;}
    v.push_back(uint8_t(k-1));v.insert(v.end(),row+4*x,row+4*(x+k));
   }
   x+=k;
  }
 }
 if(v.size()>=bytes+13){v.resize(13);v[12]=0;v.resize(bytes+13);for(uint32_t y=0;y<h;y++)std::memcpy(v.data()+13+size_t(y)*w*4,src+size_t(y)*stride,size_t(w)*4);}
 return v;
}
bool dimensions(const uint8_t* src, size_t n, uint32_t& width, uint32_t& height) {
  if (!src || n < 13 || n > limit + 13 || std::memcmp(src, "SLP1", 4)) return false;
  const uint32_t w = get(src + 4), h = get(src + 8);
  if (!valid(w, h)) return false;
  const size_t bytes = size_t(w) * h * 4, payload = n - 13;
  switch (src[12]) {
    case 0:
      if (payload != bytes) return false;
      break;
    case 1:
      if (payload % 5 || payload > bytes || payload / 5 < (size_t(w) * h + 254) / 255) return false;
      break;
    case 2:
      if (payload >= bytes || payload < size_t((w + 63) / 64) * h) return false;
      break;
    default:
      return false;
  }
  width = w;
  height = h;
  return true;
}

bool decodeInto(const uint8_t* src, size_t n, uint8_t* dst, size_t capacity, size_t stride) {
  uint32_t w, h;
  if (!dst || !dimensions(src, n, w, h)) return false;
  const size_t row = size_t(w) * 4;
  if (stride < row || capacity < row || h - 1 > (capacity - row) / stride) return false;

  if (src[12] == 0) {
    if (stride == row) std::memcpy(dst, src + 13, row * h);
    else for (uint32_t y = 0; y < h; ++y) std::memcpy(dst + y * stride, src + 13 + y * row, row);
    return true;
  }

  size_t i = 13;
  if (src[12] == 1) {
    // Older RLE streams may span rows. Split a run before crossing any destination padding.
    uint32_t y = 0, x = 0;
    while (i < n) {
      unsigned run = src[i++];
      if (!run) return false;
      while (run) {
        if (y == h) return false;
        const unsigned count = std::min(run, w - x);
        uint8_t* p = dst + y * stride + size_t(x) * 4;
        for (unsigned j = 0; j < count; ++j) std::memcpy(p + 4 * j, src + i, 4);
        run -= count;
        x += count;
        if (x == w) { ++y; x = 0; }
      }
      i += 4;
    }
    return y == h && x == 0;
  }

  for (uint32_t y = 0; y < h; ++y) {
    uint8_t* line = dst + y * stride;
    size_t x = 0;
    while (x < row) {
      if (i == n) return false;
      const uint8_t token = src[i++];
      size_t count = size_t((token & 63) + 1) * 4;
      if (count > row - x) return false;
      switch (token >> 6) {
        case 0:
          if (count > n - i) return false;
          std::memcpy(line + x, src + i, count);
          i += count;
          break;
        case 1:
          if (n - i < 4) return false;
          for (size_t j = 0; j < count; j += 4) std::memcpy(line + x + j, src + i, 4);
          i += 4;
          break;
        case 2:
          if (!y) return false;
          // Adjacent full row-copy tokens can be a single transfer to the presentation surface.
          while (row - x - count >= 256 && i < n && src[i] == 191) { count += 256; ++i; }
          std::memcpy(line + x, line - stride + x, count);
          break;
        default:
          return false;
      }
      x += count;
    }
  }
  return i == n;
}

bool decode(const uint8_t* src, size_t n, Frame& out) {
  Frame f;
  if (!dimensions(src, n, f.width, f.height)) return false;
  const size_t row = size_t(f.width) * 4;
  if (src[12] == 0) {
    f.pixels.assign(src + 13, src + n);
  } else {
    f.pixels.resize(row * f.height);
    if (!decodeInto(src, n, f.pixels.data(), f.pixels.size(), row)) return false;
  }
  out = std::move(f);
  return true;
}
}
