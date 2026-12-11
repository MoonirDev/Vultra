#include "vultra/translate/feature_probe.hpp"

#include "d3d_common.hpp"

#include <windows.h>

#include <d3d9.h>
#include <d3d11.h>
#include <d3d12.h>

#include <iterator>
#include <string>

namespace vultra::translate {
namespace {

using detail::FeatureLevelName;
using detail::HexHResult;
using detail::Narrow;
using detail::SystemDirectory;

constexpr unsigned kGlVendor = 0x1F00;
constexpr unsigned kGlRenderer = 0x1F01;
constexpr unsigned kGlVersion = 0x1F02;

HMODULE LoadSystemDll(const wchar_t* name, std::string* error) {
    const std::wstring directory = SystemDirectory();
    if (directory.empty()) {
        if (error != nullptr) *error = "GetSystemDirectoryW failed";
        return nullptr;
    }
    const std::wstring path = directory + L"\\" + name;
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module == nullptr && error != nullptr) {
        *error = "failed to load System32\\" + Narrow(name);
    }
    return module;
}

using CreateD3d11Fn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                       const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                       D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

void ProbeD3d11(D3d11FeatureInfo* result) {
    result->attempted = true;
    std::string load_error;
    HMODULE module = LoadSystemDll(L"d3d11.dll", &load_error);
    if (module == nullptr) {
        result->hresult = static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));
        result->error = load_error;
        return;
    }
    const auto create = reinterpret_cast<CreateD3d11Fn>(GetProcAddress(module, "D3D11CreateDevice"));
    if (create == nullptr) {
        result->hresult = static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        result->error = "D3D11CreateDevice not found";
        result->cleanup_ok = FreeLibrary(module) != FALSE;
        return;
    }

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_2,
        D3D_FEATURE_LEVEL_9_1,
    };
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = static_cast<D3D_FEATURE_LEVEL>(0);
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
                        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, &level,
                        &context);
    result->hardware_hresult = static_cast<int32_t>(hr);
    result->driver_type_requested = "hardware";
    if (FAILED(hr)) {
        result->warp_fallback = true;
        if (context != nullptr) {
            context->Release();
            context = nullptr;
        }
        if (device != nullptr) {
            device->Release();
            device = nullptr;
        }
        hr = create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels,
                    static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, &level,
                    &context);
        result->driver_type_requested = "warp";
    }
    result->hresult = static_cast<int32_t>(hr);
    result->device_created = SUCCEEDED(hr) && device != nullptr && context != nullptr;
    result->feature_level = result->device_created ? static_cast<int32_t>(level) : 0;
    if (!result->device_created) {
        result->error = "D3D11 device creation failed (" + HexHResult(result->hresult) + ")";
    }
    if (context != nullptr) context->Release();
    if (device != nullptr) device->Release();
    result->cleanup_ok = FreeLibrary(module) != FALSE;
}

using CreateD3d12Fn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);

void ProbeD3d12(D3d12FeatureInfo* result) {
    result->attempted = true;
    std::string load_error;
    HMODULE module = LoadSystemDll(L"d3d12.dll", &load_error);
    if (module == nullptr) {
        result->hresult = static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));
        result->error = load_error;
        return;
    }
    const auto create = reinterpret_cast<CreateD3d12Fn>(GetProcAddress(module, "D3D12CreateDevice"));
    if (create == nullptr) {
        result->hresult = static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        result->error = "D3D12CreateDevice not found";
        result->cleanup_ok = FreeLibrary(module) != FALSE;
        return;
    }

    ID3D12Device* device = nullptr;
    HRESULT hr = create(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                        reinterpret_cast<void**>(&device));
    result->hresult = static_cast<int32_t>(hr);
    result->device_created = SUCCEEDED(hr) && device != nullptr;
    if (!result->device_created) {
        result->error = "D3D12 device creation failed (" + HexHResult(result->hresult) + ")";
        if (device != nullptr) device->Release();
        result->cleanup_ok = FreeLibrary(module) != FALSE;
        return;
    }

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0,
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
    };
    D3D12_FEATURE_DATA_FEATURE_LEVELS data{};
    data.NumFeatureLevels = static_cast<UINT>(std::size(levels));
    data.pFeatureLevelsRequested = levels;
    const HRESULT support =
        device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &data, sizeof(data));
    result->feature_levels_reported = SUCCEEDED(support);
    if (result->feature_levels_reported) {
        result->max_feature_level = static_cast<int32_t>(data.MaxSupportedFeatureLevel);
    } else {
        result->error = "CheckFeatureSupport failed (" + HexHResult(static_cast<int32_t>(support)) +
                        ")";
    }
    device->Release();
    result->cleanup_ok = FreeLibrary(module) != FALSE;
}

