#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vultra::vk {
struct Functions;
}

namespace vultra::gpu {

struct QueueFamilyInfo {
    uint32_t index = 0;
    uint32_t queue_count = 0;
    VkQueueFlags flags = 0;
    uint32_t timestamp_valid_bits = 0;
};

struct MemoryHeapInfo {
    uint64_t size = 0;
    uint32_t flags = 0;
    bool device_local = false;
};

// Immutable snapshot of a physical device's capabilities. No model-specific
// assumptions are made anywhere in the runtime; scheduling uses measurements.
struct GpuInfo {
    uint32_t index = 0;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;

    std::string name;
    std::string vendor_name;
    std::string driver_name;
    std::string driver_info;
    std::string device_type_name;

    uint32_t vendor_id = 0;
    uint32_t device_id = 0;
    uint32_t api_version = 0;
    uint32_t driver_version = 0;
    VkPhysicalDeviceType device_type = VK_PHYSICAL_DEVICE_TYPE_OTHER;

    std::vector<QueueFamilyInfo> queue_families;
    uint32_t graphics_family = UINT32_MAX;
    uint32_t compute_family = UINT32_MAX;
    uint32_t transfer_family = UINT32_MAX;
    uint32_t timestamp_valid_bits = 0;
    float timestamp_period = 0.0f;

    std::vector<MemoryHeapInfo> heaps;
    uint64_t device_local_memory = 0;
    uint64_t total_memory = 0;

    bool has_pci_bus_info = false;
    uint32_t pci_domain = 0;
    uint32_t pci_bus = 0;
    uint32_t pci_device = 0;
    uint32_t pci_function = 0;

    uint32_t device_group_index = 0;
    uint32_t device_group_count = 1;

    std::array<uint8_t, VK_UUID_SIZE> device_uuid{};
    bool has_device_uuid = false;
    uint64_t device_luid = 0;
    bool has_device_luid = false;

    std::vector<std::string> device_extensions;
    bool supports_external_memory_win32 = false;
    bool supports_external_semaphore_win32 = false;
    bool supports_external_fence_win32 = false;
    bool supports_memory_budget = false;
    bool supports_pci_bus_info = false;
    bool supports_timeline_semaphore = false;
    bool supports_synchronization2 = false;
    bool supports_dynamic_rendering = false;
    bool supports_descriptor_indexing = false;
    bool supports_device_group = false;

    bool supports_draw_indirect_first_instance = false;
    bool is_discrete() const { return device_type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU; }
    bool is_integrated() const { return device_type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU; }
    bool SupportsExtension(std::string_view name) const;
    bool usable_for_benchmark() const;

    std::string ApiVersionString() const;
    std::string DriverVersionString() const;
    std::string PciSummary() const;
    std::string MemorySummary() const;
    std::string UuidString() const;
    std::string GroupSummary() const;
};

std::vector<GpuInfo> EnumerateGpus(const vk::Functions& functions, VkInstance instance, std::string* error);
uint32_t SelectComputeQueueFamily(const std::vector<QueueFamilyInfo>& families,
                                  uint32_t graphics_family);
const char* VendorName(uint32_t vendor_id);
const char* DeviceTypeName(VkPhysicalDeviceType type);

} // namespace vultra::gpu
