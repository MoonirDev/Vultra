#include "vultra/translate/swapchain_probe.hpp"

#include "d3d_common.hpp"
#include "proxy_staging.hpp"

#include "vultra/core/checksum.hpp"

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>

#include <cstring>
#include <filesystem>
#include <iterator>
#include <new>
#include <string>
#include <system_error>
#include <utility>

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
constexpr uint32_t kResizeWidth = 320;
constexpr uint32_t kResizeHeight = 240;
constexpr uint32_t kFramesBeforeResize = 3;
constexpr uint32_t kFramesAfterResize = 2;
constexpr uint32_t kTotalFrames = kFramesBeforeResize + kFramesAfterResize;
constexpr uint8_t kExpectedBgra[4] = {191, 128, 64, 255};
constexpr DWORD kWindowStyle = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;

const char* kHlsl = R"(
struct VSInput { float3 position : POSITION; };
struct VSOutput { float4 position : SV_POSITION; };
cbuffer ColorConstants : register(b0) { float4 color; };
VSOutput VSMain(VSInput input) {
    VSOutput output;
    output.position = float4(input.position, 1.0);
    return output;
}
float4 PSMain(VSOutput input) : SV_TARGET {
    return color;
}
)";

using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                      LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

using CreateDeviceAndSwapChainFn = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
    const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*,
    ID3D11DeviceContext**);

std::wstring MakeWindowClass() {
    static int counter = 0;
    ++counter;
    return L"VultraSwapchainProbe-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
           std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(counter);
}

struct WindowGuard {
    HWND window = nullptr;
    std::wstring class_name;
    ~WindowGuard() {
        if (window != nullptr) DestroyWindow(window);
        if (!class_name.empty()) {
            UnregisterClassW(class_name.c_str(), GetModuleHandleW(nullptr));
        }
    }
};

void PumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

HWND CreateProbeWindow(uint32_t width, uint32_t height, std::wstring* class_name,
                       std::string* error) {
    *class_name = MakeWindowClass();
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = class_name->c_str();
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (RegisterClassW(&window_class) == 0) {
        if (error) *error = "RegisterClassW failed";
        return nullptr;
    }
    RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    AdjustWindowRect(&rect, kWindowStyle, FALSE);
    HWND window = CreateWindowExW(0, class_name->c_str(), L"Vultra swapchain probe", kWindowStyle,
                                  CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                                  rect.bottom - rect.top, nullptr, nullptr, window_class.hInstance,
                                  nullptr);
    if (window == nullptr) {
        if (error) *error = "CreateWindowExW failed";
        UnregisterClassW(class_name->c_str(), window_class.hInstance);
        return nullptr;
    }
    ShowWindow(window, SW_SHOWNA);
    UpdateWindow(window);
    PumpMessages();
    return window;
}

bool ResizeWindowClient(HWND window, uint32_t width, uint32_t height) {
    RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    AdjustWindowRect(&rect, kWindowStyle, FALSE);
    if (SetWindowPos(window, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) == FALSE) {
        return false;
    }
    PumpMessages();
    RECT client{};
    if (GetClientRect(window, &client) == FALSE) return false;
    return client.right == static_cast<LONG>(width) &&
           client.bottom == static_cast<LONG>(height);
}

HRESULT CompileShader(const D3DCompileFn compile, const char* entry, const char* target,
                      ID3DBlob** blob, std::string* error) {
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kHlsl, std::strlen(kHlsl), "vultra_swapchain.hlsl", nullptr,
                               nullptr, entry, target,
                               D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                               blob, &errors);
    if (FAILED(hr) && errors != nullptr && error != nullptr) {
        error->assign(static_cast<const char*>(errors->GetBufferPointer()),
                      errors->GetBufferSize());
    }
    if (errors != nullptr) errors->Release();
    return hr;
}

struct Vertex {
    float position[3];
};

void DrawFrame(ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv,
               ID3D11RasterizerState* rasterizer, ID3D11InputLayout* input_layout,
               ID3D11Buffer* vertex_buffer, ID3D11Buffer* constant_buffer,
               ID3D11VertexShader* vs, ID3D11PixelShader* ps, uint32_t width, uint32_t height) {
    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context->ClearRenderTargetView(rtv, clear);
    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                            0.0f, 1.0f};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(rasterizer);
    context->OMSetRenderTargets(1, &rtv, nullptr);
    const UINT stride = sizeof(Vertex);
    const UINT offset = 0;
    context->IASetInputLayout(input_layout);
    context->IASetVertexBuffers(0, 1, &vertex_buffer, &stride, &offset);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &constant_buffer);
    context->PSSetShader(ps, nullptr, 0);
    context->Draw(3, 0);
}

bool ReadbackVerify(ID3D11Device* device, ID3D11DeviceContext* context,
                    ID3D11Texture2D* backbuffer, uint32_t width, uint32_t height,
                    uint64_t* checksum, uint32_t* max_delta, bool* pixels_match) {
    D3D11_TEXTURE2D_DESC desc{};
    backbuffer->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &staging);
    if (FAILED(hr) || staging == nullptr) {
        if (staging != nullptr) staging->Release();
        return false;
    }
    context->CopyResource(staging, backbuffer);
    context->Flush();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
    bool ok = false;
    if (SUCCEEDED(hr)) {
        if (mapped.pData != nullptr &&
            static_cast<size_t>(mapped.RowPitch) >= static_cast<size_t>(width) * 4) {
            bool match = true;
            uint32_t delta = 0;
            uint64_t hash = 14695981039346656037ull;
            for (uint32_t y = 0; y < height; ++y) {
                const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                  static_cast<size_t>(y) * mapped.RowPitch;
                hash = vultra::checksum::Fnv1a64(row, static_cast<size_t>(width) * 4, hash);
                for (uint32_t x = 0; x < width; ++x) {
                    const uint8_t* pixel = row + static_cast<size_t>(x) * 4;
                    for (size_t channel = 0; channel < 4; ++channel) {
                        const int difference =
                            static_cast<int>(pixel[channel]) - kExpectedBgra[channel];
                        const uint32_t magnitude =
                            static_cast<uint32_t>(difference < 0 ? -difference : difference);
                        if (magnitude > delta) delta = magnitude;
                        if (magnitude > 1) match = false;
                    }
                }
            }
            *checksum = hash;
            *max_delta = delta;
            *pixels_match = match;
            ok = true;
        }
        context->Unmap(staging, 0);
    }
    staging->Release();
    return ok;
}

void ReleasePathObjects(ID3D11DeviceContext* context, IDXGISwapChain* swapchain,
                        ID3D11Device* device) {
    if (context != nullptr) context->Release();
    if (swapchain != nullptr) swapchain->Release();
    if (device != nullptr) device->Release();
}

