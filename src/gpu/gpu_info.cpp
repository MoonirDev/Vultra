#include "vultra/gpu/gpu_info.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/vulkan/loader.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>

namespace vultra::gpu {
namespace {

std::set<std::string> EnumerateDeviceExtensions(const vk::Functions& fn, VkPhysicalDevice device) {
    uint32_t count = 0;
    std::set<std::string> result;
    if (fn.vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS || count == 0) {
        return result;
    }
    std::vector<VkExtensionProperties> properties(count);
    if (fn.vkEnumerateDeviceExtensionProperties(device, nullptr, &count, properties.data()) != VK_SUCCESS) {
        return result;
    }
    for (uint32_t i = 0; i < count; ++i) result.emplace(properties[i].extensionName);
    return result;
}

std::string ApiVersionString(uint32_t version) {
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%u.%u.%u", VK_API_VERSION_MAJOR(version),
                  VK_API_VERSION_MINOR(version), VK_API_VERSION_PATCH(version));
    return buffer;
}

std::string DriverVersionString(uint32_t vendor_id, uint32_t version) {
    char buffer[64];
    switch (vendor_id) {
    case 0x10DE: { // NVIDIA
        const uint32_t major = (version >> 22) & 0x3FF;
        const uint32_t minor = (version >> 14) & 0xFF;
        const uint32_t subminor = (version >> 6) & 0xFF;
        const uint32_t patch = version & 0x3F;
        std::snprintf(buffer, sizeof(buffer), "%u.%u.%u.%u", major, minor, subminor, patch);
        break;
    }
    case 0x1002: { // AMD
        const uint32_t major = (version >> 22) & 0x3FF;
        const uint32_t minor = (version >> 12) & 0x3FF;
        const uint32_t patch = version & 0xFFF;
        std::snprintf(buffer, sizeof(buffer), "%u.%u.%u", major, minor, patch);
        break;
    }
    case 0x8086: { // Intel
        const uint32_t major = (version >> 14) & 0x3FFFF;
        const uint32_t minor = version & 0x3FFF;
        std::snprintf(buffer, sizeof(buffer), "%u.%u", major, minor);
        break;
    }
    default:
        std::snprintf(buffer, sizeof(buffer), "0x%08x", version);
        break;
    }
    return buffer;
}

} // namespace

const char* VendorName(uint32_t vendor_id) {
    switch (vendor_id) {
    case 0x10DE: return "NVIDIA";
    case 0x1002: return "AMD";
    case 0x1022: return "AMD";
    case 0x8086: return "Intel";
    case 0x13B5: return "ARM";
    case 0x5143: return "Qualcomm";
    case 0x1010: return "Imagination Technologies";
    case 0x106B: return "Apple";
    case 0x1414: return "Microsoft";
    case 0x1AE0: return "Google";
    default: return "Unknown";
    }
}

const char* DeviceTypeName(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "Integrated GPU";
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "Discrete GPU";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "Virtual GPU";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "CPU";
    default: return "Other";
    }
}

bool GpuInfo::SupportsExtension(std::string_view extension) const {
    return std::find(device_extensions.begin(), device_extensions.end(), extension) != device_extensions.end();
}

uint32_t SelectComputeQueueFamily(const std::vector<QueueFamilyInfo>& families,
                                  uint32_t graphics_family) {
    uint32_t first_compute = UINT32_MAX;
    for (const auto& family : families) {
        if (first_compute == UINT32_MAX &&
            (family.flags & VK_QUEUE_COMPUTE_BIT) != 0) {
            first_compute = family.index;
        }
        if (family.index != graphics_family &&
            (family.flags & VK_QUEUE_COMPUTE_BIT) != 0 &&
            (family.flags & VK_QUEUE_GRAPHICS_BIT) == 0 &&
            family.timestamp_valid_bits > 0) {
            return family.index;
        }
    }
    return first_compute != UINT32_MAX ? first_compute : graphics_family;
}

bool GpuInfo::usable_for_benchmark() const {    // The device creates a graphics queue and, when a distinct compute family
    // with timestamps is available, a second compute queue. If the split
    // family cannot provide timestamps, the graphics family must support
    // compute so the fallback queue can execute compute work.
    bool graphics_supports_compute = false;
    bool split_compute_with_timestamps = false;
    for (const auto& family : queue_families) {
        if (family.index == graphics_family &&
            (family.flags & VK_QUEUE_COMPUTE_BIT) != 0) {
            graphics_supports_compute = true;
        }
        if (compute_family != graphics_family &&
            family.index == compute_family &&
            (family.flags & VK_QUEUE_COMPUTE_BIT) != 0 &&
            family.timestamp_valid_bits > 0) {
            split_compute_with_timestamps = true;
        }
    }
    return physical_device != VK_NULL_HANDLE && graphics_family != UINT32_MAX &&
           compute_family != UINT32_MAX && timestamp_valid_bits > 0 &&
           api_version >= VK_API_VERSION_1_1 &&
           (graphics_supports_compute || split_compute_with_timestamps);
}

