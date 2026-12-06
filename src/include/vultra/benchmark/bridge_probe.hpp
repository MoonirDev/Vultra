#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

// Results of a read-only physical-device capability query. No handle is
// exported or imported and no cross-GPU transfer is attempted here.
struct ExternalBufferSupport {
    bool queried = false;
    VkExternalMemoryFeatureFlags features = 0;
    VkExternalMemoryHandleTypeFlags compatible_handle_types = 0;
    VkExternalMemoryHandleTypeFlags export_from_imported_handle_types = 0;
    std::string error;
};

struct ExternalSemaphoreSupport {
    bool queried = false;
    VkExternalSemaphoreFeatureFlags features = 0;
    VkExternalSemaphoreHandleTypeFlags compatible_handle_types = 0;
    VkExternalSemaphoreHandleTypeFlags export_from_imported_handle_types = 0;
    std::string error;
};

struct BridgeGpuSupport {
    uint32_t index = 0;
    std::string name;
    std::string driver;
    std::string uuid;
    std::string device_group;
    bool supports_external_memory_win32 = false;
    bool supports_external_semaphore_win32 = false;

    ExternalBufferSupport buffer_opaque_win32;
    ExternalBufferSupport buffer_d3d11_texture;
    ExternalBufferSupport buffer_d3d12_heap;
    ExternalBufferSupport buffer_d3d12_resource;
    ExternalSemaphoreSupport semaphore_opaque_win32;
};

std::vector<BridgeGpuSupport> QueryBridgeSupport(const vk::Functions& functions,
                                                 const std::vector<gpu::GpuInfo>& gpus);

json::Value BridgeSupportToJson(const std::vector<BridgeGpuSupport>& support, const std::string& build,
                                const std::string& timestamp);

} // namespace vultra::bench
