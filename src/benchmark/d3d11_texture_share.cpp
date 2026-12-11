#include "vultra/benchmark/d3d11_texture_share.hpp"

#include "benchmark/common.hpp"
#include "vultra/benchmark/report.hpp"
#include "vultra/benchmark/texture_share_helpers.hpp"
#include "vultra/vulkan/device.hpp"

#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <dxgi1_2.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vultra::bench {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kTextureWidth = 1024;
constexpr UINT kTextureHeight = 1024;
constexpr uint64_t kTextureBytes =
    static_cast<uint64_t>(kTextureWidth) * kTextureHeight * 4;
constexpr uint8_t kExpectedRed = 17;
constexpr uint8_t kExpectedGreen = 34;
constexpr uint8_t kExpectedBlue = 51;
constexpr uint8_t kExpectedAlpha = 255;

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkExternalMemoryHandleTypeFlagBits kHandleType =
    VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;

std::string HrString(HRESULT hr) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(hr));
    return buffer;
}

bool Check(HRESULT hr, const char* operation, std::string* error) {
    if (SUCCEEDED(hr)) return true;
    if (error) *error = std::string(operation) + " failed (" + HrString(hr) + ")";
    return false;
}

void CaptureD3d11DebugMessages(ID3D11Device* device,
                               D3d11TextureShareResult* result) {
    if (device == nullptr || result == nullptr || !result->d3d11_debug_enabled) {
        return;
    }
    ComPtr<ID3D11InfoQueue> queue;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&queue))) || queue == nullptr) {
        return;
    }
    const UINT64 count = queue->GetNumStoredMessages();
    result->d3d11_debug_message_count =
        count > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(count);
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T length = 0;
        if (FAILED(queue->GetMessage(i, nullptr, &length)) ||
            length < sizeof(D3D11_MESSAGE)) {
            continue;
        }
        std::vector<char> buffer(length);
        auto* message = reinterpret_cast<D3D11_MESSAGE*>(buffer.data());
        if (FAILED(queue->GetMessage(i, message, &length))) continue;
        const bool error =
            message->Severity == D3D11_MESSAGE_SEVERITY_ERROR ||
            message->Severity == D3D11_MESSAGE_SEVERITY_CORRUPTION;
        if (error) {
            ++result->d3d11_debug_error_count;
            if (result->d3d11_debug_first_error.empty() &&
                message->pDescription != nullptr) {
                std::string description(message->pDescription,
                                        message->DescriptionByteLength);
                while (!description.empty() &&
                       description.back() == '\0') {
                    description.pop_back();
                }
                result->d3d11_debug_first_error = std::move(description);
            }
        } else if (message->Severity == D3D11_MESSAGE_SEVERITY_WARNING) {
            ++result->d3d11_debug_warning_count;
        }
    }
}

struct DebugMessageGuard {
    ID3D11Device* device = nullptr;
    D3d11TextureShareResult* result = nullptr;
    ~DebugMessageGuard() { CaptureD3d11DebugMessages(device, result); }
};

std::wstring WideName(const gpu::GpuInfo& gpu) {
    if (gpu.name.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, gpu.name.c_str(), -1, nullptr, 0);
    if (length <= 0) return {};
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, gpu.name.c_str(), -1, result.data(), length);
    result.resize(static_cast<size_t>(length - 1));
    return result;
}

bool FindAdapter(IDXGIFactory1* factory, const gpu::GpuInfo& gpu,
                 ComPtr<IDXGIAdapter1>& adapter, std::string* error) {
    if (factory == nullptr) return false;
    const std::wstring wanted_name = WideName(gpu);
    ComPtr<IDXGIAdapter1> fallback;
    uint32_t fallback_count = 0;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> candidate;
        const HRESULT enum_result =
            factory->EnumAdapters1(i, candidate.GetAddressOf());
        if (enum_result == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(enum_result) || candidate == nullptr) {
            if (error) {
                *error = "EnumAdapters1 failed (" + HrString(enum_result) + ")";
            }
            return false;
        }
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(candidate->GetDesc1(&desc))) continue;
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;

        if (gpu.has_device_luid) {
            uint64_t luid = 0;
            std::memcpy(&luid, &desc.AdapterLuid, sizeof(luid));
            if (luid == gpu.device_luid) {
                adapter = candidate;
                return true;
            }
        }
        if (!wanted_name.empty() && wanted_name == desc.Description) {
            fallback = candidate;
            ++fallback_count;
        }
    }
    if (fallback_count == 1) {
        adapter = fallback;
        return true;
    }
    if (fallback_count > 1) {
        if (error) *error = "multiple DXGI adapters matched " + gpu.name;
        return false;
    }
    if (error) *error = "no DXGI adapter matched " + gpu.name;
    return false;
}