std::string GpuInfo::ApiVersionString() const { return ::vultra::gpu::ApiVersionString(api_version); }

std::string GpuInfo::DriverVersionString() const { return ::vultra::gpu::DriverVersionString(vendor_id, driver_version); }

std::string GpuInfo::PciSummary() const {
    if (!has_pci_bus_info) return "Unavailable";
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%04x:%02x:%02x.%u", pci_domain, pci_bus, pci_device, pci_function);
    return buffer;
}

std::string GpuInfo::MemorySummary() const {
    const double gib = static_cast<double>(device_local_memory) / (1024.0 * 1024.0 * 1024.0);
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.1f GiB", gib);
    return buffer;
}

std::string GpuInfo::UuidString() const {
    if (!has_device_uuid) return "Unavailable";
    char buffer[40];
    std::snprintf(buffer, sizeof(buffer),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  device_uuid[0], device_uuid[1], device_uuid[2], device_uuid[3], device_uuid[4], device_uuid[5],
                  device_uuid[6], device_uuid[7], device_uuid[8], device_uuid[9], device_uuid[10], device_uuid[11],
                  device_uuid[12], device_uuid[13], device_uuid[14], device_uuid[15]);
    return buffer;
}

std::string GpuInfo::GroupSummary() const {
    return "group " + std::to_string(device_group_index) + " of " + std::to_string(device_group_count);
}

