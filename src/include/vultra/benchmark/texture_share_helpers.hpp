#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace vultra::bench {

inline std::string FormatLuid(uint64_t luid) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%016llX",
                  static_cast<unsigned long long>(luid));
    return buffer;
}

// Compares width*height RGBA8 pixels against one expected color. row_pitch is
// the mapped D3D11 row stride, so padded rows are handled correctly.
inline bool CompareTextureBytes(const uint8_t* data, size_t row_pitch,
                                uint32_t width, uint32_t height,
                                const uint8_t expected[4],
                                uint64_t* mismatched_pixels,
                                std::string* first_mismatch) {
    uint64_t mismatches = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* row = data + static_cast<size_t>(y) * row_pitch;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* pixel = row + static_cast<size_t>(x) * 4;
            if (pixel[0] != expected[0] || pixel[1] != expected[1] ||
                pixel[2] != expected[2] || pixel[3] != expected[3]) {
                if (mismatches == 0 && first_mismatch != nullptr) {
                    char text[128];
                    std::snprintf(text, sizeof(text),
                                  "first mismatch at (%u,%u): %u,%u,%u,%u", x, y,
                                  pixel[0], pixel[1], pixel[2], pixel[3]);
                    *first_mismatch = text;
                }
                ++mismatches;
            }
        }
    }
    if (mismatched_pixels != nullptr) *mismatched_pixels = mismatches;
    return mismatches == 0;
}

} // namespace vultra::bench
