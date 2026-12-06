#include "vultra/translate/present_probe.hpp"

#include "d3d_common.hpp"
#include "proxy_staging.hpp"

#include "vultra/core/checksum.hpp"

#include <windows.h>

#include <d3d11.h>

#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>

namespace vultra::translate {
namespace {

using detail::FeatureLevelName;
using detail::HexHResult;
using detail::ModulePath;
using detail::Narrow;
using detail::SamePath;
using detail::StagedProxy;
using detail::SystemDirectory;

constexpr uint32_t kWidth = 256;
constexpr uint32_t kHeight = 256;
constexpr float kClearColor[4] = {0.25f, 0.5f, 0.75f, 1.0f};
// DXGI_FORMAT_B8G8R8A8_UNORM stores B, G, R, A. The clear color maps to
// approximately B=191, G=128, R=64, A=255; allow one UNORM step of rounding.
constexpr uint8_t kExpectedBgra[4] = {191, 128, 64, 255};

const std::wstring& WindowClass() {
    static const std::wstring name = L"VultraPassthroughPresentProbe-" +
                                     std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64());
    return name;
}

void PumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

HWND CreateProbeWindow(std::string* error) {
    constexpr DWORD kStyle = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = WindowClass().c_str();
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (RegisterClassW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (error != nullptr) *error = "RegisterClassW failed";
        return nullptr;
    }

    RECT rect{0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
    AdjustWindowRect(&rect, kStyle, FALSE);
    HWND window = CreateWindowExW(0, WindowClass().c_str(), L"Vultra pass-through probe", kStyle,
                                  CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                                  rect.bottom - rect.top, nullptr, nullptr,
                                  window_class.hInstance, nullptr);
    if (window == nullptr) {
        if (error != nullptr) *error = "CreateWindowExW failed";
        return nullptr;
    }
    ShowWindow(window, SW_SHOWNOACTIVATE);
    UpdateWindow(window);
    PumpMessages();
    return window;
}

void ReleaseSwapchainObjects(ID3D11DeviceContext* context, IDXGISwapChain* swapchain,
                             ID3D11Device* device) {
    if (context != nullptr) context->Release();
    if (swapchain != nullptr) swapchain->Release();
    if (device != nullptr) device->Release();
}

void ProbeSwapchain(HMODULE module, SwapchainProbe* result) {
    result->width = kWidth;
    result->height = kHeight;
    result->buffer_count = 2;
    result->format = "BGRA8_UNORM";
    result->swap_effect = "discard";
    result->clear_color = "0.25,0.5,0.75,1.0";
    result->window_class = Narrow(WindowClass());
    result->fixed_size = true;
    result->driver_type_requested = "hardware";

    const FARPROC entry =
        module != nullptr ? GetProcAddress(module, "D3D11CreateDeviceAndSwapChain") : nullptr;
    result->entry_resolved = entry != nullptr;
    if (entry == nullptr) {
        result->setup_failed = true;
        result->create_hresult = static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        result->error = "D3D11CreateDeviceAndSwapChain not found";
        return;
    }

    std::string window_error;
    HWND window = CreateProbeWindow(&window_error);
    if (window == nullptr) {
        result->setup_failed = true;
        result->error = window_error;
        return;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc.Width = kWidth;
    desc.BufferDesc.Height = kHeight;
    desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BufferDesc.RefreshRate.Numerator = 60;
    desc.BufferDesc.RefreshRate.Denominator = 1;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    desc.Flags = 0;

    using CreateSwapChainFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                               const D3D_FEATURE_LEVEL*, UINT, UINT,
                                               const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**,
                                               ID3D11Device**, D3D_FEATURE_LEVEL*,
                                               ID3D11DeviceContext**);
    const auto create = reinterpret_cast<CreateSwapChainFn>(entry);
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };

    IDXGISwapChain* swapchain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_10_0;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
                        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &desc,
                        &swapchain, &device, &level, &context);
    if (FAILED(hr)) {
        ReleaseSwapchainObjects(context, swapchain, device);
        swapchain = nullptr;
        device = nullptr;
        context = nullptr;
        hr = create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels,
                    static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &desc, &swapchain,
                    &device, &level, &context);
        result->driver_type_requested = "warp";
    }

    result->create_hresult = static_cast<int32_t>(hr);
    result->device_created = device != nullptr;
    result->swapchain_created = swapchain != nullptr;
    result->feature_level = static_cast<int32_t>(level);
    if (FAILED(hr) || device == nullptr || swapchain == nullptr || context == nullptr) {
        result->error = "swapchain device creation failed (" + HexHResult(result->create_hresult) +
                        ")";
        ReleaseSwapchainObjects(context, swapchain, device);
        DestroyWindow(window);
        PumpMessages();
        return;
    }

    ID3D11Texture2D* backbuffer = nullptr;
    ID3D11RenderTargetView* render_target = nullptr;
    ID3D11Texture2D* staging = nullptr;
    hr = swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer));
    result->readback_hresult = static_cast<int32_t>(hr);
    if (SUCCEEDED(hr) && backbuffer != nullptr) {
        hr = device->CreateRenderTargetView(backbuffer, nullptr, &render_target);
        result->readback_hresult = static_cast<int32_t>(hr);
    }
    if (SUCCEEDED(hr) && render_target != nullptr) {
        context->ClearRenderTargetView(render_target, kClearColor);
        D3D11_TEXTURE2D_DESC staging_desc{};
        backbuffer->GetDesc(&staging_desc);
        result->width = staging_desc.Width;
        result->height = staging_desc.Height;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags = 0;
        hr = device->CreateTexture2D(&staging_desc, nullptr, &staging);
        result->readback_hresult = static_cast<int32_t>(hr);
    }
    if (SUCCEEDED(hr) && staging != nullptr) {
        context->CopyResource(staging, backbuffer);
        context->Flush();
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
        result->readback_hresult = static_cast<int32_t>(hr);
        if (SUCCEEDED(hr) && mapped.pData != nullptr) {
            uint64_t hash = 14695981039346656037ull;
            bool clear = true;
            for (uint32_t y = 0; y < result->height; ++y) {
                const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                  static_cast<size_t>(y) * mapped.RowPitch;
                hash = vultra::checksum::Fnv1a64(row, static_cast<size_t>(result->width) * 4, hash);
                for (uint32_t x = 0; x < result->width; ++x) {
                    const uint8_t* pixel = row + static_cast<size_t>(x) * 4;
                    for (size_t channel = 0; channel < 4; ++channel) {
                        const int difference =
                            static_cast<int>(pixel[channel]) - kExpectedBgra[channel];
                        if (difference < -1 || difference > 1) clear = false;
                    }
                }
            }
            result->checksum = hash;
            result->readback_ok = true;
            result->clear_ok = clear;
            context->Unmap(staging, 0);
        } else if (SUCCEEDED(hr)) {
            result->readback_hresult = static_cast<int32_t>(E_POINTER);
            context->Unmap(staging, 0);
        }
    }

    PumpMessages();
    const HRESULT present = swapchain->Present(0, 0);
    result->present_hresult = static_cast<int32_t>(present);
    // DXGI_STATUS_OCCLUDED is a success code but does not mean the frame was
    // displayed. Only S_OK satisfies the "presented once" claim.
    result->present_ok = present == S_OK;
    result->success = result->device_created && result->swapchain_created && result->clear_ok &&
                      result->readback_ok && result->present_ok;
    if (!result->success) {
        result->error = "swapchain render/present did not complete (create " +
                        HexHResult(result->create_hresult) + ", readback " +
                        HexHResult(result->readback_hresult) + ", present " +
                        HexHResult(result->present_hresult) + ")";
    }

    if (staging != nullptr) staging->Release();
    if (render_target != nullptr) render_target->Release();
    if (backbuffer != nullptr) backbuffer->Release();
    ReleaseSwapchainObjects(context, swapchain, device);
    DestroyWindow(window);
    PumpMessages();
}

