#include "vultra/core/checksum.hpp"

namespace vultra::checksum {

uint64_t Fnv1a64(std::span<const uint8_t> data, uint64_t seed) {
    constexpr uint64_t kPrime = 1099511628211ull;
    uint64_t hash = seed;
    for (const uint8_t byte : data) {
        hash ^= static_cast<uint64_t>(byte);
        hash *= kPrime;
    }
    return hash;
}

} // namespace vultra::checksum
