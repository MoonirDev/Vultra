// Vultra D3D9 proxy.
//
// Exports Direct3DCreate9/Direct3DCreate9Ex, forwards them to the real
// System32\d3d9.dll, and patches the returned interfaces' vtables (a copy per
// object) so IDirect3D9::CreateDevice and a few IDirect3DDevice9 methods are
// intercepted. The real objects stay untouched apart from their vtable
// pointer; every intercepted method forwards to the original entry.
//
// Capture output is opt-in through VULTRA_D3D9_CAPTURE_DIR:
//   capture.txt        one line per intercepted call/state change
//   shaders/manifest.txt and shader_N_vs/ps.bin   raw D3D9 shader bytecode
// It is staged beside a test app as d3d9.dll and never installed.

#include <windows.h>

#include <d3d9.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using Create9Fn = IDirect3D9*(WINAPI*)(UINT);
using Create9ExFn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);

struct RealD3d9State {
    HMODULE module = nullptr;
    std::wstring path;
};

RealD3d9State g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

// Vtable indices from the Windows SDK d3d9.h declaration order.
constexpr size_t kD3d9CreateDevice = 16;
constexpr size_t kDevicePresent = 17;
constexpr size_t kDeviceSetRenderTarget = 37;
constexpr size_t kDeviceGetRenderTarget = 38;
constexpr size_t kDeviceBeginScene = 41;
constexpr size_t kDeviceClear = 43;
constexpr size_t kDeviceEndScene = 42;
constexpr size_t kDeviceDrawPrimitive = 81;
constexpr size_t kDeviceDrawIndexedPrimitive = 82;
constexpr size_t kDeviceSetVertexDeclaration = 87;
constexpr size_t kDeviceSetFvf = 89;
constexpr size_t kDeviceCreateVertexShader = 91;
constexpr size_t kDeviceSetVertexShader = 92;
constexpr size_t kDeviceSetStreamSource = 100;
constexpr size_t kDeviceSetIndices = 104;
constexpr size_t kDeviceCreatePixelShader = 106;
constexpr size_t kDeviceSetPixelShader = 107;

void PresentMarker(const char* text);

struct Capture {
    std::mutex mutex;
    std::wstring directory;
    bool initialized = false;
    bool enabled = false;
    uint32_t shader_count = 0;
    uint32_t target_index = 1;
};

Capture& GetCapture() {
    static Capture capture;
    return capture;
}

// Appends to capture.txt without taking Capture::mutex; callers must hold it.
void AppendLineUnlocked(const std::string& line) {
    Capture& capture = GetCapture();
    if (!capture.enabled) return;
    const std::wstring path = capture.directory + L"\\capture.txt";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
              nullptr);
    CloseHandle(file);
}

void AppendLine(const std::string& line) {
    Capture& capture = GetCapture();
    std::lock_guard<std::mutex> lock(capture.mutex);
    if (!capture.enabled) return;
    const std::wstring path = capture.directory + L"\\capture.txt";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
              nullptr);
    CloseHandle(file);
}

void InitializeCapture() {
    Capture& capture = GetCapture();
    wchar_t directory[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_D3D9_CAPTURE_DIR",
                                                 directory, MAX_PATH);
    capture.enabled = length > 0 && length < MAX_PATH;
    if (!capture.enabled) return;
    capture.directory = directory;
    wchar_t index_text[16] = {};
    const DWORD index_length = GetEnvironmentVariableW(
        L"VULTRA_D3D9_CAPTURE_INDEX", index_text, 16);
    if (index_length > 0 && index_length < 16) {
        capture.target_index = static_cast<uint32_t>(_wtoi(index_text));
        if (capture.target_index == 0) capture.target_index = 1;
    }
    CreateDirectoryW(capture.directory.c_str(), nullptr);
    const std::wstring shaders = capture.directory + L"\\shaders";
    CreateDirectoryW(shaders.c_str(), nullptr);
    capture.initialized = true;
}

std::string HexHash(const void* data, size_t size) {
    uint64_t hash = 0xcbf29ce484222325ull;
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ull;
    }
    char text[32] = {};
    std::snprintf(text, sizeof(text), "0x%016llx",
                  static_cast<unsigned long long>(hash));
    return text;
}

bool WriteFileBytes(const std::wstring& path, const void* data, size_t size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(file);
    return written == size;
}

void AppendShaderManifest(const std::string& line) {
    Capture& capture = GetCapture();
    const std::wstring path = capture.directory + L"\\shaders\\manifest.txt";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
              nullptr);
    CloseHandle(file);
}

// Captures the shader bytecode through GetFunction and writes it to the
// capture directory, returning its hash.
template <typename Shader>
std::string CaptureShader(Shader* shader, const char* stage) {
    if (shader == nullptr) return "0x0000000000000000";
    UINT size = 0;
    if (FAILED(shader->GetFunction(nullptr, &size)) || size == 0) {
        return "0x0000000000000000";
    }
    std::vector<uint8_t> bytes(size);
    if (FAILED(shader->GetFunction(bytes.data(), &size))) {
        return "0x0000000000000000";
    }
    bytes.resize(size);
    const std::string hash = HexHash(bytes.data(), bytes.size());
    Capture& capture = GetCapture();
    if (capture.enabled) {
        std::lock_guard<std::mutex> lock(capture.mutex);
        const uint32_t index = capture.shader_count++;
        wchar_t name[64] = {};
        std::swprintf(name, 64, L"\\shaders\\shader_%u_%hs.dxbc", index, stage);
        const std::wstring path = capture.directory + name;
        if (WriteFileBytes(path, bytes.data(), bytes.size())) {
            char line[256] = {};
            std::snprintf(line, sizeof(line),
                          "stage=%s file=shader_%u_%s.dxbc size=%u hash=%s",
                          stage, index, stage, static_cast<unsigned>(bytes.size()),
                          hash.c_str());
            // The manifest append needs the lock the caller already holds.
            const std::wstring manifest = capture.directory + L"\\shaders\\manifest.txt";
            HANDLE file = CreateFileW(manifest.c_str(), FILE_APPEND_DATA,
                                      FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                const std::string text = std::string(line) + "\n";
                DWORD written = 0;
                WriteFile(file, text.data(), static_cast<DWORD>(text.size()),
                          &written, nullptr);
                CloseHandle(file);
            }
        }
    }
    return hash;
}