json::Value SwapchainProbeToJson(const SwapchainProbe& probe) {
    json::Value value = json::Value::Object{};
    value.Set("loaded", probe.loaded);
    value.Set("source_path", probe.source_path);
    value.Set("module_path", probe.module_path);
    value.Set("real_dll_path", probe.real_dll_path);
    value.Set("setup_failed", probe.setup_failed);
    value.Set("entry_resolved", probe.entry_resolved);
    value.Set("create_hresult", probe.create_hresult);
    value.Set("create_hresult_hex", HexHResult(probe.create_hresult));
    value.Set("present_hresult", probe.present_hresult);
    value.Set("present_hresult_hex", HexHResult(probe.present_hresult));
    value.Set("readback_hresult", probe.readback_hresult);
    value.Set("readback_hresult_hex", HexHResult(probe.readback_hresult));
    value.Set("success", probe.success);
    value.Set("device_created", probe.device_created);
    value.Set("swapchain_created", probe.swapchain_created);
    value.Set("clear_ok", probe.clear_ok);
    value.Set("readback_ok", probe.readback_ok);
    value.Set("present_ok", probe.present_ok);
    value.Set("driver_type_requested", probe.driver_type_requested);
    value.Set("feature_level", probe.feature_level);
    value.Set("feature_level_name", FeatureLevelName(probe.feature_level));
    value.Set("width", probe.width);
    value.Set("height", probe.height);
    value.Set("buffer_count", probe.buffer_count);
    value.Set("format", probe.format);
    value.Set("swap_effect", probe.swap_effect);
    value.Set("clear_color", probe.clear_color);
    value.Set("window_class", probe.window_class);
    value.Set("fixed_size", probe.fixed_size);
    value.Set("checksum", json::HexU64(probe.checksum));
    value.Set("error", probe.error);
    return value;
}

} // namespace