std::vector<GpuInfo> EnumerateGpus(const vk::Functions& fn, VkInstance instance, std::string* error) {
    std::vector<GpuInfo> result;
    uint32_t count = 0;
    VkResult vk = fn.vkEnumeratePhysicalDevices(instance, &count, nullptr);
    if (vk != VK_SUCCESS) {
        if (error) *error = "vkEnumeratePhysicalDevices failed";
        return result;
    }
    if (count == 0) {
        if (error) *error = "Vulkan reports zero physical devices";
        return result;
    }
    std::vector<VkPhysicalDevice> devices(count, VK_NULL_HANDLE);
    vk = fn.vkEnumeratePhysicalDevices(instance, &count, devices.data());
    if (vk != VK_SUCCESS) {
        if (error) *error = "vkEnumeratePhysicalDevices (data) failed";
        return result;
    }
    devices.resize(count);

    // Device-group membership: never assume unrelated GPUs can be combined.
    std::vector<VkPhysicalDeviceGroupProperties> groups;
    uint32_t group_count = 0;
    if (fn.vkEnumeratePhysicalDeviceGroups) {
        VkResult group_result = fn.vkEnumeratePhysicalDeviceGroups(instance, &group_count, nullptr);
        if (group_result == VK_SUCCESS && group_count > 0) {
            groups.resize(group_count);
            for (auto& group : groups) {
                group = VkPhysicalDeviceGroupProperties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GROUP_PROPERTIES};
            }
            group_result = fn.vkEnumeratePhysicalDeviceGroups(instance, &group_count, groups.data());
            if (group_result != VK_SUCCESS) groups.clear();
        } else {
            groups.clear();
        }
    }

    result.reserve(devices.size());
    for (uint32_t index = 0; index < static_cast<uint32_t>(devices.size()); ++index) {
        GpuInfo info;
        info.index = index;
        info.physical_device = devices[index];

        const auto extensions = EnumerateDeviceExtensions(fn, devices[index]);
        info.device_extensions.assign(extensions.begin(), extensions.end());
        info.supports_external_memory_win32 = extensions.count("VK_KHR_external_memory_win32") > 0;
        info.supports_external_semaphore_win32 = extensions.count("VK_KHR_external_semaphore_win32") > 0;
        info.supports_external_fence_win32 = extensions.count("VK_KHR_external_fence_win32") > 0;
        info.supports_memory_budget = extensions.count("VK_EXT_memory_budget") > 0;
        info.supports_pci_bus_info = extensions.count("VK_EXT_pci_bus_info") > 0;
        info.supports_timeline_semaphore = extensions.count("VK_KHR_timeline_semaphore") > 0;
        info.supports_synchronization2 = extensions.count("VK_KHR_synchronization2") > 0;
        info.supports_dynamic_rendering = extensions.count("VK_KHR_dynamic_rendering") > 0;
        info.supports_descriptor_indexing = extensions.count("VK_EXT_descriptor_indexing") > 0;

        VkPhysicalDeviceFeatures2 core_features{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        fn.vkGetPhysicalDeviceFeatures2(devices[index], &core_features);
        info.supports_draw_indirect_first_instance =
            core_features.features.drawIndirectFirstInstance == VK_TRUE;

        VkPhysicalDeviceIDProperties id_properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci_properties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext = &id_properties;
        if (info.supports_pci_bus_info) {
            id_properties.pNext = &pci_properties;
        }
        fn.vkGetPhysicalDeviceProperties2(devices[index], &properties);

        const VkPhysicalDeviceProperties& props = properties.properties;
        info.name = props.deviceName;
        info.vendor_id = props.vendorID;
        info.device_id = props.deviceID;
        info.api_version = props.apiVersion;
        info.driver_version = props.driverVersion;
        info.device_type = props.deviceType;
        info.device_type_name = DeviceTypeName(props.deviceType);
        info.vendor_name = VendorName(props.vendorID);
        info.driver_name = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? "Software" : info.vendor_name;
        info.driver_info = DriverVersionString(info.vendor_id, info.driver_version);
        info.timestamp_period = props.limits.timestampPeriod;

        if (id_properties.deviceUUID[0] || id_properties.deviceUUID[1]) {
            std::copy(std::begin(id_properties.deviceUUID), std::end(id_properties.deviceUUID),
                      info.device_uuid.begin());
            info.has_device_uuid = true;
        }
        // LUID is the low 64 bits for the common single-node case; VkPhysicalDeviceIDProperties
        // gives 8 bytes and is reported as-is for diagnostics.
        uint64_t luid = 0;
        std::memcpy(&luid, id_properties.deviceLUID, sizeof(luid));
        info.device_luid = luid;
        info.has_device_luid = id_properties.deviceLUIDValid == VK_TRUE;

        if (info.supports_pci_bus_info) {
            info.has_pci_bus_info = true;
            info.pci_domain = pci_properties.pciDomain;
            info.pci_bus = pci_properties.pciBus;
            info.pci_device = pci_properties.pciDevice;
            info.pci_function = pci_properties.pciFunction;
        }

        info.device_group_index = index;
        info.device_group_count = 1;
        for (uint32_t g = 0; g < static_cast<uint32_t>(groups.size()); ++g) {
            const auto& group = groups[g];
            bool found = false;
            for (uint32_t d = 0; d < group.physicalDeviceCount; ++d) {
                if (group.physicalDevices[d] == devices[index]) {
                    info.device_group_index = g;
                    info.device_group_count = static_cast<uint32_t>(groups.size());
                    info.supports_device_group = group.physicalDeviceCount > 1;
                    found = true;
                    break;
                }
            }
            if (found) break;
        }

        uint32_t queue_family_count = 0;
        fn.vkGetPhysicalDeviceQueueFamilyProperties(devices[index], &queue_family_count, nullptr);
        std::vector<VkQueueFamilyProperties> queue_properties(queue_family_count);
        fn.vkGetPhysicalDeviceQueueFamilyProperties(devices[index], &queue_family_count, queue_properties.data());
        for (uint32_t i = 0; i < queue_family_count; ++i) {
            QueueFamilyInfo family;
            family.index = i;
            family.queue_count = queue_properties[i].queueCount;
            family.flags = queue_properties[i].queueFlags;
            family.timestamp_valid_bits = queue_properties[i].timestampValidBits;
            info.queue_families.push_back(family);
            if (info.graphics_family == UINT32_MAX && (family.flags & VK_QUEUE_GRAPHICS_BIT)) {
                info.graphics_family = i;
            }
            if (info.transfer_family == UINT32_MAX && (family.flags & VK_QUEUE_TRANSFER_BIT)) {
                info.transfer_family = i;
            }
        }
        info.compute_family =
            SelectComputeQueueFamily(info.queue_families, info.graphics_family);
        if (info.transfer_family == UINT32_MAX) info.transfer_family = info.graphics_family;
        if (info.graphics_family != UINT32_MAX) {
            for (const auto& family : info.queue_families) {
                if (family.index == info.graphics_family) {
                    info.timestamp_valid_bits = family.timestamp_valid_bits;
                    break;
                }
            }
        }
        VkPhysicalDeviceMemoryProperties2 memory_properties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
        fn.vkGetPhysicalDeviceMemoryProperties2(devices[index], &memory_properties);
        const auto& memory = memory_properties.memoryProperties;
        for (uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
            MemoryHeapInfo heap;
            heap.size = memory.memoryHeaps[i].size;
            heap.flags = memory.memoryHeaps[i].flags;
            heap.device_local = (heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
            info.heaps.push_back(heap);
            info.total_memory += heap.size;
            if (heap.device_local) info.device_local_memory += heap.size;
        }

        log::Write(log::Level::Info, "gpu",
                   std::string(info.name) + " [" + std::to_string(info.index) + "] " + info.vendor_name + " " +
                       info.ApiVersionString() + ", " + info.MemorySummary() + ", " + info.PciSummary() + ", " +
                       info.GroupSummary());
        result.push_back(std::move(info));
    }
    return result;
}

} // namespace vultra::gpu
