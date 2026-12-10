#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vultra::translate {

// Four independent 32-bit sums over per-pixel hashes. The compute shader
// (shaders/image_checksum.comp) and this CPU implementation must stay
// bit-identical. The sums are order-independent so the GPU can reduce them in
// parallel; four different mixes make an accidental collision negligible while
// avoiding shaderInt64 or 64-bit atomics.
struct GpuChecksum {
    uint32_t values[4] = {0, 0, 0, 0};

    bool operator==(const GpuChecksum& other) const {
        return values[0] == other.values[0] && values[1] == other.values[1] &&
               values[2] == other.values[2] && values[3] == other.values[3];
    }
    bool operator!=(const GpuChecksum& other) const { return !(*this == other); }
};

inline uint32_t GpuChecksumHash(uint32_t index, uint32_t word) {
    uint32_t h = word ^ (index * 0x9E3779B1u);
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

inline GpuChecksum ComputeGpuChecksum(const uint8_t* rgba, size_t byte_size) {
    GpuChecksum result;
    if (rgba == nullptr || (byte_size % 4) != 0) return result;
    const size_t pixels = byte_size / 4;
    uint32_t s0 = 0;
    uint32_t s1 = 0;
    uint32_t s2 = 0;
    uint32_t s3 = 0;
    for (size_t i = 0; i < pixels; ++i) {
        uint32_t word = 0;
        std::memcpy(&word, rgba + i * 4, sizeof(word));
        const uint32_t index = static_cast<uint32_t>(i);
        s0 += GpuChecksumHash(index, word);
        s1 += GpuChecksumHash(index ^ 0x9E3779B9u, word ^ 0xA5A5A5A5u);
        s2 += GpuChecksumHash(index + 0x85EBCA6Bu, word + 0x27D4EB2Fu);
        s3 += GpuChecksumHash(index ^ 0x165667B1u, word ^ 0xFD7046C5u);
    }
    result.values[0] = s0;
    result.values[1] = s1;
    result.values[2] = s2;
    result.values[3] = s3;
    return result;
}

// Checksum of `pixels` repetitions of the same 32-bit RGBA word without
// materializing the image. Bit-identical to ComputeGpuChecksum over a solid
// buffer containing that word.
inline GpuChecksum ComputeSolidColorGpuChecksum(uint32_t word, size_t pixels) {
    GpuChecksum result;
    uint32_t s0 = 0;
    uint32_t s1 = 0;
    uint32_t s2 = 0;
    uint32_t s3 = 0;
    for (size_t i = 0; i < pixels; ++i) {
        const uint32_t index = static_cast<uint32_t>(i);
        s0 += GpuChecksumHash(index, word);
        s1 += GpuChecksumHash(index ^ 0x9E3779B9u, word ^ 0xA5A5A5A5u);
        s2 += GpuChecksumHash(index + 0x85EBCA6Bu, word + 0x27D4EB2Fu);
        s3 += GpuChecksumHash(index ^ 0x165667B1u, word ^ 0xFD7046C5u);
    }
    result.values[0] = s0;
    result.values[1] = s1;
    result.values[2] = s2;
    result.values[3] = s3;
    return result;
}

} // namespace vultra::translate
