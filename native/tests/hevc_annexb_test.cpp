#include "hevc_annexb.h"
#include <cassert>
#include <vector>
using namespace ss;
int main() {
  std::vector<uint8_t> bytes{0,0,0,1,64,1,0x80,0,0,1,66,1,0x80,0,0,0,1,68,1,0x80,0,0,1,38,1,0x80};
  std::vector<hevc::Nal> nal;
  if (!hevc::parse(bytes.data(),bytes.size(),nal) || nal.size()!=4 || !hevc::hasParameterSets(nal) || !hevc::isIrap(nal)) return 1;
  auto bad=bytes;bad[5]=0;if(hevc::parse(bad.data(),bad.size(),nal))return 2;
  bad={0,0,0,1,38};if(hevc::parse(bad.data(),bad.size(),nal))return 3;
  if(hevc::parse(nullptr,1,nal))return 4;
  std::vector<uint8_t> prefix;hevc::appendLength(prefix,0x123456);if(prefix!=std::vector<uint8_t>({0,0x12,0x34,0x56}))return 5;
  const std::vector<uint8_t> main10{0,0,0,1,66,1,1,2,0x80};
  if (!hevc::parse(main10.data(),main10.size(),nal) || !hevc::isMain10(nal)) return 6;
  auto main=main10; main[7]=1;
  if (!hevc::parse(main.data(),main.size(),nal) || hevc::isMain10(nal)) return 7;
  return 0;
}