struct PatchedVTable {
    void** vtable = nullptr;
    std::unordered_map<size_t, void*> originals;
};

std::mutex g_patch_mutex;
std::unordered_map<void**, std::shared_ptr<PatchedVTable>>& PatchedTables() {
    static std::unordered_map<void**, std::shared_ptr<PatchedVTable>> tables;
    return tables;
}

// Patches entries of the shared vtable in place (the runtime may swap an
// object's vtable pointer back to it at any time) and remembers the original
// entries. Patching is idempotent per vtable.
std::shared_ptr<PatchedVTable> EnsurePatched(
    void** vtable, const std::vector<std::pair<size_t, void*>>& hooks) {
    std::lock_guard<std::mutex> lock(g_patch_mutex);
    auto& tables = PatchedTables();
    const auto found = tables.find(vtable);
    if (found != tables.end()) return found->second;
    auto patch = std::make_shared<PatchedVTable>();
    patch->vtable = vtable;
    for (const auto& [index, hook] : hooks) {
        DWORD protection = 0;
        if (!VirtualProtect(&vtable[index], sizeof(void*), PAGE_READWRITE,
                            &protection)) {
            continue;
        }
        patch->originals[index] = vtable[index];
        vtable[index] = hook;
        DWORD restored = 0;
        VirtualProtect(&vtable[index], sizeof(void*), protection, &restored);
    }
    tables[vtable] = patch;
    return patch;
}

struct DeviceState {
    IDirect3DDevice9* device = nullptr;
    std::shared_ptr<PatchedVTable> patch;
    IDirect3DVertexShader9* vertex_shader = nullptr;
    IDirect3DPixelShader9* pixel_shader = nullptr;
    std::string vertex_shader_hash = "0x0000000000000000";
    std::string pixel_shader_hash = "0x0000000000000000";
    IDirect3DVertexBuffer9* stream = nullptr;
    UINT stream_offset = 0;
    UINT stream_stride = 0;
    IDirect3DIndexBuffer9* indices = nullptr;
    IDirect3DVertexDeclaration9* declaration = nullptr;
    DWORD fvf = 0;
    IDirect3DSurface9* render_target = nullptr;
    uint32_t draw_count = 0;
};

std::mutex g_devices_mutex;
std::unordered_map<IDirect3DDevice9*, DeviceState*>& Devices() {
    static std::unordered_map<IDirect3DDevice9*, DeviceState*> devices;
    return devices;
}

DeviceState* FindDevice(IDirect3DDevice9* device) {
    std::lock_guard<std::mutex> lock(g_devices_mutex);
    const auto found = Devices().find(device);
    return found == Devices().end() ? nullptr : found->second;
}

void* OriginalEntry(DeviceState* state, size_t index) {
    const auto found = state->patch->originals.find(index);
    return found == state->patch->originals.end() ? nullptr : found->second;
}

// --- Intercepted IDirect3DDevice9 methods --------------------------------


HRESULT STDMETHODCALLTYPE HookCreateVertexShader(IDirect3DDevice9* device,
                                                const DWORD* function,
                                                IDirect3DVertexShader9** shader) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*,
                                          IDirect3DVertexShader9**);
    const HRESULT hr = reinterpret_cast<Fn>(
        OriginalEntry(state, kDeviceCreateVertexShader))(device, function, shader);
    if (SUCCEEDED(hr) && shader != nullptr && *shader != nullptr) {
        if (state->vertex_shader != nullptr) state->vertex_shader->Release();
        state->vertex_shader = *shader;
        state->vertex_shader->AddRef();
        state->vertex_shader_hash = CaptureShader(*shader, "vs");
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreatePixelShader(IDirect3DDevice9* device,
                                               const DWORD* function,
                                               IDirect3DPixelShader9** shader) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*,
                                          IDirect3DPixelShader9**);
    const HRESULT hr = reinterpret_cast<Fn>(
        OriginalEntry(state, kDeviceCreatePixelShader))(device, function, shader);
    if (SUCCEEDED(hr) && shader != nullptr && *shader != nullptr) {
        if (state->pixel_shader != nullptr) state->pixel_shader->Release();
        state->pixel_shader = *shader;
        state->pixel_shader->AddRef();
        state->pixel_shader_hash = CaptureShader(*shader, "ps");
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookSetVertexShader(IDirect3DDevice9* device,
                                              IDirect3DVertexShader9* shader) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    AppendLine("set-vs-entered");
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,
                                          IDirect3DVertexShader9*);
    if (shader != state->vertex_shader) {
        if (state->vertex_shader != nullptr) state->vertex_shader->Release();
        state->vertex_shader = shader;
        if (shader != nullptr) shader->AddRef();
        state->vertex_shader_hash =
            shader != nullptr ? CaptureShader(shader, "vs") : "0x0000000000000000";
    }
    return reinterpret_cast<Fn>(OriginalEntry(state, kDeviceSetVertexShader))(
        device, shader);
}

HRESULT STDMETHODCALLTYPE HookSetPixelShader(IDirect3DDevice9* device,
                                             IDirect3DPixelShader9* shader) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,
                                          IDirect3DPixelShader9*);
    if (shader != state->pixel_shader) {
        if (state->pixel_shader != nullptr) state->pixel_shader->Release();
        state->pixel_shader = shader;
        if (shader != nullptr) shader->AddRef();
        state->pixel_shader_hash =
            shader != nullptr ? CaptureShader(shader, "ps") : "0x0000000000000000";
    }
    return reinterpret_cast<Fn>(OriginalEntry(state, kDeviceSetPixelShader))(
        device, shader);
}

