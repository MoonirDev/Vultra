#pragma once

#include <windows.h>

#include <d3d11.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace vultra::translate::detail {

inline std::mutex& ShaderHashMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::unordered_map<const void*, uint64_t>& VertexShaderHashes() {
    static std::unordered_map<const void*, uint64_t> hashes;
    return hashes;
}

inline std::unordered_map<const void*, uint64_t>& PixelShaderHashes() {
    static std::unordered_map<const void*, uint64_t> hashes;
    return hashes;
}

inline void RememberShaderHash(const void* shader, uint64_t hash, bool vertex) {
    if (shader == nullptr || hash == 0) return;
    std::lock_guard<std::mutex> lock(ShaderHashMutex());
    if (vertex) {
        VertexShaderHashes()[shader] = hash;
    } else {
        PixelShaderHashes()[shader] = hash;
    }
}

inline uint64_t LookupShaderHash(const void* shader, bool vertex) {
    if (shader == nullptr) return 0;
    std::lock_guard<std::mutex> lock(ShaderHashMutex());
    const auto& hashes = vertex ? VertexShaderHashes() : PixelShaderHashes();
    const auto found = hashes.find(shader);
    return found == hashes.end() ? 0 : found->second;
}

inline void WriteCaptureMarker(const wchar_t* directory, const wchar_t* name, const char* text) {
    const std::wstring path = std::wstring(directory) + L"\\" + name;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    ::WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
    CloseHandle(file);
}

