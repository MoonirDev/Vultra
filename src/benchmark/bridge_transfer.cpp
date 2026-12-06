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
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type_index = UINT32_MAX;
};

struct Win32Functions {
    PFN_vkGetMemoryWin32HandleKHR get_handle = nullptr;
};

struct HandleGuard {
    HANDLE& handle;
    ~HandleGuard() {
        if (handle) CloseHandle(handle);
    }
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
                          VkDeviceSize import_size, uint32_t import_memory_type, BufferResource* result,
                          std::string* error) {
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

    uint32_t memory_type = UINT32_MAX;
    VkDeviceSize allocation_size = requirements.size;
    if (import) {
        if (import_size < requirements.size) {
            if (error) *error = "source allocation is smaller than destination requirements";
            return false;
        }
        if (import_memory_type == UINT32_MAX ||
            (requirements.memoryTypeBits & (1u << import_memory_type)) == 0) {
            if (error) *error = "source memory type is not compatible with destination buffer";
            return false;
        }
        memory_type = import_memory_type;
        allocation_size = import_size;
    } else {
        memory_type = device.FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memory_type == UINT32_MAX) memory_type = device.FindMemoryType(requirements.memoryTypeBits, 0);
        if (memory_type == UINT32_MAX) {
            if (error) *error = "no compatible memory type for exported buffer";
            return false;
        }
    }

    VkExportMemoryAllocateInfo export_info{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    export_info.handleTypes = kHandleType;

    VkImportMemoryWin32HandleInfoKHR import_info{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import_info.handleType = kHandleType;
    import_info.handle = import_handle;

    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = allocation_size;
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
    result->allocation_size = allocation_size;
    result->memory_type_index = memory_type;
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
    if (!functions->get_handle) {
        if (error) *error = "vkGetMemoryWin32HandleKHR is not available";
        return false;
    }
    return true;
}

bool ContentMatches(const void* data, const std::vector<uint8_t>& pattern) {
    return data && std::memcmp(data, pattern.data(), pattern.size()) == 0;
}

double MebibytesPerSecond(uint64_t bytes, double ms) {
    if (ms <= 0.0) return 0.0;
    return static_cast<double>(bytes) / (ms / 1000.0) / (1024.0 * 1024.0);
}

} // namespace