HRESULT STDMETHODCALLTYPE HookSetStreamSource(IDirect3DDevice9* device,
                                              UINT stream, IDirect3DVertexBuffer9* buffer,
                                              UINT offset, UINT stride) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    AppendLine("set-stream-entered");
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT,
                                          IDirect3DVertexBuffer9*, UINT, UINT);
    if (stream == 0) {
        state->stream = buffer;
        state->stream_offset = offset;
        state->stream_stride = stride;
    }
    return reinterpret_cast<Fn>(OriginalEntry(state, kDeviceSetStreamSource))(
        device, stream, buffer, offset, stride);
}

HRESULT STDMETHODCALLTYPE HookSetIndices(IDirect3DDevice9* device,
                                         IDirect3DIndexBuffer9* buffer) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    AppendLine("set-indices-entered");
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DIndexBuffer9*);
    state->indices = buffer;
    return reinterpret_cast<Fn>(OriginalEntry(state, kDeviceSetIndices))(device,
                                                                         buffer);
}

HRESULT STDMETHODCALLTYPE HookSetVertexDeclaration(IDirect3DDevice9* device,
                                                   IDirect3DVertexDeclaration9* declaration) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,
                                          IDirect3DVertexDeclaration9*);
    state->declaration = declaration;
    state->fvf = 0;
    return reinterpret_cast<Fn>(OriginalEntry(state, kDeviceSetVertexDeclaration))(
        device, declaration);
}

HRESULT STDMETHODCALLTYPE HookSetFvf(IDirect3DDevice9* device, DWORD fvf) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD);
    state->fvf = fvf;
    state->declaration = nullptr;
    char fvf_line[64] = {};
    std::snprintf(fvf_line, sizeof(fvf_line), "set-fvf 0x%08lx",
                  static_cast<unsigned long>(fvf));
    AppendLine(fvf_line);
    const HRESULT hr =
        reinterpret_cast<Fn>(OriginalEntry(state, kDeviceSetFvf))(device, fvf);
    return hr;
}

