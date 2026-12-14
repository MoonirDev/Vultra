// Vultra D3D12 translation helper (first increment).
//
// The d3d12.dll proxy cannot link vultra_core (it would import d3d12.lib, i.e.
// itself), so the Vulkan side lives here and the proxy loads this DLL at
// runtime. This increment creates the Vulkan device matching the D3D12
// adapter LUID and mirrors a committed resource as a Vulkan buffer (or a
// RGBA8 image), then releases it - proving the translation boundary.

#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/device.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace vk = vultra::vk;

namespace {

struct MirrorState {
    vk::Loader loader;
    std::unique_ptr<vk::Instance> instance;
    std::unique_ptr<vk::Device> device;
    uint64_t luid = 0;
    bool initialized = false;
    std::mutex mutex;
};

MirrorState g_state;

struct Mirror {
    bool is_buffer = false;
    vk::BufferAllocation buffer;
    vk::ImageAllocation image;
};

std::map<unsigned long long, Mirror> g_mirrors;
unsigned long long g_next_mirror = 1;

void CleanupMirror() {
    std::lock_guard<std::mutex> lock(g_state.mutex);
    g_state.device.reset();
    g_state.instance.reset();
    g_state.initialized = false;
}

bool EnsureDevice(uint64_t luid, std::string* error) {
    if (g_state.initialized && g_state.luid == luid && g_state.device) return true;
    if (!g_state.loader.Initialize(error)) return false;
    vk::Instance::Options options;
    g_state.instance = vk::Instance::Create(g_state.loader, options, error);
    if (!g_state.instance) return false;
    const auto gpus = g_state.instance->EnumerateGpus(error);
    const vultra::gpu::GpuInfo* selected = nullptr;
    for (const auto& gpu : gpus) {
        if (gpu.has_device_luid && gpu.device_luid == luid) {
            selected = &gpu;
            break;
        }
    }
    if (selected == nullptr) {
        if (error) *error = "no Vulkan GPU matches the D3D12 adapter LUID";
        return false;
    }
    g_state.device = vk::Device::Create(g_state.loader, *selected, false, error);
    if (!g_state.device) return false;
    g_state.luid = luid;
    g_state.initialized = true;
    return true;
}

} // namespace

// Destroys the Vulkan objects. The proxy calls this when the D3D12 device
// wrapper is released - i.e. from the application's main thread, before any
// DLL unload begins.
extern "C" __declspec(dllexport) void vultra_d3d12_shutdown() {
    std::lock_guard<std::mutex> lock(g_state.mutex);
    g_state.device.reset();
    g_state.instance.reset();
    g_state.initialized = false;
}

// Mirrors a D3D12 resource and keeps it alive; returns its id (0 on failure).
extern "C" __declspec(dllexport) unsigned long long vultra_d3d12_mirror_resource(
    unsigned long long adapter_luid, unsigned dimension,
    unsigned long long width, unsigned height, unsigned depth_or_array,
    unsigned format, unsigned mips, char* error, size_t error_size) {
    std::lock_guard<std::mutex> lock(g_state.mutex);
    std::string message;
    if (!EnsureDevice(adapter_luid, &message)) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "%s", message.c_str());
        }
        return -1;
    }
    int status = 0;
    if (dimension == 1 /* D3D12_RESOURCE_DIMENSION_BUFFER */) {
        auto buffer = g_state.device->CreateBuffer(
            static_cast<size_t>(width),
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &message, false);
        if (!buffer.buffer) {
            status = -1;
        } else {
            std::snprintf(error != nullptr ? error : nullptr,
                          error != nullptr ? error_size : 0,
                          "Vulkan buffer mirrored (%llu bytes)",
                          static_cast<unsigned long long>(buffer.allocation_size));
            Mirror mirror;
            mirror.is_buffer = true;
            mirror.buffer = buffer;
            g_mirrors[g_next_mirror] = mirror;
            return g_next_mirror++;
        }
    } else if (dimension == 3 /* D3D12_RESOURCE_DIMENSION_TEXTURE2D */) {
        const VkFormat vk_format = format == 28 ? VK_FORMAT_R8G8B8A8_UNORM
                                  : format == 29 ? VK_FORMAT_R8G8B8A8_SRGB
                                                 : VK_FORMAT_UNDEFINED;
        if (vk_format == VK_FORMAT_UNDEFINED) {
            status = -1;
            message = "texture format is not mirrored yet";
        } else {
            auto image = g_state.device->CreateImage2D(
                static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                vk_format, VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                               VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT, &message, false, mips == 0 ? 1 : mips,
                depth_or_array == 0 ? 1 : depth_or_array);
            if (!image.image) {
                status = -1;
            } else {
                std::snprintf(error != nullptr ? error : nullptr,
                              error != nullptr ? error_size : 0,
                              "Vulkan image mirrored (%llux%u)",
                              static_cast<unsigned long long>(width), height);
                Mirror mirror;
                mirror.image = image;
                g_mirrors[g_next_mirror] = mirror;
                return g_next_mirror++;
            }
        }
    } else {
        status = -1;
        message = "resource dimension is not mirrored yet";
    }
    if (status != 0 && error != nullptr && error_size > 0) {
        std::snprintf(error, error_size, "%s", message.c_str());
    }
    return 0;
}

// Clears a mirrored image to the given color, like a D3D12 render-target clear.
extern "C" __declspec(dllexport) int vultra_d3d12_clear_image(
    unsigned long long id, float red, float green, float blue, float alpha) {
    std::lock_guard<std::mutex> lock(g_state.mutex);
    const auto found = g_mirrors.find(id);
    if (found == g_mirrors.end() || found->second.is_buffer ||
        g_state.device == nullptr) {
        return -1;
    }
    const auto& fn = g_state.device->fn();
    std::string message;
    VkCommandBuffer command_buffer =
        g_state.device->AllocateCommandBuffer(&message);
    if (command_buffer == VK_NULL_HANDLE) return -1;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    fn.vkBeginCommandBuffer(command_buffer, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = found->second.image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    VkClearColorValue color{};
    color.float32[0] = red;
    color.float32[1] = green;
    color.float32[2] = blue;
    color.float32[3] = alpha;
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(command_buffer, found->second.image.image,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1,
                            &range);
    fn.vkEndCommandBuffer(command_buffer);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer;
    const VkResult submit_result =
        fn.vkQueueSubmit(g_state.device->queue(), 1, &submit, VK_NULL_HANDLE);
    g_state.device->WaitIdle();
    g_state.device->FreeCommandBuffer(command_buffer);
    return submit_result == VK_SUCCESS ? 0 : -1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    (void)reason;
    // Deliberately no Vulkan teardown here: the loader may already be
    // shutting down when this DLL detaches. The process exit reclaims it.
    return TRUE;
}
