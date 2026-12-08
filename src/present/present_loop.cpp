#include "vultra/present/present_loop.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/vulkan/device.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace vultra::present {
namespace {

std::string VkError(const char* operation, VkResult result) {
    return std::string(operation) + " failed (VkResult " + std::to_string(static_cast<int>(result)) + ")";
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

struct LoopWindowState {
    bool ready = false;
    bool resized = false;
    bool minimized = false;
    bool close_requested = false;
};

const std::wstring& WindowClass() {
    static const std::wstring name = L"VultraPresentLoop-" +
                                     std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64());
    return name;
}

LRESULT CALLBACK LoopWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    LoopWindowState* state =
        reinterpret_cast<LoopWindowState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (state != nullptr) {
        if (message == WM_SIZE && state->ready) {
            state->resized = true;
            state->minimized = wparam == SIZE_MINIMIZED;
        }
        if (message == WM_CLOSE) state->close_requested = true;
    }
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

HWND CreateLoopWindow(uint32_t width, uint32_t height, LoopWindowState* state, std::string* error) {
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = LoopWindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = WindowClass().c_str();
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (RegisterClassW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (error) *error = "RegisterClassW failed";
        return nullptr;
    }
    RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND window = CreateWindowExW(0, WindowClass().c_str(), L"Vultra distributed presentation loop",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
                                  window_class.hInstance, nullptr);
    if (window == nullptr) {
        if (error) *error = "CreateWindowExW failed";
        UnregisterClassW(WindowClass().c_str(), GetModuleHandleW(nullptr));
        return nullptr;
    }
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    ShowWindow(window, SW_SHOWNA);
    UpdateWindow(window);
    state->ready = true;
    state->resized = false;
    state->minimized = false;
    return window;
}

void PumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

void SleepUntilPrecise(std::chrono::steady_clock::time_point deadline) {
    constexpr auto kSpinWindow = std::chrono::milliseconds(2);
    const auto now = std::chrono::steady_clock::now();
    if (deadline > now + kSpinWindow) {
        std::this_thread::sleep_until(deadline - kSpinWindow);
    }
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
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

enum class FrameStatus { Presented, RecreateAndRetry, Paused, Failed };

class LoopPresenter {
public:
    LoopPresenter(vk::Loader& loader, vk::Instance& instance, const gpu::GpuInfo& gpu,
                  uint32_t base_width, uint32_t base_height)
        : loader_(loader),
          instance_(instance),
          gpu_(gpu),
          base_width_(base_width),
          base_height_(base_height) {}

    ~LoopPresenter() { Cleanup(); }

    bool Initialize(std::string* error) {
        state_ = {};
        window_ = CreateLoopWindow(base_width_, base_height_, &state_, error);
        if (window_ == nullptr) return false;

        const auto& fn = loader_.functions();
        if (!fn.vkCreateWin32SurfaceKHR || !fn.vkGetPhysicalDeviceSurfaceSupportKHR ||
            !fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR ||
            !fn.vkGetPhysicalDeviceSurfaceFormatsKHR ||
            !fn.vkGetPhysicalDeviceSurfacePresentModesKHR || !fn.vkDestroySurfaceKHR) {
            if (error) *error = "required Vulkan surface functions are not loaded";
            return false;
        }
        VkWin32SurfaceCreateInfoKHR surface_info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        surface_info.hinstance = GetModuleHandleW(nullptr);
        surface_info.hwnd = window_;
        VkResult vk =
            fn.vkCreateWin32SurfaceKHR(instance_.handle(), &surface_info, nullptr, &surface_);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkCreateWin32SurfaceKHR", vk);
            return false;
        }

        VkBool32 present_supported = VK_FALSE;
        vk = fn.vkGetPhysicalDeviceSurfaceSupportKHR(gpu_.physical_device, gpu_.graphics_family,
                                                     surface_, &present_supported);
        if (vk != VK_SUCCESS || present_supported == VK_FALSE) {
            if (error) *error = "graphics queue family does not support presentation";
            return false;
        }

        if (!ChooseFormatAndMode(error)) return false;

        device_ = vk::Device::Create(loader_, gpu_, instance_.validation_enabled(), error, false,
                                     false, true);
        if (!device_) {
            if (error && error->empty()) *error = "failed to create presentation device";
            return false;
        }
        if (!device_->fn().vkCreateSwapchainKHR || !device_->fn().vkDestroySwapchainKHR ||
            !device_->fn().vkGetSwapchainImagesKHR || !device_->fn().vkAcquireNextImageKHR ||
            !device_->fn().vkQueuePresentKHR) {
            if (error) *error = "required Vulkan swapchain functions are not loaded";
            return false;
        }

        upload_image_ = device_->CreateImage2D(
            base_width_, base_height_, format_,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, error, false);
        if (!upload_image_.image) return false;
        const VkDeviceSize base_bytes =
            static_cast<VkDeviceSize>(base_width_) * base_height_ * sizeof(uint32_t);
        upload_scratch_.resize(static_cast<size_t>(base_bytes));
        staging_ = device_->CreateBuffer(
            base_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, error,
            true);
        if (!staging_.buffer) return false;
        readback_ = device_->CreateBuffer(
            base_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, error,
            true);
        if (!readback_.buffer) return false;
        fence_ = device_->CreateFence(false, error);
        if (fence_ == VK_NULL_HANDLE) return false;
        command_buffer_ = device_->AllocateCommandBuffer(error);
        if (command_buffer_ == VK_NULL_HANDLE) return false;

        return CreateSwapchain(error);
    }

    FrameStatus PresentFrame(const std::vector<uint32_t>& pixels, bool* validated, bool* mismatch,
                             bool* out_of_date, bool* suboptimal, std::string* error) {
        *validated = false;
        *mismatch = false;
        *out_of_date = false;
        *suboptimal = false;
        if (pixels.size() < static_cast<size_t>(base_width_) * base_height_) {
            if (error) *error = "frame buffer is smaller than the base extent";
            return FrameStatus::Failed;
        }
        if (swapchain_ == VK_NULL_HANDLE) {
            if (error) *error = "no swapchain";
            return FrameStatus::Failed;
        }

        const auto* source = reinterpret_cast<const uint8_t*>(pixels.data());
        if (format_ == VK_FORMAT_R8G8B8A8_UNORM) {
            std::memcpy(upload_scratch_.data(), source, upload_scratch_.size());
        } else {
            for (size_t i = 0; i < upload_scratch_.size(); i += 4) {
                upload_scratch_[i + 0] = source[i + 2];
                upload_scratch_[i + 1] = source[i + 1];
                upload_scratch_[i + 2] = source[i + 0];
                upload_scratch_[i + 3] = source[i + 3];
            }
        }
        std::memcpy(staging_.mapped, upload_scratch_.data(), upload_scratch_.size());

        VkResult vk = device_->fn().vkResetCommandBuffer(command_buffer_, 0);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkResetCommandBuffer", vk);
            return FrameStatus::Failed;
        }
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk = device_->fn().vkBeginCommandBuffer(command_buffer_, &begin);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkBeginCommandBuffer", vk);
            return FrameStatus::Failed;
        }

