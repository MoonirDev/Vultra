#include "vultra/translate/sample_probe.hpp"

#include "d3d_common.hpp"
#include "proxy_staging.hpp"

#include "vultra/core/checksum.hpp"

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>

#include <cstring>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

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
constexpr uint8_t kExpectedBgra[4] = {191, 128, 64, 255};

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
    return L"VultraSampleProbe-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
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

HWND CreateSampleWindow(std::wstring* class_name, std::string* error) {
    constexpr DWORD kStyle = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;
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
    RECT rect{0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
    AdjustWindowRect(&rect, kStyle, FALSE);
    HWND window = CreateWindowExW(0, class_name->c_str(), L"Vultra shader sample", kStyle,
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
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return window;
}

HRESULT CompileShader(const D3DCompileFn compile, const char* entry, const char* target,
                      ID3DBlob** blob, std::string* error) {
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kHlsl, std::strlen(kHlsl), "vultra_sample.hlsl", nullptr, nullptr,
                               entry, target,
                               D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                               blob, &errors);
    if (FAILED(hr) && errors != nullptr && error != nullptr) {
        error->assign(static_cast<const char*>(errors->GetBufferPointer()),
                      errors->GetBufferSize());
    }
    if (errors != nullptr) errors->Release();
    return hr;
}

void ReleasePathObjects(ID3D11DeviceContext* context, IDXGISwapChain* swapchain,
                        ID3D11Device* device) {
    if (context != nullptr) context->Release();
    if (swapchain != nullptr) swapchain->Release();
    if (device != nullptr) device->Release();
}

void ProbePath(HMODULE module, const D3DCompileFn compile, SamplePathResult* result) {
    result->attempted = true;
    result->loaded = module != nullptr;
    result->module_path = ModulePath(module);
    result->format = "BGRA8_UNORM";
    result->width = kWidth;
    result->height = kHeight;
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
    HWND window = CreateSampleWindow(&class_name, &window_error);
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

    // The sample compiles Shader Model 5.0, so require feature level 11_0+.
    // Older hardware falls back to WARP, which reports the mismatch.
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    IDXGISwapChain* swapchain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_10_0;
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
    ID3D11Texture2D* staging = nullptr;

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

    struct Vertex {
        float position[3];
    };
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
    buffer_desc.CPUAccessFlags = 0;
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
    if (SUCCEEDED(hr)) {
        hr = swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer));
    }
    if (SUCCEEDED(hr)) {
        hr = device->CreateRenderTargetView(backbuffer, nullptr, &rtv);
    }
    result->pipeline_created = SUCCEEDED(hr) && vs && ps && input_layout && vertex_buffer &&
                               constant_buffer && rasterizer && rtv;
    if (!result->pipeline_created) {
        result->error = "pipeline creation failed (" + HexHResult(static_cast<int32_t>(hr)) + ")";
    } else {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(rtv, clear);
        D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kWidth),
                                static_cast<float>(kHeight), 0.0f, 1.0f};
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
        result->draw_issued = true;

        D3D11_TEXTURE2D_DESC texture_desc{};
        backbuffer->GetDesc(&texture_desc);
        texture_desc.Usage = D3D11_USAGE_STAGING;
        texture_desc.BindFlags = 0;
        texture_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        texture_desc.MiscFlags = 0;
        hr = device->CreateTexture2D(&texture_desc, nullptr, &staging);
        if (SUCCEEDED(hr)) {
            context->CopyResource(staging, backbuffer);
            context->Flush();
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
            result->map_hresult = static_cast<int32_t>(hr);
            if (SUCCEEDED(hr)) {
                if (mapped.pData != nullptr) {
                    result->readback_ok = true;
                    bool match = true;
                    uint64_t hash = 14695981039346656037ull;
                    for (uint32_t y = 0; y < kHeight; ++y) {
                        const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                          static_cast<size_t>(y) * mapped.RowPitch;
                        hash = vultra::checksum::Fnv1a64(row, static_cast<size_t>(kWidth) * 4,
                                                         hash);
                        for (uint32_t x = 0; x < kWidth; ++x) {
                            const uint8_t* pixel = row + static_cast<size_t>(x) * 4;
                            for (size_t channel = 0; channel < 4; ++channel) {
                                const int difference =
                                    static_cast<int>(pixel[channel]) - kExpectedBgra[channel];
                                const uint32_t magnitude = static_cast<uint32_t>(
                                    difference < 0 ? -difference : difference);
                                if (magnitude > result->max_delta) {
                                    result->max_delta = magnitude;
                                }
                                if (magnitude > 1) match = false;
                            }
                        }
                    }
                    result->checksum = hash;
                    result->pixels_match = match;
                }
                context->Unmap(staging, 0);
            }
        }
        if (!result->readback_ok) {
            result->error = "backbuffer readback failed";
        } else if (!result->pixels_match) {
            result->error = "sample pixels do not match the expected constant color";
        }

        const HRESULT present = swapchain->Present(0, 0);
        result->present_hresult = static_cast<int32_t>(present);
        result->present_occluded = present == DXGI_STATUS_OCCLUDED;
        // DXGI_STATUS_OCCLUDED is a success code but does not mean the frame
        // was displayed, so the "presented once" claim requires S_OK.
        result->present_ok = present == S_OK;
        if (!result->present_ok) {
            result->error = result->present_occluded
                                ? "Present returned DXGI_STATUS_OCCLUDED (frame not displayed)"
                                : "Present failed (" + HexHResult(result->present_hresult) + ")";
        }
    }

    if (staging) staging->Release();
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
    ReleasePathObjects(context, swapchain, device);
}