const std::wstring& WindowClass() {
    static const std::wstring name = L"VultraFeatureProbe-" +
                                     std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64());
    return name;
}

using CreateD3d9Fn = IDirect3D9*(WINAPI*)(UINT);

std::string ShaderModelString(uint32_t version) {
    if (version == 0) return "none";
    return std::to_string((version >> 8) & 0xFF) + "." +
           std::to_string(version & 0xFF);
}

// First D3D9 increment: confirm the D3D9 runtime and a HAL adapter exist and
// report its device caps. It does not create a device, capture or translate.
void ProbeD3d9(D3d9FeatureInfo* result) {
    result->attempted = true;
    std::string load_error;
    HMODULE module = LoadSystemDll(L"d3d9.dll", &load_error);
    if (module == nullptr) {
        result->error = load_error.empty() ? "d3d9.dll could not be loaded"
                                           : load_error;
        return;
    }
    const auto create = reinterpret_cast<CreateD3d9Fn>(
        GetProcAddress(module, "Direct3DCreate9"));
    if (create == nullptr) {
        result->error = "Direct3DCreate9 not found";
        return;
    }
    IDirect3D9* d3d9 = create(D3D_SDK_VERSION);
    if (d3d9 == nullptr) {
        result->error = "Direct3DCreate9 failed";
        return;
    }
    result->runtime_available = true;
    D3DADAPTER_IDENTIFIER9 identifier{};
    D3DCAPS9 caps{};
    if (FAILED(d3d9->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &identifier)) ||
        FAILED(d3d9->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &caps))) {
        result->error = "D3D9 adapter identifier or device caps query failed";
        d3d9->Release();
        return;
    }
    result->caps_reported = true;
    result->vendor_id = identifier.VendorId;
    result->device_id = identifier.DeviceId;
    result->vertex_shader_version = caps.VertexShaderVersion;
    result->pixel_shader_version = caps.PixelShaderVersion;
    result->max_texture_width = caps.MaxTextureWidth;
    result->max_texture_height = caps.MaxTextureHeight;
    result->device_name = identifier.Description;

    // Create a real device and render one indexed-free triangle with a simple
    // shader pair, then read the 64x64 backbuffer back. This is the foundation
    // for a later D3D9 capture proxy.
    HWND window = GetDesktopWindow();
    D3DPRESENT_PARAMETERS present{};
    present.Windowed = TRUE;
    present.hDeviceWindow = window;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    present.BackBufferWidth = 64;
    present.BackBufferHeight = 64;
    present.BackBufferFormat = D3DFMT_A8R8G8B8;
    present.BackBufferCount = 1;
    IDirect3DDevice9* device = nullptr;
    HRESULT hr = d3d9->CreateDevice(
        D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
        D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &present,
        &device);
    if (FAILED(hr)) {
        hr = d3d9->CreateDevice(
            D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
            &present, &device);
    }
    if (FAILED(hr) || device == nullptr) {
        result->error = "D3D9 device creation failed";
        d3d9->Release();
        return;
    }
    result->device_created = true;

    HMODULE compiler = LoadSystemDll(L"d3dcompiler_47.dll", &load_error);
    using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*,
                                      ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
                                      ID3DBlob**, ID3DBlob**);
    const auto compile = compiler != nullptr
                             ? reinterpret_cast<CompileFn>(
                                   GetProcAddress(compiler, "D3DCompile"))
                             : nullptr;
    if (compile == nullptr) {
        result->error = "D3DCompile is not available";
        device->Release();
        d3d9->Release();
        return;
    }
    const char* vs_source =
        "struct VSOut { float4 pos : POSITION; float4 color : COLOR0; };\n"
        "VSOut main(float3 position : POSITION) {\n"
        "  VSOut output;\n"
        "  output.pos = float4(position, 1.0);\n"
        "  output.color = float4(0.1, 0.9, 0.2, 1.0);\n"
        "  return output;\n"
        "}\n";
    const char* ps_source =
        "float4 main(float4 color : COLOR0) : COLOR { return color; }\n";
    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    const bool compiled =
        SUCCEEDED(compile(vs_source, std::strlen(vs_source), "d3d9.hlsl", nullptr,
                          nullptr, "main", "vs_2_0", 0, 0, &vs_blob, nullptr)) &&
        SUCCEEDED(compile(ps_source, std::strlen(ps_source), "d3d9.hlsl", nullptr,
                          nullptr, "main", "ps_2_0", 0, 0, &ps_blob, nullptr));
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    if (compiled &&
        SUCCEEDED(device->CreateVertexShader(
            static_cast<const DWORD*>(vs_blob->GetBufferPointer()), &vs)) &&
        SUCCEEDED(device->CreatePixelShader(
            static_cast<const DWORD*>(ps_blob->GetBufferPointer()), &ps))) {
        result->shaders_created = true;
    }
    if (vs_blob != nullptr) vs_blob->Release();
    if (ps_blob != nullptr) ps_blob->Release();

    D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9* declaration = nullptr;
    IDirect3DVertexBuffer9* vertex_buffer = nullptr;
    const float vertices[3][3] = {{-0.5f, -0.5f, 0.0f},
                                 {0.0f, 0.5f, 0.0f},
                                 {0.5f, -0.5f, 0.0f}};
    bool resources =
        SUCCEEDED(device->CreateVertexDeclaration(elements, &declaration)) &&
        SUCCEEDED(device->CreateVertexBuffer(
            sizeof(vertices), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED,
            &vertex_buffer, nullptr));
    if (resources) {
        void* locked = nullptr;
        resources = SUCCEEDED(vertex_buffer->Lock(0, sizeof(vertices), &locked, 0));
        if (resources) {
            std::memcpy(locked, vertices, sizeof(vertices));
            vertex_buffer->Unlock();
        }
    }
    if (resources && result->shaders_created) {
        device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 0), 1.0f, 0);
        device->BeginScene();
        device->SetVertexDeclaration(declaration);
        device->SetStreamSource(0, vertex_buffer, 0, sizeof(float) * 3);
        device->SetVertexShader(vs);
        device->SetPixelShader(ps);
        result->draw_ok = SUCCEEDED(device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1));
        device->EndScene();
    }

    IDirect3DSurface9* backbuffer = nullptr;
    IDirect3DSurface9* system_surface = nullptr;
    if (result->draw_ok && SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) &&
        backbuffer != nullptr &&
        SUCCEEDED(device->CreateOffscreenPlainSurface(64, 64, D3DFMT_A8R8G8B8,
                                                      D3DPOOL_SYSTEMMEM,
                                                      &system_surface, nullptr)) &&
        system_surface != nullptr &&
        SUCCEEDED(device->GetRenderTargetData(backbuffer, system_surface))) {
        D3DLOCKED_RECT locked{};
        if (SUCCEEDED(system_surface->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
            uint64_t hash = 0xcbf29ce484222325ull;
            const auto* rows = static_cast<const uint8_t*>(locked.pBits);
            for (uint32_t y = 0; y < 64; ++y) {
                const uint8_t* row = rows + static_cast<size_t>(y) * locked.Pitch;
                for (uint32_t x = 0; x < 64 * 4; ++x) {
                    hash ^= row[x];
                    hash *= 0x100000001b3ull;
                }
            }
            const uint32_t* center =
                reinterpret_cast<const uint32_t*>(rows + 32 * locked.Pitch) + 32;
            result->center_pixel = *center;
            result->rendered_checksum = hash;
            result->readback_ok = true;
            system_surface->UnlockRect();
        }
    }
    if (system_surface != nullptr) system_surface->Release();
    if (backbuffer != nullptr) backbuffer->Release();
    if (declaration != nullptr) declaration->Release();
    if (vertex_buffer != nullptr) vertex_buffer->Release();
    if (vs != nullptr) vs->Release();
    if (ps != nullptr) ps->Release();
    device->Release();
    d3d9->Release();
}