uint64_t AdapterLuid(IDXGIAdapter1* adapter) {
    if (adapter == nullptr) return 0;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter->GetDesc1(&desc))) return 0;
    uint64_t luid = 0;
    std::memcpy(&luid, &desc.AdapterLuid, sizeof(luid));
    return luid;
}

struct D3d11Module {
    HMODULE module = nullptr;
    using CreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                      const D3D_FEATURE_LEVEL*, UINT, UINT,
                                      ID3D11Device**, D3D_FEATURE_LEVEL*,
                                      ID3D11DeviceContext**);
    CreateFn create = nullptr;

    ~D3d11Module() {
        if (module != nullptr) FreeLibrary(module);
    }

    bool Load(std::string* error) {
        module = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module == nullptr) {
            if (error) *error = "could not load System32\\d3d11.dll";
            return false;
        }
        create = reinterpret_cast<CreateFn>(GetProcAddress(module, "D3D11CreateDevice"));
        if (create == nullptr) {
            if (error) *error = "D3D11CreateDevice export is missing";
            return false;
        }
        return true;
    }
};

struct Win32Functions {
    PFN_vkGetMemoryWin32HandlePropertiesKHR get_handle_properties = nullptr;
};

bool LoadWin32Functions(vk::Device& device, Win32Functions* functions, std::string* error) {
    if (device.fn().vkGetDeviceProcAddr == nullptr) {
        if (error) *error = "vkGetDeviceProcAddr is not available";
        return false;
    }
    functions->get_handle_properties =
        reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            device.fn().vkGetDeviceProcAddr(device.handle(),
                                            "vkGetMemoryWin32HandlePropertiesKHR"));
    if (functions->get_handle_properties == nullptr) {
        if (error) *error = "vkGetMemoryWin32HandlePropertiesKHR is not available";
        return false;
    }
    return true;
}

void ImageBarrier(const vk::Functions& functions, VkCommandBuffer command,
                  VkImage image, VkImageLayout old_layout,
                  VkImageLayout new_layout, VkPipelineStageFlags source_stage,
                  VkPipelineStageFlags destination_stage, VkAccessFlags source_access,
                  VkAccessFlags destination_access) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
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
    barrier.srcAccessMask = source_access;
    barrier.dstAccessMask = destination_access;
    functions.vkCmdPipelineBarrier(command, source_stage, destination_stage, 0, 0,
                                   nullptr, 0, nullptr, 1, &barrier);
}

bool CompareRows(const D3D11_MAPPED_SUBRESOURCE& mapped, uint32_t width,
                  uint32_t height, const std::vector<uint8_t>* upload,
                  uint64_t* mismatched_pixels, std::string* first_mismatch) {
    if (upload != nullptr) {
        if (upload->size() != static_cast<size_t>(width) * height * 4) {
            return false;
        }
        const auto* rows = static_cast<const uint8_t*>(mapped.pData);
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t* row = rows + static_cast<size_t>(y) * mapped.RowPitch;
            const uint8_t* expected_row = upload->data() + static_cast<size_t>(y) * width * 4;
            if (std::memcmp(row, expected_row, static_cast<size_t>(width) * 4) != 0) {
                for (uint32_t x = 0; x < width; ++x) {
                    if (std::memcmp(row + x * 4, expected_row + x * 4, 4) != 0) {
                        ++*mismatched_pixels;
                        if (first_mismatch->empty()) {
                            char text[96] = {};
                            std::snprintf(text, sizeof(text),
                                          "x=%u y=%u actual=%02x%02x%02x%02x "
                                          "expected=%02x%02x%02x%02x",
                                          x, y, row[x * 4], row[x * 4 + 1],
                                          row[x * 4 + 2], row[x * 4 + 3],
                                          expected_row[x * 4], expected_row[x * 4 + 1],
                                          expected_row[x * 4 + 2], expected_row[x * 4 + 3]);
                            *first_mismatch = text;
                        }
                    }
                }
            }
        }
        return *mismatched_pixels == 0;
    }
    const uint8_t expected[4] = {kExpectedRed, kExpectedGreen, kExpectedBlue,
                                 kExpectedAlpha};
    return CompareTextureBytes(static_cast<const uint8_t*>(mapped.pData),
                               mapped.RowPitch, width, height, expected,
                               mismatched_pixels, first_mismatch);
}

