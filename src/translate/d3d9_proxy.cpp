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

struct Capture {
    std::mutex mutex;
    std::wstring directory;
    bool initialized = false;
    bool enabled = false;
    uint32_t shader_count = 0;
};

Capture& GetCapture() {
    static Capture capture;
    return capture;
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
        std::swprintf(name, 64, L"\\shaders\\shader_%u_%hs.bin", index, stage);
        const std::wstring path = capture.directory + name;
        if (WriteFileBytes(path, bytes.data(), bytes.size())) {
            char line[256] = {};
            std::snprintf(line, sizeof(line),
                          "stage=%s file=shader_%u_%s.bin size=%u hash=%s",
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

HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(
    IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base_vertex,
    UINT min_index, UINT vertices, UINT start_index, UINT primitive_count) {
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
    if (target != nullptr) {
        after = ChecksumSurface(device, target, &after_pixels);
    }
    char line[512] = {};
    std::snprintf(
        line, sizeof(line),
        "draw=%u type=%d base=%d min_index=%u vertices=%u start=%u primitives=%u "
        "stride=%u offset=%u fvf=0x%08lx declaration=%p indices=%p "
        "rtv=%ux%u format=%u before=0x%016llx after=0x%016llx vs=%s ps=%s hr=0x%08lx",
        state->draw_count++, static_cast<int>(type), base_vertex, min_index,
        vertices, start_index, primitive_count, state->stream_stride,
        state->stream_offset, static_cast<unsigned long>(state->fvf),
        static_cast<void*>(state->declaration), static_cast<void*>(state->indices),
        target_desc.Width, target_desc.Height,
        static_cast<unsigned>(target_desc.Format),
        static_cast<unsigned long long>(before),
        static_cast<unsigned long long>(after), state->vertex_shader_hash.c_str(),
        state->pixel_shader_hash.c_str(), static_cast<unsigned long>(hr));
    AppendLine(line);
    // Save the render target before/after for the first draw.
    Capture& capture = GetCapture();
    if (capture.enabled && state->draw_count == 1 && !before_pixels.empty() &&
        before_pixels.size() == after_pixels.size()) {
        std::lock_guard<std::mutex> lock(capture.mutex);
        WriteFileBytes(capture.directory + L"\\rtv_before.bin", before_pixels.data(),
                       before_pixels.size());
        WriteFileBytes(capture.directory + L"\\rtv_after.bin", after_pixels.data(),
                       after_pixels.size());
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
    if (target != nullptr) target->Release();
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

HRESULT STDMETHODCALLTYPE HookPresent(IDirect3DDevice9* device, const RECT* source,
                                     const RECT* destination, HWND window,
                                     const RGNDATA* dirty_region) {
    DeviceState* state = FindDevice(device);
    if (state == nullptr) return E_FAIL;
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*,
                                          const RECT*, HWND, const RGNDATA*);
    const HRESULT hr = reinterpret_cast<Fn>(
        OriginalEntry(state, kDevicePresent))(device, source, destination,
                                              window, dirty_region);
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