uint64_t ChecksumSurface(IDirect3DDevice9* device, IDirect3DSurface9* surface,
                         std::vector<uint8_t>* pixels) {
    if (surface == nullptr || pixels == nullptr) return 0;
    D3DSURFACE_DESC desc{};
    if (FAILED(surface->GetDesc(&desc))) return 0;
    IDirect3DSurface9* system_surface = nullptr;
    if (FAILED(device->CreateOffscreenPlainSurface(
            desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM,
            &system_surface, nullptr)) ||
        system_surface == nullptr) {
        return 0;
    }
    uint64_t hash = 0;
    if (SUCCEEDED(device->GetRenderTargetData(surface, system_surface))) {
        D3DLOCKED_RECT locked{};
        if (SUCCEEDED(system_surface->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
            const auto* rows = static_cast<const uint8_t*>(locked.pBits);
            const size_t row_bytes = static_cast<size_t>(desc.Width) * 4;
            pixels->resize(row_bytes * desc.Height);
            for (uint32_t y = 0; y < desc.Height; ++y) {
                std::memcpy(pixels->data() + y * row_bytes,
                            rows + static_cast<size_t>(y) * locked.Pitch, row_bytes);
            }
            system_surface->UnlockRect();
            hash = 0xcbf29ce484222325ull;
            for (const uint8_t byte : *pixels) {
                hash ^= byte;
                hash *= 0x100000001b3ull;
            }
        }
    }
    system_surface->Release();
    return hash;
}

std::string SemanticName(D3DDECLUSAGE usage) {
    switch (usage) {
    case D3DDECLUSAGE_POSITION: return "POSITION";
    case D3DDECLUSAGE_BLENDWEIGHT: return "BLENDWEIGHT";
    case D3DDECLUSAGE_BLENDINDICES: return "BLENDINDICES";
    case D3DDECLUSAGE_NORMAL: return "NORMAL";
    case D3DDECLUSAGE_PSIZE: return "PSIZE";
    case D3DDECLUSAGE_TEXCOORD: return "TEXCOORD";
    case D3DDECLUSAGE_TANGENT: return "TANGENT";
    case D3DDECLUSAGE_BINORMAL: return "BINORMAL";
    case D3DDECLUSAGE_COLOR: return "COLOR";
    default: return "UNKNOWN";
    }
}

uint32_t DxgiFormatFromDeclType(BYTE type) {
    switch (type) {
    case D3DDECLTYPE_FLOAT1: return 41;
    case D3DDECLTYPE_FLOAT2: return 16;
    case D3DDECLTYPE_FLOAT3: return 6;
    case D3DDECLTYPE_FLOAT4: return 2;
    case D3DDECLTYPE_D3DCOLOR: return 28;
    case D3DDECLTYPE_UBYTE4: return 28;
    case D3DDECLTYPE_UBYTE4N: return 28;
    default: return 0;
    }
}

std::string CaptureFormatManifest(DeviceState* state, const D3DSURFACE_DESC& target,
                                  uint32_t index_count, uint32_t start_index,
                                  int32_t base_vertex, uint32_t vb_bytes,
                                  uint32_t ib_bytes, uint32_t ib_format,
                                  uint32_t texture_width, uint32_t texture_height,
                                  uint32_t texture_mips,
                                  uint64_t before_hash, uint64_t after_hash) {
    PresentMarker("cm-enter\n");
    D3DVIEWPORT9 viewport{};
    state->device->GetViewport(&viewport);
    PresentMarker("cm-viewport\n");
    const auto token = [&](D3DRENDERSTATETYPE render_state, const char* name) {
        PresentMarker((std::string("cm-token-") + name + "\n").c_str());
        DWORD value = 0;
        state->device->GetRenderState(render_state, &value);
        PresentMarker("cm-token-done\n");
        return std::string(name) + "=" + std::to_string(value);
    };
    (void)before_hash;
    (void)after_hash;
    std::string manifest = "api=d3d9 draw_index=0 type=DrawIndexed index_count=" +
        std::to_string(index_count) + " start_index=" + std::to_string(start_index) +
        " base_vertex=" + std::to_string(base_vertex) +
        " vertex_count=0 start_vertex=0 instances=1 start_instance=0 indirect=0 "
        "indirect_bytes=0 stride=" + std::to_string(state->stream_stride) +
        " vb_offset=" + std::to_string(state->stream_offset) +
        " vb_bytes=" + std::to_string(vb_bytes) +
        " ib_format=" + std::to_string(ib_format) +
        " ib_offset=0 ib_bytes=" + std::to_string(ib_bytes) +
        " input_elements=1 viewport=" + std::to_string(viewport.X) + "," +
        std::to_string(viewport.Y) + "," + std::to_string(viewport.Width) + "x" +
        std::to_string(viewport.Height) +
        " topology=4 rtv_format=28 rtv_width=" + std::to_string(target.Width) +
        " rtv_height=" + std::to_string(target.Height) +
        " rtv_samples=1 rtv_ok=1 rtv_id=1 rtv_resource_id=1 rtv_count=1 "
        "rtv1_format=0 rtv1_width=0 rtv1_height=0 rtv1_samples=0 rtv1_ok=0 "
        "rtv2_ok=0 rtv3_ok=0 d3d9_rtv_format=" + std::to_string(static_cast<unsigned>(target.Format)) +
        " blend=" + std::to_string([&] {
            PresentMarker("cm-blend\n");
            DWORD value = 0;
            state->device->GetRenderState(D3DRS_ALPHABLENDENABLE, &value);
            PresentMarker("cm-blend-done\n");
            return value != 0 ? 1 : 0;
        }()) + " write_mask=15 " +
        token(D3DRS_SRCBLEND, "src_blend") + " " +
        token(D3DRS_DESTBLEND, "dest_blend") + " " +
        token(D3DRS_BLENDOP, "blend_op") + " " +
        token(D3DRS_SRCBLENDALPHA, "src_blend_alpha") + " " +
        token(D3DRS_DESTBLENDALPHA, "dest_blend_alpha") + " " +
        token(D3DRS_BLENDOPALPHA, "blend_op_alpha") +
        " independent_blend=0 blend1=1 write_mask1=15 src_blend1=2 dest_blend1=1 "
        "blend_op1=1 src_blend_alpha1=2 dest_blend_alpha1=1 blend_op_alpha1=1 "
        "blend_factor=1.000,1.000,1.000,1.000 depth=0 depth_write=0 depth_func=8 "
        "fill=3 cull=1 front_ccw=1 depth_bias=0 slope_bias=0.000000 bias_clamp=0.000000 "
        "scissor=0 sample_mask=4294967295 texture_ok=1 texture_format=28 "
        "texture_width=" + std::to_string(texture_width) +
        " texture_height=" + std::to_string(texture_height) +
        " texture_mips=" + std::to_string(texture_mips) +
        " texture_srv_most=0 texture_srv_mips=" +
        std::to_string(texture_mips) +
        " sampler_ok=1 sampler_filter=0 address_u=1 address_v=1 "
        "address_w=1 max_aniso=0 min_lod=0.000 max_lod=16.000 vs=" +
        state->vertex_shader_hash + " ps=" + state->pixel_shader_hash +
        " scissor_rect=0,0," + std::to_string(target.Width) + "," +
        std::to_string(target.Height) + "\n";
    return manifest;
}

bool ReadVertexBuffer(IDirect3DVertexBuffer9* buffer,
                      std::vector<uint8_t>* data) {
    if (buffer == nullptr) return false;
    D3DVERTEXBUFFER_DESC desc{};
    if (FAILED(buffer->GetDesc(&desc))) return false;
    void* locked = nullptr;
    if (FAILED(buffer->Lock(0, 0, &locked, D3DLOCK_READONLY))) return false;
    data->assign(static_cast<uint8_t*>(locked),
                 static_cast<uint8_t*>(locked) + desc.Size);
    buffer->Unlock();
    return true;
}

bool ReadIndexBuffer(IDirect3DIndexBuffer9* buffer, std::vector<uint8_t>* data,
                     uint32_t* format) {
    if (buffer == nullptr) return false;
    D3DINDEXBUFFER_DESC desc{};
    if (FAILED(buffer->GetDesc(&desc))) return false;
    void* locked = nullptr;
    if (FAILED(buffer->Lock(0, 0, &locked, D3DLOCK_READONLY))) return false;
    data->assign(static_cast<uint8_t*>(locked),
                 static_cast<uint8_t*>(locked) + desc.Size);
    buffer->Unlock();
    *format = desc.Format == D3DFMT_INDEX32 ? 42 : 57;
    return true;
}

std::string CaptureFormatLayout(IDirect3DVertexDeclaration9* declaration) {
    if (declaration == nullptr) return {};
    D3DVERTEXELEMENT9 elements[32] = {};
    UINT count = 32;
    if (FAILED(declaration->GetDeclaration(elements, &count))) return {};
    std::string layout;
    for (UINT i = 0; i < count; ++i) {
        if (elements[i].Stream == 0xFF) break;  // D3DDECL_END
        const uint32_t format = DxgiFormatFromDeclType(elements[i].Type);
        if (format == 0) return {};
        layout += "semantic=" + SemanticName(
                      static_cast<D3DDECLUSAGE>(elements[i].Usage)) +
                  " semantic_index=" + std::to_string(elements[i].UsageIndex) +
                  " format=" + std::to_string(format) +
                  " slot=" + std::to_string(elements[i].Stream) +
                  " offset=" + std::to_string(elements[i].Offset) +
                  " classification=" +
                  std::to_string(elements[i].Method == D3DDECLMETHOD_DEFAULT ? 0 : 1) +
                  " step=0\n";
    }
    return layout;
}

bool ReadPsTexture(IDirect3DDevice9* device, UINT slot,
                    std::vector<uint8_t>* mip0, std::vector<uint8_t>* chain,
                    uint32_t* width, uint32_t* height, uint32_t* mips) {
    IDirect3DBaseTexture9* base = nullptr;
    if (FAILED(device->GetTexture(slot, &base)) || base == nullptr) return false;
    IDirect3DTexture9* texture = nullptr;
    const bool is_texture =
        SUCCEEDED(base->QueryInterface(IID_PPV_ARGS(&texture)));
    base->Release();
    if (!is_texture || texture == nullptr) return false;
    const uint32_t level_count = texture->GetLevelCount();
    chain->clear();
    bool ok = level_count > 0;
    for (uint32_t level = 0; level < level_count && ok; ++level) {
        D3DSURFACE_DESC desc{};
        IDirect3DSurface9* surface = nullptr;
        if (FAILED(texture->GetLevelDesc(level, &desc)) ||
            (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8) ||
            FAILED(texture->GetSurfaceLevel(level, &surface)) ||
            surface == nullptr) {
            ok = false;
            if (surface != nullptr) surface->Release();
            break;
        }
        D3DLOCKED_RECT locked{};
        if (FAILED(surface->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
            surface->Release();
            ok = false;
            break;
        }
        const size_t offset = chain->size();
        chain->resize(offset + static_cast<size_t>(desc.Width) * desc.Height * 4);
        const auto* rows = static_cast<const uint8_t*>(locked.pBits);
        for (uint32_t y = 0; y < desc.Height; ++y) {
            const uint8_t* row = rows + static_cast<size_t>(y) * locked.Pitch;
            for (uint32_t x = 0; x < desc.Width; ++x) {
                uint8_t* out = chain->data() + offset +
                               (static_cast<size_t>(y) * desc.Width + x) * 4;
                out[0] = row[x * 4 + 2];
                out[1] = row[x * 4 + 1];
                out[2] = row[x * 4 + 0];
                out[3] = row[x * 4 + 3];
            }
        }
        surface->UnlockRect();
        if (level == 0) {
            *width = desc.Width;
            *height = desc.Height;
            mip0->assign(chain->begin(),
                         chain->begin() + offset +
                             static_cast<size_t>(desc.Width) * desc.Height * 4);
        }
        surface->Release();
    }
    texture->Release();
    if (!ok) return false;
    *mips = level_count;
    return true;
}

template <typename Textures>
bool WriteTextureSlots(const std::wstring& directory, const Textures& textures) {
    for (size_t slot = 0; slot < textures.size(); ++slot) {
        if (!textures[slot].present) continue;
        const std::wstring base =
            directory + L"\\texture_slot" + std::to_wstring(slot);
        if (!WriteFileBytes(base + L".bin", textures[slot].data.data(),
                            textures[slot].data.size()) ||
            !WriteFileBytes(base + L"_chain.bin", textures[slot].chain.data(),
                            textures[slot].chain.size())) {
            return false;
        }
    }
    return true;
}

void WriteCaptureFormat(DeviceState* state, const D3DSURFACE_DESC& target,
                        const std::vector<uint8_t>& before_pixels,
                        const std::vector<uint8_t>& after_pixels,
                        uint32_t index_count, uint32_t start_index,
                        int32_t base_vertex) {
    Capture& capture = GetCapture();
    PresentMarker("wf-enter\n");
    std::vector<uint8_t> vb;
    std::vector<uint8_t> ib;
    uint32_t ib_format = 57;
    if (!ReadVertexBuffer(state->stream, &vb) ||
        !ReadIndexBuffer(state->indices, &ib, &ib_format)) {
        AppendLineUnlocked("capture-format=skipped (buffer readback failed)");
        return;
    }
    PresentMarker("wf-buffers\n");
    const std::string layout = CaptureFormatLayout(state->declaration);
    PresentMarker("wf-layout\n");
    if (layout.empty()) {
        AppendLineUnlocked("capture-format=skipped (vertex declaration unsupported)");
        return;
    }
    struct CapturedTexture {
        std::vector<uint8_t> data;   // mip 0 only
        std::vector<uint8_t> chain;  // all mips
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mips = 1;
        bool present = false;
    };
    std::array<CapturedTexture, 4> textures{};
    for (UINT slot = 0; slot < textures.size(); ++slot) {
        textures[slot].present = ReadPsTexture(
            state->device, slot, &textures[slot].data, &textures[slot].chain,
            &textures[slot].width, &textures[slot].height, &textures[slot].mips);
    }
    PresentMarker("wf-textures\n");
    if (!textures[0].present) {
        textures[0].data.assign(64, 255);
        textures[0].chain = textures[0].data;
        textures[0].width = 4;
        textures[0].height = 4;
        textures[0].mips = 1;
    }
    const uint32_t texture_width = textures[0].width;
    const uint32_t texture_height = textures[0].height;
    std::string texture_slots;
    for (UINT slot = 0; slot < textures.size(); ++slot) {
        if (!textures[slot].present) continue;
        texture_slots +=
            "slot=" + std::to_string(slot) + " ok=1 format=28 width=" +
            std::to_string(textures[slot].width) + " height=" +
            std::to_string(textures[slot].height) +
            " mips=" + std::to_string(textures[slot].mips) +
            " srv_most=0 srv_mips=" + std::to_string(textures[slot].mips) +
            " dim=4 array=1 samples=1 file=texture_slot" +
            std::to_string(slot) + ".bin chain=texture_slot" +
            std::to_string(slot) + "_chain.bin\n";
    }
    // D3D9 readback is BGRA (A8R8G8B8); the capture stores RGBA.
    const auto to_rgba = [](const std::vector<uint8_t>& bgra) {
        std::vector<uint8_t> rgba(bgra.size());
        for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
            rgba[i + 0] = bgra[i + 2];
            rgba[i + 1] = bgra[i + 1];
            rgba[i + 2] = bgra[i + 0];
            rgba[i + 3] = bgra[i + 3];
        }
        return rgba;
    };
    const std::vector<uint8_t> before_rgba = to_rgba(before_pixels);
    const std::vector<uint8_t> after_rgba = to_rgba(after_pixels);
    uint64_t before_hash = 0xcbf29ce484222325ull;
    for (const uint8_t byte : before_rgba) { before_hash ^= byte; before_hash *= 0x100000001b3ull; }
    uint64_t after_hash = 0xcbf29ce484222325ull;
    for (const uint8_t byte : after_rgba) { after_hash ^= byte; after_hash *= 0x100000001b3ull; }
    PresentMarker("wf-rgba\n");
    const std::string manifest = CaptureFormatManifest(
        state, target, index_count, start_index, base_vertex,
        static_cast<uint32_t>(vb.size()), static_cast<uint32_t>(ib.size()),
        ib_format, texture_width, texture_height, textures[0].mips,
        before_hash, after_hash);
    const std::vector<uint8_t> manifest_bytes(manifest.begin(), manifest.end());
    const std::vector<uint8_t> layout_bytes(layout.begin(), layout.end());
    const std::string vb_slots = "slot=0 stride=" +
        std::to_string(state->stream_stride) + " offset=" +
        std::to_string(state->stream_offset) + " bytes=" +
        std::to_string(vb.size()) + " file=vb0.bin\n";
    const std::vector<uint8_t> vb_slots_bytes(vb_slots.begin(), vb_slots.end());

    const std::vector<uint8_t> texture_slots_bytes(texture_slots.begin(),
                                                  texture_slots.end());
    // Constant registers: c0-c15 of the vertex shader map to vs_cb0..3 (four
    // registers each) and c0-c3 of the pixel shader to ps_cb0.
    std::array<float, 16 * 4> vs_constants{};
    std::array<float, 4 * 4> ps_constants{};
    PresentMarker("wf-vsconst\n");
    if (state->vertex_shader != nullptr) {
        state->device->GetVertexShaderConstantF(0, vs_constants.data(), 16);
    }
    PresentMarker("wf-vsconst-done\n");
    if (state->pixel_shader != nullptr) {
        state->device->GetPixelShaderConstantF(0, ps_constants.data(), 4);
    }
    PresentMarker("wf-psconst-done\n");
    const std::vector<uint8_t> zero_cb(16, 0);
    const bool written =
        WriteFileBytes(capture.directory + L"\\manifest.txt", manifest_bytes.data(),
                       manifest_bytes.size()) &&
        WriteFileBytes(capture.directory + L"\\input_layout.txt", layout_bytes.data(),
                       layout_bytes.size()) &&
        WriteFileBytes(capture.directory + L"\\vb.bin", vb.data(), vb.size()) &&
        WriteFileBytes(capture.directory + L"\\vb0.bin", vb.data(), vb.size()) &&
        WriteFileBytes(capture.directory + L"\\vb_slots.txt", vb_slots_bytes.data(),
                       vb_slots_bytes.size()) &&
        WriteFileBytes(capture.directory + L"\\ib.bin", ib.data(), ib.size()) &&
        WriteFileBytes(capture.directory + L"\\texture.bin",
                       textures[0].data.data(), textures[0].data.size()) &&
        WriteFileBytes(capture.directory + L"\\texture_chain.bin",
                       textures[0].chain.data(), textures[0].chain.size()) &&
        WriteTextureSlots(capture.directory, textures) &&
        WriteFileBytes(capture.directory + L"\\texture_slots.txt",
                       texture_slots_bytes.data(), texture_slots_bytes.size()) &&
        WriteFileBytes(capture.directory + L"\\vs_cb0.bin", vs_constants.data(),
                       sizeof(float) * 4) &&
        WriteFileBytes(capture.directory + L"\\vs_cb1.bin",
                       vs_constants.data() + 4, sizeof(float) * 4) &&
        WriteFileBytes(capture.directory + L"\\vs_cb2.bin",
                       vs_constants.data() + 8, sizeof(float) * 4) &&
        WriteFileBytes(capture.directory + L"\\vs_cb3.bin",
                       vs_constants.data() + 12, sizeof(float) * 4) &&
        WriteFileBytes(capture.directory + L"\\ps_cb0.bin", ps_constants.data(),
                       sizeof(float) * 4) &&
        WriteFileBytes(capture.directory + L"\\rtv_before.bin", before_rgba.data(),
                       before_rgba.size()) &&
        WriteFileBytes(capture.directory + L"\\rtv_after.bin", after_rgba.data(),
                       after_rgba.size());
    AppendLineUnlocked(written ? "capture-format=written"
                       : "capture-format=write-failed");
}

void PresentMarker(const char* text);

HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(
    IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base_vertex,
    UINT min_index, UINT vertices, UINT start_index, UINT primitive_count) {
    PresentMarker("draw-enter\n");
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE,
                                          INT, UINT, UINT, UINT, UINT);
    IDirect3DSurface9* target = nullptr;
    std::vector<uint8_t> before_pixels;
    std::vector<uint8_t> after_pixels;
    uint64_t before = 0;
    uint64_t after = 0;
    D3DSURFACE_DESC target_desc{};
    if (SUCCEEDED(device->GetRenderTarget(0, &target)) && target != nullptr &&
        SUCCEEDED(target->GetDesc(&target_desc))) {
        before = ChecksumSurface(device, target, &before_pixels);
    }
    const HRESULT hr = reinterpret_cast<Fn>(
        OriginalEntry(state, kDeviceDrawIndexedPrimitive))(
        device, type, base_vertex, min_index, vertices, start_index,
        primitive_count);
    PresentMarker("draw-original-done\n");
    if (target != nullptr) {
        after = ChecksumSurface(device, target, &after_pixels);
    }
    PresentMarker("draw-after-readback\n");
    char line[512] = {};
    const uint32_t draw_ordinal = state->draw_count++;
    std::snprintf(
        line, sizeof(line),
        "draw=%u type=%d base=%d min_index=%u vertices=%u start=%u primitives=%u "
        "stride=%u offset=%u fvf=0x%08lx declaration=%p indices=%p "
        "rtv=%ux%u format=%u before=0x%016llx after=0x%016llx vs=%s ps=%s hr=0x%08lx",
        draw_ordinal, static_cast<int>(type), base_vertex, min_index,
        vertices, start_index, primitive_count, state->stream_stride,
        state->stream_offset, static_cast<unsigned long>(state->fvf),
        static_cast<void*>(state->declaration), static_cast<void*>(state->indices),
        target_desc.Width, target_desc.Height,
        static_cast<unsigned>(target_desc.Format),
        static_cast<unsigned long long>(before),
        static_cast<unsigned long long>(after), state->vertex_shader_hash.c_str(),
        state->pixel_shader_hash.c_str(), static_cast<unsigned long>(hr));
    PresentMarker("draw-line-built\n");
    AppendLine(line);
    PresentMarker("draw-appended\n");
    // Save the render target before/after for the first draw.
    Capture& capture = GetCapture();
    PresentMarker("draw-capture-address\n");
    // The capture index is 1-based; draw_ordinal is the 0-based draw number.
    if (capture.enabled && draw_ordinal + 1 == capture.target_index &&
        !before_pixels.empty() && before_pixels.size() == after_pixels.size()) {
        PresentMarker("m-before-lock\n");
        std::lock_guard<std::mutex> lock(capture.mutex);
        PresentMarker("m-locked\n");
        WriteFileBytes(capture.directory + L"\\rtv_before.bin", before_pixels.data(),
                       before_pixels.size());
        WriteFileBytes(capture.directory + L"\\rtv_after.bin", after_pixels.data(),
                       after_pixels.size());
        PresentMarker("m-rtv-written\n");
        WriteCaptureFormat(state, target_desc, before_pixels, after_pixels,
                           primitive_count * 3, start_index,
                           static_cast<int32_t>(base_vertex));
        PresentMarker("m-format-written\n");
        char header[256] = {};
        std::snprintf(header, sizeof(header),
                      "rtv_width=%u rtv_height=%u rtv_format=%u",
                      target_desc.Width, target_desc.Height,
                      static_cast<unsigned>(target_desc.Format));
        // AppendLine would relock capture.mutex, which this block holds.
        const std::wstring path = capture.directory + L"\\capture.txt";
        HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                                  nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                  nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            const std::string text = std::string(header) + "\n";
            DWORD written = 0;
            WriteFile(file, text.data(), static_cast<DWORD>(text.size()),
                      &written, nullptr);
            CloseHandle(file);
        }
    }
    PresentMarker("draw-capture-block-exit\n");
    if (target != nullptr) target->Release();
    PresentMarker("draw-exit\n");
    return hr;
}

HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9* device,
                                           D3DPRIMITIVETYPE type,
                                           UINT start_vertex,
                                           UINT primitive_count) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE,
                                          UINT, UINT);
    AppendLine("draw_primitive type=" + std::to_string(static_cast<int>(type)) +
               " start=" + std::to_string(start_vertex) +
               " count=" + std::to_string(primitive_count) + " vs=" +
               state->vertex_shader_hash + " ps=" + state->pixel_shader_hash);
    return reinterpret_cast<Fn>(OriginalEntry(state, kDeviceDrawPrimitive))(
        device, type, start_vertex, primitive_count);
}

// The D3D9 runtime swaps the device object's vtable when a scene begins, so
// the patch is re-applied after Begin/EndScene and Present.
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* device, DWORD rect_count,
                                   const D3DRECT* rects, DWORD flags,
                                   D3DCOLOR color, float z, DWORD stencil) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD,
                                          const D3DRECT*, DWORD, D3DCOLOR,
                                          float, DWORD);
    const HRESULT hr = reinterpret_cast<Fn>(OriginalEntry(state, kDeviceClear))(
        device, rect_count, rects, flags, color, z, stencil);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookBeginScene(IDirect3DDevice9* device) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
    const HRESULT hr = reinterpret_cast<Fn>(
        OriginalEntry(state, kDeviceBeginScene))(device);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookEndScene(IDirect3DDevice9* device) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
    const HRESULT hr = reinterpret_cast<Fn>(
        OriginalEntry(state, kDeviceEndScene))(device);
    return hr;
}