struct SetupTimer {
    double start_ms = 0.0;
    D3d11TextureShareResult* result = nullptr;

    ~SetupTimer() {
        if (result != nullptr && result->attempted && result->setup_ms == 0.0) {
            result->setup_ms = NowMs() - start_ms;
        }
    }
};

} // namespace

D3d11TextureShareResult RunD3d11TextureShareProbe(
    vk::Instance& instance, const std::vector<gpu::GpuInfo>& gpus,
    const std::vector<uint32_t>& gpu_indices, bool typeless,
    const std::vector<uint8_t>* upload) {
    D3d11TextureShareResult result;
    const double start_ms = NowMs();
    SetupTimer setup_timer{start_ms, &result};

    uint32_t gpu_index = 0;
    if (!gpu_indices.empty()) {
        if (gpu_indices.size() > 1) {
            result.outcome = "setup-failed";
            result.error = "the D3D11/Vulkan texture probe accepts at most one GPU index";
            return result;
        }
        gpu_index = gpu_indices.front();
    }
    if (gpu_index >= gpus.size()) {
        result.outcome = "setup-failed";
        result.error = "requested GPU index is not available";
        return result;
    }
    const gpu::GpuInfo& gpu = gpus[gpu_index];
    result.attempted = true;
    result.gpu_index = gpu.index;
    result.gpu_name = gpu.name;
    result.luid = gpu.has_device_luid ? FormatLuid(gpu.device_luid) : "Unavailable";
    result.width = kTextureWidth;
    result.height = kTextureHeight;
    result.bytes = kTextureBytes;
    result.dxgi_format =
        typeless ? "R8G8B8A8_TYPELESS" : "R8G8B8A8_UNORM";

    if (!gpu.supports_external_memory_win32 ||
        !gpu.SupportsExtension(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)) {
        result.outcome = "unsupported";
        result.error = "VK_KHR_external_memory_win32 is not available";
        return result;
    }
    result.keyed_mutex =
        gpu.SupportsExtension(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME);

    D3d11Module d3d11;
    std::string error;
    if (!d3d11.Load(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }

    ComPtr<IDXGIFactory1> factory;
    if (!Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1",
               &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    ComPtr<IDXGIAdapter1> adapter;
    if (!FindAdapter(factory.Get(), gpu, adapter, &error)) {
        result.outcome = "unsupported";
        result.error = error;
        return result;
    }
    result.dxgi_luid = FormatLuid(AdapterLuid(adapter.Get()));
    if (gpu.has_device_luid && AdapterLuid(adapter.Get()) != gpu.device_luid) {
        result.outcome = "unsupported";
        result.error = "the DXGI adapter LUID does not match the Vulkan device";
        return result;
    }

    ComPtr<ID3D11Device> d3d11_device;
    ComPtr<ID3D11DeviceContext> d3d11_context;
    D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
    };
    result.d3d11_debug_requested = instance.validation_enabled();
    UINT create_flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    if (result.d3d11_debug_requested) create_flags |= D3D11_CREATE_DEVICE_DEBUG;
    HRESULT hr = d3d11.create(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                              create_flags, levels,
                              static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                              d3d11_device.GetAddressOf(), &feature_level,
                              d3d11_context.GetAddressOf());
    if (SUCCEEDED(hr)) {
        result.d3d11_debug_enabled =
            result.d3d11_debug_requested &&
            (create_flags & D3D11_CREATE_DEVICE_DEBUG) != 0;
    } else if (result.d3d11_debug_requested) {
        // The debug layer is optional. Fall back to a normal device and report
        // the missing debug layer instead of failing the probe.
        result.d3d11_debug_error = HrString(hr);
        d3d11_device.Reset();
        d3d11_context.Reset();
        create_flags &= ~D3D11_CREATE_DEVICE_DEBUG;
        hr = d3d11.create(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                          create_flags, levels,
                          static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                          d3d11_device.GetAddressOf(), &feature_level,
                          d3d11_context.GetAddressOf());
    }
    if (!Check(hr, "D3D11CreateDevice", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    DebugMessageGuard debug_messages{d3d11_device.Get(), &result};

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = kTextureWidth;
    desc.Height = kTextureHeight;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = typeless ? DXGI_FORMAT_R8G8B8A8_TYPELESS
                           : DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    if (result.keyed_mutex) {
        desc.MiscFlags |= D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    }
    ComPtr<ID3D11Texture2D> shared_texture;
    hr = d3d11_device->CreateTexture2D(&desc, nullptr, shared_texture.GetAddressOf());
    if (FAILED(hr) && result.keyed_mutex) {
        // Some drivers reject the keyed-mutex flag even though Vulkan exposes
        // the extension. Retry with the supported NT-handle-only path and use
        // queue idle plus the blocking staging map for synchronization.
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        hr = d3d11_device->CreateTexture2D(&desc, nullptr,
                                           shared_texture.GetAddressOf());
        if (SUCCEEDED(hr)) result.keyed_mutex = false;
    }
    if (!Check(hr, "CreateTexture2D (shared)", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }

    // Poison the shared allocation before Vulkan touches it. A stale or
    // no-op Vulkan clear must reveal this magenta state in the D3D11 readback.
    // The D3D11 device must own key 0 while clearing a keyed-mutex texture;
    // the guard releases it on every failure path.
    struct PoisonMutexGuard {
        ComPtr<IDXGIKeyedMutex> mutex;
        bool acquired = false;
        HRESULT release_result = S_OK;
        ~PoisonMutexGuard() {
            if (acquired && mutex != nullptr) {
                release_result = mutex->ReleaseSync(0);
            }
        }
        bool Release() {
            if (!acquired) return true;
            release_result = mutex != nullptr ? mutex->ReleaseSync(0) : E_FAIL;
            acquired = false;
            return SUCCEEDED(release_result);
        }
    };
    PoisonMutexGuard poison_guard;
    if (result.keyed_mutex) {
        hr = shared_texture.As(&poison_guard.mutex);
        if (!Check(hr, "IDXGIKeyedMutex query (poison)", &error) ||
            poison_guard.mutex == nullptr) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "IDXGIKeyedMutex query failed" : error;
            return result;
        }
        hr = poison_guard.mutex->AcquireSync(0, 5000);
        if (hr != S_OK && hr != WAIT_ABANDONED) {
            result.outcome = "setup-failed";
            result.error = "poison AcquireSync failed (" + HrString(hr) + ")";
            return result;
        }
        poison_guard.acquired = true;
    }
    D3D11_RENDER_TARGET_VIEW_DESC poison_desc{};
    poison_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    poison_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11RenderTargetView> poison_rtv;
    hr = d3d11_device->CreateRenderTargetView(shared_texture.Get(), &poison_desc,
                                              poison_rtv.GetAddressOf());
    if (!Check(hr, "CreateRenderTargetView (poison)", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const float poison_color[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    d3d11_context->ClearRenderTargetView(poison_rtv.Get(), poison_color);
    d3d11_context->Flush();
    D3D11_QUERY_DESC poison_query_desc{};
    poison_query_desc.Query = D3D11_QUERY_EVENT;
    ComPtr<ID3D11Query> poison_query;
    hr = d3d11_device->CreateQuery(&poison_query_desc,
                                    poison_query.GetAddressOf());
    if (!Check(hr, "CreateQuery (poison)", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    d3d11_context->End(poison_query.Get());
    HRESULT poison_wait = S_FALSE;
    for (int i = 0; i < 5000 && poison_wait == S_FALSE; ++i) {
        poison_wait = d3d11_context->GetData(poison_query.Get(), nullptr, 0, 0);
        if (poison_wait == S_FALSE) Sleep(1);
    }
    if (poison_wait != S_OK) {
        result.outcome = "setup-failed";
        result.error = "poison clear did not complete";
        return result;
    }
    result.poisoned = true;

    // Verify the poison through a D3D11 staging readback before Vulkan touches
    // the allocation. This proves the clear, not that a later UNDEFINED
    // transition preserves it.
    D3D11_TEXTURE2D_DESC poison_staging_desc = desc;
    poison_staging_desc.Usage = D3D11_USAGE_STAGING;
    poison_staging_desc.BindFlags = 0;
    poison_staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    poison_staging_desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> poison_staging;
    hr = d3d11_device->CreateTexture2D(&poison_staging_desc, nullptr,
                                       poison_staging.GetAddressOf());
    if (!Check(hr, "CreateTexture2D (poison staging)", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    d3d11_context->CopyResource(poison_staging.Get(), shared_texture.Get());
    d3d11_context->Flush();
    D3D11_MAPPED_SUBRESOURCE poison_mapped{};
    hr = d3d11_context->Map(poison_staging.Get(), 0, D3D11_MAP_READ, 0,
                            &poison_mapped);
    if (!Check(hr, "Map poison staging texture", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const uint8_t poison_expected[4] = {255, 0, 255, 255};
    uint64_t poison_mismatches = 0;
    std::string poison_first_mismatch;
    const bool poison_match = CompareTextureBytes(
        static_cast<const uint8_t*>(poison_mapped.pData), poison_mapped.RowPitch,
        kTextureWidth, kTextureHeight, poison_expected, &poison_mismatches,
        &poison_first_mismatch);
    d3d11_context->Unmap(poison_staging.Get(), 0);
    if (!poison_match) {
        result.outcome = "setup-failed";
        result.error = "poison readback did not match magenta";
        if (!poison_first_mismatch.empty()) {
            result.error += ": " + poison_first_mismatch;
        }
        return result;
    }
    result.poison_verified = true;
    if (!poison_guard.Release()) {
        result.outcome = "setup-failed";
        result.error = "poison ReleaseSync failed (" +
                       HrString(poison_guard.release_result) + ")";
        return result;
    }

    ComPtr<IDXGIResource1> dxgi_resource;
    hr = shared_texture.As(&dxgi_resource);
    if (!Check(hr, "IDXGIResource1 query", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    HANDLE shared_handle = nullptr;
    hr = dxgi_resource->CreateSharedHandle(
        nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr,
        &shared_handle);
    if (!Check(hr, "IDXGIResource1::CreateSharedHandle", &error) ||
        shared_handle == nullptr) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "CreateSharedHandle returned a null handle"
                                     : error;
        return result;
    }

    std::unique_ptr<vk::Device> vk_device =
        vk::Device::Create(instance.loader(), gpu, instance.validation_enabled(),
                           &error, true, false, false, true);
    if (!vk_device) {
        CloseHandle(shared_handle);
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    Win32Functions win32;
    if (!LoadWin32Functions(*vk_device, &win32, &error)) {
        CloseHandle(shared_handle);
        result.outcome = "unsupported";
        result.error = error;
        return result;
    }

    VkPhysicalDeviceExternalImageFormatInfo external_format{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    external_format.handleType = kHandleType;
    VkPhysicalDeviceImageFormatInfo2 format_info{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    format_info.format = kFormat;
    format_info.type = VK_IMAGE_TYPE_2D;
    format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    format_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                        VK_IMAGE_USAGE_SAMPLED_BIT;
    format_info.pNext = &external_format;
    VkExternalImageFormatProperties external_properties{
        VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 image_properties{
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    image_properties.pNext = &external_properties;
    const VkResult format_result =
        instance.loader().functions().vkGetPhysicalDeviceImageFormatProperties2(
            gpu.physical_device, &format_info, &image_properties);
    if (format_result != VK_SUCCESS) {
        CloseHandle(shared_handle);
        result.outcome = "unsupported";
        result.error = "D3D11 texture image format is not importable (VkResult " +
                       std::to_string(static_cast<int>(format_result)) + ")";
        return result;
    }
    const VkExternalMemoryFeatureFlags features =
        external_properties.externalMemoryProperties.externalMemoryFeatures;
    result.external_memory_importable =
        (features & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) != 0;
    result.dedicated_only =
        (features & VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT) != 0;
    if (!result.external_memory_importable) {
        CloseHandle(shared_handle);
        result.outcome = "unsupported";
        result.error = "D3D11 texture external memory is not importable";
        return result;
    }

    VkExternalMemoryImageCreateInfo external_image{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external_image.handleTypes = kHandleType;
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.pNext = &external_image;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = kFormat;
    image_info.extent.width = kTextureWidth;
    image_info.extent.height = kTextureHeight;
    image_info.extent.depth = 1;
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = format_info.usage;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage image = VK_NULL_HANDLE;
    if (vk_device->fn().vkCreateImage(vk_device->handle(), &image_info, nullptr,
                                      &image) != VK_SUCCESS) {
        CloseHandle(shared_handle);
        result.outcome = "unsupported";
        result.error = "vkCreateImage failed for the D3D11 shared texture";
        return result;
    }

    VkMemoryRequirements requirements{};
    vk_device->fn().vkGetImageMemoryRequirements(vk_device->handle(), image,
                                                 &requirements);
    VkMemoryWin32HandlePropertiesKHR handle_properties{
        VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    const VkResult handle_result = win32.get_handle_properties(
        vk_device->handle(), kHandleType, shared_handle, &handle_properties);
    if (handle_result != VK_SUCCESS) {
        vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
        CloseHandle(shared_handle);
        result.outcome = "unsupported";
        result.error =
            "vkGetMemoryWin32HandlePropertiesKHR failed (VkResult " +
            std::to_string(static_cast<int>(handle_result)) + ")";
        return result;
    }
    const uint32_t compatible_types =
        requirements.memoryTypeBits & handle_properties.memoryTypeBits;
    uint32_t memory_type =
        vk_device->FindMemoryType(compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == UINT32_MAX) {
        memory_type = vk_device->FindMemoryType(compatible_types, 0);
    }
    if (memory_type == UINT32_MAX) {
        vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
        CloseHandle(shared_handle);
        result.outcome = "unsupported";
        result.error = "no compatible Vulkan memory type for the D3D11 texture";
        return result;
    }

    VkMemoryDedicatedAllocateInfo dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = image;
    VkImportMemoryWin32HandleInfoKHR import{
        VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import.handleType = kHandleType;
    import.handle = shared_handle;
    import.pNext = &dedicated;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type;
    allocate.pNext = &import;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    const VkResult allocate_result =
        vk_device->fn().vkAllocateMemory(vk_device->handle(), &allocate, nullptr,
                                         &memory);
    if (allocate_result != VK_SUCCESS) {
        vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
        CloseHandle(shared_handle);
        result.outcome = "failed";
        result.error = "vkAllocateMemory failed for the D3D11 texture (VkResult " +
                       std::to_string(static_cast<int>(allocate_result)) + ")";
        return result;
    }
    if (vk_device->fn().vkBindImageMemory(vk_device->handle(), image, memory, 0) !=
        VK_SUCCESS) {
        vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
        vk_device->fn().vkFreeMemory(vk_device->handle(), memory, nullptr);
        CloseHandle(shared_handle);
        result.outcome = "failed";
        result.error = "vkBindImageMemory failed for the D3D11 texture";
        return result;
    }
    CloseHandle(shared_handle);
    result.setup_complete = true;
    result.attempted = true;

    VkCommandBuffer command = vk_device->AllocateCommandBuffer(&error);
    if (command == VK_NULL_HANDLE) {
        vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
        vk_device->fn().vkFreeMemory(vk_device->handle(), memory, nullptr);
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }

    const double setup_end_ms = NowMs();
    result.setup_ms = setup_end_ms - start_ms;

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk::BufferAllocation upload_buffer;
    bool submitted = vk_device->fn().vkBeginCommandBuffer(command, &begin) == VK_SUCCESS;
    if (submitted) {
        ImageBarrier(vk_device->fn(), command, image, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                     VK_ACCESS_TRANSFER_WRITE_BIT);
        if (upload != nullptr && upload->size() == kTextureBytes) {
            upload_buffer = vk_device->CreateBuffer(
                kTextureBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
            if (upload_buffer.buffer == VK_NULL_HANDLE ||
                upload_buffer.mapped == nullptr) {
                submitted = false;
            } else {
                std::memcpy(upload_buffer.mapped, upload->data(), upload->size());
                VkBufferImageCopy copy{};
                copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                copy.imageSubresource.layerCount = 1;
                copy.imageExtent = {kTextureWidth, kTextureHeight, 1};
                vk_device->fn().vkCmdCopyBufferToImage(
                    command, upload_buffer.buffer, image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            }
        } else {
            VkClearColorValue clear{};
            clear.float32[0] = static_cast<float>(kExpectedRed) / 255.0f;
            clear.float32[1] = static_cast<float>(kExpectedGreen) / 255.0f;
            clear.float32[2] = static_cast<float>(kExpectedBlue) / 255.0f;
            clear.float32[3] = static_cast<float>(kExpectedAlpha) / 255.0f;
            VkImageSubresourceRange range{};
            range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            range.levelCount = 1;
            range.layerCount = 1;
            vk_device->fn().vkCmdClearColorImage(
                command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
        }
        // D3D11 does not consume Vulkan layouts. The image stays in
        // TRANSFER_DST_OPTIMAL; the submit plus vkDeviceWaitIdle makes the
        // clear visible before the external handoff.
        submitted = vk_device->fn().vkEndCommandBuffer(command) == VK_SUCCESS;
    }
    if (!submitted) {
        vk_device->FreeCommandBuffer(command);
        vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
        vk_device->fn().vkFreeMemory(vk_device->handle(), memory, nullptr);
        result.outcome = "failed";
        result.error = "failed to record the Vulkan clear command buffer";
        return result;
    }

    const VkDeviceMemory keyed_memory = memory;
    const uint64_t acquire_key = 0;
    const uint32_t acquire_timeout = 5000;
    const uint64_t release_key = 1;
    VkWin32KeyedMutexAcquireReleaseInfoKHR keyed{
        VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR};
    if (result.keyed_mutex) {
        keyed.acquireCount = 1;
        keyed.pAcquireSyncs = &keyed_memory;
        keyed.pAcquireKeys = &acquire_key;
        keyed.pAcquireTimeouts = &acquire_timeout;
        keyed.releaseCount = 1;
        keyed.pReleaseSyncs = &keyed_memory;
        keyed.pReleaseKeys = &release_key;
    }

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    if (result.keyed_mutex) submit.pNext = &keyed;
    const VkResult submit_result =
        vk_device->fn().vkQueueSubmit(vk_device->queue(), 1, &submit, VK_NULL_HANDLE);
    if (submit_result != VK_SUCCESS) {
        vk_device->FreeCommandBuffer(command);
        vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
        vk_device->fn().vkFreeMemory(vk_device->handle(), memory, nullptr);
        result.outcome = "failed";
        result.error = "vkQueueSubmit failed (VkResult " +
                       std::to_string(static_cast<int>(submit_result)) + ")";
        return result;
    }
    const VkResult idle_result =
        vk_device->fn().vkDeviceWaitIdle(vk_device->handle());
    vk_device->FreeCommandBuffer(command);
    if (idle_result != VK_SUCCESS) {
        // Device loss: leave image/memory ownership to device destruction;
        // explicit frees after a failed idle wait would race the lost device.
        result.outcome = "failed";
        result.error = "vkDeviceWaitIdle failed (VkResult " +
                       std::to_string(static_cast<int>(idle_result)) + ")";
        return result;
    }

    ComPtr<IDXGIKeyedMutex> mutex;
    bool mutex_acquired = false;
    if (result.keyed_mutex) {
        hr = shared_texture.As(&mutex);
        if (SUCCEEDED(hr) && mutex) {
            hr = mutex->AcquireSync(1, 5000);
            if (hr == S_OK) {
                mutex_acquired = true;
                result.keyed_mutex_used = true;
            } else {
                error = "IDXGIKeyedMutex::AcquireSync failed (" + HrString(hr) + ")";
            }
        } else {
            error = "IDXGIKeyedMutex query failed (" + HrString(hr) + ")";
        }
    }

    bool readback_ok = false;
    if (!result.keyed_mutex || mutex_acquired) {
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        hr = d3d11_device->CreateTexture2D(&staging_desc, nullptr,
                                           staging.GetAddressOf());
        if (Check(hr, "CreateTexture2D (staging)", &error)) {
            d3d11_context->CopyResource(staging.Get(), shared_texture.Get());
            d3d11_context->Flush();
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr = d3d11_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
            if (Check(hr, "Map staging texture", &error)) {
                result.content_match =
                    CompareRows(mapped, kTextureWidth, kTextureHeight, upload,
                                &result.mismatched_pixels, &result.first_mismatch);
                d3d11_context->Unmap(staging.Get(), 0);
                readback_ok = true;
            }
        }
    }

    bool release_ok = true;
    if (mutex_acquired) {
        const HRESULT release_result = mutex->ReleaseSync(0);
        if (FAILED(release_result)) {
            release_ok = false;
            if (result.error.empty()) {
                result.error = "IDXGIKeyedMutex::ReleaseSync failed (" +
                               HrString(release_result) + ")";
            }
        }
    }

    vk_device->fn().vkDestroyImage(vk_device->handle(), image, nullptr);
    vk_device->fn().vkFreeMemory(vk_device->handle(), memory, nullptr);
    vk_device->DestroyBuffer(upload_buffer);

    result.roundtrip_ms = NowMs() - setup_end_ms;
    if (!readback_ok) {
        result.outcome = "failed";
        if (result.error.empty()) result.error = error;
        return result;
    }
    result.success = result.content_match && release_ok;
    result.outcome = result.success ? "validated" : "failed";
    if (!result.content_match) {
        result.error = upload != nullptr
                           ? "D3D11 readback did not match the uploaded pixels"
                           : "D3D11 readback did not match the Vulkan clear color";
    }
    return result;
}

json::Value D3d11TextureShareToJson(const D3d11TextureShareResult& result,
                                    const std::string& build,
                                    const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_shared_texture_probe");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("attempted", result.attempted);
    root.Set("setup_complete", result.setup_complete);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("gpu_index", result.gpu_index);
    root.Set("gpu_name", result.gpu_name);
    root.Set("luid", result.luid);
    root.Set("dxgi_luid", result.dxgi_luid);
    root.Set("mechanism", "d3d11-texture-nt-handle");
    root.Set("handle_type", "D3D11_TEXTURE");
    root.Set("format", result.format);
    root.Set("dxgi_format", result.dxgi_format);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("bytes", static_cast<double>(result.bytes));
    root.Set("keyed_mutex", result.keyed_mutex);
    root.Set("keyed_mutex_used", result.keyed_mutex_used);
    root.Set("external_memory_importable", result.external_memory_importable);
    root.Set("dedicated_only", result.dedicated_only);
    root.Set("d3d11_debug_requested", result.d3d11_debug_requested);
    root.Set("d3d11_debug_enabled", result.d3d11_debug_enabled);
    root.Set("d3d11_debug_error", result.d3d11_debug_error);
    root.Set("d3d11_debug_message_count", result.d3d11_debug_message_count);
    root.Set("d3d11_debug_error_count", result.d3d11_debug_error_count);
    root.Set("d3d11_debug_warning_count", result.d3d11_debug_warning_count);
    root.Set("d3d11_debug_first_error", result.d3d11_debug_first_error);
    root.Set("poisoned", result.poisoned);
    root.Set("poison_verified", result.poison_verified);
    root.Set("content_match", result.content_match);
    root.Set("mismatched_pixels", static_cast<double>(result.mismatched_pixels));
    root.Set("first_mismatch", result.first_mismatch);
    root.Set("setup_ms", result.setup_ms);
    root.Set("roundtrip_ms", result.roundtrip_ms);
    root.Set("error", result.error);
    root.Set("note",
             "Same-adapter D3D11 <-> Vulkan Texture2D sharing. Vulkan imports a "
             "D3D11 NT shared texture, clears it, and D3D11 reads the same "
             "allocation back. This is not cross-GPU sharing and not a "
             "presentation path. The T-103 shared upload uses this import path; "
             "the live helper still performs a CPU checksum readback.");
    return root;
}

} // namespace vultra::bench
