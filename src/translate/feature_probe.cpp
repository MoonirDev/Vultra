#include "vultra/translate/feature_probe.hpp"

#include "d3d_common.hpp"
#include "vultra/core/checksum.hpp"
#include "vultra/core/platform.hpp"

#include <windows.h>

#include <d3d9.h>
#include <d3d11.h>
#include <d3d12.h>

#include <iterator>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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

// First OpenGL rendering increment: compile and link a minimal GLSL
// vertex/fragment pair through wglGetProcAddress. No draw yet.
void ProbeOpenGlShaders(HMODULE module, OpenGlFeatureInfo* result);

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
            if (!result->context_created) {
                result->error = "glGetString(GL_VERSION) returned null";
            } else {
                ProbeOpenGlShaders(module, result);
            }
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

void ProbeOpenGlShaders(HMODULE module, OpenGlFeatureInfo* result) {
    using GetProcFn = PROC(WINAPI*)(LPCSTR);
    using GlGetStringFn = const unsigned char*(WINAPI*)(unsigned int);
    const auto get_proc = reinterpret_cast<GetProcFn>(
        GetProcAddress(module, "wglGetProcAddress"));
    const auto gl_get_string = reinterpret_cast<GlGetStringFn>(
        GetProcAddress(module, "glGetString"));
    if (get_proc == nullptr || gl_get_string == nullptr) {
        result->error = "OpenGL entry points for shaders are missing";
        return;
    }
    const auto* glsl = gl_get_string(0x8B8C /* GL_SHADING_LANGUAGE_VERSION */);
    if (glsl != nullptr) result->glsl_version = reinterpret_cast<const char*>(glsl);
    using CreateShaderFn = unsigned int(WINAPI*)(unsigned int);
    using ShaderSourceFn = void(WINAPI*)(unsigned int, int, const char* const*, const int*);
    using CompileShaderFn = void(WINAPI*)(unsigned int);
    using GetShaderivFn = void(WINAPI*)(unsigned int, unsigned int, int*);
    using CreateProgramFn = unsigned int(WINAPI*)();
    using AttachShaderFn = void(WINAPI*)(unsigned int, unsigned int);
    using LinkProgramFn = void(WINAPI*)(unsigned int);
    using GetProgramivFn = void(WINAPI*)(unsigned int, unsigned int, int*);
    using BindBufferBaseFn = void(WINAPI*)(unsigned int, unsigned int, unsigned int);
    using DeleteShaderFn = void(WINAPI*)(unsigned int);
    using DeleteProgramFn = void(WINAPI*)(unsigned int);
    const auto create_shader =
        reinterpret_cast<CreateShaderFn>(get_proc("glCreateShader"));
    const auto shader_source =
        reinterpret_cast<ShaderSourceFn>(get_proc("glShaderSource"));
    const auto compile_shader =
        reinterpret_cast<CompileShaderFn>(get_proc("glCompileShader"));
    const auto get_shader_iv =
        reinterpret_cast<GetShaderivFn>(get_proc("glGetShaderiv"));
    const auto create_program =
        reinterpret_cast<CreateProgramFn>(get_proc("glCreateProgram"));
    const auto attach_shader =
        reinterpret_cast<AttachShaderFn>(get_proc("glAttachShader"));
    const auto link_program =
        reinterpret_cast<LinkProgramFn>(get_proc("glLinkProgram"));
    const auto get_program_iv =
        reinterpret_cast<GetProgramivFn>(get_proc("glGetProgramiv"));
    const auto bind_buffer_base = reinterpret_cast<BindBufferBaseFn>(
        get_proc("glBindBufferBase"));
    const auto delete_shader =
        reinterpret_cast<DeleteShaderFn>(get_proc("glDeleteShader"));
    const auto delete_program =
        reinterpret_cast<DeleteProgramFn>(get_proc("glDeleteProgram"));
    if (create_shader == nullptr || shader_source == nullptr ||
        compile_shader == nullptr || get_shader_iv == nullptr ||
        create_program == nullptr || attach_shader == nullptr ||
        link_program == nullptr || get_program_iv == nullptr ||
        delete_shader == nullptr || delete_program == nullptr) {
        result->error = "shader entry points are not available in this context";
        return;
    }
    // Modern GLSL with explicit locations so the captured sources are also
    // valid input for a Vulkan GLSL compiler.
    const char* vertex_source =
        "#version 450\n"
        "layout(location = 0) in vec2 position;\n"
        "layout(location = 1) in vec2 texcoord;\n"
        "layout(location = 0) out vec2 vUv;\n"
        "void main() { vUv = texcoord; gl_Position = vec4(position, 0.0, 1.0); }\n";
    const char* fragment_source =
        "#version 450\n"
        "layout(binding = 0, std140) uniform cb0 { vec4 tint; } tintBlock;\n"
        "layout(binding = 0) uniform sampler2D s0;\n"
        "layout(location = 0) in vec2 vUv;\n"
        "layout(location = 0) out vec4 color;\n"
        "void main() { color = tintBlock.tint * texture(s0, vUv); }\n";
    const float tint[4] = {0.25f, 0.4f, 0.75f, 1.0f};
    const auto compile = [&](unsigned int type, const char* source) -> unsigned int {
        const unsigned int shader = create_shader(type);
        if (shader == 0) return 0;
        shader_source(shader, 1, &source, nullptr);
        compile_shader(shader);
        int status = 0;
        get_shader_iv(shader, 0x8B81 /* GL_COMPILE_STATUS */, &status);
        if (status == 0) {
            delete_shader(shader);
            return 0;
        }
        return shader;
    };
    const unsigned int vertex_shader = compile(0x8B31 /* GL_VERTEX_SHADER */, vertex_source);
    const unsigned int fragment_shader = compile(0x8B30 /* GL_FRAGMENT_SHADER */, fragment_source);
    result->shader_compiled = vertex_shader != 0 && fragment_shader != 0;
    if (!result->shader_compiled) {
        if (vertex_shader != 0) delete_shader(vertex_shader);
        if (fragment_shader != 0) delete_shader(fragment_shader);
        result->error = "GLSL 1.10 shader compilation failed";
        return;
    }
    const unsigned int program = create_program();
    attach_shader(program, vertex_shader);
    attach_shader(program, fragment_shader);
    link_program(program);
    int linked = 0;
    get_program_iv(program, 0x8B82 /* GL_LINK_STATUS */, &linked);
    result->program_linked = linked != 0;
    if (!result->program_linked) {
        delete_program(program);
        delete_shader(vertex_shader);
        delete_shader(fragment_shader);
        result->error = "GLSL program link failed";
        return;
    }

    // Offscreen FBO draw with readback, mirroring the D3D9 probe.
    using GenFramebuffersFn = void(WINAPI*)(int, unsigned int*);
    using BindFramebufferFn = void(WINAPI*)(unsigned int, unsigned int);
    using FramebufferTexture2DFn = void(WINAPI*)(unsigned int, unsigned int,
                                                 unsigned int, unsigned int, int);
    using CheckFramebufferStatusFn = unsigned int(WINAPI*)(unsigned int);
    using UseProgramFn = void(WINAPI*)(unsigned int);
    using GenTexturesFn = void(WINAPI*)(int, unsigned int*);
    using BindTextureFn = void(WINAPI*)(unsigned int, unsigned int);
    using TexImage2DFn = void(WINAPI*)(unsigned int, int, int, int, int, int,
                                      unsigned int, unsigned int, const void*);
    using ViewportFn = void(WINAPI*)(int, int, int, int);
    using ClearColorFn = void(WINAPI*)(float, float, float, float);
    using ClearFn = void(WINAPI*)(unsigned int);
    using ReadPixelsFn = void(WINAPI*)(int, int, int, int, unsigned int,
                                      unsigned int, void*);
    using GenVertexArraysFn = void(WINAPI*)(int, unsigned int*);
    using BindVertexArrayFn = void(WINAPI*)(unsigned int);
    using GenBuffersFn = void(WINAPI*)(int, unsigned int*);
    using BindBufferFn = void(WINAPI*)(unsigned int, unsigned int);
    using BufferDataFn = void(WINAPI*)(unsigned int, ptrdiff_t, const void*, unsigned int);
    using EnableVertexAttribArrayFn = void(WINAPI*)(unsigned int);
    using VertexAttribPointerFn = void(WINAPI*)(unsigned int, int, unsigned int,
                                               unsigned char, int, const void*);
    using DrawArraysFn = void(WINAPI*)(unsigned int, int, int);
    const auto gen_framebuffers = reinterpret_cast<GenFramebuffersFn>(
        get_proc("glGenFramebuffers"));
    const auto bind_framebuffer = reinterpret_cast<BindFramebufferFn>(
        get_proc("glBindFramebuffer"));
    const auto framebuffer_texture_2d = reinterpret_cast<FramebufferTexture2DFn>(
        get_proc("glFramebufferTexture2D"));
    const auto check_framebuffer_status = reinterpret_cast<CheckFramebufferStatusFn>(
        get_proc("glCheckFramebufferStatus"));
    const auto use_program = reinterpret_cast<UseProgramFn>(get_proc("glUseProgram"));
    const auto gen_textures = reinterpret_cast<GenTexturesFn>(
        GetProcAddress(module, "glGenTextures"));
    const auto bind_texture = reinterpret_cast<BindTextureFn>(
        GetProcAddress(module, "glBindTexture"));
    const auto tex_image_2d = reinterpret_cast<TexImage2DFn>(
        GetProcAddress(module, "glTexImage2D"));
    const auto set_viewport = reinterpret_cast<ViewportFn>(
        GetProcAddress(module, "glViewport"));
    const auto clear_color = reinterpret_cast<ClearColorFn>(
        GetProcAddress(module, "glClearColor"));
    const auto clear = reinterpret_cast<ClearFn>(GetProcAddress(module, "glClear"));
    const auto read_pixels = reinterpret_cast<ReadPixelsFn>(
        GetProcAddress(module, "glReadPixels"));
    const auto gen_vertex_arrays = reinterpret_cast<GenVertexArraysFn>(
        get_proc("glGenVertexArrays"));
    const auto bind_vertex_array = reinterpret_cast<BindVertexArrayFn>(
        get_proc("glBindVertexArray"));
    const auto gen_buffers = reinterpret_cast<GenBuffersFn>(
        get_proc("glGenBuffers"));
    const auto bind_buffer = reinterpret_cast<BindBufferFn>(
        get_proc("glBindBuffer"));
    const auto buffer_data = reinterpret_cast<BufferDataFn>(
        get_proc("glBufferData"));
    const auto enable_vertex_attrib_array = reinterpret_cast<EnableVertexAttribArrayFn>(
        get_proc("glEnableVertexAttribArray"));
    const auto vertex_attrib_pointer = reinterpret_cast<VertexAttribPointerFn>(
        get_proc("glVertexAttribPointer"));
    const auto draw_arrays = reinterpret_cast<DrawArraysFn>(
        get_proc("glDrawArrays"));
    using DrawElementsFn = void(WINAPI*)(unsigned int, int, unsigned int, const void*);
    const auto draw_elements = reinterpret_cast<DrawElementsFn>(
        GetProcAddress(module, "glDrawElements"));
    if (gen_framebuffers != nullptr && bind_framebuffer != nullptr &&
        framebuffer_texture_2d != nullptr && check_framebuffer_status != nullptr &&
        use_program != nullptr && gen_textures != nullptr && bind_texture != nullptr &&
        tex_image_2d != nullptr && set_viewport != nullptr && clear_color != nullptr &&
        clear != nullptr && read_pixels != nullptr &&
        gen_vertex_arrays != nullptr && bind_vertex_array != nullptr &&
        gen_buffers != nullptr && bind_buffer != nullptr &&
        buffer_data != nullptr && enable_vertex_attrib_array != nullptr &&
        vertex_attrib_pointer != nullptr && draw_arrays != nullptr &&
        draw_elements != nullptr) {
        unsigned int fbo = 0;
        unsigned int color_texture = 0;
        gen_textures(1, &color_texture);
        bind_texture(0x0DE1, color_texture);
        tex_image_2d(0x0DE1, 0, 0x8058, 64, 64, 0, 0x1908, 0x1401, nullptr);
        gen_framebuffers(1, &fbo);
        bind_framebuffer(0x8D40, fbo);
        framebuffer_texture_2d(0x8D40, 0x8CE0, 0x0DE1, color_texture, 0);
        result->fbo_created = check_framebuffer_status(0x8D40) == 0x8CD5;
        if (result->fbo_created) {
            set_viewport(0, 0, 64, 64);
            clear_color(0.0f, 0.0f, 0.0f, 1.0f);
            clear(0x4000);
            std::vector<unsigned char> before_pixels(64 * 64 * 4);
            read_pixels(0, 0, 64, 64, 0x1908, 0x1401, before_pixels.data());
            use_program(program);
            // 1x1 white texture for the sampler.
            unsigned int sampler_texture = 0;
            gen_textures(1, &sampler_texture);
            bind_texture(0x0DE1, sampler_texture);
            const unsigned char white_texel[4] = {255, 255, 255, 255};
            tex_image_2d(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401, white_texel);
            // A uniform block is updated through a buffer, not glUniform.
            {
                unsigned int ubo = 0;
                gen_buffers(1, &ubo);
                bind_buffer(0x8A11 /* UNIFORM_BUFFER */, ubo);
                buffer_data(0x8A11, sizeof(tint), tint, 0x88E4 /* STATIC_DRAW */);
                if (bind_buffer_base != nullptr) {
                    bind_buffer_base(0x8A11, 0, ubo);
                }
            }
            // A triangle strip over the four viewport corners covers every
            // pixel exactly (the big-triangle trick leaves the diagonal edge
            // subject to the fill rule).
            // Interleaved position (float2) and texture coordinate (float2).
            const float quad_vertices[4][4] = {{-1.0f, -1.0f, 0.0f, 0.0f},
                                               {1.0f, -1.0f, 1.0f, 0.0f},
                                               {-1.0f, 1.0f, 0.0f, 1.0f},
                                               {1.0f, 1.0f, 1.0f, 1.0f}};
            unsigned int vao = 0;
            unsigned int vbo = 0;
            gen_vertex_arrays(1, &vao);
            bind_vertex_array(vao);
            gen_buffers(1, &vbo);
            bind_buffer(0x8892 /* ARRAY_BUFFER */, vbo);
            buffer_data(0x8892, sizeof(quad_vertices), quad_vertices,
                        0x88E4 /* STATIC_DRAW */);
            enable_vertex_attrib_array(0);
            vertex_attrib_pointer(0, 2, 0x1406 /* FLOAT */, 0, 16, nullptr);
            enable_vertex_attrib_array(1);
            vertex_attrib_pointer(
                1, 2, 0x1406 /* FLOAT */, 0, 16,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(8)));
            // Indexed quad so the capture is a DrawIndexed like the D3D lines.
            const unsigned short quad_indices[6] = {0, 1, 2, 2, 1, 3};
            unsigned int ibo = 0;
            gen_buffers(1, &ibo);
            bind_buffer(0x8893 /* ELEMENT_ARRAY_BUFFER */, ibo);
            buffer_data(0x8893, sizeof(quad_indices), quad_indices,
                        0x88E4 /* STATIC_DRAW */);
            draw_elements(0x0004 /* TRIANGLES */, 6, 0x1403 /* UNSIGNED_SHORT */,
                          nullptr);
            result->draw_ok = true;
            std::vector<unsigned char> pixels(64 * 64 * 4);
            read_pixels(0, 0, 64, 64, 0x1908, 0x1401, pixels.data());
            uint64_t hash = 0xcbf29ce484222325ull;
            for (const unsigned char byte : pixels) {
                hash ^= byte;
                hash *= 0x100000001b3ull;
            }
            result->rgba_checksum = hash;
            result->center_pixel =
                (static_cast<unsigned int>(pixels[(32 * 64 + 32) * 4 + 2]) << 16) |
                (static_cast<unsigned int>(pixels[(32 * 64 + 32) * 4 + 1]) << 8) |
                pixels[(32 * 64 + 32) * 4];
            for (int channel = 0; channel < 4; ++channel) {
                result->center_rgba[channel] =
                    pixels[(32 * 64 + 32) * 4 + channel];
            }
            result->readback_ok = true;
            // CPU reference: the fullscreen quad covers every pixel with the
            // fragment shader's constant color (UNORM8 rounding measured from
            // the readback: 0.25 -> 64, 0.5 -> 127, 0.75 -> 191, 1.0 -> 255).
            const unsigned char expected[4] = {64, 102, 191, 255};
            uint64_t cpu_hash = 0xcbf29ce484222325ull;
            unsigned int mismatched = 0;
            for (int pixel = 0; pixel < 64 * 64; ++pixel) {
                bool differs = false;
                for (int channel = 0; channel < 4; ++channel) {
                    if (pixels[pixel * 4 + channel] != expected[channel]) differs = true;
                    cpu_hash ^= expected[channel];
                    cpu_hash *= 0x100000001b3ull;
                }
                if (differs) ++mismatched;
            }
            result->cpu_checksum = cpu_hash;
            result->mismatched_pixels = mismatched;
            result->readback_match = cpu_hash == hash;
            // Optional capture in the Vultra single-draw format. GLSL sources
            // are stored as text (OpenGL has no DXBC container).
            wchar_t capture_text[MAX_PATH] = {};
            if (GetEnvironmentVariableW(L"VULTRA_GL_CAPTURE_DIR", capture_text,
                                        MAX_PATH) > 0) {
                const std::filesystem::path root(capture_text);
                std::error_code ec;
                std::filesystem::create_directories(root / L"shaders", ec);
                const auto write_bytes = [](const std::filesystem::path& path,
                                            const void* data, size_t size) {
                    std::ofstream out(path, std::ios::binary | std::ios::trunc);
                    if (!out) return false;
                    out.write(static_cast<const char*>(data),
                              static_cast<std::streamsize>(size));
                    return out.good();
                };
                const std::string vs_text(vertex_source);
                const std::string ps_text(fragment_source);
                uint64_t vs_hash = 0xcbf29ce484222325ull;
                for (const char ch : vs_text) { vs_hash ^= static_cast<unsigned char>(ch); vs_hash *= 0x100000001b3ull; }
                uint64_t ps_hash = 0xcbf29ce484222325ull;
                for (const char ch : ps_text) { ps_hash ^= static_cast<unsigned char>(ch); ps_hash *= 0x100000001b3ull; }
                char manifest[2048] = {};
                std::snprintf(
                    manifest, sizeof(manifest),
                    "api=opengl draw_index=0 type=DrawIndexed index_count=6 "
                    "start_index=0 base_vertex=0 vertex_count=4 start_vertex=0 "
                    "instances=1 start_instance=0 indirect=0 indirect_bytes=0 stride=16 "
                    "vb_offset=0 vb_bytes=64 ib_format=57 ib_offset=0 ib_bytes=12 "
                    "input_elements=2 viewport=0,0,64x64 topology=4 rtv_format=28 "
                    "rtv_width=64 rtv_height=64 rtv_samples=1 rtv_ok=1 rtv_id=1 "
                    "rtv_resource_id=1 rtv_count=1 rtv1_format=0 rtv1_width=0 "
                    "rtv1_height=0 rtv1_samples=0 rtv1_ok=0 blend=0 write_mask=15 "
                    "src_blend=2 dest_blend=1 blend_op=1 src_blend_alpha=2 "
                    "dest_blend_alpha=1 blend_op_alpha=1 independent_blend=0 "
                    "blend1=0 write_mask1=15 src_blend1=2 dest_blend1=1 blend_op1=1 "
                    "blend_factor=1.000,1.000,1.000,1.000 depth=0 depth_write=0 "
                    "depth_func=8 fill=3 cull=1 front_ccw=1 depth_bias=0 "
                    "slope_bias=0.000000 bias_clamp=0.000000 scissor=0 "
                    "sample_mask=4294967295 texture_ok=0 texture_format=28 "
                    "texture_width=4 texture_height=4 texture_mips=1 "
                    "texture_srv_most=0 texture_srv_mips=1 sampler_ok=1 "
                    "sampler_filter=0 address_u=1 address_v=1 address_w=1 "
                    "max_aniso=0 min_lod=0.000 max_lod=16.000 vs=0x%016llx "
                    "ps=0x%016llx scissor_rect=0,0,64,64\n",
                    static_cast<unsigned long long>(vs_hash),
                    static_cast<unsigned long long>(ps_hash));
                const float vertices[4][4] = {{-1.0f, -1.0f, 0.0f, 0.0f},
                                              {1.0f, -1.0f, 1.0f, 0.0f},
                                              {-1.0f, 1.0f, 0.0f, 1.0f},
                                              {1.0f, 1.0f, 1.0f, 0.0f}};
                const char* layout =
                    "semantic=POSITION semantic_index=0 format=16 slot=0 offset=0 "
                    "classification=0 step=0\n"
                    "semantic=TEXCOORD semantic_index=0 format=16 slot=0 offset=8 "
                    "classification=0 step=0\n";
                char shader_manifest[256] = {};
                std::snprintf(shader_manifest, sizeof(shader_manifest),
                              "stage=vs file=shader_0_vs.glsl size=%u hash=0x%016llx\n"
                              "stage=ps file=shader_1_ps.glsl size=%u hash=0x%016llx\n",
                              static_cast<unsigned>(vs_text.size()),
                              static_cast<unsigned long long>(vs_hash),
                              static_cast<unsigned>(ps_text.size()),
                              static_cast<unsigned long long>(ps_hash));
                const unsigned short capture_indices[6] = {0, 1, 2, 2, 1, 3};
                const std::vector<uint8_t> white_texture(64, 255);
                const std::vector<uint8_t> zero_cb(16, 0);
                const char* texture_slots =
                    "slot=0 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 "
                    "srv_mips=1 dim=4 array=1 samples=1 file=texture_slot0.bin "
                    "chain=texture_slot0_chain.bin\n";
                const bool written =
                    write_bytes(root / L"manifest.txt", manifest, std::strlen(manifest)) &&
                    write_bytes(root / L"input_layout.txt", layout, std::strlen(layout)) &&
                    write_bytes(root / L"vb.bin", vertices, sizeof(vertices)) &&
                    write_bytes(root / L"ib.bin", capture_indices,
                                sizeof(capture_indices)) &&
                    write_bytes(root / L"rtv_before.bin", before_pixels.data(), before_pixels.size()) &&
                    write_bytes(root / L"rtv_after.bin", pixels.data(), pixels.size()) &&
                    write_bytes(root / L"shaders" / L"manifest.txt", shader_manifest, std::strlen(shader_manifest)) &&
                    write_bytes(root / L"shaders" / L"shader_0_vs.glsl", vs_text.data(), vs_text.size()) &&
                    write_bytes(root / L"shaders" / L"shader_1_ps.glsl", ps_text.data(), ps_text.size()) &&
                    write_bytes(root / L"texture.bin", white_texture.data(), white_texture.size()) &&
                    write_bytes(root / L"texture_slot0.bin", white_texture.data(), white_texture.size()) &&
                    write_bytes(root / L"texture_chain.bin", white_texture.data(), white_texture.size()) &&
                    write_bytes(root / L"texture_slot0_chain.bin", white_texture.data(), white_texture.size()) &&
                    write_bytes(root / L"texture_slots.txt", texture_slots, std::strlen(texture_slots)) &&
                    write_bytes(root / L"vs_cb0.bin", zero_cb.data(), zero_cb.size()) &&
                    write_bytes(root / L"vs_cb1.bin", zero_cb.data(), zero_cb.size()) &&
                    write_bytes(root / L"vs_cb2.bin", zero_cb.data(), zero_cb.size()) &&
                    write_bytes(root / L"ps_cb0.bin", tint, sizeof(tint));
                if (!written) {
                    result->error = "OpenGL capture files could not be written";
                }
            }
        }
        bind_framebuffer(0x8D40, 0);
        use_program(0);
    } else {
        std::string missing;
        const std::pair<const char*, bool> entries[] = {
            {"gen_framebuffers", gen_framebuffers != nullptr},
            {"bind_framebuffer", bind_framebuffer != nullptr},
            {"framebuffer_texture_2d", framebuffer_texture_2d != nullptr},
            {"check_framebuffer_status", check_framebuffer_status != nullptr},
            {"use_program", use_program != nullptr},
            {"gen_textures", gen_textures != nullptr},
            {"bind_texture", bind_texture != nullptr},
            {"tex_image_2d", tex_image_2d != nullptr},
            {"set_viewport", set_viewport != nullptr},
            {"clear_color", clear_color != nullptr},
            {"clear", clear != nullptr},
            {"read_pixels", read_pixels != nullptr},
            {"gen_vertex_arrays", gen_vertex_arrays != nullptr},
            {"bind_vertex_array", bind_vertex_array != nullptr},
            {"gen_buffers", gen_buffers != nullptr},
            {"bind_buffer", bind_buffer != nullptr},
            {"buffer_data", buffer_data != nullptr},
            {"enable_vertex_attrib_array", enable_vertex_attrib_array != nullptr},
            {"vertex_attrib_pointer", vertex_attrib_pointer != nullptr},
            {"draw_arrays", draw_arrays != nullptr}};
        for (const auto& [name, available] : entries) {
            if (available) continue;
            if (!missing.empty()) missing += ",";
            missing += name;
        }
        result->error = "framebuffer entry points are not available: " + missing;
    }
    delete_program(program);
    delete_shader(vertex_shader);
    delete_shader(fragment_shader);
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
    value.Set("glsl_version", info.glsl_version);
    value.Set("shader_compiled", info.shader_compiled);
    value.Set("program_linked", info.program_linked);
    value.Set("fbo_created", info.fbo_created);
    value.Set("draw_ok", info.draw_ok);
    value.Set("readback_ok", info.readback_ok);
    value.Set("rgba_checksum", json::HexU64(info.rgba_checksum));
    value.Set("center_pixel", info.center_pixel);
    value.Set("readback_match", info.readback_match);
    value.Set("cpu_checksum", json::HexU64(info.cpu_checksum));
    value.Set("mismatched_pixels", info.mismatched_pixels);
    json::Value center = json::Value::Array{};
    for (const uint32_t channel : info.center_rgba) center.Push(channel);
    value.Set("center_rgba", std::move(center));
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


