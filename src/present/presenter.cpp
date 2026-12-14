#include "vultra/present/presenter.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/vulkan/device.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace vultra::present {
namespace {

std::string VkError(const char* operation, VkResult result) {
    return std::string(operation) + " failed (VkResult " + std::to_string(static_cast<int>(result)) + ")";
}

const std::wstring& WindowClass() {
    static const std::wstring name = L"VultraPresentWindow-" +
                                     std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64());
    return name;
}

struct WindowCleanup {
    HWND window = nullptr;
    ~WindowCleanup() {
        if (window != nullptr) DestroyWindow(window);
        UnregisterClassW(WindowClass().c_str(), GetModuleHandleW(nullptr));
    }
};

HWND CreateWindowForPresent(uint32_t width, uint32_t height, const std::wstring& title,
                            int x, int y, std::string* error) {
    // Borderless: a framed window has a minimum width, which would make the
    // swapchain extent differ from the requested image and break 1:1 validation.
    constexpr DWORD kStyle = WS_POPUP;
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = WindowClass().c_str();
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (RegisterClassW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (error) *error = "RegisterClassW failed";
        return nullptr;
    }

    // Without DPI awareness AdjustWindowRect returns virtualized sizes and the
    // client area (hence the swapchain extent) does not match the request.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    AdjustWindowRect(&rect, kStyle, FALSE);
    HWND window = CreateWindowExW(0, WindowClass().c_str(), title.c_str(), kStyle, x, y,
                                  rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
                                  window_class.hInstance, nullptr);
    if (window == nullptr) {
        if (error) *error = "CreateWindowExW failed";
        UnregisterClassW(WindowClass().c_str(), GetModuleHandleW(nullptr));
        return nullptr;
    }
    ShowWindow(window, SW_SHOWNA);
    UpdateWindow(window);
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return window;
}

void ImageBarrier(const vk::Functions& fn, VkCommandBuffer command_buffer, VkImage image,
                  VkImageLayout old_layout, VkImageLayout new_layout, VkAccessFlags src_access,
                  VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                  VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = src_access;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;
    fn.vkCmdPipelineBarrier(command_buffer, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
}

const char* FormatName(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
        return "R8G8B8A8_UNORM";
    case VK_FORMAT_B8G8R8A8_UNORM:
        return "B8G8R8A8_UNORM";
    default:
        return "unknown";
    }
}

const char* PresentModeName(VkPresentModeKHR mode) {
    switch (mode) {
    case VK_PRESENT_MODE_FIFO_KHR:
        return "fifo";
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return "mailbox";
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return "immediate";
    default:
        return "other";
    }
}

} // namespace

