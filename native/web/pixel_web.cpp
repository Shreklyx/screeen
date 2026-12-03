// Inputs and outputs are disjoint buffers owned by the caller in WASM linear memory.
#include "pixel_lossless.h"

#include <cstring>
#include <cstdlib>
#include <wasm_simd128.h>

// The reactor has no file descriptors. Map libc++ allocation failure to a WASM trap,
// which the isolated picture worker reports to the client.
void* operator new(size_t size) {
    if (void* p = std::malloc(size ? size : 1)) return p;
    __builtin_trap();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

#define EXPORT(name) extern "C" __attribute__((export_name(#name)))

EXPORT(ss_pixel_encode) size_t ss_pixel_encode(const uint8_t* src, size_t length, uint32_t width,
                                               uint32_t height, uint8_t* dst, size_t capacity) {
    constexpr size_t limit = 64 * 1024 * 1024;
    if (!src || !dst || !width || !height || uint64_t(width) * height > limit / 4 ||
        length != size_t(width) * height * 4 || capacity < length + 13) return 0;
    auto frame = ss::pixel::encode(src, width, height, size_t(width) * 4);
    if (frame.empty() || frame.size() > capacity) return 0;
    std::memcpy(dst, frame.data(), frame.size());
    return frame.size();
}

EXPORT(ss_pixel_decode) int ss_pixel_decode(const uint8_t* src, size_t length,
                                            uint8_t* dst, size_t capacity) {
    uint32_t width = 0, height = 0;
    if (!ss::pixel::dimensions(src, length, width, height)) return 0;
    return ss::pixel::decodeInto(src, length, dst, capacity, size_t(width) * 4);
}

// For drawing: every pixel opaque (alpha 255). A screen has no transparency, but a sharer's pixels can
// carry alpha (an older Windows app drew its pointer that way), and a browser blends a frame's alpha
// with what its canvas showed before. The codec stays exact: only the picture a viewer draws changes.
EXPORT(ss_pixel_opaque) void ss_pixel_opaque(uint8_t* pixels, size_t length) {
    const v128_t alpha = wasm_i32x4_splat(int32_t(0xFF000000u));
    size_t i = 0;
    for (; i + 16 <= length; i += 16) wasm_v128_store(pixels + i, wasm_v128_or(wasm_v128_load(pixels + i), alpha));
    for (i += 3; i < length; i += 4) pixels[i] = 255;
}
