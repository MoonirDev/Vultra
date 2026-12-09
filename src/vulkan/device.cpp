#include "vultra/vulkan/device.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/vulkan/instance.hpp"

#include <algorithm>
#include <cstring>

namespace vultra::vk {
namespace {

std::string VkError(const char* operation, VkResult result) {
    return std::string(operation) + " failed (VkResult " + std::to_string(static_cast<int>(result)) + ")";
}

} // namespace

std::unique_ptr<Device> Device::Create(Loader& loader, const gpu::GpuInfo& info, bool enable_validation,
                                       std::string* error, bool enable_external_memory,
                                       bool enable_host_memory, bool enable_swapchain,
                                       bool enable_keyed_mutex) {
    if (!info.physical_device) {
        if (error) *error = "invalid physical device";
        return nullptr;
    }
    if (info.graphics_family == UINT32_MAX) {
        if (error) *error = "GPU has no graphics queue family";
        return nullptr;
    }
    if (enable_swapchain && !info.SupportsExtension(VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        if (error) *error = "GPU does not support VK_KHR_swapchain";
        return nullptr;
    }

    auto result = std::unique_ptr<Device>(new Device());
    result->loader_ = &loader;
    result->info_ = info;
    result->queue_family_ = info.graphics_family;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueFamilyIndex = info.graphics_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;

    const auto extensions = Instance::DeviceExtensionsFor(info, enable_external_memory, enable_host_memory,
                                                          enable_swapchain, enable_keyed_mutex);
    if (enable_external_memory || enable_host_memory) {
        std::string extension_list;
        for (const char* extension : extensions) {
            if (!extension_list.empty()) extension_list += ", ";
            extension_list += extension;
        }
        log::Write(log::Level::Info, "vulkan",
                   "external-memory device extensions for " + info.name + ": " + extension_list);
    }
    VkPhysicalDeviceFeatures features{};
    features.robustBufferAccess = VK_FALSE;
    features.drawIndirectFirstInstance =
        info.supports_draw_indirect_first_instance ? VK_TRUE : VK_FALSE;

    VkDeviceCreateInfo create_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    create_info.queueCreateInfoCount = 1;
    create_info.pQueueCreateInfos = &queue_info;
    create_info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    create_info.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    create_info.pEnabledFeatures = &features;
    (void)enable_validation;

    VkResult vk = loader.functions().vkCreateDevice(info.physical_device, &create_info, nullptr, &result->device_);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateDevice", vk);
        return nullptr;
    }

    if (!loader.LoadDeviceFunctions(result->device_, &result->functions_, error)) {
        // The destructor cannot rely on the partially loaded table.
        if (loader.functions().vkGetDeviceProcAddr) {
            using DestroyDeviceFn = void (*)(VkDevice, const VkAllocationCallbacks*);
            const auto destroy_device = reinterpret_cast<DestroyDeviceFn>(
                loader.functions().vkGetDeviceProcAddr(result->device_, "vkDestroyDevice"));
            if (destroy_device) destroy_device(result->device_, nullptr);
        }
        result->device_ = VK_NULL_HANDLE;
        return nullptr;
    }

    result->functions_.vkGetDeviceQueue(result->device_, info.graphics_family, 0, &result->queue_);
    if (!result->queue_) {
        if (error) *error = "vkGetDeviceQueue returned a null queue";
        return nullptr;
    }

    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = info.graphics_family;
    vk = result->functions_.vkCreateCommandPool(result->device_, &pool_info, nullptr, &result->command_pool_);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateCommandPool", vk);
        return nullptr;
    }

    VkPhysicalDeviceMemoryProperties2 memory_properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    loader.functions().vkGetPhysicalDeviceMemoryProperties2(info.physical_device, &memory_properties);
    result->memory_properties_ = memory_properties.memoryProperties;

    log::Write(log::Level::Info, "vulkan",
               "created logical device for " + info.name + " (queue family " +
                   std::to_string(info.graphics_family) + ")");
    return result;
}

Device::~Device() {
    if (!device_) return;
    if (functions_.vkDeviceWaitIdle) functions_.vkDeviceWaitIdle(device_);
    if (command_pool_ != VK_NULL_HANDLE && functions_.vkDestroyCommandPool) {
        functions_.vkDestroyCommandPool(device_, command_pool_, nullptr);
        command_pool_ = VK_NULL_HANDLE;
    }
    if (functions_.vkDestroyDevice) functions_.vkDestroyDevice(device_, nullptr);
    device_ = VK_NULL_HANDLE;
}

