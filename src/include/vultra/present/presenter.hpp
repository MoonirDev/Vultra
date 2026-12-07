#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::present {

struct PresentOptions {
    uint32_t width = 0;
    uint32_t height = 0;
    // Packed RGBA8 pixels, one uint32 per pixel (R in the low byte).
    const std::vector<uint32_t>* pixels = nullptr;
    bool enable_validation = false;
    bool prefer_secondary_display = false;
    std::wstring window_title = L"Vultra presented frame";
};

struct PresentResult {
    bool success = false;
    bool presented = false;
    bool api_validation_requested = false;
    bool validation_attempted = false;
    bool validated = false;
    bool readback_supported = false;
    bool readback_match = false;
    uint64_t composed_checksum = 0;
    uint64_t upload_checksum = 0;
    uint64_t readback_checksum = 0;
    int32_t acquire_result = 0;
    int32_t present_result = 0;
    std::string format;
    std::string present_mode;
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t window_x = 0;
    int32_t window_y = 0;
    uint32_t window_width = 0;
    uint32_t window_height = 0;
    std::string outcome;
    std::string error;
};

// Creates a Win32 window and a Vulkan swapchain on the given GPU, uploads the
// packed pixels, blits them into an acquired swapchain image, optionally reads
// the image back for exact validation, and presents once. Synchronous.
PresentResult PresentFrame(vk::Loader& loader, vk::Instance& instance, const gpu::GpuInfo& gpu,
                           const PresentOptions& options);

json::Value PresentResultToJson(const PresentResult& result, const std::string& build,
                                const std::string& timestamp);

} // namespace vultra::present