inline uint64_t CaptureDxbc(const char* stage, const void* data, SIZE_T size) {
    if (data == nullptr || size == 0) return 0;
    wchar_t directory[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_DXBC_CAPTURE_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return 0;
    if (!CreateDirectoryW(directory, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return 0;
    }
    static std::atomic<uint32_t> counter{0};
    static std::mutex mutex;
    const uint32_t index = counter.fetch_add(1, std::memory_order_relaxed);
    if (index >= 4096) {
        WriteCaptureMarker(directory, L"capture_truncated.txt", stage);
        return 0;
    }
    if (size > 64ull * 1024 * 1024) {
        WriteCaptureMarker(directory, L"capture_error.txt", "shader exceeds 64 MiB");
        return 0;
    }
    char filename[64] = {};
    std::snprintf(filename, sizeof(filename), "shader_%u_%s.dxbc", index, stage);
    const std::wstring file_path =
        std::wstring(directory) + L"\\" + std::wstring(filename, filename + std::strlen(filename));
    HANDLE file = CreateFileW(file_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        WriteCaptureMarker(directory, L"capture_error.txt", "shader file could not be created");
        return 0;
    }
    DWORD written = 0;
    const bool ok = ::WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) != FALSE &&
                    written == static_cast<DWORD>(size);
    CloseHandle(file);
    if (!ok) {
        WriteCaptureMarker(directory, L"capture_error.txt", "shader file write was incomplete");
        return 0;
    }

    uint64_t hash = 14695981039346656037ull;
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (SIZE_T i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    char line[256] = {};
    std::snprintf(line, sizeof(line), "stage=%s file=%s size=%llu hash=0x%016llx\n", stage,
                  filename, static_cast<unsigned long long>(size),
                  static_cast<unsigned long long>(hash));
    std::lock_guard<std::mutex> lock(mutex);
    const std::wstring manifest = std::wstring(directory) + L"\\manifest.txt";
    HANDLE manifest_file = CreateFileW(manifest.c_str(), FILE_APPEND_DATA,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
    if (manifest_file == INVALID_HANDLE_VALUE) {
        WriteCaptureMarker(directory, L"capture_error.txt", "manifest could not be opened");
        return hash;
    }
    const DWORD line_length = static_cast<DWORD>(std::strlen(line));
    DWORD manifest_written = 0;
    const bool manifest_ok =
        ::WriteFile(manifest_file, line, line_length, &manifest_written, nullptr) != FALSE &&
        manifest_written == line_length;
    CloseHandle(manifest_file);
    if (!manifest_ok) {
        WriteCaptureMarker(directory, L"capture_error.txt", "manifest append was incomplete");
    }
    return hash;
}

inline const std::wstring& DrawLogPath() {
    static const std::wstring path = [] {
        wchar_t buffer[MAX_PATH] = {};
        const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_CAPTURE", buffer, MAX_PATH);
        return length > 0 && length < MAX_PATH ? std::wstring(buffer) : std::wstring();
    }();
    return path;
}

inline void WriteDrawLine(const char* line) {
    const std::wstring& path = DrawLogPath();
    if (path.empty()) return;
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    ::WriteFile(file, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
    CloseHandle(file);
}

inline void LogDraw(ID3D11DeviceContext* context, const char* type, UINT count, UINT start,
                    INT base_vertex, UINT instances) {
    if (context == nullptr || DrawLogPath().empty()) return;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* layout = nullptr;
    ID3D11Buffer* vertex_buffer = nullptr;
    ID3D11Buffer* index_buffer = nullptr;
    UINT stride = 0;
    UINT vertex_offset = 0;
    DXGI_FORMAT index_format = DXGI_FORMAT_UNKNOWN;
    UINT index_offset = 0;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    context->VSGetShader(&vs, nullptr, nullptr);
    context->PSGetShader(&ps, nullptr, nullptr);
    context->IAGetInputLayout(&layout);
    context->IAGetVertexBuffers(0, 1, &vertex_buffer, &stride, &vertex_offset);
    context->IAGetIndexBuffer(&index_buffer, &index_format, &index_offset);
    context->IAGetPrimitiveTopology(&topology);
    UINT viewport_count = 1;
    D3D11_VIEWPORT viewport{};
    context->RSGetViewports(&viewport_count, &viewport);

    static std::atomic<uint32_t> draw_index{0};
    const uint32_t index = draw_index.fetch_add(1, std::memory_order_relaxed);
    if (index >= 1000) return;
    char line[512] = {};
    std::snprintf(
        line, sizeof(line),
        "index=%u type=%s count=%u start=%u base=%d instances=%u vs=0x%016llx ps=0x%016llx "
        "topo=%u layout=%p vb=%p stride=%u vb_offset=%u ib=%p ib_format=%u ib_offset=%u "
        "viewport=%.0f,%.0f,%.0fx%.0f\n",
        index, type, count, start, base_vertex, instances,
        static_cast<unsigned long long>(LookupShaderHash(vs, true)),
        static_cast<unsigned long long>(LookupShaderHash(ps, false)),
        static_cast<unsigned>(topology), static_cast<void*>(layout),
        static_cast<void*>(vertex_buffer), stride, vertex_offset,
        static_cast<void*>(index_buffer), static_cast<unsigned>(index_format), index_offset,
        viewport.TopLeftX, viewport.TopLeftY, viewport.Width, viewport.Height);
    WriteDrawLine(line);
}

using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIndexedInstancedFn =
    void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
inline DrawIndexedFn g_draw_indexed = nullptr;
inline DrawFn g_draw = nullptr;
inline DrawIndexedInstancedFn g_draw_indexed_instanced = nullptr;
inline DrawInstancedFn g_draw_instanced = nullptr;

inline void STDMETHODCALLTYPE HookDrawIndexed(ID3D11DeviceContext* context, UINT index_count,
                                               UINT start_index, INT base_vertex) {
    LogDraw(context, "DrawIndexed", index_count, start_index, base_vertex, 1);
    if (g_draw_indexed != nullptr) g_draw_indexed(context, index_count, start_index, base_vertex);
}

inline void STDMETHODCALLTYPE HookDraw(ID3D11DeviceContext* context, UINT vertex_count,
                                       UINT start_vertex) {
    LogDraw(context, "Draw", vertex_count, start_vertex, 0, 1);
    if (g_draw != nullptr) g_draw(context, vertex_count, start_vertex);
}

inline void STDMETHODCALLTYPE HookDrawIndexedInstanced(ID3D11DeviceContext* context,
                                                       UINT index_count, UINT instance_count,
                                                       UINT start_index, INT base_vertex,
                                                       UINT start_instance) {
    LogDraw(context, "DrawIndexedInstanced", index_count, start_index, base_vertex,
            instance_count);
    if (g_draw_indexed_instanced != nullptr) {
        g_draw_indexed_instanced(context, index_count, instance_count, start_index, base_vertex,
                                 start_instance);
    }
}

inline void STDMETHODCALLTYPE HookDrawInstanced(ID3D11DeviceContext* context,
                                                UINT vertex_count, UINT instance_count,
                                                UINT start_vertex, UINT start_instance) {
    LogDraw(context, "DrawInstanced", vertex_count, start_vertex, 0, instance_count);
    if (g_draw_instanced != nullptr) {
        g_draw_instanced(context, vertex_count, instance_count, start_vertex, start_instance);
    }
}

inline void InstallDrawHooks(ID3D11DeviceContext* context) {
    if (context == nullptr || DrawLogPath().empty()) return;
    static std::mutex vtable_mutex;
    static std::unordered_set<void**> patched_vtables;
    void** vtable = *reinterpret_cast<void***>(context);
    if (vtable == nullptr) return;
    {
        std::lock_guard<std::mutex> lock(vtable_mutex);
        if (!patched_vtables.insert(vtable).second) return;
    }
    WriteDrawLine("install\n");
    DWORD old_protection = 0;
    if (!VirtualProtect(&vtable[12], sizeof(void*) * 10, PAGE_READWRITE, &old_protection)) {
        return;
    }
    g_draw_indexed = reinterpret_cast<DrawIndexedFn>(vtable[12]);
    g_draw = reinterpret_cast<DrawFn>(vtable[13]);
    g_draw_indexed_instanced = reinterpret_cast<DrawIndexedInstancedFn>(vtable[20]);
    g_draw_instanced = reinterpret_cast<DrawInstancedFn>(vtable[21]);
    vtable[12] = reinterpret_cast<void*>(&HookDrawIndexed);
    vtable[13] = reinterpret_cast<void*>(&HookDraw);
    vtable[20] = reinterpret_cast<void*>(&HookDrawIndexedInstanced);
    vtable[21] = reinterpret_cast<void*>(&HookDrawInstanced);
    VirtualProtect(&vtable[12], sizeof(void*) * 10, old_protection, &old_protection);
    FlushInstructionCache(GetCurrentProcess(), &vtable[12], sizeof(void*) * 10);
}

class VultraDevice final : public ID3D11Device {
public:
    explicit VultraDevice(ID3D11Device* real) : real_(real) {}

    virtual ~VultraDevice() {
        if (real_ != nullptr) real_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) return E_POINTER;
        *object = nullptr;
        if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(ID3D11Device))) {
            *object = static_cast<ID3D11Device*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(riid, object);
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refs_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (refs == 0) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE CreateBuffer(const D3D11_BUFFER_DESC* desc,
                                           const D3D11_SUBRESOURCE_DATA* data,
                                           ID3D11Buffer** buffer) override {
        return real_->CreateBuffer(desc, data, buffer);
    }

    HRESULT STDMETHODCALLTYPE CreateTexture1D(const D3D11_TEXTURE1D_DESC* desc,
                                              const D3D11_SUBRESOURCE_DATA* data,
                                              ID3D11Texture1D** texture) override {
        return real_->CreateTexture1D(desc, data, texture);
    }

    HRESULT STDMETHODCALLTYPE CreateTexture2D(const D3D11_TEXTURE2D_DESC* desc,
                                              const D3D11_SUBRESOURCE_DATA* data,
                                              ID3D11Texture2D** texture) override {
        return real_->CreateTexture2D(desc, data, texture);
    }

    HRESULT STDMETHODCALLTYPE CreateTexture3D(const D3D11_TEXTURE3D_DESC* desc,
                                              const D3D11_SUBRESOURCE_DATA* data,
                                              ID3D11Texture3D** texture) override {
        return real_->CreateTexture3D(desc, data, texture);
    }

    HRESULT STDMETHODCALLTYPE CreateShaderResourceView(
        ID3D11Resource* resource, const D3D11_SHADER_RESOURCE_VIEW_DESC* desc,
        ID3D11ShaderResourceView** view) override {
        return real_->CreateShaderResourceView(resource, desc, view);
    }

    HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView(
        ID3D11Resource* resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC* desc,
        ID3D11UnorderedAccessView** view) override {
        return real_->CreateUnorderedAccessView(resource, desc, view);
    }

    HRESULT STDMETHODCALLTYPE CreateRenderTargetView(ID3D11Resource* resource,
                                                     const D3D11_RENDER_TARGET_VIEW_DESC* desc,
                                                     ID3D11RenderTargetView** view) override {
        return real_->CreateRenderTargetView(resource, desc, view);
    }

    HRESULT STDMETHODCALLTYPE CreateDepthStencilView(ID3D11Resource* resource,
                                                     const D3D11_DEPTH_STENCIL_VIEW_DESC* desc,
                                                     ID3D11DepthStencilView** view) override {
        return real_->CreateDepthStencilView(resource, desc, view);
    }

    HRESULT STDMETHODCALLTYPE CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC* desc,
                                                UINT count, const void* bytecode,
                                                SIZE_T bytecode_size,
                                                ID3D11InputLayout** layout) override {
        return real_->CreateInputLayout(desc, count, bytecode, bytecode_size, layout);
    }

    HRESULT STDMETHODCALLTYPE CreateVertexShader(const void* bytecode, SIZE_T bytecode_size,
                                                 ID3D11ClassLinkage* linkage,
                                                 ID3D11VertexShader** shader) override {
        const HRESULT hr = real_->CreateVertexShader(bytecode, bytecode_size, linkage, shader);
        if (SUCCEEDED(hr)) {
            const uint64_t hash = CaptureDxbc("vs", bytecode, bytecode_size);
            if (shader != nullptr && *shader != nullptr) RememberShaderHash(*shader, hash, true);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateGeometryShader(const void* bytecode, SIZE_T bytecode_size,
                                                   ID3D11ClassLinkage* linkage,
                                                   ID3D11GeometryShader** shader) override {
        const HRESULT hr =
            real_->CreateGeometryShader(bytecode, bytecode_size, linkage, shader);
        if (SUCCEEDED(hr)) CaptureDxbc("gs", bytecode, bytecode_size);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateGeometryShaderWithStreamOutput(
        const void* bytecode, SIZE_T bytecode_size, const D3D11_SO_DECLARATION_ENTRY* entries,
        UINT entry_count, const UINT* strides, UINT stride_count, UINT rasterized_stream,
        ID3D11ClassLinkage* linkage, ID3D11GeometryShader** shader) override {
        const HRESULT hr = real_->CreateGeometryShaderWithStreamOutput(
            bytecode, bytecode_size, entries, entry_count, strides, stride_count,
            rasterized_stream, linkage, shader);
        if (SUCCEEDED(hr)) CaptureDxbc("gs", bytecode, bytecode_size);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreatePixelShader(const void* bytecode, SIZE_T bytecode_size,
                                                ID3D11ClassLinkage* linkage,
                                                ID3D11PixelShader** shader) override {
        const HRESULT hr = real_->CreatePixelShader(bytecode, bytecode_size, linkage, shader);
        if (SUCCEEDED(hr)) {
            const uint64_t hash = CaptureDxbc("ps", bytecode, bytecode_size);
            if (shader != nullptr && *shader != nullptr) RememberShaderHash(*shader, hash, false);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateHullShader(const void* bytecode, SIZE_T bytecode_size,
                                               ID3D11ClassLinkage* linkage,
                                               ID3D11HullShader** shader) override {
        const HRESULT hr = real_->CreateHullShader(bytecode, bytecode_size, linkage, shader);
        if (SUCCEEDED(hr)) CaptureDxbc("hs", bytecode, bytecode_size);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateDomainShader(const void* bytecode, SIZE_T bytecode_size,
                                                 ID3D11ClassLinkage* linkage,
                                                 ID3D11DomainShader** shader) override {
        const HRESULT hr = real_->CreateDomainShader(bytecode, bytecode_size, linkage, shader);
        if (SUCCEEDED(hr)) CaptureDxbc("ds", bytecode, bytecode_size);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateComputeShader(const void* bytecode, SIZE_T bytecode_size,
                                                  ID3D11ClassLinkage* linkage,
                                                  ID3D11ComputeShader** shader) override {
        const HRESULT hr = real_->CreateComputeShader(bytecode, bytecode_size, linkage, shader);
        if (SUCCEEDED(hr)) CaptureDxbc("cs", bytecode, bytecode_size);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateClassLinkage(ID3D11ClassLinkage** linkage) override {
        return real_->CreateClassLinkage(linkage);
    }

    HRESULT STDMETHODCALLTYPE CreateBlendState(const D3D11_BLEND_DESC* desc,
                                               ID3D11BlendState** state) override {
        return real_->CreateBlendState(desc, state);
    }

    HRESULT STDMETHODCALLTYPE CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC* desc,
                                                      ID3D11DepthStencilState** state) override {
        return real_->CreateDepthStencilState(desc, state);
    }

    HRESULT STDMETHODCALLTYPE CreateRasterizerState(const D3D11_RASTERIZER_DESC* desc,
                                                    ID3D11RasterizerState** state) override {
        return real_->CreateRasterizerState(desc, state);
    }

    HRESULT STDMETHODCALLTYPE CreateSamplerState(const D3D11_SAMPLER_DESC* desc,
                                                 ID3D11SamplerState** state) override {
        return real_->CreateSamplerState(desc, state);
    }

    HRESULT STDMETHODCALLTYPE CreateQuery(const D3D11_QUERY_DESC* desc,
                                           ID3D11Query** query) override {
        return real_->CreateQuery(desc, query);
    }

    HRESULT STDMETHODCALLTYPE CreatePredicate(const D3D11_QUERY_DESC* desc,
                                               ID3D11Predicate** predicate) override {
        return real_->CreatePredicate(desc, predicate);
    }

    HRESULT STDMETHODCALLTYPE CreateCounter(const D3D11_COUNTER_DESC* desc,
                                             ID3D11Counter** counter) override {
        return real_->CreateCounter(desc, counter);
    }

    HRESULT STDMETHODCALLTYPE CreateDeferredContext(UINT flags,
                                                     ID3D11DeviceContext** context) override {
        const HRESULT hr = real_->CreateDeferredContext(flags, context);
        if (SUCCEEDED(hr) && context != nullptr && *context != nullptr) {
            InstallDrawHooks(*context);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE OpenSharedResource(HANDLE resource, REFIID riid,
                                                  void** object) override {
        return real_->OpenSharedResource(resource, riid, object);
    }

    HRESULT STDMETHODCALLTYPE CheckFormatSupport(DXGI_FORMAT format,
                                                 UINT* support) override {
        return real_->CheckFormatSupport(format, support);
    }

    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(DXGI_FORMAT format, UINT samples,
                                                            UINT* levels) override {
        return real_->CheckMultisampleQualityLevels(format, samples, levels);
    }

    void STDMETHODCALLTYPE CheckCounterInfo(D3D11_COUNTER_INFO* info) override {
        real_->CheckCounterInfo(info);
    }

    HRESULT STDMETHODCALLTYPE CheckCounter(const D3D11_COUNTER_DESC* desc,
                                           D3D11_COUNTER_TYPE* type, UINT* active_counters,
                                           LPSTR name, UINT* name_length, LPSTR units,
                                           UINT* units_length, LPSTR description,
                                           UINT* description_length) override {
        return real_->CheckCounter(desc, type, active_counters, name, name_length, units,
                                   units_length, description, description_length);
    }

    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(D3D11_FEATURE feature, void* data,
                                                   UINT data_size) override {
        return real_->CheckFeatureSupport(feature, data, data_size);
    }

    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override {
        return real_->GetPrivateData(guid, size, data);
    }

    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override {
        return real_->SetPrivateData(guid, size, data);
    }

    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid,
                                                       const IUnknown* data) override {
        return real_->SetPrivateDataInterface(guid, data);
    }

    D3D_FEATURE_LEVEL STDMETHODCALLTYPE GetFeatureLevel() override {
        return real_->GetFeatureLevel();
    }

    UINT STDMETHODCALLTYPE GetCreationFlags() override { return real_->GetCreationFlags(); }

    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override {
        return real_->GetDeviceRemovedReason();
    }

    void STDMETHODCALLTYPE GetImmediateContext(ID3D11DeviceContext** context) override {
        real_->GetImmediateContext(context);
        if (context != nullptr && *context != nullptr) InstallDrawHooks(*context);
    }

    HRESULT STDMETHODCALLTYPE SetExceptionMode(UINT flags) override {
        return real_->SetExceptionMode(flags);
    }

    UINT STDMETHODCALLTYPE GetExceptionMode() override { return real_->GetExceptionMode(); }

private:
    ID3D11Device* real_ = nullptr;
    std::atomic<ULONG> refs_{1};
};

inline HRESULT WrapDevice(ID3D11Device** device) {
    if (device == nullptr || *device == nullptr) return S_OK;
    auto* wrapper = new (std::nothrow) VultraDevice(*device);
    if (wrapper == nullptr) return E_OUTOFMEMORY;
    *device = wrapper;
    return S_OK;
}

} // namespace vultra::translate::detail
