#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
namespace ss::pixel {
// Independent BGRA8 frames, no reference-frame dependency. Padding is not transmitted.
struct Frame { uint32_t width=0,height=0; std::vector<uint8_t> pixels; };
std::vector<uint8_t> encode(const uint8_t* src,uint32_t w,uint32_t h,size_t stride);
// Validates the header, dimensions and coarse payload size before a caller allocates storage.
bool dimensions(const uint8_t* src, size_t n, uint32_t& width, uint32_t& height);
// Input and destination must not overlap. On failure discard the partial output.
// The destination capacity is in bytes; padding at the end of each row is untouched.
bool decodeInto(const uint8_t* src, size_t n, uint8_t* dst, size_t capacity, size_t stride);
bool decode(const uint8_t* src,size_t n,Frame& out);
}
