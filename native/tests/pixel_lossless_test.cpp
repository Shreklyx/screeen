#include "pixel_lossless.h"
#undef NDEBUG
#include <cassert>
#include <random>
#include <iostream>
#include <algorithm>

int main(){
 std::mt19937 r(42);
 for(bool flat:{false,true})for(unsigned w:{1u,17u,63u,64u,65u,256u,1920u}){
  unsigned h=19;size_t stride=w*4+16;std::vector<uint8_t> a(stride*h);
  for(auto& x:a)x=flat?42:uint8_t(r());
  auto b=ss::pixel::encode(a.data(),w,h,stride);ss::pixel::Frame f;
  assert(ss::pixel::decode(b.data(),b.size(),f));assert(f.width==w&&f.height==h);
  for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w*4;x++)assert(f.pixels[y*w*4+x]==a[y*stride+x]);
  assert(!ss::pixel::decode(b.data(),b.size()-1,f));b[12]=99;assert(!ss::pixel::decode(b.data(),b.size(),f));
 }
 // Shared C++/JS wire fixture: 65x2 identical BGRA pixels, including 64-pixel token boundary.
 const std::vector<uint8_t> golden={'S','L','P','1',65,0,0,0,2,0,0,0,2,127,7,7,7,7,0,7,7,7,7,191,128};
 std::vector<uint8_t> input(65*2*4+1,7); // deliberately unaligned source
 auto b=ss::pixel::encode(input.data()+1,65,2,65*4);
 assert(b==golden);
 ss::pixel::Frame f;assert(ss::pixel::decode(golden.data(),golden.size(),f));
 assert(std::equal(f.pixels.begin(),f.pixels.end(),input.begin()+1,input.end()));
 for(size_t n=0;n<golden.size();++n)assert(!ss::pixel::decode(golden.data(),n,f));
 auto invalid=golden;invalid[13]=128;assert(!ss::pixel::decode(invalid.data(),invalid.size(),f)); // first-row reference
 invalid=golden;invalid[13]=192;assert(!ss::pixel::decode(invalid.data(),invalid.size(),f)); // reserved token
 invalid=golden;invalid.back()=129;assert(!ss::pixel::decode(invalid.data(),invalid.size(),f)); // row overflow
 assert(f.pixels.size()==520); // failed decode leaves last valid output unchanged
 assert(ss::pixel::encode(input.data(),65,2,259).empty());
 assert(ss::pixel::encode(nullptr,65,2,260).empty());
 // The caller-owned display surface can be padded, unaligned and bounded at the final pixel.
 auto checkSurface = [](const std::vector<uint8_t>& packet, const std::vector<uint8_t>& expected, size_t row) {
   size_t h = expected.size() / row, stride = row + 11, cap = (h-1)*stride + row;
   std::vector<uint8_t> guarded(cap+2, 0xa5);
   assert(ss::pixel::decodeInto(packet.data(),packet.size(),guarded.data()+1,cap,stride));
   assert(guarded.front()==0xa5 && guarded.back()==0xa5);
   for(size_t y=0;y<h;++y) {
     auto it = guarded.begin()+1+y*stride;
     assert(std::equal(it,it+row,expected.begin()+y*row));
     if(y+1<h) assert(std::all_of(it+row,it+stride,[](uint8_t v){return v==0xa5;}));
   }
   assert(!ss::pixel::decodeInto(packet.data(),packet.size(),guarded.data()+1,cap-1,stride));
   assert(!ss::pixel::decodeInto(packet.data(),packet.size(),guarded.data()+1,cap,row-1));
   assert(!ss::pixel::decodeInto(packet.data(),packet.size(),guarded.data()+1,cap,SIZE_MAX));
 };
 checkSurface(golden, std::vector<uint8_t>(520,7), 260);
 std::vector<uint8_t> legacy={'S','L','P','1',3,0,0,0,3,0,0,0,1,7,9,9,9,9,2,8,8,8,8};
 std::vector<uint8_t> expected(28,9); expected.resize(36,8);
 checkSurface(legacy,expected,12);
 legacy.resize(13); legacy[12]=0; legacy.insert(legacy.end(),expected.begin(),expected.end());
 checkSurface(legacy,expected,12);
 std::cout<<"pixel exact round trips and SLP1 wire fixture passed\n";
}