PresentProbeResult RunPresentProbe() {
    PresentProbeResult result;
    result.outcome = "present-probe";

    const std::wstring system_directory = SystemDirectory();
    if (system_directory.empty()) {
        result.outcome = "setup-failed";
        result.error = "GetSystemDirectoryW failed";
        return result;
    }
    const std::wstring system_dll = system_directory + L"\\d3d11.dll";

    HMODULE direct_module =
        LoadLibraryExW(system_dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    result.direct.loaded = direct_module != nullptr;
    result.direct.source_path = Narrow(system_dll);
    result.direct.module_path = ModulePath(direct_module);
    if (direct_module == nullptr) {
        result.outcome = "setup-failed";
        result.error = "failed to load System32\\d3d11.dll";
        return result;
    }
    ProbeSwapchain(direct_module, &result.direct);

    wchar_t executable[MAX_PATH] = {};
    const DWORD executable_length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (executable_length == 0 || executable_length >= MAX_PATH) {
        result.outcome = "setup-failed";
        result.error = "GetModuleFileNameW failed";
        FreeLibrary(direct_module);
        return result;
    }
    const std::filesystem::path executable_directory =
        std::filesystem::path(executable).parent_path();
    const std::filesystem::path proxy_source = executable_directory / L"vultra_d3d11_proxy.dll";
    std::error_code ec;
    if (!std::filesystem::exists(proxy_source, ec) || ec) {
        result.outcome = "setup-failed";
        result.error = "vultra_d3d11_proxy.dll was not found next to vultra_bench.exe";
        FreeLibrary(direct_module);
        return result;
    }

    StagedProxy staging;
    std::string staging_error;
    if (!staging.Stage(proxy_source, L"d3d11.dll", &staging_error)) {
        result.outcome = "setup-failed";
        result.error = staging_error;
        FreeLibrary(direct_module);
        return result;
    }
    result.proxy.loaded = staging.loaded();
    result.proxy.source_path = staging.source_path();
    result.proxy.module_path = staging.module_path();
    HMODULE proxy_module = staging.module();

    using RealPathFn = const wchar_t*(WINAPI*)();
    const auto real_path =
        reinterpret_cast<RealPathFn>(GetProcAddress(proxy_module, "VultraProxyGetRealDllPath"));
    ProbeSwapchain(proxy_module, &result.proxy);
    if (real_path != nullptr) {
        const wchar_t* path = real_path();
        if (path != nullptr) result.proxy.real_dll_path = Narrow(path);
    }

    const FARPROC direct_entry = GetProcAddress(direct_module, "D3D11CreateDeviceAndSwapChain");
    const FARPROC proxy_entry = GetProcAddress(proxy_module, "D3D11CreateDeviceAndSwapChain");
    result.entry_points_differ =
        direct_entry != nullptr && proxy_entry != nullptr && direct_entry != proxy_entry;
    result.proxy_forwarded_to_system32 = SamePath(result.proxy.real_dll_path, Narrow(system_dll));
    result.checksum_match = result.direct.readback_ok && result.proxy.readback_ok &&
                            result.direct.checksum == result.proxy.checksum;
    result.match = result.direct.success && result.proxy.success && result.checksum_match &&
                   result.direct.feature_level == result.proxy.feature_level &&
                   result.direct.driver_type_requested == result.proxy.driver_type_requested;
    const bool validation_ok =
        result.match && result.entry_points_differ && result.proxy_forwarded_to_system32;

    std::string cleanup_error;
    const bool staging_cleanup = staging.Cleanup(&cleanup_error);
    const bool direct_cleanup = FreeLibrary(direct_module) != FALSE;
    result.cleanup_ok = staging_cleanup && direct_cleanup;
    if (!result.cleanup_ok) {
        result.cleanup_error = cleanup_error;
        if (!direct_cleanup) {
            if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
            result.cleanup_error += "FreeLibrary(direct) failed";
        }
    }

    result.success = validation_ok && result.cleanup_ok;
    if (result.direct.setup_failed || result.proxy.setup_failed) {
        result.outcome = "setup-failed";
    } else {
        result.outcome = result.success ? "present-passthrough-validated" : "failed";
    }

    if (!result.success) {
        if (result.direct.setup_failed || result.proxy.setup_failed) {
            result.error = "probe setup failed: " +
                           (result.direct.setup_failed ? result.direct.error : result.proxy.error);
        } else if (!validation_ok) {
            if (!result.direct.success) {
                result.error = "direct swapchain path failed: " + result.direct.error;
            } else if (!result.proxy.success) {
                result.error = "proxy swapchain path failed: " + result.proxy.error;
            } else if (!result.checksum_match) {
                result.error = "direct and proxy readback checksums differ";
            } else if (!result.match) {
                result.error = "direct and proxy swapchain results differ";
            } else if (!result.entry_points_differ) {
                result.error = "proxy export resolved to the same address as System32";
            } else {
                result.error = "proxy did not forward to System32\\d3d11.dll";
            }
        } else {
            result.error = "cleanup failed: " + result.cleanup_error;
        }
    }
    return result;
}

json::Value PresentProbeToJson(const PresentProbeResult& result, const std::string& build,
                               const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_present");
    root.Set("schema", 2);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Opt-in windowed pass-through probe. A uniquely named temporary directory holds the "
             "proxy DLL as d3d11.dll. The D3D11 device and swapchain are created through the "
             "proxy, which forwards to System32\\d3d11.dll; clear/readback/present then run on the "
             "real D3D11 objects. No game process is involved and no system DLL is replaced.");
    root.Set("direct", SwapchainProbeToJson(result.direct));
    root.Set("proxy", SwapchainProbeToJson(result.proxy));
    root.Set("entry_points_differ", result.entry_points_differ);
    root.Set("proxy_forwarded_to_system32", result.proxy_forwarded_to_system32);
    root.Set("checksum_match", result.checksum_match);
    root.Set("match", result.match);
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    return root;
}

} // namespace vultra::translate