uint32_t Device::FindMemoryType(uint32_t type_bits, VkMemoryPropertyFlags required) const {
    const auto matches = [&](uint32_t index, VkMemoryPropertyFlags flags) {
        if ((type_bits & (1u << index)) == 0) return false;
        return (memory_properties_.memoryTypes[index].propertyFlags & flags) == flags;
    };
    // Readback paths benefit enormously from cached host memory. Prefer it when
    // the caller asks for host-visible memory, then fall back to write-combined.
    if ((required & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) {
        const VkMemoryPropertyFlags preferred = required | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        for (uint32_t i = 0; i < memory_properties_.memoryTypeCount; ++i) {
            if (matches(i, preferred)) return i;
        }
    }
    for (uint32_t i = 0; i < memory_properties_.memoryTypeCount; ++i) {
        if (matches(i, required)) return i;
    }
    return UINT32_MAX;
}

BufferAllocation Device::CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memory_flags,
                                      std::string* error, bool map_memory) {
    BufferAllocation result;
    if (size == 0) {
        if (error) *error = "buffer size must be non-zero";
        return result;
    }

    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = size;
    buffer_info.usage = usage;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult vk = functions_.vkCreateBuffer(device_, &buffer_info, nullptr, &result.buffer);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateBuffer", vk);
        return result;
    }

    VkMemoryRequirements requirements{};
    functions_.vkGetBufferMemoryRequirements(device_, result.buffer, &requirements);
    result.size = size;

    const uint32_t memory_type = FindMemoryType(requirements.memoryTypeBits, memory_flags);
    if (memory_type == UINT32_MAX) {
        if (error) *error = "no memory type for buffer requirements";
        functions_.vkDestroyBuffer(device_, result.buffer, nullptr);
        result.buffer = VK_NULL_HANDLE;
        return result;
    }

    VkMemoryAllocateInfo allocation_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation_info.allocationSize = requirements.size;
    allocation_info.memoryTypeIndex = memory_type;
    vk = functions_.vkAllocateMemory(device_, &allocation_info, nullptr, &result.memory);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkAllocateMemory (buffer)", vk);
        functions_.vkDestroyBuffer(device_, result.buffer, nullptr);
        result.buffer = VK_NULL_HANDLE;
        return result;
    }
    result.allocation_size = requirements.size;

    vk = functions_.vkBindBufferMemory(device_, result.buffer, result.memory, 0);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkBindBufferMemory", vk);
        DestroyBuffer(result);
        return result;
    }

    if (map_memory) {
        vk = functions_.vkMapMemory(device_, result.memory, 0, VK_WHOLE_SIZE, 0, &result.mapped);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkMapMemory", vk);
            DestroyBuffer(result);
            return result;
        }
    }
    return result;
}

void Device::DestroyBuffer(BufferAllocation& buffer) {
    if (!device_) return;
    if (buffer.mapped) {
        functions_.vkUnmapMemory(device_, buffer.memory);
        buffer.mapped = nullptr;
    }
    if (buffer.buffer != VK_NULL_HANDLE) {
        functions_.vkDestroyBuffer(device_, buffer.buffer, nullptr);
        buffer.buffer = VK_NULL_HANDLE;
    }
    if (buffer.memory != VK_NULL_HANDLE) {
        functions_.vkFreeMemory(device_, buffer.memory, nullptr);
        buffer.memory = VK_NULL_HANDLE;
    }
    buffer.size = 0;
    buffer.allocation_size = 0;
}