void ProbeOpenGl(OpenGlFeatureInfo* result) {
    result->attempted = true;
    std::string load_error;
    HMODULE module = LoadSystemDll(L"opengl32.dll", &load_error);
    if (module == nullptr) {
        result->error = load_error;
        return;
    }

    using WglCreateContextFn = HGLRC(WINAPI*)(HDC);
    using WglMakeCurrentFn = BOOL(WINAPI*)(HDC, HGLRC);
    using WglDeleteContextFn = BOOL(WINAPI*)(HGLRC);
    using GlGetStringFn = const unsigned char*(WINAPI*)(unsigned int);
    const auto wgl_create =
        reinterpret_cast<WglCreateContextFn>(GetProcAddress(module, "wglCreateContext"));
    const auto wgl_make_current =
        reinterpret_cast<WglMakeCurrentFn>(GetProcAddress(module, "wglMakeCurrent"));
    const auto wgl_delete =
        reinterpret_cast<WglDeleteContextFn>(GetProcAddress(module, "wglDeleteContext"));
    const auto gl_get_string =
        reinterpret_cast<GlGetStringFn>(GetProcAddress(module, "glGetString"));
    if (wgl_create == nullptr || wgl_make_current == nullptr || wgl_delete == nullptr ||
        gl_get_string == nullptr) {
        result->error = "required OpenGL entry points were not found";
        result->cleanup_ok = FreeLibrary(module) != FALSE;
        return;
    }

    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = WindowClass().c_str();
    if (RegisterClassW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        result->error = "RegisterClassW failed";
        result->cleanup_ok = FreeLibrary(module) != FALSE;
        return;
    }

    HWND window = CreateWindowExW(0, WindowClass().c_str(), L"Vultra feature probe",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 64, 64,
                                  nullptr, nullptr, window_class.hInstance, nullptr);
    if (window == nullptr) {
        result->error = "CreateWindowExW failed";
        const bool class_unregistered =
            UnregisterClassW(WindowClass().c_str(), GetModuleHandleW(nullptr)) != 0;
        const bool module_freed = FreeLibrary(module) != FALSE;
        result->cleanup_ok = class_unregistered && module_freed;
        return;
    }

    HDC dc = GetDC(window);
    if (dc == nullptr) {
        result->error = "GetDC failed";
        const bool window_destroyed = DestroyWindow(window) != FALSE;
        const bool class_unregistered =
            UnregisterClassW(WindowClass().c_str(), GetModuleHandleW(nullptr)) != 0;
        const bool module_freed = FreeLibrary(module) != FALSE;
        result->cleanup_ok = window_destroyed && class_unregistered && module_freed;
        return;
    }
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;
    const int format = ChoosePixelFormat(dc, &pfd);
    HGLRC context = nullptr;
    bool made_current = false;
    if (format == 0 || !SetPixelFormat(dc, format, &pfd)) {
        result->error = "pixel format selection failed";
    } else {
        context = wgl_create(dc);
        if (context == nullptr) {
            result->error = "wglCreateContext failed";
        } else if (!wgl_make_current(dc, context)) {
            result->error = "wglMakeCurrent failed";
        } else {
            made_current = true;
            const auto* version = gl_get_string(kGlVersion);
            const auto* renderer = gl_get_string(kGlRenderer);
            const auto* vendor = gl_get_string(kGlVendor);
            if (version != nullptr) result->version = reinterpret_cast<const char*>(version);
            if (renderer != nullptr) result->renderer = reinterpret_cast<const char*>(renderer);
            if (vendor != nullptr) result->vendor = reinterpret_cast<const char*>(vendor);
            result->context_created = !result->version.empty();
            if (!result->context_created) result->error = "glGetString(GL_VERSION) returned null";
        }
    }
    const bool unbound = !made_current || wgl_make_current(nullptr, nullptr) != FALSE;
    const bool deleted = context == nullptr || wgl_delete(context) != FALSE;
    if (!deleted) {
        if (!result->error.empty()) result->error += "; ";
        result->error += "wglDeleteContext failed";
    }
    const bool dc_released = ReleaseDC(window, dc) != 0;
    const bool window_destroyed = DestroyWindow(window) != FALSE;
    const bool class_unregistered =
        UnregisterClassW(WindowClass().c_str(), GetModuleHandleW(nullptr)) != 0;
    const bool module_freed = FreeLibrary(module) != FALSE;
    result->cleanup_ok =
        unbound && deleted && dc_released && window_destroyed && class_unregistered && module_freed;
    if (!result->cleanup_ok) {
        if (!result->error.empty()) result->error += "; ";
        result->error += "OpenGL cleanup failed";
    }
}

