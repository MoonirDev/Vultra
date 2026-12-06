#include "vultra/benchmark/bridge_probe.hpp"

#include <utility>

namespace vultra::bench {
namespace {

json::Value MemoryFeatureNames(VkExternalMemoryFeatureFlags flags) {
    static const char* const kNames[] = {"dedicated-only", "exportable", "importable"};
    json::Value array = json::Value::Array{};
    if ((flags & VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT) != 0) array.Push(kNames[0]);
    if ((flags & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) != 0) array.Push(kNames[1]);
    if ((flags & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) != 0) array.Push(kNames[2]);
    return array;
}

json::Value MemoryHandleTypeNames(VkExternalMemoryHandleTypeFlags flags) {
    static const char* const kNames[] = {"opaque-win32", "opaque-win32-kmt", "d3d11-texture", "d3d12-heap",
                                         "d3d12-resource"};
    static const VkExternalMemoryHandleTypeFlags kBits[] = {
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_HEAP_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT};
    json::Value array = json::Value::Array{};
    for (size_t i = 0; i < std::size(kBits); ++i) {
        if ((flags & kBits[i]) != 0) array.Push(kNames[i]);
    }
    return array;
}

json::Value SemaphoreFeatureNames(VkExternalSemaphoreFeatureFlags flags) {
    json::Value array = json::Value::Array{};
    if ((flags & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT) != 0) array.Push("exportable");
    if ((flags & VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT) != 0) array.Push("importable");
    return array;
}

json::Value SemaphoreHandleTypeNames(VkExternalSemaphoreHandleTypeFlags flags) {
    static const char* const kNames[] = {"opaque-win32", "opaque-win32-kmt", "d3d12-fence"};
    static const VkExternalSemaphoreHandleTypeFlags kBits[] = {
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT,
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT,
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT};
    json::Value array = json::Value::Array{};
    for (size_t i = 0; i < std::size(kBits); ++i) {
        if ((flags & kBits[i]) != 0) array.Push(kNames[i]);
    }
    return array;
}

ExternalBufferSupport QueryBuffer(const vk::Functions& functions, const gpu::GpuInfo& gpu,
                                  VkExternalMemoryHandleTypeFlagBits handle_type) {
    ExternalBufferSupport result;
    if (!functions.vkGetPhysicalDeviceExternalBufferProperties) {
        result.error = "vkGetPhysicalDeviceExternalBufferProperties is not loaded";
        return result;
    }
    VkPhysicalDeviceExternalBufferInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO};
    info.flags = 0;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.handleType = handle_type;
    VkExternalBufferProperties properties{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    functions.vkGetPhysicalDeviceExternalBufferProperties(gpu.physical_device, &info, &properties);
    result.queried = true;
    result.features = properties.externalMemoryProperties.externalMemoryFeatures;
    result.compatible_handle_types = properties.externalMemoryProperties.compatibleHandleTypes;
    result.export_from_imported_handle_types =
        properties.externalMemoryProperties.exportFromImportedHandleTypes;
    return result;
}

ExternalSemaphoreSupport QuerySemaphore(const vk::Functions& functions, const gpu::GpuInfo& gpu,
                                        VkExternalSemaphoreHandleTypeFlagBits handle_type) {
    ExternalSemaphoreSupport result;
    if (!functions.vkGetPhysicalDeviceExternalSemaphoreProperties) {
        result.error = "vkGetPhysicalDeviceExternalSemaphoreProperties is not loaded";
        return result;
    }
    VkPhysicalDeviceExternalSemaphoreInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};
    info.handleType = handle_type;
    VkExternalSemaphoreProperties properties{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    functions.vkGetPhysicalDeviceExternalSemaphoreProperties(gpu.physical_device, &info, &properties);
    result.queried = true;
    result.features = properties.externalSemaphoreFeatures;
    result.compatible_handle_types = properties.compatibleHandleTypes;
    result.export_from_imported_handle_types = properties.exportFromImportedHandleTypes;
    return result;
}

json::Value BufferToJson(const ExternalBufferSupport& support) {
    json::Value value = json::Value::Object{};
    value.Set("queried", support.queried);
    if (!support.error.empty()) value.Set("error", support.error);
    value.Set("features", MemoryFeatureNames(support.features));
    value.Set("compatible_handle_types", MemoryHandleTypeNames(support.compatible_handle_types));
    value.Set("export_from_imported_handle_types",
              MemoryHandleTypeNames(support.export_from_imported_handle_types));
    return value;
}

json::Value SemaphoreToJson(const ExternalSemaphoreSupport& support) {
    json::Value value = json::Value::Object{};
    value.Set("queried", support.queried);
    if (!support.error.empty()) value.Set("error", support.error);
    value.Set("features", SemaphoreFeatureNames(support.features));
    value.Set("compatible_handle_types", SemaphoreHandleTypeNames(support.compatible_handle_types));
    value.Set("export_from_imported_handle_types",
              SemaphoreHandleTypeNames(support.export_from_imported_handle_types));
    return value;
}

} // namespace

std::vector<BridgeGpuSupport> QueryBridgeSupport(const vk::Functions& functions,
                                                 const std::vector<gpu::GpuInfo>& gpus) {
    std::vector<BridgeGpuSupport> result;
    result.reserve(gpus.size());
    for (const auto& gpu : gpus) {
        BridgeGpuSupport support;
        support.index = gpu.index;
        support.name = gpu.name;
        support.driver = gpu.DriverVersionString();
        support.uuid = gpu.UuidString();
        support.device_group = gpu.GroupSummary();
        support.supports_external_memory_win32 = gpu.supports_external_memory_win32;
        support.supports_external_semaphore_win32 = gpu.supports_external_semaphore_win32;
        support.buffer_opaque_win32 =
            QueryBuffer(functions, gpu, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT);
        support.buffer_d3d11_texture =
            QueryBuffer(functions, gpu, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT);
        support.buffer_d3d12_heap =
            QueryBuffer(functions, gpu, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_HEAP_BIT);
        support.buffer_d3d12_resource =
            QueryBuffer(functions, gpu, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT);
        support.semaphore_opaque_win32 =
            QuerySemaphore(functions, gpu, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT);
        result.push_back(std::move(support));
    }
    return result;
}

json::Value BridgeSupportToJson(const std::vector<BridgeGpuSupport>& support, const std::string& build,
                                const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_bridge_probe");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("note",
             "Read-only capability query. No Win32 handle was exported or imported and no GPU-to-GPU "
             "transfer was attempted.");
    json::Value gpu_array = json::Value::Array{};
    for (const auto& gpu : support) {
        json::Value value = json::Value::Object{};
        value.Set("index", gpu.index);
        value.Set("name", gpu.name);
        value.Set("driver", gpu.driver);
        value.Set("uuid", gpu.uuid);
        value.Set("device_group", gpu.device_group);
        value.Set("supports_external_memory_win32", gpu.supports_external_memory_win32);
        value.Set("supports_external_semaphore_win32", gpu.supports_external_semaphore_win32);
        value.Set("buffer_opaque_win32", BufferToJson(gpu.buffer_opaque_win32));
        value.Set("buffer_d3d11_texture", BufferToJson(gpu.buffer_d3d11_texture));
        value.Set("buffer_d3d12_heap", BufferToJson(gpu.buffer_d3d12_heap));
        value.Set("buffer_d3d12_resource", BufferToJson(gpu.buffer_d3d12_resource));
        value.Set("semaphore_opaque_win32", SemaphoreToJson(gpu.semaphore_opaque_win32));
        gpu_array.Push(std::move(value));
    }
    root.Set("gpus", std::move(gpu_array));
    return root;
}

} // namespace vultra::bench