void RunPath(HMODULE module, const D3DCompileFn compile, bool use_present1,
             SwapchainPathResult* result) {
    result->attempted = true;
    result->loaded = module != nullptr;
    result->module_path = ModulePath(module);
    result->format = "BGRA8_UNORM";
    result->width = kWidth;
    result->height = kHeight;
    result->resize_width = kResizeWidth;
    result->resize_height = kResizeHeight;
    result->driver_type_requested = "hardware";
    if (module == nullptr) {
        result->error = "d3d11.dll module was not loaded";
        return;
    }

    const auto create = reinterpret_cast<CreateDeviceAndSwapChainFn>(
        GetProcAddress(module, "D3D11CreateDeviceAndSwapChain"));
    result->entry_resolved = create != nullptr;
    if (create == nullptr) {
        result->create_hresult = static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        result->error = "D3D11CreateDeviceAndSwapChain not found";
        return;
    }

    std::wstring class_name;
    std::string window_error;
    HWND window = CreateProbeWindow(kWidth, kHeight, &class_name, &window_error);
    if (window == nullptr) {
        result->error = window_error;
        return;
    }
    WindowGuard window_guard{window, class_name};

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

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    IDXGISwapChain* swapchain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
                        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &desc,
                        &swapchain, &device, &level, &context);
    if (FAILED(hr)) {
        ReleasePathObjects(context, swapchain, device);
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
        result->error = "device/swapchain creation failed (" + HexHResult(result->create_hresult) +
                        ")";
        ReleasePathObjects(context, swapchain, device);
        return;
    }

    IDXGISwapChain1* swapchain1 = nullptr;
    if (use_present1) {
        const HRESULT qi = swapchain->QueryInterface(IID_PPV_ARGS(&swapchain1));
        if (FAILED(qi) || swapchain1 == nullptr) {
            result->error = "IDXGISwapChain1 is not available (" +
                            HexHResult(static_cast<int32_t>(qi)) + ")";
            ReleasePathObjects(context, swapchain, device);
            return;
        }
    }

    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    result->vs_hresult = static_cast<int32_t>(
        CompileShader(compile, "VSMain", "vs_5_0", &vs_blob, &result->vs_error));
    result->ps_hresult = static_cast<int32_t>(
        CompileShader(compile, "PSMain", "ps_5_0", &ps_blob, &result->ps_error));
    result->vs_compiled = vs_blob != nullptr;
    result->ps_compiled = ps_blob != nullptr;
    if (!result->vs_compiled || !result->ps_compiled) {
        result->error = "HLSL compilation failed";
        if (vs_blob) vs_blob->Release();
        if (ps_blob) ps_blob->Release();
        if (swapchain1) swapchain1->Release();
        ReleasePathObjects(context, swapchain, device);
        return;
    }

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* input_layout = nullptr;
    ID3D11Buffer* vertex_buffer = nullptr;
    ID3D11Buffer* constant_buffer = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11Texture2D* backbuffer = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;

    hr = device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr,
                                    &vs);
    if (SUCCEEDED(hr)) {
        hr = device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(),
                                       nullptr, &ps);
    }
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (SUCCEEDED(hr)) {
        hr = device->CreateInputLayout(layout, 1, vs_blob->GetBufferPointer(),
                                       vs_blob->GetBufferSize(), &input_layout);
    }

    const Vertex vertices[3] = {
        {{-1.0f, -1.0f, 0.0f}},
        {{3.0f, -1.0f, 0.0f}},
        {{-1.0f, 3.0f, 0.0f}},
    };
    D3D11_BUFFER_DESC buffer_desc{};
    buffer_desc.ByteWidth = sizeof(vertices);
    buffer_desc.Usage = D3D11_USAGE_DEFAULT;
    buffer_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vertex_data{};
    vertex_data.pSysMem = vertices;
    if (SUCCEEDED(hr)) {
        hr = device->CreateBuffer(&buffer_desc, &vertex_data, &vertex_buffer);
    }

    const float color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    buffer_desc.ByteWidth = sizeof(color);
    buffer_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA color_data{};
    color_data.pSysMem = color;
    if (SUCCEEDED(hr)) {
        hr = device->CreateBuffer(&buffer_desc, &color_data, &constant_buffer);
    }

    D3D11_RASTERIZER_DESC rasterizer_desc{};
    rasterizer_desc.FillMode = D3D11_FILL_SOLID;
    rasterizer_desc.CullMode = D3D11_CULL_NONE;
    rasterizer_desc.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) {
        hr = device->CreateRasterizerState(&rasterizer_desc, &rasterizer);
    }

    const auto create_rtv = [&]() -> HRESULT {
        if (rtv != nullptr) {
            rtv->Release();
            rtv = nullptr;
        }
        if (backbuffer != nullptr) {
            backbuffer->Release();
            backbuffer = nullptr;
        }
        HRESULT result_hr = swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer));
        if (SUCCEEDED(result_hr)) {
            result_hr = device->CreateRenderTargetView(backbuffer, nullptr, &rtv);
        }
        return result_hr;
    };

    hr = SUCCEEDED(hr) ? create_rtv() : hr;
    result->pipeline_created = SUCCEEDED(hr) && vs != nullptr && ps != nullptr &&
                               input_layout != nullptr && vertex_buffer != nullptr &&
                               constant_buffer != nullptr && rasterizer != nullptr &&
                               rtv != nullptr;
    if (!result->pipeline_created) {
        result->error = "pipeline creation failed (" + HexHResult(static_cast<int32_t>(hr)) + ")";
    }

    uint32_t current_width = kWidth;
    uint32_t current_height = kHeight;
    bool ok = result->pipeline_created;

    const auto present_frame = [&](bool readback, uint64_t* checksum, uint32_t* max_delta,
                                   bool* pixels_match) -> bool {
        DrawFrame(context, rtv, rasterizer, input_layout, vertex_buffer, constant_buffer, vs, ps,
                  current_width, current_height);
        result->draw_issued = true;
        if (readback) {
            if (!ReadbackVerify(device, context, backbuffer, current_width, current_height, checksum,
                                max_delta, pixels_match)) {
                result->error = "backbuffer readback failed";
                return false;
            }
            result->readback_ok = true;
        }
        result->present_attempted = true;
        HRESULT present = E_FAIL;
        if (use_present1) {
            DXGI_PRESENT_PARAMETERS parameters{};
            present = swapchain1->Present1(0, 0, &parameters);
        } else {
            present = swapchain->Present(0, 0);
        }
        result->present_hresult = static_cast<int32_t>(present);
        if (present != S_OK) {
            const std::string label = use_present1 ? "Present1" : "Present";
            result->error = present == DXGI_STATUS_OCCLUDED
                                ? label + " returned DXGI_STATUS_OCCLUDED (frame not displayed)"
                                : label + " failed (" + HexHResult(result->present_hresult) + ")";
            return false;
        }
        ++result->frames_presented;
        return true;
    };

    for (uint32_t frame = 0; frame < kFramesBeforeResize && ok; ++frame) {
        const bool first = frame == 0;
        ok = present_frame(first, first ? &result->checksum : nullptr,
                           first ? &result->max_delta : nullptr,
                           first ? &result->pixels_match : nullptr);
    }

    if (ok) {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->Flush();
        if (rtv != nullptr) {
            rtv->Release();
            rtv = nullptr;
        }
        if (backbuffer != nullptr) {
            backbuffer->Release();
            backbuffer = nullptr;
        }
        result->window_resize_ok = ResizeWindowClient(window, kResizeWidth, kResizeHeight);
        result->resize_attempted = true;
        const HRESULT resize =
            swapchain->ResizeBuffers(0, kResizeWidth, kResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
        result->resize_hresult = static_cast<int32_t>(resize);
        if (resize == S_OK) {
            DXGI_SWAP_CHAIN_DESC actual{};
            if (SUCCEEDED(swapchain->GetDesc(&actual))) {
                result->resized_width = actual.BufferDesc.Width;
                result->resized_height = actual.BufferDesc.Height;
            }
            result->resize_ok = result->window_resize_ok &&
                                result->resized_width == kResizeWidth &&
                                result->resized_height == kResizeHeight;
            if (result->resize_ok) {
                current_width = result->resized_width;
                current_height = result->resized_height;
                hr = create_rtv();
                if (FAILED(hr) || rtv == nullptr) {
                    result->error =
                        "render target creation after resize failed (" +
                        HexHResult(static_cast<int32_t>(hr)) + ")";
                    ok = false;
                }
            } else {
                result->error = result->window_resize_ok
                                    ? "swapchain extent after resize does not match the request"
                                    : "window client resize failed";
                ok = false;
            }
        } else {
            result->error = "ResizeBuffers failed (" + HexHResult(result->resize_hresult) + ")";
            ok = false;
        }
    }

    for (uint32_t frame = 0; frame < kFramesAfterResize && ok; ++frame) {
        const bool first = frame == 0;
        ok = present_frame(first, first ? &result->resized_checksum : nullptr,
                           first ? &result->resized_max_delta : nullptr,
                           first ? &result->resized_pixels_match : nullptr);
    }

    if (ok) {
        UINT last_present_count = 0;
        const HRESULT count_hr = swapchain->GetLastPresentCount(&last_present_count);
        result->last_present_count = last_present_count;
        result->present_ok = SUCCEEDED(count_hr) &&
                             result->frames_presented == kTotalFrames &&
                             last_present_count >= kTotalFrames;
    }

    if (rtv) rtv->Release();
    if (backbuffer) backbuffer->Release();
    if (rasterizer) rasterizer->Release();
    if (constant_buffer) constant_buffer->Release();
    if (vertex_buffer) vertex_buffer->Release();
    if (input_layout) input_layout->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_blob) ps_blob->Release();
    if (vs_blob) vs_blob->Release();
    if (swapchain1) swapchain1->Release();
    ReleasePathObjects(context, swapchain, device);
}

