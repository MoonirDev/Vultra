#pragma once

#include "vultra/benchmark/harness.hpp"
#include "vultra/core/checksum.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/vulkan/device.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <span>
#include <string>

namespace vultra::bench {

struct TimestampCapture {
    uint64_t start = 0;
    uint64_t mid = 0;
    uint64_t end = 0;
    bool valid = false;
};

inline uint64_t TimestampMask(uint32_t valid_bits) {
    return valid_bits >= 64 ? ~0ull : ((1ull << valid_bits) - 1ull);
}

inline double TicksToMs(uint64_t ticks, uint32_t valid_bits, float period_ns) {
    return static_cast<double>(ticks & TimestampMask(valid_bits)) * static_cast<double>(period_ns) / 1.0e6;
}

inline bool ReadTimestamps(const vk::Device& device, VkQueryPool pool, TimestampCapture* capture,
                           std::string* error) {
    uint64_t values[3] = {};
    const VkResult result = device.fn().vkGetQueryPoolResults(
        device.handle(), pool, 0, 3, sizeof(values), values, sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkGetQueryPoolResults failed (VkResult " + std::to_string(static_cast<int>(result)) + ")";
        return false;
    }
    capture->start = values[0];
    capture->mid = values[1];
    capture->end = values[2];
    capture->valid = true;
    return true;
}

inline void SortGpusForBenchmark(std::vector<gpu::GpuInfo>& gpus) {
    // Enumeration order is not stable across driver restarts. PCI address is a
    // stable identity on this platform, so use it to choose the reference GPU
    // and to keep scheduler weights reproducible.
    std::sort(gpus.begin(), gpus.end(), [](const gpu::GpuInfo& a, const gpu::GpuInfo& b) {
        if (a.has_pci_bus_info != b.has_pci_bus_info) return a.has_pci_bus_info;
        if (a.has_pci_bus_info) {
            if (a.pci_domain != b.pci_domain) return a.pci_domain < b.pci_domain;
            if (a.pci_bus != b.pci_bus) return a.pci_bus < b.pci_bus;
            if (a.pci_device != b.pci_device) return a.pci_device < b.pci_device;
            if (a.pci_function != b.pci_function) return a.pci_function < b.pci_function;
        }
        return a.index < b.index;
    });
}

inline bool ValidateGpuIndices(std::span<const uint32_t> indices,
                               size_t gpu_count, std::string* error) {
    for (const uint32_t index : indices) {
        if (index >= gpu_count) {
            if (error) {
                *error = "requested GPU index " + std::to_string(index) +
                         " is not usable";
            }
            return false;
        }
    }
    return true;
}

inline double Median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t middle = values.size() / 2;
    if (values.size() % 2 == 0) {
        return (values[middle - 1] + values[middle]) * 0.5;
    }
    return values[middle];
}

inline double NowMs() {
    using clock = std::chrono::steady_clock;
    static const auto epoch = clock::now();
    return std::chrono::duration<double, std::milli>(clock::now() - epoch).count();
}

inline uint64_t ChecksumBytes(const uint8_t* data, size_t size) {
    return checksum::Fnv1a64(data, size);
}

} // namespace vultra::bench