json::Value PathToJson(const SamplePathResult& path) {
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
    value.Set("map_hresult", path.map_hresult);
    value.Set("map_hresult_hex", HexHResult(path.map_hresult));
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
    value.Set("present_ok", path.present_ok);
    value.Set("present_occluded", path.present_occluded);
    value.Set("driver_type_requested", path.driver_type_requested);
    value.Set("feature_level", path.feature_level);
    value.Set("feature_level_name", FeatureLevelName(path.feature_level));
    value.Set("width", path.width);
    value.Set("height", path.height);
    value.Set("max_delta", path.max_delta);
    value.Set("format", path.format);
    value.Set("checksum", json::HexU64(path.checksum));
    value.Set("vs_error", path.vs_error);
    value.Set("ps_error", path.ps_error);
    value.Set("error", path.error);
    return value;
}

} // namespace

SampleProbeResult RunSampleProbe() {
    SampleProbeResult result;
    result.outcome = "sample-probe";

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

    ProbePath(direct_module, compile, &result.direct);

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

    using RealPathFn = const wchar_t*(WINAPI*)();
    const auto real_path = reinterpret_cast<RealPathFn>(
        GetProcAddress(staging.module(), "VultraProxyGetRealDllPath"));
    ProbePath(staging.module(), compile, &result.proxy);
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
    const auto path_ok = [](const SamplePathResult& path) {
        return path.vs_compiled && path.ps_compiled && path.pipeline_created && path.draw_issued &&
               path.readback_ok && path.pixels_match && path.present_ok;
    };
    result.match = path_ok(result.direct) && path_ok(result.proxy) &&
                   result.direct.feature_level == result.proxy.feature_level &&
                   result.direct.create_hresult == result.proxy.create_hresult &&
                   result.direct.driver_type_requested == result.proxy.driver_type_requested;
    result.success = result.match && result.checksum_match && result.entry_points_differ &&
                     result.proxy_forwarded_to_system32;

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
    result.success = result.success && result.cleanup_ok;
    result.outcome = result.success ? "sample-passthrough-validated" : "failed";
    if (!result.success) {
        if (!path_ok(result.direct)) {
            result.error = "direct path: " +
                           (result.direct.error.empty() ? "incomplete sample" : result.direct.error);
        } else if (!path_ok(result.proxy)) {
            result.error = "proxy path: " +
                           (result.proxy.error.empty() ? "incomplete sample" : result.proxy.error);
        } else if (!result.checksum_match) {
            result.error = "direct and proxy sample checksums differ";
        } else if (result.direct.driver_type_requested != result.proxy.driver_type_requested) {
            result.error = "direct and proxy driver types differ (" +
                           result.direct.driver_type_requested + " vs " +
                           result.proxy.driver_type_requested + ")";
        } else if (!result.match) {
            result.error = "direct and proxy sample results differ";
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

json::Value SampleProbeToJson(const SampleProbeResult& result, const std::string& build,
                              const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_sample");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Opt-in shader-driven pass-through sample. HLSL is compiled at runtime, a "
             "vertex/pixel pipeline draws a fullscreen triangle through System32 or the staged "
             "proxy, the backbuffer is read back and verified, and one frame is presented. No "
             "game process is involved.");
    root.Set("direct", PathToJson(result.direct));
    root.Set("proxy", PathToJson(result.proxy));
    root.Set("entry_points_differ", result.entry_points_differ);
    root.Set("proxy_forwarded_to_system32", result.proxy_forwarded_to_system32);
    root.Set("checksum_match", result.checksum_match);
    root.Set("match", result.match);
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    root.Set("expected_bgra", "191,128,64,255");
    root.Set("tolerance", 1u);
    return root;
}

} // namespace vultra::translate