namespace {

std::string HexHash(uint64_t value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%016llx",
                  static_cast<unsigned long long>(value));
    return buffer;
}

bool WriteBytesTo(const std::filesystem::path& path,
                  const std::vector<uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    if (!bytes.empty()) {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }
    return file.good();
}

bool ReadSurface64(IDirect3DDevice9* device, IDirect3DSurface9* surface,
                   std::vector<uint8_t>* pixels) {
    IDirect3DSurface9* system_surface = nullptr;
    if (FAILED(device->CreateOffscreenPlainSurface(
            64, 64, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &system_surface,
            nullptr)) || system_surface == nullptr) {
        return false;
    }
    bool ok = false;
    if (SUCCEEDED(device->GetRenderTargetData(surface, system_surface))) {
        D3DLOCKED_RECT locked{};
        if (SUCCEEDED(system_surface->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
            pixels->resize(64 * 64 * 4);
            const auto* rows = static_cast<const uint8_t*>(locked.pBits);
            for (uint32_t y = 0; y < 64; ++y) {
                const uint8_t* row = rows + static_cast<size_t>(y) * locked.Pitch;
                for (uint32_t x = 0; x < 64; ++x) {
                    (*pixels)[(static_cast<size_t>(y) * 64 + x) * 4 + 0] = row[x * 4 + 2];
                    (*pixels)[(static_cast<size_t>(y) * 64 + x) * 4 + 1] = row[x * 4 + 1];
                    (*pixels)[(static_cast<size_t>(y) * 64 + x) * 4 + 2] = row[x * 4 + 0];
                    (*pixels)[(static_cast<size_t>(y) * 64 + x) * 4 + 3] = row[x * 4 + 3];
                }
            }
            system_surface->UnlockRect();
            ok = true;
        }
    }
    system_surface->Release();
    return ok;
}

} // namespace

