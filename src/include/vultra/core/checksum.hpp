#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace vultra::checksum {

// FNV-1a 64-bit. Deterministic, endian-independent over the given byte sequence.
uint64_t Fnv1a64(std::span<const uint8_t> data, uint64_t seed = 14695981039346656037ull);
inline uint64_t Fnv1a64(const void* data, size_t size, uint64_t seed = 14695981039346656037ull) {
    return Fnv1a64({static_cast<const uint8_t*>(data), size}, seed);
}

} // namespace vultra::checksum
