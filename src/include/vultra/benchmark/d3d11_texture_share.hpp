#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/instance.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

// Result of the D3D11 -> Vulkan shared-texture import probe. The probe creates
// a D3D11 Texture2D with an NT shared handle and a keyed mutex, imports it into
// Vulkan as VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, clears it with
// Vulkan, and reads the same texture back through D3D11 staging. It proves
// same-adapter, same-driver texture interop; it is not cross-GPU or zero-copy
// presentation.
struct D3d11TextureShareResult {
    bool attempted = false;
    bool setup_complete = false;
    bool success = false;
    bool content_match = false;
    bool keyed_mutex = false;
    bool keyed_mutex_used = false;
    bool external_memory_importable = false;
    bool dedicated_only = false;
    bool d3d11_debug_requested = false;
    bool d3d11_debug_enabled = false;
    uint32_t d3d11_debug_message_count = 0;
    uint32_t d3d11_debug_error_count = 0;
    uint32_t d3d11_debug_warning_count = 0;
    std::string d3d11_debug_first_error;
    bool poisoned = false;
    bool poison_verified = false;
    std::string d3d11_debug_error;
    uint32_t gpu_index = UINT32_MAX;
    std::string gpu_name;
    std::string luid;
    std::string dxgi_luid;
    std::string format = "R8G8B8A8_UNORM";
    std::string dxgi_format = "R8G8B8A8_UNORM";
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t bytes = 0;
    uint64_t mismatched_pixels = 0;
    std::string first_mismatch;
    double setup_ms = 0.0;
    double roundtrip_ms = 0.0;
    std::string outcome; // validated | unsupported | failed | setup-failed
    std::string error;
};

// When `upload` is non-null it must hold width*height RGBA8 pixels; the probe
// copies them into the shared texture through a staging buffer instead of
// clearing it, and the D3D11 readback is compared with them.
D3d11TextureShareResult RunD3d11TextureShareProbe(
    vk::Instance& instance, const std::vector<gpu::GpuInfo>& gpus,
    const std::vector<uint32_t>& gpu_indices, bool typeless = false,
    const std::vector<uint8_t>* upload = nullptr);

json::Value D3d11TextureShareToJson(const D3d11TextureShareResult& result,
                                    const std::string& build, const std::string& timestamp);

} // namespace vultra::bench