using D3D11CreateDeviceFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                            const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                            D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

using CreateDXGIFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
using CreateDXGIFactoryFn = HRESULT(WINAPI*)(REFIID, void**);

void RunDxgiPath(HMODULE dxgi_module, HMODULE d3d11_module, const D3DCompileFn compile,
                 DxgiFactoryPathResult* result) {
    result->attempted = true;
    result->loaded = dxgi_module != nullptr;
    result->module_path = ModulePath(dxgi_module);
    result->format = "BGRA8_UNORM";
    result->width = kWidth;
    result->height = kHeight;
    result->resize_width = kResizeWidth;
    result->resize_height = kResizeHeight;
    result->driver_type_requested = "hardware";
    if (dxgi_module == nullptr || d3d11_module == nullptr) {
        result->error = "dxgi.dll or d3d11.dll module was not loaded";
        return;
    }

    const auto create_factory = reinterpret_cast<CreateDXGIFactory2Fn>(
        GetProcAddress(dxgi_module, "CreateDXGIFactory2"));
    const auto create_factory_legacy = reinterpret_cast<CreateDXGIFactoryFn>(
        GetProcAddress(dxgi_module, "CreateDXGIFactory"));
    result->entry_resolved = create_factory != nullptr;
    if (create_factory == nullptr) {
        result->create_factory_hresult =
            static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        result->error = "CreateDXGIFactory2 not found";
        return;
    }
    const auto create_device = reinterpret_cast<D3D11CreateDeviceFn>(
        GetProcAddress(d3d11_module, "D3D11CreateDevice"));
    if (create_device == nullptr) {
        result->error = "D3D11CreateDevice not found";
        return;
    }

    std::wstring class_name;
    std::string window_error;
    HWND window = CreateProbeWindow(kWidth, kHeight, &class_name, &window_error);
    if (window == nullptr) {
        result->error = window_error;
        return;
    }
    WindowGuard window_guard{window, class_name};

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = create_device(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device,
                               &level, &context);
    if (FAILED(hr)) {
        if (context) {
            context->Release();
            context = nullptr;
        }
        if (device) {
            device->Release();
            device = nullptr;
        }
        hr = create_device(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels,
                           static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, &level,
                           &context);
        result->driver_type_requested = "warp";
    }
    result->create_device_hresult = static_cast<int32_t>(hr);
    result->device_created = device != nullptr && context != nullptr;
    result->feature_level = static_cast<int32_t>(level);
    if (FAILED(hr) || device == nullptr || context == nullptr) {
        result->error =
            "D3D11 device creation failed (" + HexHResult(result->create_device_hresult) + ")";
        if (context) context->Release();
        if (device) device->Release();
        return;
    }

    IDXGIFactory2* factory = nullptr;
    hr = create_factory(0, IID_PPV_ARGS(&factory));
    result->create_factory_hresult = static_cast<int32_t>(hr);
    result->factory_created = SUCCEEDED(hr) && factory != nullptr;
    if (!result->factory_created) {
        result->error = "CreateDXGIFactory2 failed (" +
                        HexHResult(result->create_factory_hresult) + ")";
        if (factory) factory->Release();
        context->Release();
        device->Release();
        return;
    }

    if (create_factory_legacy != nullptr) {
        IDXGIFactory* legacy = nullptr;
        hr = create_factory_legacy(IID_PPV_ARGS(&legacy));
        result->legacy_factory_created = SUCCEEDED(hr) && legacy != nullptr;
        if (result->legacy_factory_created) {
            IDXGIFactory2* legacy2 = nullptr;
            const HRESULT qi = legacy->QueryInterface(IID_PPV_ARGS(&legacy2));
            result->legacy_qi_hresult = static_cast<int32_t>(qi);
            if (SUCCEEDED(qi) && legacy2 != nullptr) {
                IDXGIAdapter1* adapter1 = nullptr;
                const HRESULT enum_hr = legacy2->EnumAdapters1(0, &adapter1);
                result->legacy_enum_hresult = static_cast<int32_t>(enum_hr);
                result->legacy_enum_adapters1 =
                    SUCCEEDED(enum_hr) && adapter1 != nullptr;
                result->legacy_is_current = legacy2->IsCurrent() != FALSE;
                if (adapter1) adapter1->Release();
                legacy2->Release();
            }
            legacy->Release();
        }
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;

    IDXGISwapChain1* swapchain = nullptr;
    hr = factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &swapchain);
    result->create_swapchain_hresult = static_cast<int32_t>(hr);
    result->swapchain_created = SUCCEEDED(hr) && swapchain != nullptr;
    if (!result->swapchain_created) {
        result->error = "CreateSwapChainForHwnd failed (" +
                        HexHResult(result->create_swapchain_hresult) + ")";
        if (swapchain) swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        return;
    }

    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    const HRESULT vs_hr = CompileShader(compile, "VSMain", "vs_5_0", &vs_blob, nullptr);
    const HRESULT ps_hr = CompileShader(compile, "PSMain", "ps_5_0", &ps_blob, nullptr);
    if (FAILED(vs_hr) || FAILED(ps_hr) || vs_blob == nullptr || ps_blob == nullptr) {
        result->error = "HLSL compilation failed";
        if (vs_blob) vs_blob->Release();
        if (ps_blob) ps_blob->Release();
        swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        return;
    }

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* input_layout = nullptr;
    ID3D11Buffer* vertex_buffer = nullptr;
    ID3D11Buffer* constant_buffer = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11Texture2D* backbuffer = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;

    hr = device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr,
                                    &vs);
    if (SUCCEEDED(hr)) {
        hr = device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(),
                                       nullptr, &ps);
    }
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (SUCCEEDED(hr)) {
        hr = device->CreateInputLayout(layout, 1, vs_blob->GetBufferPointer(),
                                       vs_blob->GetBufferSize(), &input_layout);
    }

    const Vertex vertices[3] = {
        {{-1.0f, -1.0f, 0.0f}},
        {{3.0f, -1.0f, 0.0f}},
        {{-1.0f, 3.0f, 0.0f}},
    };
    D3D11_BUFFER_DESC buffer_desc{};
    buffer_desc.ByteWidth = sizeof(vertices);
    buffer_desc.Usage = D3D11_USAGE_DEFAULT;
    buffer_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vertex_data{};
    vertex_data.pSysMem = vertices;
    if (SUCCEEDED(hr)) {
        hr = device->CreateBuffer(&buffer_desc, &vertex_data, &vertex_buffer);
    }

    const float color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    buffer_desc.ByteWidth = sizeof(color);
    buffer_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA color_data{};
    color_data.pSysMem = color;
    if (SUCCEEDED(hr)) {
        hr = device->CreateBuffer(&buffer_desc, &color_data, &constant_buffer);
    }

    D3D11_RASTERIZER_DESC rasterizer_desc{};
    rasterizer_desc.FillMode = D3D11_FILL_SOLID;
    rasterizer_desc.CullMode = D3D11_CULL_NONE;
    rasterizer_desc.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) {
        hr = device->CreateRasterizerState(&rasterizer_desc, &rasterizer);
    }

    const auto create_rtv = [&]() -> HRESULT {
        if (rtv != nullptr) {
            rtv->Release();
            rtv = nullptr;
        }
        if (backbuffer != nullptr) {
            backbuffer->Release();
            backbuffer = nullptr;
        }
        HRESULT result_hr = swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer));
        if (SUCCEEDED(result_hr)) {
            result_hr = device->CreateRenderTargetView(backbuffer, nullptr, &rtv);
        }
        return result_hr;
    };

    hr = SUCCEEDED(hr) ? create_rtv() : hr;
    result->pipeline_created = SUCCEEDED(hr) && vs != nullptr && ps != nullptr &&
                               input_layout != nullptr && vertex_buffer != nullptr &&
                               constant_buffer != nullptr && rasterizer != nullptr &&
                               rtv != nullptr;
    if (!result->pipeline_created) {
        result->error = "pipeline creation failed (" + HexHResult(static_cast<int32_t>(hr)) + ")";
    }

    uint32_t current_width = kWidth;
    uint32_t current_height = kHeight;
    bool ok = result->pipeline_created;

    const auto present_frame = [&](bool readback, uint64_t* checksum, uint32_t* max_delta,
                                   bool* pixels_match) -> bool {
        DrawFrame(context, rtv, rasterizer, input_layout, vertex_buffer, constant_buffer, vs, ps,
                  current_width, current_height);
        result->draw_issued = true;
        if (readback) {
            if (!ReadbackVerify(device, context, backbuffer, current_width, current_height, checksum,
                                max_delta, pixels_match)) {
                result->error = "backbuffer readback failed";
                return false;
            }
            result->readback_ok = true;
        }
        result->present_attempted = true;
        DXGI_PRESENT_PARAMETERS parameters{};
        const HRESULT present = swapchain->Present1(0, 0, &parameters);
        result->present_hresult = static_cast<int32_t>(present);
        if (present != S_OK) {
            result->error = present == DXGI_STATUS_OCCLUDED
                                ? "Present1 returned DXGI_STATUS_OCCLUDED (frame not displayed)"
                                : "Present1 failed (" + HexHResult(result->present_hresult) + ")";
            return false;
        }
        ++result->frames_presented;
        return true;
    };

    for (uint32_t frame = 0; frame < kFramesBeforeResize && ok; ++frame) {
        const bool first = frame == 0;
        ok = present_frame(first, first ? &result->checksum : nullptr,
                           first ? &result->max_delta : nullptr,
                           first ? &result->pixels_match : nullptr);
    }

    if (ok) {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->Flush();
        if (rtv != nullptr) {
            rtv->Release();
            rtv = nullptr;
        }
        if (backbuffer != nullptr) {
            backbuffer->Release();
            backbuffer = nullptr;
        }
        result->window_resize_ok = ResizeWindowClient(window, kResizeWidth, kResizeHeight);
        result->resize_attempted = true;
        const HRESULT resize =
            swapchain->ResizeBuffers(0, kResizeWidth, kResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
        result->resize_hresult = static_cast<int32_t>(resize);
        if (resize == S_OK) {
            DXGI_SWAP_CHAIN_DESC1 actual{};
            if (SUCCEEDED(swapchain->GetDesc1(&actual))) {
                result->resized_width = actual.Width;
                result->resized_height = actual.Height;
            }
            result->resize_ok = result->window_resize_ok &&
                                result->resized_width == kResizeWidth &&
                                result->resized_height == kResizeHeight;
            if (result->resize_ok) {
                current_width = result->resized_width;
                current_height = result->resized_height;
                hr = create_rtv();
                if (FAILED(hr) || rtv == nullptr) {
                    result->error = "render target creation after resize failed (" +
                                    HexHResult(static_cast<int32_t>(hr)) + ")";
                    ok = false;
                }
            } else {
                result->error = result->window_resize_ok
                                    ? "swapchain extent after resize does not match the request"
                                    : "window client resize failed";
                ok = false;
            }
        } else {
            result->error = "ResizeBuffers failed (" + HexHResult(result->resize_hresult) + ")";
            ok = false;
        }
    }

    for (uint32_t frame = 0; frame < kFramesAfterResize && ok; ++frame) {
        const bool first = frame == 0;
        ok = present_frame(first, first ? &result->resized_checksum : nullptr,
                           first ? &result->resized_max_delta : nullptr,
                           first ? &result->resized_pixels_match : nullptr);
    }

    if (ok) {
        UINT last_present_count = 0;
        const HRESULT count_hr = swapchain->GetLastPresentCount(&last_present_count);
        result->last_present_count = last_present_count;
        result->present_ok = SUCCEEDED(count_hr) &&
                             result->frames_presented == kTotalFrames &&
                             last_present_count >= kTotalFrames;
    }

    if (rtv) rtv->Release();
    if (backbuffer) backbuffer->Release();
    if (rasterizer) rasterizer->Release();
    if (constant_buffer) constant_buffer->Release();
    if (vertex_buffer) vertex_buffer->Release();
    if (input_layout) input_layout->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_blob) ps_blob->Release();
    if (vs_blob) vs_blob->Release();
    swapchain->Release();
    factory->Release();
    context->Release();
    device->Release();
}

