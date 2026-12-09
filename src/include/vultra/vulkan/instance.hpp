#pragma once

#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/loader.hpp"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace vultra::vk {

class Instance {
public:
    struct Options {
        bool enable_validation = false;
        bool enable_debug_messages = false;
        bool enable_surface = false;
    };

    static std::unique_ptr<Instance> Create(Loader& loader, const Options& options, std::string* error);
    ~Instance();
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    VkInstance handle() const { return instance_; }
    Loader& loader() { return *loader_; }
    const Loader& loader() const { return *loader_; }
    bool validation_enabled() const { return validation_enabled_; }
    bool surface_enabled() const { return surface_enabled_; }
    std::string_view validation_note() const { return validation_note_; }
    uint32_t validation_error_count() const;
    std::vector<gpu::GpuInfo> EnumerateGpus(std::string* error);

    // Enables device extensions required for multi-GPU resource sharing when
    // the physical device exposes them. Used by benchmark workers.
    static std::vector<const char*> DeviceExtensionsFor(const gpu::GpuInfo& info,
                                                        bool enable_external_memory = false,
                                                        bool enable_host_memory = false,
                                                        bool enable_swapchain = false,
                                                        bool enable_keyed_mutex = false);

private:
    Instance() = default;
    Loader* loader_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    bool validation_enabled_ = false;
    bool surface_enabled_ = false;
    std::string validation_note_;
    std::atomic<uint32_t> validation_error_count_{0};
};

} // namespace vultra::vk