json::Value D3d11ToJson(const D3d11FeatureInfo& info) {
    json::Value value = json::Value::Object{};
    value.Set("attempted", info.attempted);
    value.Set("device_created", info.device_created);
    value.Set("hresult", info.hresult);
    value.Set("hresult_hex", HexHResult(info.hresult));
    value.Set("hardware_hresult", info.hardware_hresult);
    value.Set("hardware_hresult_hex", HexHResult(info.hardware_hresult));
    value.Set("warp_fallback", info.warp_fallback);
    value.Set("feature_level", info.feature_level);
    value.Set("feature_level_name", FeatureLevelName(info.feature_level));
    value.Set("driver_type_requested", info.driver_type_requested);
    value.Set("cleanup_ok", info.cleanup_ok);
    value.Set("error", info.error);
    return value;
}

json::Value D3d12ToJson(const D3d12FeatureInfo& info) {
    json::Value value = json::Value::Object{};
    value.Set("attempted", info.attempted);
    value.Set("device_created", info.device_created);
    value.Set("feature_levels_reported", info.feature_levels_reported);
    value.Set("hresult", info.hresult);
    value.Set("hresult_hex", HexHResult(info.hresult));
    value.Set("max_feature_level", info.max_feature_level);
    value.Set("max_feature_level_name", FeatureLevelName(info.max_feature_level));
    value.Set("cleanup_ok", info.cleanup_ok);
    value.Set("error", info.error);
    return value;
}