        ImageBarrier(device_->fn(), command_buffer_, upload_image_.image, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy_region{};
        copy_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy_region.imageSubresource.layerCount = 1;
        copy_region.imageExtent = {base_width_, base_height_, 1};
        device_->fn().vkCmdCopyBufferToImage(command_buffer_, staging_.buffer, upload_image_.image,
                                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                             &copy_region);
        ImageBarrier(device_->fn(), command_buffer_, upload_image_.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

        uint32_t image_index = 0;
        VkResult acquire = device_->fn().vkAcquireNextImageKHR(
            device_->handle(), swapchain_, UINT64_MAX, VK_NULL_HANDLE, fence_, &image_index);
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
            if (minimized()) return FrameStatus::Paused;
            *out_of_date = true;
            if (error) *error = "swapchain out of date (acquire)";
            return FrameStatus::RecreateAndRetry;
        }
        if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
            if (error) *error = VkError("vkAcquireNextImageKHR", acquire);
            return FrameStatus::Failed;
        }
        if (acquire == VK_SUBOPTIMAL_KHR) *suboptimal = true;

        vk = device_->fn().vkWaitForFences(device_->handle(), 1, &fence_, VK_TRUE, UINT64_MAX);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkWaitForFences (acquire)", vk);
            return FrameStatus::Failed;
        }
        vk = device_->fn().vkResetFences(device_->handle(), 1, &fence_);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkResetFences (acquire)", vk);
            return FrameStatus::Failed;
        }

        ImageBarrier(device_->fn(), command_buffer_, images_[image_index],
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                     VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkImageBlit blit{};
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.layerCount = 1;
        blit.srcOffsets[1] = {static_cast<int32_t>(base_width_),
                              static_cast<int32_t>(base_height_), 1};
        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.layerCount = 1;
        blit.dstOffsets[1] = {static_cast<int32_t>(extent_.width),
                              static_cast<int32_t>(extent_.height), 1};
        device_->fn().vkCmdBlitImage(command_buffer_, upload_image_.image,
                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images_[image_index],
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                                     VK_FILTER_NEAREST);

        if (readback_supported_) {
            ImageBarrier(device_->fn(), command_buffer_, images_[image_index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy read_region{};
            read_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            read_region.imageSubresource.layerCount = 1;
            read_region.imageExtent = {extent_.width, extent_.height, 1};
            device_->fn().vkCmdCopyImageToBuffer(
                command_buffer_, images_[image_index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                readback_.buffer, 1, &read_region);
            ImageBarrier(device_->fn(), command_buffer_, images_[image_index],
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         VK_ACCESS_TRANSFER_READ_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        } else {
            ImageBarrier(device_->fn(), command_buffer_, images_[image_index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        }

        vk = device_->fn().vkEndCommandBuffer(command_buffer_);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkEndCommandBuffer", vk);
            return FrameStatus::Failed;
        }
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command_buffer_;
        vk = device_->fn().vkQueueSubmit(device_->queue(), 1, &submit, fence_);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkQueueSubmit", vk);
            return FrameStatus::Failed;
        }
        vk = device_->fn().vkWaitForFences(device_->handle(), 1, &fence_, VK_TRUE, UINT64_MAX);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkWaitForFences (submit)", vk);
            return FrameStatus::Failed;
        }
        vk = device_->fn().vkResetFences(device_->handle(), 1, &fence_);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkResetFences (submit)", vk);
            return FrameStatus::Failed;
        }
        if (readback_supported_) {
            const auto* readback_bytes = static_cast<const uint8_t*>(readback_.mapped);
            bool match = true;
            if (format_ == VK_FORMAT_R8G8B8A8_UNORM) {
                match = std::memcmp(readback_bytes, source, upload_scratch_.size()) == 0;
            } else {
                for (size_t i = 0; i < upload_scratch_.size(); i += 4) {
                    if (readback_bytes[i + 0] != source[i + 2] ||
                        readback_bytes[i + 1] != source[i + 1] ||
                        readback_bytes[i + 2] != source[i + 0] ||
                        readback_bytes[i + 3] != source[i + 3]) {
                        match = false;
                        break;
                    }
                }
            }
            *validated = match;
            *mismatch = !match;
        }

        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image_index;
        const VkResult present_result = device_->fn().vkQueuePresentKHR(device_->queue(), &present);
        if (present_result == VK_ERROR_OUT_OF_DATE_KHR) {
            if (minimized()) return FrameStatus::Paused;
            *out_of_date = true;
            if (error) *error = "swapchain out of date (present)";
            return FrameStatus::RecreateAndRetry;
        }
        if (present_result == VK_SUBOPTIMAL_KHR) *suboptimal = true;
        if (present_result != VK_SUCCESS && present_result != VK_SUBOPTIMAL_KHR) {
            if (error) *error = VkError("vkQueuePresentKHR", present_result);
            return FrameStatus::Failed;
        }
        return FrameStatus::Presented;
    }

    bool RecreateSwapchain(std::string* error) {
        if (device_) device_->WaitIdle();
        if (swapchain_ != VK_NULL_HANDLE) {
            device_->fn().vkDestroySwapchainKHR(device_->handle(), swapchain_, nullptr);
            swapchain_ = VK_NULL_HANDLE;
            images_.clear();
        }
        return CreateSwapchain(error);
    }

    bool ConsumeResize() {
        if (!state_.resized) return false;
        state_.resized = false;
        return true;
    }
    bool ClientSizeDiffers() const {
        RECT client{};
        GetClientRect(window_, &client);
        const uint32_t width =
            static_cast<uint32_t>(std::max<LONG>(1, client.right - client.left));
        const uint32_t height =
            static_cast<uint32_t>(std::max<LONG>(1, client.bottom - client.top));
        return width != extent_.width || height != extent_.height;
    }
    bool ResizeWindow(uint32_t width, uint32_t height, std::string* error) {
        RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
        if (!SetWindowPos(window_, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)) {
            if (error) *error = "SetWindowPos failed";
            return false;
        }
        return true;
    }
    bool minimized() const { return state_.minimized || IsIconic(window_) != FALSE; }
    bool close_requested() const { return state_.close_requested; }
    uint32_t swapchain_width() const { return extent_.width; }
    uint32_t swapchain_height() const { return extent_.height; }
    std::string format_name() const { return FormatName(format_); }
    std::string present_mode_name() const { return PresentModeName(present_mode_); }
    bool readback_supported() const { return readback_supported_; }

private:
    bool ChooseFormatAndMode(std::string* error) {
        const auto& fn = loader_.functions();
        VkSurfaceCapabilitiesKHR caps{};
        VkResult vk =
            fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_.physical_device, surface_, &caps);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", vk);
            return false;
        }
        if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0) {
            if (error) *error = "swapchain images do not support TRANSFER_DST";
            return false;
        }
        uint32_t format_count = 0;
        vk = fn.vkGetPhysicalDeviceSurfaceFormatsKHR(gpu_.physical_device, surface_, &format_count,
                                                     nullptr);
        if (vk != VK_SUCCESS || format_count == 0) {
            if (error) *error = "no surface formats reported";
            return false;
        }
        std::vector<VkSurfaceFormatKHR> formats(format_count);
        vk = fn.vkGetPhysicalDeviceSurfaceFormatsKHR(gpu_.physical_device, surface_, &format_count,
                                                     formats.data());
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkGetPhysicalDeviceSurfaceFormatsKHR", vk);
            return false;
        }
        format_ = VK_FORMAT_UNDEFINED;
        if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
            format_ = VK_FORMAT_R8G8B8A8_UNORM;
            color_space_ = formats[0].colorSpace;
        } else {
            for (const auto& candidate : formats) {
                if (candidate.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) continue;
                if (candidate.format == VK_FORMAT_R8G8B8A8_UNORM ||
                    candidate.format == VK_FORMAT_B8G8R8A8_UNORM) {
                    format_ = candidate.format;
                    color_space_ = candidate.colorSpace;
                    break;
                }
            }
        }
        if (format_ == VK_FORMAT_UNDEFINED) {
            if (error) *error = "no R8G8B8A8_UNORM/B8G8R8A8_UNORM surface format";
            return false;
        }
        VkFormatProperties2 format_properties{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
        fn.vkGetPhysicalDeviceFormatProperties2(gpu_.physical_device, format_,
                                                &format_properties);
        const VkFormatFeatureFlags features =
            format_properties.formatProperties.optimalTilingFeatures;
        if ((features & VK_FORMAT_FEATURE_BLIT_SRC_BIT) == 0 ||
            (features & VK_FORMAT_FEATURE_BLIT_DST_BIT) == 0) {
            if (error) *error = "swapchain format does not support blit source/destination";
            return false;
        }
        uint32_t mode_count = 0;
        vk = fn.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu_.physical_device, surface_,
                                                          &mode_count, nullptr);
        if (vk != VK_SUCCESS || mode_count == 0) {
            if (error) *error = "no present modes reported";
            return false;
        }
        std::vector<VkPresentModeKHR> modes(mode_count);
        vk = fn.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu_.physical_device, surface_,
                                                          &mode_count, modes.data());
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkGetPhysicalDeviceSurfacePresentModesKHR", vk);
            return false;
        }
        present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
        if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()) {
            present_mode_ = VK_PRESENT_MODE_MAILBOX_KHR;
        }
        return true;
    }

    bool CreateSwapchain(std::string* error) {
        const auto& fn = loader_.functions();
        VkSurfaceCapabilitiesKHR caps{};
        VkResult vk =
            fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_.physical_device, surface_, &caps);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", vk);
            return false;
        }
        if (caps.currentExtent.width == 0 || caps.currentExtent.height == 0) {
            if (error) *error = "surface has a zero extent";
            return false;
        }
        VkExtent2D extent = caps.currentExtent;
        if (extent.width == UINT32_MAX || extent.height == UINT32_MAX) {
            RECT client{};
            GetClientRect(window_, &client);
            extent.width = static_cast<uint32_t>(std::max<LONG>(1, client.right - client.left));
            extent.height = static_cast<uint32_t>(std::max<LONG>(1, client.bottom - client.top));
            extent.width = std::clamp(extent.width, caps.minImageExtent.width,
                                      caps.maxImageExtent.width);
            extent.height = std::clamp(extent.height, caps.minImageExtent.height,
                                       caps.maxImageExtent.height);
        }
        extent_ = extent;
        readback_supported_ = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0 &&
                              extent.width == base_width_ && extent.height == base_height_;

        VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (readback_supported_) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

        VkCompositeAlphaFlagBitsKHR composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if ((caps.supportedCompositeAlpha & composite_alpha) == 0) {
            if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0) {
                composite_alpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
            } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) !=
                       0) {
                composite_alpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
            } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) != 0) {
                composite_alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
            } else {
                if (error) *error = "no supported composite alpha mode";
                return false;
            }
        }

        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = surface_;
        info.minImageCount = std::max(2u, caps.minImageCount);
        info.imageFormat = format_;
        info.imageColorSpace = color_space_;
        info.imageExtent = extent;
        info.imageArrayLayers = 1;
        info.imageUsage = usage;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform = caps.currentTransform;
        info.compositeAlpha = composite_alpha;
        info.presentMode = present_mode_;
        info.clipped = VK_TRUE;
        vk = device_->fn().vkCreateSwapchainKHR(device_->handle(), &info, nullptr, &swapchain_);
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkCreateSwapchainKHR", vk);
            return false;
        }
        uint32_t count = 0;
        vk = device_->fn().vkGetSwapchainImagesKHR(device_->handle(), swapchain_, &count, nullptr);
        if (vk != VK_SUCCESS || count == 0) {
            if (error) *error = "failed to get swapchain image count";
            return false;
        }
        images_.resize(count);
        vk = device_->fn().vkGetSwapchainImagesKHR(device_->handle(), swapchain_, &count,
                                                   images_.data());
        if (vk != VK_SUCCESS) {
            if (error) *error = VkError("vkGetSwapchainImagesKHR", vk);
            return false;
        }
        return true;
    }

    void Cleanup() {
        if (device_) device_->WaitIdle();
        if (device_ && swapchain_ != VK_NULL_HANDLE) {
            device_->fn().vkDestroySwapchainKHR(device_->handle(), swapchain_, nullptr);
            swapchain_ = VK_NULL_HANDLE;
        }
        if (device_) {
            if (command_buffer_ != VK_NULL_HANDLE) device_->FreeCommandBuffer(command_buffer_);
            if (fence_ != VK_NULL_HANDLE) device_->fn().vkDestroyFence(device_->handle(), fence_, nullptr);
            if (readback_.buffer) device_->DestroyBuffer(readback_);
            if (staging_.buffer) device_->DestroyBuffer(staging_);
            if (upload_image_.image) device_->DestroyImage(upload_image_);
        }
        command_buffer_ = VK_NULL_HANDLE;
        fence_ = VK_NULL_HANDLE;
        if (surface_ != VK_NULL_HANDLE && instance_.handle() != VK_NULL_HANDLE &&
            loader_.functions().vkDestroySurfaceKHR) {
            loader_.functions().vkDestroySurfaceKHR(instance_.handle(), surface_, nullptr);
            surface_ = VK_NULL_HANDLE;
        }
        if (window_ != nullptr) {
            DestroyWindow(window_);
            window_ = nullptr;
        }
        UnregisterClassW(WindowClass().c_str(), GetModuleHandleW(nullptr));
    }

    vk::Loader& loader_;
    vk::Instance& instance_;
    gpu::GpuInfo gpu_;
    uint32_t base_width_ = 0;
    uint32_t base_height_ = 0;
    LoopWindowState state_{};
    HWND window_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    std::unique_ptr<vk::Device> device_;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR color_space_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkPresentModeKHR present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> images_;
    VkExtent2D extent_{};
    bool readback_supported_ = false;
    std::vector<uint8_t> upload_scratch_;
    vk::ImageAllocation upload_image_{};
    vk::BufferAllocation staging_{};
    vk::BufferAllocation readback_{};
    VkFence fence_ = VK_NULL_HANDLE;
    VkCommandBuffer command_buffer_ = VK_NULL_HANDLE;
};

