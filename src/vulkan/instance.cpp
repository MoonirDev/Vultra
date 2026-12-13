#include "vultra/vulkan/instance.hpp"
#include "vultra/core/logging.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <set>

namespace vultra::vk {
namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT types,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void* user_data) {
    const char* type_label = "general";
    if (types & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) type_label = "validation";
    else if (types & VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT) type_label = "performance";

    const bool is_error = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
    const auto level = is_error ? log::Level::Error : log::Level::Warn;
    const std::string message = std::string("[Vulkan ") + type_label + "] " +
                                (data && data->pMessage ? data->pMessage : "(no message)");
    if (user_data != nullptr) {
        static_cast<Instance*>(user_data)->RecordValidationMessage(is_error, message);
    }
    log::Write(level, "vulkan", message);
    return VK_FALSE;
}

std::set<std::string> EnumerateInstanceExtensions(const Functions& fn) {
    std::set<std::string> result;
    uint32_t count = 0;
    if (fn.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS) return result;
    std::vector<VkExtensionProperties> properties(count);
    if (fn.vkEnumerateInstanceExtensionProperties(nullptr, &count, properties.data()) != VK_SUCCESS) return result;
    for (const auto& p : properties) result.emplace(p.extensionName);
    return result;
}

std::set<std::string> EnumerateInstanceLayers(const Functions& fn) {
    std::set<std::string> result;
    uint32_t count = 0;
    if (!fn.vkEnumerateInstanceLayerProperties) return result;
    if (fn.vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS) return result;
    std::vector<VkLayerProperties> properties(count);
    if (fn.vkEnumerateInstanceLayerProperties(&count, properties.data()) != VK_SUCCESS) return result;
    for (const auto& p : properties) result.emplace(p.layerName);
    return result;
}

} // namespace