json::Value DxgiPathToJson(const DxgiFactoryPathResult& path) {
    json::Value value = json::Value::Object{};
    value.Set("attempted", path.attempted);
    value.Set("loaded", path.loaded);
    value.Set("source_path", path.source_path);
    value.Set("module_path", path.module_path);
    value.Set("real_dll_path", path.real_dll_path);
    value.Set("entry_resolved", path.entry_resolved);
    value.Set("create_device_hresult", path.create_device_hresult);
    value.Set("create_device_hresult_hex", HexHResult(path.create_device_hresult));
    value.Set("create_factory_hresult", path.create_factory_hresult);
    value.Set("create_factory_hresult_hex", HexHResult(path.create_factory_hresult));
    value.Set("create_swapchain_hresult", path.create_swapchain_hresult);
    value.Set("create_swapchain_hresult_hex", HexHResult(path.create_swapchain_hresult));
    value.Set("present_hresult", path.present_hresult);
    value.Set("present_hresult_hex", HexHResult(path.present_hresult));
    value.Set("resize_hresult", path.resize_hresult);
    value.Set("resize_hresult_hex", HexHResult(path.resize_hresult));
    value.Set("device_created", path.device_created);
    value.Set("factory_created", path.factory_created);
    value.Set("legacy_factory_created", path.legacy_factory_created);
    value.Set("legacy_enum_adapters1", path.legacy_enum_adapters1);
    value.Set("legacy_is_current", path.legacy_is_current);
    value.Set("legacy_qi_hresult", path.legacy_qi_hresult);
    value.Set("legacy_qi_hresult_hex", HexHResult(path.legacy_qi_hresult));
    value.Set("legacy_enum_hresult", path.legacy_enum_hresult);
    value.Set("legacy_enum_hresult_hex", HexHResult(path.legacy_enum_hresult));
    value.Set("swapchain_created", path.swapchain_created);
    value.Set("pipeline_created", path.pipeline_created);
    value.Set("draw_issued", path.draw_issued);
    value.Set("readback_ok", path.readback_ok);
    value.Set("pixels_match", path.pixels_match);
    value.Set("resized_pixels_match", path.resized_pixels_match);
    value.Set("present_attempted", path.present_attempted);
    value.Set("present_ok", path.present_ok);
    value.Set("resize_attempted", path.resize_attempted);
    value.Set("window_resize_ok", path.window_resize_ok);
    value.Set("resize_ok", path.resize_ok);
    value.Set("driver_type_requested", path.driver_type_requested);
    value.Set("feature_level", path.feature_level);
    value.Set("feature_level_name", FeatureLevelName(path.feature_level));
    value.Set("width", path.width);
    value.Set("height", path.height);
    value.Set("resize_width", path.resize_width);
    value.Set("resize_height", path.resize_height);
    value.Set("resized_width", path.resized_width);
    value.Set("resized_height", path.resized_height);
    value.Set("frames_presented", path.frames_presented);
    value.Set("last_present_count", path.last_present_count);
    value.Set("max_delta", path.max_delta);
    value.Set("resized_max_delta", path.resized_max_delta);
    value.Set("format", path.format);
    value.Set("checksum", json::HexU64(path.checksum));
    value.Set("resized_checksum", json::HexU64(path.resized_checksum));
    value.Set("error", path.error);
    return value;
}

