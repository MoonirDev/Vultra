#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

namespace vultra::vk {

#define VULTRA_VK_GLOBAL_FUNCTIONS(X)          \
    X(vkGetInstanceProcAddr)                   \
    X(vkEnumerateInstanceVersion)              \
    X(vkEnumerateInstanceExtensionProperties)  \
    X(vkEnumerateInstanceLayerProperties)      \
    X(vkCreateInstance)

#define VULTRA_VK_INSTANCE_FUNCTIONS(X)            \
    X(vkDestroyInstance)                           \
    X(vkEnumeratePhysicalDevices)                  \
    X(vkEnumeratePhysicalDeviceGroups)             \
    X(vkGetPhysicalDeviceProperties2)              \
    X(vkGetPhysicalDeviceFeatures2)                \
    X(vkGetPhysicalDeviceMemoryProperties2)        \
    X(vkGetPhysicalDeviceQueueFamilyProperties)    \
    X(vkEnumerateDeviceExtensionProperties)        \
    X(vkGetPhysicalDeviceExternalBufferProperties) \
    X(vkGetPhysicalDeviceExternalSemaphoreProperties) \
    X(vkGetPhysicalDeviceExternalFenceProperties)  \
    X(vkGetPhysicalDeviceFormatProperties2)        \
    X(vkGetPhysicalDeviceImageFormatProperties2)   \
    X(vkGetPhysicalDeviceSurfaceSupportKHR)        \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)   \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR)        \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR)   \
    X(vkDestroySurfaceKHR)                         \
    X(vkCreateWin32SurfaceKHR)                     \
    X(vkCreateDevice)                              \
    X(vkGetDeviceProcAddr)                         \
    X(vkCreateDebugUtilsMessengerEXT)              \
    X(vkDestroyDebugUtilsMessengerEXT)

#define VULTRA_VK_DEVICE_FUNCTIONS(X)              \
    X(vkDestroyDevice)                             \
    X(vkGetDeviceQueue)                            \
    X(vkDeviceWaitIdle)                            \
    X(vkQueueWaitIdle)                             \
    X(vkQueueSubmit)                               \
    X(vkCreateCommandPool)                         \
    X(vkDestroyCommandPool)                        \
    X(vkResetCommandPool)                          \
    X(vkAllocateCommandBuffers)                    \
    X(vkFreeCommandBuffers)                        \
    X(vkBeginCommandBuffer)                        \
    X(vkEndCommandBuffer)                          \
    X(vkResetCommandBuffer)                        \
    X(vkCmdPipelineBarrier)                        \
    X(vkCmdCopyBuffer)                             \
    X(vkCmdCopyBufferToImage)                      \
    X(vkCmdCopyImageToBuffer)                      \
    X(vkCmdCopyImage)                              \
    X(vkCmdBlitImage)                              \
    X(vkCmdClearColorImage)                        \
    X(vkCmdFillBuffer)                             \
    X(vkCmdWriteTimestamp)                         \
    X(vkCmdBindPipeline)                           \
    X(vkCmdBindDescriptorSets)                     \
    X(vkCmdBindVertexBuffers)                      \
    X(vkCmdBindIndexBuffer)                        \
    X(vkCmdDispatch)                               \
    X(vkCmdPushConstants)                          \
    X(vkCmdBeginRenderPass)                        \
    X(vkCmdEndRenderPass)                          \
    X(vkCmdDraw)                                   \
    X(vkCmdDrawIndexed)                            \
    X(vkCmdDrawIndirect)                           \
    X(vkCmdDrawIndexedIndirect)                    \
    X(vkCmdSetViewport)                            \
    X(vkCmdSetScissor)                             \
    X(vkCmdSetBlendConstants)                      \
    X(vkCreateSampler)                             \
    X(vkDestroySampler)                            \
    X(vkCreateBuffer)                              \
    X(vkDestroyBuffer)                             \
    X(vkGetBufferMemoryRequirements)               \
    X(vkAllocateMemory)                            \
    X(vkFreeMemory)                                \
    X(vkMapMemory)                                 \
    X(vkUnmapMemory)                               \
    X(vkBindBufferMemory)                          \
    X(vkGetMemoryHostPointerPropertiesEXT)         \
    X(vkCreateImage)                               \
    X(vkDestroyImage)                              \
    X(vkGetImageMemoryRequirements)                \
    X(vkBindImageMemory)                           \
    X(vkCreateImageView)                           \
    X(vkDestroyImageView)                          \
    X(vkCreateShaderModule)                        \
    X(vkDestroyShaderModule)                       \
    X(vkCreateDescriptorSetLayout)                 \
    X(vkDestroyDescriptorSetLayout)                \
    X(vkCreateDescriptorPool)                      \
    X(vkDestroyDescriptorPool)                     \
    X(vkAllocateDescriptorSets)                    \
    X(vkUpdateDescriptorSets)                      \
    X(vkCreatePipelineLayout)                      \
    X(vkDestroyPipelineLayout)                     \
    X(vkCreateComputePipelines)                    \
    X(vkCreateGraphicsPipelines)                   \
    X(vkDestroyPipeline)                           \
    X(vkCreateRenderPass)                          \
    X(vkDestroyRenderPass)                         \
    X(vkCreateFramebuffer)                         \
    X(vkDestroyFramebuffer)                         \
    X(vkCreateFence)                               \
    X(vkDestroyFence)                              \
    X(vkWaitForFences)                             \
    X(vkResetFences)                               \
    X(vkCreateQueryPool)                           \
    X(vkDestroyQueryPool)                          \
    X(vkCmdResetQueryPool)                         \
    X(vkGetQueryPoolResults)                       \
    X(vkCreateSwapchainKHR)                        \
    X(vkDestroySwapchainKHR)                       \
    X(vkGetSwapchainImagesKHR)                     \
    X(vkAcquireNextImageKHR)                       \
    X(vkQueuePresentKHR)

struct Functions {
#define VULTRA_DECLARE_FN(name) PFN_##name name = nullptr;
    VULTRA_VK_GLOBAL_FUNCTIONS(VULTRA_DECLARE_FN)
    VULTRA_VK_INSTANCE_FUNCTIONS(VULTRA_DECLARE_FN)
    VULTRA_VK_DEVICE_FUNCTIONS(VULTRA_DECLARE_FN)
#undef VULTRA_DECLARE_FN
};

// Owns a dynamically loaded Vulkan loader. Vultra never links vulkan-1.lib.
class Loader {
public:
    Loader() = default;
    ~Loader();
    Loader(const Loader&) = delete;
    Loader& operator=(const Loader&) = delete;

    bool Initialize(std::string* error);
    bool LoadInstanceFunctions(VkInstance instance, std::string* error);
    bool LoadDeviceFunctions(VkDevice device, Functions* functions, std::string* error) const;

    const Functions& functions() const { return functions_; }
    VkInstance instance() const { return instance_; }
    const std::string& loaderPath() const { return loader_path_; }
    const std::string& driverFiles() const { return driver_files_; }
    const std::string& diagnostics() const { return diagnostics_; }

private:
    void* module_ = nullptr;
    Functions functions_{};
    VkInstance instance_ = VK_NULL_HANDLE; // borrowed; owned by Instance
    std::string loader_path_;
    std::string driver_files_;
    std::string diagnostics_;
};

} // namespace vultra::vk
