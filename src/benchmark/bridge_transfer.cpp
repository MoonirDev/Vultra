#include "vultra/benchmark/bridge_transfer.hpp"

#include "benchmark/common.hpp"
#include "vultra/benchmark/report.hpp"
#include "vultra/vulkan/device.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::bench {
namespace {

constexpr VkDeviceSize kTransferBytes = 4ull * 1024ull * 1024ull;
constexpr VkExternalMemoryHandleTypeFlagBits kHandleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

struct BufferResource {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
};

struct Win32Functions {
    PFN_vkGetMemoryWin32HandleKHR get_handle = nullptr;
    PFN_vkGetMemoryWin32HandlePropertiesKHR get_handle_properties = nullptr;
};

std::vector<uint8_t> MakePattern(VkDeviceSize bytes) {
    std::vector<uint8_t> pattern(static_cast<size_t>(bytes));
    for (size_t i = 0; i < pattern.size(); ++i) {
        pattern[i] = static_cast<uint8_t>((i * 31u + (i >> 8) * 17u + 7u) & 0xFFu);
    }
    return pattern;
}

bool CopyBuffer(vk::Device& device, VkBuffer source, VkBuffer destination, VkDeviceSize size,
                std::string* error) {
    VkCommandBuffer command = device.AllocateCommandBuffer(error);
    if (command == VK_NULL_HANDLE) return false;

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (device.fn().vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) {
        if (error) *error = "vkBeginCommandBuffer failed";
        device.FreeCommandBuffer(command);
        return false;
    }
    VkBufferCopy region{};
    region.size = size;
    device.fn().vkCmdCopyBuffer(command, source, destination, 1, &region);
    if (device.fn().vkEndCommandBuffer(command) != VK_SUCCESS) {
        if (error) *error = "vkEndCommandBuffer failed";
        device.FreeCommandBuffer(command);
        return false;
    }

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    if (device.fn().vkQueueSubmit(device.queue(), 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS) {
        if (error) *error = "vkQueueSubmit failed";
        device.FreeCommandBuffer(command);
        return false;
    }
    device.WaitIdle();
    device.FreeCommandBuffer(command);
    return true;
}

bool CreateExternalBuffer(vk::Device& device, VkDeviceSize size, bool import, HANDLE import_handle,
                          uint32_t allowed_memory_type_bits, BufferResource* result, std::string* error) {
    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    external.handleTypes = kHandleType;

    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.pNext = &external;
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (device.fn().vkCreateBuffer(device.handle(), &info, nullptr, &result->buffer) != VK_SUCCESS) {
        if (error) *error = "vkCreateBuffer failed for external buffer";
        return false;
    }

    VkMemoryRequirements requirements{};
    device.fn().vkGetBufferMemoryRequirements(device.handle(), result->buffer, &requirements);

    uint32_t type_bits = requirements.memoryTypeBits;
    if (import) type_bits &= allowed_memory_type_bits;
    uint32_t memory_type = device.FindMemoryType(type_bits, import ? 0 : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == UINT32_MAX && !import) memory_type = device.FindMemoryType(type_bits, 0);
    if (memory_type == UINT32_MAX) {
        if (error) *error = "no compatible memory type for external buffer";
        return false;
    }

    VkExportMemoryAllocateInfo export_info{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    export_info.handleTypes = kHandleType;

    VkImportMemoryWin32HandleInfoKHR import_info{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import_info.handleType = kHandleType;
    import_info.handle = import_handle;

    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type;
    allocate.pNext = import ? static_cast<const void*>(&import_info) : static_cast<const void*>(&export_info);
    const VkResult allocate_result =
        device.fn().vkAllocateMemory(device.handle(), &allocate, nullptr, &result->memory);
    if (allocate_result != VK_SUCCESS) {
        if (error) {
            *error = std::string(import ? "vkAllocateMemory failed for imported buffer"
                                        : "vkAllocateMemory failed for exported buffer") +
                     " (VkResult " + std::to_string(static_cast<int>(allocate_result)) + ")";
        }
        return false;
    }
    const VkResult bind_result =
        device.fn().vkBindBufferMemory(device.handle(), result->buffer, result->memory, 0);
    if (bind_result != VK_SUCCESS) {
        if (error) {
            *error = "vkBindBufferMemory failed for external buffer (VkResult " +
                     std::to_string(static_cast<int>(bind_result)) + ")";
        }
        return false;
    }
    return true;
}

void DestroyExternal(vk::Device& device, BufferResource& resource) {
    if (resource.buffer != VK_NULL_HANDLE) {
        device.fn().vkDestroyBuffer(device.handle(), resource.buffer, nullptr);
        resource.buffer = VK_NULL_HANDLE;
    }
    if (resource.memory != VK_NULL_HANDLE) {
        device.fn().vkFreeMemory(device.handle(), resource.memory, nullptr);
        resource.memory = VK_NULL_HANDLE;
    }
}

bool LoadWin32Functions(vk::Device& device, Win32Functions* functions, std::string* error) {
    if (!device.fn().vkGetDeviceProcAddr) {
        if (error) *error = "vkGetDeviceProcAddr is not available";
        return false;
    }
    functions->get_handle = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
        device.fn().vkGetDeviceProcAddr(device.handle(), "vkGetMemoryWin32HandleKHR"));
    functions->get_handle_properties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
        device.fn().vkGetDeviceProcAddr(device.handle(), "vkGetMemoryWin32HandlePropertiesKHR"));
    if (!functions->get_handle || !functions->get_handle_properties) {
        if (error) *error = "Win32 external-memory entry points are not available";
        return false;
    }
    return true;
}

bool ContentMatches(const void* data, const std::vector<uint8_t>& pattern) {
    return data && std::memcmp(data, pattern.data(), pattern.size()) == 0;
}

double MegabytesPerSecond(uint64_t bytes, double ms) {
    if (ms <= 0.0) return 0.0;
    return static_cast<double>(bytes) / (ms / 1000.0) / (1024.0 * 1024.0);
}

} // namespace

BridgeTransferResult RunBridgeTransferProbe(vk::Loader& loader, vk::Instance& instance,
                                            const std::vector<gpu::GpuInfo>& gpus,
                                            const std::vector<uint32_t>& gpu_indices, uint32_t iterations) {
    (void)instance;
    BridgeTransferResult result;
    result.bytes = kTransferBytes;
    if (iterations == 0) iterations = 1;

    std::vector<gpu::GpuInfo> selected;
    if (gpu_indices.empty()) {
        for (const auto& gpu : gpus) {
            if (gpu.usable_for_benchmark() && gpu.supports_external_memory_win32) selected.push_back(gpu);
        }
        SortGpusForBenchmark(selected);
        if (selected.size() > 2) selected.resize(2);
    } else {
        for (const uint32_t index : gpu_indices) {
            const auto it = std::find_if(gpus.begin(), gpus.end(),
                                         [&](const gpu::GpuInfo& gpu) { return gpu.index == index; });
            if (it == gpus.end()) {
                result.error = "requested GPU index " + std::to_string(index) + " was not enumerated";
                return result;
            }
            if (!it->usable_for_benchmark() || !it->supports_external_memory_win32) {
                result.error = "requested GPU " + std::to_string(index) + " does not support external memory";
                return result;
            }
            selected.push_back(*it);
        }
    }
    if (selected.size() != 2) {
        result.error = "Bridge transfer requires exactly two usable external-memory GPUs";
        return result;
    }

    result.attempted = true;
    result.source_index = selected[0].index;
    result.destination_index = selected[1].index;
    result.source_name = selected[0].name;
    result.destination_name = selected[1].name;

    std::string error;
    auto source = vk::Device::Create(loader, selected[0], false, &error, true);
    if (!source) {
        result.error = "source device creation failed: " + error;
        return result;
    }
    std::unique_ptr<vk::Device> destination_owner;
    vk::Device* destination = nullptr;
    if (selected[1].index == selected[0].index) {
        // Same physical GPU: use one logical device for both sides. This is a
        // control for the handle path, not a cross-device transfer.
        destination = source.get();
    } else {
        destination_owner = vk::Device::Create(loader, selected[1], false, &error, true);
        if (!destination_owner) {
            result.error = "destination device creation failed: " + error;
            return result;
        }
        destination = destination_owner.get();
    }

    Win32Functions source_win32;
    Win32Functions destination_win32;
    if (!LoadWin32Functions(*source, &source_win32, &error)) {
        result.error = "source: " + error;
        return result;
    }
    if (!LoadWin32Functions(*destination, &destination_win32, &error)) {
        result.error = "destination: " + error;
        return result;
    }

    BufferResource source_external;
    BufferResource destination_external;
    vk::BufferAllocation source_staging;
    vk::BufferAllocation destination_staging;
    HANDLE handle = nullptr;

    const auto cleanup = [&] {
        if (handle) CloseHandle(handle);
        if (destination_external.buffer != VK_NULL_HANDLE) DestroyExternal(*destination, destination_external);
        if (source_external.buffer != VK_NULL_HANDLE) DestroyExternal(*source, source_external);
        if (destination_staging.buffer != VK_NULL_HANDLE) destination->DestroyBuffer(destination_staging);
        if (source_staging.buffer != VK_NULL_HANDLE) source->DestroyBuffer(source_staging);
        source->WaitIdle();
        destination->WaitIdle();
    };

    source_staging = source->CreateBuffer(kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                          &error, true);
    if (source_staging.buffer == VK_NULL_HANDLE) {
        result.error = "source staging buffer: " + error;
        cleanup();
        return result;
    }
    destination_staging = destination->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    if (destination_staging.buffer == VK_NULL_HANDLE) {
        result.error = "destination staging buffer: " + error;
        cleanup();
        return result;
    }

    const std::vector<uint8_t> pattern = MakePattern(kTransferBytes);
    std::memcpy(source_staging.mapped, pattern.data(), pattern.size());
    if (!CreateExternalBuffer(*source, kTransferBytes, false, nullptr, 0, &source_external, &error)) {
        result.error = "source external buffer: " + error;
        cleanup();
        return result;
    }
    if (!CopyBuffer(*source, source_staging.buffer, source_external.buffer, kTransferBytes, &error)) {
        result.error = "source upload: " + error;
        cleanup();
        return result;
    }

    VkMemoryGetWin32HandleInfoKHR get_handle{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
    get_handle.memory = source_external.memory;
    get_handle.handleType = kHandleType;
    const VkResult export_result = source_win32.get_handle(source->handle(), &get_handle, &handle);
    if (export_result != VK_SUCCESS || handle == nullptr) {
        result.error = "vkGetMemoryWin32HandleKHR failed (VkResult " +
                       std::to_string(static_cast<int>(export_result)) + ")";
    } else {
        result.handle_exported = true;
        DWORD handle_flags = 0;
        result.handle_valid = GetHandleInformation(handle, &handle_flags) != 0;
    }

    if (result.handle_exported) {
        VkMemoryWin32HandlePropertiesKHR source_properties{
            VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        const VkResult source_properties_result = source_win32.get_handle_properties(
            source->handle(), kHandleType, handle, &source_properties);

        VkMemoryWin32HandlePropertiesKHR handle_properties{
            VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        const VkResult properties_result = destination_win32.get_handle_properties(
            destination->handle(), kHandleType, handle, &handle_properties);
        if (properties_result != VK_SUCCESS) {
            result.error = "vkGetMemoryWin32HandlePropertiesKHR failed (VkResult " +
                           std::to_string(static_cast<int>(properties_result)) + ")";
            if (source_properties_result != VK_SUCCESS) {
                result.error += "; source properties also failed (VkResult " +
                                std::to_string(static_cast<int>(source_properties_result)) + ")";
            }
        } else if (CreateExternalBuffer(*destination, kTransferBytes, true, handle,
                                        handle_properties.memoryTypeBits, &destination_external, &error)) {
            result.handle_imported = true;
            if (!CopyBuffer(*destination, destination_external.buffer, destination_staging.buffer, kTransferBytes,
                            &error)) {
                result.error = "destination import copy: " + error;
            } else {
                result.content_match = ContentMatches(destination_staging.mapped, pattern);
            }
        } else {
            result.error = "destination external buffer: " + error;
        }
    }

    if (result.content_match) {
        std::vector<double> times;
        times.reserve(iterations);
        for (uint32_t i = 0; i < iterations; ++i) {
            const double start = NowMs();
            if (!CopyBuffer(*source, source_staging.buffer, source_external.buffer, kTransferBytes, &error) ||
                !CopyBuffer(*destination, destination_external.buffer, destination_staging.buffer, kTransferBytes,
                            &error)) {
                result.error = "external transfer iteration failed: " + error;
                break;
            }
            times.push_back(NowMs() - start);
        }
        if (!times.empty()) {
            result.external_median_ms = Median(times);
            result.external_mbps = MegabytesPerSecond(kTransferBytes, result.external_median_ms);
            result.content_match = ContentMatches(destination_staging.mapped, pattern);
        }
    }
    // CPU-staged baseline: read the source external buffer back to host memory,
    // copy it, then write the destination host-visible staging buffer.
    std::vector<uint8_t> host(kTransferBytes);
    std::vector<double> cpu_times;
    cpu_times.reserve(iterations);
    for (uint32_t i = 0; i < iterations; ++i) {
        const double start = NowMs();
        if (!CopyBuffer(*source, source_external.buffer, source_staging.buffer, kTransferBytes, &error)) {
            result.error = "CPU baseline source readback failed: " + error;
            break;
        }
        std::memcpy(host.data(), source_staging.mapped, host.size());
        std::memcpy(destination_staging.mapped, host.data(), host.size());
        cpu_times.push_back(NowMs() - start);
    }
    if (!cpu_times.empty()) {
        result.fallback_used = true;
        result.fallback_valid = ContentMatches(destination_staging.mapped, pattern);
        result.cpu_median_ms = Median(cpu_times);
        result.cpu_mbps = MegabytesPerSecond(kTransferBytes, result.cpu_median_ms);
    }

    result.success = result.handle_exported && result.handle_imported && result.content_match &&
                     result.error.empty();
    cleanup();
    return result;
}

json::Value BridgeTransferToJson(const BridgeTransferResult& result, const std::string& build,
                                 const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_bridge_transfer");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("attempted", result.attempted);
    root.Set("success", result.success);
    root.Set("source_index", result.source_index);
    root.Set("source_name", result.source_name);
    root.Set("destination_index", result.destination_index);
    root.Set("destination_name", result.destination_name);
    root.Set("bytes", static_cast<double>(result.bytes));
    root.Set("handle_exported", result.handle_exported);
    root.Set("handle_valid", result.handle_valid);
    root.Set("handle_imported", result.handle_imported);
    root.Set("content_match", result.content_match);
    root.Set("external_median_ms", result.external_median_ms);
    root.Set("external_mbps", result.external_mbps);
    root.Set("cpu_staged_median_ms", result.cpu_median_ms);
    root.Set("cpu_staged_mbps", result.cpu_mbps);
    root.Set("fallback_used", result.fallback_used);
    root.Set("fallback_valid", result.fallback_valid);
    root.Set("fallback", result.fallback);
    root.Set("error", result.error);
    root.Set("note",
             "External path exports a Win32 NT handle from the source and imports it on the destination, then "
             "reads the imported buffer back. CPU-staged path reads to host, copies, and writes to destination "
             "host-visible memory. This is a probe, not a production transfer path.");
    return root;
}

} // namespace vultra::bench
