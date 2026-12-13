#include "vultra/vulkan/device.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/vulkan/instance.hpp"

#include <algorithm>
#include <array>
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
                                       bool enable_keyed_mutex, bool enable_translation_features) {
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
    uint32_t compute_timestamp_bits = info.timestamp_valid_bits;
    for (const auto& family : info.queue_families) {
        if (family.index == info.compute_family) {
            compute_timestamp_bits = family.timestamp_valid_bits;
            break;
        }
    }
    const bool split_compute =
        info.compute_family != UINT32_MAX &&
        info.compute_family != info.graphics_family &&
        compute_timestamp_bits > 0;
    if (!split_compute) {
        bool graphics_supports_compute = false;
        for (const auto& family : info.queue_families) {
            if (family.index == info.graphics_family &&
                (family.flags & VK_QUEUE_COMPUTE_BIT) != 0) {
                graphics_supports_compute = true;
                break;
            }
        }
        if (!graphics_supports_compute) {
            if (error) *error = "GPU has no compute-capable queue family";
            return nullptr;
        }
    }
    result->compute_queue_family_ =
        split_compute ? info.compute_family : info.graphics_family;
    result->compute_timestamp_valid_bits_ =
        split_compute ? compute_timestamp_bits : info.timestamp_valid_bits;

    std::array<VkDeviceQueueCreateInfo, 2> queue_infos{};
    queue_infos[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_infos[0].queueFamilyIndex = info.graphics_family;
    queue_infos[0].queueCount = 1;
    queue_infos[0].pQueuePriorities = &priority;
    uint32_t queue_count = 1;
    if (split_compute) {
        queue_infos[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_infos[1].queueFamilyIndex = info.compute_family;
        queue_infos[1].queueCount = 1;
        queue_infos[1].pQueuePriorities = &priority;
        queue_count = 2;
    }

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
    if (loader.functions().vkGetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceFeatures2 supported_features{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        loader.functions().vkGetPhysicalDeviceFeatures2(info.physical_device,
                                                        &supported_features);
        features.samplerAnisotropy = supported_features.features.samplerAnisotropy;
        result->supports_sampler_anisotropy_ =
            supported_features.features.samplerAnisotropy != VK_FALSE;
    }
    if (loader.functions().vkGetPhysicalDeviceProperties2) {
        VkPhysicalDeviceProperties2 properties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        loader.functions().vkGetPhysicalDeviceProperties2(info.physical_device,
                                                          &properties);
        result->max_sampler_anisotropy_ = properties.properties.limits.maxSamplerAnisotropy;
    }

    // External DXBC backends such as dxbc-spirv emit SPIR-V 1.6 with the
    // Vulkan memory model, physical-storage-buffer addressing and explicit
    // float-control execution modes. Keep this opt-in so ordinary devices and
    // probes do not depend on Vulkan 1.3 instance/device support.
    VkPhysicalDeviceVulkan12Features enabled_vulkan12{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features enabled_vulkan13{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    // Translated vertex shaders that use SV_VertexID declare the SPIR-V
    // DrawParameters capability.
    VkPhysicalDeviceShaderDrawParametersFeatures enabled_draw_parameters{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES};
    bool translation_features_enabled = false;
    if (enable_translation_features) {
        if (info.api_version < VK_API_VERSION_1_3) {
            if (error) *error = "GPU does not support Vulkan 1.3 translation features";
            return nullptr;
        }
        if (!loader.functions().vkGetPhysicalDeviceFeatures2 ||
            !loader.functions().vkGetPhysicalDeviceProperties2) {
            if (error) *error = "Vulkan feature/property queries are unavailable";
            return nullptr;
        }
        VkPhysicalDeviceVulkan12Features supported12{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceVulkan13Features supported13{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceShaderDrawParametersFeatures supported_draw_parameters{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES};
        supported12.pNext = &supported13;
        supported_draw_parameters.pNext = &supported12;
        VkPhysicalDeviceFeatures2 features2{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features2.pNext = &supported_draw_parameters;
        // Vulkan 1.1+ feature/property queries return void; unsupported
        // features remain zero in the output structures.
        loader.functions().vkGetPhysicalDeviceFeatures2(info.physical_device, &features2);
        if (!supported12.bufferDeviceAddress || !supported12.vulkanMemoryModel) {
            if (error) {
                *error = "GPU lacks bufferDeviceAddress or vulkanMemoryModel support";
            }
            return nullptr;
        }
        // The generated GPU-checksum compute SPIR-V contains Device-scope
        // OpAtomicIAdd on the result storage buffer. With vulkanMemoryModel
        // enabled, VUID-RuntimeSpirv-vulkanMemoryModel-06265 requires this
        // feature.
        if (!supported12.vulkanMemoryModelDeviceScope) {
            if (error) *error = "GPU lacks vulkanMemoryModelDeviceScope support";
            return nullptr;
        }
        VkPhysicalDeviceFloatControlsProperties float_controls{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES};
        VkPhysicalDeviceProperties2 properties2{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties2.pNext = &float_controls;
        loader.functions().vkGetPhysicalDeviceProperties2(info.physical_device, &properties2);
        if (!float_controls.shaderRoundingModeRTEFloat32) {
            if (error) *error = "GPU lacks RoundingModeRTE float32 support";
            return nullptr;
        }
        result->supports_denorm_flush_f32_ =
            float_controls.shaderDenormFlushToZeroFloat32 != VK_FALSE;
        if (!result->supports_denorm_flush_f32_) {
            log::Write(log::Level::Warn, "vulkan",
                       "GPU does not advertise shaderDenormFlushToZeroFloat32; "
                       "external SPIR-V will be checked for a denorm fix-up");
        }
        enabled_vulkan12.bufferDeviceAddress = VK_TRUE;
        enabled_vulkan12.vulkanMemoryModel = VK_TRUE;
        enabled_vulkan12.vulkanMemoryModelDeviceScope = VK_TRUE;
        // Translated D3D shaders can pair a VS output with a smaller PS input
        // at the same location. Without maintenance4 the Vulkan interface
        // matching rule rejects that (VUID-RuntimeSpirv-maintenance4-06817),
        // even though the extra VS components are unused.
        if (supported13.maintenance4) {
            enabled_vulkan13.maintenance4 = VK_TRUE;
        }
        // GLSL discard compiles to OpDemoteToHelperInvocation, which needs
        // this feature when it is available.
        if (supported13.shaderDemoteToHelperInvocation) {
            enabled_vulkan13.shaderDemoteToHelperInvocation = VK_TRUE;
        } else {
            log::Write(log::Level::Warn, "vulkan",
                       "GPU lacks shaderDemoteToHelperInvocation; shaders using "
                       "discard may fail to create");
        }
        enabled_draw_parameters.shaderDrawParameters =
            supported_draw_parameters.shaderDrawParameters;
        enabled_draw_parameters.pNext = &enabled_vulkan12;
        enabled_vulkan12.pNext = &enabled_vulkan13;
        translation_features_enabled = true;
    }

    VkDeviceCreateInfo create_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    create_info.queueCreateInfoCount = queue_count;
    create_info.pQueueCreateInfos = queue_infos.data();
    create_info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    create_info.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    create_info.pEnabledFeatures = &features;
    if (translation_features_enabled) create_info.pNext = &enabled_draw_parameters;
    (void)enable_validation;

    VkResult vk = loader.functions().vkCreateDevice(info.physical_device, &create_info, nullptr, &result->device_);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateDevice", vk);
        return nullptr;
    }
    if (translation_features_enabled) {
        log::Write(log::Level::Info, "vulkan",
                   "enabled Vulkan 1.2 memory model, device scope and buffer "
                   "device address for " +
                       info.name);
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
    if (split_compute) {
        result->functions_.vkGetDeviceQueue(result->device_, info.compute_family, 0,
                                             &result->compute_queue_);
        if (!result->compute_queue_) {
            if (error) *error = "vkGetDeviceQueue returned a null compute queue";
            return nullptr;
        }
    } else {
        result->compute_queue_ = result->queue_;
    }

    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = info.graphics_family;
    vk = result->functions_.vkCreateCommandPool(result->device_, &pool_info, nullptr, &result->command_pool_);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkCreateCommandPool", vk);
        return nullptr;
    }
    if (split_compute) {
        VkCommandPoolCreateInfo compute_pool_info = pool_info;
        compute_pool_info.queueFamilyIndex = info.compute_family;
        vk = result->functions_.vkCreateCommandPool(
            result->device_, &compute_pool_info, nullptr,
            &result->compute_command_pool_);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkCreateCommandPool (compute)", vk);
            return nullptr;
        }
    } else {
        result->compute_command_pool_ = result->command_pool_;
    }

    VkPhysicalDeviceMemoryProperties2 memory_properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    loader.functions().vkGetPhysicalDeviceMemoryProperties2(info.physical_device, &memory_properties);
    result->memory_properties_ = memory_properties.memoryProperties;

    log::Write(log::Level::Info, "vulkan",
               "created logical device for " + info.name + " (graphics family " +
                   std::to_string(info.graphics_family) + ", compute family " +
                   std::to_string(result->compute_queue_family_) + ")");
    return result;
}

Device::~Device() {
    if (!device_) return;
    if (functions_.vkDeviceWaitIdle) functions_.vkDeviceWaitIdle(device_);
    if (compute_command_pool_ != VK_NULL_HANDLE &&
        compute_command_pool_ != command_pool_ &&
        functions_.vkDestroyCommandPool) {
        functions_.vkDestroyCommandPool(device_, compute_command_pool_, nullptr);
        compute_command_pool_ = VK_NULL_HANDLE;
    }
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
                                      bool create_view, uint32_t mip_levels,
                                      uint32_t array_layers, bool cube,
                                      uint32_t depth, bool arrayed) {
    ImageAllocation result;
    if (width == 0 || height == 0) {
        if (error) *error = "image dimensions must be non-zero";
        return result;
    }

    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    const bool is_3d = depth > 1;
    image_info.imageType = is_3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    image_info.extent = {width, height, is_3d ? depth : 1};
    image_info.mipLevels = mip_levels == 0 ? 1 : mip_levels;
    image_info.arrayLayers = array_layers == 0 ? 1 : array_layers;
    if (cube) image_info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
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
        view_info.viewType =
            is_3d ? VK_IMAGE_VIEW_TYPE_3D
                  : (cube ? VK_IMAGE_VIEW_TYPE_CUBE
                          : (arrayed || array_layers > 1
                                 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                 : VK_IMAGE_VIEW_TYPE_2D));
        view_info.format = format;
        view_info.subresourceRange.aspectMask = aspect;
        view_info.subresourceRange.baseMipLevel = 0;
        view_info.subresourceRange.levelCount = image_info.mipLevels;
        view_info.subresourceRange.baseArrayLayer = 0;
        view_info.subresourceRange.layerCount = array_layers == 0 ? 1 : array_layers;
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

VkCommandBuffer Device::AllocateComputeCommandBuffer(std::string* error) {
    VkCommandPool pool = compute_command_pool_ != VK_NULL_HANDLE
                             ? compute_command_pool_
                             : command_pool_;
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool = pool;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    const VkResult vk = functions_.vkAllocateCommandBuffers(device_, &info,
                                                             &command_buffer);
    if (vk != VK_SUCCESS) {
        if (error) *error = VkError("vkAllocateCommandBuffers (compute)", vk);
        return VK_NULL_HANDLE;
    }
    return command_buffer;
}

void Device::FreeComputeCommandBuffer(VkCommandBuffer command_buffer) {
    if (command_buffer == VK_NULL_HANDLE) return;
    VkCommandPool pool = compute_command_pool_ != VK_NULL_HANDLE
                             ? compute_command_pool_
                             : command_pool_;
    functions_.vkFreeCommandBuffers(device_, pool, 1, &command_buffer);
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
