#include "vultra/benchmark/host_memory_bridge.hpp"

#include "benchmark/common.hpp"
#include "vultra/benchmark/report.hpp"
#include "vultra/vulkan/device.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

namespace vultra::bench {
namespace {

constexpr VkDeviceSize kTransferBytes = 4ull * 1024ull * 1024ull;

struct HostAllocation {
    void* base = nullptr;
    void* aligned = nullptr;
    VkDeviceSize size = 0;

    ~HostAllocation() {
        if (base) VirtualFree(base, 0, MEM_RELEASE);
    }
};

struct SharedBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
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

bool FillBuffer(vk::Device& device, VkBuffer buffer, VkDeviceSize size, uint32_t value, std::string* error) {
    VkCommandBuffer command = device.AllocateCommandBuffer(error);
    if (command == VK_NULL_HANDLE) return false;

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (device.fn().vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) {
        if (error) *error = "vkBeginCommandBuffer failed";
        device.FreeCommandBuffer(command);
        return false;
    }
    device.fn().vkCmdFillBuffer(command, buffer, 0, size, value);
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

bool ContentMatches(const void* data, const std::vector<uint8_t>& pattern) {
    return data && std::memcmp(data, pattern.data(), pattern.size()) == 0;
}

bool SamePhysicalDevice(const gpu::GpuInfo& left, const gpu::GpuInfo& right) {
    if (left.physical_device == right.physical_device) return true;
    if (left.has_device_uuid && right.has_device_uuid && left.device_uuid == right.device_uuid) return true;
    if (left.has_device_luid && right.has_device_luid && left.device_luid == right.device_luid) return true;
    return false;
}

uint64_t AlignUp(uint64_t value, uint64_t alignment) {
    if (alignment == 0) return value;
    return ((value + alignment - 1) / alignment) * alignment;
}

double MebibytesPerSecond(uint64_t bytes, double ms) {
    if (ms <= 0.0) return 0.0;
    return static_cast<double>(bytes) / (ms / 1000.0) / (1024.0 * 1024.0);
}

bool AllocateHostMemory(VkDeviceSize bytes, VkDeviceSize alignment, HostAllocation* allocation,
                        std::string* error) {
    if (!allocation) return false;
    alignment = std::max<VkDeviceSize>(alignment, 1);
    const VkDeviceSize size = AlignUp(bytes, alignment);
    const VkDeviceSize total = size + alignment;
    if (total < size) {
        if (error) *error = "host allocation size overflow";
        return false;
    }
    void* base = VirtualAlloc(nullptr, static_cast<SIZE_T>(total), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!base) {
        if (error) *error = "VirtualAlloc failed for shared host memory";
        return false;
    }
    const uintptr_t raw = reinterpret_cast<uintptr_t>(base);
    const uintptr_t aligned = ((raw + alignment - 1) / alignment) * alignment;
    allocation->base = base;
    allocation->aligned = reinterpret_cast<void*>(aligned);
    allocation->size = size;
    return true;
}

bool QueryHostAlignment(vk::Instance& instance, const gpu::GpuInfo& gpu, VkDeviceSize* alignment,
                        std::string* error) {
    if (!alignment) return false;
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT host_properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &host_properties;
    instance.loader().functions().vkGetPhysicalDeviceProperties2(gpu.physical_device, &properties);
    *alignment = host_properties.minImportedHostPointerAlignment;
    if (*alignment == 0) {
        if (error) *error = "VK_EXT_external_memory_host reported a zero alignment";
        return false;
    }
    return true;
}

bool QueryImportable(vk::Instance& instance, const gpu::GpuInfo& gpu, std::string* error) {
    VkPhysicalDeviceExternalBufferInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO};
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    VkExternalBufferProperties properties{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    instance.loader().functions().vkGetPhysicalDeviceExternalBufferProperties(gpu.physical_device, &info, &properties);
    if ((properties.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
        if (error) *error = "host-allocation buffers are not importable for transfer usage on " + gpu.name;
        return false;
    }
    return true;
}

bool ChooseMemoryType(vk::Device& device, void* host_pointer, uint32_t buffer_type_bits,
                      uint32_t* memory_type, std::string* error) {
    if (!device.fn().vkGetMemoryHostPointerPropertiesEXT) {
        if (error) *error = "vkGetMemoryHostPointerPropertiesEXT is not loaded";
        return false;
    }
    VkMemoryHostPointerPropertiesEXT host_properties{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    const VkResult result = device.fn().vkGetMemoryHostPointerPropertiesEXT(
        device.handle(), VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, host_pointer, &host_properties);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkGetMemoryHostPointerPropertiesEXT failed (VkResult " +
                            std::to_string(static_cast<int>(result)) + ")";
        return false;
    }
    const uint32_t compatible = host_properties.memoryTypeBits & buffer_type_bits;
    const uint32_t selected = device.FindMemoryType(compatible, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (selected == UINT32_MAX) {
        if (error) *error = "no host-visible coherent memory type is compatible with the imported host pointer";
        return false;
    }
    *memory_type = selected;
    return true;
}

bool CreateExternalBuffer(vk::Device& device, VkDeviceSize size, SharedBuffer* shared, std::string* error) {
    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;

    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.pNext = &external;
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult result = device.fn().vkCreateBuffer(device.handle(), &info, nullptr, &shared->buffer);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkCreateBuffer (external host buffer) failed (VkResult " +
                            std::to_string(static_cast<int>(result)) + ")";
        return false;
    }
    return true;
}

void DestroySharedBuffer(vk::Device& device, SharedBuffer& shared) {
    if (shared.buffer != VK_NULL_HANDLE) {
        device.fn().vkDestroyBuffer(device.handle(), shared.buffer, nullptr);
        shared.buffer = VK_NULL_HANDLE;
    }
    if (shared.memory != VK_NULL_HANDLE) {
        device.fn().vkFreeMemory(device.handle(), shared.memory, nullptr);
        shared.memory = VK_NULL_HANDLE;
    }
    shared.allocation_size = 0;
}

bool ImportSharedBuffer(vk::Device& device, void* host_pointer, VkDeviceSize allocation_size,
                        uint32_t memory_type, SharedBuffer* shared, std::string* error) {
    VkMemoryRequirements requirements{};
    device.fn().vkGetBufferMemoryRequirements(device.handle(), shared->buffer, &requirements);
    if (requirements.size > allocation_size) {
        if (error) *error = "imported host allocation is smaller than the buffer requirements";
        return false;
    }
    if ((requirements.memoryTypeBits & (1u << memory_type)) == 0) {
        if (error) *error = "chosen memory type is not compatible with the external buffer";
        return false;
    }

    VkImportMemoryHostPointerInfoEXT import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    import.pHostPointer = host_pointer;

    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.pNext = &import;
    allocation.allocationSize = allocation_size;
    allocation.memoryTypeIndex = memory_type;
    const VkResult result = device.fn().vkAllocateMemory(device.handle(), &allocation, nullptr, &shared->memory);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkAllocateMemory (import host pointer) failed (VkResult " +
                            std::to_string(static_cast<int>(result)) + ")";
        return false;
    }
    const VkResult bind = device.fn().vkBindBufferMemory(device.handle(), shared->buffer, shared->memory, 0);
    if (bind != VK_SUCCESS) {
        if (error) *error = "vkBindBufferMemory (import host pointer) failed (VkResult " +
                            std::to_string(static_cast<int>(bind)) + ")";
        DestroySharedBuffer(device, *shared);
        return false;
    }
    shared->allocation_size = allocation_size;
    shared->memory_type = memory_type;
    return true;
}

} // namespace

HostMemoryBridgeResult RunHostMemoryBridge(vk::Loader& loader, vk::Instance& instance,
                                           const std::vector<gpu::GpuInfo>& gpus,
                                           const std::vector<uint32_t>& gpu_indices, uint32_t iterations) {
    HostMemoryBridgeResult result;
    result.bytes = kTransferBytes;
    result.iterations = iterations == 0 ? 1 : iterations;
    result.validation_enabled = instance.validation_enabled();

    std::vector<gpu::GpuInfo> selected;
    if (gpu_indices.empty()) {
        for (const auto& gpu : gpus) {
            if (gpu.usable_for_benchmark()) selected.push_back(gpu);
        }
        SortGpusForBenchmark(selected);
        if (selected.size() > 2) selected.resize(2);
    } else {
        for (const uint32_t index : gpu_indices) {
            const auto it = std::find_if(gpus.begin(), gpus.end(),
                                         [&](const gpu::GpuInfo& gpu) { return gpu.index == index; });
            if (it == gpus.end() || !it->usable_for_benchmark()) {
                result.outcome = "unsupported";
                result.error = "requested GPU index " + std::to_string(index) + " is not usable";
                return result;
            }
            selected.push_back(*it);
        }
    }
    if (selected.size() != 2 || selected[0].index == selected[1].index ||
        SamePhysicalDevice(selected[0], selected[1])) {
        result.outcome = "unsupported";
        result.error = "shared host memory requires two distinct usable GPUs";
        return result;
    }

    result.source_index = selected[0].index;
    result.destination_index = selected[1].index;
    result.source_name = selected[0].name;
    result.destination_name = selected[1].name;
    result.source_uuid = selected[0].UuidString();
    result.destination_uuid = selected[1].UuidString();
    result.source_driver = selected[0].DriverVersionString();
    result.destination_driver = selected[1].DriverVersionString();

    for (const auto& gpu : selected) {
        if (!gpu.SupportsExtension(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)) {
            result.outcome = "unsupported";
            result.error = gpu.name + " does not expose VK_EXT_external_memory_host";
            return result;
        }
    }
    std::string error;
    if (!QueryImportable(instance, selected[0], &error) || !QueryImportable(instance, selected[1], &error)) {
        result.outcome = "unsupported";
        result.error = error;
        return result;
    }

    VkDeviceSize source_alignment = 0;
    VkDeviceSize destination_alignment = 0;
    if (!QueryHostAlignment(instance, selected[0], &source_alignment, &error) ||
        !QueryHostAlignment(instance, selected[1], &destination_alignment, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.host_alignment = std::max(source_alignment, destination_alignment);
    result.attempted = true;

    auto source = vk::Device::Create(loader, selected[0], false, &error, false, true);
    if (!source) {
        result.outcome = "setup-failed";
        result.error = "source device creation failed: " + error;
        return result;
    }
    auto destination = vk::Device::Create(loader, selected[1], false, &error, false, true);
    if (!destination) {
        result.outcome = "setup-failed";
        result.error = "destination device creation failed: " + error;
        return result;
    }

    if (!source->fn().vkGetMemoryHostPointerPropertiesEXT ||
        !destination->fn().vkGetMemoryHostPointerPropertiesEXT) {
        result.outcome = "unsupported";
        result.error = "vkGetMemoryHostPointerPropertiesEXT is not available";
        return result;
    }

    SharedBuffer source_shared;
    SharedBuffer destination_shared;
    vk::BufferAllocation source_buffer;
    vk::BufferAllocation destination_buffer;
    vk::BufferAllocation source_staging;
    vk::BufferAllocation destination_staging;
    HostAllocation host;

    const auto cleanup = [&] {
        source->WaitIdle();
        destination->WaitIdle();
        DestroySharedBuffer(*source, source_shared);
        DestroySharedBuffer(*destination, destination_shared);
        if (destination_staging.buffer != VK_NULL_HANDLE) destination->DestroyBuffer(destination_staging);
        if (source_staging.buffer != VK_NULL_HANDLE) source->DestroyBuffer(source_staging);
        if (destination_buffer.buffer != VK_NULL_HANDLE) destination->DestroyBuffer(destination_buffer);
        if (source_buffer.buffer != VK_NULL_HANDLE) source->DestroyBuffer(source_buffer);
    };

    if (!CreateExternalBuffer(*source, kTransferBytes, &source_shared, &error) ||
        !CreateExternalBuffer(*destination, kTransferBytes, &destination_shared, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        return result;
    }

    VkMemoryRequirements source_requirements{};
    VkMemoryRequirements destination_requirements{};
    source->fn().vkGetBufferMemoryRequirements(source->handle(), source_shared.buffer, &source_requirements);
    destination->fn().vkGetBufferMemoryRequirements(destination->handle(), destination_shared.buffer,
                                                     &destination_requirements);
    const VkDeviceSize allocation_size =
        AlignUp(std::max({kTransferBytes, source_requirements.size, destination_requirements.size}),
                result.host_alignment);
    if (!AllocateHostMemory(allocation_size, result.host_alignment, &host, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        return result;
    }

    uint32_t source_memory_type = UINT32_MAX;
    if (!ChooseMemoryType(*source, host.aligned, source_requirements.memoryTypeBits, &source_memory_type, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        return result;
    }
    result.source_memory_type = source_memory_type;
    if (!ImportSharedBuffer(*source, host.aligned, allocation_size, source_memory_type, &source_shared, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        return result;
    }

    // Query the destination after the source import: host-pointer properties
    // may change once the allocation has been imported.
    uint32_t destination_memory_type = UINT32_MAX;
    if (!ChooseMemoryType(*destination, host.aligned, destination_requirements.memoryTypeBits,
                          &destination_memory_type, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        return result;
    }
    result.destination_memory_type = destination_memory_type;
    if (!ImportSharedBuffer(*destination, host.aligned, allocation_size, destination_memory_type,
                            &destination_shared, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        return result;
    }

    source_buffer = source->CreateBuffer(kTransferBytes,
                                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
    destination_buffer = destination->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
    source_staging = source->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    destination_staging = destination->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);

    if (source_buffer.buffer == VK_NULL_HANDLE || destination_buffer.buffer == VK_NULL_HANDLE ||
        source_staging.buffer == VK_NULL_HANDLE || destination_staging.buffer == VK_NULL_HANDLE ||
        source_staging.mapped == nullptr || destination_staging.mapped == nullptr) {
        result.outcome = "setup-failed";
        result.error = "buffer allocation failed: " + error;
        cleanup();
        return result;
    }

    const std::vector<uint8_t> pattern = MakePattern(kTransferBytes);
    std::memcpy(source_staging.mapped, pattern.data(), pattern.size());
    if (!CopyBuffer(*source, source_staging.buffer, source_buffer.buffer, kTransferBytes, &error)) {
        result.outcome = "setup-failed";
        result.error = "source upload failed: " + error;
        cleanup();
        return result;
    }
    result.setup_complete = true;

    std::vector<double> write_times;
    std::vector<double> read_times;
    std::vector<double> total_times;
    write_times.reserve(result.iterations);
    read_times.reserve(result.iterations);
    total_times.reserve(result.iterations);

    auto transfer_once = [&](double* write_ms, double* read_ms, double* total_ms) -> bool {
        const double start = NowMs();
        if (!CopyBuffer(*source, source_buffer.buffer, source_shared.buffer, kTransferBytes, &error)) {
            result.error = "source write to shared host memory failed: " + error;
            return false;
        }
        const double write_end = NowMs();
        if (!CopyBuffer(*destination, destination_shared.buffer, destination_buffer.buffer, kTransferBytes, &error)) {
            result.error = "destination read from shared host memory failed: " + error;
            return false;
        }
        const double end = NowMs();
        *write_ms = write_end - start;
        *read_ms = end - write_end;
        *total_ms = end - start;
        return true;
    };

    result.warmup_iterations = 1;
    double warm_write = 0.0;
    double warm_read = 0.0;
    double warm_total = 0.0;
    if (!transfer_once(&warm_write, &warm_read, &warm_total)) {
        result.outcome = "failed";
        cleanup();
        return result;
    }

    // Poison both ends after warm-up. A measured copy that silently does
    // nothing must not pass by leaving the warm-up pattern in place.
    std::memset(host.aligned, 0xA5, static_cast<size_t>(kTransferBytes));
    if (!FillBuffer(*destination, destination_buffer.buffer, kTransferBytes, 0xA5A5A5A5u, &error)) {
        result.outcome = "failed";
        cleanup();
        return result;
    }

    bool ok = true;
    for (uint32_t i = 0; i < result.iterations; ++i) {
        double write_ms = 0.0;
        double read_ms = 0.0;
        double total_ms = 0.0;
        if (!transfer_once(&write_ms, &read_ms, &total_ms)) {
            ok = false;
            break;
        }
        write_times.push_back(write_ms);
        read_times.push_back(read_ms);
        total_times.push_back(total_ms);
    }

    result.completed_iterations = static_cast<uint32_t>(total_times.size());
    if (ok && total_times.size() == result.iterations) {
        result.host_content_match = ContentMatches(host.aligned, pattern);
        if (!CopyBuffer(*destination, destination_buffer.buffer, destination_staging.buffer, kTransferBytes,
                        &error)) {
            result.error = "verification readback failed: " + error;
            ok = false;
        } else {
            result.destination_content_match = ContentMatches(destination_staging.mapped, pattern);
        }
        result.content_match = result.host_content_match && result.destination_content_match;
        if (!result.content_match) {
            result.error = "shared host memory or destination content does not match the source pattern";
            ok = false;
        }
    }

    if (!write_times.empty()) {
        result.write_median_ms = Median(write_times);
        result.read_median_ms = Median(read_times);
        result.total_median_ms = Median(total_times);
        result.write_mib_per_s = MebibytesPerSecond(kTransferBytes, result.write_median_ms);
        result.read_mib_per_s = MebibytesPerSecond(kTransferBytes, result.read_median_ms);
        result.mib_per_s = MebibytesPerSecond(kTransferBytes, result.total_median_ms);
    }
    result.success = ok && result.content_match;
    result.outcome = result.success ? "shared-host-memory-validated" : "failed";
    cleanup();
    return result;
}

json::Value HostMemoryBridgeToJson(const HostMemoryBridgeResult& result, const std::string& build,
                                   const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_bridge_host_memory");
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
    root.Set("mechanism", result.attempted ? "shared-host-memory" : "none");
    root.Set("pair_kind", result.attempted ? "cross-physical-device" : "none");
    root.Set("handle_type", result.attempted ? "HOST_ALLOCATION" : "none");
    root.Set("iterations", result.iterations);
    root.Set("completed_iterations", result.completed_iterations);
    root.Set("warmup_iterations", result.warmup_iterations);
    root.Set("bytes", static_cast<double>(result.bytes));
    root.Set("host_alignment", static_cast<double>(result.host_alignment));
    root.Set("source_memory_type", result.source_memory_type);
    root.Set("destination_memory_type", result.destination_memory_type);
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("write_median_ms", result.write_median_ms);
    root.Set("read_median_ms", result.read_median_ms);
    root.Set("total_median_ms", result.total_median_ms);
    root.Set("write_mib_per_s", result.write_mib_per_s);
    root.Set("read_mib_per_s", result.read_mib_per_s);
    root.Set("mib_per_s", result.mib_per_s);
    root.Set("host_content_match", result.host_content_match);
    root.Set("destination_content_match", result.destination_content_match);
    root.Set("content_match", result.content_match);
    root.Set("error", result.error);
    root.Set("note",
             "Direct shared host memory via VK_EXT_external_memory_host: both GPUs import the same host "
             "allocation. This is not peer-to-peer or Win32 handle sharing; it avoids the CPU memcpy in the "
             "host-staged path.");
    return root;
}

} // namespace vultra::bench