// Temporary diagnostic markers for the 32-bit fail-fast investigation.
void PresentMarker(const char* text) {
    wchar_t directory[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_D3D9_CAPTURE_DIR",
                                                 directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return;
    const std::wstring path =
        std::wstring(directory) + L"\\present_markers.txt";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
    CloseHandle(file);
}

HRESULT STDMETHODCALLTYPE HookPresent(IDirect3DDevice9* device, const RECT* source,
                                     const RECT* destination, HWND window,
                                     const RGNDATA* dirty_region) {
    PresentMarker("present-enter\n");
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*,
                                          const RECT*, HWND, const RGNDATA*);
    const HRESULT hr = reinterpret_cast<Fn>(
        OriginalEntry(state, kDevicePresent))(device, source, destination,
                                              window, dirty_region);
    PresentMarker("present-exit\n");
    return hr;
}

// --- Vtable patching -----------------------------------------------------

void** CopyVTable(void** vtable, size_t count) {
    auto** copy = new void*[count];
    std::memcpy(copy, vtable, count * sizeof(void*));
    return copy;
}

void InstallDeviceHooks(IDirect3DDevice9* device) {
    auto* state = new DeviceState();
    state->device = device;
    state->patch = EnsurePatched(
        *reinterpret_cast<void***>(device),
        {{kDeviceCreateVertexShader, reinterpret_cast<void*>(&HookCreateVertexShader)},
         {kDeviceCreatePixelShader, reinterpret_cast<void*>(&HookCreatePixelShader)},
         {kDeviceSetVertexShader, reinterpret_cast<void*>(&HookSetVertexShader)},
         {kDeviceSetPixelShader, reinterpret_cast<void*>(&HookSetPixelShader)},
         {kDeviceSetStreamSource, reinterpret_cast<void*>(&HookSetStreamSource)},
         {kDeviceSetIndices, reinterpret_cast<void*>(&HookSetIndices)},
         {kDeviceSetVertexDeclaration, reinterpret_cast<void*>(&HookSetVertexDeclaration)},
         {kDeviceSetFvf, reinterpret_cast<void*>(&HookSetFvf)},
         {kDeviceDrawIndexedPrimitive, reinterpret_cast<void*>(&HookDrawIndexedPrimitive)},
         {kDeviceDrawPrimitive, reinterpret_cast<void*>(&HookDrawPrimitive)},
         {kDeviceClear, reinterpret_cast<void*>(&HookClear)},
         {kDeviceBeginScene, reinterpret_cast<void*>(&HookBeginScene)},
         {kDeviceEndScene, reinterpret_cast<void*>(&HookEndScene)},
         {kDevicePresent, reinterpret_cast<void*>(&HookPresent)}});
    {
        std::lock_guard<std::mutex> lock(g_devices_mutex);
        Devices()[device] = state;
    }
    AppendLine("device-installed");
}