std::unique_ptr<Instance> Instance::Create(Loader& loader, const Options& options, std::string* error) {
    const auto& fn = loader.functions();
    uint32_t loader_version = VK_API_VERSION_1_0;
    if (fn.vkEnumerateInstanceVersion) {
        fn.vkEnumerateInstanceVersion(&loader_version);
    }
    if (loader_version < VK_API_VERSION_1_1) {
        if (error) *error = "Vulkan loader/instance version 1.1 or newer is required";
        return nullptr;
    }
    const uint32_t requested_version = std::min(
        loader_version,
        static_cast<uint32_t>(options.request_vulkan_1_3 ? VK_API_VERSION_1_3
                                                         : VK_API_VERSION_1_2));

    const auto available_extensions = EnumerateInstanceExtensions(fn);
    const auto available_layers = EnumerateInstanceLayers(fn);

    std::vector<const char*> extensions;
    bool debug_utils = false;
    if (available_extensions.count("VK_EXT_debug_utils") > 0) {
        debug_utils = true;
        extensions.push_back("VK_EXT_debug_utils");
    }
    bool surface_enabled = false;
    if (options.enable_surface) {
        if (available_extensions.count(VK_KHR_SURFACE_EXTENSION_NAME) == 0 ||
            available_extensions.count(VK_KHR_WIN32_SURFACE_EXTENSION_NAME) == 0) {
            if (error) {
                *error = "Vulkan surface extensions are not available "
                         "(VK_KHR_surface / VK_KHR_win32_surface)";
            }
            return nullptr;
        }
        extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
        surface_enabled = true;
    }

    std::vector<const char*> layers;
    std::string validation_note;
    bool validation = false;
    if (options.enable_validation) {
        if (available_layers.count("VK_LAYER_KHRONOS_validation") > 0) {
            layers.push_back("VK_LAYER_KHRONOS_validation");
            validation = true;
            validation_note = "validation layer enabled";
        } else {
            validation_note = "validation requested but VK_LAYER_KHRONOS_validation is not installed";
            log::Write(log::Level::Warn, "vulkan", validation_note);
        }
    }

    VkApplicationInfo app_info{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app_info.pApplicationName = "Vultra Benchmark";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName = "Vultra Runtime";
    app_info.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.apiVersion = requested_version;

    VkInstanceCreateInfo create_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create_info.pApplicationInfo = &app_info;
    create_info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    create_info.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    create_info.enabledLayerCount = static_cast<uint32_t>(layers.size());
    create_info.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

    auto result = std::unique_ptr<Instance>(new Instance());
    result->loader_ = &loader;
    result->api_version_ = requested_version;
    result->validation_enabled_ = validation;
    result->surface_enabled_ = surface_enabled;
    result->validation_note_ = std::move(validation_note);

    const VkResult vk = fn.vkCreateInstance(&create_info, nullptr, &result->instance_);
    if (vk != VK_SUCCESS) {
        if (error) *error = "vkCreateInstance failed (VkResult " + std::to_string(static_cast<int>(vk)) + ")";
        return nullptr;
    }
    log::Write(log::Level::Info, "vulkan",
               "instance API version " +
                   std::to_string(VK_API_VERSION_MAJOR(requested_version)) + "." +
                   std::to_string(VK_API_VERSION_MINOR(requested_version)) + "." +
                   std::to_string(VK_API_VERSION_PATCH(requested_version)));

    if (!loader.LoadInstanceFunctions(result->instance_, error)) {
        return nullptr;
    }

    if (debug_utils && options.enable_debug_messages && loader.functions().vkCreateDebugUtilsMessengerEXT) {
        VkDebugUtilsMessengerCreateInfoEXT messenger_info{
            VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        messenger_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                         VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messenger_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                     VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                     VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messenger_info.pfnUserCallback = DebugCallback;
        messenger_info.pUserData = result.get();
        const VkResult messenger_result =
            loader.functions().vkCreateDebugUtilsMessengerEXT(result->instance_, &messenger_info, nullptr,
                                                              &result->messenger_);
        if (messenger_result != VK_SUCCESS) {
            log::Write(log::Level::Warn, "vulkan", "failed to create debug utils messenger");
        }
    }

    return result;
}

Instance::~Instance() {
    if (!loader_) return;
    auto& fn = loader_->functions();
    if (messenger_ != VK_NULL_HANDLE && fn.vkDestroyDebugUtilsMessengerEXT) {
        fn.vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
        messenger_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE && fn.vkDestroyInstance) {
        fn.vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

uint32_t Instance::validation_error_count() const {
    return validation_error_count_.load(std::memory_order_relaxed);
}

std::string Instance::first_validation_message() const {
    std::lock_guard<std::mutex> lock(validation_mutex_);
    return first_validation_message_;
}

void Instance::RecordValidationMessage(bool is_error, const std::string& message) {
    if (is_error) validation_error_count_.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(validation_mutex_);
    if (first_validation_message_.empty()) first_validation_message_ = message;
}

std::vector<gpu::GpuInfo> Instance::EnumerateGpus(std::string* error) {
    if (!loader_) {
        if (error) *error = "instance has no loader";
        return {};
    }
    return gpu::EnumerateGpus(loader_->functions(), instance_, error);
}

std::vector<const char*> Instance::DeviceExtensionsFor(const gpu::GpuInfo& info, bool enable_external_memory,
                                                       bool enable_host_memory, bool enable_swapchain,
                                                       bool enable_keyed_mutex) {
    std::vector<const char*> extensions;
    if (info.supports_pci_bus_info) extensions.push_back(VK_EXT_PCI_BUS_INFO_EXTENSION_NAME);
    if (enable_swapchain && info.SupportsExtension(VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    if (enable_external_memory && info.supports_external_memory_win32) {
        if (info.SupportsExtension(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME)) {
            extensions.push_back(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
        }
        extensions.push_back(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
        if (enable_keyed_mutex &&
            info.SupportsExtension(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME)) {
            extensions.push_back(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME);
        }
    }
    if (enable_host_memory && info.SupportsExtension(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)) {
        extensions.push_back(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
    }
    return extensions;
}

} // namespace vultra::vk
