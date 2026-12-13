#pragma once

#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vultra::vk {

struct BufferAllocation {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;          // requested size
    VkDeviceSize allocation_size = 0;
    void* mapped = nullptr;
};

struct ImageAllocation {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0;
    uint32_t height = 0;
    VkDeviceSize allocation_size = 0;
};

// Owns one VkDevice, a graphics queue/command pool and (when available) a
// distinct compute queue/command pool. Vultra creates one Device per physical
// GPU (independent logical devices).
class Device {
public:
    static std::unique_ptr<Device> Create(Loader& loader, const gpu::GpuInfo& info, bool enable_validation,
                                          std::string* error, bool enable_external_memory = false,
                                          bool enable_host_memory = false, bool enable_swapchain = false,
                                          bool enable_keyed_mutex = false,
                                          bool enable_translation_features = false);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    VkDevice handle() const { return device_; }
    VkQueue queue() const { return queue_; }
    uint32_t queue_family() const { return queue_family_; }
    VkQueue compute_queue() const { return compute_queue_; }
    uint32_t compute_queue_family() const { return compute_queue_family_; }
    uint32_t compute_timestamp_valid_bits() const {
        return compute_timestamp_valid_bits_;
    }
    const gpu::GpuInfo& info() const { return info_; }
    const Functions& fn() const { return functions_; }
    VkCommandPool command_pool() const { return command_pool_; }
    uint32_t timestamp_valid_bits() const { return info_.timestamp_valid_bits; }
    bool supports_denorm_flush_f32() const {
        return supports_denorm_flush_f32_;
    }
    bool supports_sampler_anisotropy() const {
        return supports_sampler_anisotropy_;
    }
    float max_sampler_anisotropy() const { return max_sampler_anisotropy_; }

    BufferAllocation CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memory_flags,
                                  std::string* error, bool map_memory = false);
    void DestroyBuffer(BufferAllocation& buffer);
    ImageAllocation CreateImage2D(uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage,
                                  VkImageAspectFlags aspect, std::string* error,
                                  bool create_view = true, uint32_t mip_levels = 1,
                                  uint32_t array_layers = 1, bool cube = false,
                                  uint32_t depth = 1, bool arrayed = false);
    void DestroyImage(ImageAllocation& image);
    VkShaderModule CreateShaderModule(const void* data, size_t size, std::string* error);
    VkCommandBuffer AllocateCommandBuffer(std::string* error);
    void FreeCommandBuffer(VkCommandBuffer command_buffer);
    VkCommandBuffer AllocateComputeCommandBuffer(std::string* error);
    void FreeComputeCommandBuffer(VkCommandBuffer command_buffer);
    VkFence CreateFence(bool signaled, std::string* error);
    VkQueryPool CreateTimestampQueryPool(uint32_t query_count, std::string* error);
    uint32_t FindMemoryType(uint32_t type_bits, VkMemoryPropertyFlags required) const;
    void WaitIdle();

private:
    Device() = default;

    Loader* loader_ = nullptr;
    Functions functions_{};
    gpu::GpuInfo info_;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queue_family_ = UINT32_MAX;
    VkQueue compute_queue_ = VK_NULL_HANDLE;
    uint32_t compute_queue_family_ = UINT32_MAX;
    uint32_t compute_timestamp_valid_bits_ = 0;
    bool supports_denorm_flush_f32_ = false;
    bool supports_sampler_anisotropy_ = false;
    float max_sampler_anisotropy_ = 1.0f;
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    VkCommandPool compute_command_pool_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory_properties_{};
};

} // namespace vultra::vk