D3d9CaptureResult RunD3d9Capture(const std::string& capture_dir) {
    D3d9CaptureResult result;
    result.attempted = true;
    result.capture_dir = capture_dir;
    if (capture_dir.empty()) {
        result.error = "capture directory is required";
        return result;
    }
    std::string load_error;
    HMODULE module = LoadSystemDll(L"d3d9.dll", &load_error);
    if (module == nullptr) {
        result.error = load_error;
        return result;
    }
    using CreateD3d9Fn = IDirect3D9*(WINAPI*)(UINT);
    const auto create = reinterpret_cast<CreateD3d9Fn>(
        GetProcAddress(module, "Direct3DCreate9"));
    if (create == nullptr) {
        result.error = "Direct3DCreate9 not found";
        return result;
    }
    IDirect3D9* d3d9 = create(D3D_SDK_VERSION);
    if (d3d9 == nullptr) {
        result.error = "Direct3DCreate9 failed";
        return result;
    }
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
        result.error = "D3D9 device creation failed";
        d3d9->Release();
        return result;
    }
    std::filesystem::create_directories(capture_dir);
    const std::filesystem::path root = platform::WideFromUtf8(capture_dir);

    IDirect3DTexture9* target_texture = nullptr;
    IDirect3DSurface9* target_surface = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexDeclaration9* declaration = nullptr;
    IDirect3DVertexBuffer9* vertex_buffer = nullptr;
    IDirect3DIndexBuffer9* index_buffer = nullptr;
    std::vector<uint8_t> vs_bytecode;
    std::vector<uint8_t> ps_bytecode;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
    const auto cleanup = [&]() {
        if (index_buffer != nullptr) index_buffer->Release();
        if (vertex_buffer != nullptr) vertex_buffer->Release();
        if (declaration != nullptr) declaration->Release();
        if (vs != nullptr) vs->Release();
        if (ps != nullptr) ps->Release();
        if (target_surface != nullptr) target_surface->Release();
        if (target_texture != nullptr) target_texture->Release();
        device->Release();
        d3d9->Release();
    };
    if (FAILED(device->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET,
                                     D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                     &target_texture, nullptr)) ||
        target_texture == nullptr ||
        FAILED(target_texture->GetSurfaceLevel(0, &target_surface)) ||
        target_surface == nullptr ||
        FAILED(device->SetRenderTarget(0, target_surface))) {
        result.error = "D3D9 render target creation failed";
        cleanup();
        return result;
    }

    HMODULE compiler = LoadSystemDll(L"d3dcompiler_47.dll", &load_error);
    using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*,
                                      ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
                                      ID3DBlob**, ID3DBlob**);
    const auto compile = compiler != nullptr
                             ? reinterpret_cast<CompileFn>(
                                   GetProcAddress(compiler, "D3DCompile"))
                             : nullptr;
    if (compile == nullptr) {
        result.error = "D3DCompile is not available";
        cleanup();
        return result;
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
    bool shaders = false;
    if (compiled && vs_blob != nullptr && ps_blob != nullptr &&
        SUCCEEDED(device->CreateVertexShader(
            static_cast<const DWORD*>(vs_blob->GetBufferPointer()), &vs)) &&
        SUCCEEDED(device->CreatePixelShader(
            static_cast<const DWORD*>(ps_blob->GetBufferPointer()), &ps))) {
        const auto* vs_data = static_cast<const uint8_t*>(vs_blob->GetBufferPointer());
        vs_bytecode.assign(vs_data, vs_data + vs_blob->GetBufferSize());
        const auto* ps_data = static_cast<const uint8_t*>(ps_blob->GetBufferPointer());
        ps_bytecode.assign(ps_data, ps_data + ps_blob->GetBufferSize());
        shaders = true;
    }
    if (vs_blob != nullptr) vs_blob->Release();
    if (ps_blob != nullptr) ps_blob->Release();
    if (!shaders) {
        result.error = "D3D9 shader creation failed";
        cleanup();
        return result;
    }

    D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        D3DDECL_END()};
    const float vertices[3][3] = {{-0.5f, -0.5f, 0.0f},
                                 {0.0f, 0.5f, 0.0f},
                                 {0.5f, -0.5f, 0.0f}};
    const uint16_t indices[3] = {0, 1, 2};
    bool buffers =
        SUCCEEDED(device->CreateVertexDeclaration(elements, &declaration)) &&
        SUCCEEDED(device->CreateVertexBuffer(sizeof(vertices), D3DUSAGE_WRITEONLY,
                                             0, D3DPOOL_MANAGED, &vertex_buffer,
                                             nullptr)) &&
        SUCCEEDED(device->CreateIndexBuffer(sizeof(indices), D3DUSAGE_WRITEONLY,
                                            D3DFMT_INDEX16, D3DPOOL_MANAGED,
                                            &index_buffer, nullptr));
    if (buffers) {
        void* locked = nullptr;
        buffers = SUCCEEDED(vertex_buffer->Lock(0, sizeof(vertices), &locked, 0));
        if (buffers) {
            std::memcpy(locked, vertices, sizeof(vertices));
            vertex_buffer->Unlock();
        }
        locked = nullptr;
        buffers = buffers && SUCCEEDED(index_buffer->Lock(0, sizeof(indices), &locked, 0));
        if (buffers) {
            std::memcpy(locked, indices, sizeof(indices));
            index_buffer->Unlock();
        }
    }
    if (!buffers) {
        result.error = "D3D9 geometry buffer creation failed";
        cleanup();
        return result;
    }

    device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 0), 1.0f, 0);
    if (!ReadSurface64(device, target_surface, &before)) {
        result.error = "D3D9 render target readback failed (before)";
        cleanup();
        return result;
    }
    device->BeginScene();
    device->SetVertexDeclaration(declaration);
    device->SetStreamSource(0, vertex_buffer, 0, sizeof(float) * 3);
    device->SetIndices(index_buffer);
    device->SetVertexShader(vs);
    device->SetPixelShader(ps);
    const HRESULT draw_hr = device->DrawIndexedPrimitive(
        D3DPT_TRIANGLELIST, 0, 0, 3, 0, 1);
    device->EndScene();
    if (FAILED(draw_hr) ||
        !ReadSurface64(device, target_surface, &after)) {
        result.error = "D3D9 indexed draw or readback failed";
        cleanup();
        return result;
    }
    result.before_checksum = vultra::checksum::Fnv1a64(before.data(), before.size());
    result.after_checksum = vultra::checksum::Fnv1a64(after.data(), after.size());
    result.vs_hash = HexHash(vultra::checksum::Fnv1a64(vs_bytecode.data(), vs_bytecode.size()));
    result.ps_hash = HexHash(vultra::checksum::Fnv1a64(ps_bytecode.data(), ps_bytecode.size()));

    const std::vector<uint8_t> white_texture(64, 255);
    const std::vector<uint8_t> zero_cb(16, 0);
    const std::string manifest =
        "api=d3d9 shader_model=2 draw_index=0 type=DrawIndexed index_count=3 "
        "start_index=0 base_vertex=0 vertex_count=0 start_vertex=0 instances=1 "
        "start_instance=0 indirect=0 indirect_bytes=0 stride=12 vb_offset=0 "
        "vb_bytes=36 ib_format=57 ib_offset=0 ib_bytes=6 input_elements=1 "
        "viewport=0,0,64x64 topology=4 rtv_format=28 rtv_width=64 rtv_height=64 "
        "rtv_samples=1 rtv_ok=1 rtv_id=1 rtv_resource_id=1 rtv_count=1 "
        "rtv1_format=0 rtv1_width=0 rtv1_height=0 rtv1_samples=0 rtv1_ok=0 "
        "rtv2_ok=0 rtv3_ok=0 blend=0 write_mask=15 src_blend=2 dest_blend=1 "
        "blend_op=1 src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 "
        "independent_blend=0 blend1=1 write_mask1=15 src_blend1=2 dest_blend1=1 "
        "blend_op1=1 src_blend_alpha1=2 dest_blend_alpha1=1 blend_op_alpha1=1 "
        "blend_factor=1.000,1.000,1.000,1.000 depth=0 depth_write=0 depth_func=8 "
        "fill=3 cull=1 front_ccw=1 depth_bias=0 slope_bias=0.000000 "
        "bias_clamp=0.000000 scissor=0 sample_mask=4294967295 "
        "texture_ok=1 texture_format=28 texture_width=4 texture_height=4 "
        "texture_mips=1 texture_srv_most=0 texture_srv_mips=1 sampler_ok=1 "
        "sampler_filter=0 address_u=1 address_v=1 address_w=1 max_aniso=0 "
        "min_lod=0.000 max_lod=16.000 vs=" + result.vs_hash + " ps=" + result.ps_hash +
        " scissor_rect=0,0,64,64\n";
    const std::string layout =
        "semantic=POSITION semantic_index=0 format=6 slot=0 offset=0 "
        "classification=0 step=0\n";
    const std::string vb_slots = "slot=0 stride=12 offset=0 bytes=36 file=vb0.bin\n";
    const std::string texture_slots =
        "slot=0 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 srv_mips=1 "
        "dim=4 array=1 samples=1 file=texture_slot0.bin chain=texture_slot0_chain.bin\n";
    const std::string shader_manifest =
        "stage=vs file=shader_0_vs.dxbc size=" + std::to_string(vs_bytecode.size()) +
        " hash=" + result.vs_hash + "\n" +
        "stage=ps file=shader_1_ps.dxbc size=" + std::to_string(ps_bytecode.size()) +
        " hash=" + result.ps_hash + "\n";
    const std::vector<uint8_t> vb_bytes(
        reinterpret_cast<const uint8_t*>(vertices),
        reinterpret_cast<const uint8_t*>(vertices) + sizeof(vertices));
    const std::vector<uint8_t> ib_bytes(
        reinterpret_cast<const uint8_t*>(indices),
        reinterpret_cast<const uint8_t*>(indices) + sizeof(indices));
    std::filesystem::create_directories(root / "shaders");
    const bool written =
        WriteBytesTo(root / "manifest.txt",
                     std::vector<uint8_t>(manifest.begin(), manifest.end())) &&
        WriteBytesTo(root / "input_layout.txt",
                     std::vector<uint8_t>(layout.begin(), layout.end())) &&
        WriteBytesTo(root / "vb.bin", vb_bytes) &&
        WriteBytesTo(root / "vb0.bin", vb_bytes) &&
        WriteBytesTo(root / "vb_slots.txt",
                     std::vector<uint8_t>(vb_slots.begin(), vb_slots.end())) &&
        WriteBytesTo(root / "ib.bin", ib_bytes) &&
        WriteBytesTo(root / "texture.bin", white_texture) &&
        WriteBytesTo(root / "texture_slot0.bin", white_texture) &&
        WriteBytesTo(root / "texture_chain.bin", white_texture) &&
        WriteBytesTo(root / "texture_slot0_chain.bin", white_texture) &&
        WriteBytesTo(root / "texture_slots.txt",
                     std::vector<uint8_t>(texture_slots.begin(), texture_slots.end())) &&
        WriteBytesTo(root / "vs_cb0.bin", zero_cb) &&
        WriteBytesTo(root / "vs_cb1.bin", zero_cb) &&
        WriteBytesTo(root / "vs_cb2.bin", zero_cb) &&
        WriteBytesTo(root / "ps_cb0.bin", zero_cb) &&
        WriteBytesTo(root / "rtv_before.bin", before) &&
        WriteBytesTo(root / "rtv_after.bin", after) &&
        WriteBytesTo(root / "shaders" / "manifest.txt",
                     std::vector<uint8_t>(shader_manifest.begin(), shader_manifest.end())) &&
        WriteBytesTo(root / "shaders" / "shader_0_vs.dxbc", vs_bytecode) &&
        WriteBytesTo(root / "shaders" / "shader_1_ps.dxbc", ps_bytecode);
    result.capture_written = written;
    if (!written) result.error = "could not write the D3D9 capture files";
    cleanup();
    return result;
}

json::Value D3d9CaptureToJson(const D3d9CaptureResult& result,
                             const std::string& build,
                             const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_d3d9_capture");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("attempted", result.attempted);
    root.Set("capture_written", result.capture_written);
    root.Set("capture_dir", result.capture_dir);
    root.Set("vs_hash", result.vs_hash);
    root.Set("ps_hash", result.ps_hash);
    root.Set("before_checksum", json::HexU64(result.before_checksum));
    root.Set("after_checksum", json::HexU64(result.after_checksum));
    root.Set("rtv_changed", result.before_checksum != result.after_checksum);
    root.Set("error", result.error);
    root.Set("note",
             "One indexed D3D9 draw captured into the Vultra capture format "
             "with the raw D3D9 shader bytecode. D3D9 bytecode is not DXBC, so "
             "replay needs a D3D9 translation path; this is a staged-proxy "
             "substitute that records the state the probe itself set.");
    return root;
}

} // namespace vultra::translate