json::Value OpenGlToJson(const OpenGlFeatureInfo& info) {
    json::Value value = json::Value::Object{};
    value.Set("attempted", info.attempted);
    value.Set("context_created", info.context_created);
    value.Set("version", info.version);
    value.Set("renderer", info.renderer);
    value.Set("vendor", info.vendor);
    value.Set("cleanup_ok", info.cleanup_ok);
    value.Set("error", info.error);
    return value;
}

json::Value D3d9ToJson(const D3d9FeatureInfo& info) {
    json::Value value = json::Value::Object{};
    value.Set("attempted", info.attempted);
    value.Set("runtime_available", info.runtime_available);
    value.Set("caps_reported", info.caps_reported);
    value.Set("vendor_id", info.vendor_id);
    value.Set("device_id", info.device_id);
    value.Set("device_name", info.device_name);
    value.Set("vertex_shader_version", info.vertex_shader_version);
    value.Set("pixel_shader_version", info.pixel_shader_version);
    value.Set("vertex_shader_model", ShaderModelString(info.vertex_shader_version));
    value.Set("pixel_shader_model", ShaderModelString(info.pixel_shader_version));
    value.Set("max_texture_width", info.max_texture_width);
    value.Set("max_texture_height", info.max_texture_height);
    value.Set("device_created", info.device_created);
    value.Set("shaders_created", info.shaders_created);
    value.Set("draw_ok", info.draw_ok);
    value.Set("readback_ok", info.readback_ok);
    value.Set("rendered_checksum", json::HexU64(info.rendered_checksum));
    value.Set("center_pixel", info.center_pixel);
    value.Set("error", info.error);
    return value;
}

} // namespace

FeatureProbeResult RunFeatureProbe() {
    FeatureProbeResult result;
    result.outcome = "feature-levels-probe";

    ProbeD3d11(&result.d3d11);
    ProbeD3d12(&result.d3d12);
    // D3D9 is informational for now: it is reported but not part of success.
    ProbeD3d9(&result.d3d9);
    ProbeOpenGl(&result.opengl);

    result.all_created = result.d3d11.device_created && result.d3d12.device_created &&
                         result.d3d12.feature_levels_reported && result.opengl.context_created;
    result.cleanup_ok = result.d3d11.cleanup_ok && result.d3d12.cleanup_ok &&
                        result.opengl.cleanup_ok;
    result.cleanup_error.clear();
    if (!result.d3d11.cleanup_ok) result.cleanup_error = "D3D11 module release failed";
    if (!result.d3d12.cleanup_ok) {
        if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
        result.cleanup_error += "D3D12 module release failed";
    }
    if (!result.opengl.cleanup_ok) {
        if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
        result.cleanup_error += "OpenGL cleanup failed";
    }
    result.success = result.all_created && result.cleanup_ok;
    result.outcome = result.success ? "feature-levels-probed" : "failed";
    if (!result.success) {
        if (!result.d3d11.error.empty()) {
            result.error = "D3D11: " + result.d3d11.error;
        }
        if (!result.d3d12.error.empty()) {
            if (!result.error.empty()) result.error += "; ";
            result.error += "D3D12: " + result.d3d12.error;
        }
        if (!result.opengl.error.empty()) {
            if (!result.error.empty()) result.error += "; ";
            result.error += "OpenGL: " + result.opengl.error;
        }
        if (!result.cleanup_error.empty()) {
            if (!result.error.empty()) result.error += "; ";
            result.error += "cleanup: " + result.cleanup_error;
        }
    }
    return result;
}

json::Value FeatureProbeToJson(const FeatureProbeResult& result, const std::string& build,
                               const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_features");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("all_created", result.all_created);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Opt-in feature-level probe. Deliberately creates a D3D11 device, a D3D12 device "
             "and an OpenGL context, reports actual feature levels/version, and releases them. "
             "No rendering, swapchain, hooking, injection or game process is involved.");
    root.Set("d3d11", D3d11ToJson(result.d3d11));
    root.Set("d3d12", D3d12ToJson(result.d3d12));
    root.Set("d3d9", D3d9ToJson(result.d3d9));
    root.Set("opengl", OpenGlToJson(result.opengl));
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    return root;
}

} // namespace vultra::translate