BridgeTransferResult RunBridgeTransferProbe(vk::Loader& loader, vk::Instance& instance,
                                            const std::vector<gpu::GpuInfo>& gpus,
                                            const std::vector<uint32_t>& gpu_indices, uint32_t iterations) {
    BridgeTransferResult result;
    result.bytes = kTransferBytes;
    result.iterations = iterations == 0 ? 1 : iterations;
    result.validation_enabled = instance.validation_enabled();
    result.pair_kind = "same-physical-device";

    std::vector<gpu::GpuInfo> selected;
    if (gpu_indices.empty()) {
        for (const auto& gpu : gpus) {
            if (gpu.usable_for_benchmark() && gpu.supports_external_memory_win32) {
                selected = {gpu, gpu};
                break;
            }
        }
    } else if (gpu_indices.size() == 2 && gpu_indices[0] == gpu_indices[1]) {
        const auto it = std::find_if(gpus.begin(), gpus.end(),
                                     [&](const gpu::GpuInfo& gpu) { return gpu.index == gpu_indices[0]; });
        if (it != gpus.end() && it->usable_for_benchmark() && it->supports_external_memory_win32) {
            selected = {*it, *it};
        }
    }
    if (selected.size() != 2) {
        result.outcome = "unsupported";
        result.error =
            "OPAQUE_WIN32 import requires the same physical GPU; use --bridge-same-device --gpus <index>";
        return result;
    }

    result.attempted = true;
    result.source_index = selected[0].index;
    result.destination_index = selected[1].index;
    result.source_name = selected[0].name;
    result.destination_name = selected[1].name;
    result.source_uuid = selected[0].UuidString();
    result.destination_uuid = selected[1].UuidString();
    result.source_driver = selected[0].DriverVersionString();
    result.destination_driver = selected[1].DriverVersionString();

    std::string error;
    auto source = vk::Device::Create(loader, selected[0], false, &error, true);
    if (!source) {
        result.outcome = "setup-failed";
        result.error = "source device creation failed: " + error;
        return result;
    }
    auto destination = vk::Device::Create(loader, selected[1], false, &error, true);
    if (!destination) {
        result.outcome = "setup-failed";
        result.error = "destination device creation failed: " + error;
        return result;
    }

    Win32Functions source_win32;
    if (!LoadWin32Functions(*source, &source_win32, &error)) {
        result.outcome = "setup-failed";
        result.error = "source: " + error;
        return result;
    }

    BufferResource source_external;
    BufferResource destination_external;
    vk::BufferAllocation source_staging;
    vk::BufferAllocation destination_staging;
    HANDLE handle = nullptr;
    HandleGuard handle_guard{handle};

    const auto cleanup = [&] {
        if (destination_external.buffer != VK_NULL_HANDLE) DestroyExternal(*destination, destination_external);
        if (source_external.buffer != VK_NULL_HANDLE) DestroyExternal(*source, source_external);
        if (destination_staging.buffer != VK_NULL_HANDLE) destination->DestroyBuffer(destination_staging);
        if (source_staging.buffer != VK_NULL_HANDLE) source->DestroyBuffer(source_staging);
        source->WaitIdle();
        destination->WaitIdle();
    };

    source_staging = source->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    if (source_staging.buffer == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = "source staging buffer: " + error;
        cleanup();
        return result;
    }
    destination_staging = destination->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    if (destination_staging.buffer == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = "destination staging buffer: " + error;
        cleanup();
        return result;
    }

    const std::vector<uint8_t> pattern = MakePattern(kTransferBytes);
    std::memcpy(source_staging.mapped, pattern.data(), pattern.size());
    if (!CreateExternalBuffer(*source, kTransferBytes, false, nullptr, 0, UINT32_MAX, &source_external, &error)) {
        result.outcome = "setup-failed";
        result.error = "source external buffer: " + error;
        cleanup();
        return result;
    }
    if (!CopyBuffer(*source, source_staging.buffer, source_external.buffer, kTransferBytes, &error)) {
        result.outcome = "setup-failed";
        result.error = "source upload: " + error;
        cleanup();
        return result;
    }
    result.setup_complete = true;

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
        if (!result.handle_valid) {
            result.error = "exported Win32 handle is not valid";
        }
    }

    if (result.handle_valid) {
        if (CreateExternalBuffer(*destination, kTransferBytes, true, handle, source_external.allocation_size,
                                 source_external.memory_type_index, &destination_external, &error)) {
            result.handle_imported = true;
            result.import_memory_type = destination_external.memory_type_index;
            result.import_allocation_size = destination_external.allocation_size;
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

    const bool external_ready = result.handle_exported && result.handle_valid && result.handle_imported &&
                                result.content_match && result.error.empty();
    result.success = external_ready;

    if (external_ready) {
        std::vector<double> times;
        times.reserve(result.iterations);
        for (uint32_t i = 0; i < result.iterations; ++i) {
            const double start = NowMs();
            if (!CopyBuffer(*source, source_staging.buffer, source_external.buffer, kTransferBytes, &error) ||
                !CopyBuffer(*destination, destination_external.buffer, destination_staging.buffer, kTransferBytes,
                            &error)) {
                result.error = "external transfer iteration failed: " + error;
                result.success = false;
                break;
            }
            times.push_back(NowMs() - start);
        }
        if (times.size() == result.iterations) {
            result.external_median_ms = Median(times);
            result.external_mib_per_s = MebibytesPerSecond(kTransferBytes, result.external_median_ms);
            result.content_match = ContentMatches(destination_staging.mapped, pattern);
            result.success = result.content_match;
        }
    }

    // CPU-staged baseline: source readback to host, host copy, destination
    // host-visible write. It is measured even when the external path succeeds.
    std::vector<uint8_t> host(kTransferBytes);
    std::vector<double> cpu_times;
    cpu_times.reserve(result.iterations);
    bool baseline_ok = true;
    for (uint32_t i = 0; i < result.iterations; ++i) {
        const double start = NowMs();
        if (!CopyBuffer(*source, source_external.buffer, source_staging.buffer, kTransferBytes, &error)) {
            result.fallback_error = "CPU baseline source readback failed: " + error;
            baseline_ok = false;
            break;
        }
        std::memcpy(host.data(), source_staging.mapped, host.size());
        std::memcpy(destination_staging.mapped, host.data(), host.size());
        cpu_times.push_back(NowMs() - start);
    }
    if (!cpu_times.empty()) {
        result.cpu_baseline_measured = true;
        result.cpu_median_ms = Median(cpu_times);
        result.cpu_mib_per_s = MebibytesPerSecond(kTransferBytes, result.cpu_median_ms);
    }
    result.fallback_valid = baseline_ok && cpu_times.size() == result.iterations &&
                            ContentMatches(destination_staging.mapped, pattern);
    result.fallback_used = !result.success && result.cpu_baseline_measured;

    if (!result.setup_complete) {
        result.outcome = "setup-failed";
    } else if (result.success) {
        result.outcome = "external-validated";
    } else if (result.fallback_valid) {
        result.outcome = "fallback-only";
    } else {
        result.outcome = "failed";
    }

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
    root.Set("setup_complete", result.setup_complete);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("source_index", result.source_index);
    root.Set("source_name", result.source_name);
    root.Set("source_uuid", result.source_uuid);
    root.Set("source_driver", result.source_driver);
    root.Set("destination_index", result.destination_index);
    root.Set("destination_name", result.destination_name);
    root.Set("destination_uuid", result.destination_uuid);
    root.Set("destination_driver", result.destination_driver);
    root.Set("iterations", result.iterations);
    root.Set("bytes", static_cast<double>(result.bytes));
    root.Set("handle_type", result.handle_type);
    root.Set("pair_kind", result.pair_kind);
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("handle_exported", result.handle_exported);
    root.Set("handle_valid", result.handle_valid);
    root.Set("handle_imported", result.handle_imported);
    root.Set("content_match", result.content_match);
    root.Set("import_memory_type", result.import_memory_type);
    root.Set("import_allocation_size", static_cast<double>(result.import_allocation_size));
    root.Set("external_median_ms", result.external_median_ms);
    root.Set("external_mib_per_s", result.external_mib_per_s);
    root.Set("cpu_staged_median_ms", result.cpu_median_ms);
    root.Set("cpu_staged_mib_per_s", result.cpu_mib_per_s);
    root.Set("cpu_baseline_measured", result.cpu_baseline_measured);
    root.Set("fallback_used", result.fallback_used);
    root.Set("fallback_valid", result.fallback_valid);
    root.Set("error", result.error);
    root.Set("fallback_error", result.fallback_error);
    root.Set("note",
             "OPAQUE_WIN32 handles are same-physical-device only. The external path exports and re-imports "
             "on two logical devices from the same GPU; the CPU path reads to host, copies, and writes to "
             "destination host-visible memory. This is a probe, not a production transfer path.");
    return root;
}

} // namespace vultra::bench