PresentResult PresentFrame(vk::Loader& loader, vk::Instance& instance, const gpu::GpuInfo& gpu,
                           const PresentOptions& options) {
    PresentResult result;
    result.outcome = "present-probe";
    result.api_validation_requested = options.enable_validation;

    if (!instance.surface_enabled()) {
        result.error = "Vulkan instance was not created with surface extensions";
        return result;
    }
    if (options.pixels == nullptr || options.width == 0 || options.height == 0) {
        result.error = "no pixels or invalid dimensions";
        return result;
    }
    if (options.pixels->size() < static_cast<size_t>(options.width) * options.height) {
        result.error = "pixel buffer is smaller than the requested extent";
        return result;
    }
    if (!gpu.physical_device || gpu.graphics_family == UINT32_MAX) {
        result.error = "invalid GPU or graphics queue family";
        return result;
    }

    std::string window_error;
    int window_x = CW_USEDEFAULT;
    int window_y = CW_USEDEFAULT;
    platform::DisplayRect secondary_area;
    if (options.prefer_secondary_display &&
        platform::SecondaryWorkArea(&secondary_area)) {
        window_x = secondary_area.x +
                   static_cast<int>((secondary_area.width - options.width) / 2);
        window_y = secondary_area.y +
                   static_cast<int>((secondary_area.height - options.height) / 2);
    }
    HWND window = CreateWindowForPresent(options.width, options.height, options.window_title,
                                         window_x, window_y, &window_error);
    if (window == nullptr) {
        result.error = window_error;
        return result;
    }
    WindowCleanup window_cleanup{window};
    RECT window_rect{};
    if (GetWindowRect(window, &window_rect)) {
        result.window_x = window_rect.left;
        result.window_y = window_rect.top;
        result.window_width = static_cast<uint32_t>(window_rect.right - window_rect.left);
        result.window_height = static_cast<uint32_t>(window_rect.bottom - window_rect.top);
    }

    const auto& fn = loader.functions();
    if (!fn.vkCreateWin32SurfaceKHR || !fn.vkGetPhysicalDeviceSurfaceSupportKHR ||
        !fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR || !fn.vkGetPhysicalDeviceSurfaceFormatsKHR ||
        !fn.vkGetPhysicalDeviceSurfacePresentModesKHR || !fn.vkDestroySurfaceKHR) {
        result.error = "required Vulkan surface functions are not loaded";
        return result;
    }
    VkWin32SurfaceCreateInfoKHR surface_info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    surface_info.hinstance = GetModuleHandleW(nullptr);
    surface_info.hwnd = window;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkResult vk = fn.vkCreateWin32SurfaceKHR(instance.handle(), &surface_info, nullptr, &surface);
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkCreateWin32SurfaceKHR", vk);
        return result;
    }

    VkBool32 present_supported = VK_FALSE;
    vk = fn.vkGetPhysicalDeviceSurfaceSupportKHR(gpu.physical_device, gpu.graphics_family, surface,
                                                 &present_supported);
    if (vk != VK_SUCCESS || present_supported == VK_FALSE) {
        result.error = "graphics queue family does not support presentation on this surface";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }

    VkSurfaceCapabilitiesKHR caps{};
    vk = fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu.physical_device, surface, &caps);
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", vk);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }

    uint32_t format_count = 0;
    vk = fn.vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical_device, surface, &format_count, nullptr);
    if (vk != VK_SUCCESS || format_count == 0) {
        result.error = "no surface formats reported";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    vk = fn.vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical_device, surface, &format_count,
                                                 formats.data());
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkGetPhysicalDeviceSurfaceFormatsKHR", vk);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    VkSurfaceFormatKHR chosen{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
        chosen.format = VK_FORMAT_R8G8B8A8_UNORM;
        chosen.colorSpace = formats[0].colorSpace;
    } else {
        for (const auto& candidate : formats) {
            if (candidate.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) continue;
            if (candidate.format == VK_FORMAT_R8G8B8A8_UNORM ||
                candidate.format == VK_FORMAT_B8G8R8A8_UNORM) {
                chosen = candidate;
                break;
            }
        }
    }
    if (chosen.format == VK_FORMAT_UNDEFINED) {
        result.error = "no R8G8B8A8_UNORM/B8G8R8A8_UNORM surface format";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    result.format = FormatName(chosen.format);

    uint32_t mode_count = 0;
    vk = fn.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu.physical_device, surface, &mode_count, nullptr);
    if (vk != VK_SUCCESS || mode_count == 0) {
        result.error = "no present modes reported";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    std::vector<VkPresentModeKHR> modes(mode_count);
    vk = fn.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu.physical_device, surface, &mode_count,
                                                      modes.data());
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkGetPhysicalDeviceSurfacePresentModesKHR", vk);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
    if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()) {
        present_mode = VK_PRESENT_MODE_MAILBOX_KHR;
    }
    result.present_mode = PresentModeName(present_mode);

    if (caps.currentExtent.width == 0 || caps.currentExtent.height == 0) {
        result.error = "surface has a zero extent (window minimized?)";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0) {
        result.error = "swapchain images do not support TRANSFER_DST";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX || extent.height == UINT32_MAX) {
        extent.width = std::clamp(options.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(options.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    result.width = extent.width;
    result.height = extent.height;

    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0) {
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    const bool can_readback = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0 &&
                              extent.width == options.width && extent.height == options.height;
    if (can_readback) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    VkCompositeAlphaFlagBitsKHR composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((caps.supportedCompositeAlpha & composite_alpha) == 0) {
        if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0) {
            composite_alpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0) {
            composite_alpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
        } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) != 0) {
            composite_alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        } else {
            result.error = "no supported composite alpha mode";
            fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
            return result;
        }
    }

    const uint32_t image_count = std::max(2u, caps.minImageCount);
    VkSwapchainCreateInfoKHR swapchain_info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    swapchain_info.surface = surface;
    swapchain_info.minImageCount = image_count;
    swapchain_info.imageFormat = chosen.format;
    swapchain_info.imageColorSpace = chosen.colorSpace;
    swapchain_info.imageExtent = extent;
    swapchain_info.imageArrayLayers = 1;
    swapchain_info.imageUsage = usage;
    swapchain_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    swapchain_info.preTransform = caps.currentTransform;
    swapchain_info.compositeAlpha = composite_alpha;
    swapchain_info.presentMode = present_mode;
    swapchain_info.clipped = VK_TRUE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    auto device = vk::Device::Create(loader, gpu, options.enable_validation, &result.error, false,
                                     false, true);
    if (!device) {
        if (result.error.empty()) result.error = "failed to create presentation device";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    if (!device->fn().vkCreateSwapchainKHR || !device->fn().vkDestroySwapchainKHR ||
        !device->fn().vkGetSwapchainImagesKHR || !device->fn().vkAcquireNextImageKHR ||
        !device->fn().vkQueuePresentKHR) {
        result.error = "required Vulkan swapchain functions are not loaded";
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    vk = device->fn().vkCreateSwapchainKHR(device->handle(), &swapchain_info, nullptr, &swapchain);
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkCreateSwapchainKHR", vk);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }

    uint32_t swapchain_image_count = 0;
    vk = device->fn().vkGetSwapchainImagesKHR(device->handle(), swapchain, &swapchain_image_count, nullptr);
    std::vector<VkImage> swapchain_images(swapchain_image_count);
    if (vk == VK_SUCCESS) {
        vk = device->fn().vkGetSwapchainImagesKHR(device->handle(), swapchain, &swapchain_image_count,
                                                  swapchain_images.data());
    }
    if (vk != VK_SUCCESS || swapchain_image_count == 0) {
        result.error = "failed to get swapchain images";
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    std::vector<uint8_t> upload_bytes(static_cast<size_t>(options.width) * options.height * 4);
    const auto* source = reinterpret_cast<const uint8_t*>(options.pixels->data());
    if (chosen.format == VK_FORMAT_R8G8B8A8_UNORM) {
        std::memcpy(upload_bytes.data(), source, upload_bytes.size());
    } else {
        for (size_t i = 0; i < upload_bytes.size(); i += 4) {
            upload_bytes[i + 0] = source[i + 2];
            upload_bytes[i + 1] = source[i + 1];
            upload_bytes[i + 2] = source[i + 0];
            upload_bytes[i + 3] = source[i + 3];
        }
    }
    result.composed_checksum =
        vultra::checksum::Fnv1a64(source, static_cast<size_t>(options.width) * options.height * 4);
    result.upload_checksum = vultra::checksum::Fnv1a64(upload_bytes.data(), upload_bytes.size());

    // The upload image is transfer-only; no view is needed.
    vk::ImageAllocation upload_image = device->CreateImage2D(
        options.width, options.height, chosen.format,
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &result.error, false);
    if (!upload_image.image) {
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    vk::BufferAllocation staging = device->CreateBuffer(
        upload_bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &result.error,
        true);
    if (!staging.buffer) {
        device->DestroyImage(upload_image);
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    std::memcpy(staging.mapped, upload_bytes.data(), upload_bytes.size());

    vk::BufferAllocation readback{};
    if (can_readback) {
        readback = device->CreateBuffer(
            static_cast<size_t>(extent.width) * extent.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &result.error, true);
        if (!readback.buffer) {
            device->DestroyBuffer(staging);
            device->DestroyImage(upload_image);
                device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
            fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
            return result;
        }
    }

    VkFence fence = device->CreateFence(false, &result.error);
    if (fence == VK_NULL_HANDLE) {
        if (readback.buffer) device->DestroyBuffer(readback);
        device->DestroyBuffer(staging);
        device->DestroyImage(upload_image);
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }

    uint32_t image_index = 0;
    const VkResult acquire = device->fn().vkAcquireNextImageKHR(
        device->handle(), swapchain, UINT64_MAX, VK_NULL_HANDLE, fence, &image_index);
    result.acquire_result = static_cast<int32_t>(acquire);
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        result.error = VkError("vkAcquireNextImageKHR", acquire);
        device->fn().vkDestroyFence(device->handle(), fence, nullptr);
        if (readback.buffer) device->DestroyBuffer(readback);
        device->DestroyBuffer(staging);
        device->DestroyImage(upload_image);
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    vk = device->fn().vkWaitForFences(device->handle(), 1, &fence, VK_TRUE, UINT64_MAX);
    device->fn().vkResetFences(device->handle(), 1, &fence);
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkWaitForFences (acquire)", vk);
        device->fn().vkDestroyFence(device->handle(), fence, nullptr);
        if (readback.buffer) device->DestroyBuffer(readback);
        device->DestroyBuffer(staging);
        device->DestroyImage(upload_image);
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }

    VkCommandBuffer command_buffer = device->AllocateCommandBuffer(&result.error);
    if (command_buffer == VK_NULL_HANDLE) {
        device->fn().vkDestroyFence(device->handle(), fence, nullptr);
        if (readback.buffer) device->DestroyBuffer(readback);
        device->DestroyBuffer(staging);
        device->DestroyImage(upload_image);
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk = device->fn().vkBeginCommandBuffer(command_buffer, &begin);
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkBeginCommandBuffer", vk);
        device->FreeCommandBuffer(command_buffer);
        device->fn().vkDestroyFence(device->handle(), fence, nullptr);
        if (readback.buffer) device->DestroyBuffer(readback);
        device->DestroyBuffer(staging);
        device->DestroyImage(upload_image);
        device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
        fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);
        return result;
    }

    ImageBarrier(device->fn(), command_buffer, upload_image.image, VK_IMAGE_LAYOUT_UNDEFINED,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy_region{};
    copy_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy_region.imageSubresource.layerCount = 1;
    copy_region.imageExtent = {options.width, options.height, 1};
    device->fn().vkCmdCopyBufferToImage(command_buffer, staging.buffer, upload_image.image,
                                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy_region);
    ImageBarrier(device->fn(), command_buffer, upload_image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_PIPELINE_STAGE_TRANSFER_BIT);

    ImageBarrier(device->fn(), command_buffer, swapchain_images[image_index], VK_IMAGE_LAYOUT_UNDEFINED,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkImageBlit blit{};
    blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.srcSubresource.layerCount = 1;
    blit.srcOffsets[1] = {static_cast<int32_t>(options.width), static_cast<int32_t>(options.height), 1};
    blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.dstSubresource.layerCount = 1;
    blit.dstOffsets[1] = {static_cast<int32_t>(extent.width), static_cast<int32_t>(extent.height), 1};
    device->fn().vkCmdBlitImage(command_buffer, upload_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                swapchain_images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                &blit, VK_FILTER_NEAREST);

    if (can_readback) {
        ImageBarrier(device->fn(), command_buffer, swapchain_images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy read_region{};
        read_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        read_region.imageSubresource.layerCount = 1;
        read_region.imageExtent = {extent.width, extent.height, 1};
        device->fn().vkCmdCopyImageToBuffer(command_buffer, swapchain_images[image_index],
                                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1,
                                            &read_region);
        ImageBarrier(device->fn(), command_buffer, swapchain_images[image_index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    } else {
        ImageBarrier(device->fn(), command_buffer, swapchain_images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    }

    vk = device->fn().vkEndCommandBuffer(command_buffer);
    if (vk != VK_SUCCESS) {
        result.error = VkError("vkEndCommandBuffer", vk);
    } else {
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command_buffer;
        vk = device->fn().vkQueueSubmit(device->queue(), 1, &submit, fence);
        if (vk != VK_SUCCESS) {
            result.error = VkError("vkQueueSubmit", vk);
        } else {
            vk = device->fn().vkWaitForFences(device->handle(), 1, &fence, VK_TRUE, UINT64_MAX);
            if (vk != VK_SUCCESS) {
                result.error = VkError("vkWaitForFences (submit)", vk);
            } else if (can_readback) {
                result.readback_supported = true;
                result.validation_attempted = true;
                const auto* readback_bytes = static_cast<const uint8_t*>(readback.mapped);
                result.readback_checksum = vultra::checksum::Fnv1a64(
                    readback_bytes, static_cast<size_t>(extent.width) * extent.height * 4);
                bool match = true;
                if (chosen.format == VK_FORMAT_R8G8B8A8_UNORM) {
                    match = std::memcmp(readback_bytes, source, upload_bytes.size()) == 0;
                } else {
                    // The swapchain is BGRA; compare it back to the composed RGBA
                    // source so a wrong swizzle cannot pass validation.
                    for (size_t i = 0; i < upload_bytes.size(); i += 4) {
                        if (readback_bytes[i + 0] != source[i + 2] ||
                            readback_bytes[i + 1] != source[i + 1] ||
                            readback_bytes[i + 2] != source[i + 0] ||
                            readback_bytes[i + 3] != source[i + 3]) {
                            match = false;
                            break;
                        }
                    }
                }
                result.readback_match = match;
                result.validated = match;
            }
        }
    }

    if (result.error.empty()) {
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain;
        present.pImageIndices = &image_index;
        const VkResult present_result = device->fn().vkQueuePresentKHR(device->queue(), &present);
        result.present_result = static_cast<int32_t>(present_result);
        result.presented = present_result == VK_SUCCESS || present_result == VK_SUBOPTIMAL_KHR;
        if (!result.presented) {
            result.error = VkError("vkQueuePresentKHR", present_result);
        }
        device->WaitIdle();
    }

    device->FreeCommandBuffer(command_buffer);
    device->fn().vkDestroyFence(device->handle(), fence, nullptr);
    if (readback.buffer) device->DestroyBuffer(readback);
    device->DestroyBuffer(staging);
    device->DestroyImage(upload_image);
    device->fn().vkDestroySwapchainKHR(device->handle(), swapchain, nullptr);
    fn.vkDestroySurfaceKHR(instance.handle(), surface, nullptr);

    result.success = result.presented && result.validated;
    if (result.presented && result.validated) {
        result.outcome = "presented-validated";
    } else if (result.presented && result.validation_attempted) {
        result.outcome = "presented-readback-mismatch";
    } else if (result.presented) {
        result.outcome = "presented-unvalidated";
    } else {
        result.outcome = "failed";
    }
    return result;
}

json::Value PresentResultToJson(const PresentResult& result, const std::string& build,
                                const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_present_distributed");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("presented", result.presented);
    root.Set("validation_attempted", result.validation_attempted);
    root.Set("validated", result.validated);
    root.Set("readback_supported", result.readback_supported);
    root.Set("readback_match", result.readback_match);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("composed_checksum", json::HexU64(result.composed_checksum));
    root.Set("upload_checksum", json::HexU64(result.upload_checksum));
    root.Set("readback_checksum", json::HexU64(result.readback_checksum));
    root.Set("acquire_result", result.acquire_result);
    root.Set("present_result", result.present_result);
    root.Set("format", result.format);
    root.Set("present_mode", result.present_mode);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("note",
             "One composed frame is uploaded, blitted into a Win32 Vulkan swapchain image, "
             "optionally read back for exact comparison, and presented once. No game process "
             "is involved.");
    return root;
}

} // namespace vultra::present