ImageAllocation Device::CreateImage2D(uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage,
                                      VkImageAspectFlags aspect, std::string* error,
                                      bool create_view, uint32_t mip_levels) {
    ImageAllocation result;
    if (width == 0 || height == 0) {
        if (error) *error = "image dimensions must be non-zero";
        return result;
    }

    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.extent = {width, height, 1};
    image_info.mipLevels = mip_levels == 0 ? 1 : mip_levels;
    image_info.arrayLayers = 1;
    image_info.format = format;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    image_info.usage = usage;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult vk = functions_.vkCreateImage(device_, &image_info, nullptr, &result.image);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateImage", vk);
        return result;
    }

    VkMemoryRequirements requirements{};
    functions_.vkGetImageMemoryRequirements(device_, result.image, &requirements);
    const uint32_t memory_type = FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == UINT32_MAX) {
        if (error) *error = "no device-local memory type for image";
        functions_.vkDestroyImage(device_, result.image, nullptr);
        result.image = VK_NULL_HANDLE;
        return result;
    }
    VkMemoryAllocateInfo allocation_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation_info.allocationSize = requirements.size;
    allocation_info.memoryTypeIndex = memory_type;
    vk = functions_.vkAllocateMemory(device_, &allocation_info, nullptr, &result.memory);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkAllocateMemory (image)", vk);
        functions_.vkDestroyImage(device_, result.image, nullptr);
        result.image = VK_NULL_HANDLE;
        return result;
    }
    result.allocation_size = requirements.size;
    vk = functions_.vkBindImageMemory(device_, result.image, result.memory, 0);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkBindImageMemory", vk);
        DestroyImage(result);
        return result;
    }

    if (create_view) {
        VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view_info.image = result.image;
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = format;
        view_info.subresourceRange.aspectMask = aspect;
        view_info.subresourceRange.baseMipLevel = 0;
        view_info.subresourceRange.levelCount = image_info.mipLevels;
        view_info.subresourceRange.baseArrayLayer = 0;
        view_info.subresourceRange.layerCount = 1;
        vk = functions_.vkCreateImageView(device_, &view_info, nullptr, &result.view);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkCreateImageView", vk);
            DestroyImage(result);
            return result;
        }
    }
    result.format = format;
    result.width = width;
    result.height = height;
    return result;
}

void Device::DestroyImage(ImageAllocation& image) {
    if (!device_) return;
    if (image.view != VK_NULL_HANDLE) {
        functions_.vkDestroyImageView(device_, image.view, nullptr);
        image.view = VK_NULL_HANDLE;
    }
    if (image.image != VK_NULL_HANDLE) {
        functions_.vkDestroyImage(device_, image.image, nullptr);
        image.image = VK_NULL_HANDLE;
    }
    if (image.memory != VK_NULL_HANDLE) {
        functions_.vkFreeMemory(device_, image.memory, nullptr);
        image.memory = VK_NULL_HANDLE;
    }
    image.width = 0;
    image.height = 0;
}

VkShaderModule Device::CreateShaderModule(const void* data, size_t size, std::string* error) {
    if (!data || size == 0 || size % 4 != 0) {
        if (error) *error = "invalid SPIR-V data";
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = size;
    module_info.pCode = static_cast<const uint32_t*>(data);
    VkShaderModule module = VK_NULL_HANDLE;
    const VkResult vk = functions_.vkCreateShaderModule(device_, &module_info, nullptr, &module);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateShaderModule", vk);
        return VK_NULL_HANDLE;
    }
    return module;
}

VkCommandBuffer Device::AllocateCommandBuffer(std::string* error) {
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool = command_pool_;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    const VkResult vk = functions_.vkAllocateCommandBuffers(device_, &info, &command_buffer);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkAllocateCommandBuffers", vk);
        return VK_NULL_HANDLE;
    }
    return command_buffer;
}

void Device::FreeCommandBuffer(VkCommandBuffer command_buffer) {
    if (command_buffer != VK_NULL_HANDLE) {
        functions_.vkFreeCommandBuffers(device_, command_pool_, 1, &command_buffer);
    }
}

VkFence Device::CreateFence(bool signaled, std::string* error) {
    VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    info.flags = signaled ? VK_FENCE_CREATE_SIGNALED_BIT : 0;
    VkFence fence = VK_NULL_HANDLE;
    const VkResult vk = functions_.vkCreateFence(device_, &info, nullptr, &fence);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateFence", vk);
        return VK_NULL_HANDLE;
    }
    return fence;
}

VkQueryPool Device::CreateTimestampQueryPool(uint32_t query_count, std::string* error) {
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = query_count;
    VkQueryPool pool = VK_NULL_HANDLE;
    const VkResult vk = functions_.vkCreateQueryPool(device_, &info, nullptr, &pool);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateQueryPool", vk);
        return VK_NULL_HANDLE;
    }
    return pool;
}

void Device::WaitIdle() {
    if (device_) functions_.vkDeviceWaitIdle(device_);
}

} // namespace vultra::vk
