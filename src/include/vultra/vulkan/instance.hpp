#pragma once

#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/loader.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace vultra::vk {

class Instance {
public:
    struct Options {
        bool enable_validation = false;
        bool enable_debug_messages = false;
        bool enable_surface = false;
        // SPIR-V 1.6 modules require a Vulkan 1.3 instance/device. Keep the
        // default at 1.2 for the existing probes.
        bool request_vulkan_1_3 = false;
    };

    static std::unique_ptr<Instance> Create(Loader& loader, const Options& options, std::string* error);
    ~Instance();
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    VkInstance handle() const { return instance_; }
    Loader& loader() { return *loader_; }
    const Loader& loader() const { return *loader_; }
    bool validation_enabled() const { return validation_enabled_; }
    bool debug_messenger_active() const { return messenger_ != VK_NULL_HANDLE; }
    bool surface_enabled() const { return surface_enabled_; }
    uint32_t api_version() const { return api_version_; }
    std::string_view validation_note() const { return validation_note_; }
    uint32_t validation_error_count() const;
    // First validation message (empty when none was recorded).
    std::string first_validation_message() const;
    void RecordValidationMessage(bool is_error, const std::string& message);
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
    uint32_t api_version_ = VK_API_VERSION_1_0;
    std::string validation_note_;
    std::atomic<uint32_t> validation_error_count_{0};
    mutable std::mutex validation_mutex_;
    std::string first_validation_message_;
};

} // namespace vultra::vk