struct D3d9State {
    IDirect3D9* real = nullptr;
    std::shared_ptr<PatchedVTable> patch;
};

std::mutex g_d3d9_mutex;
D3d9State* g_d3d9 = nullptr;

HRESULT STDMETHODCALLTYPE HookCreateDevice(
    IDirect3D9* d3d9, UINT adapter, D3DDEVTYPE type, HWND window,
    DWORD flags, D3DPRESENT_PARAMETERS* parameters,
    IDirect3DDevice9** device) {
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND,
                                          DWORD, D3DPRESENT_PARAMETERS*,
                                          IDirect3DDevice9**);
    D3d9State* state = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_d3d9_mutex);
        state = g_d3d9;
    }
    if (state == nullptr) return E_FAIL;
    AppendLine("create-device");
    const auto original = state->patch->originals.find(kD3d9CreateDevice);
    if (original == state->patch->originals.end()) return E_FAIL;
    const HRESULT hr = reinterpret_cast<Fn>(original->second)(
        d3d9, adapter, type, window, flags, parameters, device);
    if (SUCCEEDED(hr) && device != nullptr && *device != nullptr) {
        InstallDeviceHooks(*device);
    }
    return hr;
}

void InstallD3d9Hooks(IDirect3D9* d3d9) {
    auto* state = new D3d9State();
    state->real = d3d9;
    state->patch = EnsurePatched(
        *reinterpret_cast<void***>(d3d9),
        {{kD3d9CreateDevice, reinterpret_cast<void*>(&HookCreateDevice)}});
    {
        std::lock_guard<std::mutex> lock(g_d3d9_mutex);
        g_d3d9 = state;
    }
}