json::Value PathToJson(const SwapchainPathResult& path) {
    json::Value value = json::Value::Object{};
    value.Set("attempted", path.attempted);
    value.Set("loaded", path.loaded);
    value.Set("source_path", path.source_path);
    value.Set("module_path", path.module_path);
    value.Set("real_dll_path", path.real_dll_path);
    value.Set("entry_resolved", path.entry_resolved);
    value.Set("create_hresult", path.create_hresult);
    value.Set("create_hresult_hex", HexHResult(path.create_hresult));
    value.Set("vs_hresult", path.vs_hresult);
    value.Set("vs_hresult_hex", HexHResult(path.vs_hresult));
    value.Set("ps_hresult", path.ps_hresult);
    value.Set("ps_hresult_hex", HexHResult(path.ps_hresult));
    value.Set("resize_hresult", path.resize_hresult);
    value.Set("resize_hresult_hex", HexHResult(path.resize_hresult));
    value.Set("present_hresult", path.present_hresult);
    value.Set("present_hresult_hex", HexHResult(path.present_hresult));
    value.Set("device_created", path.device_created);
    value.Set("swapchain_created", path.swapchain_created);
    value.Set("vs_compiled", path.vs_compiled);
    value.Set("ps_compiled", path.ps_compiled);
    value.Set("pipeline_created", path.pipeline_created);
    value.Set("draw_issued", path.draw_issued);
    value.Set("readback_ok", path.readback_ok);
    value.Set("pixels_match", path.pixels_match);
    value.Set("resized_pixels_match", path.resized_pixels_match);
    value.Set("present_attempted", path.present_attempted);
    value.Set("present_ok", path.present_ok);
    value.Set("resize_attempted", path.resize_attempted);
    value.Set("window_resize_ok", path.window_resize_ok);
    value.Set("resize_ok", path.resize_ok);
    value.Set("driver_type_requested", path.driver_type_requested);
    value.Set("feature_level", path.feature_level);
    value.Set("feature_level_name", FeatureLevelName(path.feature_level));
    value.Set("width", path.width);
    value.Set("height", path.height);
    value.Set("resize_width", path.resize_width);
    value.Set("resize_height", path.resize_height);
    value.Set("resized_width", path.resized_width);
    value.Set("resized_height", path.resized_height);
    value.Set("frames_presented", path.frames_presented);
    value.Set("last_present_count", path.last_present_count);
    value.Set("max_delta", path.max_delta);
    value.Set("resized_max_delta", path.resized_max_delta);
    value.Set("format", path.format);
    value.Set("checksum", json::HexU64(path.checksum));
    value.Set("resized_checksum", json::HexU64(path.resized_checksum));
    value.Set("vs_error", path.vs_error);
    value.Set("ps_error", path.ps_error);
    value.Set("error", path.error);
    return value;
}

json::Value InterceptToJson(const ProxyInterceptStats& stats) {
    json::Value value = json::Value::Object{};
    value.Set("version", stats.version);
    value.Set("struct_size", stats.struct_size);
    value.Set("swapchains_created", stats.swapchains_created);
    value.Set("present_calls", stats.present_calls);
    value.Set("present_ok", stats.present_ok);
    value.Set("present_failed", stats.present_failed);
    value.Set("present_s_ok", stats.present_s_ok);
    value.Set("present_occluded", stats.present_occluded);
    value.Set("present1_calls", stats.present1_calls);
    value.Set("present1_ok", stats.present1_ok);
    value.Set("present1_failed", stats.present1_failed);
    value.Set("present1_s_ok", stats.present1_s_ok);
    value.Set("present1_occluded", stats.present1_occluded);
    value.Set("resize_calls", stats.resize_calls);
    value.Set("last_present_hresult", stats.last_present_hresult);
    value.Set("last_present_hresult_hex", HexHResult(stats.last_present_hresult));
    value.Set("last_present1_hresult", stats.last_present1_hresult);
    value.Set("last_present1_hresult_hex", HexHResult(stats.last_present1_hresult));
    value.Set("last_resize_hresult", stats.last_resize_hresult);
    value.Set("last_resize_hresult_hex", HexHResult(stats.last_resize_hresult));
    value.Set("last_sync_interval", stats.last_sync_interval);
    value.Set("last_flags", stats.last_flags);
    value.Set("last_present1_flags", stats.last_present1_flags);
    value.Set("last_present1_dirty_rects", stats.last_present1_dirty_rects);
    value.Set("last_present1_scroll_rect", stats.last_present1_scroll_rect);
    return value;
}

} // namespace