double Percentile95(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    size_t rank = static_cast<size_t>(std::ceil(static_cast<double>(values.size()) * 0.95));
    if (rank == 0) rank = 1;
    rank = std::min(values.size(), rank) - 1;
    return values[rank];
}

} // namespace

LoopResult PresentLoop(vk::Loader& loader, vk::Instance& instance, const gpu::GpuInfo& gpu,
                       const LoopOptions& options) {
    LoopResult result;
    result.outcome = "present-loop";
    result.frames_requested = options.frames;
    result.target_fps = static_cast<double>(options.target_fps);
    const bool has_sequence =
        options.frame_sequence != nullptr && !options.frame_sequence->empty();
    if ((!has_sequence && options.base_pixels == nullptr) || options.width == 0 ||
        options.height == 0 || options.frames == 0 || options.target_fps == 0) {
        result.error = "invalid loop options";
        return result;
    }
    const size_t required_pixels = static_cast<size_t>(options.width) * options.height;
    if (has_sequence) {
        for (const auto& frame : *options.frame_sequence) {
            if (frame.size() < required_pixels) {
                result.error = "precomputed frame is smaller than the requested extent";
                return result;
            }
        }
    } else if (options.base_pixels->size() < required_pixels) {
        result.error = "base frame is smaller than the requested extent";
        return result;
    }
    const auto& checksum_frame = has_sequence ? options.frame_sequence->front()
                                              : *options.base_pixels;
    result.base_checksum = vultra::checksum::Fnv1a64(
        checksum_frame.data(), required_pixels * 4);

    LoopPresenter presenter(loader, instance, gpu, options.width, options.height);
    std::string error;
    if (!presenter.Initialize(&error)) {
        result.error = error;
        return result;
    }

    result.width = options.width;
    result.height = options.height;
    result.recreate_every = options.recreate_every;
    result.resize_at_frame = options.resize_at_frame;
    result.resize_back_at_frame = options.resize_back_at_frame;
    result.resize_width = options.resize_width;
    result.resize_height = options.resize_height;

    std::vector<uint32_t> frame =
        has_sequence
            ? std::vector<uint32_t>(options.frame_sequence->front().begin(),
                                    options.frame_sequence->front().begin() +
                                        required_pixels)
            : std::vector<uint32_t>(options.base_pixels->begin(),
                                    options.base_pixels->end());
    std::vector<double> paced_times;
    std::vector<double> work_times;
    paced_times.reserve(options.frames);
    work_times.reserve(options.frames);
    const auto frame_interval =
        std::chrono::microseconds(static_cast<int64_t>(1000000 / options.target_fps));
    const auto loop_start = std::chrono::steady_clock::now();
    auto next_deadline = loop_start;
    uint32_t frame_index = 0;
    uint32_t retry_count = 0;

    while (frame_index < options.frames && !presenter.close_requested()) {
        PumpMessages();
        if (presenter.close_requested()) break;
        if (presenter.minimized()) {
            ++result.paused_frames;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (options.resize_at_frame > 0 && frame_index == options.resize_at_frame &&
            options.resize_width > 0 && options.resize_height > 0) {
            if (!presenter.ResizeWindow(options.resize_width, options.resize_height, &error)) {
                result.error = error;
                break;
            }
        }
        if (options.resize_back_at_frame > 0 && frame_index == options.resize_back_at_frame) {
            if (!presenter.ResizeWindow(options.width, options.height, &error)) {
                result.error = error;
                break;
            }
        }
        if (presenter.ConsumeResize()) {
            ++result.resize_events;
            ++result.resized_frames;
            if (presenter.minimized()) {
                ++result.paused_frames;
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            if (presenter.ClientSizeDiffers()) {
                if (!presenter.RecreateSwapchain(&error)) {
                    if (presenter.minimized()) {
                        ++result.paused_frames;
                        std::this_thread::sleep_for(std::chrono::milliseconds(16));
                        continue;
                    }
                    result.error = error;
                    break;
                }
                ++result.recreations;
                ++result.resize_recreations;
            }
        }
        if (options.recreate_every > 0 && frame_index > 0 &&
            frame_index % options.recreate_every == 0) {
            if (presenter.minimized()) {
                ++result.paused_frames;
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            if (!presenter.RecreateSwapchain(&error)) {
                if (presenter.minimized()) {
                    ++result.paused_frames;
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    continue;
                }
                result.error = error;
                break;
            }
            ++result.recreations;
            ++result.explicit_recreations;
        }

        if (has_sequence) {
            const auto& source =
                (*options.frame_sequence)[frame_index % options.frame_sequence->size()];
            std::copy(source.begin(), source.begin() + required_pixels, frame.begin());
        } else {
            std::copy(options.base_pixels->begin(), options.base_pixels->end(),
                      frame.begin());
            const uint32_t bar_width = 8;
            const uint32_t x0 = (frame_index * 4) % options.width;
            const uint32_t y0 = options.height > 32 ? options.height / 2 - 16 : 0;
            const uint32_t y1 = std::min(options.height, y0 + 32);
            for (uint32_t y = y0; y < y1; ++y) {
                for (uint32_t x = x0; x < std::min(options.width, x0 + bar_width);
                     ++x) {
                    frame[static_cast<size_t>(y) * options.width + x] = 0xFFFFFFFFu;
                }
            }
        }

        const auto frame_start = std::chrono::steady_clock::now();
        bool validated = false;
        bool mismatch = false;
        bool out_of_date = false;
        bool suboptimal = false;
        const FrameStatus status = presenter.PresentFrame(frame, &validated, &mismatch,
                                                          &out_of_date, &suboptimal, &error);
        const auto work_end = std::chrono::steady_clock::now();
        if (status == FrameStatus::Paused) {
            ++result.paused_frames;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (status == FrameStatus::Failed) {
            result.error = error;
            break;
        }
        if (status == FrameStatus::RecreateAndRetry) {
            if (retry_count++ >= 2) {
                result.error = error.empty() ? "swapchain recreation retry limit" : error;
                break;
            }
            if (!presenter.RecreateSwapchain(&error)) {
                if (presenter.minimized()) {
                    ++result.paused_frames;
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    continue;
                }
                result.error = error;
                break;
            }
            ++result.recreations;
            if (out_of_date) {
                ++result.out_of_date_recreations;
            } else {
                ++result.suboptimal_recreations;
            }
            continue;
        }
        retry_count = 0;
        ++result.frames_presented;
        if (validated) ++result.frames_validated;
        if (mismatch) ++result.readback_mismatches;
        work_times.push_back(
            std::chrono::duration<double, std::milli>(work_end - frame_start).count());

        if (suboptimal) {
            if (!presenter.RecreateSwapchain(&error)) {
                if (presenter.minimized()) {
                    ++result.paused_frames;
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    continue;
                }
                result.error = error;
                break;
            }
            ++result.recreations;
            ++result.suboptimal_recreations;
        }

        next_deadline += frame_interval;
        const auto now = std::chrono::steady_clock::now();
        if (next_deadline > now) {
            SleepUntilPrecise(next_deadline);
        } else {
            next_deadline = now;
        }
        paced_times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frame_start)
                .count());
        ++frame_index;
    }

    const auto loop_end = std::chrono::steady_clock::now();
    const double wall_seconds = std::chrono::duration<double>(loop_end - loop_start).count();
    result.average_fps =
        wall_seconds > 0.0 ? static_cast<double>(result.frames_presented) / wall_seconds : 0.0;
    double total_paced = 0.0;
    for (const double ms : paced_times) total_paced += ms;
    result.average_paced_ms =
        paced_times.empty() ? 0.0 : total_paced / static_cast<double>(paced_times.size());
    result.p95_paced_ms = Percentile95(paced_times);
    double total_work = 0.0;
    for (const double ms : work_times) total_work += ms;
    result.average_work_ms = work_times.empty() ? 0.0 : total_work / work_times.size();
    result.p95_work_ms = Percentile95(work_times);
    result.unvalidated_frames = result.frames_presented - result.frames_validated;
    result.swapchain_width = presenter.swapchain_width();
    result.swapchain_height = presenter.swapchain_height();
    result.format = presenter.format_name();
    result.present_mode = presenter.present_mode_name();
    result.readback_supported = presenter.readback_supported();
    result.success = result.frames_presented == result.frames_requested &&
                     result.readback_mismatches == 0 &&
                     result.frames_validated == result.frames_presented;
    if (result.success) {
        result.outcome = "loop-validated";
    } else if (result.frames_presented > 0) {
        result.outcome = "loop-incomplete";
    } else {
        result.outcome = "failed";
    }
    return result;
}

json::Value LoopResultToJson(const LoopResult& result, const std::string& build,
                             const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_present_loop");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("swapchain_width", result.swapchain_width);
    root.Set("swapchain_height", result.swapchain_height);
    root.Set("format", result.format);
    root.Set("present_mode", result.present_mode);
    root.Set("readback_supported", result.readback_supported);
    root.Set("recreate_every", result.recreate_every);
    root.Set("resize_at_frame", result.resize_at_frame);
    root.Set("resize_back_at_frame", result.resize_back_at_frame);
    root.Set("resize_width", result.resize_width);
    root.Set("resize_height", result.resize_height);
    root.Set("frames_requested", result.frames_requested);
    root.Set("frames_presented", result.frames_presented);
    root.Set("frames_validated", result.frames_validated);
    root.Set("unvalidated_frames", result.unvalidated_frames);
    root.Set("readback_mismatches", result.readback_mismatches);
    root.Set("paused_frames", result.paused_frames);
    root.Set("recreations", result.recreations);
    root.Set("explicit_recreations", result.explicit_recreations);
    root.Set("out_of_date_recreations", result.out_of_date_recreations);
    root.Set("suboptimal_recreations", result.suboptimal_recreations);
    root.Set("resize_events", result.resize_events);
    root.Set("resize_recreations", result.resize_recreations);
    root.Set("resized_frames", result.resized_frames);
    root.Set("target_fps", result.target_fps);
    root.Set("average_fps", result.average_fps);
    root.Set("average_paced_ms", result.average_paced_ms);
    root.Set("p95_paced_ms", result.p95_paced_ms);
    root.Set("average_work_ms", result.average_work_ms);
    root.Set("p95_work_ms", result.p95_work_ms);
    root.Set("average_frame_ms", result.average_paced_ms);
    root.Set("p95_frame_ms", result.p95_paced_ms);
    root.Set("base_checksum", json::HexU64(result.base_checksum));
    root.Set("note",
             "Continuous one-window presentation of a validated base frame with deterministic "
             "animation, frame pacing, swapchain recreation and per-frame readback validation "
             "when the extent permits it. No game process is involved.");
    return root;
}

} // namespace vultra::present