BOOL CALLBACK InitRealD3d9(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;
    std::wstring requested(directory, length);
    requested += L"\\d3d9.dll";
    HMODULE loaded = LoadLibraryW(requested.c_str());
    if (loaded == nullptr) return TRUE;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRealD3d9), &self);
    if (loaded == self) {
        FreeLibrary(loaded);
        return TRUE;
    }
    wchar_t loaded_path[MAX_PATH] = {};
    const DWORD loaded_length = GetModuleFileNameW(loaded, loaded_path, MAX_PATH);
    if (loaded_length == 0 || loaded_length >= MAX_PATH ||
        _wcsicmp(loaded_path, requested.c_str()) != 0) {
        FreeLibrary(loaded);
        return TRUE;
    }
    g_state.module = loaded;
    g_state.path = requested;
    return FALSE;
}

HMODULE RealD3d9() {
    InitOnceExecuteOnce(&g_init_once, InitRealD3d9, nullptr, nullptr);
    return g_state.module;
}

} // namespace

extern "C" IDirect3D9* WINAPI Direct3DCreate9(UINT sdk_version) {
    if (RealD3d9() == nullptr) return nullptr;
    const auto create =
        reinterpret_cast<Create9Fn>(GetProcAddress(g_state.module, "Direct3DCreate9"));
    if (create == nullptr) return nullptr;
    IDirect3D9* d3d9 = create(sdk_version);
    if (d3d9 == nullptr) return nullptr;
    InitializeCapture();
    InstallD3d9Hooks(d3d9);
    return d3d9;
}

extern "C" HRESULT WINAPI Direct3DCreate9Ex(
    UINT sdk_version, IDirect3D9Ex** d3d9ex) {
    if (RealD3d9() == nullptr) return E_FAIL;
    const auto create = reinterpret_cast<Create9ExFn>(
        GetProcAddress(g_state.module, "Direct3DCreate9Ex"));
    if (create == nullptr) return E_FAIL;
    const HRESULT hr = create(sdk_version, d3d9ex);
    if (SUCCEEDED(hr) && d3d9ex != nullptr && *d3d9ex != nullptr) {
        InitializeCapture();
        InstallD3d9Hooks(*d3d9ex);
    }
    return hr;
}