SwapchainProbeResult RunProbe(bool use_present1) {
    SwapchainProbeResult result;
    result.present_mode = use_present1 ? "Present1" : "Present";
    result.outcome = use_present1 ? "present1-probe" : "swapchain-probe";

    const std::wstring system_directory = SystemDirectory();
    if (system_directory.empty()) {
        result.outcome = "setup-failed";
        result.error = "GetSystemDirectoryW failed";
        return result;
    }
    const std::wstring system_d3d11 = system_directory + L"\\d3d11.dll";
    HMODULE direct_module =
        LoadLibraryExW(system_d3d11.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    result.direct.loaded = direct_module != nullptr;
    result.direct.source_path = Narrow(system_d3d11);
    result.direct.module_path = ModulePath(direct_module);
    if (direct_module == nullptr) {
        result.outcome = "setup-failed";
        result.error = "failed to load System32\\d3d11.dll";
        return result;
    }

    HMODULE compiler_module = LoadLibraryExW(
        (system_directory + L"\\d3dcompiler_47.dll").c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = compiler_module != nullptr
                             ? reinterpret_cast<D3DCompileFn>(
                                   GetProcAddress(compiler_module, "D3DCompile"))
                             : nullptr;
    if (compile == nullptr) {
        result.outcome = "setup-failed";
        result.error = "failed to load D3DCompile from System32\\d3dcompiler_47.dll";
        FreeLibrary(direct_module);
        if (compiler_module) FreeLibrary(compiler_module);
        return result;
    }

    RunPath(direct_module, compile, use_present1, &result.direct);

    wchar_t executable[MAX_PATH] = {};
    const DWORD executable_length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (executable_length == 0 || executable_length >= MAX_PATH) {
        result.outcome = "setup-failed";
        result.error = "GetModuleFileNameW failed";
        FreeLibrary(direct_module);
        FreeLibrary(compiler_module);
        return result;
    }
    const std::filesystem::path proxy_source =
        std::filesystem::path(executable).parent_path() / L"vultra_d3d11_proxy.dll";
    StagedProxy staging;
    std::string staging_error;
    if (!staging.Stage(proxy_source, L"d3d11.dll", &staging_error)) {
        result.outcome = "setup-failed";
        result.error = staging_error;
        FreeLibrary(direct_module);
        FreeLibrary(compiler_module);
        return result;
    }
    result.proxy.loaded = staging.loaded();
    result.proxy.source_path = staging.source_path();
    result.proxy.module_path = staging.module_path();

    using GetStatsFn = void(WINAPI*)(ProxyInterceptStats*, uint32_t);
    using ResetStatsFn = void(WINAPI*)();
    const auto get_stats = reinterpret_cast<GetStatsFn>(
        GetProcAddress(staging.module(), "VultraProxyGetInterceptStats"));
    const auto reset_stats = reinterpret_cast<ResetStatsFn>(
        GetProcAddress(staging.module(), "VultraProxyResetInterceptStats"));
    result.stats_available = get_stats != nullptr && reset_stats != nullptr;
    if (reset_stats != nullptr) {
        reset_stats();
        result.stats_reset_ok = true;
    }

    RunPath(staging.module(), compile, use_present1, &result.proxy);
    if (get_stats != nullptr) {
        get_stats(&result.intercept, static_cast<uint32_t>(sizeof(ProxyInterceptStats)));
    }

    using RealPathFn = const wchar_t*(WINAPI*)();
    const auto real_path = reinterpret_cast<RealPathFn>(
        GetProcAddress(staging.module(), "VultraProxyGetRealDllPath"));
    if (real_path != nullptr) {
        const wchar_t* path = real_path();
        if (path != nullptr) result.proxy.real_dll_path = Narrow(path);
    }

    const FARPROC direct_entry =
        GetProcAddress(direct_module, "D3D11CreateDeviceAndSwapChain");
    const FARPROC proxy_entry =
        GetProcAddress(staging.module(), "D3D11CreateDeviceAndSwapChain");
    result.entry_points_differ =
        direct_entry != nullptr && proxy_entry != nullptr && direct_entry != proxy_entry;
    result.proxy_forwarded_to_system32 =
        SamePath(result.proxy.real_dll_path, Narrow(system_d3d11));
    result.checksum_match = result.direct.checksum != 0 &&
                            result.direct.checksum == result.proxy.checksum;
    result.resized_checksum_match = result.direct.resized_checksum != 0 &&
                                    result.direct.resized_checksum == result.proxy.resized_checksum;

    const auto path_ok = [](const SwapchainPathResult& path) {
        return path.device_created && path.swapchain_created && path.vs_compiled &&
               path.ps_compiled && path.pipeline_created && path.draw_issued &&
               path.readback_ok && path.pixels_match && path.resized_pixels_match &&
               path.present_ok && path.resize_ok && path.frames_presented == kTotalFrames &&
               path.last_present_count >= kTotalFrames;
    };
    result.match = path_ok(result.direct) && path_ok(result.proxy) &&
                   result.direct.feature_level == result.proxy.feature_level &&
                   result.direct.create_hresult == result.proxy.create_hresult &&
                   result.direct.driver_type_requested == result.proxy.driver_type_requested;

    const auto& stats = result.intercept;
    const uint64_t expected_present = use_present1 ? 0 : kTotalFrames;
    const uint64_t expected_present1 = use_present1 ? kTotalFrames : 0;
    result.stats_ok =
        result.stats_available && stats.version == kProxyInterceptStatsVersion &&
        stats.struct_size == static_cast<uint32_t>(sizeof(ProxyInterceptStats)) &&
        stats.swapchains_created == 1 && stats.present_calls == expected_present &&
        stats.present_ok == expected_present && stats.present_failed == 0 &&
        stats.present_s_ok == expected_present && stats.present_occluded == 0 &&
        stats.present1_calls == expected_present1 && stats.present1_ok == expected_present1 &&
        stats.present1_failed == 0 && stats.present1_s_ok == expected_present1 &&
        stats.present1_occluded == 0 && stats.resize_calls == 1 &&
        stats.last_present_hresult == S_OK && stats.last_present1_hresult == S_OK &&
        stats.last_resize_hresult == S_OK && stats.last_sync_interval == 0 &&
        stats.last_flags == 0 && stats.last_present1_flags == 0 &&
        stats.last_present1_dirty_rects == 0 && stats.last_present1_scroll_rect == 0;

    std::string cleanup_error;
    const bool staging_cleanup = staging.Cleanup(&cleanup_error);
    const bool direct_cleanup = FreeLibrary(direct_module) != FALSE;
    const bool compiler_cleanup = FreeLibrary(compiler_module) != FALSE;
    result.cleanup_ok = staging_cleanup && direct_cleanup && compiler_cleanup;
    if (!result.cleanup_ok) {
        result.cleanup_error = cleanup_error;
        if (!direct_cleanup) {
            if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
            result.cleanup_error += "FreeLibrary(direct) failed";
        }
        if (!compiler_cleanup) {
            if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
            result.cleanup_error += "FreeLibrary(compiler) failed";
        }
    }

    result.success = result.match && result.checksum_match && result.resized_checksum_match &&
                     result.stats_ok && result.entry_points_differ &&
                     result.proxy_forwarded_to_system32 && result.cleanup_ok;
    result.outcome = result.success ? (use_present1 ? "present1-intercepted"
                                                     : "swapchain-intercepted")
                                    : "failed";
    if (!result.success) {
        if (!path_ok(result.direct)) {
            result.error = "direct path: " +
                           (result.direct.error.empty() ? "incomplete swapchain sequence"
                                                        : result.direct.error);
        } else if (!path_ok(result.proxy)) {
            result.error = "proxy path: " +
                           (result.proxy.error.empty() ? "incomplete swapchain sequence"
                                                       : result.proxy.error);
        } else if (!result.checksum_match || !result.resized_checksum_match) {
            result.error = "direct and proxy frame checksums differ";
        } else if (!result.match) {
            result.error = "direct and proxy swapchain results differ";
        } else if (!result.stats_ok) {
            result.error = result.stats_available
                               ? "proxy interception counters do not match the expected calls"
                               : "proxy does not export interception counters";
        } else if (!result.entry_points_differ) {
            result.error = "proxy export resolved to the same address as System32";
        } else if (!result.proxy_forwarded_to_system32) {
            result.error = "proxy did not forward to System32\\d3d11.dll";
        } else {
            result.error = "cleanup failed: " + result.cleanup_error;
        }
    }
    return result;
}

SwapchainProbeResult RunSwapchainProbe() {
    return RunProbe(false);
}

SwapchainProbeResult RunPresent1Probe() {
    return RunProbe(true);
}

DxgiFactoryProbeResult RunDxgiFactoryProbe() {
    DxgiFactoryProbeResult result;
    result.outcome = "dxgi-factory-probe";

    const std::wstring system_directory = SystemDirectory();
    if (system_directory.empty()) {
        result.outcome = "setup-failed";
        result.error = "GetSystemDirectoryW failed";
        return result;
    }
    const std::wstring system_d3d11 = system_directory + L"\\d3d11.dll";
    const std::wstring system_dxgi = system_directory + L"\\dxgi.dll";
    HMODULE d3d11_module =
        LoadLibraryExW(system_d3d11.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE direct_dxgi =
        LoadLibraryExW(system_dxgi.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    result.direct.loaded = direct_dxgi != nullptr;
    result.direct.source_path = Narrow(system_dxgi);
    result.direct.module_path = ModulePath(direct_dxgi);
    if (d3d11_module == nullptr || direct_dxgi == nullptr) {
        result.outcome = "setup-failed";
        result.error = "failed to load System32 d3d11.dll or dxgi.dll";
        if (d3d11_module) FreeLibrary(d3d11_module);
        if (direct_dxgi) FreeLibrary(direct_dxgi);
        return result;
    }

    HMODULE compiler_module = LoadLibraryExW(
        (system_directory + L"\\d3dcompiler_47.dll").c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = compiler_module != nullptr
                             ? reinterpret_cast<D3DCompileFn>(
                                   GetProcAddress(compiler_module, "D3DCompile"))
                             : nullptr;
    if (compile == nullptr) {
        result.outcome = "setup-failed";
        result.error = "failed to load D3DCompile from System32\\d3dcompiler_47.dll";
        FreeLibrary(d3d11_module);
        FreeLibrary(direct_dxgi);
        if (compiler_module) FreeLibrary(compiler_module);
        return result;
    }

    RunDxgiPath(direct_dxgi, d3d11_module, compile, &result.direct);

    wchar_t executable[MAX_PATH] = {};
    const DWORD executable_length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (executable_length == 0 || executable_length >= MAX_PATH) {
        result.outcome = "setup-failed";
        result.error = "GetModuleFileNameW failed";
        FreeLibrary(d3d11_module);
        FreeLibrary(direct_dxgi);
        FreeLibrary(compiler_module);
        return result;
    }
    const std::filesystem::path proxy_source =
        std::filesystem::path(executable).parent_path() / L"vultra_dxgi_proxy.dll";
    StagedProxy staging;
    std::string staging_error;
    if (!staging.Stage(proxy_source, L"dxgi.dll", &staging_error)) {
        result.outcome = "setup-failed";
        result.error = staging_error;
        FreeLibrary(d3d11_module);
        FreeLibrary(direct_dxgi);
        FreeLibrary(compiler_module);
        return result;
    }
    result.proxy.loaded = staging.loaded();
    result.proxy.source_path = staging.source_path();
    result.proxy.module_path = staging.module_path();

    using GetStatsFn = void(WINAPI*)(ProxyInterceptStats*, uint32_t);
    using ResetStatsFn = void(WINAPI*)();
    const auto get_stats = reinterpret_cast<GetStatsFn>(
        GetProcAddress(staging.module(), "VultraProxyGetInterceptStats"));
    const auto reset_stats = reinterpret_cast<ResetStatsFn>(
        GetProcAddress(staging.module(), "VultraProxyResetInterceptStats"));
    result.stats_available = get_stats != nullptr && reset_stats != nullptr;
    if (reset_stats != nullptr) {
        reset_stats();
        result.stats_reset_ok = true;
    }

    RunDxgiPath(staging.module(), d3d11_module, compile, &result.proxy);
    if (get_stats != nullptr) {
        get_stats(&result.intercept, static_cast<uint32_t>(sizeof(ProxyInterceptStats)));
    }

    using RealPathFn = const wchar_t*(WINAPI*)();
    const auto real_path = reinterpret_cast<RealPathFn>(
        GetProcAddress(staging.module(), "VultraProxyGetRealDllPath"));
    if (real_path != nullptr) {
        const wchar_t* path = real_path();
        if (path != nullptr) result.proxy.real_dll_path = Narrow(path);
    }

    const FARPROC direct_entry = GetProcAddress(direct_dxgi, "CreateDXGIFactory2");
    const FARPROC proxy_entry = GetProcAddress(staging.module(), "CreateDXGIFactory2");
    result.entry_points_differ =
        direct_entry != nullptr && proxy_entry != nullptr && direct_entry != proxy_entry;
    result.proxy_forwarded_to_system32 =
        SamePath(result.proxy.real_dll_path, Narrow(system_dxgi));
    result.checksum_match = result.direct.checksum != 0 &&
                            result.direct.checksum == result.proxy.checksum;
    result.resized_checksum_match = result.direct.resized_checksum != 0 &&
                                    result.direct.resized_checksum == result.proxy.resized_checksum;

    const auto path_ok = [](const DxgiFactoryPathResult& path) {
        return path.device_created && path.factory_created && path.legacy_factory_created &&
               path.legacy_enum_adapters1 && path.legacy_is_current && path.swapchain_created &&
               path.pipeline_created && path.draw_issued && path.readback_ok &&
               path.pixels_match && path.resized_pixels_match && path.present_ok &&
               path.resize_ok && path.frames_presented == kTotalFrames &&
               path.last_present_count >= kTotalFrames;
    };
    result.match = path_ok(result.direct) && path_ok(result.proxy) &&
                   result.direct.feature_level == result.proxy.feature_level &&
                   result.direct.driver_type_requested == result.proxy.driver_type_requested &&
                   result.direct.create_factory_hresult == result.proxy.create_factory_hresult &&
                   result.direct.create_swapchain_hresult == result.proxy.create_swapchain_hresult;

    const auto& stats = result.intercept;
    result.stats_ok =
        result.stats_available && stats.version == kProxyInterceptStatsVersion &&
        stats.struct_size == static_cast<uint32_t>(sizeof(ProxyInterceptStats)) &&
        stats.swapchains_created == 1 && stats.present_calls == 0 &&
        stats.present_ok == 0 && stats.present_s_ok == 0 && stats.present_failed == 0 &&
        stats.present_occluded == 0 && stats.last_present_hresult == S_OK &&
        stats.present1_calls == kTotalFrames && stats.present1_ok == kTotalFrames &&
        stats.present1_failed == 0 && stats.present1_s_ok == kTotalFrames &&
        stats.present1_occluded == 0 && stats.resize_calls == 1 &&
        stats.last_present1_hresult == S_OK && stats.last_resize_hresult == S_OK &&
        stats.last_sync_interval == 0 && stats.last_present1_flags == 0 &&
        stats.last_present1_dirty_rects == 0 && stats.last_present1_scroll_rect == 0;

    std::string cleanup_error;
    const bool staging_cleanup = staging.Cleanup(&cleanup_error);
    const bool d3d11_cleanup = FreeLibrary(d3d11_module) != FALSE;
    const bool direct_cleanup = FreeLibrary(direct_dxgi) != FALSE;
    const bool compiler_cleanup = FreeLibrary(compiler_module) != FALSE;
    result.cleanup_ok = staging_cleanup && d3d11_cleanup && direct_cleanup && compiler_cleanup;
    if (!result.cleanup_ok) {
        result.cleanup_error = cleanup_error;
        if (!d3d11_cleanup) {
            if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
            result.cleanup_error += "FreeLibrary(d3d11) failed";
        }
        if (!direct_cleanup) {
            if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
            result.cleanup_error += "FreeLibrary(dxgi) failed";
        }
        if (!compiler_cleanup) {
            if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
            result.cleanup_error += "FreeLibrary(compiler) failed";
        }
    }

    result.success = result.match && result.checksum_match && result.resized_checksum_match &&
                     result.stats_ok && result.entry_points_differ &&
                     result.proxy_forwarded_to_system32 && result.cleanup_ok;
    result.outcome = result.success ? "dxgi-factory-intercepted" : "failed";
    if (!result.success) {
        if (!path_ok(result.direct)) {
            result.error = "direct path: " +
                           (result.direct.error.empty() ? "incomplete factory sequence"
                                                        : result.direct.error);
        } else if (!path_ok(result.proxy)) {
            result.error = "proxy path: " +
                           (result.proxy.error.empty() ? "incomplete factory sequence"
                                                       : result.proxy.error);
        } else if (!result.checksum_match || !result.resized_checksum_match) {
            result.error = "direct and proxy frame checksums differ";
        } else if (!result.match) {
            result.error = "direct and proxy factory results differ";
        } else if (!result.stats_ok) {
            result.error = result.stats_available
                               ? "proxy interception counters do not match the expected calls"
                               : "proxy does not export interception counters";
        } else if (!result.entry_points_differ) {
            result.error = "proxy export resolved to the same address as System32";
        } else if (!result.proxy_forwarded_to_system32) {
            result.error = "proxy did not forward to System32\\dxgi.dll";
        } else {
            result.error = "cleanup failed: " + result.cleanup_error;
        }
    }
    return result;
}

json::Value DxgiFactoryProbeToJson(const DxgiFactoryProbeResult& result, const std::string& build,
                                   const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_dxgi_factory");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("swapchain_source", "CreateSwapChainForHwnd");
    root.Set("frames_before_resize", kFramesBeforeResize);
    root.Set("frames_after_resize", kFramesAfterResize);
    root.Set("resize_width", kResizeWidth);
    root.Set("resize_height", kResizeHeight);
    root.Set("direct", DxgiPathToJson(result.direct));
    root.Set("proxy", DxgiPathToJson(result.proxy));
    root.Set("intercept", InterceptToJson(result.intercept));
    root.Set("stats_available", result.stats_available);
    root.Set("stats_reset_ok", result.stats_reset_ok);
    root.Set("stats_ok", result.stats_ok);
    root.Set("entry_points_differ", result.entry_points_differ);
    root.Set("proxy_forwarded_to_system32", result.proxy_forwarded_to_system32);
    root.Set("checksum_match", result.checksum_match);
    root.Set("resized_checksum_match", result.resized_checksum_match);
    root.Set("match", result.match);
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    root.Set("note",
             "Opt-in automated DXGI factory probe. A D3D11 device is created without a "
             "swapchain; an IDXGIFactory2 is obtained through System32 or the staged DXGI "
             "proxy; CreateSwapChainForHwnd creates the swapchain; the sample draws and "
             "presents three frames with Present1, resizes to 320x240, presents two more, and "
             "reads back the first and resized frames within one UNORM step. The proxy must "
             "report one wrapped swapchain, five Present1 calls and one ResizeBuffers call. "
             "A legacy CreateDXGIFactory is also checked through IDXGIFactory2 "
             "(EnumAdapters1/IsCurrent). No game process is involved.");
    return root;
}

json::Value SwapchainProbeToJson(const SwapchainProbeResult& result, const std::string& build,
                                 const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    const bool present1 = result.present_mode == "Present1";
    root.Set("tool", present1 ? "vultra_translation_present1" : "vultra_translation_swapchain");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("present_mode", result.present_mode);
    root.Set("frames_before_resize", kFramesBeforeResize);
    root.Set("frames_after_resize", kFramesAfterResize);
    root.Set("resize_width", kResizeWidth);
    root.Set("resize_height", kResizeHeight);
    root.Set("direct", PathToJson(result.direct));
    root.Set("proxy", PathToJson(result.proxy));
    root.Set("intercept", InterceptToJson(result.intercept));
    root.Set("stats_available", result.stats_available);
    root.Set("stats_reset_ok", result.stats_reset_ok);
    root.Set("stats_ok", result.stats_ok);
    root.Set("entry_points_differ", result.entry_points_differ);
    root.Set("proxy_forwarded_to_system32", result.proxy_forwarded_to_system32);
    root.Set("checksum_match", result.checksum_match);
    root.Set("resized_checksum_match", result.resized_checksum_match);
    root.Set("match", result.match);
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    root.Set("note",
             present1
                 ? "Opt-in automated Present1 probe. A window, D3D11 device and swapchain are "
                   "created through System32 or the staged proxy; the sample draws and presents "
                   "three frames with IDXGISwapChain1::Present1, resizes to 320x240 and presents "
                   "two more; the first and resized frames are read back within one UNORM step. "
                   "The proxy must report one wrapped swapchain, five Present1 calls and one "
                   "ResizeBuffers call. No game process is involved."
                 : "Opt-in automated swapchain probe. A window, D3D11 device and swapchain are "
                   "created through System32 or the staged proxy; the sample draws and presents "
                   "three frames, resizes to 320x240 and presents two more; the first and resized "
                   "frames are read back within one UNORM step. The proxy must report one wrapped "
                   "swapchain, five Present calls and one ResizeBuffers call. No game process is "
                   "involved.");
    return root;
}

} // namespace vultra::translate
